// File: basisu_determinism_test.cpp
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

// Disable FP contraction before any header includes.
#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(_MSC_VER)
#pragma fp_contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#endif

#include "encoder/basisu_comp.h"
#include "encoder/basisu_enc.h"
#include "encoder/basisu_bc7e_scalar.h"
#include "encoder/basisu_gpu_texture.h"
#include "encoder/basisu_metrics_fast.h"
#include "encoder/basisu_resampler.h"
#include "encoder/basisu_resampler_filters.h"
#include "encoder/basisu_resampler_fast.h"
#include "encoder/basisu_astc_ldr_encode.h"
#include "encoder/basisu_astc_ldr_common.h"
#include "encoder/basisu_astc_ldr_gencode.h"
#if BASISU_SUPPORT_FPNG
#include "encoder/fpng2.h"
#endif
#include "transcoder/basisu_transcoder.h"
#include "transcoder/basisu_transcoder_internal.h"
#include "transcoder/basisu_transcoder_uastc.h"
#include "transcoder/basisu_astc_hdr_4x4_rt_enc.h"
#include "transcoder/basisu_astc_hdr_core.h"
#include "transcoder/basisu_xbc7_decoder.h"

#ifndef MINIZ_HEADER_FILE_ONLY
#define MINIZ_HEADER_FILE_ONLY
#endif
#ifndef MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#endif
#include "encoder/basisu_miniz.h"

// Mirror transcoder/basisu_transcoder.cpp's defaults (lines 355-479), since these
// macros are NOT defaulted in headers.
#ifndef BASISD_SUPPORT_UASTC
	#define BASISD_SUPPORT_UASTC 1
#endif
#ifndef BASISD_SUPPORT_UASTC_HDR
	#define BASISD_SUPPORT_UASTC_HDR 1
#endif
#ifndef BASISD_SUPPORT_XUASTC
	#define BASISD_SUPPORT_XUASTC 1
#endif
#ifndef BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC
	#define BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC 1
#endif
#ifndef BASISD_SUPPORT_FULL_ETC2_ENCODER
	#define BASISD_SUPPORT_FULL_ETC2_ENCODER 1
#endif
#if defined(BASISD_SUPPORT_BC7) && !BASISD_SUPPORT_BC7
	#ifndef BASISD_SUPPORT_BC7_MODE5
		#define BASISD_SUPPORT_BC7_MODE5 0
	#endif
#endif
#ifndef BASISD_SUPPORT_BC7_MODE5
	#define BASISD_SUPPORT_BC7_MODE5 1
#endif
#ifndef BASISD_SUPPORT_ASTC_HIGHER_OPAQUE_QUALITY
	#ifdef __EMSCRIPTEN__
		#define BASISD_SUPPORT_ASTC_HIGHER_OPAQUE_QUALITY 0
	#else
		#define BASISD_SUPPORT_ASTC_HIGHER_OPAQUE_QUALITY 1
	#endif
#endif

#include <array>
#include <atomic>
#include <cfloat>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace basisu
{
	namespace
	{
		struct det_digest
		{
			std::string m_sha256; // 64 lowercase hex chars
			uint32_t m_adler32 = 0;

			bool operator==(const det_digest& rhs) const
			{
				return (m_adler32 == rhs.m_adler32) && (m_sha256 == rhs.m_sha256);
			}
			bool operator!=(const det_digest& rhs) const { return !(*this == rhs); }
		};

		// -----------------------------------------------------------------------------
		// Clean-room NIST FIPS PUB 180-4 SHA-256 implementation
		// (Sections 4.1.2, 4.2.2, 5.1.1, 5.3.3, 6.2.2) with parallel buminiz::mz_adler32.
		// -----------------------------------------------------------------------------
		struct sha256_ctx
		{
			uint32_t m_h[8];
			uint64_t m_total_bytes;
			uint8_t m_buf[64];
			uint32_t m_buf_len;
			uint32_t m_adler32;

			static inline uint32_t rotr32(uint32_t x, uint32_t n)
			{
				return (x >> n) | (x << (32u - n));
			}

			void init()
			{
				// FIPS 180-4 Section 5.3.3 initial hash values H(0)
				m_h[0] = 0x6a09e667u;
				m_h[1] = 0xbb67ae85u;
				m_h[2] = 0x3c6ef372u;
				m_h[3] = 0xa54ff53au;
				m_h[4] = 0x510e527fu;
				m_h[5] = 0x9b05688cu;
				m_h[6] = 0x1f83d9abu;
				m_h[7] = 0x5be0cd19u;
				m_total_bytes = 0;
				m_buf_len = 0;
				memset(m_buf, 0, sizeof(m_buf));
				m_adler32 = MZ_ADLER32_INIT;
			}

			void compress_block(const uint8_t block[64])
			{
				// FIPS 180-4 Section 4.2.2 SHA-256 constants K_0..K_63
				static const uint32_t k[64] =
				{
					0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
					0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
					0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
					0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
					0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
					0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
					0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
					0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
				};

				uint32_t w[64];
				for (uint32_t i = 0; i < 16; i++)
				{
					w[i] = ((uint32_t)block[i * 4 + 0] << 24) |
					       ((uint32_t)block[i * 4 + 1] << 16) |
					       ((uint32_t)block[i * 4 + 2] << 8) |
					       ((uint32_t)block[i * 4 + 3]);
				}
				for (uint32_t i = 16; i < 64; i++)
				{
					const uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
					const uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
					w[i] = w[i - 16] + s0 + w[i - 7] + s1;
				}

				uint32_t a = m_h[0], b = m_h[1], c = m_h[2], d = m_h[3];
				uint32_t e = m_h[4], f = m_h[5], g = m_h[6], h = m_h[7];

				for (uint32_t i = 0; i < 64; i++)
				{
					const uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
					const uint32_t ch = (e & f) ^ ((~e) & g);
					const uint32_t temp1 = h + S1 + ch + k[i] + w[i];
					const uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
					const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
					const uint32_t temp2 = S0 + maj;

					h = g;
					g = f;
					f = e;
					e = d + temp1;
					d = c;
					c = b;
					b = a;
					a = temp1 + temp2;
				}

				m_h[0] += a;
				m_h[1] += b;
				m_h[2] += c;
				m_h[3] += d;
				m_h[4] += e;
				m_h[5] += f;
				m_h[6] += g;
				m_h[7] += h;
			}

			void update(const void* pData, size_t len)
			{
				if ((len == 0) || !pData)
					return;
				update_sha256_only(pData, len);
				m_adler32 = static_cast<uint32_t>(buminiz::mz_adler32(m_adler32, static_cast<const unsigned char*>(pData), len));
			}

			void update_u32_le(uint32_t v)
			{
				const uint8_t b[4] =
				{
					static_cast<uint8_t>(v & 0xFFu),
					static_cast<uint8_t>((v >> 8) & 0xFFu),
					static_cast<uint8_t>((v >> 16) & 0xFFu),
					static_cast<uint8_t>((v >> 24) & 0xFFu)
				};
				update(b, 4);
			}

			void update_u64_le(uint64_t v)
			{
				update_u32_le(static_cast<uint32_t>(v & 0xFFFFFFFFu));
				update_u32_le(static_cast<uint32_t>(v >> 32));
			}

			void update_f32_le(float f)
			{
				uint32_t bits = 0;
				memcpy(&bits, &f, sizeof(bits));
				update_u32_le(bits);
			}

			void update_f64_le(double d)
			{
				uint64_t bits = 0;
				memcpy(&bits, &d, sizeof(bits));
				update_u64_le(bits);
			}

			uint32_t adler32() const
			{
				return m_adler32;
			}

			// Destructive finalization (SHA-256 only): appends SHA-256 padding and length bits to *this
			// without feeding padding into m_adler32. Do not call update() or final_hex*() again on this
			// context without re-calling init().
			std::string final_hex_in_place()
			{
				const uint64_t total_bits = m_total_bytes * 8ULL;
				uint8_t pad = 0x80u;
				update_sha256_only(&pad, 1);
				uint8_t zero[64] = {};
				if (m_buf_len > 56)
				{
					update_sha256_only(zero, 64u - m_buf_len);
				}
				if (m_buf_len < 56)
				{
					update_sha256_only(zero, 56u - m_buf_len);
				}
				uint8_t len_be[8];
				for (uint32_t i = 0; i < 8; i++)
					len_be[i] = static_cast<uint8_t>((total_bits >> (56u - i * 8u)) & 0xFFu);
				update_sha256_only(len_be, 8);

				static const char hex_chars[17] = "0123456789abcdef";
				std::string out(64, '0');
				for (uint32_t i = 0; i < 8; i++)
				{
					const uint32_t w = m_h[i];
					out[i * 8 + 0] = hex_chars[(w >> 28) & 0xFu];
					out[i * 8 + 1] = hex_chars[(w >> 24) & 0xFu];
					out[i * 8 + 2] = hex_chars[(w >> 20) & 0xFu];
					out[i * 8 + 3] = hex_chars[(w >> 16) & 0xFu];
					out[i * 8 + 4] = hex_chars[(w >> 12) & 0xFu];
					out[i * 8 + 5] = hex_chars[(w >> 8) & 0xFu];
					out[i * 8 + 6] = hex_chars[(w >> 4) & 0xFu];
					out[i * 8 + 7] = hex_chars[w & 0xFu];
				}
				return out;
			}

			// Non-destructive finalization: finalizes a copy of *this so repeated final_hex() /
			// final_digest() calls or further update() calls on this context remain well-defined.
			std::string final_hex() const
			{
				sha256_ctx tmp = *this;
				return tmp.final_hex_in_place();
			}

			det_digest final_digest() const
			{
				return det_digest{ final_hex(), m_adler32 };
			}

		private:
			void update_sha256_only(const void* pData, size_t len)
			{
				const uint8_t* p = static_cast<const uint8_t*>(pData);
				m_total_bytes += len;
				while (len > 0)
				{
					if ((m_buf_len == 0) && (len >= 64))
					{
						compress_block(p);
						p += 64;
						len -= 64;
					}
					else
					{
						const size_t take = (len < (size_t)(64u - m_buf_len)) ? len : (size_t)(64u - m_buf_len);
						memcpy(m_buf + m_buf_len, p, take);
						m_buf_len += static_cast<uint32_t>(take);
						p += take;
						len -= take;
						if (m_buf_len == 64)
						{
							compress_block(m_buf);
							m_buf_len = 0;
						}
					}
				}
			}
		};

		det_digest hash_bytes(const void* pData, size_t len)
		{
			sha256_ctx ctx;
			ctx.init();
			ctx.update(pData, len);
			const uint32_t adler = ctx.adler32();
			return det_digest{ ctx.final_hex_in_place(), adler };
		}

		bool verify_hash_self_test()
		{
			const struct { const char* msg; const char* hex; uint32_t adler32; } vecs[] =
			{
				{ "", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", 0x00000001u },
				{ "abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", 0x024d0127u },
				{ "Wikipedia", nullptr, 0x11e60398u },
				{ "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", 0x807416f9u }
			};
			for (const auto& v : vecs)
			{
				const size_t msg_len = strlen(v.msg);
				const det_digest got = hash_bytes(v.msg, msg_len);
				if (v.hex && (got.m_sha256 != v.hex))
				{
					error_printf("-test_determinism INTERNAL ERROR: SHA-256 self-test failed on \"%s\" (expected %s, got %s)\n",
						v.msg, v.hex, got.m_sha256.c_str());
					return false;
				}
				if (got.m_adler32 != v.adler32)
				{
					error_printf("-test_determinism INTERNAL ERROR: Adler-32 self-test failed on \"%s\" (expected 0x%08x, got 0x%08x)\n",
						v.msg, v.adler32, got.m_adler32);
					return false;
				}
			}

			// Verify non-destructive final_hex() / final_digest() const and parallel Adler-32 tracking:
			// repeated calls through a const ref must be idempotent, update(nullptr, 0) before or after
			// data must NEVER reset m_adler32, final_hex_in_place() padding must NEVER feed into m_adler32,
			// and subsequent update() calls must continue cleanly across <56, 56, and 112-byte states.
			{
				sha256_ctx ctx;
				ctx.init();
				const sha256_ctx& cctx = ctx;
				ctx.update(nullptr, 0);
				if (cctx.adler32() != MZ_ADLER32_INIT)
				{
					error_printf("-test_determinism INTERNAL ERROR: Adler-32 init/empty update failed (got 0x%08x)\n", cctx.adler32());
					return false;
				}
				ctx.update("abc", 3);
				ctx.update(nullptr, 0); // Must NOT reset m_adler32 to MZ_ADLER32_INIT!
				const uint32_t adler_abc = vecs[1].adler32;
				const std::string h1 = cctx.final_hex();
				const std::string h2 = cctx.final_hex();
				const det_digest d1 = cctx.final_digest();
				const det_digest d2 = cctx.final_digest();
				if ((h1 != vecs[1].hex) || (h2 != vecs[1].hex) ||
					(d1.m_sha256 != vecs[1].hex) || (d2.m_sha256 != vecs[1].hex) ||
					(d1.m_adler32 != adler_abc) || (d2.m_adler32 != adler_abc) ||
					(cctx.adler32() != adler_abc))
				{
					error_printf("-test_determinism INTERNAL ERROR: SHA-256/Adler-32 non-destructive finalization failed on \"abc\" (h1=%s, h2=%s, adler=0x%08x, expected_adler=0x%08x)\n",
						h1.c_str(), h2.c_str(), cctx.adler32(), adler_abc);
					return false;
				}
				// Verify destructive final_hex_in_place() does NOT feed SHA-256 padding into m_adler32.
				{
					sha256_ctx copy = ctx;
					const std::string h_in_place = copy.final_hex_in_place();
					if ((h_in_place != vecs[1].hex) || (copy.adler32() != adler_abc))
					{
						error_printf("-test_determinism INTERNAL ERROR: final_hex_in_place() corrupted Adler-32 (got 0x%08x, expected 0x%08x)\n",
							copy.adler32(), adler_abc);
						return false;
					}
				}

				const char* p56 = vecs[3].msg;
				const char* pRest = p56 + 3; // "dbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq" (53 bytes; total 56)
				ctx.update(pRest, strlen(pRest));
				ctx.update(nullptr, 0);
				const uint32_t adler_56_ref = vecs[3].adler32;
				const det_digest d3 = cctx.final_digest();
				const det_digest d4 = cctx.final_digest();
				if ((d3.m_sha256 != vecs[3].hex) || (d4.m_sha256 != vecs[3].hex) ||
					(d3.m_adler32 != adler_56_ref) || (d4.m_adler32 != adler_56_ref) ||
					(cctx.adler32() != adler_56_ref))
				{
					error_printf("-test_determinism INTERNAL ERROR: post-finalization 56-byte update() failed (h3=%s, expected=%s, adler=0x%08x, expected_adler=0x%08x)\n",
						d3.m_sha256.c_str(), vecs[3].hex, cctx.adler32(), adler_56_ref);
					return false;
				}

				// Extend past a full 64-byte compressed block (total 112 bytes) and verify non-initial m_h[] and Adler-32 state.
				ctx.update(p56, strlen(p56));
				const std::string combined = std::string(p56) + p56;
				const det_digest d5 = cctx.final_digest();
				const det_digest d6 = cctx.final_digest();
				const det_digest d_ref = hash_bytes(combined.data(), combined.size());
				const uint32_t adler_112_ref = 0x07822df1u;
				if ((d5 != d_ref) || (d6 != d_ref) || (d5.m_adler32 != adler_112_ref) || (cctx.adler32() != adler_112_ref))
				{
					error_printf("-test_determinism INTERNAL ERROR: multi-block 112-byte final_digest() failed (h5=%s, expected=%s, adler=0x%08x, expected_adler=0x%08x)\n",
						d5.m_sha256.c_str(), d_ref.m_sha256.c_str(), d5.m_adler32, adler_112_ref);
					return false;
				}
			}
			return true;
		}

		// -----------------------------------------------------------------------------
		// Golden table schema & inclusion
		// -----------------------------------------------------------------------------
		struct det_golden_entry
		{
			const char* m_pName;
			const char* m_pSimd_sha256;
			uint32_t m_simd_adler32;
			const char* m_pScalar_sha256; // nullptr when identical to SIMD digest (SHA-256 + Adler-32)
			uint32_t m_scalar_adler32;    // 0 when m_pScalar_sha256 == nullptr
		};

#include "basisu_determinism_goldens.inl"

		// -----------------------------------------------------------------------------
		// Counting transcoder job pool adapter (verifies MT transcoding genuinely runs)
		// -----------------------------------------------------------------------------
		class det_counting_transcoder_job_pool : public transcoder_job_pool_adapter
		{
		public:
			explicit det_counting_transcoder_job_pool(job_pool& jp) : transcoder_job_pool_adapter(jp) { }

			virtual void queue_task(job_group_handle h, job_task_func_ptr pTask, void* pData, uint32_t task_index) noexcept override
			{
				m_queued.fetch_add(1, std::memory_order_relaxed);
				transcoder_job_pool_adapter::queue_task(h, pTask, pData, task_index);
			}

			void reset() { m_queued.store(0, std::memory_order_relaxed); }
			uint64_t get_queued() const { return m_queued.load(std::memory_order_relaxed); }

		private:
			std::atomic<uint64_t> m_queued{ 0 };
		};

		// -----------------------------------------------------------------------------
		// Pure integer + basic IEEE-754 (+ - * / sqrtf) procedural image helpers
		// ZERO libm transcendentals (no sinf/cosf/powf/expf) -> 100% OS-independent!
		// -----------------------------------------------------------------------------
		static inline float det_clampf(float v, float lo, float hi)
		{
			return (v < lo) ? lo : ((v > hi) ? hi : v);
		}

		static inline float det_lerpf(float a, float b, float t)
		{
			return a + (b - a) * t;
		}

		static inline uint8_t det_f_to_u8(float v)
		{
			const float c = det_clampf(v, 0.0f, 255.0f);
			return static_cast<uint8_t>(static_cast<int>(c + 0.5f));
		}

		// 64x64 realistic compressible RGB scene (alpha = 255 everywhere):
		// sunset gradient sky, olive-slate terrain, anti-aliased shaded sphere,
		// brick architectural building with diagonal gable roof & glowing cyan/amber windows,
		// tiled stone/slate foreground with subtle deterministic per-tile tint, fine weave patch.
		image make_img_rgb64()
		{
			const uint32_t W = 64, H = 64;
			image img(W, H);

			// Deterministic subtle per-tile tints for the tiled floor
			basisu::rand tile_rng(0xD3700001u);
			int tile_dr[64], tile_dg[64], tile_db[64];
			for (uint32_t i = 0; i < 64; i++)
			{
				tile_dr[i] = tile_rng.irand(-8, 8);
				tile_dg[i] = tile_rng.irand(-8, 8);
				tile_db[i] = tile_rng.irand(-8, 8);
			}

			for (uint32_t y = 0; y < H; y++)
			{
				for (uint32_t x = 0; x < W; x++)
				{
					float r = 0.0f, g = 0.0f, b = 0.0f;

					// 1. Background sky (y < 40) and muted ground (y >= 40)
					if (y < 40)
					{
						const float t = static_cast<float>(y) / 39.0f;
						const float t2 = t * t;
						r = det_lerpf(24.0f, 236.0f, t2);
						g = det_lerpf(54.0f, 150.0f, t);
						b = det_lerpf(132.0f, 88.0f, t);
						// Subtle horizontal warm sunset cloud band near y=24..31
						const float cy = (static_cast<float>(y) - 27.5f) / 4.5f;
						const float cx = (static_cast<float>(x) - 30.0f) / 22.0f;
						const float cd2 = cx * cx + cy * cy;
						if (cd2 < 1.0f)
						{
							const float w = (1.0f - cd2) * (1.0f - cd2) * 0.45f;
							r = det_lerpf(r, 250.0f, w);
							g = det_lerpf(g, 206.0f, w);
							b = det_lerpf(b, 152.0f, w);
						}
					}
					else
					{
						const float t = static_cast<float>(y - 40) / 23.0f;
						r = det_lerpf(62.0f, 34.0f, t);
						g = det_lerpf(84.0f, 46.0f, t);
						b = det_lerpf(54.0f, 56.0f, t);
					}

					// 2. Repeating tiled foreground floor (y >= 46)
					if (y >= 46)
					{
						const uint32_t ty = (y - 46) / 6;
						const uint32_t tx = (x + (ty & 1u) * 4u) / 8;
						const uint32_t lx = (x + (ty & 1u) * 4u) % 8;
						const uint32_t ly = (y - 46) % 6;
						const uint32_t tid = (ty * 9u + tx) & 63u;
						const bool alt = ((tx + ty) & 1u) != 0;
						if ((lx == 0) || (ly == 0))
						{
							r = 38.0f;
							g = 40.0f;
							b = 44.0f;
						}
						else
						{
							const float shade = 0.88f + 0.04f * static_cast<float>(ly);
							r = (alt ? 148.0f : 92.0f) * shade + static_cast<float>(tile_dr[tid]);
							g = (alt ? 132.0f : 108.0f) * shade + static_cast<float>(tile_dg[tid]);
							b = (alt ? 112.0f : 126.0f) * shade + static_cast<float>(tile_db[tid]);
						}
					}

					// 3. Architectural brick building + diagonal gable roof (x in [34..59], y in [14..45])
					if ((x >= 34) && (x <= 59) && (y >= 14) && (y <= 45))
					{
						const int dx_roof = static_cast<int>(x) - 47;
						const int abs_dx = (dx_roof < 0) ? -dx_roof : dx_roof;
						const int roof_y = 14 + (abs_dx * 2) / 3;
						if (static_cast<int>(y) >= roof_y)
						{
							if (static_cast<int>(y) < roof_y + 3)
							{
								// Crisp dark slate roof trim
								r = 44.0f;
								g = 48.0f;
								b = 64.0f;
							}
							else if (y < 23)
							{
								// Gable upper wall
								r = 198.0f - static_cast<float>(abs_dx) * 1.5f;
								g = 176.0f - static_cast<float>(abs_dx) * 1.2f;
								b = 148.0f - static_cast<float>(abs_dx) * 1.0f;
							}
							else
							{
								// Warm brick wall with repeating 4x2 brick mortar pattern
								const uint32_t row = (y - 23) / 3;
								const uint32_t bx = (x - 34 + (row & 1u) * 3u) % 6;
								const uint32_t by = (y - 23) % 3;
								if ((bx == 0) || (by == 0))
								{
									r = 128.0f;
									g = 116.0f;
									b = 104.0f;
								}
								else
								{
									const float grad = static_cast<float>(x - 34) * 0.7f;
									r = 176.0f - grad * 0.6f;
									g = 82.0f + ((row & 1u) ? 6.0f : 0.0f);
									b = 62.0f + grad * 0.3f;
								}

								// Two glowing windows with 1px dark frames
								const bool in_w1 = (x >= 37) && (x <= 44) && (y >= 27) && (y <= 36);
								const bool in_w2 = (x >= 49) && (x <= 56) && (y >= 27) && (y <= 36);
								if (in_w1 || in_w2)
								{
									const uint32_t wx = in_w1 ? (x - 37) : (x - 49);
									const uint32_t wy = y - 27;
									if ((wx == 0) || (wx == 7) || (wy == 0) || (wy == 9) || (wx == 4) || (wy == 5))
									{
										r = 32.0f; g = 34.0f; b = 42.0f;
									}
									else if (in_w1)
									{
										// Glowing cyan-teal glass gradient
										r = 72.0f + static_cast<float>(wx) * 6.0f;
										g = 204.0f + static_cast<float>(wy) * 3.0f;
										b = 232.0f;
									}
									else
									{
										// Warm amber glass gradient
										r = 248.0f;
										g = 196.0f + static_cast<float>(wy) * 4.0f;
										b = 76.0f + static_cast<float>(wx) * 8.0f;
									}
								}
							}
						}
					}

					// 4. Anti-aliased shaded coral/gold sphere at (18.5, 18.5), radius 13.5
					{
						const float sx = (static_cast<float>(x) + 0.5f) - 18.5f;
						const float sy = (static_cast<float>(y) + 0.5f) - 18.5f;
						const float dist = sqrtf(sx * sx + sy * sy);
						const float rad = 13.5f;
						if (dist < rad + 1.0f)
						{
							const float cov = det_clampf(rad + 0.5f - dist, 0.0f, 1.0f);
							const float nx = det_clampf(sx / rad, -1.0f, 1.0f);
							const float ny = det_clampf(sy / rad, -1.0f, 1.0f);
							const float nz2 = 1.0f - nx * nx - ny * ny;
							const float nz = (nz2 > 0.0f) ? sqrtf(nz2) : 0.0f;

							// Normalized directional light (-0.48, -0.56, 0.6752777)
							const float ldot = det_clampf(nx * (-0.48f) + ny * (-0.56f) + nz * 0.6752777f, 0.0f, 1.0f);
							// Half-vector specular (pure multiplication, no powf!)
							const float hx = -0.262f, hy = -0.306f, hz = 0.915f;
							const float hdot = det_clampf(nx * hx + ny * hy + nz * hz, 0.0f, 1.0f);
							const float spec2 = hdot * hdot;
							const float spec4 = spec2 * spec2;
							const float spec8 = spec4 * spec4;

							const float amb = 0.16f + 0.10f * (0.5f - 0.5f * ny);
							const float sr = (amb + 0.84f * ldot) * 232.0f + spec8 * 195.0f;
							const float sg = (amb + 0.84f * ldot) * 124.0f + spec8 * 205.0f;
							const float sb = (amb + 0.84f * ldot) * 78.0f + spec8 * 180.0f;

							r = det_lerpf(r, sr, cov);
							g = det_lerpf(g, sg, cov);
							b = det_lerpf(b, sb, cov);
						}
					}

					// 5. Fine detail fabric/weave patch (x in [4..17], y in [48..61])
					if ((x >= 4) && (x <= 17) && (y >= 48) && (y <= 61))
					{
						if ((x == 4) || (x == 17) || (y == 48) || (y == 61))
						{
							r = 28.0f; g = 46.0f; b = 52.0f;
						}
						else
						{
							const bool weave = (((x >> 1) + (y >> 1)) & 1u) != 0;
							const bool fine = ((x + y) & 1u) != 0;
							const float base_r = weave ? 196.0f : 62.0f;
							const float base_g = weave ? 218.0f : 148.0f;
							const float base_b = weave ? 204.0f : 156.0f;
							const float delta = fine ? 14.0f : -14.0f;
							r = base_r + delta;
							g = base_g + delta;
							b = base_b + delta;
						}
					}

					img(x, y) = color_rgba(det_f_to_u8(r), det_f_to_u8(g), det_f_to_u8(b), 255);
				}
			}
			return img;
		}

		// 64x64 realistic compressible RGBA scene:
		//   Top-left  [0..31,  0..31]: 100% FULLY OPAQUE (A = 255) -> 64 opaque 4x4 blocks for BC7ExactOpaqueAlpha!
		//   Top-right [32..63, 0..31]: smooth radial+linear translucent alpha gradient (A = 16..248)
		//   Bot-left  [0..31,  32..63]: crisp alpha cutout emblem (A = 0 / 255 + 1px AA edge)
		//   Bot-right [32..63, 32..63]: translucent stained-glass panes (A = 64/128/192/240) + opaque mullions
		image make_img_rgba64()
		{
			const uint32_t W = 64, H = 64;
			image img(W, H);

			for (uint32_t y = 0; y < H; y++)
			{
				for (uint32_t x = 0; x < W; x++)
				{
					float r = 0.0f, g = 0.0f, b = 0.0f, a = 255.0f;

					if ((x < 32) && (y < 32))
					{
						// Top-left quadrant: strictly A = 255 everywhere!
						const float fx = static_cast<float>(x) / 31.0f;
						const float fy = static_cast<float>(y) / 31.0f;
						r = det_lerpf(36.0f, 118.0f, fx);
						g = det_lerpf(68.0f, 168.0f, fy);
						b = det_lerpf(142.0f, 84.0f, fx * 0.5f + fy * 0.5f);

						// Diagonal bright ochre ribbon
						const int diag = static_cast<int>(x) - static_cast<int>(y);
						if ((diag >= -3) && (diag <= 3))
						{
							r = 236.0f; g = 184.0f; b = 62.0f;
						}

						// Shaded opaque ruby sphere at (15.5, 15.5) radius 9.5
						const float sx = (static_cast<float>(x) + 0.5f) - 15.5f;
						const float sy = (static_cast<float>(y) + 0.5f) - 15.5f;
						const float d = sqrtf(sx * sx + sy * sy);
						if (d < 10.5f)
						{
							const float cov = det_clampf(10.0f - d, 0.0f, 1.0f);
							const float nx = det_clampf(sx / 9.5f, -1.0f, 1.0f);
							const float ny = det_clampf(sy / 9.5f, -1.0f, 1.0f);
							const float nz2 = 1.0f - nx * nx - ny * ny;
							const float nz = (nz2 > 0.0f) ? sqrtf(nz2) : 0.0f;
							const float l = det_clampf(-0.45f * nx - 0.55f * ny + 0.7035624f * nz, 0.0f, 1.0f);
							r = det_lerpf(r, 42.0f + 206.0f * l, cov);
							g = det_lerpf(g, 26.0f + 92.0f * l, cov);
							b = det_lerpf(b, 54.0f + 132.0f * l, cov);
						}
						a = 255.0f;
					}
					else if ((x >= 32) && (y < 32))
					{
						// Top-right quadrant: smooth radial + linear alpha gradient
						const float lx = static_cast<float>(x - 32) / 31.0f;
						const float ly = static_cast<float>(y) / 31.0f;
						const float sx = (static_cast<float>(x - 32) + 0.5f) - 16.0f;
						const float sy = (static_cast<float>(y) + 0.5f) - 16.0f;
						const float dist = sqrtf(sx * sx + sy * sy) / 15.0f;
						const float glow = det_clampf(1.0f - dist, 0.0f, 1.0f);

						r = det_lerpf(56.0f, 198.0f, lx) + glow * 48.0f;
						g = det_lerpf(192.0f, 88.0f, ly) + glow * 52.0f;
						b = det_lerpf(144.0f, 226.0f, lx * 0.5f + ly * 0.5f);
						a = det_lerpf(16.0f, 248.0f, det_clampf(glow * 0.75f + lx * 0.35f, 0.0f, 1.0f));
					}
					else if ((x < 32) && (y >= 32))
					{
						// Bottom-left quadrant: crisp diamond + cross alpha cutout emblem
						const float cx = (static_cast<float>(x) + 0.5f) - 16.0f;
						const float cy = (static_cast<float>(y - 32) + 0.5f) - 16.0f;
						const float ax = fabsf(cx);
						const float ay = fabsf(cy);
						const float diamond_d = (ax + ay) - 12.5f;
						const float bar_h = (ay - 3.5f > ax - 13.5f) ? (ay - 3.5f) : (ax - 13.5f);
						const float bar_v = (ax - 3.5f > ay - 13.5f) ? (ax - 3.5f) : (ay - 13.5f);
						float sdf = (diamond_d < bar_h) ? diamond_d : bar_h;
						if (bar_v < sdf) sdf = bar_v;

						r = 224.0f - ax * 5.0f;
						g = 178.0f - ay * 4.0f;
						b = 58.0f + (ax + ay) * 4.5f;
						// Inner contrasting core
						if ((ax < 5.0f) && (ay < 5.0f))
						{
							r = 52.0f; g = 148.0f; b = 88.0f;
						}
						a = det_clampf(0.5f - sdf, 0.0f, 1.0f) * 255.0f;
					}
					else
					{
						// Bottom-right quadrant: stained-glass panes with distinct translucent alphas
						const uint32_t lx = x - 32;
						const uint32_t ly = y - 32;
						if ((lx <= 1) || (lx >= 30) || (ly <= 1) || (ly >= 30) || (lx == 15) || (lx == 16) || (ly == 15) || (ly == 16))
						{
							r = 42.0f; g = 38.0f; b = 46.0f; a = 255.0f;
						}
						else
						{
							const uint32_t px = (lx > 16) ? 1u : 0u;
							const uint32_t py = (ly > 16) ? 1u : 0u;
							const uint32_t pane = py * 2u + px;
							const float gx = static_cast<float>(lx & 15u) / 15.0f;
							const float gy = static_cast<float>(ly & 15u) / 15.0f;
							switch (pane)
							{
							case 0: r = 232.0f - gx * 40.0f; g = 92.0f + gy * 44.0f;  b = 76.0f;               a = 64.0f;  break;
							case 1: r = 74.0f + gx * 36.0f;  g = 196.0f - gy * 36.0f; b = 128.0f + gy * 30.0f; a = 128.0f; break;
							case 2: r = 82.0f;               g = 132.0f + gx * 48.0f; b = 238.0f - gy * 36.0f; a = 192.0f; break;
							default: r = 216.0f - gy * 30.0f; g = 188.0f + gx * 30.0f; b = 88.0f + gy * 42.0f; a = 240.0f; break;
							}
						}
					}

					const uint8_t a8 = ((x < 32) && (y < 32)) ? 255u : det_f_to_u8(a);
					img(x, y) = color_rgba(det_f_to_u8(r), det_f_to_u8(g), det_f_to_u8(b), a8);
				}
			}
			return img;
		}

		// 59x53 non-pow2, non-div4 compressible RGBA scene (exercises odd mip chains & edge padding)
		image make_img_np2_rgba()
		{
			const uint32_t W = 59, H = 53;
			image img(W, H);

			for (uint32_t y = 0; y < H; y++)
			{
				for (uint32_t x = 0; x < W; x++)
				{
					const float fx = static_cast<float>(x) / static_cast<float>(W - 1);
					const float fy = static_cast<float>(y) / static_cast<float>(H - 1);

					float r = det_lerpf(48.0f, 214.0f, fx * 0.7f + fy * 0.3f);
					float g = det_lerpf(112.0f, 196.0f, fy);
					float b = det_lerpf(188.0f, 72.0f, fx);
					float a = 255.0f;

					// Crisp tilted striped banner
					const int band = static_cast<int>(x) + static_cast<int>(y) * 2;
					if ((band >= 48) && (band <= 78))
					{
						const bool stripe = (((band - 48) / 5) & 1) != 0;
						r = stripe ? 242.0f : 42.0f;
						g = stripe ? 228.0f : 72.0f;
						b = stripe ? 186.0f : 118.0f;
					}

					// Anti-aliased shaded disc at (20.5, 19.5), radius 11.5
					const float sx = (static_cast<float>(x) + 0.5f) - 20.5f;
					const float sy = (static_cast<float>(y) + 0.5f) - 19.5f;
					const float d = sqrtf(sx * sx + sy * sy);
					if (d < 12.5f)
					{
						const float cov = det_clampf(12.0f - d, 0.0f, 1.0f);
						const float nx = det_clampf(sx / 11.5f, -1.0f, 1.0f);
						const float ny = det_clampf(sy / 11.5f, -1.0f, 1.0f);
						const float nz2 = 1.0f - nx * nx - ny * ny;
						const float nz = (nz2 > 0.0f) ? sqrtf(nz2) : 0.0f;
						const float l = det_clampf(-0.4f * nx - 0.5f * ny + 0.7681146f * nz, 0.0f, 1.0f);
						r = det_lerpf(r, 40.0f + 190.0f * l, cov);
						g = det_lerpf(g, 180.0f * l + 44.0f, cov);
						b = det_lerpf(b, 84.0f * l + 36.0f, cov);
					}

					// Translucent fade on right/bottom edges
					if ((x >= 44) || (y >= 40))
					{
						const float ex = (x >= 44) ? (1.0f - static_cast<float>(x - 44) / 15.0f) : 1.0f;
						const float ey = (y >= 40) ? (1.0f - static_cast<float>(y - 40) / 13.0f) : 1.0f;
						a = det_clampf(ex * ey, 0.08f, 1.0f) * 255.0f;
					}

					img(x, y) = color_rgba(det_f_to_u8(r), det_f_to_u8(g), det_f_to_u8(b), det_f_to_u8(a));
				}
			}
			return img;
		}

		// 64x64 realistic compressible HDR scene (linear RGB in nits: ~0.01..400.0, A = 1.0f):
		// dark twilight sky & terrain, bright glowing sun disc + halo, metallic shaded sphere with
		// specular highlight, dark building with emissive neon window strips. Pure + - * / sqrtf!
		imagef make_img_hdr64()
		{
			const uint32_t W = 64, H = 64;
			imagef img(W, H);

			for (uint32_t y = 0; y < H; y++)
			{
				for (uint32_t x = 0; x < W; x++)
				{
					float r = 0.0f, g = 0.0f, b = 0.0f;

					// 1. Twilight sky (y < 38: 0.02..1.6 nits) and shadowed terrain (y >= 38: 0.01..0.09 nits)
					if (y < 38)
					{
						const float t = static_cast<float>(y) / 37.0f;
						const float t2 = t * t;
						r = det_lerpf(0.020f, 1.450f, t2);
						g = det_lerpf(0.045f, 0.480f, t2);
						b = det_lerpf(0.160f, 0.140f, t);
					}
					else
					{
						const float t = static_cast<float>(y - 38) / 25.0f;
						r = det_lerpf(0.075f, 0.014f, t);
						g = det_lerpf(0.065f, 0.016f, t);
						b = det_lerpf(0.055f, 0.022f, t);
					}

					// 2. Bright glowing sun + rational halo centered at (19.5, 17.5)
					{
						const float dx = (static_cast<float>(x) + 0.5f) - 19.5f;
						const float dy = (static_cast<float>(y) + 0.5f) - 17.5f;
						const float r2 = dx * dx + dy * dy;
						// Smooth halo across whole sky
						const float halo = 18.0f / (1.0f + r2 * 0.08f);
						r += halo * 1.15f;
						g += halo * 0.72f;
						b += halo * 0.34f;
						// Intense sun disc core (radius 5.5, up to ~380 nits)
						const float dist = sqrtf(r2);
						if (dist < 6.5f)
						{
							const float cov = det_clampf(6.0f - dist, 0.0f, 1.0f);
							const float core = 1.0f / (1.0f + r2 * 0.035f);
							r = det_lerpf(r, 380.0f * core, cov);
							g = det_lerpf(g, 290.0f * core, cov);
							b = det_lerpf(b, 165.0f * core, cov);
						}
					}

					// 3. Dark building silhouette + emissive window strips (x in [6..28], y in [40..59])
					if ((x >= 6) && (x <= 28) && (y >= 40) && (y <= 59))
					{
						r = 0.035f; g = 0.040f; b = 0.052f;
						const uint32_t lx = x - 6;
						const uint32_t ly = y - 40;
						if ((lx >= 2) && (lx <= 20) && ((ly == 3) || (ly == 4) || (ly == 9) || (ly == 10) || (ly == 15) || (ly == 16)))
						{
							if ((lx % 5) != 4)
							{
								const uint32_t row_id = ly / 6;
								if (row_id == 0) { r = 64.0f; g = 38.0f; b = 8.0f; }
								else if (row_id == 1) { r = 12.0f; g = 54.0f; b = 78.0f; }
								else { r = 72.0f; g = 18.0f; b = 52.0f; }
							}
						}
					}

					// 4. Shaded metallic sphere at (45.5, 29.5), radius 12.0 (mid-tones + 120-nit specular)
					{
						const float sx = (static_cast<float>(x) + 0.5f) - 45.5f;
						const float sy = (static_cast<float>(y) + 0.5f) - 29.5f;
						const float dist = sqrtf(sx * sx + sy * sy);
						const float rad = 12.0f;
						if (dist < rad + 1.0f)
						{
							const float cov = det_clampf(rad + 0.5f - dist, 0.0f, 1.0f);
							const float nx = det_clampf(sx / rad, -1.0f, 1.0f);
							const float ny = det_clampf(sy / rad, -1.0f, 1.0f);
							const float nz2 = 1.0f - nx * nx - ny * ny;
							const float nz = (nz2 > 0.0f) ? sqrtf(nz2) : 0.0f;

							// Light toward the sun at upper-left
							const float ldot = det_clampf(-0.60f * nx - 0.45f * ny + 0.6614378f * nz, 0.0f, 1.0f);
							const float hdot = det_clampf(-0.34f * nx - 0.26f * ny + 0.9037699f * nz, 0.0f, 1.0f);
							const float h2 = hdot * hdot;
							const float h4 = h2 * h2;
							const float h12 = h4 * h4 * h4;

							const float sr = 0.08f + 2.20f * ldot + 125.0f * h12;
							const float sg = 0.10f + 1.55f * ldot + 115.0f * h12;
							const float sb = 0.14f + 0.95f * ldot + 95.0f * h12;

							r = det_lerpf(r, sr, cov);
							g = det_lerpf(g, sg, cov);
							b = det_lerpf(b, sb, cov);
						}
					}

					img(x, y).set(r, g, b, 1.0f);
				}
			}
			return img;
		}

		det_digest hash_image_ldr(const image& img)
		{
			sha256_ctx ctx;
			ctx.init();
			ctx.update_u32_le(img.get_width());
			ctx.update_u32_le(img.get_height());
			for (uint32_t y = 0; y < img.get_height(); y++)
				ctx.update(&img(0, y), static_cast<size_t>(img.get_width()) * 4u);
			return ctx.final_digest();
		}

		det_digest hash_image_hdr(const imagef& img)
		{
			sha256_ctx ctx;
			ctx.init();
			ctx.update_u32_le(img.get_width());
			ctx.update_u32_le(img.get_height());
			for (uint32_t y = 0; y < img.get_height(); y++)
			{
				for (uint32_t x = 0; x < img.get_width(); x++)
				{
					const vec4F& p = img(x, y);
					ctx.update_f32_le(p[0]);
					ctx.update_f32_le(p[1]);
					ctx.update_f32_le(p[2]);
					ctx.update_f32_le(p[3]);
				}
			}
			return ctx.final_digest();
		}

		// -----------------------------------------------------------------------------
		// Runner context (handles check mode + regen mode + failure accounting)
		// -----------------------------------------------------------------------------
		struct det_result_row
		{
			std::string m_name;
			det_digest m_digest;
		};

		struct det_existing_row
		{
			det_digest m_simd;
			bool m_has_simd_adler32 = false;
			bool m_has_scalar = false;
			det_digest m_scalar;
			bool m_has_scalar_adler32 = false;
		};

		bool parse_hex_u32_field(const char* pStart, const char* pLimit, uint32_t& out_val)
		{
			if (!pStart)
				return false;
			const char* p = pStart;
			while ((!pLimit || (p < pLimit)) && *p && ((*p == ' ') || (*p == '\t') || (*p == ',')))
				p++;
			if ((pLimit && (p + 2 > pLimit)) || !p[0] || !p[1])
				return false;
			if ((p[0] != '0') || ((p[1] != 'x') && (p[1] != 'X')))
				return false;
			p += 2;
			uint32_t val = 0;
			uint32_t digits = 0;
			while ((!pLimit || (p < pLimit)) && *p)
			{
				const char c = *p;
				uint32_t d = 0;
				if ((c >= '0') && (c <= '9')) d = static_cast<uint32_t>(c - '0');
				else if ((c >= 'a') && (c <= 'f')) d = static_cast<uint32_t>(10 + (c - 'a'));
				else if ((c >= 'A') && (c <= 'F')) d = static_cast<uint32_t>(10 + (c - 'A'));
				else break;
				if (digits >= 8)
					return false;
				val = (val << 4) | d;
				digits++;
				p++;
			}
			if (digits == 0)
				return false;
			// Allow optional unsigned literal suffix 'u'/'U', followed by valid delimiter or end of slice.
			if ((!pLimit || (p < pLimit)) && ((*p == 'u') || (*p == 'U')))
				p++;
			if ((!pLimit || (p < pLimit)) && *p && (*p != ',') && (*p != ' ') && (*p != '\t') && (*p != '}'))
				return false;
			out_val = val;
			return true;
		}

		// Minimal parser for our own generated .inl file so two-pass regen
		// (1: SIMD regen, 2: -no_simd regen) preserves the SIMD column cleanly.
		void parse_existing_goldens_file(const char* pPath, std::unordered_map<std::string, det_existing_row>& out)
		{
			out.clear();
			if (!pPath || !pPath[0])
				return;
			FILE* pFile = fopen_safe(pPath, "rb");
			if (!pFile)
				return;

			char line[1024];
			while (fgets(line, sizeof(line), pFile))
			{
				// Expected rows:
				//   \t{ "name", "64hex", 0x12345678u, nullptr, 0u },
				//   \t{ "name", "64hex", 0x12345678u, "64hex", 0x9abcdef0u },
				// Require '{' as the first non-whitespace char so comment quotes cannot be misparsed.
				const char* p = line;
				while ((*p == ' ') || (*p == '\t'))
					p++;
				if (*p != '{')
					continue;
				const char* q0 = strchr(p + 1, '"');
				if (!q0) continue;
				const char* q1 = strchr(q0 + 1, '"');
				if (!q1) continue;
				const char* q2 = strchr(q1 + 1, '"');
				if (!q2) continue;
				const char* q3 = strchr(q2 + 1, '"');
				if (!q3) continue;

				std::string name(q0 + 1, static_cast<size_t>(q1 - (q0 + 1)));
				std::string simd_sha(q2 + 1, static_cast<size_t>(q3 - (q2 + 1)));
				if (simd_sha.size() != 64)
					continue;

				det_existing_row row;
				row.m_simd.m_sha256 = std::move(simd_sha);

				const char* q4 = strchr(q3 + 1, '"');
				row.m_has_simd_adler32 = parse_hex_u32_field(q3 + 1, q4, row.m_simd.m_adler32);

				if (q4)
				{
					const char* q5 = strchr(q4 + 1, '"');
					if (q5 && ((q5 - (q4 + 1)) == 64))
					{
						row.m_has_scalar = true;
						row.m_scalar.m_sha256.assign(q4 + 1, 64);
						row.m_has_scalar_adler32 = parse_hex_u32_field(q5 + 1, nullptr, row.m_scalar.m_adler32);
					}
				}
				out[name] = std::move(row);
			}
			fclose(pFile);
		}

		bool can_run_mt_parity(const job_pool& jp)
		{
#if (defined(__wasi__) && !BASISU_WASI_THREADS) || (defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__))
			(void)jp;
			return false;
#else
			return jp.get_total_threads() >= 2;
#endif
		}

		bool codebooks_equal(const basisu::vector<uint_vec>& a, const basisu::vector<uint_vec>& b)
		{
			if (a.size() != b.size())
				return false;
			for (size_t i = 0; i < a.size(); i++)
			{
				if (a[i].size() != b[i].size())
					return false;
				if (!a[i].empty() && (memcmp(a[i].data(), b[i].data(), a[i].size() * sizeof(uint32_t)) != 0))
					return false;
			}
			return true;
		}

		bool buffers_equal(const uint8_vec& a, const uint8_vec& b)
		{
			return (a.size() == b.size()) && (a.empty() || (memcmp(a.data(), b.data(), a.size()) == 0));
		}

		struct det_runner
		{
			bool m_regen = false;
			bool m_simd_active = true;
			bool m_verbose = false;
			uint32_t m_passed = 0;
			uint32_t m_failed = 0;
			uint32_t m_skipped = 0;
			uint32_t m_assert_checks = 0;
			std::unordered_map<std::string, const det_golden_entry*> m_golden_map;
			std::unordered_set<std::string> m_recorded_names;
			std::unordered_set<std::string> m_expected_skipped_names;
			basisu::vector<det_result_row> m_recorded;

			void init_golden_map()
			{
				m_golden_map.clear();
				for (size_t i = 0; i < std::size(g_det_goldens); i++)
				{
					if (g_det_goldens[i].m_pName && g_det_goldens[i].m_pSimd_sha256)
					{
						if (!m_golden_map.emplace(g_det_goldens[i].m_pName, &g_det_goldens[i]).second)
						{
							m_failed++;
							error_printf("  [FAIL] %s: duplicate entry in basisu_determinism_goldens.inl!\n",
								g_det_goldens[i].m_pName);
						}
					}
				}
			}

			void record_expected_skip(const std::string& name)
			{
				m_skipped++;
				m_expected_skipped_names.insert(name);
				if (m_verbose)
				{
					printf("  [SKIP] %-56s (feature disabled)\n", name.c_str());
					fflush(stdout);
				}
			}

			void record_skipped_invariant(const char* pName, const char* pReason)
			{
				m_skipped++;
				if (m_verbose)
				{
					printf("  [SKIP] %-56s (%s)\n", pName, pReason ? pReason : "skipped");
					fflush(stdout);
				}
			}

			void check_assert(const char* pName, bool cond, const char* pDetail = nullptr)
			{
				m_assert_checks++;
				if (cond)
				{
					m_passed++;
					if (m_verbose)
					{
						printf("  [PASS] %-56s (invariant)\n", pName);
						fflush(stdout);
					}
				}
				else
				{
					m_failed++;
					error_printf("  [FAIL] %s: invariant failed%s%s\n",
						pName, pDetail ? " — " : "", pDetail ? pDetail : "");
				}
			}

			void record_hash(const std::string& name, const det_digest& actual)
			{
				if (!m_recorded_names.insert(name).second)
				{
					m_failed++;
					error_printf("  [FAIL] %s: duplicate golden case name recorded!\n", name.c_str());
					return;
				}
				m_recorded.push_back({ name, actual });

				if (m_regen)
				{
					m_passed++;
					if (m_verbose)
					{
						printf("  [GEN ] %-56s %s adler32=0x%08x\n", name.c_str(), actual.m_sha256.c_str(), actual.m_adler32);
						fflush(stdout);
					}
					return;
				}

				auto it = m_golden_map.find(name);
				if (it == m_golden_map.end())
				{
					m_failed++;
					error_printf("  [FAIL] %s: missing from basisu_determinism_goldens.inl (got %s adler32=0x%08x)\n",
						name.c_str(), actual.m_sha256.c_str(), actual.m_adler32);
					return;
				}

				const det_golden_entry* pE = it->second;
				const bool used_scalar_diff = (!m_simd_active && pE->m_pScalar_sha256);
				const char* pExpected_sha = used_scalar_diff
					? pE->m_pScalar_sha256
					: pE->m_pSimd_sha256;
				const uint32_t expected_adler32 = used_scalar_diff
					? pE->m_scalar_adler32
					: pE->m_simd_adler32;

				const bool sha_match = (strcmp(pExpected_sha, actual.m_sha256.c_str()) == 0);
				const bool adler_match = (expected_adler32 == actual.m_adler32);

				if (sha_match && adler_match)
				{
					m_passed++;
					if (m_verbose)
					{
						printf("  [PASS] %-56s %s adler32=0x%08x%s\n", name.c_str(), actual.m_sha256.c_str(), actual.m_adler32,
							used_scalar_diff ? " (scalar-diff)" : "");
						fflush(stdout);
					}
				}
				else
				{
					m_failed++;
					error_printf("  [FAIL] %s (%s%s):\n         expected: %s adler32=0x%08x\n         actual:   %s adler32=0x%08x\n",
						name.c_str(),
						m_simd_active ? "SIMD" : "Scalar",
						(!sha_match && !adler_match) ? ", SHA-256 & Adler-32 mismatch" : (!sha_match ? ", SHA-256 mismatch" : ", Adler-32 mismatch"),
						pExpected_sha,
						expected_adler32,
						actual.m_sha256.c_str(),
						actual.m_adler32);
				}
			}
		};

		// -----------------------------------------------------------------------------
		// Helper: compress an in-memory LDR or HDR image with basis_compressor
		// -----------------------------------------------------------------------------
		bool run_compress(
			job_pool& jp,
			basis_compressor_params& params,
			uint8_vec& out_ktx2,
			uint8_vec* pOut_basis = nullptr)
		{
			params.m_pJob_pool = &jp;
			params.m_read_source_images = false;
			params.m_write_output_basis_or_ktx2_files = false;
			params.m_create_ktx2_file = true;
			params.m_status_output = false;
			params.m_debug = false;
			params.m_compute_stats = false;
			params.m_use_opencl = false;
			params.m_multithreading = (jp.get_total_threads() > 1);

			basis_compressor comp;
			if (!comp.init(params))
				return false;

			const basis_compressor::error_code ec = comp.process();
			if (ec != basis_compressor::cECSuccess)
				return false;

			out_ktx2 = comp.get_output_ktx2_file();
			if (pOut_basis)
				*pOut_basis = comp.get_output_basis_file();
			return !out_ktx2.empty();
		}

		// -----------------------------------------------------------------------------
		// Helper: transcode ALL mip levels of a KTX2 buffer to a target format and hash
		// -----------------------------------------------------------------------------
		bool transcode_ktx2_all_mips(
			const uint8_vec& ktx2_bytes,
			basist::transcoder_texture_format fmt,
			uint32_t decode_flags,
			det_digest& out_digest,
			uint8_vec* pOut_mip0 = nullptr,
			uint32_t* pOut_mip0_w = nullptr,
			uint32_t* pOut_mip0_h = nullptr)
		{
			basist::ktx2_transcoder dec;
			if (!dec.init(ktx2_bytes.data(), static_cast<uint32_t>(ktx2_bytes.size())))
				return false;
			if (!dec.start_transcoding())
				return false;
			if (!dec.is_transcode_format_supported(fmt))
				return false;

			const uint32_t num_levels = dec.get_levels();
			if (num_levels == 0)
				return false;

			const uint32_t bpb = basist::basis_get_bytes_per_block_or_pixel(fmt);
			if (bpb == 0)
				return false;

			sha256_ctx ctx;
			ctx.init();
			ctx.update_u32_le(num_levels);

			uint8_vec buf;
			for (uint32_t lvl = 0; lvl < num_levels; lvl++)
			{
				basist::ktx2_image_level_info info;
				if (!dec.get_image_level_info(info, lvl, 0, 0))
					return false;

				const uint32_t total_bytes = basist::basis_compute_transcoded_image_size_in_bytes(fmt, info.m_orig_width, info.m_orig_height);
				if ((total_bytes == 0) || ((total_bytes % bpb) != 0))
					return false;

				const uint32_t blocks_or_pixels = total_bytes / bpb;
				buf.resize(total_bytes);
				memset(buf.data(), 0xCD, buf.size());

				if (!dec.transcode_image_level(lvl, 0, 0, buf.data(), blocks_or_pixels, fmt, decode_flags))
					return false;

				ctx.update_u32_le(lvl);
				ctx.update_u32_le(info.m_orig_width);
				ctx.update_u32_le(info.m_orig_height);
				ctx.update_u32_le(total_bytes);
				ctx.update(buf.data(), buf.size());

				if ((lvl == 0) && pOut_mip0)
				{
					*pOut_mip0 = buf;
					if (pOut_mip0_w) *pOut_mip0_w = info.m_orig_width;
					if (pOut_mip0_h) *pOut_mip0_h = info.m_orig_height;
				}
			}

			out_digest = ctx.final_digest();
			return true;
		}

		// Transcode ALL mip levels of a .basis buffer to a target format and hash
		bool transcode_basis_all_mips(
			const uint8_vec& basis_bytes,
			basist::transcoder_texture_format fmt,
			uint32_t decode_flags,
			det_digest& out_digest)
		{
			basist::basisu_transcoder dec;
			if (!dec.start_transcoding(basis_bytes.data(), static_cast<uint32_t>(basis_bytes.size())))
				return false;

			const uint32_t num_levels = dec.get_total_image_levels(basis_bytes.data(), static_cast<uint32_t>(basis_bytes.size()), 0);
			if (num_levels == 0)
				return false;

			const uint32_t bpb = basist::basis_get_bytes_per_block_or_pixel(fmt);
			if (bpb == 0)
				return false;

			sha256_ctx ctx;
			ctx.init();
			ctx.update_u32_le(num_levels);

			uint8_vec buf;
			for (uint32_t lvl = 0; lvl < num_levels; lvl++)
			{
				basist::basisu_image_level_info info;
				if (!dec.get_image_level_info(basis_bytes.data(), static_cast<uint32_t>(basis_bytes.size()), info, 0, lvl))
					return false;

				const uint32_t total_bytes = basist::basis_compute_transcoded_image_size_in_bytes(fmt, info.m_orig_width, info.m_orig_height);
				if ((total_bytes == 0) || ((total_bytes % bpb) != 0))
					return false;

				const uint32_t blocks_or_pixels = total_bytes / bpb;
				buf.resize(total_bytes);
				memset(buf.data(), 0xCD, buf.size());

				if (!dec.transcode_image_level(basis_bytes.data(), static_cast<uint32_t>(basis_bytes.size()),
					0, lvl, buf.data(), blocks_or_pixels, fmt, decode_flags))
					return false;

				ctx.update_u32_le(lvl);
				ctx.update_u32_le(info.m_orig_width);
				ctx.update_u32_le(info.m_orig_height);
				ctx.update_u32_le(total_bytes);
				ctx.update(buf.data(), buf.size());
			}

			out_digest = ctx.final_digest();
			return true;
		}

		// Verify every 4x4 block whose pixels in ref_rgba are all A == 255 unpacks with A == 255 in BC7
		bool verify_bc7_exact_opaque_alpha(const uint8_t* pRef_rgba, uint32_t w, uint32_t h, const uint8_vec& bc7_blocks, uint32_t& out_opaque_blocks)
		{
			out_opaque_blocks = 0;
			if (!pRef_rgba || (w == 0) || (h == 0))
				return false;
			const uint32_t bw = (w + 3u) / 4u;
			const uint32_t bh = (h + 3u) / 4u;
			if (bc7_blocks.size() < static_cast<size_t>(bw) * bh * 16u)
				return false;

			for (uint32_t by = 0; by < bh; by++)
			{
				for (uint32_t bx = 0; bx < bw; bx++)
				{
					bool all_opaque = true;
					for (uint32_t py = 0; py < 4; py++)
					{
						const uint32_t y = minimum(by * 4u + py, h - 1u);
						for (uint32_t px = 0; px < 4; px++)
						{
							const uint32_t x = minimum(bx * 4u + px, w - 1u);
							if (pRef_rgba[(static_cast<size_t>(y) * w + x) * 4u + 3u] != 255)
								all_opaque = false;
						}
					}
					if (!all_opaque)
						continue;

					out_opaque_blocks++;
					basist::color_rgba unpacked[16];
					if (!basist::bc7u::unpack_bc7(bc7_blocks.data() + (static_cast<size_t>(by) * bw + bx) * 16u, unpacked))
						return false;
					for (uint32_t i = 0; i < 16; i++)
					{
						if (unpacked[i].a != 255)
							return false;
					}
				}
			}
			return out_opaque_blocks > 0;
		}

		// Verify every 8-byte BC1 block is 4-color mode (color0 > color1)
		bool verify_bc1_no_three_color_blocks(const uint8_vec& bc1_blocks)
		{
			if ((bc1_blocks.size() == 0) || ((bc1_blocks.size() % 8u) != 0))
				return false;
			const size_t n = bc1_blocks.size() / 8u;
			for (size_t i = 0; i < n; i++)
			{
				const uint8_t* p = bc1_blocks.data() + i * 8u;
				const uint16_t c0 = static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
				const uint16_t c1 = static_cast<uint16_t>(p[2]) | (static_cast<uint16_t>(p[3]) << 8);
				if (c0 <= c1)
					return false;
			}
			return true;
		}

		// -----------------------------------------------------------------------------
		// RAII guards for in-process SIMD parity checks (never force SIMD on under -no_simd!)
		// -----------------------------------------------------------------------------
		struct transcoder_simd_guard
		{
			bool m_prev;
			transcoder_simd_guard() : m_prev(basist::basisu_transcoder_is_simd_enabled()) { }
			~transcoder_simd_guard() { basist::basisu_transcoder_set_use_simd_for_testing(m_prev); }
			// Verify the test toggle genuinely disables/re-enables SIMD when permitted,
			// and never overrides -no_simd when SIMD was disallowed at init.
			bool verify_toggle() const
			{
				if (m_prev)
				{
					basist::basisu_transcoder_set_use_simd_for_testing(false);
					const bool off_ok = !basist::basisu_transcoder_is_simd_enabled();
					basist::basisu_transcoder_set_use_simd_for_testing(true);
					const bool on_ok = basist::basisu_transcoder_is_simd_enabled();
					return off_ok && on_ok;
				}
				basist::basisu_transcoder_set_use_simd_for_testing(true);
				const bool stays_off = !basist::basisu_transcoder_is_simd_enabled();
				basist::basisu_transcoder_set_use_simd_for_testing(false);
				return stays_off;
			}
			transcoder_simd_guard(const transcoder_simd_guard&) = delete;
			transcoder_simd_guard& operator=(const transcoder_simd_guard&) = delete;
		};

		struct bc7e_simd_guard
		{
			bc7e_scalar::bc7e_simd_backend m_prev_override;
			bool m_prev_counters;
			bc7e_simd_guard()
				: m_prev_override(bc7e_scalar::bc7e_get_simd_backend_override()),
				  m_prev_counters(bc7e_scalar::bc7e_get_simd_dispatch_counters_enabled())
			{
			}
			~bc7e_simd_guard()
			{
				bc7e_scalar::bc7e_set_simd_backend_override(m_prev_override);
				bc7e_scalar::bc7e_set_simd_dispatch_counters_enabled(m_prev_counters);
			}
			bc7e_simd_guard(const bc7e_simd_guard&) = delete;
			bc7e_simd_guard& operator=(const bc7e_simd_guard&) = delete;
		};

		struct fast_resampler_simd_guard
		{
			bool m_prev;
			fast_resampler_simd_guard() : m_prev(fast_resampler_get_simd_toggle()) { }
			~fast_resampler_simd_guard() { fast_resampler_set_simd_enabled(m_prev); }
			fast_resampler_simd_guard(const fast_resampler_simd_guard&) = delete;
			fast_resampler_simd_guard& operator=(const fast_resampler_simd_guard&) = delete;
		};

		// -----------------------------------------------------------------------------
		// Shared deterministic 4x4 LDR & HDR edge block banks for RT block encoders
		// -----------------------------------------------------------------------------
		typedef std::array<basist::color_rgba, 16> det_ldr_block_t;
		typedef std::array<basist::half_float, 48> det_hdr_block_t;

		void extract_image_4x4_blocks(const image& img, basisu::vector<det_ldr_block_t>& out)
		{
			const uint32_t bw = img.get_width() / 4u;
			const uint32_t bh = img.get_height() / 4u;
			out.reserve(out.size() + static_cast<size_t>(bw) * bh);
			for (uint32_t by = 0; by < bh; by++)
			{
				for (uint32_t bx = 0; bx < bw; bx++)
				{
					det_ldr_block_t blk;
					for (uint32_t py = 0; py < 4; py++)
					{
						for (uint32_t px = 0; px < 4; px++)
						{
							const color_rgba& c = img(bx * 4u + px, by * 4u + py);
							blk[py * 4 + px] = basist::color_rgba(c.r, c.g, c.b, c.a);
						}
					}
					out.push_back(blk);
				}
			}
		}

		// 32 deterministic LDR 4x4 edge blocks covering:
		//   - repeated identical non-gray & gray solids back-to-back (hits etc1f/etc2f solid memo)
		//   - solid extremes (black, white, translucent, zero-alpha)
		//   - near-flat RGB & grayscale (smax <= 2)
		//   - 2-color H/V/diagonal splits, checkerboards, T-mode & H-mode patterns (etc2f T/H & bc7f 2-subset)
		//   - smooth planar gradients (etc2f Planar)
		//   - 3-cluster RGB (bc7f mode 0/2)
		//   - decorrelated RGBA & RGB (bc7f dual-plane mode 4/5)
		//   - {0, mid, 255}, narrow-interior & extreme ramps (both encode_bc4 6-value e0<=e1 & 8-value e0>e1, pack_eac range-5)
		//   - near-tie ramps & outlier blocks
		basisu::vector<det_ldr_block_t> make_rt_edge_blocks()
		{
			basisu::vector<det_ldr_block_t> blocks(32);

			auto mk = [](uint8_t r, uint8_t g, uint8_t b, uint8_t a) -> basist::color_rgba
			{
				return basist::color_rgba(r, g, b, a);
			};

			auto fill_solid = [&](uint32_t idx, uint8_t r, uint8_t g, uint8_t b, uint8_t a)
			{
				for (uint32_t i = 0; i < 16; i++)
					blocks[idx][i] = mk(r, g, b, a);
			};

			// 0, 1: Repeated identical non-gray solids back-to-back (etc1f/etc2f solid memo miss + hit)
			fill_solid(0, 123, 45, 211, 255);
			fill_solid(1, 123, 45, 211, 255);

			// 2, 3: Repeated identical gray solids back-to-back
			fill_solid(2, 128, 128, 128, 255);
			fill_solid(3, 128, 128, 128, 255);

			// 4..7: Solid extremes (black, white, translucent, zero-alpha)
			fill_solid(4, 0, 0, 0, 255);
			fill_solid(5, 255, 255, 255, 255);
			fill_solid(6, 200, 100, 50, 128);
			fill_solid(7, 77, 155, 233, 0);

			// 8: Near-flat RGB (smax <= 2)
			for (uint32_t i = 0; i < 16; i++)
				blocks[8][i] = mk(
					static_cast<uint8_t>(120u + (i & 1u)),
					static_cast<uint8_t>(140u + ((i >> 1) & 1u) * 2u),
					static_cast<uint8_t>(160u + ((i >> 2) & 1u)),
					255);

			// 9: Near-flat grayscale (smax <= 2)
			for (uint32_t i = 0; i < 16; i++)
			{
				const uint8_t v = static_cast<uint8_t>(99u + (i % 3u));
				blocks[9][i] = mk(v, v, v, v);
			}

			// 10: 2-color horizontal split
			for (uint32_t y = 0; y < 4; y++)
				for (uint32_t x = 0; x < 4; x++)
					blocks[10][y * 4 + x] = (y < 2) ? mk(240, 20, 30, 255) : mk(15, 220, 245, 255);

			// 11: 2-color vertical split
			for (uint32_t y = 0; y < 4; y++)
				for (uint32_t x = 0; x < 4; x++)
					blocks[11][y * 4 + x] = (x < 2) ? mk(250, 210, 10, 255) : mk(20, 30, 230, 255);

			// 12: 2-color checkerboard (strongly triggers etc2f T/H & bc7f 2-subset)
			for (uint32_t y = 0; y < 4; y++)
				for (uint32_t x = 0; x < 4; x++)
					blocks[12][y * 4 + x] = (((x + y) & 1u) == 0) ? mk(250, 10, 220, 255) : mk(10, 245, 30, 255);

			// 13: 2-color diagonal split with wide contrast
			for (uint32_t y = 0; y < 4; y++)
				for (uint32_t x = 0; x < 4; x++)
					blocks[13][y * 4 + x] = (x <= y) ? mk(255, 0, 0, 255) : mk(0, 255, 255, 255);

			// 14: 3-color ETC2 T-mode target pattern (isolated color + 3-level cluster)
			for (uint32_t y = 0; y < 4; y++)
			{
				for (uint32_t x = 0; x < 4; x++)
				{
					const uint32_t k = (x + y * 2u) % 4u;
					if (k == 0) blocks[14][y * 4 + x] = mk(248, 24, 16, 255);
					else if (k == 1) blocks[14][y * 4 + x] = mk(16, 200, 224, 255);
					else if (k == 2) blocks[14][y * 4 + x] = mk(40, 224, 248, 255);
					else blocks[14][y * 4 + x] = mk(0, 176, 200, 255);
				}
			}

			// 15: 4-color ETC2 H-mode target pattern (two distinct color pairs with symmetric +-d offset)
			for (uint32_t y = 0; y < 4; y++)
			{
				for (uint32_t x = 0; x < 4; x++)
				{
					const uint32_t k = ((x & 1u) << 1) | (y & 1u);
					if (k == 0) blocks[15][y * 4 + x] = mk(204, 34, 34, 255);
					else if (k == 1) blocks[15][y * 4 + x] = mk(244, 74, 74, 255);
					else if (k == 2) blocks[15][y * 4 + x] = mk(17, 187, 204, 255);
					else blocks[15][y * 4 + x] = mk(57, 227, 244, 255);
				}
			}

			// 16: Smooth planar RGB gradient (strongly triggers etc2f Planar)
			for (uint32_t y = 0; y < 4; y++)
				for (uint32_t x = 0; x < 4; x++)
					blocks[16][y * 4 + x] = mk(
						static_cast<uint8_t>(20u + x * 60u + y * 12u),
						static_cast<uint8_t>(230u - x * 45u - y * 15u),
						static_cast<uint8_t>(40u + x * 15u + y * 55u),
						255);

			// 17: Smooth planar gentle gradient
			for (uint32_t y = 0; y < 4; y++)
				for (uint32_t x = 0; x < 4; x++)
					blocks[17][y * 4 + x] = mk(
						static_cast<uint8_t>(80u + x * 18u + y * 14u),
						static_cast<uint8_t>(100u + x * 12u + y * 20u),
						static_cast<uint8_t>(140u - x * 15u + y * 10u),
						255);

			// 18: 3-cluster RGB (bc7f mode 0/2)
			for (uint32_t y = 0; y < 4; y++)
			{
				for (uint32_t x = 0; x < 4; x++)
				{
					if (y < 2 && x < 2) blocks[18][y * 4 + x] = mk(240, 30, 30, 255);
					else if (y < 2) blocks[18][y * 4 + x] = mk(30, 235, 40, 255);
					else blocks[18][y * 4 + x] = mk(35, 45, 245, 255);
				}
			}

			// 19: 3-cluster RGB diagonal bands
			for (uint32_t y = 0; y < 4; y++)
			{
				for (uint32_t x = 0; x < 4; x++)
				{
					const uint32_t s = x + y;
					if (s <= 1) blocks[19][y * 4 + x] = mk(255, 220, 20, 255);
					else if (s <= 4) blocks[19][y * 4 + x] = mk(20, 190, 250, 255);
					else blocks[19][y * 4 + x] = mk(180, 25, 200, 255);
				}
			}

			// 20: Decorrelated RGBA (RGB ramp along X, orthogonal A ramp along Y -> bc7f dual-plane mode 4/5)
			for (uint32_t y = 0; y < 4; y++)
				for (uint32_t x = 0; x < 4; x++)
					blocks[20][y * 4 + x] = mk(
						static_cast<uint8_t>(20u + x * 75u),
						static_cast<uint8_t>(235u - x * 65u),
						static_cast<uint8_t>(50u + x * 55u),
						static_cast<uint8_t>(10u + y * 80u));

			// 21: Decorrelated RGB (R along X, G along Y, B along X+Y, A=255 -> bc7f RGB dual-plane mode 4/5)
			for (uint32_t y = 0; y < 4; y++)
				for (uint32_t x = 0; x < 4; x++)
					blocks[21][y * 4 + x] = mk(
						static_cast<uint8_t>(16u + x * 76u),
						static_cast<uint8_t>(16u + y * 76u),
						static_cast<uint8_t>(20u + (x + y) * 35u),
						255);

			// 22: Decorrelated RGBA with strong alpha spikes
			for (uint32_t y = 0; y < 4; y++)
			{
				for (uint32_t x = 0; x < 4; x++)
				{
					static const uint8_t a_pat[4] = { 0, 255, 85, 170 };
					blocks[22][y * 4 + x] = mk(
						static_cast<uint8_t>(40u + x * 50u),
						static_cast<uint8_t>(60u + x * 45u),
						static_cast<uint8_t>(200u - x * 40u),
						a_pat[(x + y * 3u) & 3u]);
				}
			}

			// 23: {0, mid, 255} cluster (triggers encode_bc4 6-value mode e0 <= e1)
			{
				static const uint8_t vals[16] = { 0, 128, 128, 255, 126, 128, 130, 128, 0, 128, 129, 127, 255, 128, 128, 128 };
				for (uint32_t i = 0; i < 16; i++)
					blocks[23][i] = mk(vals[i], vals[15 - i], vals[i], vals[i]);
			}

			// 24: {0, narrow interior, 255} (guaranteed encode_bc4 6-value mode e0 <= e1)
			{
				static const uint8_t vals[16] = { 0, 100, 104, 108, 112, 116, 104, 108, 112, 100, 104, 108, 112, 116, 108, 255 };
				for (uint32_t i = 0; i < 16; i++)
					blocks[24][i] = mk(vals[i], vals[i], vals[i], vals[i]);
			}

			// 25: Narrow interior ramp (80..110, no 0 or 255 -> encode_bc4 8-value mode e0 > e1)
			for (uint32_t i = 0; i < 16; i++)
			{
				const uint8_t v = static_cast<uint8_t>(80u + i * 2u);
				blocks[25][i] = mk(v, static_cast<uint8_t>(110u - i * 2u), v, v);
			}

			// 26: Wide interior ramp (10..245, no 0 or 255 -> encode_bc4 8-value + pack_eac wide)
			for (uint32_t i = 0; i < 16; i++)
			{
				const uint8_t v = static_cast<uint8_t>(10u + (i * 235u) / 15u);
				blocks[26][i] = mk(v, static_cast<uint8_t>(255u - v), static_cast<uint8_t>(15u + (i * 220u) / 15u), v);
			}

			// 27: Extreme 0..255 uniform ramp (pack_eac range-5 / full dynamic range)
			for (uint32_t i = 0; i < 16; i++)
			{
				const uint8_t v = static_cast<uint8_t>(i * 17u);
				blocks[27][i] = mk(v, static_cast<uint8_t>(255u - v), v, v);
			}

			// 28: Near-tie endpoints ramp
			for (uint32_t i = 0; i < 16; i++)
			{
				const uint8_t v = static_cast<uint8_t>(100u + (i >> 1));
				blocks[28][i] = mk(v, static_cast<uint8_t>(107u - (i >> 1)), static_cast<uint8_t>(100u + (i & 7u)), v);
			}

			// 29: Single outlier pixel (15 uniform + 1 extreme -> etc1f skewed / outlier paths)
			for (uint32_t i = 0; i < 16; i++)
				blocks[29][i] = mk(120, 130, 140, 255);
			blocks[29][11] = mk(255, 0, 128, 0);

			// 30: High-frequency 2x2 quad pattern with 4 distinct colors + mixed alphas
			for (uint32_t y = 0; y < 4; y++)
			{
				for (uint32_t x = 0; x < 4; x++)
				{
					const uint32_t q = ((y & 1u) << 1) | (x & 1u);
					if (q == 0) blocks[30][y * 4 + x] = mk(240, 60, 40, 16);
					else if (q == 1) blocks[30][y * 4 + x] = mk(50, 220, 90, 96);
					else if (q == 2) blocks[30][y * 4 + x] = mk(40, 80, 245, 176);
					else blocks[30][y * 4 + x] = mk(235, 225, 55, 240);
				}
			}

			// 31: Deterministic basisu::rand mixed-alpha textured block
			{
				basisu::rand rng(0xE06E0031u);
				for (uint32_t i = 0; i < 16; i++)
				{
					const uint32_t r = rng.urand32();
					blocks[31][i] = mk(
						static_cast<uint8_t>(r & 255u),
						static_cast<uint8_t>((r >> 8) & 255u),
						static_cast<uint8_t>((r >> 16) & 255u),
						static_cast<uint8_t>((r >> 24) & 255u));
				}
			}

			return blocks;
		}

#if BASISD_SUPPORT_UASTC_HDR && BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC
		static inline basist::half_float clamp_valid_nonneg_half(basist::half_float h, basist::half_float max_half)
		{
			// Guarantee strictly valid non-negative finite half in [0x0000, max_half] (ZERO NaN, ZERO Inf, ZERO negative).
			if ((h & 0x8000u) != 0u)
				return 0x0000u;
			return (h > max_half) ? max_half : h;
		}

		static inline basist::half_float float_to_valid_nonneg_half(float v, basist::half_float max_half)
		{
			if (!(v > 0.0f))
				return 0x0000u;
			return clamp_valid_nonneg_half(basist::float_to_half(v), max_half);
		}

		// 8 valid non-negative finite HDR 4x4 blocks strictly within [0x0000, max_half].
		// ZERO NaN, ZERO +-Inf, ZERO negatives!
		basisu::vector<det_hdr_block_t> make_rt_hdr_edge_blocks(basist::half_float max_half)
		{
			basisu::vector<det_hdr_block_t> blocks(8);

			// 0: Solid zero (0x0000)
			for (uint32_t i = 0; i < 48; i++)
				blocks[0][i] = 0x0000u;

			// 1: Solid max (max_half)
			for (uint32_t i = 0; i < 48; i++)
				blocks[1][i] = max_half;

			// 2: Denormals (0x0001..0x03FF ramp)
			for (uint32_t i = 0; i < 16; i++)
			{
				blocks[2][i * 3 + 0] = clamp_valid_nonneg_half(static_cast<basist::half_float>(1u + i * 64u), max_half);
				blocks[2][i * 3 + 1] = clamp_valid_nonneg_half(static_cast<basist::half_float>(0x03FFu - i * 64u), max_half);
				blocks[2][i * 3 + 2] = clamp_valid_nonneg_half(static_cast<basist::half_float>(16u + i * 60u), max_half);
			}

			// 3: Near-solid mid-range (around 1.0 = 0x3C00 with tiny ULP offsets)
			for (uint32_t i = 0; i < 16; i++)
			{
				blocks[3][i * 3 + 0] = clamp_valid_nonneg_half(static_cast<basist::half_float>(0x3C00u + (i & 3u)), max_half);
				blocks[3][i * 3 + 1] = clamp_valid_nonneg_half(static_cast<basist::half_float>(0x3C00u + ((i >> 2) & 3u)), max_half);
				blocks[3][i * 3 + 2] = clamp_valid_nonneg_half(static_cast<basist::half_float>(0x3C00u + ((i + 1u) & 3u)), max_half);
			}

			// 4: Smooth HDR gradient (0.01..100.0)
			for (uint32_t i = 0; i < 16; i++)
			{
				const float t = static_cast<float>(i) / 15.0f;
				const float t2 = t * t;
				blocks[4][i * 3 + 0] = float_to_valid_nonneg_half(0.01f + 99.99f * t2, max_half);
				blocks[4][i * 3 + 1] = float_to_valid_nonneg_half(0.05f + 45.0f * t, max_half);
				blocks[4][i * 3 + 2] = float_to_valid_nonneg_half(100.0f - 99.98f * t, max_half);
			}

			// 5: High-contrast 2-cluster (0x0000 vs max_half checkerboard)
			for (uint32_t y = 0; y < 4; y++)
			{
				for (uint32_t x = 0; x < 4; x++)
				{
					const uint32_t i = y * 4u + x;
					const basist::half_float v = (((x + y) & 1u) == 0u) ? 0x0000u : max_half;
					blocks[5][i * 3 + 0] = v;
					blocks[5][i * 3 + 1] = v;
					blocks[5][i * 3 + 2] = v;
				}
			}

			// 6: 3-channel vivid HDR wide dynamic range
			for (uint32_t i = 0; i < 16; i++)
			{
				const float t = static_cast<float>(i) / 15.0f;
				blocks[6][i * 3 + 0] = float_to_valid_nonneg_half(0.05f + 2000.0f * t * t, max_half);
				blocks[6][i * 3 + 1] = float_to_valid_nonneg_half(0.02f + 1000.0f * (1.0f - t) * (1.0f - t), max_half);
				blocks[6][i * 3 + 2] = float_to_valid_nonneg_half(0.001f + 500.0f * ((i & 1u) ? t : (1.0f - t)), max_half);
			}

			// 7: Steep ramp near max limit
			for (uint32_t i = 0; i < 16; i++)
			{
				const uint32_t back = (15u - i) * 64u;
				const basist::half_float h0 = (max_half > back) ? static_cast<basist::half_float>(max_half - back) : 0x0000u;
				const basist::half_float h1 = (max_half > (back / 2u)) ? static_cast<basist::half_float>(max_half - (back / 2u)) : 0x0000u;
				blocks[7][i * 3 + 0] = clamp_valid_nonneg_half(h0, max_half);
				blocks[7][i * 3 + 1] = clamp_valid_nonneg_half(h1, max_half);
				blocks[7][i * 3 + 2] = clamp_valid_nonneg_half((i == 15) ? max_half : h0, max_half);
			}

			return blocks;
		}
#endif // BASISD_SUPPORT_UASTC_HDR && BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC

		// Classic scalar Resampler reference helper for arbitrary Boundary_Op (including BOUNDARY_REFLECT)
		// matching encoder/basisu_enc.cpp's classic linear RGBA8 / float32 loops line-for-line.
		bool classic_resample_rgba8_linear(
			const image& src, image& dst,
			const char* pFilter, float filter_scale,
			Resampler::Boundary_Op boundary_op, uint32_t num_comps)
		{
			const uint32_t src_w = src.get_width(), src_h = src.get_height();
			const uint32_t dst_w = dst.get_width(), dst_h = dst.get_height();
			if (!src_w || !src_h || !dst_w || !dst_h || (num_comps != 3 && num_comps != 4))
				return false;

			std::vector<float> samples[4];
			std::unique_ptr<Resampler> resamplers[4];
			resamplers[0].reset(new Resampler(
				static_cast<int>(src_w), static_cast<int>(src_h),
				static_cast<int>(dst_w), static_cast<int>(dst_h),
				boundary_op, 0.0f, 1.0f, pFilter, nullptr, nullptr, filter_scale, filter_scale, 0.0f, 0.0f));
			if (resamplers[0]->status() != Resampler::STATUS_OKAY)
				return false;
			samples[0].resize(src_w);
			for (uint32_t c = 1; c < num_comps; c++)
			{
				resamplers[c].reset(new Resampler(
					static_cast<int>(src_w), static_cast<int>(src_h),
					static_cast<int>(dst_w), static_cast<int>(dst_h),
					boundary_op, 0.0f, 1.0f, pFilter,
					resamplers[0]->get_clist_x(), resamplers[0]->get_clist_y(),
					filter_scale, filter_scale, 0.0f, 0.0f));
				if (resamplers[c]->status() != Resampler::STATUS_OKAY)
					return false;
				samples[c].resize(src_w);
			}

			uint32_t dst_y = 0;
			for (uint32_t src_y = 0; src_y < src_h; src_y++)
			{
				const color_rgba* pSrc = &src(0, src_y);
				for (uint32_t x = 0; x < src_w; x++)
				{
					for (uint32_t c = 0; c < num_comps; c++)
						samples[c][x] = static_cast<float>(pSrc[x][c]) * (1.0f / 255.0f);
				}
				for (uint32_t c = 0; c < num_comps; c++)
				{
					if (!resamplers[c]->put_line(samples[c].data()))
						return false;
				}
				for (;;)
				{
					uint32_t c;
					for (c = 0; c < num_comps; c++)
					{
						const float* pOut = resamplers[c]->get_line();
						if (!pOut)
							break;
						color_rgba* pDst = &dst(0, dst_y);
						for (uint32_t x = 0; x < dst_w; x++)
						{
							const int j = static_cast<int>(255.0f * pOut[x] + 0.5f);
							pDst[x][c] = static_cast<uint8_t>(clamp<int>(j, 0, 255));
						}
					}
					if (c < num_comps)
						break;
					dst_y++;
				}
			}
			return dst_y == dst_h;
		}

		bool classic_resample_rgba_f32(
			const imagef& src, imagef& dst,
			const char* pFilter, float filter_scale,
			Resampler::Boundary_Op boundary_op, uint32_t num_comps)
		{
			const uint32_t src_w = src.get_width(), src_h = src.get_height();
			const uint32_t dst_w = dst.get_width(), dst_h = dst.get_height();
			if (!src_w || !src_h || !dst_w || !dst_h || (num_comps != 3 && num_comps != 4))
				return false;

			std::vector<float> samples[4];
			std::unique_ptr<Resampler> resamplers[4];
			resamplers[0].reset(new Resampler(
				static_cast<int>(src_w), static_cast<int>(src_h),
				static_cast<int>(dst_w), static_cast<int>(dst_h),
				boundary_op, 1.0f, 0.0f, pFilter, nullptr, nullptr, filter_scale, filter_scale, 0.0f, 0.0f));
			if (resamplers[0]->status() != Resampler::STATUS_OKAY)
				return false;
			samples[0].resize(src_w);
			for (uint32_t c = 1; c < num_comps; c++)
			{
				resamplers[c].reset(new Resampler(
					static_cast<int>(src_w), static_cast<int>(src_h),
					static_cast<int>(dst_w), static_cast<int>(dst_h),
					boundary_op, 1.0f, 0.0f, pFilter,
					resamplers[0]->get_clist_x(), resamplers[0]->get_clist_y(),
					filter_scale, filter_scale, 0.0f, 0.0f));
				if (resamplers[c]->status() != Resampler::STATUS_OKAY)
					return false;
				samples[c].resize(src_w);
			}

			uint32_t dst_y = 0;
			for (uint32_t src_y = 0; src_y < src_h; src_y++)
			{
				const vec4F* pSrc = &src(0, src_y);
				for (uint32_t x = 0; x < src_w; x++)
				{
					for (uint32_t c = 0; c < num_comps; c++)
						samples[c][x] = pSrc[x][c];
				}
				for (uint32_t c = 0; c < num_comps; c++)
				{
					if (!resamplers[c]->put_line(samples[c].data()))
						return false;
				}
				for (;;)
				{
					uint32_t c;
					for (c = 0; c < num_comps; c++)
					{
						const float* pOut = resamplers[c]->get_line();
						if (!pOut)
							break;
						vec4F* pDst = &dst(0, dst_y);
						for (uint32_t x = 0; x < dst_w; x++)
							pDst[x][c] = pOut[x];
					}
					if (c < num_comps)
						break;
					dst_y++;
				}
			}
			return dst_y == dst_h;
		}

		bool images_ldr_equal_bitwise(const image& a, const image& b)
		{
			if ((a.get_width() != b.get_width()) || (a.get_height() != b.get_height()))
				return false;
			for (uint32_t y = 0; y < a.get_height(); y++)
			{
				if (memcmp(&a(0, y), &b(0, y), static_cast<size_t>(a.get_width()) * sizeof(color_rgba)) != 0)
					return false;
			}
			return true;
		}

		bool images_hdr_equal_bitwise(const imagef& a, const imagef& b)
		{
			if ((a.get_width() != b.get_width()) || (a.get_height() != b.get_height()))
				return false;
			for (uint32_t y = 0; y < a.get_height(); y++)
			{
				if (memcmp(&a(0, y), &b(0, y), static_cast<size_t>(a.get_width()) * sizeof(vec4F)) != 0)
					return false;
			}
			return true;
		}

		// -----------------------------------------------------------------------------
		// Section 1: Primitives & Real-Time Block Encoders
		// -----------------------------------------------------------------------------
		void run_primitives_section(det_runner& R, job_pool& jp, const image& img_rgb64, const image& img_rgba64, const image& img_np2_rgba, const imagef& img_hdr64)
		{
			// 1a. FP semantics & environment checks
			const uint32_t trans_fp = basist::basisu_fp_semantics_check();
			R.check_assert("init/transcoder_fp_semantics", trans_fp == 0,
				(trans_fp != 0) ? "basisu_fp_semantics_check() returned non-zero" : nullptr);

			const fp_env_status enc_fp = check_fp_environment();
			R.check_assert("init/encoder_fp_environment", enc_fp.m_ok,
				(!enc_fp.m_ok) ? "check_fp_environment().m_ok is false" : nullptr);

			// 1b. Procedural input image hashes (guarantees identical starting pixels across all OS/libm)
			R.record_hash("input/img_rgb64", hash_image_ldr(img_rgb64));
			R.record_hash("input/img_rgba64", hash_image_ldr(img_rgba64));
			R.record_hash("input/img_np2_rgba", hash_image_ldr(img_np2_rgba));
			R.record_hash("input/img_hdr64", hash_image_hdr(img_hdr64));

			// 1c. basisu::rand golden sequence
			{
				basisu::rand rng(0x12345678u);
				sha256_ctx ctx;
				ctx.init();
				for (uint32_t i = 0; i < 1024; i++)
					ctx.update_u32_le(rng.urand32());
				for (uint32_t i = 0; i < 1024; i++)
					ctx.update_u32_le(static_cast<uint32_t>(rng.irand(-100000, 100000)));
				for (uint32_t i = 0; i < 64; i++)
					ctx.update_u32_le(static_cast<uint32_t>(rng.irand(INT_MIN, INT_MAX)));
				ctx.update_u32_le(static_cast<uint32_t>(rng.irand(42, 42)));
				for (uint32_t i = 0; i < 1024; i++)
					ctx.update_f32_le(rng.frand(-1000.0f, 1000.0f));
				for (uint32_t i = 0; i < 128; i++)
					ctx.update_f32_le(rng.frand(-1e30f, 1e30f));
				for (uint32_t i = 0; i < 1024; i++)
					ctx.update_f32_le(rng.gaussian(0.0f, 1.0f));
				for (uint32_t i = 0; i < 256; i++)
					ctx.update_f32_le(rng.gaussian(42.5f, 3.25f));
				R.record_hash("prim/rand", ctx.final_digest());
			}

			// 1d. bc7e_scalar L0..L6 (perceptual + linear + exact_opaque_alpha + multi-backend SIMD parity & dispatch counters)
			{
				bc7e_scalar::bc7e_compress_block_init();

				// Gather 8 representative 4x4 blocks: 4 opaque from img_rgb64, 4 mixed/translucent from img_rgba64
				const uint32_t coords[8][2] =
				{
					{ 12, 12 }, { 40, 28 }, { 8, 52 }, { 48, 52 }, // img_rgb64
					{ 8, 8 }, { 40, 8 }, { 12, 44 }, { 44, 44 }    // img_rgba64
				};
				uint32_t pixels[8 * 16];
				for (uint32_t bi = 0; bi < 8; bi++)
				{
					const image& src = (bi < 4) ? img_rgb64 : img_rgba64;
					for (uint32_t py = 0; py < 4; py++)
					{
						for (uint32_t px = 0; px < 4; px++)
						{
							const color_rgba c = src(coords[bi][0] + px, coords[bi][1] + py);
							pixels[bi * 16 + py * 4 + px] =
								static_cast<uint32_t>(c.r) |
								(static_cast<uint32_t>(c.g) << 8) |
								(static_cast<uint32_t>(c.b) << 16) |
								(static_cast<uint32_t>(c.a) << 24);
						}
					}
				}

				auto init_bc7e_params = [](uint32_t lvl, bool perceptual, bc7e_scalar::bc7e_compress_block_params& p)
				{
					switch (lvl)
					{
					case 0: bc7e_scalar::bc7e_compress_block_params_init_ultrafast(&p, perceptual); break;
					case 1: bc7e_scalar::bc7e_compress_block_params_init_veryfast(&p, perceptual); break;
					case 2: bc7e_scalar::bc7e_compress_block_params_init_fast(&p, perceptual); break;
					case 3: bc7e_scalar::bc7e_compress_block_params_init_basic(&p, perceptual); break;
					case 4: bc7e_scalar::bc7e_compress_block_params_init_slow(&p, perceptual); break;
					case 5: bc7e_scalar::bc7e_compress_block_params_init_veryslow(&p, perceptual); break;
					default: bc7e_scalar::bc7e_compress_block_params_init_slowest(&p, perceptual); break;
					}
					if (lvl == 3 && perceptual)
						p.m_opaque_settings.m_exact_opaque_alpha = true;
				};

				sha256_ctx ctx;
				ctx.init();
				uint64_t blocks[8 * 2];
				for (uint32_t lvl = 0; lvl <= 6; lvl++)
				{
					for (int perc = 0; perc <= 1; perc++)
					{
						bc7e_scalar::bc7e_compress_block_params p;
						init_bc7e_params(lvl, perc != 0, p);

						memset(blocks, 0, sizeof(blocks));
						bc7e_scalar::bc7e_compress_blocks(8, blocks, pixels, &p);
						ctx.update(blocks, sizeof(blocks));

						if (lvl == 3 && perc == 1)
						{
							// Check blocks 0..4 (all 5 are fully opaque!) unpack with A == 255
							bool opaque_ok = true;
							for (uint32_t bi = 0; bi < 5; bi++)
							{
								basist::color_rgba unp[16];
								if (!basist::bc7u::unpack_bc7(&blocks[bi * 2], unp))
									opaque_ok = false;
								for (uint32_t i = 0; i < 16; i++)
									if (unp[i].a != 255) opaque_ok = false;
							}
							R.check_assert("prim/bc7e_exact_opaque_alpha", opaque_ok);
						}
					}
				}
				R.record_hash("prim/bc7e_scalar_L0_L6", ctx.final_digest());

				// Multi-backend SIMD parity & dispatch counters (ONLY when SIMD is enabled; never force SIMD on under -no_simd!)
				if (g_use_simd_if_available)
				{
					bc7e_simd_guard guard;
					bc7e_scalar::bc7e_set_simd_dispatch_counters_enabled(true);

					uint64_t scalar_ref[14][8 * 2];
					bool parity_ok = true;
					bool counters_ok = true;

					// 1) Scalar reference pass
					bc7e_scalar::bc7e_set_simd_backend_override(bc7e_scalar::bc7e_simd_backend::cScalar);
					bc7e_scalar::bc7e_reset_simd_dispatch_counters();
					for (uint32_t lvl = 0; lvl <= 6; lvl++)
					{
						for (int perc = 0; perc <= 1; perc++)
						{
							bc7e_scalar::bc7e_compress_block_params p;
							init_bc7e_params(lvl, perc != 0, p);
							const uint32_t idx = lvl * 2u + static_cast<uint32_t>(perc);
							memset(scalar_ref[idx], 0, sizeof(scalar_ref[idx]));
							bc7e_scalar::bc7e_compress_blocks(8, scalar_ref[idx], pixels, &p);
						}
					}
					{
						const bc7e_scalar::bc7e_simd_dispatch_counters sc = bc7e_scalar::bc7e_get_simd_dispatch_counters();
						const uint64_t simd_total = sc.m_k1_sse41 + sc.m_k1_avx2 + sc.m_k1_neon +
							sc.m_k2_sse41 + sc.m_k2_avx2 + sc.m_k2_neon +
							sc.m_k3_sse41 + sc.m_k3_neon;
						const uint64_t scalar_total = sc.m_k1_scalar + sc.m_k2_scalar + sc.m_k3_scalar;
						if ((simd_total != 0) || (scalar_total == 0))
							counters_ok = false;
					}

					// 2) Every available SIMD backend must match cScalar byte-for-byte with > 0 SIMD dispatches
					const bc7e_scalar::bc7e_simd_backend simd_backends[] =
					{
						bc7e_scalar::bc7e_simd_backend::cSSE41,
						bc7e_scalar::bc7e_simd_backend::cAVX2,
						bc7e_scalar::bc7e_simd_backend::cNEON
					};
					for (bc7e_scalar::bc7e_simd_backend b : simd_backends)
					{
						if (!bc7e_scalar::bc7e_is_simd_backend_available(b))
							continue;
						bc7e_scalar::bc7e_set_simd_backend_override(b);
						bc7e_scalar::bc7e_reset_simd_dispatch_counters();
						for (uint32_t lvl = 0; lvl <= 6; lvl++)
						{
							for (int perc = 0; perc <= 1; perc++)
							{
								bc7e_scalar::bc7e_compress_block_params p;
								init_bc7e_params(lvl, perc != 0, p);
								uint64_t out_blk[8 * 2];
								memset(out_blk, 0, sizeof(out_blk));
								bc7e_scalar::bc7e_compress_blocks(8, out_blk, pixels, &p);
								const uint32_t idx = lvl * 2u + static_cast<uint32_t>(perc);
								if (memcmp(out_blk, scalar_ref[idx], sizeof(out_blk)) != 0)
									parity_ok = false;
							}
						}
						const bc7e_scalar::bc7e_simd_dispatch_counters c = bc7e_scalar::bc7e_get_simd_dispatch_counters();
						uint64_t active_simd = 0;
						if (b == bc7e_scalar::bc7e_simd_backend::cSSE41)
							active_simd = c.m_k1_sse41 + c.m_k2_sse41 + c.m_k3_sse41;
						else if (b == bc7e_scalar::bc7e_simd_backend::cAVX2)
							active_simd = c.m_k1_avx2 + c.m_k2_avx2;
						else if (b == bc7e_scalar::bc7e_simd_backend::cNEON)
							active_simd = c.m_k1_neon + c.m_k2_neon + c.m_k3_neon;
						if (active_simd == 0)
							counters_ok = false;
					}

					R.check_assert("prim/bc7e_scalar_simd_parity", parity_ok);
					R.check_assert("prim/bc7e_scalar_dispatch_counters", counters_ok);
				}
			}

			// 1e. xbc7::idct_4x4 + idct_4x4_to_weights (in-range + +-2^27 edge values, scalar parity)
			{
				basisu::rand rng(0x5B071DC7u);
				sha256_ctx ctx;
				ctx.init();
				bool parity_ok = true;

				const int32_t extreme_vals[] = { -(1 << 27), -(1 << 27) + 1, -65536, -1, 0, 1, 65536, (1 << 27) - 1, (1 << 27) };
				for (uint32_t t = 0; t < 128; t++)
				{
					basist::xbc7::fixed16_16 src[16], dst_disp[16], dst_ref[16];
					int preds[16];
					for (uint32_t i = 0; i < 16; i++)
					{
						if (t < 96)
							src[i] = basist::xbc7::fixed16_16::from_raw(rng.irand(-64 * 65536, 64 * 65536));
						else if (t < 112)
							src[i] = basist::xbc7::fixed16_16::from_raw(extreme_vals[rng.irand(0, static_cast<int>(std::size(extreme_vals)) - 1)]);
						else
							src[i] = basist::xbc7::fixed16_16::from_raw(((i + t) & 1u) ? (1 << 27) : -(1 << 27));
						preds[i] = rng.irand(-32, 96);
					}

					basist::xbc7::idct_4x4(src, 4u, dst_disp, 4u);
					basist::xbc7::idct_4x4_scalar(src, 4u, dst_ref, 4u);
					for (uint32_t i = 0; i < 16; i++)
					{
						if (dst_disp[i].v != dst_ref[i].v)
							parity_ok = false;
						ctx.update_u32_le(static_cast<uint32_t>(dst_disp[i].v));
					}

					const uint32_t num_bits = 2u + (t % 3u); // 2..4 weight bits
					const int* pPred = ((t & 4u) != 0) ? preds : nullptr;
					uint8_t w_disp[16], w_ref[16];
					basist::xbc7::idct_4x4_to_weights(src, pPred, num_bits, w_disp);
					basist::xbc7::idct_4x4_to_weights_scalar(src, pPred, num_bits, w_ref);
					if (memcmp(w_disp, w_ref, 16) != 0)
						parity_ok = false;
					ctx.update(w_disp, 16);
				}
				R.check_assert("prim/xbc7_idct_4x4_scalar_parity", parity_ok);
				R.record_hash("prim/xbc7_idct_4x4", ctx.final_digest());
			}

			// 1f. metrics_fast (LDR fused-all + PSNR-HVS/HVS-M, ST == MT + multi-backend SIMD parity + dispatch counters + golden hash)
			{
				image perturbed(img_rgba64);
				basisu::rand mrng(0x4E71C501u);
				for (uint32_t y = 0; y < perturbed.get_height(); y++)
				{
					for (uint32_t x = 0; x < perturbed.get_width(); x++)
					{
						color_rgba& c = perturbed(x, y);
						c.r = clamp255(static_cast<int>(c.r) + mrng.irand(-6, 6));
						c.g = clamp255(static_cast<int>(c.g) + mrng.irand(-6, 6));
						c.b = clamp255(static_cast<int>(c.b) + mrng.irand(-6, 6));
						c.a = clamp255(static_cast<int>(c.a) + mrng.irand(-4, 4));
					}
				}

				auto ldr_all_equal = [](const ldr_image_metrics_all& a, const ldr_image_metrics_all& b) -> bool
				{
					return image_metrics_equal_bitwise(a.m_rgb, b.m_rgb) &&
						image_metrics_equal_bitwise(a.m_rgba, b.m_rgba) &&
						image_metrics_equal_bitwise(a.m_rg, b.m_rg) &&
						image_metrics_equal_bitwise(a.m_r, b.m_r) &&
						image_metrics_equal_bitwise(a.m_g, b.m_g) &&
						image_metrics_equal_bitwise(a.m_b, b.m_b) &&
						image_metrics_equal_bitwise(a.m_a, b.m_a) &&
						image_metrics_equal_bitwise(a.m_y709, b.m_y709) &&
						image_metrics_equal_bitwise(a.m_y601, b.m_y601);
				};

				ldr_image_metrics_all ldr_st, ldr_mt;
				const bool ok_ldr_st = calc_ldr_image_metrics_all_fast(img_rgba64, perturbed, ldr_st, nullptr);
				const bool ok_ldr_mt = calc_ldr_image_metrics_all_fast(img_rgba64, perturbed, ldr_mt, &jp);
				R.check_assert("prim/metrics_fast_ldr_st_mt_parity", ok_ldr_st && ok_ldr_mt && ldr_all_equal(ldr_st, ldr_mt));

				psnr_hvs_metrics hvs_st, hvs_mt;
				const bool ok_hvs_st = psnr_hvs_compute_metrics_fast(img_rgba64, perturbed, hvs_st, nullptr);
				const bool ok_hvs_mt = psnr_hvs_compute_metrics_fast(img_rgba64, perturbed, hvs_mt, &jp);
				R.check_assert("prim/metrics_fast_hvs_st_mt_parity", ok_hvs_st && ok_hvs_mt && psnr_hvs_metrics_equal_bitwise(hvs_st, hvs_mt));

				// Multi-backend SIMD parity & dispatch counters (metrics_is_backend_available already honors -no_simd!)
				{
					bool ldr_simd_ok = true;
					bool hvs_simd_ok = true;
					bool counters_ok = true;

					metrics_reset_simd_dispatch_counters();
					ldr_image_metrics_all ldr_sc;
					psnr_hvs_metrics hvs_sc;
					const bool ok_sc_l = calc_ldr_image_metrics_all_fast_ex(img_rgba64, perturbed, ldr_sc, metrics_simd_backend::cScalar, nullptr);
					const bool ok_sc_h = psnr_hvs_compute_metrics_fast_ex(img_rgba64, perturbed, hvs_sc, metrics_simd_backend::cScalar, nullptr);
					if (!ok_sc_l || !ldr_all_equal(ldr_sc, ldr_st))
						ldr_simd_ok = false;
					if (!ok_sc_h || !psnr_hvs_metrics_equal_bitwise(hvs_sc, hvs_st))
						hvs_simd_ok = false;
					{
						const metrics_simd_dispatch_counters sc = metrics_get_simd_dispatch_counters();
						if ((sc.m_ldr_scalar == 0) || (sc.m_hvs_scalar == 0) ||
							(sc.m_ldr_sse41 != 0) || (sc.m_ldr_avx2 != 0) || (sc.m_ldr_neon != 0) ||
							(sc.m_hvs_sse41 != 0) || (sc.m_hvs_avx2 != 0) || (sc.m_hvs_neon != 0))
							counters_ok = false;
					}

					const metrics_simd_backend simd_backends[] =
					{
						metrics_simd_backend::cSSE41,
						metrics_simd_backend::cAVX2,
						metrics_simd_backend::cNEON
					};
					for (metrics_simd_backend b : simd_backends)
					{
						if (!metrics_is_backend_available(b))
							continue;
						metrics_reset_simd_dispatch_counters();
						ldr_image_metrics_all ldr_b;
						psnr_hvs_metrics hvs_b;
						const bool ok_bl = calc_ldr_image_metrics_all_fast_ex(img_rgba64, perturbed, ldr_b, b, nullptr);
						const bool ok_bh = psnr_hvs_compute_metrics_fast_ex(img_rgba64, perturbed, hvs_b, b, nullptr);
						if (!ok_bl || !ldr_all_equal(ldr_b, ldr_sc))
							ldr_simd_ok = false;
						if (!ok_bh || !psnr_hvs_metrics_equal_bitwise(hvs_b, hvs_sc))
							hvs_simd_ok = false;

						const metrics_simd_dispatch_counters c = metrics_get_simd_dispatch_counters();
						uint64_t lc = 0, hc = 0;
						if (b == metrics_simd_backend::cSSE41) { lc = c.m_ldr_sse41; hc = c.m_hvs_sse41; }
						else if (b == metrics_simd_backend::cAVX2) { lc = c.m_ldr_avx2; hc = c.m_hvs_avx2; }
						else if (b == metrics_simd_backend::cNEON) { lc = c.m_ldr_neon; hc = c.m_hvs_neon; }
						if ((lc == 0) || (hc == 0))
							counters_ok = false;
					}

					R.check_assert("prim/metrics_fast_ldr_simd_parity", ldr_simd_ok);
					R.check_assert("prim/metrics_fast_hvs_simd_parity", hvs_simd_ok);
					R.check_assert("prim/metrics_fast_dispatch_counters", counters_ok);
				}

				// Hash exact IEEE-754 bits (m_psnr in image_metrics is already float-rounded;
				// narrow psnr_hvs dB values from double log10 to float for 29-bit libm margin while hashing full double MSEs).
				sha256_ctx ctx;
				ctx.init();
				const image_metrics* ldr_list[] =
				{
					&ldr_st.m_rgb, &ldr_st.m_rgba, &ldr_st.m_rg,
					&ldr_st.m_r, &ldr_st.m_g, &ldr_st.m_b, &ldr_st.m_a,
					&ldr_st.m_y709, &ldr_st.m_y601
				};
				for (const image_metrics* pm : ldr_list)
				{
					ctx.update_f64_le(pm->m_max);
					ctx.update_f64_le(pm->m_mean);
					ctx.update_f64_le(pm->m_mean_squared);
					ctx.update_f64_le(pm->m_rms);
					ctx.update_f32_le(static_cast<float>(pm->m_psnr));
				}
				const psnr_hvs_chan_metrics* hvs_list[] =
				{
					&hvs_st.m_y_601_8bit, &hvs_st.m_y_601_float,
					&hvs_st.m_chan[0], &hvs_st.m_chan[1], &hvs_st.m_chan[2], &hvs_st.m_chan[3],
					&hvs_st.m_rgb, &hvs_st.m_rgba
				};
				for (const psnr_hvs_chan_metrics* ph : hvs_list)
				{
					ctx.update_f64_le(ph->m_mseh_hvs);
					ctx.update_f64_le(ph->m_mseh_hvsm);
					ctx.update_f32_le(static_cast<float>(ph->m_psnr_hvs));
					ctx.update_f32_le(static_cast<float>(ph->m_psnr_hvsm));
				}
				R.record_hash("prim/metrics_fast", ctx.final_digest());
			}

			// 1g. resampler_fast (comprehensive down/up/aniso/NP2/1xN/Nx1, all 16 filters incl. gaussian,
			//     3 & 4 comps alpha preservation, CLAMP/WRAP/REFLECT, filter_scale 0.75/1.0/1.25, HDR imagef,
			//     3-way bitwise parity: fast SIMD == fast Scalar == classic Resampler, dispatch counters)
			{
				fast_resampler_simd_guard resamp_guard;
				const bool resamp_simd_on = fast_resampler_get_simd_enabled();

				// Build compact deterministic sub-images for upsampling & 1xN / Nx1 edge cases
				image img_32x32(32, 32);
				for (uint32_t y = 0; y < 32; y++)
					for (uint32_t x = 0; x < 32; x++)
						img_32x32(x, y) = img_rgba64(x * 2u, y * 2u);

				image img_17x23(17, 23);
				for (uint32_t y = 0; y < 23; y++)
					for (uint32_t x = 0; x < 17; x++)
						img_17x23(x, y) = img_np2_rgba(x * 3u, y * 2u);

				image img_1x17(1, 17);
				for (uint32_t y = 0; y < 17; y++)
					img_1x17(0, y) = img_rgba64(17, y * 3u);

				image img_17x1(17, 1);
				for (uint32_t x = 0; x < 17; x++)
					img_17x1(x, 0) = img_rgba64(x * 3u, 19);

				imagef hdr_32x32(32, 32);
				for (uint32_t y = 0; y < 32; y++)
					for (uint32_t x = 0; x < 32; x++)
						hdr_32x32(x, y) = img_hdr64(x * 2u, y * 2u);

				bool parity_ok = true;
				bool alpha_preserved_ok = true;
				bool counters_ok = true;
				uint64_t simd_x_total = 0, simd_y_total = 0, simd_io_total = 0;
				uint64_t scalar_x_total = 0, scalar_y_total = 0, scalar_io_total = 0;

				sha256_ctx ctx;
				ctx.init();

				const uint8_t kAlphaSentinelU8 = 0xA5u;
				const float kAlphaSentinelF32 = 42.5f;

				auto check_ldr_alpha_sentinel = [&](const image& dst) -> bool
				{
					for (uint32_t y = 0; y < dst.get_height(); y++)
						for (uint32_t x = 0; x < dst.get_width(); x++)
							if (dst(x, y).a != kAlphaSentinelU8)
								return false;
					return true;
				};

				auto check_hdr_alpha_sentinel = [&](const imagef& dst) -> bool
				{
					for (uint32_t y = 0; y < dst.get_height(); y++)
						for (uint32_t x = 0; x < dst.get_width(); x++)
							if (dst(x, y)[3] != kAlphaSentinelF32)
								return false;
					return true;
				};

				auto run_ldr_case = [&](const image& src, uint32_t dst_w, uint32_t dst_h,
					bool srgb, const char* pFilter, float scale,
					Resampler::Boundary_Op boundary_op, uint32_t num_comps, bool hash_it)
				{
					image dst_classic(dst_w, dst_h), dst_scalar(dst_w, dst_h), dst_simd(dst_w, dst_h);
					dst_classic.set_all(color_rgba(0x11, 0x22, 0x33, kAlphaSentinelU8));
					dst_scalar.set_all(color_rgba(0x11, 0x22, 0x33, kAlphaSentinelU8));
					dst_simd.set_all(color_rgba(0x11, 0x22, 0x33, kAlphaSentinelU8));

					bool ok_classic = false, ok_scalar = false, ok_simd = true;

					if (boundary_op == Resampler::BOUNDARY_REFLECT)
					{
						// Direct fast_resample_rgba8 (linear) vs classic Resampler(BOUNDARY_REFLECT);
						// REFLECT cases in this harness are linear-only and use filter_scale >= 1.0f.
						BASISU_ASSERT(!srgb);
						BASISU_ASSERT(scale >= 1.0f);
						ok_classic = classic_resample_rgba8_linear(src, dst_classic, pFilter, scale, boundary_op, num_comps);

						fast_resampler_set_simd_enabled(false);
						fast_resampler_reset_simd_dispatch_counters();
						ok_scalar = (fast_resample_rgba8(
							reinterpret_cast<const uint8_t*>(&src(0, 0)), src.get_width(), src.get_height(), src.get_pitch(),
							reinterpret_cast<uint8_t*>(&dst_scalar(0, 0)), dst_w, dst_h, dst_scalar.get_pitch(),
							false, pFilter, scale, scale, boundary_op, num_comps,
							nullptr, nullptr, nullptr, 0) == Resampler::STATUS_OKAY);
						{
							uint64_t xc = 0, yc = 0, ioc = 0;
							fast_resampler_get_simd_dispatch_counters(xc, yc, ioc);
							scalar_x_total += xc; scalar_y_total += yc; scalar_io_total += ioc;
						}

						if (resamp_simd_on)
						{
							fast_resampler_set_simd_enabled(true);
							fast_resampler_reset_simd_dispatch_counters();
							ok_simd = (fast_resample_rgba8(
								reinterpret_cast<const uint8_t*>(&src(0, 0)), src.get_width(), src.get_height(), src.get_pitch(),
								reinterpret_cast<uint8_t*>(&dst_simd(0, 0)), dst_w, dst_h, dst_simd.get_pitch(),
								false, pFilter, scale, scale, boundary_op, num_comps,
								nullptr, nullptr, nullptr, 0) == Resampler::STATUS_OKAY);
							uint64_t xc = 0, yc = 0, ioc = 0;
							fast_resampler_get_simd_dispatch_counters(xc, yc, ioc);
							simd_x_total += xc; simd_y_total += yc; simd_io_total += ioc;
						}
					}
					else
					{
						const bool wrap = (boundary_op == Resampler::BOUNDARY_WRAP);
						float used_classic = 0.0f, used_scalar = 0.0f, used_simd = 0.0f;
						ok_classic = image_resample(src, dst_classic, srgb, pFilter, scale, wrap, 0, num_comps, -1.0f, &used_classic, false);

						fast_resampler_set_simd_enabled(false);
						fast_resampler_reset_simd_dispatch_counters();
						ok_scalar = image_resample(src, dst_scalar, srgb, pFilter, scale, wrap, 0, num_comps, -1.0f, &used_scalar, true);
						{
							uint64_t xc = 0, yc = 0, ioc = 0;
							fast_resampler_get_simd_dispatch_counters(xc, yc, ioc);
							scalar_x_total += xc; scalar_y_total += yc; scalar_io_total += ioc;
						}
						if ((used_classic != scale) || (used_scalar != scale))
							parity_ok = false;

						if (resamp_simd_on)
						{
							fast_resampler_set_simd_enabled(true);
							fast_resampler_reset_simd_dispatch_counters();
							ok_simd = image_resample(src, dst_simd, srgb, pFilter, scale, wrap, 0, num_comps, -1.0f, &used_simd, true);
							uint64_t xc = 0, yc = 0, ioc = 0;
							fast_resampler_get_simd_dispatch_counters(xc, yc, ioc);
							simd_x_total += xc; simd_y_total += yc; simd_io_total += ioc;
							if (used_simd != scale)
								parity_ok = false;
						}
					}

					if (!ok_classic || !ok_scalar || !ok_simd)
						parity_ok = false;
					if (!images_ldr_equal_bitwise(dst_classic, dst_scalar))
						parity_ok = false;
					if (resamp_simd_on && !images_ldr_equal_bitwise(dst_scalar, dst_simd))
						parity_ok = false;

					if (num_comps == 3)
					{
						if (!check_ldr_alpha_sentinel(dst_classic) || !check_ldr_alpha_sentinel(dst_scalar) ||
							(resamp_simd_on && !check_ldr_alpha_sentinel(dst_simd)))
							alpha_preserved_ok = false;
					}

					if (hash_it)
					{
						const det_digest h = hash_image_ldr(dst_scalar);
						ctx.update(h.m_sha256.data(), h.m_sha256.size());
					}
				};

				auto run_hdr_case = [&](const imagef& src, uint32_t dst_w, uint32_t dst_h,
					const char* pFilter, float scale,
					Resampler::Boundary_Op boundary_op, uint32_t num_comps, bool hash_it)
				{
					imagef dst_classic(dst_w, dst_h), dst_scalar(dst_w, dst_h), dst_simd(dst_w, dst_h);
					dst_classic.set_all(vec4F(1.0f, 2.0f, 3.0f, kAlphaSentinelF32));
					dst_scalar.set_all(vec4F(1.0f, 2.0f, 3.0f, kAlphaSentinelF32));
					dst_simd.set_all(vec4F(1.0f, 2.0f, 3.0f, kAlphaSentinelF32));

					bool ok_classic = false, ok_scalar = false, ok_simd = true;

					if (boundary_op == Resampler::BOUNDARY_REFLECT)
					{
						BASISU_ASSERT(scale >= 1.0f);
						ok_classic = classic_resample_rgba_f32(src, dst_classic, pFilter, scale, boundary_op, num_comps);

						fast_resampler_set_simd_enabled(false);
						fast_resampler_reset_simd_dispatch_counters();
						ok_scalar = (fast_resample_rgba_f32(
							&src(0, 0)[0], src.get_width(), src.get_height(), src.get_pitch(),
							&dst_scalar(0, 0)[0], dst_w, dst_h, dst_scalar.get_pitch(),
							pFilter, scale, scale, boundary_op, num_comps) == Resampler::STATUS_OKAY);
						{
							uint64_t xc = 0, yc = 0, ioc = 0;
							fast_resampler_get_simd_dispatch_counters(xc, yc, ioc);
							scalar_x_total += xc; scalar_y_total += yc; scalar_io_total += ioc;
						}

						if (resamp_simd_on)
						{
							fast_resampler_set_simd_enabled(true);
							fast_resampler_reset_simd_dispatch_counters();
							ok_simd = (fast_resample_rgba_f32(
								&src(0, 0)[0], src.get_width(), src.get_height(), src.get_pitch(),
								&dst_simd(0, 0)[0], dst_w, dst_h, dst_simd.get_pitch(),
								pFilter, scale, scale, boundary_op, num_comps) == Resampler::STATUS_OKAY);
							uint64_t xc = 0, yc = 0, ioc = 0;
							fast_resampler_get_simd_dispatch_counters(xc, yc, ioc);
							simd_x_total += xc; simd_y_total += yc; simd_io_total += ioc;
						}
					}
					else
					{
						const bool wrap = (boundary_op == Resampler::BOUNDARY_WRAP);
						float used_classic = 0.0f, used_scalar = 0.0f, used_simd = 0.0f;
						ok_classic = image_resample(src, dst_classic, pFilter, scale, wrap, 0, num_comps, &used_classic, false);

						fast_resampler_set_simd_enabled(false);
						fast_resampler_reset_simd_dispatch_counters();
						ok_scalar = image_resample(src, dst_scalar, pFilter, scale, wrap, 0, num_comps, &used_scalar, true);
						{
							uint64_t xc = 0, yc = 0, ioc = 0;
							fast_resampler_get_simd_dispatch_counters(xc, yc, ioc);
							scalar_x_total += xc; scalar_y_total += yc; scalar_io_total += ioc;
						}
						if ((used_classic != scale) || (used_scalar != scale))
							parity_ok = false;

						if (resamp_simd_on)
						{
							fast_resampler_set_simd_enabled(true);
							fast_resampler_reset_simd_dispatch_counters();
							ok_simd = image_resample(src, dst_simd, pFilter, scale, wrap, 0, num_comps, &used_simd, true);
							uint64_t xc = 0, yc = 0, ioc = 0;
							fast_resampler_get_simd_dispatch_counters(xc, yc, ioc);
							simd_x_total += xc; simd_y_total += yc; simd_io_total += ioc;
							if (used_simd != scale)
								parity_ok = false;
						}
					}

					if (!ok_classic || !ok_scalar || !ok_simd)
						parity_ok = false;
					if (!images_hdr_equal_bitwise(dst_classic, dst_scalar))
						parity_ok = false;
					if (resamp_simd_on && !images_hdr_equal_bitwise(dst_scalar, dst_simd))
						parity_ok = false;

					if (num_comps == 3)
					{
						if (!check_hdr_alpha_sentinel(dst_classic) || !check_hdr_alpha_sentinel(dst_scalar) ||
							(resamp_simd_on && !check_hdr_alpha_sentinel(dst_simd)))
							alpha_preserved_ok = false;
					}

					if (hash_it)
					{
						const det_digest h = hash_image_hdr(dst_scalar);
						ctx.update(h.m_sha256.data(), h.m_sha256.size());
					}
				};

				// A) All 16 filter kernels (including newly-deterministic gaussian) in linear (srgb=false),
				//    exercising downsampling, upsampling, anisotropic, NP2, and CLAMP/WRAP/REFLECT!
				R.check_assert("prim/resampler_fast_filter_count_16", g_num_resample_filters == 16);
				for (int fi = 0; fi < g_num_resample_filters; fi++)
				{
					const char* pFname = g_resample_filters[fi].name;
					const Resampler::Boundary_Op bops[3] =
					{
						Resampler::BOUNDARY_CLAMP,
						Resampler::BOUNDARY_WRAP,
						Resampler::BOUNDARY_REFLECT
					};
					const Resampler::Boundary_Op bop = bops[fi % 3];
					const uint32_t comps = ((fi & 1) == 0) ? 4u : 3u;
					// Downsample every filter
					run_ldr_case(img_rgba64, 37, 29, false, pFname, 1.0f, bop, comps, true);
					// Upsample every filter
					run_ldr_case(img_32x32, 53, 47, false, pFname, 1.0f, bops[(fi + 1) % 3], (comps == 4u) ? 3u : 4u, true);
				}

				// B) Full geometry coverage (linear): down, up, aniso, NP2, 1xN, Nx1
				run_ldr_case(img_rgba64,   32, 32, false, "lanczos4", 1.0f, Resampler::BOUNDARY_CLAMP,   4, true); // 64->32 down
				run_ldr_case(img_np2_rgba, 17, 23, false, "mitchell", 1.0f, Resampler::BOUNDARY_WRAP,    4, true); // 59x53->17x23 down NP2
				run_ldr_case(img_1x17,      1,  9, false, "kaiser",   1.0f, Resampler::BOUNDARY_CLAMP,   4, true); // 1x17->1x9
				run_ldr_case(img_17x1,      9,  1, false, "gaussian", 1.0f, Resampler::BOUNDARY_REFLECT, 3, true); // 17x1->9x1
				run_ldr_case(img_32x32,    64, 64, false, "lanczos3", 1.0f, Resampler::BOUNDARY_CLAMP,   4, true); // 32->64 up
				run_ldr_case(img_np2_rgba, 97, 83, false, "catmullrom", 1.0f, Resampler::BOUNDARY_WRAP,  3, true); // 59x53->97x83 up NP2
				run_ldr_case(img_17x23,    53, 41, false, "bell",     1.0f, Resampler::BOUNDARY_REFLECT, 4, true); // 17x23->53x41 up NP2
				run_ldr_case(img_1x17,      1, 29, false, "tent",     1.0f, Resampler::BOUNDARY_CLAMP,   4, true); // 1x17->1x29 up
				run_ldr_case(img_rgba64,   91, 29, false, "lanczos4", 1.0f, Resampler::BOUNDARY_CLAMP,   4, true); // 64->91x29 aniso
				run_ldr_case(img_np2_rgba, 27, 89, false, "kaiser",   1.0f, Resampler::BOUNDARY_WRAP,    3, true); // 59x53->27x89 aniso

				// C) filter_scale 0.75 (ONLY on support >= 1.0 filters: mitchell, lanczos3) and 1.25 (lanczos4, gaussian)
				run_ldr_case(img_rgba64,   37, 29, false, "mitchell", 0.75f, Resampler::BOUNDARY_CLAMP,  4, true);
				run_ldr_case(img_32x32,    55, 49, false, "lanczos3", 0.75f, Resampler::BOUNDARY_WRAP,   3, true);
				run_ldr_case(img_rgba64,   37, 29, false, "lanczos4", 1.25f, Resampler::BOUNDARY_CLAMP,  4, true);
				run_ldr_case(img_np2_rgba, 41, 35, false, "gaussian", 1.25f, Resampler::BOUNDARY_REFLECT, 4, true);

				// D) sRGB=true 3-way parity broadly across geometries/modes + compact hashed subset
				run_ldr_case(img_rgba64,   37, 29, true, "lanczos4", 1.0f, Resampler::BOUNDARY_CLAMP, 4, true);  // hashed
				run_ldr_case(img_32x32,    64, 64, true, "mitchell", 1.0f, Resampler::BOUNDARY_CLAMP, 3, true);  // hashed
				run_ldr_case(img_rgba64,   48, 48, true, "kaiser",   1.0f, Resampler::BOUNDARY_WRAP,  4, true);  // hashed
				run_ldr_case(img_np2_rgba, 17, 23, true, "gaussian", 1.0f, Resampler::BOUNDARY_CLAMP, 4, false); // parity-only
				run_ldr_case(img_np2_rgba, 91, 29, true, "lanczos3", 0.75f, Resampler::BOUNDARY_WRAP, 3, false); // parity-only
				run_ldr_case(img_1x17,      1, 29, true, "tent",     1.0f, Resampler::BOUNDARY_CLAMP, 4, false); // parity-only
				run_ldr_case(img_17x1,      9,  1, true, "box",      1.0f, Resampler::BOUNDARY_WRAP,  4, false); // parity-only

				// E) HDR imagef up + down + aniso, 3 & 4 comps, CLAMP/WRAP/REFLECT, scales
				run_hdr_case(img_hdr64, 31, 27, "tent",     1.0f,  Resampler::BOUNDARY_CLAMP,   3, true); // down 3c clamp
				run_hdr_case(img_hdr64, 32, 32, "lanczos4", 1.0f,  Resampler::BOUNDARY_WRAP,    4, true); // down 4c wrap
				run_hdr_case(hdr_32x32, 53, 47, "mitchell", 0.75f, Resampler::BOUNDARY_CLAMP,   4, true); // up 4c clamp scale=0.75
				run_hdr_case(hdr_32x32, 49, 61, "gaussian", 1.25f, Resampler::BOUNDARY_REFLECT, 3, true); // up 3c reflect scale=1.25
				run_hdr_case(img_hdr64, 83, 29, "kaiser",   1.0f,  Resampler::BOUNDARY_CLAMP,   4, true); // aniso 4c

				if (resamp_simd_on)
				{
					if ((simd_x_total == 0) || (simd_y_total == 0) || (simd_io_total == 0) ||
						(scalar_x_total != 0) || (scalar_y_total != 0) || (scalar_io_total != 0))
						counters_ok = false;
				}
				else
				{
					if ((scalar_x_total != 0) || (scalar_y_total != 0) || (scalar_io_total != 0))
						counters_ok = false;
				}

				R.check_assert("prim/resampler_fast_3way_parity", parity_ok);
				R.check_assert("prim/resampler_fast_alpha_preserved", alpha_preserved_ok);
				R.check_assert("prim/resampler_fast_dispatch_counters", counters_ok);
				R.record_hash("prim/resampler_fast", ctx.final_digest());
			}

			// 1h. ETC1S hierarchical codebook 8-partition path (> 262,144 unique vectors):
			// verifies nullptr == job_pool(1) (== jp when MT) bit-exactness + golden hash.
			{
				typedef vec<6, float> det_vec6F;
				tree_vector_quant<det_vec6F> q;
				const uint32_t num_vecs = 262400; // > 65536 * 4 (262,144) threshold -> exercises 8-partition path
				const uint32_t num_partitions = 8;
				const uint32_t max_cb = 128;      // >= num_partitions * 16 (128) so 8-partition path does not early-out
				const uint32_t max_pcb = 16;

				q.get_training_vecs().reserve(num_vecs);
				basisu::rand crng(0xE7C15008u);
				for (uint32_t i = 0; i < num_vecs; i++)
				{
					// Exact dyadic floats; components 0..2 uniquely encode i (64 * 64 * 65 = 266,240 > num_vecs).
					det_vec6F v;
					v[0] = static_cast<float>(i & 63u) * (1.0f / 64.0f);
					v[1] = static_cast<float>((i >> 6) & 63u) * (1.0f / 64.0f);
					v[2] = static_cast<float>(i >> 12) * (1.0f / 64.0f);
					const uint32_t r = crng.urand32();
					v[3] = static_cast<float>(r & 255u) * (1.0f / 256.0f);
					v[4] = static_cast<float>((r >> 8) & 255u) * (1.0f / 256.0f);
					v[5] = static_cast<float>((r >> 16) & 255u) * (1.0f / 256.0f);
					q.add_training_vec(v, 1u + ((r >> 24) & 7u));
				}

				basisu::vector<uint_vec> cb_null, pcb_null;
				const bool ok_null = generate_hierarchical_codebook_threaded(
					q, max_cb, max_pcb, cb_null, pcb_null, num_partitions, nullptr, false);

				job_pool jp1(1);
				basisu::vector<uint_vec> cb_1t, pcb_1t;
				const bool ok_1t = generate_hierarchical_codebook_threaded(
					q, max_cb, max_pcb, cb_1t, pcb_1t, num_partitions, &jp1, false);

				R.check_assert("prim/etc1s_hier_codebook_8part_null_vs_1t",
					ok_null && ok_1t &&
					(cb_null.size() >= 64) && (cb_null.size() <= max_cb) &&
					(pcb_null.size() >= 8) && (pcb_null.size() <= max_pcb) &&
					codebooks_equal(cb_null, cb_1t) &&
					codebooks_equal(pcb_null, pcb_1t));

				if (can_run_mt_parity(jp))
				{
					basisu::vector<uint_vec> cb_nt, pcb_nt;
					const bool ok_nt = generate_hierarchical_codebook_threaded(
						q, max_cb, max_pcb, cb_nt, pcb_nt, num_partitions, &jp, false);
					R.check_assert("prim/etc1s_hier_codebook_8part_1t_vs_nt",
						ok_null && ok_nt &&
						codebooks_equal(cb_null, cb_nt) &&
						codebooks_equal(pcb_null, pcb_nt));
				}
				else
				{
					R.record_skipped_invariant("prim/etc1s_hier_codebook_8part_1t_vs_nt", "single-threaded");
				}

				sha256_ctx ctx;
				ctx.init();
				ctx.update_u32_le(static_cast<uint32_t>(cb_null.size()));
				for (const auto& c : cb_null)
				{
					ctx.update_u32_le(static_cast<uint32_t>(c.size()));
					for (uint32_t idx : c)
						ctx.update_u32_le(idx);
				}
				ctx.update_u32_le(static_cast<uint32_t>(pcb_null.size()));
				for (const auto& c : pcb_null)
				{
					ctx.update_u32_le(static_cast<uint32_t>(c.size()));
					for (uint32_t idx : c)
						ctx.update_u32_le(idx);
				}
				R.record_hash("prim/etc1s_hier_codebook_8part", ctx.final_digest());
			}

			// Shared block banks for real-time block encoders (1i..1q)
			basisu::vector<det_ldr_block_t> rgb64_blocks;
			basisu::vector<det_ldr_block_t> rgba64_blocks;
			extract_image_4x4_blocks(img_rgb64, rgb64_blocks);
			extract_image_4x4_blocks(img_rgba64, rgba64_blocks);
			const basisu::vector<det_ldr_block_t> edge_blocks = make_rt_edge_blocks();

			// Combined RGB + edge bank (opaque RGB blocks from img_rgb64 + 32 edge blocks)
			basisu::vector<det_ldr_block_t> rgb_and_edge;
			rgb_and_edge.reserve(rgb64_blocks.size() + edge_blocks.size());
			for (const auto& b : rgb64_blocks) rgb_and_edge.push_back(b);
			for (const auto& b : edge_blocks) rgb_and_edge.push_back(b);

			// Combined RGBA + edge bank (mixed-alpha blocks from img_rgba64 + 32 edge blocks)
			basisu::vector<det_ldr_block_t> rgba_and_edge;
			rgba_and_edge.reserve(rgba64_blocks.size() + edge_blocks.size());
			for (const auto& b : rgba64_blocks) rgba_and_edge.push_back(b);
			for (const auto& b : edge_blocks) rgba_and_edge.push_back(b);

			// Subset of 64 representative blocks (16 RGB + 16 RGBA + all 32 edge blocks) for heavier multi-preset loops
			basisu::vector<det_ldr_block_t> rep_rgb_blocks;
			basisu::vector<det_ldr_block_t> rep_rgba_blocks;
			rep_rgb_blocks.reserve(16 + edge_blocks.size());
			rep_rgba_blocks.reserve(16 + edge_blocks.size());
			for (uint32_t i = 0; i < 16; i++)
			{
				rep_rgb_blocks.push_back(rgb64_blocks[i * 16u + (i & 15u)]);
				rep_rgba_blocks.push_back(rgba64_blocks[i * 16u + (i & 15u)]);
			}
			for (const auto& b : edge_blocks)
			{
				bool all_op = true;
				for (uint32_t i = 0; i < 16; i++)
					if (b[i].a != 255) all_op = false;
				if (all_op)
					rep_rgb_blocks.push_back(b);
				rep_rgba_blocks.push_back(b);
			}

			const bool trans_simd_on = basist::basisu_transcoder_is_simd_enabled();
			BASISU_NOTE_UNUSED(trans_simd_on);

			// 1i. Real-time bc7f levels, modifiers & direct entry points
#if BASISD_SUPPORT_XUASTC
			{
				transcoder_simd_guard simd_guard;
				const bool toggle_ok = simd_guard.verify_toggle();
				bool simd_parity_ok = toggle_ok;
				bool exact_opaque_ok = toggle_ok;
				uint32_t exact_opaque_checked = 0;
				sha256_ctx ctx;
				ctx.init();

				auto is_block_opaque = [](const det_ldr_block_t& blk) -> bool
				{
					for (uint32_t i = 0; i < 16; i++)
						if (blk[i].a != 255)
							return false;
					return true;
				};

				auto run_bc7f_pass = [&](const basisu::vector<det_ldr_block_t>& bank, uint32_t flags, int mode_kind, bool check_exact_opaque)
				{
					// mode_kind: 0=auto_rgb, 1=auto_rgba, 2=rgb_analytical, 3=rgb_partial, 4=rgba_analytical, 5=rgba_partial
					for (const auto& blk : bank)
					{
						uint8_t out_cur[16] = {};
						uint8_t out_sc[16] = {};

						auto invoke_one = [&](uint8_t dst[16])
						{
							switch (mode_kind)
							{
							case 0: basist::bc7f::fast_pack_bc7_auto_rgb(dst, blk.data(), flags); break;
							case 1: basist::bc7f::fast_pack_bc7_auto_rgba(dst, blk.data(), flags); break;
							case 2: basist::bc7f::fast_pack_bc7_rgb_analytical(dst, blk.data(), flags); break;
							case 3: basist::bc7f::fast_pack_bc7_rgb_partial_analytical(dst, blk.data(), flags); break;
							case 4: basist::bc7f::fast_pack_bc7_rgba_analytical(dst, blk.data(), flags); break;
							default: basist::bc7f::fast_pack_bc7_rgba_partial_analytical(dst, blk.data(), flags); break;
							}
						};

						if (trans_simd_on)
						{
							basist::basisu_transcoder_set_use_simd_for_testing(true);
							invoke_one(out_cur);
							basist::basisu_transcoder_set_use_simd_for_testing(false);
							invoke_one(out_sc);
							basist::basisu_transcoder_set_use_simd_for_testing(true);
							if (memcmp(out_cur, out_sc, 16) != 0)
								simd_parity_ok = false;
						}
						else
						{
							invoke_one(out_cur);
						}

						if (check_exact_opaque && is_block_opaque(blk))
						{
							exact_opaque_checked++;
							basist::color_rgba unp[16];
							if (!basist::bc7u::unpack_bc7(out_cur, unp))
								exact_opaque_ok = false;
							else
							{
								for (uint32_t i = 0; i < 16; i++)
									if (unp[i].a != 255)
										exact_opaque_ok = false;
							}
						}

						ctx.update(out_cur, 16);
					}
				};

				// Analytical presets (0, Fastest, Faster, Fast, Default) + PartiallyAnalytical
				const uint32_t presets[] =
				{
					0u,
					basist::bc7f::cPackBC7FlagDefaultFastest,
					basist::bc7f::cPackBC7FlagDefaultFaster,
					basist::bc7f::cPackBC7FlagDefaultFast,
					basist::bc7f::cPackBC7FlagDefault,
					basist::bc7f::cPackBC7FlagDefaultPartiallyAnalytical
				};
				for (uint32_t fl : presets)
				{
					run_bc7f_pass(rep_rgb_blocks, fl, 0, false);
					run_bc7f_pass(rep_rgba_blocks, fl, 1, false);
				}

				// Non-analytical (brute force) on 10 representative edge/image blocks (keeps Debug/WASM fast)
				{
					basisu::vector<det_ldr_block_t> brute_rgb;
					basisu::vector<det_ldr_block_t> brute_rgba;
					brute_rgb.push_back(rgb64_blocks[19]);
					brute_rgb.push_back(rgb64_blocks[105]);
					brute_rgb.push_back(edge_blocks[0]);
					brute_rgb.push_back(edge_blocks[12]);
					brute_rgb.push_back(edge_blocks[18]);
					brute_rgba.push_back(rgba64_blocks[21]);
					brute_rgba.push_back(rgba64_blocks[140]);
					brute_rgba.push_back(edge_blocks[20]);
					brute_rgba.push_back(edge_blocks[22]);
					brute_rgba.push_back(edge_blocks[30]);
					run_bc7f_pass(brute_rgb, basist::bc7f::cPackBC7FlagDefaultNonAnalytical, 0, false);
					run_bc7f_pass(brute_rgba, basist::bc7f::cPackBC7FlagDefaultNonAnalytical, 1, false);
				}

				// Modifiers on BOTH cPackBC7FlagDefault AND cPackBC7FlagDefaultPartiallyAnalytical (RGB & RGBA)
				const uint32_t base_modes[2] =
				{
					basist::bc7f::cPackBC7FlagDefault,
					basist::bc7f::cPackBC7FlagDefaultPartiallyAnalytical
				};
				for (uint32_t bm : base_modes)
				{
					run_bc7f_pass(rep_rgb_blocks,  bm | basist::bc7f::cPackBC7FlagASTCCompatible,      0, false);
					run_bc7f_pass(rep_rgba_blocks, bm | basist::bc7f::cPackBC7FlagASTCCompatible,      1, false);
					run_bc7f_pass(rep_rgb_blocks,  bm | basist::bc7f::cPackBC7FlagDisableRGBDualPlane, 0, false);
					run_bc7f_pass(rep_rgba_blocks, bm | basist::bc7f::cPackBC7FlagDisableRGBDualPlane, 1, false);
					run_bc7f_pass(rep_rgb_blocks,  bm | basist::bc7f::cPackBC7FlagExactOpaqueAlpha,    0, true);
					run_bc7f_pass(rep_rgba_blocks, bm | basist::bc7f::cPackBC7FlagExactOpaqueAlpha,    1, true);
				}

				// Direct entry points
				run_bc7f_pass(rep_rgb_blocks,  basist::bc7f::cPackBC7FlagDefault,                    2, false);
				run_bc7f_pass(rep_rgb_blocks,  basist::bc7f::cPackBC7FlagDefaultPartiallyAnalytical, 3, false);
				run_bc7f_pass(rep_rgba_blocks, basist::bc7f::cPackBC7FlagDefault,                    4, false);
				run_bc7f_pass(rep_rgba_blocks, basist::bc7f::cPackBC7FlagDefaultPartiallyAnalytical, 5, false);

				if (trans_simd_on)
					R.check_assert("prim/rt_bc7f_simd_parity", simd_parity_ok);
				R.check_assert("prim/rt_bc7f_exact_opaque_alpha", exact_opaque_ok && (exact_opaque_checked > 0));
				R.record_hash("prim/rt_bc7f_levels", ctx.final_digest());
			}
#else
			R.record_expected_skip("prim/rt_bc7f_levels");
#endif

			// 1j. Real-time bc7f -> ASTC 4x4 (pixel -> ASTC and BC7 -> ASTC)
#if BASISD_SUPPORT_XUASTC
			{
				transcoder_simd_guard simd_guard;
				bool simd_parity_ok = simd_guard.verify_toggle();
				bool decode_ok = true;
				sha256_ctx ctx;
				ctx.init();

				const uint32_t astc_flags[] =
				{
					basist::bc7f::cPackBC7FlagDefaultFast,
					basist::bc7f::cPackBC7FlagDefault,
					basist::bc7f::cPackBC7FlagDefaultPartiallyAnalytical
				};

				// Pixel -> ASTC 4x4
				for (uint32_t fl : astc_flags)
				{
					for (const auto& blk : rep_rgba_blocks)
					{
						uint8_t out_cur[16] = {};
						uint8_t out_sc[16] = {};
						bool ok_cur = false, ok_sc = true;

						if (trans_simd_on)
						{
							basist::basisu_transcoder_set_use_simd_for_testing(true);
							ok_cur = basist::bc7f::fast_pack_astc(out_cur, blk.data(), fl);
							basist::basisu_transcoder_set_use_simd_for_testing(false);
							ok_sc = basist::bc7f::fast_pack_astc(out_sc, blk.data(), fl);
							basist::basisu_transcoder_set_use_simd_for_testing(true);
							if (!ok_cur || !ok_sc || (memcmp(out_cur, out_sc, 16) != 0))
								simd_parity_ok = false;
						}
						else
						{
							ok_cur = basist::bc7f::fast_pack_astc(out_cur, blk.data(), fl);
						}

						color_rgba unp[16];
						if (!ok_cur || !unpack_block(texture_format::cASTC_LDR_4x4, out_cur, unp, false))
							decode_ok = false;

						ctx.update(out_cur, 16);
					}
				}

				// BC7 -> ASTC 4x4 (pack BC7 blocks from both RGB & RGBA banks covering all BC7 modes)
				for (uint32_t bank_idx = 0; bank_idx < 2; bank_idx++)
				{
					const auto& bank = (bank_idx == 0) ? rep_rgb_blocks : rep_rgba_blocks;
					for (const auto& blk : bank)
					{
						uint8_t bc7_bytes[16] = {};
						if (bank_idx == 0)
							basist::bc7f::fast_pack_bc7_auto_rgb(bc7_bytes, blk.data(), basist::bc7f::cPackBC7FlagDefaultPartiallyAnalytical);
						else
							basist::bc7f::fast_pack_bc7_auto_rgba(bc7_bytes, blk.data(), basist::bc7f::cPackBC7FlagDefaultPartiallyAnalytical);
						basist::bc7_block bc7_blk;
						memcpy(&bc7_blk, bc7_bytes, 16);

						uint8_t out_cur[16] = {};
						uint8_t out_sc[16] = {};
						bool ok_cur = false, ok_sc = true;

						if (trans_simd_on)
						{
							basist::basisu_transcoder_set_use_simd_for_testing(true);
							ok_cur = basist::bc7f::fast_pack_astc(out_cur, bc7_blk, 0);
							basist::basisu_transcoder_set_use_simd_for_testing(false);
							ok_sc = basist::bc7f::fast_pack_astc(out_sc, bc7_blk, 0);
							basist::basisu_transcoder_set_use_simd_for_testing(true);
							if (!ok_cur || !ok_sc || (memcmp(out_cur, out_sc, 16) != 0))
								simd_parity_ok = false;
						}
						else
						{
							ok_cur = basist::bc7f::fast_pack_astc(out_cur, bc7_blk, 0);
						}

						color_rgba unp[16];
						if (!ok_cur || !unpack_block(texture_format::cASTC_LDR_4x4, out_cur, unp, false))
							decode_ok = false;

						ctx.update(out_cur, 16);
					}
				}

				if (trans_simd_on)
					R.check_assert("prim/rt_bc7f_astc_simd_parity", simd_parity_ok);
				R.check_assert("prim/rt_bc7f_astc_valid_decode", decode_ok);
				R.record_hash("prim/rt_bc7f_astc", ctx.final_digest());
			}
#else
			R.record_expected_skip("prim/rt_bc7f_astc");
#endif

			// 1k. Real-time etc1f (all 5 entry points + SIMD parity + memo invariance + valid ETC1 blocks)
#if BASISD_SUPPORT_XUASTC
			{
				transcoder_simd_guard simd_guard;
				bool simd_parity_ok = simd_guard.verify_toggle();
				bool memo_ok = true;
				bool valid_ok = true;
				sha256_ctx ctx;
				ctx.init();

				basist::pack_etc1_etc2_state st_cur, st_sc;

				// (1) pack_etc1 on img_rgb64 + 32 edge blocks (includes repeated identical solids back-to-back)
				for (const auto& blk : rgb_and_edge)
				{
					uint8_t out_cur[8] = {}, out_sc[8] = {}, out_fresh[8] = {};
					basist::pack_etc1_etc2_state st_fresh;

					if (trans_simd_on)
					{
						basist::basisu_transcoder_set_use_simd_for_testing(true);
						basist::etc1f::pack_etc1(out_cur, blk.data(), st_cur);
						basist::etc1f::pack_etc1(out_fresh, blk.data(), st_fresh);
						basist::basisu_transcoder_set_use_simd_for_testing(false);
						basist::etc1f::pack_etc1(out_sc, blk.data(), st_sc);
						basist::basisu_transcoder_set_use_simd_for_testing(true);
						if (memcmp(out_cur, out_sc, 8) != 0)
							simd_parity_ok = false;
					}
					else
					{
						basist::etc1f::pack_etc1(out_cur, blk.data(), st_cur);
						basist::etc1f::pack_etc1(out_fresh, blk.data(), st_fresh);
					}

					if (memcmp(out_cur, out_fresh, 8) != 0)
						memo_ok = false;
					if (!is_etc1_compatible_block(out_cur))
						valid_ok = false;
					ctx.update(out_cur, 8);
				}

				// (2) pack_etc1_grayscale on img_rgba64 alpha + edge blocks alpha & R
				for (const auto& blk : rgba_and_edge)
				{
					uint8_t gray[16];
					for (uint32_t i = 0; i < 16; i++)
						gray[i] = blk[i].a;

					uint8_t out_cur[8] = {}, out_sc[8] = {};
					if (trans_simd_on)
					{
						basist::basisu_transcoder_set_use_simd_for_testing(true);
						basist::etc1f::pack_etc1_grayscale(out_cur, gray, st_cur);
						basist::basisu_transcoder_set_use_simd_for_testing(false);
						basist::etc1f::pack_etc1_grayscale(out_sc, gray, st_sc);
						basist::basisu_transcoder_set_use_simd_for_testing(true);
						if (memcmp(out_cur, out_sc, 8) != 0)
							simd_parity_ok = false;
					}
					else
					{
						basist::etc1f::pack_etc1_grayscale(out_cur, gray, st_cur);
					}
					if (!is_etc1_compatible_block(out_cur))
						valid_ok = false;
					ctx.update(out_cur, 8);
				}

				// (3) pack_etc1_solid (repeated non-gray & gray colors to hit memo)
				{
					const basist::color_rgba solid_colors[] =
					{
						basist::color_rgba(0, 0, 0, 255),
						basist::color_rgba(255, 255, 255, 255),
						basist::color_rgba(123, 45, 211, 255),
						basist::color_rgba(123, 45, 211, 255), // repeat -> memo hit
						basist::color_rgba(128, 128, 128, 255),
						basist::color_rgba(128, 128, 128, 255),
						basist::color_rgba(17, 240, 89, 255),
						basist::color_rgba(251, 13, 2, 255),
						basist::color_rgba(64, 192, 127, 255),
						basist::color_rgba(64, 192, 127, 255)  // repeat -> memo hit
					};
					basist::pack_etc1_etc2_state s_cur, s_sc;
					for (const basist::color_rgba& sc_col : solid_colors)
					{
						uint8_t out_cur[8] = {}, out_sc[8] = {}, out_fresh[8] = {};
						basist::pack_etc1_etc2_state s_fresh;
						if (trans_simd_on)
						{
							basist::basisu_transcoder_set_use_simd_for_testing(true);
							basist::etc1f::pack_etc1_solid(out_cur, sc_col, s_cur, false);
							basist::etc1f::pack_etc1_solid(out_fresh, sc_col, s_fresh, false);
							basist::basisu_transcoder_set_use_simd_for_testing(false);
							basist::etc1f::pack_etc1_solid(out_sc, sc_col, s_sc, false);
							basist::basisu_transcoder_set_use_simd_for_testing(true);
							if (memcmp(out_cur, out_sc, 8) != 0)
								simd_parity_ok = false;
						}
						else
						{
							basist::etc1f::pack_etc1_solid(out_cur, sc_col, s_cur, false);
							basist::etc1f::pack_etc1_solid(out_fresh, sc_col, s_fresh, false);
						}
						if (memcmp(out_cur, out_fresh, 8) != 0)
							memo_ok = false;
						if (!is_etc1_compatible_block(out_cur))
							valid_ok = false;
						ctx.update(out_cur, 8);
					}
				}

				// (4) pack_etc1_solid_subblocks & (5) pack_etc1_grayscale_solid_subblocks (flip = 0, 1)
				for (uint32_t ei = 0; ei < edge_blocks.size(); ei++)
				{
					const auto& blk = edge_blocks[ei];
					uint8_t gray[16];
					for (uint32_t i = 0; i < 16; i++)
						gray[i] = blk[i].r;

					for (uint32_t flip = 0; flip < 2; flip++)
					{
						uint32_t sum_r[2] = {}, sum_g[2] = {}, sum_b[2] = {}, sum_y[2] = {};
						for (uint32_t y = 0; y < 4; y++)
						{
							for (uint32_t x = 0; x < 4; x++)
							{
								const uint32_t sub = flip ? (y >> 1) : (x >> 1);
								const basist::color_rgba& c = blk[y * 4 + x];
								sum_r[sub] += c.r;
								sum_g[sub] += c.g;
								sum_b[sub] += c.b;
								sum_y[sub] += gray[y * 4 + x];
							}
						}
						basist::color_rgba means[2];
						uint8_t gmeans[2];
						for (uint32_t s = 0; s < 2; s++)
						{
							means[s] = basist::color_rgba(
								static_cast<uint8_t>((sum_r[s] + 4u) >> 3),
								static_cast<uint8_t>((sum_g[s] + 4u) >> 3),
								static_cast<uint8_t>((sum_b[s] + 4u) >> 3),
								255);
							gmeans[s] = static_cast<uint8_t>((sum_y[s] + 4u) >> 3);
						}

						uint8_t out_cur[8] = {}, out_sc[8] = {};
						uint8_t gout_cur[8] = {}, gout_sc[8] = {};
						if (trans_simd_on)
						{
							basist::basisu_transcoder_set_use_simd_for_testing(true);
							basist::etc1f::pack_etc1_solid_subblocks(out_cur, blk.data(), means, flip);
							basist::etc1f::pack_etc1_grayscale_solid_subblocks(gout_cur, gray, gmeans, flip);
							basist::basisu_transcoder_set_use_simd_for_testing(false);
							basist::etc1f::pack_etc1_solid_subblocks(out_sc, blk.data(), means, flip);
							basist::etc1f::pack_etc1_grayscale_solid_subblocks(gout_sc, gray, gmeans, flip);
							basist::basisu_transcoder_set_use_simd_for_testing(true);
							if ((memcmp(out_cur, out_sc, 8) != 0) || (memcmp(gout_cur, gout_sc, 8) != 0))
								simd_parity_ok = false;
						}
						else
						{
							basist::etc1f::pack_etc1_solid_subblocks(out_cur, blk.data(), means, flip);
							basist::etc1f::pack_etc1_grayscale_solid_subblocks(gout_cur, gray, gmeans, flip);
						}
						if (!is_etc1_compatible_block(out_cur) || !is_etc1_compatible_block(gout_cur))
							valid_ok = false;
						ctx.update(out_cur, 8);
						ctx.update(gout_cur, 8);
					}
				}

				if (trans_simd_on)
					R.check_assert("prim/rt_etc1f_simd_parity", simd_parity_ok);
				R.check_assert("prim/rt_etc1f_memo_invariance", memo_ok);
				R.check_assert("prim/rt_etc1f_valid_blocks", valid_ok);
				R.record_hash("prim/rt_etc1f", ctx.final_digest());
			}
#else
			R.record_expected_skip("prim/rt_etc1f");
#endif

			// 1l. Real-time etc2f (hq=false/true, unhinted & hinted) + EAC (normal & HQ, stride=1 & 4)
#if BASISD_SUPPORT_XUASTC && BASISD_SUPPORT_FULL_ETC2_ENCODER && BASISD_SUPPORT_UASTC
			{
				transcoder_simd_guard simd_guard;
				bool simd_parity_ok = simd_guard.verify_toggle();
				bool hint_nonreg_ok = true;
				bool eac_stride_ok = true;
				uint32_t ret_mode_mask = 0;
				uint32_t blk_mode_mask = 0;
				sha256_ctx ctx;
				ctx.init();

				auto calc_rgb_sse = [](const color_rgba a[16], const basist::color_rgba b[16]) -> uint64_t
				{
					uint64_t sse = 0;
					for (uint32_t i = 0; i < 16; i++)
					{
						const int dr = static_cast<int>(a[i].r) - static_cast<int>(b[i].r);
						const int dg = static_cast<int>(a[i].g) - static_cast<int>(b[i].g);
						const int db = static_cast<int>(a[i].b) - static_cast<int>(b[i].b);
						sse += static_cast<uint64_t>(dr * dr + dg * dg + db * db);
					}
					return sse;
				};

				for (int hq_i = 0; hq_i < 2; hq_i++)
				{
					const bool hq = (hq_i != 0);
					basist::pack_etc1_etc2_state st_cur, st_sc, st_hint;

					for (const auto& blk : rgb_and_edge)
					{
						// Unhinted
						uint8_t out_cur[8] = {}, out_sc[8] = {};
						uint32_t m_cur = 0, m_sc = 0;
						if (trans_simd_on)
						{
							basist::basisu_transcoder_set_use_simd_for_testing(true);
							m_cur = basist::etc2f::pack_etc2(out_cur, blk.data(), st_cur, hq, nullptr);
							basist::basisu_transcoder_set_use_simd_for_testing(false);
							m_sc = basist::etc2f::pack_etc2(out_sc, blk.data(), st_sc, hq, nullptr);
							basist::basisu_transcoder_set_use_simd_for_testing(true);
							if ((m_cur != m_sc) || (memcmp(out_cur, out_sc, 8) != 0))
								simd_parity_ok = false;
						}
						else
						{
							m_cur = basist::etc2f::pack_etc2(out_cur, blk.data(), st_cur, hq, nullptr);
						}

						ret_mode_mask |= (1u << m_cur);
						const etc2_rgb_block_mode bm = get_etc2_rgb_block_mode(out_cur);
						if ((bm == etc2_rgb_block_mode::cIndividual) || (bm == etc2_rgb_block_mode::cDifferential))
							blk_mode_mask |= (1u << 0);
						else if (bm == etc2_rgb_block_mode::cPlanar)
							blk_mode_mask |= (1u << 1);
						else if (bm == etc2_rgb_block_mode::cT)
							blk_mode_mask |= (1u << 2);
						else if (bm == etc2_rgb_block_mode::cH)
							blk_mode_mask |= (1u << 3);

						ctx.update(out_cur, 8);

						// Hinted (using valid plain ETC1 block from etc1f::pack_etc1)
						uint8_t hint_blk[8] = {};
						basist::etc1f::pack_etc1(hint_blk, blk.data(), st_hint);

						uint8_t hout_cur[8] = {}, hout_sc[8] = {};
						uint32_t hm_cur = 0, hm_sc = 0;
						basist::pack_etc1_etc2_state hst_cur, hst_sc;
						if (trans_simd_on)
						{
							basist::basisu_transcoder_set_use_simd_for_testing(true);
							hm_cur = basist::etc2f::pack_etc2(hout_cur, blk.data(), hst_cur, hq, hint_blk);
							basist::basisu_transcoder_set_use_simd_for_testing(false);
							hm_sc = basist::etc2f::pack_etc2(hout_sc, blk.data(), hst_sc, hq, hint_blk);
							basist::basisu_transcoder_set_use_simd_for_testing(true);
							if ((hm_cur != hm_sc) || (memcmp(hout_cur, hout_sc, 8) != 0))
								simd_parity_ok = false;
						}
						else
						{
							hm_cur = basist::etc2f::pack_etc2(hout_cur, blk.data(), hst_cur, hq, hint_blk);
						}

						color_rgba unp_hint[16], unp_out[16];
						unpack_etc2_rgb(hint_blk, unp_hint);
						unpack_etc2_rgb(hout_cur, unp_out);
						if (calc_rgb_sse(unp_out, blk.data()) > calc_rgb_sse(unp_hint, blk.data()))
							hint_nonreg_ok = false;

						ctx.update(hout_cur, 8);
					}
				}

				// EAC normal & HQ (stride=1 & stride=4) on img_rgba64 alpha + 32 edge blocks
				for (const auto& blk : rgba_and_edge)
				{
					uint8_t a_tight[16];
					for (uint32_t i = 0; i < 16; i++)
						a_tight[i] = blk[i].a;
					const uint8_t* pAlpha_s4 = &blk[0].a;

					for (int hq_i = 0; hq_i < 2; hq_i++)
					{
						uint8_t s1_cur[8] = {}, s4_cur[8] = {};
						uint8_t s1_sc[8] = {}, s4_sc[8] = {};

						auto run_eac = [&](uint8_t* dst, const uint8_t* src, uint32_t stride)
						{
							if (hq_i == 0)
								basist::pack_eac(dst, src, stride);
							else
								basist::pack_eac_high_quality(dst, src, stride);
						};

						if (trans_simd_on)
						{
							basist::basisu_transcoder_set_use_simd_for_testing(true);
							run_eac(s1_cur, a_tight, 1);
							run_eac(s4_cur, pAlpha_s4, 4);
							basist::basisu_transcoder_set_use_simd_for_testing(false);
							run_eac(s1_sc, a_tight, 1);
							run_eac(s4_sc, pAlpha_s4, 4);
							basist::basisu_transcoder_set_use_simd_for_testing(true);
							if ((memcmp(s1_cur, s1_sc, 8) != 0) || (memcmp(s4_cur, s4_sc, 8) != 0))
								simd_parity_ok = false;
						}
						else
						{
							run_eac(s1_cur, a_tight, 1);
							run_eac(s4_cur, pAlpha_s4, 4);
						}

						if (memcmp(s1_cur, s4_cur, 8) != 0)
							eac_stride_ok = false;

						ctx.update(s1_cur, 8);
					}
				}

				if (trans_simd_on)
					R.check_assert("prim/rt_etc2f_eac_simd_parity", simd_parity_ok);
				R.check_assert("prim/rt_etc2f_all_modes_hit", (ret_mode_mask == 0xFu) && (blk_mode_mask == 0xFu));
				R.check_assert("prim/rt_etc2f_hint_nonregression", hint_nonreg_ok);
				R.check_assert("prim/rt_eac_stride_parity", eac_stride_ok);
				R.record_hash("prim/rt_etc2f_eac", ctx.final_digest());
			}
#else
			R.record_expected_skip("prim/rt_etc2f_eac");
#endif

			// 1m. Real-time encode_bc1 (all 4 flag combos + solid + UseSelectors) & encode_bc4 (stride=1 & 4)
#if BASISD_SUPPORT_UASTC
			{
				transcoder_simd_guard simd_guard;
				bool simd_parity_ok = simd_guard.verify_toggle();
				bool bc1_4color_ok = true;
				bool bc4_stride_ok = true;
				bool bc4_hit_mode8 = false;
				bool bc4_hit_mode6 = false;
				sha256_ctx ctx;
				ctx.init();

				auto is_bc1_4color = [](const uint8_t blk[8]) -> bool
				{
					const uint16_t c0 = static_cast<uint16_t>(blk[0]) | (static_cast<uint16_t>(blk[1]) << 8);
					const uint16_t c1 = static_cast<uint16_t>(blk[2]) | (static_cast<uint16_t>(blk[3]) << 8);
					return c0 > c1;
				};

				// (1) encode_bc1 at all 4 non-UseSelectors flag combos
				const uint32_t bc1_flags[4] =
				{
					0u,
					basist::cEncodeBC1HighQuality,
					basist::cEncodeBC1HigherQuality,
					basist::cEncodeBC1HighQuality | basist::cEncodeBC1HigherQuality
				};
				for (uint32_t fl : bc1_flags)
				{
					for (const auto& blk : rgb_and_edge)
					{
						uint8_t out_cur[8] = {}, out_sc[8] = {};
						if (trans_simd_on)
						{
							basist::basisu_transcoder_set_use_simd_for_testing(true);
							basist::encode_bc1(out_cur, reinterpret_cast<const uint8_t*>(blk.data()), fl);
							basist::basisu_transcoder_set_use_simd_for_testing(false);
							basist::encode_bc1(out_sc, reinterpret_cast<const uint8_t*>(blk.data()), fl);
							basist::basisu_transcoder_set_use_simd_for_testing(true);
							if (memcmp(out_cur, out_sc, 8) != 0)
								simd_parity_ok = false;
						}
						else
						{
							basist::encode_bc1(out_cur, reinterpret_cast<const uint8_t*>(blk.data()), fl);
						}
						if (!is_bc1_4color(out_cur))
							bc1_4color_ok = false;
						ctx.update(out_cur, 8);
					}
				}

				// (2) encode_bc1_solid_block
				{
					const uint8_t solid_rgb[][3] =
					{
						{ 0, 0, 0 }, { 255, 255, 255 }, { 128, 128, 128 },
						{ 255, 0, 0 }, { 0, 255, 0 }, { 0, 0, 255 },
						{ 123, 45, 211 }, { 17, 240, 89 }, { 1, 1, 1 }, { 254, 254, 254 }
					};
					for (const auto& s : solid_rgb)
					{
						uint8_t out[8] = {};
						basist::encode_bc1_solid_block(out, s[0], s[1], s[2]);
						if (!is_bc1_4color(out))
							bc1_4color_ok = false;
						ctx.update(out, 8);
					}
				}

				// (3) encode_bc1 with cEncodeBC1UseSelectors (scalar-only; pre-seed varied deterministic 32-bit selector words in pDst[4..7])
				{
					basisu::rand sel_rng(0xBC15E101u);
					const uint32_t fixed_sels[] = { 0x00000000u, 0x55555555u, 0xAAAAAAAAu, 0xE4E4E4E4u, 0xF0F00F0Fu, 0x01234567u };
					for (uint32_t i = 0; i < edge_blocks.size(); i++)
					{
						const uint32_t sel_word = (i < std::size(fixed_sels)) ? fixed_sels[i] : sel_rng.urand32();
						const uint32_t use_flags[2] =
						{
							basist::cEncodeBC1UseSelectors,
							basist::cEncodeBC1UseSelectors | basist::cEncodeBC1HighQuality
						};
						for (uint32_t ufl : use_flags)
						{
							uint8_t out[8] = {};
							out[4] = static_cast<uint8_t>(sel_word & 0xFFu);
							out[5] = static_cast<uint8_t>((sel_word >> 8) & 0xFFu);
							out[6] = static_cast<uint8_t>((sel_word >> 16) & 0xFFu);
							out[7] = static_cast<uint8_t>((sel_word >> 24) & 0xFFu);
							basist::encode_bc1(out, reinterpret_cast<const uint8_t*>(edge_blocks[i].data()), ufl);
							ctx.update(out, 8);
						}
					}
				}

				// (4) encode_bc4 (stride=1 & stride=4) on img_rgba64 alpha + 32 edge blocks
				for (const auto& blk : rgba_and_edge)
				{
					uint8_t a_tight[16];
					for (uint32_t i = 0; i < 16; i++)
						a_tight[i] = blk[i].a;
					const uint8_t* pAlpha_s4 = &blk[0].a;

					uint8_t s1_cur[8] = {}, s4_cur[8] = {};
					uint8_t s1_sc[8] = {}, s4_sc[8] = {};
					if (trans_simd_on)
					{
						basist::basisu_transcoder_set_use_simd_for_testing(true);
						basist::encode_bc4(s1_cur, a_tight, 1);
						basist::encode_bc4(s4_cur, pAlpha_s4, 4);
						basist::basisu_transcoder_set_use_simd_for_testing(false);
						basist::encode_bc4(s1_sc, a_tight, 1);
						basist::encode_bc4(s4_sc, pAlpha_s4, 4);
						basist::basisu_transcoder_set_use_simd_for_testing(true);
						if ((memcmp(s1_cur, s1_sc, 8) != 0) || (memcmp(s4_cur, s4_sc, 8) != 0))
							simd_parity_ok = false;
					}
					else
					{
						basist::encode_bc4(s1_cur, a_tight, 1);
						basist::encode_bc4(s4_cur, pAlpha_s4, 4);
					}

					if (memcmp(s1_cur, s4_cur, 8) != 0)
						bc4_stride_ok = false;

					if (s1_cur[0] > s1_cur[1])
						bc4_hit_mode8 = true;
					else if (s1_cur[0] < s1_cur[1])
						bc4_hit_mode6 = true;

					ctx.update(s1_cur, 8);
				}

				if (trans_simd_on)
					R.check_assert("prim/rt_bc1_bc4_simd_parity", simd_parity_ok);
				R.check_assert("prim/rt_bc1_opaque_4color", bc1_4color_ok);
				R.check_assert("prim/rt_bc4_modes_and_stride", bc4_stride_ok && bc4_hit_mode8 && bc4_hit_mode6);
				R.record_hash("prim/rt_bc1_bc4", ctx.final_digest());
			}
#else
			R.record_expected_skip("prim/rt_bc1_bc4");
#endif

			// 1o. Real-time HDR block encoders: astc_hdr_4x4_rt & astc_6x6_hdr::fast_encode_bc6h
			//     STRICTLY valid non-negative finite half-floats ONLY (ZERO NaN, ZERO +-Inf, ZERO negatives!)
#if BASISD_SUPPORT_UASTC_HDR && BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC
			{
				const basist::half_float kAstcMaxHalf = basist::astc_hdr_4x4_rt::MAX_ENCODABLE_HALF;
				const basist::half_float kBc6hMaxHalf = static_cast<basist::half_float>(basist::MAX_BC6H_HALF_FLOAT_AS_UINT);

				basisu::vector<det_hdr_block_t> hdr_astc_blocks;
				basisu::vector<det_hdr_block_t> hdr_bc6h_blocks;
				// 64 representative 4x4 blocks across img_hdr64 (every 4th block)
				for (uint32_t by = 0; by < 16; by += 2)
				{
					for (uint32_t bx = 0; bx < 16; bx += 2)
					{
						det_hdr_block_t ba, bb;
						for (uint32_t py = 0; py < 4; py++)
						{
							for (uint32_t px = 0; px < 4; px++)
							{
								const vec4F& p = img_hdr64(bx * 4u + px, by * 4u + py);
								const uint32_t ti = py * 4u + px;
								for (uint32_t c = 0; c < 3; c++)
								{
									ba[ti * 3u + c] = float_to_valid_nonneg_half(p[c], kAstcMaxHalf);
									bb[ti * 3u + c] = float_to_valid_nonneg_half(p[c], kBc6hMaxHalf);
								}
							}
						}
						hdr_astc_blocks.push_back(ba);
						hdr_bc6h_blocks.push_back(bb);
					}
				}

				const basisu::vector<det_hdr_block_t> astc_edge = make_rt_hdr_edge_blocks(kAstcMaxHalf);
				const basisu::vector<det_hdr_block_t> bc6h_edge = make_rt_hdr_edge_blocks(kBc6hMaxHalf);
				for (const auto& b : astc_edge) hdr_astc_blocks.push_back(b);
				for (const auto& b : bc6h_edge) hdr_bc6h_blocks.push_back(b);

				bool valid_ok = true;
				sha256_ctx ctx;
				ctx.init();

				auto check_hdr_unpacked = [](const vec4F unp[16]) -> bool
				{
					for (uint32_t i = 0; i < 16; i++)
					{
						for (uint32_t c = 0; c < 3; c++)
						{
							if (!std::isfinite(unp[i][c]) || (unp[i][c] < 0.0f))
								return false;
						}
					}
					return true;
				};

				// (1) astc_hdr_4x4_rt::encode_block: hq=false, hq=true, and m_full_submode_search=true
				for (uint32_t cfg = 0; cfg < 3; cfg++)
				{
					basist::astc_hdr_4x4_rt::encoder_params ep;
					ep.set_high_quality(cfg != 0);
					ep.m_full_submode_search = (cfg == 2);

					for (uint32_t bi = 0; bi < hdr_astc_blocks.size(); bi++)
					{
						// Keep full_submode_search focused on 16 image blocks + all 8 edge blocks
						if ((cfg == 2) && (bi < 64u) && ((bi & 3u) != 0u))
							continue;
						astc_helpers::astc_block phys_blk;
						memset(&phys_blk, 0, sizeof(phys_blk));
						if (!basist::astc_hdr_4x4_rt::encode_block(hdr_astc_blocks[bi].data(), phys_blk, ep))
							valid_ok = false;
						vec4F unp[16];
						if (!unpack_block_hdr(texture_format::cASTC_HDR_4x4, &phys_blk, unp) || !check_hdr_unpacked(unp))
							valid_ok = false;
						ctx.update(phys_blk.m_vals, 16);
					}
				}

				// (2) astc_6x6_hdr::fast_encode_bc6h: normal & HQ
				for (uint32_t cfg = 0; cfg < 2; cfg++)
				{
					basist::astc_6x6_hdr::fast_bc6h_params bp;
					bp.init();
					if (cfg == 0)
					{
						bp.m_max_2subset_pats_to_try = 0;
						bp.m_num_diff_endpoint_modes_to_try = basist::astc_6x6_hdr::BC6H_NUM_DIFF_ENDPOINT_MODES_TO_TRY_2;
						bp.m_brute_force_weight4_assignment = false;
					}
					else
					{
						bp.m_hq_ls = true;
						bp.m_max_2subset_pats_to_try = 4;
						bp.m_num_diff_endpoint_modes_to_try = basist::astc_6x6_hdr::BC6H_NUM_DIFF_ENDPOINT_MODES_TO_TRY_4;
						bp.m_brute_force_weight4_assignment = true;
					}

					for (const auto& blk : hdr_bc6h_blocks)
					{
						basist::bc6h_block out_blk;
						memset(&out_blk, 0, sizeof(out_blk));
						basist::astc_6x6_hdr::fast_encode_bc6h(blk.data(), &out_blk, bp);
						vec4F unp[16];
						if (!unpack_block_hdr(texture_format::cBC6HUnsigned, &out_blk, unp) || !check_hdr_unpacked(unp))
							valid_ok = false;
						ctx.update(out_blk.m_bytes, 16);
					}
				}

				R.check_assert("prim/rt_hdr_astc4x4_bc6h_valid", valid_ok);
				R.record_hash("prim/rt_hdr_astc4x4_bc6h", ctx.final_digest());
			}
#else
			R.record_expected_skip("prim/rt_hdr_astc4x4_bc6h");
#endif

			// 1p. Real-time bc7_mode_5_encoder (hq=false & hq=true, always mutable local pixel copy)
#if BASISD_SUPPORT_BC7_MODE5
			{
				bool valid_ok = true;
				sha256_ctx ctx;
				ctx.init();

				const basisu::vector<det_ldr_block_t>* banks[3] = { &rgb64_blocks, &rgba64_blocks, &edge_blocks };
				for (int hq_i = 0; hq_i < 2; hq_i++)
				{
					const bool hq = (hq_i != 0);
					for (const auto* pBank : banks)
					{
						for (const auto& blk : *pBank)
						{
							basist::color32 pixels_copy[16];
							for (uint32_t i = 0; i < 16; i++)
								pixels_copy[i].set(blk[i].r, blk[i].g, blk[i].b, blk[i].a);

							uint8_t dst[16] = {};
							basist::bc7_mode_5_encoder::encode_bc7_mode_5_block(dst, pixels_copy, hq);

#if BASISD_SUPPORT_XUASTC
							basist::color_rgba unp[16];
							if ((basist::bc7u::determine_bc7_mode(dst) != 5) || !basist::bc7u::unpack_bc7(dst, unp))
								valid_ok = false;
#else
							if ((dst[0] & 0x3Fu) != 0x20u)
								valid_ok = false;
#endif
							ctx.update(dst, 16);
						}
					}
				}

				R.check_assert("prim/rt_bc7_mode5_valid_decode", valid_ok);
				R.record_hash("prim/rt_bc7_mode5", ctx.final_digest());
			}
#else
			R.record_expected_skip("prim/rt_bc7_mode5");
#endif

			// 1q. Real-time encode_pvrtc1 (cPVRTC1_4_RGB, cPVRTC1_4_RGB from_alpha, cPVRTC1_4_RGBA)
#if BASISD_SUPPORT_XUASTC
			{
				const uint32_t W = img_rgb64.get_width();
				const uint32_t H = img_rgb64.get_height();
				const uint32_t bx = W / 4u, by = H / 4u;

				basisu::vector2D<basist::color32> img2d_rgb(W, H);
				basisu::vector2D<basist::color32> img2d_rgba(W, H);
				for (uint32_t y = 0; y < H; y++)
				{
					for (uint32_t x = 0; x < W; x++)
					{
						const color_rgba& c0 = img_rgb64(x, y);
						const color_rgba& c1 = img_rgba64(x, y);
						img2d_rgb(x, y).set(c0.r, c0.g, c0.b, c0.a);
						img2d_rgba(x, y).set(c1.r, c1.g, c1.b, c1.a);
					}
				}

				uint8_vec dst_rgb(static_cast<size_t>(bx) * by * 8u, 0);
				uint8_vec dst_alpha(static_cast<size_t>(bx) * by * 8u, 0);
				uint8_vec dst_rgba(static_cast<size_t>(bx) * by * 8u, 0);

				basist::encode_pvrtc1(basist::block_format::cPVRTC1_4_RGB,  dst_rgb.data(),   img2d_rgb,  bx, by, false);
				basist::encode_pvrtc1(basist::block_format::cPVRTC1_4_RGB,  dst_alpha.data(), img2d_rgba, bx, by, true);
				basist::encode_pvrtc1(basist::block_format::cPVRTC1_4_RGBA, dst_rgba.data(),  img2d_rgba, bx, by, false);

				sha256_ctx ctx;
				ctx.init();
				ctx.update(dst_rgb.data(), dst_rgb.size());
				ctx.update(dst_alpha.data(), dst_alpha.size());
				ctx.update(dst_rgba.data(), dst_rgba.size());
				R.record_hash("prim/rt_pvrtc1", ctx.final_digest());
			}
#else
			R.record_expected_skip("prim/rt_pvrtc1");
#endif

			// 1r. XUASTC LDR arithmetic model halving (multi-symbol >= 32768 & binary >= 8192 + bit0==bit fixup)
#if BASISD_SUPPORT_XUASTC
			{
				using basist::arith::arith_bit_model;
				using basist::arith::arith_data_model;
				using basist::arith::arith_dec;
				using basist::arith::arith_enc;

				const uint32_t NUM_SYMS = 20u; // > ArithDecTableMinSyms (16) so both binary-search and table-lookup halving paths run
				const uint32_t N_DATA = 40000u;
				const uint32_t N_BITS = 18000u;

				basisu::vector<uint8_t> syms(N_DATA);
				basisu::vector<uint8_t> bits(N_BITS);
				basisu::rand rng(0x6A910044u);
				for (uint32_t i = 0; i < N_DATA; i++)
				{
					const uint32_t r = rng.urand32();
					syms[i] = static_cast<uint8_t>((r & 7u) ? ((r >> 3) % 3u) : ((r >> 3) % NUM_SYMS));
				}
				for (uint32_t i = 0; i < N_BITS; i++)
				{
					// First 10,000 bits are all 0 -> triggers m_bit_count >= 8192 AND m_bit0_count == m_bit_count fixup
					bits[i] = (i < 10000u) ? 0u : static_cast<uint8_t>(rng.urand32() & 1u);
				}

				arith_enc enc;
				enc.init(65536u);
				enc.put_bits(1u, 8u);
				arith_data_model enc_dm(NUM_SYMS, false);
				arith_bit_model enc_bm;
				for (uint32_t i = 0; i < N_DATA; i++)
					enc.encode(syms[i], enc_dm);
				for (uint32_t i = 0; i < N_BITS; i++)
					enc.encode(bits[i], enc_bm);
				enc.put_bits(0xAFu, 8u);
				enc.flush();

				const basisu::uint8_vec& buf = enc.get_data_buf();
				bool rt_ok = true;
				for (int use_tab = 0; use_tab < 2; use_tab++)
				{
					arith_dec dec;
					dec.set_use_dec_tables(use_tab != 0);
					if (!dec.init(buf.data(), buf.size()) || (dec.get_bits(8u) != 1u))
					{
						rt_ok = false;
						break;
					}
					arith_data_model dec_dm(NUM_SYMS, false);
					arith_bit_model dec_bm;
					for (uint32_t i = 0; i < N_DATA; i++)
					{
						if (dec.decode_sym(dec_dm) != syms[i])
						{
							rt_ok = false;
							break;
						}
					}
					for (uint32_t i = 0; rt_ok && (i < N_BITS); i++)
					{
						if (dec.decode_bit(dec_bm) != bits[i])
						{
							rt_ok = false;
							break;
						}
					}
					if (!rt_ok || (dec.get_bits(8u) != 0xAFu))
						rt_ok = false;
				}

				R.check_assert("prim/xuastc_arith_halving_roundtrip", rt_ok,
					rt_ok ? nullptr : "arith_data_model/arith_bit_model halving round-trip mismatch");

				sha256_ctx ctx;
				ctx.init();
				ctx.update_u64_le(static_cast<uint64_t>(buf.size()));
				ctx.update(buf.data(), buf.size());
				R.record_hash("prim/xuastc_arith_halving", ctx.final_digest());
			}
#else
			R.record_expected_skip("prim/xuastc_arith_halving");
#endif

			// 1s. XUASTC LDR convert_endpoints_across_cems() full 64/64 CEM-pair sweep + direct-CEM zero-sum nudges
#if BASISD_SUPPORT_XUASTC
			{
				static const uint32_t s_ldr_cems[8] = { 0u, 4u, 6u, 8u, 9u, 10u, 12u, 13u };
				auto cem_vals = [](uint32_t cem) -> uint32_t
				{
					switch (cem)
					{
					case 0u: return 2u;
					case 4u: return 4u;
					case 6u: return 4u;
					case 8u: return 6u;
					case 9u: return 6u;
					case 10u: return 6u;
					case 12u: return 8u;
					case 13u: return 8u;
					default: return 0u;
					}
				};
				auto cem_has_bc = [](uint32_t cem) -> bool
				{
					return (cem == 8u) || (cem == 9u) || (cem == 12u) || (cem == 13u);
				};

				uint8_t batch[4096];
				size_t batch_used = 0;
				bool all_ok = true;
				sha256_ctx ctx;
				ctx.init();
				auto flush_batch = [&]()
				{
					if (batch_used)
					{
						ctx.update(batch, batch_used);
						batch_used = 0;
					}
				};
				auto emit_bytes = [&](const uint8_t* p, size_t n)
				{
					if (batch_used + n > sizeof(batch))
						flush_batch();
					memcpy(batch + batch_used, p, n);
					batch_used += n;
				};

				// Cover all 64/64 (src_cem, dst_cem) pairs x all 17x17 (src_r, dst_r) ISE ranges x bc in {0, 1}
				// (i < 2 keeps MSVC Debug fast at ~3s while still exercising every CEM/ISE/bc combination identically in Debug & Release)
				for (uint32_t si = 0; si < 8u; si++)
				{
					const uint32_t src_cem = s_ldr_cems[si];
					const uint32_t src_nv = cem_vals(src_cem);
					for (uint32_t di = 0; di < 8u; di++)
					{
						const uint32_t dst_cem = s_ldr_cems[di];
						const uint32_t dst_nv = cem_vals(dst_cem);
						const uint32_t bc_lim = cem_has_bc(dst_cem) ? 2u : 1u;
						for (uint32_t src_r = 4u; src_r <= 20u; src_r++)
						{
							const uint32_t src_lvls = astc_helpers::get_ise_levels(src_r);
							for (uint32_t dst_r = 4u; dst_r <= 20u; dst_r++)
							{
								for (uint32_t bc = 0u; bc < bc_lim; bc++)
								{
									for (uint32_t i = 0u; i < 2u; i++)
									{
										uint8_t src_ep[8] = {};
										for (uint32_t k = 0u; k < src_nv; k++)
											src_ep[k] = static_cast<uint8_t>(((i * 19u + 1u) * (2u * k + 3u) + k) % src_lvls);

										uint8_t dst_ep[8] = {};
										bool bc_clamped = false, bo_clamped = false;
										if (!basist::astc_ldr_t::convert_endpoints_across_cems(
											src_cem, src_r, src_ep,
											dst_cem, dst_r, dst_ep,
											false, bc != 0u, false,
											bc_clamped, bo_clamped))
										{
											all_ok = false;
										}
										emit_bytes(dst_ep, dst_nv);
									}
								}
							}
						}
					}
				}

				// Explicit cross-CEM (0 -> {8, 12}) direct-CEM s0 == s1 == 0 zero-sum nudge check:
				// exercises BOTH convert_endpoints_across_cems()'s zero-sum nudge (at BISE_256_LEVELS) AND
				// requantize_ise_endpoints()'s zero-sum nudge (for r = 4..18 where quant_tab[1] == 0).
				bool zero_sum_bc_ok = true;
				for (uint32_t cem : { 8u, 12u })
				{
					const uint32_t nv = cem_vals(cem);
					for (uint32_t r = 4u; r <= 20u; r++)
					{
						const uint8_t src_ep[2] = { 0u, 0u };
						uint8_t dst_ep[8] = {};
						bool bc_c = false, bo_c = false;
						if (!basist::astc_ldr_t::convert_endpoints_across_cems(
							0u, 4u, src_ep, cem, r, dst_ep, false, true, false, bc_c, bo_c))
						{
							all_ok = false;
						}
						if (!astc_helpers::used_blue_contraction(cem, dst_ep, r))
							zero_sum_bc_ok = false;
						emit_bytes(dst_ep, nv);
					}
				}
				flush_batch();

				R.check_assert("prim/xuastc_convert_endpoints_all64_ok", all_ok && zero_sum_bc_ok,
					(all_ok && zero_sum_bc_ok) ? nullptr : "convert_endpoints_across_cems() 64-pair or zero-sum BC nudge failed");
				R.record_hash("prim/xuastc_convert_endpoints_all64", ctx.final_digest());
			}
#else
			R.record_expected_skip("prim/xuastc_convert_endpoints_all64");
#endif
		}

		// -----------------------------------------------------------------------------
		// Cached encoded artifacts reused by the transcoder test section
		// -----------------------------------------------------------------------------
		struct det_encoded_artifacts
		{
			uint8_vec etc1s_rgb_mip_ktx2;
			uint8_vec etc1s_rgba_mip_ktx2;
			uint8_vec etc1s_rgba_mip_basis;
			uint8_vec etc1s_np2_mip_ktx2;
			uint8_vec etc1s_np2_mip_basis;
			uint8_vec uastc_ldr_rgba_mip_ktx2;
			uint8_vec xubc7_rgba_mip_ktx2;
			uint8_vec xubc7_bc7f_exact_opaque_ktx2;
			uint8_vec xubc7_bc7e_exact_opaque_ktx2;
			uint8_vec xuastc_6x6_rgba_mip_ktx2;
			uint8_vec xuastc_8x8_rgba_mip_ktx2;
			uint8_vec xuastc_12x12_rgba_mip_ktx2;
			uint8_vec xuastc_4x4_striped_ktx2;
			uint8_vec astc_6x6_astcf_rgba_mip_ktx2;
			uint8_vec uastc_hdr_4x4_mip_ktx2;
			uint8_vec astc_hdr_6x6_mip_ktx2;
			uint8_vec uastc_hdr_6x6i_mip_ktx2;
		};

		// -----------------------------------------------------------------------------
		// Section 2: Comprehensive Compressor Matrix
		// -----------------------------------------------------------------------------
		void run_encoder_section(
			det_runner& R,
			job_pool& jp,
			const image& img_rgb64,
			const image& img_rgba64,
			const image& img_np2_rgba,
			const imagef& img_hdr64,
			det_encoded_artifacts& art)
		{
			auto enc_case = [&](const std::string& name, basis_compressor_params& p, uint8_vec* pSave_ktx2 = nullptr, uint8_vec* pSave_basis = nullptr)
			{
				uint8_vec ktx2, basis;
				if (!run_compress(jp, p, ktx2, pSave_basis ? &basis : nullptr))
				{
					R.check_assert(name.c_str(), false, "basis_compressor failed");
					return;
				}
				R.record_hash(name, hash_bytes(ktx2.data(), ktx2.size()));
				if (pSave_ktx2) *pSave_ktx2 = std::move(ktx2);
				if (pSave_basis) *pSave_basis = std::move(basis);
			};

			// ---- 2.1 ETC1S ----
			{
				const int quals[] = { 1, 50, 128, 255 };
				for (int q : quals)
				{
					basis_compressor_params p;
					p.set_format_mode(basist::basis_tex_format::cETC1S);
					p.m_source_images.push_back(img_rgb64);
					p.m_quality_level = q;
					p.m_etc1s_compression_level = 2;
					p.set_srgb_options(true);
					enc_case("enc/etc1s_rgb_q" + std::to_string(q) + "_l2_srgb", p);
				}

				const int levels[] = { 0, 5 };
				for (int lvl : levels)
				{
					basis_compressor_params p;
					p.set_format_mode(basist::basis_tex_format::cETC1S);
					p.m_source_images.push_back(img_rgb64);
					p.m_quality_level = 128;
					p.m_etc1s_compression_level = lvl;
					p.set_srgb_options(true);
					enc_case("enc/etc1s_rgb_q128_l" + std::to_string(lvl) + "_srgb", p);
				}

				// Linear
				{
					basis_compressor_params p;
					p.set_format_mode(basist::basis_tex_format::cETC1S);
					p.m_source_images.push_back(img_rgb64);
					p.m_quality_level = 128;
					p.m_etc1s_compression_level = 2;
					p.set_srgb_options(false);
					enc_case("enc/etc1s_rgb_q128_l2_linear", p);
				}

				// RGB mipmapped (saved for ETC1S chroma filter ASTC 4x4 test)
				{
					basis_compressor_params p;
					p.set_format_mode(basist::basis_tex_format::cETC1S);
					p.m_source_images.push_back(img_rgb64);
					p.m_quality_level = 128;
					p.m_etc1s_compression_level = 2;
					p.m_mip_gen = true;
					p.set_srgb_options(true);
					enc_case("enc/etc1s_rgb_q128_mip", p, &art.etc1s_rgb_mip_ktx2);
				}

				// RGBA mipmapped (saved as both KTX2 & .basis for transcoder sweep)
				{
					basis_compressor_params p;
					p.set_format_mode(basist::basis_tex_format::cETC1S);
					p.m_source_images.push_back(img_rgba64);
					p.m_quality_level = 128;
					p.m_etc1s_compression_level = 2;
					p.m_mip_gen = true;
					p.set_srgb_options(true);
					enc_case("enc/etc1s_rgba_q128_mip", p, &art.etc1s_rgba_mip_ktx2, &art.etc1s_rgba_mip_basis);
				}

				// Non-pow2 RGBA mipmapped (59x53 -> 1x1)
				{
					basis_compressor_params p;
					p.set_format_mode(basist::basis_tex_format::cETC1S);
					p.m_source_images.push_back(img_np2_rgba);
					p.m_quality_level = 128;
					p.m_etc1s_compression_level = 2;
					p.m_mip_gen = true;
					p.set_srgb_options(true);
					enc_case("enc/etc1s_np2_rgba_q128_mip", p, &art.etc1s_np2_mip_ktx2, &art.etc1s_np2_mip_basis);
				}
			}

			// ---- 2.2 UASTC LDR 4x4 ----
			{
				for (uint32_t eff = 0; eff <= 4; eff++)
				{
					basis_compressor_params p;
					p.set_format_mode(basist::basis_tex_format::cUASTC_LDR_4x4);
					p.m_source_images.push_back(img_rgb64);
					p.m_pack_uastc_ldr_4x4_flags = eff;
					p.set_srgb_options(true);
					enc_case("enc/uastc_ldr_rgb_e" + std::to_string(eff) + "_srgb", p);
				}

				const float lambdas[] = { 0.5f, 1.0f, 2.0f };
				const char* lam_names[] = { "0p5", "1p0", "2p0" };
				uint8_vec uastc_rdo_mt_ktx2_nt;
				for (size_t i = 0; i < std::size(lambdas); i++)
				{
					basis_compressor_params p;
					p.set_format_mode(basist::basis_tex_format::cUASTC_LDR_4x4);
					p.m_source_images.push_back(img_rgb64);
					p.m_pack_uastc_ldr_4x4_flags = cPackUASTCLevelDefault;
					p.m_rdo_uastc_ldr_4x4 = true;
					p.m_rdo_uastc_ldr_4x4_quality_scalar = lambdas[i];
					// MT UASTC LDR 4x4 RDO uses a fixed 4-chunk partition independent of host CPU core count.
					// Keep lambda=0.5 at false to cover the 1-chunk -uastc_rdo_m mode, and 1.0/2.0 at true for fixed 4-chunk MT RDO.
					p.m_rdo_uastc_ldr_4x4_multithreading = (i != 0);
					p.set_srgb_options(true);
					enc_case(std::string("enc/uastc_ldr_rgb_e2_rdo_") + lam_names[i], p, (i == 1) ? &uastc_rdo_mt_ktx2_nt : nullptr);
				}

				// Verify 1T == NT bit-exactness for fixed 4-chunk MT UASTC LDR 4x4 RDO
				if (can_run_mt_parity(jp))
				{
					basis_compressor_params p1;
					p1.set_format_mode(basist::basis_tex_format::cUASTC_LDR_4x4);
					p1.m_source_images.push_back(img_rgb64);
					p1.m_pack_uastc_ldr_4x4_flags = cPackUASTCLevelDefault;
					p1.m_rdo_uastc_ldr_4x4 = true;
					p1.m_rdo_uastc_ldr_4x4_quality_scalar = 1.0f;
					p1.m_rdo_uastc_ldr_4x4_multithreading = true;
					p1.set_srgb_options(true);
					job_pool jp1(1);
					uint8_vec ktx2_1t;
					const bool ok_1t = run_compress(jp1, p1, ktx2_1t);
					R.check_assert("enc/uastc_ldr_rdo_mt_1t_vs_nt",
						ok_1t && !uastc_rdo_mt_ktx2_nt.empty() && buffers_equal(ktx2_1t, uastc_rdo_mt_ktx2_nt));
				}
				else
				{
					R.record_skipped_invariant("enc/uastc_ldr_rdo_mt_1t_vs_nt", "single-threaded");
				}

				// Linear
				{
					basis_compressor_params p;
					p.set_format_mode(basist::basis_tex_format::cUASTC_LDR_4x4);
					p.m_source_images.push_back(img_rgb64);
					p.m_pack_uastc_ldr_4x4_flags = cPackUASTCLevelDefault;
					p.set_srgb_options(false);
					enc_case("enc/uastc_ldr_rgb_e2_linear", p);
				}

				// RGB mipmapped
				{
					basis_compressor_params p;
					p.set_format_mode(basist::basis_tex_format::cUASTC_LDR_4x4);
					p.m_source_images.push_back(img_rgb64);
					p.m_pack_uastc_ldr_4x4_flags = cPackUASTCLevelDefault;
					p.m_mip_gen = true;
					p.set_srgb_options(true);
					enc_case("enc/uastc_ldr_rgb_e2_mip", p);
				}

				// RGBA mipmapped + RDO (fixed 4-chunk MT RDO, saved for transcoder sweep)
				{
					basis_compressor_params p;
					p.set_format_mode(basist::basis_tex_format::cUASTC_LDR_4x4);
					p.m_source_images.push_back(img_rgba64);
					p.m_pack_uastc_ldr_4x4_flags = cPackUASTCLevelDefault;
					p.m_rdo_uastc_ldr_4x4 = true;
					p.m_rdo_uastc_ldr_4x4_quality_scalar = 1.0f;
					p.m_rdo_uastc_ldr_4x4_multithreading = true;
					p.m_mip_gen = true;
					p.set_srgb_options(true);
					enc_case("enc/uastc_ldr_rgba_e2_rdo1p0_mip", p, &art.uastc_ldr_rgba_mip_ktx2);
				}
			}

			// ---- 2.3 XUBC7 ----
			{
				const int quals[] = { 1, 30, 80, 100 };
				for (int q : quals)
				{
					basis_compressor_params p;
					p.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUBC7, q, 3);
					p.m_source_images.push_back(img_rgb64);
					p.m_xubc7_encoder = static_cast<int>(xbc7::bc7_encoder_type::cBC7F);
					p.set_srgb_options(true);
					p.set_ldr_srgb_channel_weights(true);
					enc_case("enc/xubc7_bc7f_rgb_q" + std::to_string(q) + "_e3", p);
				}

				const int effs[] = { 0, 6, 10 };
				for (int e : effs)
				{
					basis_compressor_params p;
					p.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUBC7, 100, e);
					p.m_source_images.push_back(img_rgb64);
					p.m_xubc7_encoder = static_cast<int>(xbc7::bc7_encoder_type::cBC7F);
					p.set_srgb_options(true);
					p.set_ldr_srgb_channel_weights(true);
					enc_case("enc/xubc7_bc7f_rgb_q100_e" + std::to_string(e), p);
				}

				const int rdos[] = { 50, 100 };
				for (int rdo : rdos)
				{
					basis_compressor_params p;
					p.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUBC7, 80, 3);
					p.m_source_images.push_back(img_rgb64);
					p.m_xubc7_encoder = static_cast<int>(xbc7::bc7_encoder_type::cBC7F);
					p.m_lrdo_level = rdo;
					p.set_srgb_options(true);
					p.set_ldr_srgb_channel_weights(true);
					enc_case("enc/xubc7_bc7f_rgb_q80_e3_rdo" + std::to_string(rdo), p);
				}

				// bc7e_scalar RGB
				{
					basis_compressor_params p;
					p.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUBC7, 80, 3);
					p.m_source_images.push_back(img_rgb64);
					p.m_xubc7_encoder = static_cast<int>(xbc7::bc7_encoder_type::cBC7E_Scalar);
					p.m_xubc7_bc7e_scalar_level = 2;
					p.set_srgb_options(true);
					p.set_ldr_srgb_channel_weights(true);
					enc_case("enc/xubc7_bc7e_rgb_q80_e3_lvl2", p);
				}

				// Linear
				{
					basis_compressor_params p;
					p.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUBC7, 80, 3);
					p.m_source_images.push_back(img_rgb64);
					p.m_xubc7_encoder = static_cast<int>(xbc7::bc7_encoder_type::cBC7F);
					p.set_srgb_options(false);
					p.set_ldr_srgb_channel_weights(false);
					enc_case("enc/xubc7_bc7f_rgb_q80_e3_linear", p);
				}

				// RGBA mipmapped + 4 stripes (saved for transcoder sweep + MT transcoding test)
				{
					basis_compressor_params p;
					p.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUBC7, 80, 3);
					p.m_source_images.push_back(img_rgba64);
					p.m_xubc7_encoder = static_cast<int>(xbc7::bc7_encoder_type::cBC7F);
					p.m_xubc7_num_stripes = 4;
					p.m_mip_gen = true;
					p.set_srgb_options(true);
					p.set_ldr_srgb_channel_weights(true);
					enc_case("enc/xubc7_bc7f_rgba_q80_e3_mip", p, &art.xubc7_rgba_mip_ktx2);
				}

				// Exact opaque alpha checks (bc7f + bc7e_scalar)
				{
					basis_compressor_params p;
					p.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUBC7, 100, 3);
					p.m_source_images.push_back(img_rgba64);
					p.m_xubc7_encoder = static_cast<int>(xbc7::bc7_encoder_type::cBC7F);
					p.m_xubc7_exact_opaque_alpha = true;
					p.set_srgb_options(true);
					p.set_ldr_srgb_channel_weights(true);
					enc_case("enc/xubc7_bc7f_rgba_exact_opaque", p, &art.xubc7_bc7f_exact_opaque_ktx2);
				}
				{
					basis_compressor_params p;
					p.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUBC7, 100, 3);
					p.m_source_images.push_back(img_rgba64);
					p.m_xubc7_encoder = static_cast<int>(xbc7::bc7_encoder_type::cBC7E_Scalar);
					p.m_xubc7_bc7e_scalar_level = 2;
					p.m_xubc7_exact_opaque_alpha = true;
					p.set_srgb_options(true);
					p.set_ldr_srgb_channel_weights(true);
					enc_case("enc/xubc7_bc7e_rgba_exact_opaque", p, &art.xubc7_bc7e_exact_opaque_ktx2);
				}
			}

			// ---- 2.4 XUASTC LDR ----
			{
				const struct { const char* tag; basist::basis_tex_format fmt; } blk_sizes[] =
				{
					{ "4x4",   basist::basis_tex_format::cXUASTC_LDR_4x4 },
					{ "6x6",   basist::basis_tex_format::cXUASTC_LDR_6x6 },
					{ "8x6",   basist::basis_tex_format::cXUASTC_LDR_8x6 },
					{ "8x8",   basist::basis_tex_format::cXUASTC_LDR_8x8 },
					{ "10x10", basist::basis_tex_format::cXUASTC_LDR_10x10 },
					{ "12x12", basist::basis_tex_format::cXUASTC_LDR_12x12 }
				};
				const struct { const char* tag; basist::astc_ldr_t::xuastc_ldr_syntax syn; } syntaxes[] =
				{
					{ "arith",  basist::astc_ldr_t::xuastc_ldr_syntax::cFullArith },
					{ "hybrid", basist::astc_ldr_t::xuastc_ldr_syntax::cHybridArithZStd },
					{ "zstd",   basist::astc_ldr_t::xuastc_ldr_syntax::cFullZStd }
				};

				// All 3 syntax profiles x all 6 block sizes (effort 2, Q=75)
				for (const auto& bs : blk_sizes)
				{
					for (const auto& sy : syntaxes)
					{
						basis_compressor_params p;
						p.set_format_mode_and_quality_effort(bs.fmt, 75, 2);
						p.m_source_images.push_back(img_rgb64);
						p.m_xuastc_ldr_syntax = static_cast<int>(sy.syn);
						p.set_srgb_options(true);
						p.set_ldr_srgb_channel_weights(true);
						enc_case(std::string("enc/xuastc_") + bs.tag + "_" + sy.tag + "_q75_e2", p);
					}
				}

				// Effort sweep (0, 5, 8, 10; effort 2 covered above) on 6x6 zstd
				const int xu_effs[] = { 0, 5, 8, 10 };
				for (int e : xu_effs)
				{
					basis_compressor_params p;
					p.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUASTC_LDR_6x6, 75, e);
					p.m_source_images.push_back(img_rgb64);
					p.m_xuastc_ldr_syntax = static_cast<int>(basist::astc_ldr_t::xuastc_ldr_syntax::cFullZStd);
					p.set_srgb_options(true);
					p.set_ldr_srgb_channel_weights(true);
					enc_case("enc/xuastc_6x6_zstd_q75_e" + std::to_string(e), p);
				}

				// Quality sweep (1, 30, 100; Q=75 covered above) on 6x6 zstd
				const int xu_quals[] = { 1, 30, 100 };
				for (int q : xu_quals)
				{
					basis_compressor_params p;
					p.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUASTC_LDR_6x6, q, 2);
					p.m_source_images.push_back(img_rgb64);
					p.m_xuastc_ldr_syntax = static_cast<int>(basist::astc_ldr_t::xuastc_ldr_syntax::cFullZStd);
					p.set_srgb_options(true);
					p.set_ldr_srgb_channel_weights(true);
					enc_case("enc/xuastc_6x6_zstd_q" + std::to_string(q) + "_e2", p);
				}

				// RDO / LRDO sweep (0 already covered; 30, 75, 100 on 6x6 hybrid + SCD-active 8x8/10x10/12x12!)
				if (astc_ldr::is_xuastc_ldr_rdo_supported())
				{
					const int lrdos[] = { 30, 75, 100 };
					for (int lrdo : lrdos)
					{
						basis_compressor_params p;
						p.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUASTC_LDR_6x6, 100, 2);
						p.m_source_images.push_back(img_rgb64);
						p.m_xuastc_ldr_syntax = static_cast<int>(basist::astc_ldr_t::xuastc_ldr_syntax::cHybridArithZStd);
						p.m_lrdo_level = lrdo;
						p.set_srgb_options(true);
						p.set_ldr_srgb_channel_weights(true);
						enc_case("enc/xuastc_6x6_hybrid_e2_lrdo" + std::to_string(lrdo), p);
					}

					// SCD-active large blocks (8x8 with lrdo=75, 10x10 with lrdo=75, 12x12 with lrdo=50)
					{
						basis_compressor_params p;
						p.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUASTC_LDR_8x8, 100, 2);
						p.m_source_images.push_back(img_rgb64);
						p.m_xuastc_ldr_syntax = static_cast<int>(basist::astc_ldr_t::xuastc_ldr_syntax::cFullArith);
						p.m_lrdo_level = 75;
						p.set_srgb_options(true);
						p.set_ldr_srgb_channel_weights(true);
						enc_case("enc/xuastc_8x8_arith_e2_lrdo75_scd", p);
					}
					{
						basis_compressor_params p;
						p.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUASTC_LDR_10x10, 100, 2);
						p.m_source_images.push_back(img_rgb64);
						p.m_xuastc_ldr_syntax = static_cast<int>(basist::astc_ldr_t::xuastc_ldr_syntax::cHybridArithZStd);
						p.m_lrdo_level = 75;
						p.set_srgb_options(true);
						p.set_ldr_srgb_channel_weights(true);
						enc_case("enc/xuastc_10x10_hybrid_e2_lrdo75_scd", p);
					}
					{
						basis_compressor_params p;
						p.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUASTC_LDR_12x12, 100, 2);
						p.m_source_images.push_back(img_rgb64);
						p.m_xuastc_ldr_syntax = static_cast<int>(basist::astc_ldr_t::xuastc_ldr_syntax::cFullZStd);
						p.m_lrdo_level = 50;
						p.set_srgb_options(true);
						p.set_ldr_srgb_channel_weights(true);
						enc_case("enc/xuastc_12x12_zstd_e2_lrdo50_scd", p);
					}
				}
				else
				{
					R.record_expected_skip("enc/xuastc_6x6_hybrid_e2_lrdo30");
					R.record_expected_skip("enc/xuastc_6x6_hybrid_e2_lrdo75");
					R.record_expected_skip("enc/xuastc_6x6_hybrid_e2_lrdo100");
					R.record_expected_skip("enc/xuastc_8x8_arith_e2_lrdo75_scd");
					R.record_expected_skip("enc/xuastc_10x10_hybrid_e2_lrdo75_scd");
					R.record_expected_skip("enc/xuastc_12x12_zstd_e2_lrdo50_scd");
				}

				// Linear
				{
					basis_compressor_params p;
					p.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUASTC_LDR_6x6, 75, 2);
					p.m_source_images.push_back(img_rgb64);
					p.m_xuastc_ldr_syntax = static_cast<int>(basist::astc_ldr_t::xuastc_ldr_syntax::cFullZStd);
					p.set_srgb_options(false);
					p.set_ldr_srgb_channel_weights(false);
					enc_case("enc/xuastc_6x6_zstd_q75_e2_linear", p);
				}

				// Mipmapped RGBA XUASTC 6x6 (no DeblockFilterID), 8x8 (fast BC7 path), 12x12 (with DeblockFilterID),
				// and 4x4 4-stripe (for MT AllowJobPool transcoding)
				{
					basis_compressor_params p;
					p.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUASTC_LDR_6x6, 75, 2);
					p.m_source_images.push_back(img_rgba64);
					p.m_xuastc_ldr_syntax = static_cast<int>(basist::astc_ldr_t::xuastc_ldr_syntax::cHybridArithZStd);
					p.m_mip_gen = true;
					p.set_srgb_options(true);
					p.set_ldr_srgb_channel_weights(true);
					enc_case("enc/xuastc_6x6_rgba_hybrid_q75_e2_mip", p, &art.xuastc_6x6_rgba_mip_ktx2);
				}
				{
					basis_compressor_params p;
					p.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUASTC_LDR_8x8, 75, 2);
					p.m_source_images.push_back(img_rgba64);
					p.m_xuastc_ldr_syntax = static_cast<int>(basist::astc_ldr_t::xuastc_ldr_syntax::cFullZStd);
					p.m_mip_gen = true;
					p.set_srgb_options(true);
					p.set_ldr_srgb_channel_weights(true);
					enc_case("enc/xuastc_8x8_rgba_zstd_q75_e2_mip", p, &art.xuastc_8x8_rgba_mip_ktx2);
				}
				{
					basis_compressor_params p;
					p.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUASTC_LDR_12x12, 75, 2);
					p.m_source_images.push_back(img_rgba64);
					p.m_xuastc_ldr_syntax = static_cast<int>(basist::astc_ldr_t::xuastc_ldr_syntax::cFullZStd);
					p.m_mip_gen = true;
					p.set_srgb_options(true);
					p.set_ldr_srgb_channel_weights(true);
					enc_case("enc/xuastc_12x12_rgba_zstd_q75_e2_mip", p, &art.xuastc_12x12_rgba_mip_ktx2);
				}
				{
					basis_compressor_params p;
					p.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUASTC_LDR_4x4, 75, 2);
					p.m_source_images.push_back(img_rgba64);
					p.m_xuastc_ldr_syntax = static_cast<int>(basist::astc_ldr_t::xuastc_ldr_syntax::cFullArith);
					p.m_xuastc_ldr_max_stripes = 4;
					p.m_xuastc_ldr_force_stripes = 4;
					p.set_srgb_options(true);
					p.set_ldr_srgb_channel_weights(true);
					enc_case("enc/xuastc_4x4_rgba_arith_4stripes", p, &art.xuastc_4x4_striped_ktx2);
				}
			}

			// ---- 2.5 ASTC LDR (ALL 8 standalone + MERGE modes + effort sweep 0, 3, 6, 10) ----
			{
				// Exercise all 8 standalone & merge modes through the full XUASTC/ASTC merge pipeline
				// (plain ASTC LDR without LRDO/SCD intentionally bypasses merges in full-2D astcg mode).
				const struct { const char* tag; xuastc_ldr_astc_comp_selection sel; } modes[] =
				{
					{ "basisu",          xuastc_ldr_astc_comp_selection::cBasisU },
					{ "astcg",           xuastc_ldr_astc_comp_selection::cASTCG },
					{ "astcf",           xuastc_ldr_astc_comp_selection::cASTCF },
					{ "basisu_astcg",    xuastc_ldr_astc_comp_selection::cBasisU_and_ASTCG },
					{ "basisu_astcf",    xuastc_ldr_astc_comp_selection::cBasisU_and_ASTCF },
					{ "astcf_astcg",     xuastc_ldr_astc_comp_selection::cASTCF_and_ASTCG },
					{ "use_all",         xuastc_ldr_astc_comp_selection::cUseAll },
					{ "auto_basisu_f",   xuastc_ldr_astc_comp_selection::cAutoBasisUOrASTCF }
				};
				for (const auto& m : modes)
				{
					basis_compressor_params p;
					p.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUASTC_LDR_6x6, 100, 3);
					p.m_source_images.push_back(img_rgba64);
					p.m_xuastc_ldr_syntax = static_cast<int>(basist::astc_ldr_t::xuastc_ldr_syntax::cFullZStd);
					p.m_xuastc_ldr_astc_comp_selection = static_cast<int>(m.sel);
					p.set_srgb_options(true);
					p.set_ldr_srgb_channel_weights(true);
					enc_case(std::string("enc/astc_mode_6x6_") + m.tag + "_e3", p);
				}

				// Plain ASTC LDR 6x6 standalone modes (cBasisU, cASTCF, cASTCG effort sweep 0, 3, 6, 10 + LZ-RDO)
				{
					basis_compressor_params p;
					p.set_format_mode_and_effort(basist::basis_tex_format::cASTC_LDR_6x6, 3);
					p.m_source_images.push_back(img_rgba64);
					p.m_xuastc_ldr_astc_comp_selection = static_cast<int>(xuastc_ldr_astc_comp_selection::cBasisU);
					p.set_srgb_options(true);
					p.set_ldr_srgb_channel_weights(true);
					enc_case("enc/astc_ldr_6x6_basisu_rgba_e3", p);
				}

				const int astc_effs[] = { 0, 3, 6, 10 };
				for (int e : astc_effs)
				{
					basis_compressor_params p;
					p.set_format_mode_and_effort(basist::basis_tex_format::cASTC_LDR_6x6, e);
					p.m_source_images.push_back(img_rgb64);
					p.m_xuastc_ldr_astc_comp_selection = static_cast<int>(xuastc_ldr_astc_comp_selection::cASTCG);
					p.set_srgb_options(true);
					p.set_ldr_srgb_channel_weights(true);
					enc_case("enc/astc_ldr_6x6_astcg_rgb_e" + std::to_string(e), p);
				}

				if (astc_ldr::is_xuastc_ldr_rdo_supported())
				{
					basis_compressor_params p;
					p.set_format_mode_and_effort(basist::basis_tex_format::cASTC_LDR_6x6, 3);
					p.m_source_images.push_back(img_rgb64);
					p.m_xuastc_ldr_astc_comp_selection = static_cast<int>(xuastc_ldr_astc_comp_selection::cASTCG);
					p.m_lrdo_level = 40;
					p.set_srgb_options(true);
					p.set_ldr_srgb_channel_weights(true);
					enc_case("enc/astc_ldr_6x6_astcg_rgb_e3_lzrdo40", p);
				}
				else
				{
					R.record_expected_skip("enc/astc_ldr_6x6_astcg_rgb_e3_lzrdo40");
				}

				// Mipmapped ASTC LDR 6x6 (cASTCF: 100% SIMD == Scalar) for transcoder BC7ExactOpaqueAlpha & NoFullETC2 checks
				{
					basis_compressor_params p;
					p.set_format_mode_and_effort(basist::basis_tex_format::cASTC_LDR_6x6, 3);
					p.m_source_images.push_back(img_rgba64);
					p.m_xuastc_ldr_astc_comp_selection = static_cast<int>(xuastc_ldr_astc_comp_selection::cASTCF);
					p.m_mip_gen = true;
					p.set_srgb_options(true);
					p.set_ldr_srgb_channel_weights(true);
					enc_case("enc/astc_ldr_6x6_astcf_rgba_e3_mip", p, &art.astc_6x6_astcf_rgba_mip_ktx2);
				}
			}

			// ---- 2.6 UASTC HDR 4x4 ----
			{
				const int hdr4_effs[] = { 0, 2, 4 };
				for (int e : hdr4_effs)
				{
					basis_compressor_params p;
					p.set_format_mode(basist::basis_tex_format::cUASTC_HDR_4x4);
					p.m_source_images_hdr.push_back(img_hdr64);
					p.m_uastc_hdr_4x4_options.set_quality_level(e);
					enc_case("enc/uastc_hdr_4x4_e" + std::to_string(e), p);
				}

				// Mipmaps ON (saved for HDR transcoder sweep)
				{
					basis_compressor_params p;
					p.set_format_mode(basist::basis_tex_format::cUASTC_HDR_4x4);
					p.m_source_images_hdr.push_back(img_hdr64);
					p.m_uastc_hdr_4x4_options.set_quality_level(2);
					p.m_mip_gen = true;
					enc_case("enc/uastc_hdr_4x4_e2_mip", p, &art.uastc_hdr_4x4_mip_ktx2);
				}
			}

			// ---- 2.7 ASTC HDR 6x6 & UASTC HDR 6x6i ----
			{
				const struct { const char* tag; basist::basis_tex_format fmt; uint8_vec* pMip_out; } hdr6_fmts[] =
				{
					{ "astc_hdr_6x6",   basist::basis_tex_format::cASTC_HDR_6x6,              &art.astc_hdr_6x6_mip_ktx2 },
					{ "uastc_hdr_6x6i", basist::basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE, &art.uastc_hdr_6x6i_mip_ktx2 }
				};
				const int comp_lvls[] = { 0, 3, 6, 10, 12 };
				const float lambdas[] = { 500.0f, 2000.0f };

				for (const auto& hf : hdr6_fmts)
				{
					uint8_vec hdr6_lam0_nt;
					for (int lvl : comp_lvls)
					{
						basis_compressor_params p;
						p.set_format_mode(hf.fmt);
						p.m_source_images_hdr.push_back(img_hdr64);
						p.m_astc_hdr_6x6_options.set_user_level(lvl);
						p.m_astc_hdr_6x6_options.m_lambda = 0.0f;
						enc_case(std::string("enc/") + hf.tag + "_lvl" + std::to_string(lvl) + "_lam0", p, (lvl == 0) ? &hdr6_lam0_nt : nullptr);
					}

					// Verify 1T == NT bit-exactness for HDR 6x6 strip partitioning (64x64 = 11 block rows -> 2 strips at lam0)
					if (can_run_mt_parity(jp))
					{
						basis_compressor_params p1;
						p1.set_format_mode(hf.fmt);
						p1.m_source_images_hdr.push_back(img_hdr64);
						p1.m_astc_hdr_6x6_options.set_user_level(0);
						p1.m_astc_hdr_6x6_options.m_lambda = 0.0f;
						job_pool jp1(1);
						uint8_vec ktx2_1t;
						const bool ok_1t = run_compress(jp1, p1, ktx2_1t);
						R.check_assert((std::string("enc/") + hf.tag + "_lam0_1t_vs_nt").c_str(),
							ok_1t && !hdr6_lam0_nt.empty() && buffers_equal(ktx2_1t, hdr6_lam0_nt));
					}
					else
					{
						R.record_skipped_invariant((std::string("enc/") + hf.tag + "_lam0_1t_vs_nt").c_str(), "single-threaded");
					}

					for (float lam : lambdas)
					{
						basis_compressor_params p;
						p.set_format_mode(hf.fmt);
						p.m_source_images_hdr.push_back(img_hdr64);
						p.m_astc_hdr_6x6_options.set_user_level(3);
						p.m_astc_hdr_6x6_options.m_lambda = lam;
						enc_case(std::string("enc/") + hf.tag + "_lvl3_lam" + std::to_string(static_cast<int>(lam)), p);
					}

					// Mipmaps ON + LRDO lambda=500 (saved for HDR transcoder sweep)
					{
						basis_compressor_params p;
						p.set_format_mode(hf.fmt);
						p.m_source_images_hdr.push_back(img_hdr64);
						p.m_astc_hdr_6x6_options.set_user_level(3);
						p.m_astc_hdr_6x6_options.m_lambda = 500.0f;
						p.m_mip_gen = true;
						enc_case(std::string("enc/") + hf.tag + "_lvl3_lam500_mip", p, hf.pMip_out);
					}
				}
			}
		}

		// -----------------------------------------------------------------------------
		// Section 3: Transcoder Format Sweep Across ALL Mip Levels + All cDecodeFlags*
		// -----------------------------------------------------------------------------
		void run_transcoder_section(
			det_runner& R,
			job_pool& jp,
			const image& img_rgba64,
			const image& img_np2_rgba,
			const det_encoded_artifacts& art)
		{
			auto tc_ktx2 = [&](const std::string& name, const uint8_vec& ktx2, basist::transcoder_texture_format fmt, uint32_t flags = 0,
				uint8_vec* pOut_mip0 = nullptr, det_digest* pOut_digest = nullptr) -> bool
			{
				if (ktx2.empty())
				{
					R.check_assert(name.c_str(), false, "empty KTX2 artifact");
					return false;
				}
				det_digest digest;
				if (!transcode_ktx2_all_mips(ktx2, fmt, flags, digest, pOut_mip0))
				{
					R.check_assert(name.c_str(), false, "transcode_ktx2_all_mips failed");
					return false;
				}
				R.record_hash(name, digest);
				if (pOut_digest) *pOut_digest = digest;
				return true;
			};

			// ---- 3.1 All supported LDR formats across ALL mipmap levels ----
			const struct { const char* tag; basist::transcoder_texture_format fmt; } ldr_fmts[] =
			{
				{ "ETC1_RGB",      basist::transcoder_texture_format::cTFETC1_RGB },
				{ "ETC2_RGB",      basist::transcoder_texture_format::cTFETC2_RGB },
				{ "ETC2_RGBA",     basist::transcoder_texture_format::cTFETC2_RGBA },
				{ "ETC2_EAC_R11",  basist::transcoder_texture_format::cTFETC2_EAC_R11 },
				{ "ETC2_EAC_RG11", basist::transcoder_texture_format::cTFETC2_EAC_RG11 },
				{ "BC1_RGB",       basist::transcoder_texture_format::cTFBC1_RGB },
				{ "BC3_RGBA",      basist::transcoder_texture_format::cTFBC3_RGBA },
				{ "BC4_R",         basist::transcoder_texture_format::cTFBC4_R },
				{ "BC5_RG",        basist::transcoder_texture_format::cTFBC5_RG },
				{ "BC7_RGBA",      basist::transcoder_texture_format::cTFBC7_RGBA },
				{ "PVRTC1_4_RGB",  basist::transcoder_texture_format::cTFPVRTC1_4_RGB },
				{ "PVRTC1_4_RGBA", basist::transcoder_texture_format::cTFPVRTC1_4_RGBA },
				{ "PVRTC2_4_RGB",  basist::transcoder_texture_format::cTFPVRTC2_4_RGB },
				{ "PVRTC2_4_RGBA", basist::transcoder_texture_format::cTFPVRTC2_4_RGBA },
				{ "ASTC_4x4_RGBA", basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA },
				{ "ATC_RGB",       basist::transcoder_texture_format::cTFATC_RGB },
				{ "ATC_RGBA",      basist::transcoder_texture_format::cTFATC_RGBA },
				{ "FXT1_RGB",      basist::transcoder_texture_format::cTFFXT1_RGB },
				{ "RGBA32",        basist::transcoder_texture_format::cTFRGBA32 },
				{ "RGB565",        basist::transcoder_texture_format::cTFRGB565 },
				{ "BGR565",        basist::transcoder_texture_format::cTFBGR565 },
				{ "RGBA4444",      basist::transcoder_texture_format::cTFRGBA4444 }
			};

			const struct { const char* tag; const uint8_vec* pKtx2; } ldr_sources[] =
			{
				{ "etc1s",      &art.etc1s_rgba_mip_ktx2 },
				{ "uastc_ldr",  &art.uastc_ldr_rgba_mip_ktx2 },
				{ "xubc7",      &art.xubc7_rgba_mip_ktx2 },
				{ "xuastc_6x6", &art.xuastc_6x6_rgba_mip_ktx2 }
			};

			for (const auto& src : ldr_sources)
			{
				if (!src.pKtx2 || src.pKtx2->empty())
				{
					R.check_assert((std::string("tc/") + src.tag + "_nonempty").c_str(), false, "empty KTX2 artifact");
					continue;
				}
				basist::ktx2_transcoder probe;
				if (!probe.init(src.pKtx2->data(), static_cast<uint32_t>(src.pKtx2->size())))
				{
					R.check_assert((std::string("tc/") + src.tag + "_ktx2_init").c_str(), false, "ktx2_transcoder::init failed");
					continue;
				}

				for (const auto& lf : ldr_fmts)
				{
					if (!probe.is_transcode_format_supported(lf.fmt))
						continue;
#if !BASISD_SUPPORT_ASTC_HIGHER_OPAQUE_QUALITY
					if ((lf.fmt == basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA) &&
					    ((strcmp(src.tag, "etc1s") == 0) || (strcmp(src.tag, "uastc_ldr") == 0)))
					{
						R.record_expected_skip(std::string("tc/") + src.tag + "_to_" + lf.tag);
						continue;
					}
#endif
					tc_ktx2(std::string("tc/") + src.tag + "_to_" + lf.tag, *src.pKtx2, lf.fmt, 0);
				}
			}

			// Native ASTC 6x6 passthrough from XUASTC 6x6
			tc_ktx2("tc/xuastc_6x6_to_ASTC_6x6_RGBA", art.xuastc_6x6_rgba_mip_ktx2, basist::transcoder_texture_format::cTFASTC_LDR_6x6_RGBA, 0);

			// Verify .basis container transcodes bit-identically to .ktx2 for ETC1S across all mips!
			{
				const basist::transcoder_texture_format basis_fmts[] =
				{
					basist::transcoder_texture_format::cTFBC7_RGBA,
					basist::transcoder_texture_format::cTFETC2_RGBA,
					basist::transcoder_texture_format::cTFRGBA32
				};
				for (auto fmt : basis_fmts)
				{
					det_digest h_ktx2, h_basis;
					const bool ok1 = transcode_ktx2_all_mips(art.etc1s_rgba_mip_ktx2, fmt, 0, h_ktx2);
					const bool ok2 = transcode_basis_all_mips(art.etc1s_rgba_mip_basis, fmt, 0, h_basis);
					R.check_assert(
						(std::string("tc/basis_vs_ktx2_etc1s_") + basist::basis_get_format_name(fmt)).c_str(),
						ok1 && ok2 && (h_ktx2 == h_basis));
				}
			}

			// Non-pow2 59x53 odd mip chain transcode sweep
			{
				const struct { const char* tag; basist::transcoder_texture_format fmt; } np2_fmts[] =
				{
					{ "BC7_RGBA",      basist::transcoder_texture_format::cTFBC7_RGBA },
					{ "ETC2_RGBA",     basist::transcoder_texture_format::cTFETC2_RGBA },
					{ "PVRTC2_4_RGB",  basist::transcoder_texture_format::cTFPVRTC2_4_RGB },
					{ "PVRTC2_4_RGBA", basist::transcoder_texture_format::cTFPVRTC2_4_RGBA },
					{ "ASTC_4x4_RGBA", basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA },
					{ "RGBA32",        basist::transcoder_texture_format::cTFRGBA32 }
				};
				for (const auto& nf : np2_fmts)
				{
#if !BASISD_SUPPORT_ASTC_HIGHER_OPAQUE_QUALITY
					if (nf.fmt == basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA)
					{
						R.record_expected_skip(std::string("tc/etc1s_np2_to_") + nf.tag);
						continue;
					}
#endif
					tc_ktx2(std::string("tc/etc1s_np2_to_") + nf.tag, art.etc1s_np2_mip_ktx2, nf.fmt, 0);
				}
			}

			// ---- 3.2 All supported HDR formats across ALL mipmap levels ----
			{
				const struct { const char* tag; basist::transcoder_texture_format fmt; } hdr_fmts[] =
				{
					{ "BC6H",          basist::transcoder_texture_format::cTFBC6H },
					{ "ASTC_HDR_4x4",  basist::transcoder_texture_format::cTFASTC_HDR_4x4_RGBA },
					{ "ASTC_HDR_6x6",  basist::transcoder_texture_format::cTFASTC_HDR_6x6_RGBA },
					{ "RGB_HALF",      basist::transcoder_texture_format::cTFRGB_HALF },
					{ "RGBA_HALF",     basist::transcoder_texture_format::cTFRGBA_HALF },
					{ "RGB_9E5",       basist::transcoder_texture_format::cTFRGB_9E5 }
				};
				const struct { const char* tag; const uint8_vec* pKtx2; } hdr_sources[] =
				{
					{ "uastc_hdr_4x4",  &art.uastc_hdr_4x4_mip_ktx2 },
					{ "astc_hdr_6x6",   &art.astc_hdr_6x6_mip_ktx2 },
					{ "uastc_hdr_6x6i", &art.uastc_hdr_6x6i_mip_ktx2 }
				};
				for (const auto& hs : hdr_sources)
				{
					if (!hs.pKtx2 || hs.pKtx2->empty())
					{
						R.check_assert((std::string("tc/") + hs.tag + "_nonempty").c_str(), false, "empty KTX2 artifact");
						continue;
					}
					basist::ktx2_transcoder probe;
					if (!probe.init(hs.pKtx2->data(), static_cast<uint32_t>(hs.pKtx2->size())))
					{
						R.check_assert((std::string("tc/") + hs.tag + "_ktx2_init").c_str(), false, "ktx2_transcoder::init failed");
						continue;
					}
					for (const auto& hf : hdr_fmts)
					{
						if (!probe.is_transcode_format_supported(hf.fmt))
							continue;
						tc_ktx2(std::string("tc/") + hs.tag + "_to_" + hf.tag, *hs.pKtx2, hf.fmt, 0);
					}
				}
			}

			// ---- 3.3 cDecodeFlags* ON vs OFF + Structural Invariants ----

			// (a) cDecodeFlagsHighQuality (ON vs OFF)
			{
				const uint32_t hq = basist::cDecodeFlagsHighQuality;
				tc_ktx2("flag/hq_xuastc_6x6_BC7",      art.xuastc_6x6_rgba_mip_ktx2, basist::transcoder_texture_format::cTFBC7_RGBA, hq);
				tc_ktx2("flag/hq_xuastc_6x6_ETC2_RGBA", art.xuastc_6x6_rgba_mip_ktx2, basist::transcoder_texture_format::cTFETC2_RGBA, hq);
				tc_ktx2("flag/hq_xuastc_6x6_EAC_R11",  art.xuastc_6x6_rgba_mip_ktx2, basist::transcoder_texture_format::cTFETC2_EAC_R11, hq);
				tc_ktx2("flag/hq_xuastc_6x6_EAC_RG11", art.xuastc_6x6_rgba_mip_ktx2, basist::transcoder_texture_format::cTFETC2_EAC_RG11, hq);
				tc_ktx2("flag/hq_uastc_ldr_ETC2_RGBA", art.uastc_ldr_rgba_mip_ktx2, basist::transcoder_texture_format::cTFETC2_RGBA, hq);
				tc_ktx2("flag/hq_uastc_ldr_EAC_R11",   art.uastc_ldr_rgba_mip_ktx2, basist::transcoder_texture_format::cTFETC2_EAC_R11, hq);
				tc_ktx2("flag/hq_astc_hdr_6x6_BC6H",   art.astc_hdr_6x6_mip_ktx2, basist::transcoder_texture_format::cTFBC6H, hq);
				tc_ktx2("flag/hq_uastc_hdr_6x6i_BC6H", art.uastc_hdr_6x6i_mip_ktx2, basist::transcoder_texture_format::cTFBC6H, hq);
			}

			// (b) cDecodeFlagsETC1SHighQualityChromaFiltering (OFF vs ON across BC7, BC1, BC3, ASTC 4x4, ETC2_RGBA, ETC2_RGB, RGBA32)
			{
				const uint32_t cf = basist::cDecodeFlagsETC1SHighQualityChromaFiltering;
				const struct { const char* tag; basist::transcoder_texture_format fmt; bool use_rgb; } cf_cases[] =
				{
					{ "BC7_RGBA",      basist::transcoder_texture_format::cTFBC7_RGBA, false },
					{ "BC1_RGB",       basist::transcoder_texture_format::cTFBC1_RGB, false },
					{ "BC3_RGBA",      basist::transcoder_texture_format::cTFBC3_RGBA, false },
					{ "ASTC_4x4_RGBA", basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, true }, // ASTC chroma filter applies to non-alpha ETC1S
					{ "ETC2_RGBA",     basist::transcoder_texture_format::cTFETC2_RGBA, false },
					{ "ETC2_RGB",      basist::transcoder_texture_format::cTFETC2_RGB, false },
					{ "RGBA32",        basist::transcoder_texture_format::cTFRGBA32, false }
				};
				for (const auto& c : cf_cases)
				{
#if !BASISD_SUPPORT_ASTC_HIGHER_OPAQUE_QUALITY
					if (c.fmt == basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA)
					{
						R.record_expected_skip(std::string("flag/etc1s_chroma_") + c.tag);
						continue;
					}
#endif
					const uint8_vec& src = c.use_rgb ? art.etc1s_rgb_mip_ktx2 : art.etc1s_rgba_mip_ktx2;
					det_digest h_off, h_on;
					const bool ok_off = transcode_ktx2_all_mips(src, c.fmt, 0, h_off);
					const bool ok_on = tc_ktx2(std::string("flag/etc1s_chroma_") + c.tag, src, c.fmt, cf, nullptr, &h_on);
					R.check_assert((std::string("flag/etc1s_chroma_differs_") + c.tag).c_str(), ok_off && ok_on && (h_off != h_on));
				}
			}

			// (c) cDecodeFlagsNoDeblockFiltering vs default vs cDecodeFlagsForceDeblockFiltering
			{
				const uint32_t no_db = basist::cDecodeFlagsNoDeblockFiltering;
				const uint32_t force_db = basist::cDecodeFlagsForceDeblockFiltering;

				// 12x12 has DeblockFilterID -> default == Force != NoDeblock
				det_digest h12_def, h12_no, h12_force;
				const bool ok12_def = tc_ktx2("flag/deblock_12x12_BC7_def",   art.xuastc_12x12_rgba_mip_ktx2, basist::transcoder_texture_format::cTFBC7_RGBA, 0, nullptr, &h12_def);
				const bool ok12_no = tc_ktx2("flag/deblock_12x12_BC7_no",    art.xuastc_12x12_rgba_mip_ktx2, basist::transcoder_texture_format::cTFBC7_RGBA, no_db, nullptr, &h12_no);
				const bool ok12_force = tc_ktx2("flag/deblock_12x12_BC7_force", art.xuastc_12x12_rgba_mip_ktx2, basist::transcoder_texture_format::cTFBC7_RGBA, force_db, nullptr, &h12_force);
				R.check_assert("flag/deblock_12x12_BC7_policy", ok12_def && ok12_no && ok12_force && (h12_def == h12_force) && (h12_def != h12_no));

				det_digest h12r_def, h12r_no, h12r_force;
				const bool ok12r_def = tc_ktx2("flag/deblock_12x12_RGBA32_def",   art.xuastc_12x12_rgba_mip_ktx2, basist::transcoder_texture_format::cTFRGBA32, 0, nullptr, &h12r_def);
				const bool ok12r_no = tc_ktx2("flag/deblock_12x12_RGBA32_no",    art.xuastc_12x12_rgba_mip_ktx2, basist::transcoder_texture_format::cTFRGBA32, no_db, nullptr, &h12r_no);
				const bool ok12r_force = tc_ktx2("flag/deblock_12x12_RGBA32_force", art.xuastc_12x12_rgba_mip_ktx2, basist::transcoder_texture_format::cTFRGBA32, force_db, nullptr, &h12r_force);
				R.check_assert("flag/deblock_12x12_RGBA32_policy", ok12r_def && ok12r_no && ok12r_force && (h12r_def == h12r_force) && (h12r_def != h12r_no));

				// 6x6 has NO DeblockFilterID -> default == NoDeblock != Force
				det_digest h6_def, h6_no, h6_force;
				const bool ok6_def = transcode_ktx2_all_mips(art.xuastc_6x6_rgba_mip_ktx2, basist::transcoder_texture_format::cTFRGBA32, 0, h6_def);
				const bool ok6_no = tc_ktx2("flag/deblock_6x6_RGBA32_no",    art.xuastc_6x6_rgba_mip_ktx2, basist::transcoder_texture_format::cTFRGBA32, no_db, nullptr, &h6_no);
				const bool ok6_force = tc_ktx2("flag/deblock_6x6_RGBA32_force", art.xuastc_6x6_rgba_mip_ktx2, basist::transcoder_texture_format::cTFRGBA32, force_db, nullptr, &h6_force);
				R.check_assert("flag/deblock_6x6_RGBA32_policy", ok6_def && ok6_no && ok6_force && (h6_def == h6_no) && (h6_def != h6_force));
			}

			// (d) cDecodeFlagXUASTCLDRDisableFastBC7Transcoding (OFF vs ON)
			{
				const uint32_t base_f = basist::cDecodeFlagsNoDeblockFiltering;
				const uint32_t dis_f = base_f | basist::cDecodeFlagXUASTCLDRDisableFastBC7Transcoding;
				tc_ktx2("flag/xuastc_6x6_fastbc7_off", art.xuastc_6x6_rgba_mip_ktx2, basist::transcoder_texture_format::cTFBC7_RGBA, dis_f);
				tc_ktx2("flag/xuastc_8x8_fastbc7_on",  art.xuastc_8x8_rgba_mip_ktx2, basist::transcoder_texture_format::cTFBC7_RGBA, base_f);
				tc_ktx2("flag/xuastc_8x8_fastbc7_off", art.xuastc_8x8_rgba_mip_ktx2, basist::transcoder_texture_format::cTFBC7_RGBA, dis_f);
			}

			// (e) cDecodeFlagsNoFullETC2Encoder (asserting ETC2_RGB == ETC1_RGB byte-identical!)
			{
				const uint32_t no_full = basist::cDecodeFlagsNoFullETC2Encoder;
				const struct { const char* tag; const uint8_vec* pKtx2; } etc2_srcs[] =
				{
					{ "uastc_ldr",  &art.uastc_ldr_rgba_mip_ktx2 },
					{ "xubc7",      &art.xubc7_rgba_mip_ktx2 },
					{ "xuastc_6x6", &art.xuastc_6x6_rgba_mip_ktx2 },
					{ "astc_6x6",   &art.astc_6x6_astcf_rgba_mip_ktx2 }
				};
				for (const auto& s : etc2_srcs)
				{
					det_digest h_etc1, h_etc2_nofull;
					const bool ok1 = transcode_ktx2_all_mips(*s.pKtx2, basist::transcoder_texture_format::cTFETC1_RGB, 0, h_etc1);
					const bool ok2 = tc_ktx2(std::string("flag/nofull_etc2_rgb_") + s.tag, *s.pKtx2, basist::transcoder_texture_format::cTFETC2_RGB, no_full, nullptr, &h_etc2_nofull);
					R.check_assert((std::string("flag/nofull_etc2_eq_etc1_") + s.tag).c_str(), ok1 && ok2 && (h_etc1 == h_etc2_nofull));
					tc_ktx2(std::string("flag/nofull_etc2_rgba_") + s.tag, *s.pKtx2, basist::transcoder_texture_format::cTFETC2_RGBA, no_full);
				}
			}

			// (f) cDecodeFlagsBC7ExactOpaqueAlpha (asserting opaque blocks decode alpha == 255!)
			{
				const uint32_t eoa = basist::cDecodeFlagsBC7ExactOpaqueAlpha;
				uint8_vec bc7_astc, rgba_astc, bc7_xuastc, rgba_xuastc, bc7_xubc7f, bc7_xubc7e;
				uint32_t op_cnt = 0;
				det_digest dummy_h;

				const bool ok_ra = transcode_ktx2_all_mips(art.astc_6x6_astcf_rgba_mip_ktx2, basist::transcoder_texture_format::cTFRGBA32, 0, dummy_h, &rgba_astc);
				tc_ktx2("flag/bc7_exact_opaque_astc_6x6", art.astc_6x6_astcf_rgba_mip_ktx2, basist::transcoder_texture_format::cTFBC7_RGBA, eoa, &bc7_astc);
				R.check_assert("flag/bc7_exact_opaque_astc_6x6_alpha255",
					ok_ra && verify_bc7_exact_opaque_alpha(rgba_astc.data(), img_rgba64.get_width(), img_rgba64.get_height(), bc7_astc, op_cnt) && (op_cnt >= 49));

				const bool ok_rx = transcode_ktx2_all_mips(art.xuastc_6x6_rgba_mip_ktx2, basist::transcoder_texture_format::cTFRGBA32, 0, dummy_h, &rgba_xuastc);
				tc_ktx2("flag/bc7_exact_opaque_xuastc_6x6", art.xuastc_6x6_rgba_mip_ktx2, basist::transcoder_texture_format::cTFBC7_RGBA,
					eoa | basist::cDecodeFlagXUASTCLDRDisableFastBC7Transcoding, &bc7_xuastc);
				R.check_assert("flag/bc7_exact_opaque_xuastc_6x6_alpha255",
					ok_rx && verify_bc7_exact_opaque_alpha(rgba_xuastc.data(), img_rgba64.get_width(), img_rgba64.get_height(), bc7_xuastc, op_cnt) && (op_cnt >= 49));

				const uint8_t* pSrc_rgba = reinterpret_cast<const uint8_t*>(&img_rgba64(0, 0));
				const bool ok_xf = transcode_ktx2_all_mips(art.xubc7_bc7f_exact_opaque_ktx2, basist::transcoder_texture_format::cTFBC7_RGBA, 0, dummy_h, &bc7_xubc7f);
				R.check_assert("flag/xubc7_bc7f_exact_opaque_alpha255",
					ok_xf && verify_bc7_exact_opaque_alpha(pSrc_rgba, img_rgba64.get_width(), img_rgba64.get_height(), bc7_xubc7f, op_cnt) && (op_cnt >= 64));

				const bool ok_xe = transcode_ktx2_all_mips(art.xubc7_bc7e_exact_opaque_ktx2, basist::transcoder_texture_format::cTFBC7_RGBA, 0, dummy_h, &bc7_xubc7e);
				R.check_assert("flag/xubc7_bc7e_exact_opaque_alpha255",
					ok_xe && verify_bc7_exact_opaque_alpha(pSrc_rgba, img_rgba64.get_width(), img_rgba64.get_height(), bc7_xubc7e, op_cnt) && (op_cnt >= 64));
			}

			// (g) cDecodeFlagsBC1ForbidThreeColorBlocks (asserting every BC1 block has c0 > c1!)
			{
				const uint32_t f4 = basist::cDecodeFlagsBC1ForbidThreeColorBlocks;
				const struct { const char* tag; const uint8_vec* pKtx2; } bc1_srcs[] =
				{
					{ "etc1s",      &art.etc1s_rgba_mip_ktx2 },
					{ "uastc_ldr",  &art.uastc_ldr_rgba_mip_ktx2 },
					{ "xuastc_6x6", &art.xuastc_6x6_rgba_mip_ktx2 }
				};
				for (const auto& s : bc1_srcs)
				{
					uint8_vec bc1_mip0;
					tc_ktx2(std::string("flag/bc1_no3col_") + s.tag, *s.pKtx2, basist::transcoder_texture_format::cTFBC1_RGB, f4, &bc1_mip0);
					R.check_assert((std::string("flag/bc1_no3col_verify_") + s.tag).c_str(), verify_bc1_no_three_color_blocks(bc1_mip0));
				}
			}

			// (h) cDecodeFlagsTranscodeAlphaDataToOpaqueFormats (ON vs OFF)
			{
				const uint32_t a2o = basist::cDecodeFlagsTranscodeAlphaDataToOpaqueFormats;
				const struct { const char* tag; basist::transcoder_texture_format fmt; } a2o_fmts[] =
				{
					{ "ETC1_RGB",     basist::transcoder_texture_format::cTFETC1_RGB },
					{ "ETC2_RGB",     basist::transcoder_texture_format::cTFETC2_RGB },
					{ "BC1_RGB",      basist::transcoder_texture_format::cTFBC1_RGB },
					{ "BC4_R",        basist::transcoder_texture_format::cTFBC4_R },
					{ "PVRTC1_4_RGB", basist::transcoder_texture_format::cTFPVRTC1_4_RGB },
					{ "ATC_RGB",      basist::transcoder_texture_format::cTFATC_RGB }
				};
				for (const auto& af : a2o_fmts)
				{
					det_digest h_rgb, h_alpha;
					const bool ok_rgb = transcode_ktx2_all_mips(art.etc1s_rgba_mip_ktx2, af.fmt, 0, h_rgb);
					const bool ok_a = tc_ktx2(std::string("flag/alpha2opaque_etc1s_") + af.tag, art.etc1s_rgba_mip_ktx2, af.fmt, a2o, nullptr, &h_alpha);
					R.check_assert((std::string("flag/alpha2opaque_differs_etc1s_") + af.tag).c_str(), ok_rgb && ok_a && (h_rgb != h_alpha));
				}
				{
					det_digest h_u_rgb, h_u_alpha;
					const bool ok_u_rgb = transcode_ktx2_all_mips(art.uastc_ldr_rgba_mip_ktx2, basist::transcoder_texture_format::cTFBC4_R, 0, h_u_rgb);
					const bool ok_u_a = tc_ktx2("flag/alpha2opaque_uastc_BC4_R", art.uastc_ldr_rgba_mip_ktx2, basist::transcoder_texture_format::cTFBC4_R, a2o, nullptr, &h_u_alpha);
					R.check_assert("flag/alpha2opaque_differs_uastc_BC4_R", ok_u_rgb && ok_u_a && (h_u_rgb != h_u_alpha));

					det_digest h_x_rgb, h_x_alpha;
					const bool ok_x_rgb = transcode_ktx2_all_mips(art.xuastc_6x6_rgba_mip_ktx2, basist::transcoder_texture_format::cTFBC4_R, 0, h_x_rgb);
					const bool ok_x_a = tc_ktx2("flag/alpha2opaque_xuastc_BC4_R", art.xuastc_6x6_rgba_mip_ktx2, basist::transcoder_texture_format::cTFBC4_R, a2o, nullptr, &h_x_alpha);
					R.check_assert("flag/alpha2opaque_differs_xuastc_BC4_R", ok_x_rgb && ok_x_a && (h_x_rgb != h_x_alpha));
				}
			}

			// (i) cDecodeFlagsPVRTCDecodeToNextPow2 (on 59x53 non-pow2 + pow2 no-op check)
			{
				// On non-pow2 59x53: ktx2_transcoder::is_transcode_format_supported(PVRTC1) must be false,
				// and basisu_transcoder::transcode_image_level with cDecodeFlagsPVRTCDecodeToNextPow2 cleanly returns false.
				basist::ktx2_transcoder np2_ktx2;
				const bool init_ok = np2_ktx2.init(art.etc1s_np2_mip_ktx2.data(), static_cast<uint32_t>(art.etc1s_np2_mip_ktx2.size()));
				R.check_assert("flag/pvrtc1_np2_ktx2_unsupported",
					init_ok && !np2_ktx2.is_transcode_format_supported(basist::transcoder_texture_format::cTFPVRTC1_4_RGB));

				basist::basisu_transcoder np2_basis;
				const bool b_ok = np2_basis.start_transcoding(art.etc1s_np2_mip_basis.data(), static_cast<uint32_t>(art.etc1s_np2_mip_basis.size()));
				uint8_vec pvrtc_buf(64u * 64u / 2u);
				const bool np2_res = b_ok && np2_basis.transcode_image_level(
					art.etc1s_np2_mip_basis.data(), static_cast<uint32_t>(art.etc1s_np2_mip_basis.size()),
					0, 0, pvrtc_buf.data(), static_cast<uint32_t>(pvrtc_buf.size() / 8u),
					basist::transcoder_texture_format::cTFPVRTC1_4_RGBA,
					basist::cDecodeFlagsPVRTCDecodeToNextPow2);
				R.check_assert("flag/pvrtc_nextpow2_basis_rejects_cleanly", b_ok && !np2_res);

				// On pow2 64x64 KTX2, cDecodeFlagsPVRTCDecodeToNextPow2 is ignored and matches default byte-for-byte
				det_digest h_p1, h_p2;
				const bool ok1 = transcode_ktx2_all_mips(art.etc1s_rgba_mip_ktx2, basist::transcoder_texture_format::cTFPVRTC1_4_RGBA, 0, h_p1);
				const bool ok2 = transcode_ktx2_all_mips(art.etc1s_rgba_mip_ktx2, basist::transcoder_texture_format::cTFPVRTC1_4_RGBA,
					basist::cDecodeFlagsPVRTCDecodeToNextPow2, h_p2);
				R.check_assert("flag/pvrtc_nextpow2_pow2_noop", ok1 && ok2 && (h_p1 == h_p2));
			}

			// (j) cDecodeFlagsAllowJobPool (asserting 100% ST == MT SHA-256 identity across all MT-capable paths!)
			// Strictly obeys jp.get_total_threads() (-no_multithreading, -max_threads N, and ST WASI/Emscripten builds).
			{
				if (!can_run_mt_parity(jp))
				{
					R.record_skipped_invariant("flag/allow_job_pool_st_vs_mt", "single-threaded");
				}
				else
				{
					const uint32_t mt_threads = minimum<uint32_t>(4u, static_cast<uint32_t>(jp.get_total_threads()));
					job_pool mt_pool(mt_threads);
					det_counting_transcoder_job_pool adapter(mt_pool);
					transcoder_job_pool_scope scope(&adapter);

					const uint32_t ajp = basist::cDecodeFlagsAllowJobPool;
					const struct { const char* tag; const uint8_vec* pKtx2; basist::transcoder_texture_format fmt; uint32_t base_flags; } mt_cases[] =
					{
						{ "xuastc_4x4_BC7",      &art.xuastc_4x4_striped_ktx2,   basist::transcoder_texture_format::cTFBC7_RGBA, 0 },
						{ "xuastc_6x6_BC7",      &art.xuastc_6x6_rgba_mip_ktx2,  basist::transcoder_texture_format::cTFBC7_RGBA, 0 },
						{ "xubc7_BC7",           &art.xubc7_rgba_mip_ktx2,       basist::transcoder_texture_format::cTFBC7_RGBA, 0 },
						{ "xubc7_ETC2_RGBA",     &art.xubc7_rgba_mip_ktx2,       basist::transcoder_texture_format::cTFETC2_RGBA, 0 },
						{ "uastc_ldr_BC7",       &art.uastc_ldr_rgba_mip_ktx2,   basist::transcoder_texture_format::cTFBC7_RGBA, 0 },
						{ "uastc_ldr_ETC2_RGBA", &art.uastc_ldr_rgba_mip_ktx2,   basist::transcoder_texture_format::cTFETC2_RGBA, 0 },
						{ "etc1s_chroma_BC7",    &art.etc1s_rgba_mip_ktx2,       basist::transcoder_texture_format::cTFBC7_RGBA, basist::cDecodeFlagsETC1SHighQualityChromaFiltering },
						{ "astc_6x6_BC7",        &art.astc_6x6_astcf_rgba_mip_ktx2, basist::transcoder_texture_format::cTFBC7_RGBA, 0 },
						{ "uastc_hdr_4x4_BC6H",  &art.uastc_hdr_4x4_mip_ktx2,    basist::transcoder_texture_format::cTFBC6H, 0 },
						{ "astc_hdr_6x6_BC6H",   &art.astc_hdr_6x6_mip_ktx2,     basist::transcoder_texture_format::cTFBC6H, 0 }
					};

					uint64_t total_queued = 0;
					for (const auto& mc : mt_cases)
					{
						det_digest h_st, h_mt;
						const bool ok_st = transcode_ktx2_all_mips(*mc.pKtx2, mc.fmt, mc.base_flags, h_st);
						adapter.reset();
						const bool ok_mt = transcode_ktx2_all_mips(*mc.pKtx2, mc.fmt, mc.base_flags | ajp, h_mt);
						total_queued += adapter.get_queued();
						R.check_assert((std::string("flag/allow_job_pool_st_mt_") + mc.tag).c_str(), ok_st && ok_mt && (h_st == h_mt));
					}
					R.check_assert("flag/allow_job_pool_tasks_dispatched", total_queued > 0,
						(total_queued == 0) ? "0 tasks dispatched to transcoder job pool (silent ST fallback!)" : nullptr);
				}
			}

			// (k) XUASTC LDR ALL 14 block sizes (square + non-square) x ALL 3 syntax profiles (arith/hybrid/zstd):
			// Uses cASTCF (100% bit-exact scalar ASTC encoder across all ISAs/SIMD widths) on a 101x97 prime NP2 RGBA
			// image (9x9 = 81 > 64 blocks even at 12x12, avoiding the <= 64-block cFullArith auto-fallback so every
			// block size genuinely exercises Arith, Hybrid, and Full-Zstd encoders & decoders):
			//   1. Locks all 42 encoded .ktx2 bitstreams (enc/xuastc_all14_astcf_42, zero scalar override).
			//   2. Locks all 42 transcoded bundles (tc/xuastc_all14_<bs>_<syn>: native ASTC + BC7 + ETC2_RGBA + RGBA32,
			//      zero scalar override — SIMD, -no_simd, 4-wide NEON/SSE4.1, 8-wide AVX2, WASM all match identically).
			//   3. Verifies in-process SIMD == Scalar bit-exact transcoder parity on identical input bytes across all 42 cases.
			{
				static const char* const s_all14_tags[14] =
				{
					"4x4", "5x4", "5x5", "6x5", "6x6", "8x5", "8x6",
					"10x5", "10x6", "8x8", "10x8", "10x10", "12x10", "12x12"
				};
				static const char* const s_profile_tags[3] = { "arith", "hybrid", "zstd" };

#if BASISD_SUPPORT_XUASTC
				const struct { const char* tag; basist::basis_tex_format enc_fmt; basist::transcoder_texture_format astc_fmt; } all14[14] =
				{
					{ s_all14_tags[0],  basist::basis_tex_format::cXUASTC_LDR_4x4,   basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA },
					{ s_all14_tags[1],  basist::basis_tex_format::cXUASTC_LDR_5x4,   basist::transcoder_texture_format::cTFASTC_LDR_5x4_RGBA },
					{ s_all14_tags[2],  basist::basis_tex_format::cXUASTC_LDR_5x5,   basist::transcoder_texture_format::cTFASTC_LDR_5x5_RGBA },
					{ s_all14_tags[3],  basist::basis_tex_format::cXUASTC_LDR_6x5,   basist::transcoder_texture_format::cTFASTC_LDR_6x5_RGBA },
					{ s_all14_tags[4],  basist::basis_tex_format::cXUASTC_LDR_6x6,   basist::transcoder_texture_format::cTFASTC_LDR_6x6_RGBA },
					{ s_all14_tags[5],  basist::basis_tex_format::cXUASTC_LDR_8x5,   basist::transcoder_texture_format::cTFASTC_LDR_8x5_RGBA },
					{ s_all14_tags[6],  basist::basis_tex_format::cXUASTC_LDR_8x6,   basist::transcoder_texture_format::cTFASTC_LDR_8x6_RGBA },
					{ s_all14_tags[7],  basist::basis_tex_format::cXUASTC_LDR_10x5,  basist::transcoder_texture_format::cTFASTC_LDR_10x5_RGBA },
					{ s_all14_tags[8],  basist::basis_tex_format::cXUASTC_LDR_10x6,  basist::transcoder_texture_format::cTFASTC_LDR_10x6_RGBA },
					{ s_all14_tags[9],  basist::basis_tex_format::cXUASTC_LDR_8x8,   basist::transcoder_texture_format::cTFASTC_LDR_8x8_RGBA },
					{ s_all14_tags[10], basist::basis_tex_format::cXUASTC_LDR_10x8,  basist::transcoder_texture_format::cTFASTC_LDR_10x8_RGBA },
					{ s_all14_tags[11], basist::basis_tex_format::cXUASTC_LDR_10x10, basist::transcoder_texture_format::cTFASTC_LDR_10x10_RGBA },
					{ s_all14_tags[12], basist::basis_tex_format::cXUASTC_LDR_12x10, basist::transcoder_texture_format::cTFASTC_LDR_12x10_RGBA },
					{ s_all14_tags[13], basist::basis_tex_format::cXUASTC_LDR_12x12, basist::transcoder_texture_format::cTFASTC_LDR_12x12_RGBA }
				};
				const struct { const char* tag; basist::astc_ldr_t::xuastc_ldr_syntax syn; bool needs_zstd; } profiles[3] =
				{
					{ s_profile_tags[0], basist::astc_ldr_t::xuastc_ldr_syntax::cFullArith,        false },
					{ s_profile_tags[1], basist::astc_ldr_t::xuastc_ldr_syntax::cHybridArithZStd,  true  },
					{ s_profile_tags[2], basist::astc_ldr_t::xuastc_ldr_syntax::cFullZStd,         true  }
				};

				// Deterministic 101x97 prime NP2 RGBA fixture (9x9 = 81 > 64 blocks at 12x12)
				image img_101x97_rgba(101, 97);
				{
					basisu::rand rng(0xA1140097u);
					for (uint32_t y = 0; y < 97; y++)
					{
						for (uint32_t x = 0; x < 101; x++)
						{
							const color_rgba& base = img_np2_rgba(x % img_np2_rgba.get_width(), y % img_np2_rgba.get_height());
							const uint32_t tile_bias = ((x >= 59u) ? 23u : 0u) + ((y >= 53u) ? 41u : 0u);
							const uint32_t chk = (((x >> 3) ^ (y >> 3)) & 1u) ? 29u : 0u;
							const uint32_t r = (static_cast<uint32_t>(base.r) + tile_bias + chk + (rng.urand32() & 15u)) & 255u;
							const uint32_t g = (static_cast<uint32_t>(base.g) + (tile_bias >> 1) + (rng.urand32() & 15u)) & 255u;
							const uint32_t b = (static_cast<uint32_t>(base.b) + chk + (rng.urand32() & 15u)) & 255u;
							const uint32_t a = ((x >= 50u) || (y >= 48u))
								? static_cast<uint32_t>(clamp<int>(static_cast<int>(base.a) - static_cast<int>((x + y) & 63u), 16, 240))
								: static_cast<uint32_t>(base.a);
							img_101x97_rgba(x, y).set(static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b), static_cast<uint8_t>(a));
						}
					}
				}

				const bool can_simd_parity = basist::basisu_transcoder_is_simd_enabled();
				transcoder_simd_guard simd_guard;
				const bool toggle_ok = simd_guard.verify_toggle();
				R.check_assert("tc/xuastc_all14_simd_toggle", toggle_ok,
					toggle_ok ? nullptr : "basisu_transcoder_set_use_simd_for_testing() failed toggle contract");

				bool all_simd_parity_ok = toggle_ok;
				bool all_enc_ok = true;
				uint32_t expected_parity = 0;
				uint32_t parity_checked = 0;
				std::string parity_fail_detail;

				sha256_ctx enc_bundle_ctx;
				enc_bundle_ctx.init();

				auto transcode_all14_bundle = [&](const uint8_vec& ktx2, basist::basis_tex_format enc_fmt, basist::transcoder_texture_format astc_fmt, det_digest& out_digest) -> bool
				{
					const basist::transcoder_texture_format targets[4] =
					{
						astc_fmt,
						basist::transcoder_texture_format::cTFBC7_RGBA,
						basist::transcoder_texture_format::cTFETC2_RGBA,
						basist::transcoder_texture_format::cTFRGBA32
					};
					sha256_ctx bctx;
					bctx.init();
					for (uint32_t ti = 0; ti < 4; ti++)
					{
						if (!basist::basis_is_format_supported(targets[ti], enc_fmt))
							return false;
						det_digest td;
						if (!transcode_ktx2_all_mips(ktx2, targets[ti], 0, td))
							return false;
						bctx.update_u32_le(static_cast<uint32_t>(targets[ti]));
						bctx.update(td.m_sha256.data(), td.m_sha256.size());
						bctx.update_u32_le(td.m_adler32);
					}
					out_digest = bctx.final_digest();
					return true;
				};

				const bool has_full_targets =
					basist::basis_is_format_supported(basist::transcoder_texture_format::cTFBC7_RGBA, basist::basis_tex_format::cXUASTC_LDR_4x4) &&
					basist::basis_is_format_supported(basist::transcoder_texture_format::cTFETC2_RGBA, basist::basis_tex_format::cXUASTC_LDR_4x4) &&
					basist::basis_is_format_supported(basist::transcoder_texture_format::cTFRGBA32, basist::basis_tex_format::cXUASTC_LDR_4x4);

				for (const auto& bs : all14)
				{
					const bool has_astc_target = basist::basis_is_format_supported(bs.astc_fmt, bs.enc_fmt);
					for (const auto& pr : profiles)
					{
						const std::string tc_name = std::string("tc/xuastc_all14_") + bs.tag + "_" + pr.tag;
#if !BASISD_SUPPORT_KTX2_ZSTD
						if (pr.needs_zstd)
						{
							R.record_expected_skip(tc_name);
							all_enc_ok = false;
							continue;
						}
#else
						BASISU_NOTE_UNUSED(pr.needs_zstd);
#endif
						if (!has_full_targets || !has_astc_target)
						{
							R.record_expected_skip(tc_name);
							all_enc_ok = false;
							continue;
						}

						expected_parity++;

						basis_compressor_params p;
						p.set_format_mode_and_quality_effort(bs.enc_fmt, 75, 1);
						p.m_source_images.push_back(img_101x97_rgba);
						p.m_xuastc_ldr_syntax = static_cast<int>(pr.syn);
						p.m_xuastc_ldr_astc_comp_selection = static_cast<int>(xuastc_ldr_astc_comp_selection::cASTCF);
						p.set_srgb_options(true);
						p.set_ldr_srgb_channel_weights(true);

						uint8_vec ktx2;
						if (!run_compress(jp, p, ktx2) || ktx2.empty())
						{
							R.check_assert(tc_name.c_str(), false, "cASTCF XUASTC compress failed");
							all_enc_ok = false;
							continue;
						}

						enc_bundle_ctx.update_u32_le(static_cast<uint32_t>(bs.enc_fmt));
						enc_bundle_ctx.update_u32_le(static_cast<uint32_t>(pr.syn));
						enc_bundle_ctx.update_u64_le(static_cast<uint64_t>(ktx2.size()));
						enc_bundle_ctx.update(ktx2.data(), ktx2.size());

						det_digest h_cur;
						if (!transcode_all14_bundle(ktx2, bs.enc_fmt, bs.astc_fmt, h_cur))
						{
							R.check_assert(tc_name.c_str(), false, "transcode_all14_bundle failed");
							continue;
						}
						R.record_hash(tc_name, h_cur);

						if (can_simd_parity)
						{
							det_digest h_scalar;
							basist::basisu_transcoder_set_use_simd_for_testing(false);
							const bool ok_sc = transcode_all14_bundle(ktx2, bs.enc_fmt, bs.astc_fmt, h_scalar);
							basist::basisu_transcoder_set_use_simd_for_testing(simd_guard.m_prev);
							if (!ok_sc || (h_cur != h_scalar))
							{
								all_simd_parity_ok = false;
								if (parity_fail_detail.empty())
									parity_fail_detail = std::string("SIMD vs scalar mismatch on ") + bs.tag + "_" + pr.tag + (ok_sc ? "" : " (scalar transcode failed)");
							}
							parity_checked++;
						}
					}
				}

				if (all_enc_ok)
					R.record_hash("enc/xuastc_all14_astcf_42", enc_bundle_ctx.final_digest());
				else
					R.record_expected_skip("enc/xuastc_all14_astcf_42");

				if (can_simd_parity)
				{
					const bool count_ok = (expected_parity > 0) && (parity_checked == expected_parity);
					if (!count_ok && parity_fail_detail.empty())
						parity_fail_detail = string_format("parity_checked=%u != expected=%u", parity_checked, expected_parity);
					R.check_assert("tc/xuastc_all14_simd_vs_scalar_parity",
						all_simd_parity_ok && count_ok,
						parity_fail_detail.empty() ? nullptr : parity_fail_detail.c_str());
				}
#else
				BASISU_NOTE_UNUSED(img_np2_rgba);
				for (uint32_t bi = 0; bi < 14; bi++)
				{
					for (uint32_t pi = 0; pi < 3; pi++)
						R.record_expected_skip(std::string("tc/xuastc_all14_") + s_all14_tags[bi] + "_" + s_profile_tags[pi]);
				}
				R.record_expected_skip("enc/xuastc_all14_astcf_42");
#endif
			}

			// 3f. Embedded XUASTC LDR coverage-gap vectors (gap3: IDCT summation-order / FMA sensitivity [905 B];
			//     gap4: Zstd DCT coefficient magnitudes 255 & 256 [1,608 B]), with SIMD vs scalar parity.
			{
#if BASISD_SUPPORT_XUASTC
				// 100% synthetic Apache-2.0 fixtures (mirroring test_files/xuastc_gap3_idct_order_q45_s0.ktx2 and
				// test_files/xuastc_gap4_dct_mag256_q100_s2.ktx2) embedded directly for zero-external-file -test_determinism.
				static const uint8_t s_xuastc_gap3_idct_order_ktx2[905] = {
					0xABu, 0x4Bu, 0x54u, 0x58u, 0x20u, 0x32u, 0x30u, 0xBBu, 0x0Du, 0x0Au, 0x1Au, 0x0Au, 0x00u, 0x00u, 0x00u, 0x00u,
					0x01u, 0x00u, 0x00u, 0x00u, 0x30u, 0x00u, 0x00u, 0x00u, 0x30u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
					0x00u, 0x00u, 0x00u, 0x00u, 0x01u, 0x00u, 0x00u, 0x00u, 0x01u, 0x00u, 0x00u, 0x00u, 0x05u, 0x00u, 0x00u, 0x00u,
					0x68u, 0x00u, 0x00u, 0x00u, 0x2Cu, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
					0x98u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x0Cu, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
					0xA4u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE5u, 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
					0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x2Cu, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
					0x02u, 0x00u, 0x28u, 0x00u, 0xA9u, 0x01u, 0x02u, 0x00u, 0x05u, 0x05u, 0x00u, 0x00u, 0x10u, 0x00u, 0x00u, 0x00u,
					0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x7Fu, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
					0xFFu, 0xFFu, 0xFFu, 0xFFu, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE5u, 0x02u, 0x00u, 0x00u,
					0x00u, 0x01u, 0x00u, 0x00u, 0x00u, 0x0Au, 0x40u, 0x0Bu, 0xFAu, 0x5Cu, 0x15u, 0x74u, 0xB5u, 0xACu, 0xFFu, 0x99u,
					0xC7u, 0x0Fu, 0x73u, 0xF4u, 0x93u, 0x25u, 0x87u, 0xC8u, 0xF1u, 0xBEu, 0x8Bu, 0x0Bu, 0x48u, 0xE4u, 0xA0u, 0x08u,
					0x5Eu, 0xD7u, 0x10u, 0x33u, 0xACu, 0x91u, 0x08u, 0x56u, 0xB1u, 0xBBu, 0x4Du, 0xEAu, 0xF6u, 0xDDu, 0x5Cu, 0xE9u,
					0x73u, 0x29u, 0xBAu, 0x14u, 0xE6u, 0xB8u, 0xFBu, 0x84u, 0xD3u, 0xA0u, 0xDBu, 0x9Bu, 0xE3u, 0xC1u, 0x64u, 0xA9u,
					0xC2u, 0xF5u, 0x49u, 0x6Eu, 0x37u, 0x9Eu, 0x6Au, 0x2Au, 0xFCu, 0x2Du, 0xD1u, 0xF6u, 0xC4u, 0x69u, 0x28u, 0x41u,
					0x9Bu, 0x2Du, 0xE2u, 0x51u, 0x09u, 0x3Au, 0x52u, 0x1Bu, 0xA3u, 0xD8u, 0xD0u, 0x8Fu, 0x67u, 0xC2u, 0x4Eu, 0x53u,
					0x98u, 0xA9u, 0xD2u, 0x34u, 0xB7u, 0x80u, 0xB0u, 0x83u, 0xE8u, 0xB3u, 0x04u, 0x1Eu, 0xD6u, 0x91u, 0xDAu, 0xCFu,
					0xACu, 0x3Eu, 0x49u, 0xB4u, 0x09u, 0xE5u, 0xF2u, 0x86u, 0x95u, 0xB8u, 0x5Fu, 0x4Fu, 0x4Du, 0x9Cu, 0x96u, 0x2Au,
					0xFEu, 0x14u, 0x1Bu, 0x3Du, 0xCCu, 0x13u, 0x2Cu, 0x58u, 0x24u, 0x1Au, 0x54u, 0x5Au, 0x82u, 0xFBu, 0x1Fu, 0x96u,
					0x24u, 0x6Bu, 0xBCu, 0x01u, 0x5Cu, 0x51u, 0xF6u, 0xE1u, 0x64u, 0x54u, 0x86u, 0xB6u, 0xC9u, 0x13u, 0x26u, 0x73u,
					0x89u, 0x25u, 0x4Fu, 0x94u, 0x79u, 0xCAu, 0x42u, 0x98u, 0xD6u, 0x78u, 0xFBu, 0x09u, 0x51u, 0x48u, 0x25u, 0x31u,
					0xEFu, 0x38u, 0xBCu, 0x33u, 0x21u, 0x38u, 0x88u, 0x56u, 0xEEu, 0x95u, 0x52u, 0x95u, 0x9Du, 0x26u, 0x2Au, 0x31u,
					0xF1u, 0x7Du, 0x47u, 0x08u, 0x00u, 0x00u, 0x1Bu, 0xB3u, 0x3Cu, 0x26u, 0x38u, 0x47u, 0xBDu, 0xA2u, 0x55u, 0x18u,
					0x80u, 0x47u, 0x28u, 0x14u, 0x08u, 0xB8u, 0xE1u, 0xFCu, 0xAFu, 0xCCu, 0x96u, 0xEAu, 0x25u, 0x6Du, 0xB0u, 0x04u,
					0x00u, 0x56u, 0x3Fu, 0x7Cu, 0xCEu, 0x57u, 0x37u, 0xC3u, 0xAEu, 0xADu, 0xB2u, 0x23u, 0xEEu, 0xF3u, 0x96u, 0x04u,
					0x51u, 0x8Eu, 0xB8u, 0xD9u, 0x4Cu, 0x99u, 0x26u, 0xE1u, 0x4Au, 0x07u, 0x9Fu, 0x4Fu, 0x18u, 0x74u, 0x96u, 0xBFu,
					0x3Cu, 0xFFu, 0x4Du, 0x80u, 0x57u, 0x16u, 0xE4u, 0xACu, 0xA5u, 0x43u, 0x98u, 0xC4u, 0x94u, 0xD8u, 0x20u, 0xFEu,
					0x38u, 0x81u, 0xA2u, 0xD4u, 0xE1u, 0x16u, 0x20u, 0xF0u, 0x34u, 0x1Eu, 0xA6u, 0x02u, 0x40u, 0xBDu, 0x26u, 0x28u,
					0x2Fu, 0x8Du, 0x82u, 0x4Fu, 0x49u, 0x32u, 0x2Fu, 0xA8u, 0x5Du, 0x28u, 0x65u, 0x05u, 0x1Au, 0x99u, 0x1Cu, 0x46u,
					0x35u, 0x0Fu, 0xF3u, 0xB8u, 0x06u, 0x5Du, 0x05u, 0x33u, 0x36u, 0xC1u, 0x87u, 0x14u, 0x23u, 0xF3u, 0x7Cu, 0x9Du,
					0x91u, 0x95u, 0xD4u, 0x33u, 0xA0u, 0x83u, 0x42u, 0xB1u, 0x47u, 0xADu, 0x4Fu, 0x6Au, 0x17u, 0xBAu, 0x08u, 0xAFu,
					0x72u, 0x25u, 0x65u, 0xCEu, 0xCCu, 0xBEu, 0x74u, 0xF4u, 0x14u, 0x89u, 0x9Du, 0x8Du, 0x36u, 0x4Cu, 0x5Fu, 0x57u,
					0xA6u, 0x71u, 0xBBu, 0xF7u, 0x69u, 0xEDu, 0x50u, 0x4Cu, 0xC3u, 0xC1u, 0xB7u, 0xA7u, 0x0Du, 0x72u, 0xC9u, 0xC3u,
					0xA0u, 0x48u, 0xD8u, 0x46u, 0xABu, 0x23u, 0x18u, 0x63u, 0xF8u, 0x82u, 0xE6u, 0xF9u, 0x7Du, 0x84u, 0xDCu, 0xA6u,
					0xEBu, 0x81u, 0xEAu, 0x86u, 0xD8u, 0x53u, 0x5Bu, 0x05u, 0xE0u, 0xDCu, 0x64u, 0x2Du, 0x47u, 0x2Fu, 0x76u, 0xDAu,
					0x72u, 0x58u, 0xD1u, 0x0Bu, 0x7Eu, 0x7Eu, 0x3Eu, 0x23u, 0x6Au, 0x42u, 0x7Bu, 0x05u, 0x29u, 0x2Bu, 0x00u, 0x00u,
					0x00u, 0x5Au, 0xFEu, 0xCBu, 0x96u, 0x90u, 0xC1u, 0x16u, 0xC3u, 0xEBu, 0xEAu, 0x92u, 0x91u, 0x53u, 0x95u, 0xD0u,
					0x6Du, 0x72u, 0xBDu, 0xDEu, 0xC2u, 0x31u, 0xD3u, 0x6Fu, 0xD5u, 0x4Fu, 0xC0u, 0x20u, 0x46u, 0x9Au, 0x38u, 0x88u,
					0xCEu, 0xE2u, 0x7Eu, 0x0Eu, 0xF0u, 0xBEu, 0xEEu, 0x05u, 0x04u, 0xC6u, 0xD4u, 0xC1u, 0xDAu, 0xC3u, 0xC5u, 0x1Eu,
					0x85u, 0x21u, 0xFAu, 0xF2u, 0x60u, 0xC5u, 0x38u, 0x94u, 0x13u, 0xE4u, 0x95u, 0x75u, 0xA2u, 0x09u, 0x73u, 0x8Au,
					0x08u, 0xC3u, 0x05u, 0x39u, 0x15u, 0xEFu, 0x40u, 0x01u, 0x13u, 0x6Cu, 0x9Cu, 0xA9u, 0xF8u, 0x4Cu, 0x57u, 0xD8u,
					0x6Eu, 0x3Au, 0x36u, 0xF2u, 0xA1u, 0x3Au, 0x10u, 0x91u, 0xBDu, 0x0Eu, 0x94u, 0xA7u, 0x6Bu, 0xB0u, 0x3Fu, 0x1Fu,
					0xB7u, 0xE0u, 0x1Du, 0xD0u, 0x7Fu, 0x02u, 0x7Du, 0x34u, 0x3Du, 0x13u, 0xCCu, 0x8Du, 0xA9u, 0x04u, 0xFCu, 0x2Bu,
					0x07u, 0x4Cu, 0x40u, 0x13u, 0xB5u, 0x77u, 0x8Eu, 0xB0u, 0x7Au, 0x83u, 0xB0u, 0x92u, 0xEAu, 0x9Au, 0x16u, 0xEDu,
					0xBCu, 0x03u, 0x43u, 0x31u, 0xB5u, 0x9Fu, 0x8Bu, 0xFCu, 0x2Eu, 0xC9u, 0x72u, 0x9Fu, 0x94u, 0xBCu, 0x13u, 0x8Cu,
					0x59u, 0xB8u, 0x35u, 0xE4u, 0x11u, 0x78u, 0xB9u, 0x4Au, 0x65u, 0xDFu, 0x2Cu, 0x76u, 0x4Fu, 0xD1u, 0x4Au, 0x30u,
					0x7Fu, 0x64u, 0x08u, 0x09u, 0xC4u, 0x65u, 0xE3u, 0x6Au, 0xBCu, 0x72u, 0xDFu, 0xEDu, 0x11u, 0xDEu, 0x6Cu, 0x42u,
					0x5Bu, 0x1Du, 0xB3u, 0x7Du, 0x9Cu, 0x7Cu, 0xD2u, 0x8Eu, 0x9Fu, 0x8Cu, 0x05u, 0xCDu, 0xE0u, 0x59u, 0x70u, 0x61u,
					0x64u, 0x50u, 0x4Bu, 0x8Cu, 0x50u, 0x1Cu, 0x16u, 0x68u, 0xDFu, 0x2Eu, 0x07u, 0x0Au, 0x22u, 0x30u, 0xE8u, 0x4Du,
					0xD1u, 0xB4u, 0x8Bu, 0x26u, 0x06u, 0x42u, 0x82u, 0xCFu, 0xFAu, 0xA6u, 0x74u, 0xADu, 0x2Fu, 0xE9u, 0xCBu, 0x70u,
					0x80u, 0x00u, 0xF4u, 0x43u, 0x37u, 0xB9u, 0x03u, 0x0Eu, 0x7Fu, 0x00u, 0x47u, 0xB1u, 0xC0u, 0x82u, 0x9Cu, 0x00u,
					0x48u, 0x6Cu, 0x25u, 0x6Fu, 0xD3u, 0x81u, 0x89u, 0xAEu, 0x19u, 0x36u, 0x1Cu, 0xA2u, 0x02u, 0x2Bu, 0x02u, 0x93u,
					0x7Eu, 0x52u, 0x40u, 0xBAu, 0xE1u, 0x4Au, 0xC7u, 0x5Cu, 0x86u, 0x66u, 0x57u, 0x4Cu, 0x71u, 0xD3u, 0x95u, 0xF9u,
					0x6Du, 0x0Fu, 0xE1u, 0xA2u, 0x42u, 0x12u, 0x93u, 0x91u, 0x66u, 0x13u, 0x4Fu, 0x33u, 0x95u, 0xB3u, 0x3Fu, 0xF8u,
					0x9Bu, 0x6Du, 0x60u, 0x7Eu, 0x55u, 0xE9u, 0x59u, 0x0Du, 0x4Du, 0x89u, 0x03u, 0xCFu, 0x2Au, 0x66u, 0x6Eu, 0xB8u,
					0x2Cu, 0x28u, 0x45u, 0x43u, 0x04u, 0xCFu, 0xF1u, 0x12u, 0xB1u, 0x55u, 0x74u, 0x6Cu, 0x2Au, 0xF1u, 0x93u, 0x65u,
					0xFCu, 0xECu, 0xFDu, 0xB8u, 0x9Bu, 0xCFu, 0x82u, 0x80u, 0x00u,
				};

				static const uint8_t s_xuastc_gap4_dct_mag256_ktx2[1608] = {
					0xABu, 0x4Bu, 0x54u, 0x58u, 0x20u, 0x32u, 0x30u, 0xBBu, 0x0Du, 0x0Au, 0x1Au, 0x0Au, 0x00u, 0x00u, 0x00u, 0x00u,
					0x01u, 0x00u, 0x00u, 0x00u, 0x64u, 0x00u, 0x00u, 0x00u, 0x32u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
					0x00u, 0x00u, 0x00u, 0x00u, 0x01u, 0x00u, 0x00u, 0x00u, 0x01u, 0x00u, 0x00u, 0x00u, 0x05u, 0x00u, 0x00u, 0x00u,
					0x68u, 0x00u, 0x00u, 0x00u, 0x2Cu, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
					0x98u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x0Cu, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
					0xA4u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0xA4u, 0x05u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
					0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x2Cu, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
					0x02u, 0x00u, 0x28u, 0x00u, 0xA9u, 0x01u, 0x02u, 0x00u, 0x09u, 0x04u, 0x00u, 0x00u, 0x10u, 0x00u, 0x00u, 0x00u,
					0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x7Fu, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
					0xFFu, 0xFFu, 0xFFu, 0xFFu, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0xA4u, 0x05u, 0x00u, 0x00u,
					0x02u, 0x01u, 0x00u, 0x00u, 0x02u, 0x5Cu, 0x00u, 0x00u, 0x00u, 0x4Eu, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
					0x00u, 0x3Cu, 0x00u, 0x00u, 0x00u, 0x17u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x87u, 0x00u, 0x00u,
					0x00u, 0x2Bu, 0x00u, 0x00u, 0x00u, 0x44u, 0x00u, 0x00u, 0x00u, 0x5Fu, 0x00u, 0x00u, 0x00u, 0x95u, 0x00u, 0x00u,
					0x00u, 0x0Eu, 0x00u, 0x00u, 0x00u, 0x10u, 0x00u, 0x00u, 0x00u, 0x37u, 0x00u, 0x00u, 0x00u, 0x75u, 0x00u, 0x00u,
					0x00u, 0x0Eu, 0x00u, 0x00u, 0x00u, 0xCCu, 0x00u, 0x00u, 0x00u, 0x33u, 0x00u, 0x00u, 0x00u, 0x53u, 0x00u, 0x00u,
					0x00u, 0x3Eu, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE1u, 0x92u, 0x01u, 0xC8u, 0x00u, 0x88u, 0xECu,
					0xE8u, 0x03u, 0x30u, 0xF2u, 0xBFu, 0xEEu, 0xE9u, 0x4Fu, 0x0Du, 0xFAu, 0xD7u, 0x02u, 0x26u, 0xF2u, 0x90u, 0x96u,
					0xA3u, 0x3Du, 0xB7u, 0x79u, 0x48u, 0x33u, 0x18u, 0xEBu, 0xADu, 0x71u, 0x11u, 0xBEu, 0xFDu, 0x2Fu, 0xE4u, 0x5Cu,
					0x7Fu, 0x5Eu, 0xF9u, 0x44u, 0xB4u, 0x83u, 0x3Du, 0x58u, 0x01u, 0x56u, 0xE8u, 0x4Bu, 0xBEu, 0xA8u, 0xE2u, 0xAAu,
					0xB8u, 0x2Au, 0x79u, 0x83u, 0x15u, 0x60u, 0x8Du, 0x02u, 0xACu, 0x98u, 0x3Du, 0xB2u, 0x57u, 0xF6u, 0xCAu, 0xDEu,
					0x73u, 0x5Eu, 0xD9u, 0x5Cu, 0xBCu, 0x7Au, 0xBCu, 0x78u, 0xBCu, 0xAAu, 0x17u, 0xF7u, 0x5Au, 0xF3u, 0xE2u, 0x5Eu,
					0xD5u, 0x8Bu, 0x7Bu, 0xD5u, 0x57u, 0x28u, 0xB5u, 0x2Fu, 0xFDu, 0x20u, 0x64u, 0x2Du, 0x02u, 0x00u, 0x12u, 0x45u,
					0x0Eu, 0x14u, 0xD0u, 0xA5u, 0x03u, 0xCBu, 0x55u, 0x40u, 0x5Du, 0x91u, 0x72u, 0xDCu, 0x98u, 0x1Bu, 0xB0u, 0xDCu,
					0xEBu, 0x0Au, 0x30u, 0xD2u, 0xECu, 0x06u, 0xEBu, 0xD6u, 0xA5u, 0x5Bu, 0x55u, 0xE1u, 0xBBu, 0xFFu, 0x95u, 0x31u,
					0xB9u, 0x44u, 0x95u, 0xF4u, 0xDCu, 0xF6u, 0x96u, 0x73u, 0x72u, 0xC9u, 0x0Du, 0xD3u, 0x9Cu, 0xCCu, 0x0Eu, 0xD9u,
					0x66u, 0x46u, 0xB3u, 0x99u, 0xE5u, 0xB5u, 0x47u, 0x41u, 0x6Eu, 0x40u, 0x03u, 0x00u, 0x20u, 0x3Fu, 0xB7u, 0xA9u,
					0x5Cu, 0x37u, 0x04u, 0x28u, 0xB5u, 0x2Fu, 0xFDu, 0x20u, 0x5Du, 0x9Du, 0x01u, 0x00u, 0xD2u, 0xC3u, 0x09u, 0x0Au,
					0xC0u, 0xB4u, 0x63u, 0xB0u, 0xACu, 0xFBu, 0x2Bu, 0x93u, 0x25u, 0xA7u, 0xBFu, 0x8Au, 0xFEu, 0xD7u, 0xAAu, 0x4Au,
					0x0Cu, 0x87u, 0x30u, 0x25u, 0xF3u, 0xC7u, 0xE3u, 0xE2u, 0x07u, 0x88u, 0xEEu, 0xFDu, 0xE1u, 0x90u, 0xDAu, 0x59u,
					0x23u, 0x59u, 0x55u, 0xD5u, 0x7Cu, 0x3Cu, 0x04u, 0x04u, 0x05u, 0x2Du, 0x05u, 0x14u, 0x90u, 0xE0u, 0x0Au, 0x28u,
					0xB5u, 0x2Fu, 0xFDu, 0x20u, 0x0Eu, 0x71u, 0x00u, 0x00u, 0x94u, 0x01u, 0x00u, 0x01u, 0x00u, 0x00u, 0x00u, 0x00u,
					0x00u, 0x80u, 0x00u, 0x00u, 0x04u, 0x00u, 0x28u, 0xB5u, 0x2Fu, 0xFDu, 0x20u, 0x7Eu, 0xF1u, 0x03u, 0x00u, 0x9Bu,
					0xABu, 0xBCu, 0x89u, 0x9Bu, 0x89u, 0x8Bu, 0x9Au, 0xABu, 0x78u, 0x7Au, 0x78u, 0x8Bu, 0x9Au, 0x9Au, 0x89u, 0x7Au,
					0x89u, 0xEEu, 0x22u, 0xEEu, 0x0Cu, 0x9Cu, 0x54u, 0xDDu, 0x33u, 0xDDu, 0xDCu, 0xABu, 0x45u, 0xFFu, 0x11u, 0xFFu,
					0xEDu, 0xBCu, 0x34u, 0x00u, 0x00u, 0x00u, 0x0Du, 0xBEu, 0x12u, 0x31u, 0xDFu, 0x00u, 0xE3u, 0x0Au, 0xEFu, 0x00u,
					0x0Fu, 0x31u, 0x00u, 0x00u, 0xF0u, 0x10u, 0xF1u, 0x4Fu, 0x11u, 0x11u, 0xEFu, 0x33u, 0xDDu, 0x33u, 0x3Du, 0x17u,
					0x89u, 0x55u, 0xBBu, 0x55u, 0x4Eu, 0x28u, 0x78u, 0x34u, 0xD0u, 0xFFu, 0x35u, 0xD1u, 0xFEu, 0x20u, 0x02u, 0xEFu,
					0x12u, 0x21u, 0xDEu, 0xF3u, 0x3Fu, 0xEEu, 0x31u, 0x13u, 0xDDu, 0x4Eu, 0xE4u, 0xFFu, 0x22u, 0x22u, 0xEEu, 0xD2u,
					0x0Bu, 0x01u, 0x3Du, 0xB0u, 0xF0u, 0x2Fu, 0xD0u, 0xF0u, 0xE4u, 0x2Cu, 0xEFu, 0xE5u, 0x3Cu, 0xDEu, 0x50u, 0xE3u,
					0xCDu, 0x7Bu, 0xB7u, 0xFFu, 0x22u, 0x22u, 0xEEu, 0xB8u, 0x8Bu, 0xEEu, 0x31u, 0x13u, 0xDDu, 0x28u, 0xB5u, 0x2Fu,
					0xFDu, 0x20u, 0x30u, 0x15u, 0x01u, 0x00u, 0x02u, 0x83u, 0x07u, 0x05u, 0x30u, 0xFAu, 0x61u, 0x06u, 0x15u, 0x78u,
					0xFCu, 0xE5u, 0x51u, 0x8Fu, 0xEFu, 0xA6u, 0xC5u, 0x65u, 0xB7u, 0x57u, 0xD6u, 0x13u, 0x83u, 0x88u, 0xB0u, 0x79u,
					0x67u, 0x66u, 0x00u, 0x00u, 0x2Eu, 0x54u, 0x01u, 0x00u, 0x28u, 0xB5u, 0x2Fu, 0xFDu, 0x20u, 0x44u, 0xDDu, 0x01u,
					0x00u, 0x42u, 0xC4u, 0x0Du, 0x0Cu, 0x20u, 0xDFu, 0x11u, 0x09u, 0x53u, 0x4Bu, 0xE2u, 0x42u, 0x85u, 0x91u, 0xD3u,
					0x2Du, 0x97u, 0xAEu, 0xB6u, 0x6Bu, 0xA8u, 0x82u, 0xF1u, 0xAAu, 0x22u, 0x8Bu, 0xEAu, 0x45u, 0x05u, 0x51u, 0x4Du,
					0xE6u, 0x19u, 0xF7u, 0xCDu, 0x19u, 0x57u, 0x22u, 0x29u, 0xB3u, 0xC8u, 0x01u, 0x67u, 0x81u, 0x66u, 0x96u, 0xC7u,
					0x6Fu, 0x33u, 0x7Du, 0xFCu, 0xF6u, 0xEFu, 0xE9u, 0xBDu, 0x73u, 0xB0u, 0x75u, 0x00u, 0x28u, 0xB5u, 0x2Fu, 0xFDu,
					0x20u, 0x66u, 0xB5u, 0x02u, 0x00u, 0x62u, 0x86u, 0x14u, 0x16u, 0x60u, 0x59u, 0x07u, 0x3Bu, 0x78u, 0x40u, 0x52u,
					0xE6u, 0x01u, 0xDFu, 0x72u, 0x6Eu, 0xD1u, 0x5Cu, 0x1Au, 0xA9u, 0xB9u, 0x76u, 0x26u, 0xBAu, 0xC9u, 0x14u, 0x11u,
					0xB4u, 0xB4u, 0x7Du, 0x52u, 0xDFu, 0x25u, 0x05u, 0xD6u, 0x67u, 0x49u, 0x80u, 0xE3u, 0x3Bu, 0x24u, 0x27u, 0xD5u,
					0x31u, 0xD5u, 0x39u, 0x78u, 0x72u, 0x36u, 0x02u, 0x42u, 0x31u, 0xBFu, 0xB1u, 0x6Bu, 0x14u, 0xFFu, 0xEEu, 0x21u,
					0x24u, 0xB6u, 0xFBu, 0x7Fu, 0x8Eu, 0xFBu, 0xBFu, 0xFDu, 0x5Bu, 0x86u, 0x55u, 0xD8u, 0xA3u, 0x58u, 0xADu, 0x86u,
					0xACu, 0x56u, 0xC7u, 0x24u, 0x93u, 0x5Cu, 0x2Eu, 0xABu, 0x35u, 0xA1u, 0x00u, 0x28u, 0xB5u, 0x2Fu, 0xFDu, 0x20u,
					0xE6u, 0x65u, 0x04u, 0x00u, 0x52u, 0x88u, 0x1Au, 0x1Du, 0xB0u, 0xA9u, 0x03u, 0x6Fu, 0x6Eu, 0x24u, 0x3Cu, 0xC5u,
					0x4Au, 0x03u, 0x2Du, 0x49u, 0x4Du, 0x96u, 0xC4u, 0x2Du, 0x37u, 0xE1u, 0x1Cu, 0x11u, 0xB4u, 0x8Cu, 0x11u, 0x4Cu,
					0xB0u, 0x62u, 0x25u, 0x49u, 0x01u, 0xFFu, 0x7Bu, 0xBFu, 0x0Du, 0xA1u, 0xEDu, 0xBFu, 0xE7u, 0x1Fu, 0x31u, 0x84u,
					0x6Eu, 0x29u, 0xC3u, 0xC1u, 0xDAu, 0x04u, 0xB0u, 0x36u, 0xFFu, 0x99u, 0xA6u, 0xC7u, 0xB6u, 0x21u, 0x0Cu, 0x32u,
					0x48u, 0xA1u, 0xB9u, 0xEFu, 0x07u, 0xFFu, 0xFFu, 0xBDu, 0xA5u, 0x50u, 0x80u, 0x8Cu, 0x48u, 0xADu, 0xCEu, 0x65u,
					0x6Cu, 0x66u, 0x02u, 0x5Au, 0x5Du, 0xA6u, 0x8Bu, 0x4Du, 0x57u, 0x55u, 0xB1u, 0xD8u, 0xA5u, 0xC5u, 0x4Du, 0x8Bu,
					0x6Du, 0x33u, 0x6Au, 0x6Du, 0xDDu, 0x76u, 0x00u, 0x41u, 0x81u, 0x47u, 0x8Au, 0x20u, 0x66u, 0x18u, 0x06u, 0xFBu,
					0x0Fu, 0x0Cu, 0x00u, 0x6Fu, 0x35u, 0x9Cu, 0x3Bu, 0x87u, 0x4Fu, 0x35u, 0xE0u, 0xA8u, 0x01u, 0xD4u, 0x3Cu, 0x9Au,
					0x94u, 0x1Cu, 0xA0u, 0x49u, 0x50u, 0xF1u, 0x5Eu, 0x62u, 0xD4u, 0xC4u, 0xC0u, 0x94u, 0x61u, 0x90u, 0x6Fu, 0x16u,
					0x28u, 0xB5u, 0x2Fu, 0xFDu, 0x20u, 0x05u, 0x29u, 0x00u, 0x00u, 0x22u, 0x65u, 0x46u, 0x44u, 0x44u, 0x28u, 0xB5u,
					0x2Fu, 0xFDu, 0x20u, 0x07u, 0x39u, 0x00u, 0x00u, 0x10u, 0x10u, 0x10u, 0x10u, 0x10u, 0x10u, 0x10u, 0x28u, 0xB5u,
					0x2Fu, 0xFDu, 0x20u, 0x78u, 0x75u, 0x01u, 0x00u, 0x72u, 0x82u, 0x06u, 0x0Au, 0xC0u, 0xB7u, 0x01u, 0xFFu, 0x7Fu,
					0xD7u, 0x2Du, 0xB4u, 0x25u, 0xEDu, 0x03u, 0xA1u, 0x08u, 0x63u, 0x1Bu, 0xBEu, 0xDFu, 0x8Fu, 0x0Bu, 0x52u, 0x35u,
					0x49u, 0x4Eu, 0x68u, 0x54u, 0x06u, 0x00u, 0x2Cu, 0x84u, 0xB8u, 0x73u, 0xB1u, 0x5Du, 0x1Eu, 0x32u, 0x0Du, 0x41u,
					0x19u, 0x48u, 0xC0u, 0x52u, 0x04u, 0x28u, 0xB5u, 0x2Fu, 0xFDu, 0xA0u, 0x69u, 0x00u, 0x00u, 0x00u, 0x49u, 0x03u,
					0x00u, 0xFFu, 0x07u, 0x00u, 0xFEu, 0x02u, 0x57u, 0xFFu, 0x00u, 0x03u, 0xFEu, 0x57u, 0x07u, 0xFFu, 0x03u, 0x02u,
					0xFEu, 0x07u, 0x00u, 0xFFu, 0x02u, 0x57u, 0xFEu, 0x00u, 0x03u, 0xFFu, 0x2Eu, 0x18u, 0xFEu, 0x40u, 0x2Eu, 0xFFu,
					0x4Bu, 0x40u, 0xFEu, 0x2Cu, 0x1Fu, 0xFFu, 0x4Bu, 0x40u, 0xFEu, 0x18u, 0x4Bu, 0xFFu, 0x2Eu, 0x18u, 0xFEu, 0x06u,
					0x00u, 0xFFu, 0x06u, 0x00u, 0xFEu, 0x06u, 0x0Au, 0xFFu, 0x05u, 0x04u, 0xFEu, 0x04u, 0x04u, 0xFFu, 0x03u, 0x04u,
					0xFEu, 0x08u, 0x1Eu, 0xFFu, 0x13u, 0x0Eu, 0xFEu, 0x17u, 0x28u, 0xFFu, 0x3Eu, 0x05u, 0xFEu, 0x0Au, 0x08u, 0xFFu,
					0x1Cu, 0x0Du, 0xFEu, 0x0Fu, 0x27u, 0xFFu, 0x13u, 0x46u, 0xFEu, 0x5Cu, 0x0Eu, 0xFFu, 0x0Eu, 0x1Au, 0xFEu, 0x28u,
					0x47u, 0xFFu, 0x0Eu, 0x28u, 0xFEu, 0x1Au, 0x47u, 0xFFu, 0x47u, 0xBCu, 0x6Bu, 0xADu, 0xB5u, 0xDCu, 0xE7u, 0xFFu,
					0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0x01u, 0x28u, 0xB5u, 0x2Fu, 0xFDu, 0x60u, 0x98u, 0x00u, 0x15u,
					0x06u, 0x00u, 0xE2u, 0x8Fu, 0x27u, 0x18u, 0x80u, 0x4Du, 0x3Au, 0xA6u, 0x11u, 0xADu, 0xDFu, 0x18u, 0x62u, 0x5Eu,
					0xC5u, 0x61u, 0x05u, 0xF5u, 0xE3u, 0x46u, 0x28u, 0xDAu, 0xD4u, 0x51u, 0x2Cu, 0xF3u, 0xCBu, 0x14u, 0xEDu, 0x89u,
					0x4Eu, 0x84u, 0xA0u, 0x48u, 0xC4u, 0x27u, 0x46u, 0xE7u, 0xFFu, 0x6Fu, 0x6Cu, 0x97u, 0x8Du, 0xD1u, 0x89u, 0x50u,
					0x8Cu, 0x70u, 0x66u, 0x46u, 0x44u, 0x28u, 0x46u, 0x27u, 0x46u, 0x20u, 0x57u, 0x16u, 0xFEu, 0x3Au, 0x19u, 0x60u,
					0xB6u, 0x16u, 0x0Au, 0xE4u, 0x49u, 0x85u, 0xB7u, 0x9Au, 0x0Cu, 0x64u, 0xADu, 0x85u, 0x9Du, 0x1Fu, 0x2Cu, 0xFCu,
					0xDDu, 0x9Cu, 0x78u, 0xC8u, 0xF6u, 0xCEu, 0xF6u, 0xF0u, 0xD6u, 0x9Bu, 0xECu, 0x27u, 0x9Bu, 0x83u, 0xB7u, 0x87u,
					0x6Du, 0xFEu, 0xFAu, 0x6Eu, 0xFEu, 0x26u, 0x7Eu, 0xB0u, 0xF1u, 0xE1u, 0xEDu, 0x0Eu, 0x6Fu, 0xCDu, 0x9Bu, 0x59u,
					0xCEu, 0x64u, 0x7Bu, 0x27u, 0x6Cu, 0xB5u, 0x71u, 0x44u, 0x07u, 0x2Fu, 0x4Bu, 0x55u, 0x70u, 0x18u, 0xB7u, 0x3Au,
					0x82u, 0x8Fu, 0x90u, 0x2Au, 0x30u, 0x7Eu, 0x2Au, 0x36u, 0xE3u, 0x92u, 0x69u, 0x97u, 0xA5u, 0x0Bu, 0xE8u, 0x86u,
					0x93u, 0x9Au, 0xD8u, 0x39u, 0xD7u, 0xD3u, 0x05u, 0x65u, 0xD3u, 0x6Bu, 0x1Du, 0x43u, 0x92u, 0x9Du, 0x8Eu, 0xF5u,
					0x74u, 0xACu, 0x01u, 0x0Cu, 0x00u, 0x3Cu, 0x17u, 0x6Eu, 0x19u, 0x28u, 0x74u, 0xB8u, 0x4Eu, 0x18u, 0x04u, 0x68u,
					0x24u, 0x1Eu, 0x3Cu, 0x3Cu, 0x7Fu, 0x4Cu, 0x9Eu, 0x81u, 0xDEu, 0xBDu, 0xECu, 0xCBu, 0xF8u, 0x7Bu, 0xB3u, 0xC0u,
					0x14u, 0x0Au, 0x75u, 0x06u, 0x28u, 0xB5u, 0x2Fu, 0xFDu, 0x20u, 0x37u, 0x55u, 0x01u, 0x00u, 0x12u, 0x83u, 0x08u,
					0x0Du, 0xC0u, 0x6Bu, 0x0Du, 0x84u, 0xBDu, 0xB5u, 0x9Eu, 0x7Au, 0x2Au, 0xCBu, 0xF1u, 0xA7u, 0x85u, 0x7Fu, 0xCAu,
					0xCCu, 0xC2u, 0x9Fu, 0x41u, 0x08u, 0xA5u, 0xBFu, 0x53u, 0x4Au, 0x21u, 0x7Fu, 0xE1u, 0xCBu, 0xCCu, 0x02u, 0x18u,
					0x63u, 0x88u, 0x01u, 0x00u, 0x18u, 0xCAu, 0x11u, 0x28u, 0xB5u, 0x2Fu, 0xFDu, 0x20u, 0x92u, 0x55u, 0x02u, 0x00u,
					0x02u, 0xC4u, 0x0Du, 0x13u, 0xB0u, 0xEBu, 0x38u, 0x85u, 0x72u, 0x7Cu, 0xC3u, 0x30u, 0x94u, 0x24u, 0x07u, 0xC8u,
					0xF0u, 0x70u, 0x63u, 0x6Fu, 0xE1u, 0xE2u, 0x04u, 0xE9u, 0xA5u, 0xD7u, 0x86u, 0x19u, 0x26u, 0x94u, 0x1Fu, 0xF4u,
					0x76u, 0x57u, 0x17u, 0x33u, 0xBFu, 0x28u, 0xA5u, 0x98u, 0x73u, 0xCEu, 0xC1u, 0xB8u, 0xBBu, 0x22u, 0x0Fu, 0xBAu,
					0xCFu, 0x27u, 0xDDu, 0x79u, 0x4Du, 0xBEu, 0x6Au, 0x26u, 0xE9u, 0xE6u, 0x06u, 0x00u, 0xC7u, 0x40u, 0x02u, 0xD0u,
					0x1Au, 0x34u, 0x0Du, 0x84u, 0x6Eu, 0xD9u, 0xA8u, 0x32u, 0xE6u, 0x18u, 0x28u, 0xB5u, 0x2Fu, 0xFDu, 0x20u, 0xE6u,
					0xADu, 0x01u, 0x00u, 0xC2u, 0x02u, 0x07u, 0x09u, 0x30u, 0xD1u, 0x03u, 0x20u, 0xA5u, 0xC6u, 0x57u, 0xD5u, 0x01u,
					0xFDu, 0x8Fu, 0x7Eu, 0x49u, 0x5Fu, 0x36u, 0xD8u, 0xB2u, 0x04u, 0xB1u, 0x5Au, 0xADu, 0x36u, 0xB1u, 0x85u, 0xA3u,
					0x90u, 0x02u, 0x08u, 0x00u, 0x00u, 0x04u, 0x17u, 0x84u, 0xA9u, 0x40u, 0x38u, 0x8Au, 0x03u, 0xBCu, 0xF0u, 0xD1u,
					0xB2u, 0x75u, 0xD5u, 0x44u, 0x81u, 0x6Fu, 0x41u, 0x02u,
				};

				auto transcode_gap_pair = [&](const uint8_vec& ktx2, basist::transcoder_texture_format astc_fmt, det_digest& out_digest) -> bool
				{
					det_digest d_astc, d_rgba;
					if (!transcode_ktx2_all_mips(ktx2, astc_fmt, 0, d_astc))
						return false;
					if (!transcode_ktx2_all_mips(ktx2, basist::transcoder_texture_format::cTFRGBA32, 0, d_rgba))
						return false;
					sha256_ctx bctx;
					bctx.init();
					bctx.update(d_astc.m_sha256.data(), d_astc.m_sha256.size());
					bctx.update_u32_le(d_astc.m_adler32);
					bctx.update(d_rgba.m_sha256.data(), d_rgba.m_sha256.size());
					bctx.update_u32_le(d_rgba.m_adler32);
					out_digest = bctx.final_digest();
					return true;
				};

				const bool can_simd_parity = basist::basisu_transcoder_is_simd_enabled();
				transcoder_simd_guard simd_guard;
				bool gap_simd_parity_ok = true;
				std::string gap_parity_detail;

				// gap3: 48x48 6x6 s0 Q=45 (64 planes engineered onto .5 IDCT rounding boundaries; catches FMA & separable IDCT)
				{
					uint8_vec ktx2(sizeof(s_xuastc_gap3_idct_order_ktx2));
					memcpy(ktx2.data(), s_xuastc_gap3_idct_order_ktx2, sizeof(s_xuastc_gap3_idct_order_ktx2));
					det_digest h_cur;
					if (transcode_gap_pair(ktx2, basist::transcoder_texture_format::cTFASTC_LDR_6x6_RGBA, h_cur))
					{
						R.record_hash("tc/xuastc_gap3_idct_order", h_cur);
						if (can_simd_parity)
						{
							det_digest h_sc;
							basist::basisu_transcoder_set_use_simd_for_testing(false);
							const bool ok_sc = transcode_gap_pair(ktx2, basist::transcoder_texture_format::cTFASTC_LDR_6x6_RGBA, h_sc);
							basist::basisu_transcoder_set_use_simd_for_testing(simd_guard.m_prev);
							if (!ok_sc || (h_cur != h_sc))
							{
								gap_simd_parity_ok = false;
								gap_parity_detail = "gap3_idct_order SIMD vs scalar mismatch";
							}
						}
					}
					else
					{
						R.check_assert("tc/xuastc_gap3_idct_order", false, "gap3_idct_order transcode failed");
					}
				}

				// gap4: 100x50 10x5 s2 Q=100 (Zstd DCT coefficient magnitudes 255 & 256)
#if BASISD_SUPPORT_KTX2_ZSTD
				{
					uint8_vec ktx2(sizeof(s_xuastc_gap4_dct_mag256_ktx2));
					memcpy(ktx2.data(), s_xuastc_gap4_dct_mag256_ktx2, sizeof(s_xuastc_gap4_dct_mag256_ktx2));
					det_digest h_cur;
					if (transcode_gap_pair(ktx2, basist::transcoder_texture_format::cTFASTC_LDR_10x5_RGBA, h_cur))
					{
						R.record_hash("tc/xuastc_gap4_dct_mag256", h_cur);
						if (can_simd_parity)
						{
							det_digest h_sc;
							basist::basisu_transcoder_set_use_simd_for_testing(false);
							const bool ok_sc = transcode_gap_pair(ktx2, basist::transcoder_texture_format::cTFASTC_LDR_10x5_RGBA, h_sc);
							basist::basisu_transcoder_set_use_simd_for_testing(simd_guard.m_prev);
							if (!ok_sc || (h_cur != h_sc))
							{
								gap_simd_parity_ok = false;
								if (gap_parity_detail.empty())
									gap_parity_detail = "gap4_dct_mag256 SIMD vs scalar mismatch";
							}
						}
					}
					else
					{
						R.check_assert("tc/xuastc_gap4_dct_mag256", false, "gap4_dct_mag256 transcode failed");
					}
				}
#else
				BASISU_NOTE_UNUSED(s_xuastc_gap4_dct_mag256_ktx2);
				R.record_expected_skip("tc/xuastc_gap4_dct_mag256");
#endif

				if (can_simd_parity)
				{
					R.check_assert("tc/xuastc_gap_simd_vs_scalar_parity", gap_simd_parity_ok,
						gap_parity_detail.empty() ? nullptr : gap_parity_detail.c_str());
				}
#else
				R.record_expected_skip("tc/xuastc_gap3_idct_order");
				R.record_expected_skip("tc/xuastc_gap4_dct_mag256");
#endif
			}
		}

		// -----------------------------------------------------------------------------
		// Section 4: Real-Time Image Encoder (basisu_rt_encode_image*),
		//            Image Transcoder (basist::image_transcoder), and
		//            HDR Image Transcoder (basist::hdr_image_transcoder)
		// -----------------------------------------------------------------------------

		// Build deduplicated ascending thread counts: 1, 2, 3, 4, 8, 16, ..., max_threads (always including max_threads).
		basisu::vector<uint32_t> build_det_thread_sweep_counts(uint32_t max_threads)
		{
			basisu::vector<uint32_t> counts;
			const uint32_t capped = minimum<uint32_t>(maximum<uint32_t>(max_threads, 1u), 32u);
			static const uint32_t s_candidates[] = { 1u, 2u, 3u, 4u, 8u, 16u, 32u };
			for (uint32_t c : s_candidates)
			{
				if (c <= capped)
					counts.push_back(c);
			}
			if (counts.empty() || (counts.back() != capped))
				counts.push_back(capped);
			return counts;
		}

		// 61x37 non-div4 deterministic RGBA image (rich gradients, sharp edges, opaque + translucent alpha)
		image make_img_rt_61x37(const image& img_rgba64)
		{
			const uint32_t W = 61, H = 37;
			image img(W, H);
			basisu::rand rng(0x87610037u);
			for (uint32_t y = 0; y < H; y++)
			{
				for (uint32_t x = 0; x < W; x++)
				{
					const color_rgba& src = img_rgba64((x + 3u) & 63u, (y + 11u) & 63u);
					const uint32_t stripe = (((x * 3u + y * 5u) >> 3) & 1u) ? 24u : 0u;
					const uint32_t r = (static_cast<uint32_t>(src.r) + stripe + (rng.urand32() & 7u)) & 255u;
					const uint32_t g = (static_cast<uint32_t>(src.g) + (x * 2u) + (rng.urand32() & 7u)) & 255u;
					const uint32_t b = (static_cast<uint32_t>(src.b) + (y * 3u) + (rng.urand32() & 7u)) & 255u;
					uint32_t a = src.a;
					if ((x < 24u) && (y < 20u))
						a = 255u;
					else if ((x >= 44u) && (y >= 24u))
						a = static_cast<uint32_t>((x * 7u + y * 11u) & 255u);
					img(x, y).set(static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b), static_cast<uint8_t>(a));
				}
			}
			return img;
		}

		// 256x256 deterministic RGBA image (64x64 = 4096 blocks: exceeds BASISU_RT_ENCODE_MIN_THREADED_BLOCKS
		// and BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS, splitting into >= 2 parallel bands across 2..32 threads).
		image make_img_rt_256x256(const image& img_rgba64)
		{
			const uint32_t W = 256, H = 256;
			image img(W, H);
			basisu::rand rng(0x87256256u);
			for (uint32_t y = 0; y < H; y++)
			{
				const uint32_t ty = y >> 6;
				for (uint32_t x = 0; x < W; x++)
				{
					const uint32_t tx = x >> 6;
					const color_rgba& base = img_rgba64(x & 63u, y & 63u);
					const uint32_t tile = ty * 4u + tx;
					const uint32_t r = (static_cast<uint32_t>(base.r) + tile * 13u + (x >> 2) + (rng.urand32() & 7u)) & 255u;
					const uint32_t g = (static_cast<uint32_t>(base.g) + tile * 29u + (y >> 2) + (rng.urand32() & 7u)) & 255u;
					const uint32_t b = (static_cast<uint32_t>(base.b) + ((x ^ y) >> 1) + (rng.urand32() & 7u)) & 255u;
					const uint32_t a = ((tx == 0u) && (ty == 0u)) ? 255u : ((static_cast<uint32_t>(base.a) + tile * 17u) & 255u);
					img(x, y).set(static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b), static_cast<uint8_t>(a));
				}
			}
			return img;
		}

		// 64x64 deterministic tangent-space normal map (pure + - * / sqrtf, zero libm transcendentals)
		image make_img_normal_64x64()
		{
			const uint32_t W = 64, H = 64;
			image img(W, H);
			for (uint32_t y = 0; y < H; y++)
			{
				for (uint32_t x = 0; x < W; x++)
				{
					const float u = (static_cast<float>(x) + 0.5f) / 32.0f - 1.0f;
					const float v = (static_cast<float>(y) + 0.5f) / 32.0f - 1.0f;
					const float r2 = u * u + v * v;
					// Smooth dome + crisp beveled diamond ridge
					float nx = u * 0.72f;
					float ny = v * 0.72f;
					if (fabsf(u) + fabsf(v) < 0.55f)
					{
						nx = (u >= 0.0f) ? 0.45f : -0.45f;
						ny = (v >= 0.0f) ? 0.45f : -0.45f;
					}
					else if (r2 > 0.85f)
					{
						nx *= 0.25f;
						ny *= 0.25f;
					}
					const float nz2 = det_clampf(1.0f - nx * nx - ny * ny, 0.04f, 1.0f);
					const float nz = sqrtf(nz2);
					const float inv_len = 1.0f / sqrtf(nx * nx + ny * ny + nz * nz);
					const uint8_t r8 = det_f_to_u8((nx * inv_len * 0.5f + 0.5f) * 255.0f);
					const uint8_t g8 = det_f_to_u8((ny * inv_len * 0.5f + 0.5f) * 255.0f);
					const uint8_t b8 = det_f_to_u8((nz * inv_len * 0.5f + 0.5f) * 255.0f);
					const uint8_t a8 = static_cast<uint8_t>((x * 3u + y * 5u) & 255u);
					img(x, y).set(r8, g8, b8, a8);
				}
			}
			return img;
		}

		// 61x37 non-div4 deterministic HDR float32 RGB image (wide dynamic range + sanitize edge cases)
		basisu::vector<float> make_hdr_rgb_61x37(const imagef& img_hdr64)
		{
			const uint32_t W = 61, H = 37;
			basisu::vector<float> rgb(static_cast<size_t>(W) * H * 3u);
			for (uint32_t y = 0; y < H; y++)
			{
				for (uint32_t x = 0; x < W; x++)
				{
					const vec4F& s = img_hdr64((x + 2u) & 63u, (y + 5u) & 63u);
					const float scale = 0.25f + static_cast<float>((x * 7u + y * 13u) & 31u) * 0.125f;
					float r = s[0] * scale;
					float g = s[1] * scale;
					float b = s[2] * scale;
					// Exercise negative, -0, +Inf, NaN, and >65504 sanitize paths deterministically
					if ((x == 0u) && (y == 0u)) { r = -1.5f; g = -0.0f; b = 70000.0f; }
					else if ((x == 1u) && (y == 0u)) { r = 65504.0f; g = 65408.0f; b = 65216.0f; }
					else if ((x == 2u) && (y == 0u))
					{
						uint32_t qnan_bits = 0x7FC00000u;
						uint32_t inf_bits = 0x7F800000u;
						memcpy(&r, &qnan_bits, 4);
						memcpy(&g, &inf_bits, 4);
						b = 0.0f;
					}
					const size_t o = (static_cast<size_t>(y) * W + x) * 3u;
					rgb[o + 0u] = r;
					rgb[o + 1u] = g;
					rgb[o + 2u] = b;
				}
			}
			return rgb;
		}

		// 256x128 deterministic HDR float32 RGB image (64x32 = 2048 blocks >= BASISU_HDR_IMAGE_MIN_THREADED_BLOCKS)
		basisu::vector<float> make_hdr_rgb_256x128(const imagef& img_hdr64)
		{
			const uint32_t W = 256, H = 128;
			basisu::vector<float> rgb(static_cast<size_t>(W) * H * 3u);
			for (uint32_t y = 0; y < H; y++)
			{
				const uint32_t ty = y >> 6;
				for (uint32_t x = 0; x < W; x++)
				{
					const uint32_t tx = x >> 6;
					const vec4F& s = img_hdr64(x & 63u, y & 63u);
					const float gain = 0.125f * static_cast<float>(1u + tx * 3u + ty * 5u);
					const float bias = static_cast<float>((x ^ y) & 15u) * 0.03125f;
					const size_t o = (static_cast<size_t>(y) * W + x) * 3u;
					rgb[o + 0u] = s[0] * gain + bias;
					rgb[o + 1u] = s[1] * gain + bias * 0.5f;
					rgb[o + 2u] = s[2] * gain + bias * 0.25f;
				}
			}
			return rgb;
		}

#if BASISU_SUPPORT_FPNG
		struct fpng_simd_level_guard
		{
			uint32_t m_prev;
			fpng_simd_level_guard() : m_prev(fpng2::fpng_get_simd_level()) { }
			~fpng_simd_level_guard() { fpng2::fpng_set_simd_level(m_prev); }
		};

		struct fpng_job_pool_guard
		{
			fpng2::fpng_job_pool* m_prev;
			explicit fpng_job_pool_guard(fpng2::fpng_job_pool* pNew) : m_prev(fpng2::fpng_get_job_pool())
			{
				fpng2::fpng_set_job_pool(pNew);
			}
			~fpng_job_pool_guard() { fpng2::fpng_set_job_pool(m_prev); }
		};

		class det_counting_fpng_job_pool : public fpng2::fpng_job_pool
		{
		public:
			explicit det_counting_fpng_job_pool(job_pool& jp) : m_jpool(jp) { }

			virtual uint32_t get_total_threads() const override { return static_cast<uint32_t>(m_jpool.get_total_threads()); }

			virtual job_group_handle begin_group() override { return this; }

			virtual void queue_task(job_group_handle h, job_task_func_ptr pTask, void* pData, uint32_t task_index) override
			{
				BASISU_NOTE_UNUSED(h);
				m_queued.fetch_add(1, std::memory_order_relaxed);
				m_jpool.add_job([pTask, pData, task_index] { (*pTask)(pData, task_index); });
			}

			virtual void wait_group(job_group_handle h) override
			{
				BASISU_NOTE_UNUSED(h);
				m_jpool.wait_for_all();
			}

			void reset() { m_queued.store(0, std::memory_order_relaxed); }
			uint64_t get_queued() const { return m_queued.load(std::memory_order_relaxed); }

		private:
			job_pool& m_jpool;
			std::atomic<uint64_t> m_queued{ 0 };
		};

		static inline uint32_t det_read_be32(const uint8_t* p)
		{
			return (static_cast<uint32_t>(p[0]) << 24) |
				(static_cast<uint32_t>(p[1]) << 16) |
				(static_cast<uint32_t>(p[2]) << 8) |
				static_cast<uint32_t>(p[3]);
		}

		// Validates PNG signature, IHDR fields, chunk ordering, exact EOF after IEND, and every chunk's CRC-32
		// against BOTH buminiz::mz_crc32 and fpng2::fpng_crc32.
		bool verify_png_structure_and_crcs(
			const uint8_t* pData, size_t size,
			uint32_t exp_w, uint32_t exp_h,
			uint8_t exp_bit_depth, uint8_t exp_color_type,
			const char* const* pExpected_chunks = nullptr, size_t num_expected_chunks = 0)
		{
			static const uint8_t kPngSig[8] = { 0x89u, 0x50u, 0x4Eu, 0x47u, 0x0Du, 0x0Au, 0x1Au, 0x0Au };
			if (!pData || (size < 8u + 25u + 12u) || (memcmp(pData, kPngSig, 8u) != 0))
				return false;

			size_t ofs = 8u;
			uint32_t chunk_idx = 0u;
			bool seen_ihdr = false;
			bool seen_idat = false;
			bool seen_iend = false;
			size_t match_idx = 0u;

			while (ofs + 12u <= size)
			{
				const uint32_t len = det_read_be32(pData + ofs);
				if (len > 0x7FFFFFFFu)
					return false;
				if ((ofs + 12u + static_cast<size_t>(len)) > size)
					return false;

				const uint8_t* pType = pData + ofs + 4u;
				const uint8_t* pPayload = pData + ofs + 8u;
				const uint32_t stored_crc = det_read_be32(pPayload + len);

				const uint32_t mz_crc = static_cast<uint32_t>(buminiz::mz_crc32(0u, pType, static_cast<size_t>(len) + 4u));
				const uint32_t fp_crc = fpng2::fpng_crc32(pType, static_cast<size_t>(len) + 4u, fpng2::FPNG_CRC32_INIT);
				if ((stored_crc != mz_crc) || (stored_crc != fp_crc))
					return false;

				if (chunk_idx == 0u)
				{
					if ((memcmp(pType, "IHDR", 4u) != 0) || (len != 13u))
						return false;
					if ((det_read_be32(pPayload + 0u) != exp_w) || (det_read_be32(pPayload + 4u) != exp_h))
						return false;
					if ((pPayload[8] != exp_bit_depth) || (pPayload[9] != exp_color_type) ||
						(pPayload[10] != 0u) || (pPayload[11] != 0u) || (pPayload[12] != 0u))
						return false;
					seen_ihdr = true;
				}
				else if (memcmp(pType, "IDAT", 4u) == 0)
				{
					if (seen_iend)
						return false;
					seen_idat = true;
				}
				else if (memcmp(pType, "IEND", 4u) == 0)
				{
					if (len != 0u)
						return false;
					seen_iend = true;
				}
				else if (seen_iend)
				{
					return false;
				}

				if (pExpected_chunks && (match_idx < num_expected_chunks))
				{
					if (memcmp(pType, pExpected_chunks[match_idx], 4u) == 0)
						match_idx++;
				}

				ofs += 12u + static_cast<size_t>(len);
				chunk_idx++;
				if (seen_iend)
					break;
			}

			if (!seen_ihdr || !seen_idat || !seen_iend || (ofs != size))
				return false;
			if (pExpected_chunks && (match_idx != num_expected_chunks))
				return false;
			return true;
		}

		bool decode_png_to_rgba32(const uint8_t* pPng, size_t png_size, uint32_t exp_w, uint32_t exp_h, uint8_vec& out_rgba)
		{
#if BASISD_SUPPORT_IMAGE_INPUT
			if (basist::is_image_input_supported(basist::image_format::cPNG))
			{
				basist::image_transcoder tc;
				if (!tc.init(pPng, static_cast<uint32_t>(png_size), basist::image_format::cPNG) || !tc.start_transcoding())
					return false;
				if ((tc.get_width() != exp_w) || (tc.get_height() != exp_h))
					return false;
				out_rgba.resize(static_cast<size_t>(exp_w) * exp_h * 4u);
				memset(out_rgba.data(), 0, out_rgba.size());
				return tc.transcode_image_level(out_rgba.data(), exp_w * exp_h,
					basist::transcoder_texture_format::cTFRGBA32, 0, 0, 0,
					basist::cImageSwizzleDefault, basist::cImageSwizzleDefault,
					basist::cImageSwizzleDefault, basist::cImageSwizzleDefault,
					basist::libjpeg_decode_method::cAuto, false);
			}
#endif
			image decoded;
			if (!load_png(pPng, png_size, decoded))
				return false;
			if ((decoded.get_width() != exp_w) || (decoded.get_height() != exp_h))
				return false;
			out_rgba.resize(static_cast<size_t>(exp_w) * exp_h * 4u);
			memcpy(out_rgba.data(), decoded.get_ptr(), out_rgba.size());
			return true;
		}

		uint8_vec expand_8bit_to_rgba32(const uint8_t* pSrc, uint32_t w, uint32_t h, uint32_t num_chans)
		{
			const size_t n = static_cast<size_t>(w) * h;
			uint8_vec out(n * 4u);
			for (size_t i = 0; i < n; i++)
			{
				const uint8_t* s = pSrc + i * num_chans;
				uint8_t* d = out.data() + i * 4u;
				if (num_chans == 1u) { d[0] = s[0]; d[1] = s[0]; d[2] = s[0]; d[3] = 255u; }
				else if (num_chans == 2u) { d[0] = s[0]; d[1] = s[0]; d[2] = s[0]; d[3] = s[1]; }
				else if (num_chans == 3u) { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = 255u; }
				else { d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3]; }
			}
			return out;
		}
#endif // BASISU_SUPPORT_FPNG

		void run_rt_and_image_section(
			det_runner& R,
			job_pool& jp,
			const image& img_rgba64,
			const imagef& img_hdr64)
		{
			const image img_rt_61x37 = make_img_rt_61x37(img_rgba64);
			const image img_rt_256x256 = make_img_rt_256x256(img_rgba64);
			const image img_normal_64 = make_img_normal_64x64();
			const basisu::vector<float> hdr_61x37 = make_hdr_rgb_61x37(img_hdr64);
			const basisu::vector<float> hdr_256x128 = make_hdr_rgb_256x128(img_hdr64);

			R.record_hash("input/img_rt_61x37", hash_image_ldr(img_rt_61x37));
			R.record_hash("input/img_rt_256x256", hash_image_ldr(img_rt_256x256));
			R.record_hash("input/img_normal_64", hash_image_ldr(img_normal_64));
			{
				sha256_ctx hctx;
				hctx.init();
				hctx.update_u32_le(61u);
				hctx.update_u32_le(37u);
				for (float v : hdr_61x37) hctx.update_f32_le(v);
				hctx.update_u32_le(256u);
				hctx.update_u32_le(128u);
				for (float v : hdr_256x128) hctx.update_f32_le(v);
				R.record_hash("input/img_hdr_rt", hctx.final_digest());
			}

			const basisu::vector<uint32_t> sweep_threads = build_det_thread_sweep_counts(static_cast<uint32_t>(jp.get_total_threads()));
			const bool mt_enabled = can_run_mt_parity(jp);
			BASISU_NOTE_UNUSED(sweep_threads);
			BASISU_NOTE_UNUSED(mt_enabled);

			// =====================================================================
			// 4A. basisu_rt_encode_image & basisu_rt_encode_image_etc1_rgb_a
			// =====================================================================
			{
				enum { kRT_ETC1_RGB_A = 1000 };
				struct rt_target_desc
				{
					const char* tag;
					int fmt_id;
					bool has_hq;
					bool needs_full_etc2;
				};
				static const rt_target_desc s_rt_targets[13] =
				{
					{ "BC1_RGB",           static_cast<int>(basist::transcoder_texture_format::cTFBC1_RGB),           true,  false },
					{ "BC2_RGBA",          static_cast<int>(basist::transcoder_texture_format::cTFBC2_RGBA),          true,  false },
					{ "BC3_RGBA",          static_cast<int>(basist::transcoder_texture_format::cTFBC3_RGBA),          true,  false },
					{ "BC4_R",             static_cast<int>(basist::transcoder_texture_format::cTFBC4_R),             false, false },
					{ "BC5_RG",            static_cast<int>(basist::transcoder_texture_format::cTFBC5_RG),            false, false },
					{ "BC7_RGBA",          static_cast<int>(basist::transcoder_texture_format::cTFBC7_RGBA),          true,  false },
					{ "ETC1_RGB",          static_cast<int>(basist::transcoder_texture_format::cTFETC1_RGB),          false, false },
					{ "ETC1_RGB_A",        kRT_ETC1_RGB_A,                                                            false, false },
					{ "ETC2_RGB",          static_cast<int>(basist::transcoder_texture_format::cTFETC2_RGB),          true,  true  },
					{ "ETC2_RGBA",         static_cast<int>(basist::transcoder_texture_format::cTFETC2_RGBA),         true,  true  },
					{ "ASTC_LDR_4x4_RGBA", static_cast<int>(basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA), false, false },
					{ "ETC2_EAC_R11",      static_cast<int>(basist::transcoder_texture_format::cTFETC2_EAC_R11),      true,  false },
					{ "ETC2_EAC_RG11",     static_cast<int>(basist::transcoder_texture_format::cTFETC2_EAC_RG11),     true,  false }
				};

#if BASISD_SUPPORT_XUASTC
				// Double-prefill (0x00 and 0x32) so unwritten tail/padding bytes can never leak into SHA-256.
				auto run_rt_encode = [](const image& src, int fmt_id, const basist::rt_encode_params& params, uint8_vec& out_bytes) -> bool
				{
					const uint32_t w = src.get_width();
					const uint32_t h = src.get_height();
					const uint32_t num_blocks = ((w + 3u) / 4u) * ((h + 3u) / 4u);
					const uint8_t* pPixels = reinterpret_cast<const uint8_t*>(src.get_ptr());
					size_t total_bytes = 0;
					if (fmt_id == kRT_ETC1_RGB_A)
					{
						if (!basist::basisu_rt_encode_is_format_supported(basist::transcoder_texture_format::cTFETC1_RGB))
							return false;
						total_bytes = static_cast<size_t>(num_blocks) * 16u;
					}
					else
					{
						const basist::transcoder_texture_format tf = static_cast<basist::transcoder_texture_format>(fmt_id);
						if (!basist::basisu_rt_encode_is_format_supported(tf))
							return false;
						total_bytes = static_cast<size_t>(num_blocks) * basist::basis_get_bytes_per_block_or_pixel(tf);
					}
					uint8_vec bufs[2];
					for (uint32_t pass = 0; pass < 2u; pass++)
					{
						bufs[pass].resize(total_bytes);
						if (total_bytes)
							memset(bufs[pass].data(), pass ? 0x32 : 0x00, total_bytes);
						bool ok = false;
						if (fmt_id == kRT_ETC1_RGB_A)
						{
							const size_t plane_bytes = static_cast<size_t>(num_blocks) * 8u;
							ok = basist::basisu_rt_encode_image_etc1_rgb_a(
								pPixels, w, h, 4, 0,
								bufs[pass].data(), num_blocks,
								bufs[pass].data() + plane_bytes, num_blocks,
								params, 0);
						}
						else
						{
							ok = basist::basisu_rt_encode_image(
								pPixels, w, h, 4, 0,
								bufs[pass].data(), num_blocks,
								static_cast<basist::transcoder_texture_format>(fmt_id), params, 0);
						}
						if (!ok)
							return false;
					}
					if (!buffers_equal(bufs[0], bufs[1]))
						return false;
					out_bytes.swap(bufs[0]);
					return true;
				};
#endif

				// 4A.1: All 13 targets (default + HQ where distinct) on img_rgba64
				for (const auto& t : s_rt_targets)
				{
					const std::string def_name = std::string("rtenc/rgba64_") + t.tag + "_def";
					const std::string hq_name = std::string("rtenc/rgba64_") + t.tag + "_hq";
#if !BASISD_SUPPORT_XUASTC
					R.record_expected_skip(def_name);
					if (t.has_hq) R.record_expected_skip(hq_name);
#else
#if !BASISD_SUPPORT_FULL_ETC2_ENCODER
					if (t.needs_full_etc2)
					{
						R.record_expected_skip(def_name);
						if (t.has_hq) R.record_expected_skip(hq_name);
						continue;
					}
#endif
					basist::rt_encode_params p_def;
					uint8_vec buf;
					if (run_rt_encode(img_rgba64, t.fmt_id, p_def, buf))
						R.record_hash(def_name, hash_bytes(buf.data(), buf.size()));
					else
						R.check_assert(def_name.c_str(), false, "basisu_rt_encode_image default failed");

					if (t.has_hq)
					{
						basist::rt_encode_params p_hq;
						p_hq.set_high_quality(true);
						if (run_rt_encode(img_rgba64, t.fmt_id, p_hq, buf))
							R.record_hash(hq_name, hash_bytes(buf.data(), buf.size()));
						else
							R.check_assert(hq_name.c_str(), false, "basisu_rt_encode_image HQ failed");
					}
#endif
				}

				// 4A.2: Special modes (m_bc7_exact_opaque_alpha, 61x37 non-div4 all 13 targets, swizzle + constants, m_full_etc2=false)
#if BASISD_SUPPORT_XUASTC
				{
					// m_bc7_exact_opaque_alpha = true (+ verify all 64 opaque blocks decode alpha == 255)
					basist::rt_encode_params p_eoa;
					p_eoa.m_bc7_exact_opaque_alpha = true;
					uint8_vec bc7_eoa;
					const bool ok_eoa = run_rt_encode(img_rgba64, static_cast<int>(basist::transcoder_texture_format::cTFBC7_RGBA), p_eoa, bc7_eoa);
					if (ok_eoa)
						R.record_hash("rtenc/rgba64_BC7_exact_opaque", hash_bytes(bc7_eoa.data(), bc7_eoa.size()));
					else
						R.check_assert("rtenc/rgba64_BC7_exact_opaque", false, "rt_encode BC7 exact_opaque failed");

					uint32_t opaque_cnt = 0;
					R.check_assert("rtenc/rgba64_BC7_exact_opaque_alpha255",
						ok_eoa && verify_bc7_exact_opaque_alpha(reinterpret_cast<const uint8_t*>(img_rgba64.get_ptr()), 64u, 64u, bc7_eoa, opaque_cnt) && (opaque_cnt >= 64u));

					// Non-div4 61x37 across all 13 targets
#if BASISD_SUPPORT_FULL_ETC2_ENCODER
					{
						sha256_ctx ctx;
						ctx.init();
						bool all_ok = true;
						basist::rt_encode_params p_def;
						for (const auto& t : s_rt_targets)
						{
							uint8_vec buf;
							if (!run_rt_encode(img_rt_61x37, t.fmt_id, p_def, buf))
							{
								all_ok = false;
								break;
							}
							ctx.update_u32_le(static_cast<uint32_t>(t.fmt_id));
							ctx.update_u64_le(static_cast<uint64_t>(buf.size()));
							ctx.update(buf.data(), buf.size());
						}
						if (all_ok)
							R.record_hash("rtenc/np2_61x37_all13", ctx.final_digest());
						else
							R.check_assert("rtenc/np2_61x37_all13", false, "rt_encode 61x37 failed");
					}
#else
					R.record_expected_skip("rtenc/np2_61x37_all13");
#endif

					// Explicit non-identity swizzle ({2, 1, 0, 3} BGRA) & constant 0/255 swizzle ({0, 4, 5, 3})
#if BASISD_SUPPORT_FULL_ETC2_ENCODER
					{
						sha256_ctx ctx;
						ctx.init();
						bool all_ok = true;
						basist::rt_encode_params p_bgra;
						p_bgra.m_swizzle[0] = 2; p_bgra.m_swizzle[1] = 1; p_bgra.m_swizzle[2] = 0; p_bgra.m_swizzle[3] = 3;
						const int bgra_fmts[] = {
							static_cast<int>(basist::transcoder_texture_format::cTFBC7_RGBA),
							static_cast<int>(basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA),
							static_cast<int>(basist::transcoder_texture_format::cTFETC2_RGBA),
							kRT_ETC1_RGB_A
						};
						for (int fid : bgra_fmts)
						{
							uint8_vec buf;
							if (!run_rt_encode(img_rgba64, fid, p_bgra, buf)) { all_ok = false; break; }
							ctx.update_u32_le(static_cast<uint32_t>(fid));
							ctx.update(buf.data(), buf.size());
						}
						basist::rt_encode_params p_const;
						p_const.m_swizzle[0] = 0; p_const.m_swizzle[1] = 4; p_const.m_swizzle[2] = 5; p_const.m_swizzle[3] = 3;
						const int const_fmts[] = {
							static_cast<int>(basist::transcoder_texture_format::cTFBC5_RG),
							static_cast<int>(basist::transcoder_texture_format::cTFETC2_EAC_RG11),
							static_cast<int>(basist::transcoder_texture_format::cTFBC3_RGBA),
							kRT_ETC1_RGB_A
						};
						for (int fid : const_fmts)
						{
							uint8_vec buf;
							if (!run_rt_encode(img_rgba64, fid, p_const, buf)) { all_ok = false; break; }
							ctx.update_u32_le(static_cast<uint32_t>(fid) ^ 0x80000000u);
							ctx.update(buf.data(), buf.size());
						}
						if (all_ok)
							R.record_hash("rtenc/rgba64_swizzle_bgra_const", ctx.final_digest());
						else
							R.check_assert("rtenc/rgba64_swizzle_bgra_const", false, "rt_encode swizzle failed");
					}
#else
					R.record_expected_skip("rtenc/rgba64_swizzle_bgra_const");
#endif

					// m_full_etc2 = false (always valid, even when BASISD_SUPPORT_FULL_ETC2_ENCODER == 0!)
					{
						basist::rt_encode_params p_nf;
						p_nf.m_full_etc2 = false;
						uint8_vec etc1_buf, etc2_rgb_nf, etc2_rgba_nf;
						const bool ok1 = run_rt_encode(img_rgba64, static_cast<int>(basist::transcoder_texture_format::cTFETC1_RGB), p_nf, etc1_buf);
						const bool ok2 = run_rt_encode(img_rgba64, static_cast<int>(basist::transcoder_texture_format::cTFETC2_RGB), p_nf, etc2_rgb_nf);
						const bool ok3 = run_rt_encode(img_rgba64, static_cast<int>(basist::transcoder_texture_format::cTFETC2_RGBA), p_nf, etc2_rgba_nf);
						R.check_assert("rtenc/nofull_etc2_rgb_eq_etc1", ok1 && ok2 && buffers_equal(etc1_buf, etc2_rgb_nf));
						if (ok2 && ok3)
						{
							sha256_ctx ctx;
							ctx.init();
							ctx.update(etc2_rgb_nf.data(), etc2_rgb_nf.size());
							ctx.update(etc2_rgba_nf.data(), etc2_rgba_nf.size());
							R.record_hash("rtenc/rgba64_nofull_etc2", ctx.final_digest());
						}
						else
							R.check_assert("rtenc/rgba64_nofull_etc2", false, "rt_encode m_full_etc2=false failed");
					}

					// 4A.3: Large 256x256 (4096 blocks) ST goldens + Multi-Thread-Count invariance sweep
					const struct { const char* tag; int fmt_id; bool needs_full_etc2; } mt_rt_fmts[] =
					{
						{ "BC1_RGB",           static_cast<int>(basist::transcoder_texture_format::cTFBC1_RGB),           false },
						{ "BC7_RGBA",          static_cast<int>(basist::transcoder_texture_format::cTFBC7_RGBA),          false },
						{ "ASTC_LDR_4x4_RGBA", static_cast<int>(basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA), false },
						{ "ETC2_RGBA",         static_cast<int>(basist::transcoder_texture_format::cTFETC2_RGBA),         true  },
						{ "ETC2_EAC_RG11",     static_cast<int>(basist::transcoder_texture_format::cTFETC2_EAC_RG11),     false },
						{ "ETC1_RGB_A",        kRT_ETC1_RGB_A,                                                            false }
					};

					basisu::vector<uint8_vec> st_mt_refs(std::size(mt_rt_fmts));
					basisu::vector<bool> st_mt_valid(std::size(mt_rt_fmts), false);
					for (size_t i = 0; i < std::size(mt_rt_fmts); i++)
					{
						const std::string st_name = std::string("rtenc/mt256_") + mt_rt_fmts[i].tag + "_st";
#if !BASISD_SUPPORT_FULL_ETC2_ENCODER
						if (mt_rt_fmts[i].needs_full_etc2)
						{
							R.record_expected_skip(st_name);
							continue;
						}
#endif
						basist::rt_encode_params p_st;
						p_st.m_allow_job_pool = false;
						if (run_rt_encode(img_rt_256x256, mt_rt_fmts[i].fmt_id, p_st, st_mt_refs[i]))
						{
							st_mt_valid[i] = true;
							R.record_hash(st_name, hash_bytes(st_mt_refs[i].data(), st_mt_refs[i].size()));
						}
						else
							R.check_assert(st_name.c_str(), false, "rt_encode 256x256 ST failed");
					}

					if (!mt_enabled)
					{
						R.record_skipped_invariant("rtenc/mt256_thread_sweep", "single-threaded");
					}
					else
					{
						bool all_mt_ok = true;
						bool all_dispatched = true;
						std::string fail_detail;
						for (uint32_t t : sweep_threads)
						{
							job_pool pool(t);
							det_counting_transcoder_job_pool adapter(pool);
							transcoder_job_pool_scope scope(&adapter);
							basist::rt_encode_params p_mt;
							p_mt.m_allow_job_pool = true;
							for (size_t i = 0; i < std::size(mt_rt_fmts); i++)
							{
								if (!st_mt_valid[i])
									continue;
								adapter.reset();
								uint8_vec mt_buf;
								const bool ok = run_rt_encode(img_rt_256x256, mt_rt_fmts[i].fmt_id, p_mt, mt_buf);
								const uint64_t queued = adapter.get_queued();
								if (!ok || !buffers_equal(st_mt_refs[i], mt_buf))
								{
									all_mt_ok = false;
									if (fail_detail.empty())
										fail_detail = string_format("ST!=MT on %s with %u threads (ok=%u)", mt_rt_fmts[i].tag, t, static_cast<uint32_t>(ok));
								}
								const bool rt_can_band = (t >= 2u) &&
									(4096ULL > static_cast<uint64_t>(BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS)) &&
									(4096ULL >= static_cast<uint64_t>(BASISU_RT_ENCODE_MIN_THREADED_BLOCKS)) &&
									(((static_cast<uint64_t>(BASISU_RT_ENCODE_MIN_BLOCKS_PER_BAND) + 63ULL) / 64ULL) < 64ULL);
								if (rt_can_band && (queued < 2u))
								{
									all_dispatched = false;
									if (fail_detail.empty())
										fail_detail = string_format("only %llu tasks queued on %s with %u threads (expected >=2 bands!)", static_cast<unsigned long long>(queued), mt_rt_fmts[i].tag, t);
								}
							}
						}
						R.check_assert("rtenc/mt256_thread_sweep", all_mt_ok && all_dispatched,
							fail_detail.empty() ? nullptr : fail_detail.c_str());
					}

					// In-process SIMD vs Scalar parity on basisu_rt_encode_image
					if (basist::basisu_transcoder_is_simd_enabled())
					{
						transcoder_simd_guard simd_guard;
						bool parity_ok = true;
						std::string pdetail;
						basist::rt_encode_params p_def;
						for (const auto& t : s_rt_targets)
						{
							uint8_vec b_simd, b_sc;
							const bool ok1 = run_rt_encode(img_rgba64, t.fmt_id, p_def, b_simd);
							basist::basisu_transcoder_set_use_simd_for_testing(false);
							const bool ok2 = run_rt_encode(img_rgba64, t.fmt_id, p_def, b_sc);
							basist::basisu_transcoder_set_use_simd_for_testing(simd_guard.m_prev);
							if (!ok1 || !ok2 || !buffers_equal(b_simd, b_sc))
							{
								parity_ok = false;
								if (pdetail.empty())
									pdetail = std::string("SIMD!=Scalar on ") + t.tag;
							}
						}
						R.check_assert("rtenc/rgba64_simd_vs_scalar", parity_ok, pdetail.empty() ? nullptr : pdetail.c_str());
					}
				}
#else
				R.record_expected_skip("rtenc/rgba64_BC7_exact_opaque");
				R.record_expected_skip("rtenc/np2_61x37_all13");
				R.record_expected_skip("rtenc/rgba64_swizzle_bgra_const");
				R.record_expected_skip("rtenc/rgba64_nofull_etc2");
				R.record_expected_skip("rtenc/mt256_BC1_RGB_st");
				R.record_expected_skip("rtenc/mt256_BC7_RGBA_st");
				R.record_expected_skip("rtenc/mt256_ASTC_LDR_4x4_RGBA_st");
				R.record_expected_skip("rtenc/mt256_ETC2_RGBA_st");
				R.record_expected_skip("rtenc/mt256_ETC2_EAC_RG11_st");
				R.record_expected_skip("rtenc/mt256_ETC1_RGB_A_st");
#endif
			}

			// =====================================================================
			// 4B. basist::image_transcoder (init_rgba32 + Wuffs in-memory PNG)
			// =====================================================================
			{
#if BASISD_SUPPORT_IMAGE_INPUT
				auto imgtc_level = [](const basist::image_transcoder& tc, basist::transcoder_texture_format fmt,
					uint32_t flags, int sr, int sg, int sb, int sa, bool y_flip, uint8_vec& out) -> bool
				{
					if (!tc.is_transcode_format_supported(fmt))
						return false;
					const uint32_t w = tc.get_width(), h = tc.get_height();
					const uint32_t sz_bytes = basist::basis_compute_transcoded_image_size_in_bytes(fmt, w, h);
					const uint32_t unit_b = basist::basis_get_bytes_per_block_or_pixel(fmt);
					if (!sz_bytes || !unit_b || (sz_bytes % unit_b))
						return false;
					const uint32_t units = sz_bytes / unit_b;
					out.resize(sz_bytes);
					memset(out.data(), 0, out.size());
					return tc.transcode_image_level(out.data(), units, fmt, flags, 0, 0, sr, sg, sb, sa, basist::libjpeg_decode_method::cAuto, y_flip);
				};

				auto imgtc_mip_chain = [](const basist::image_transcoder& tc, const basist::image_mip_params& params, uint8_vec& out_concat) -> bool
				{
					basist::image_mip_chain_info info;
					if (!tc.get_mip_chain_info(params, info) || (info.m_total_levels == 0))
						return false;
					out_concat.resize(static_cast<size_t>(info.m_total_size_in_bytes));
					memset(out_concat.data(), 0, out_concat.size());
					basist::image_mip_level_dst dsts[basist::cImageMaxMipLevels];
					size_t ofs = 0;
					for (uint32_t k = 0; k < info.m_total_levels; k++)
					{
						dsts[k].m_pData = out_concat.data() + ofs;
						dsts[k].m_size_in_blocks_or_pixels = info.m_levels[k].m_size_in_blocks_or_pixels;
						dsts[k].m_row_pitch_in_blocks_or_pixels = 0;
						ofs += info.m_levels[k].m_size_in_bytes;
					}
					return tc.transcode_mip_chain(params, dsts, info.m_total_levels);
				};

				auto make_png_in_memory = [](const image& img, uint8_vec& out_png) -> bool
				{
					size_t png_sz = 0;
					void* pPng = buminiz::tdefl_write_image_to_png_file_in_memory_ex(
						img.get_ptr(), static_cast<int>(img.get_width()), static_cast<int>(img.get_height()), 4, &png_sz, 1, MZ_FALSE);
					if (!pPng || (png_sz == 0))
						return false;
					out_png.resize(png_sz);
					memcpy(out_png.data(), pPng, png_sz);
					buminiz::mz_free(pPng);
					return true;
				};

				basist::image_transcoder tc_rgba64, tc_61x37, tc_norm64, tc_256;
				const bool init_ok =
					tc_rgba64.init_rgba32(img_rgba64.get_ptr(), img_rgba64.get_width(), img_rgba64.get_height(), 0, true) &&
					tc_rgba64.start_transcoding() &&
					tc_61x37.init_rgba32(img_rt_61x37.get_ptr(), img_rt_61x37.get_width(), img_rt_61x37.get_height(), 0, true) &&
					tc_61x37.start_transcoding() &&
					tc_norm64.init_rgba32(img_normal_64.get_ptr(), img_normal_64.get_width(), img_normal_64.get_height(), 0, false) &&
					tc_norm64.start_transcoding() &&
					tc_256.init_rgba32(img_rt_256x256.get_ptr(), img_rt_256x256.get_width(), img_rt_256x256.get_height(), 0, true) &&
					tc_256.start_transcoding();
				R.check_assert("imgtc/init_rgba32", init_ok);

				const bool has_full_imgtc_fmts =
					init_ok &&
					BASISD_SUPPORT_FULL_ETC2_ENCODER &&
					tc_rgba64.is_transcode_format_supported(basist::transcoder_texture_format::cTFBC7_RGBA) &&
					tc_rgba64.is_transcode_format_supported(basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA) &&
					tc_rgba64.is_transcode_format_supported(basist::transcoder_texture_format::cTFETC2_RGBA) &&
					tc_rgba64.is_transcode_format_supported(basist::transcoder_texture_format::cTFPVRTC1_4_RGBA) &&
					tc_rgba64.is_transcode_format_supported(basist::transcoder_texture_format::cTFRGBA32);

				// 4B.1: Single-level transcode_image_level() on raw RGBA32 (default, y_flip + swizzle, non-div4 61x37)
				if (has_full_imgtc_fmts)
				{
					const basist::transcoder_texture_format pot_fmts[5] =
					{
						basist::transcoder_texture_format::cTFRGBA32,
						basist::transcoder_texture_format::cTFBC7_RGBA,
						basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA,
						basist::transcoder_texture_format::cTFETC2_RGBA,
						basist::transcoder_texture_format::cTFPVRTC1_4_RGBA
					};
					{
						sha256_ctx ctx;
						ctx.init();
						bool ok = true;
						for (auto fmt : pot_fmts)
						{
							uint8_vec buf;
							if (!imgtc_level(tc_rgba64, fmt, 0, basist::cImageSwizzleDefault, basist::cImageSwizzleDefault, basist::cImageSwizzleDefault, basist::cImageSwizzleDefault, false, buf))
							{
								ok = false; break;
							}
							ctx.update_u32_le(static_cast<uint32_t>(fmt));
							ctx.update(buf.data(), buf.size());
						}
						if (ok) R.record_hash("imgtc/rgba64_level_default", ctx.final_digest());
						else R.check_assert("imgtc/rgba64_level_default", false, "imgtc_level default failed");
					}
					{
						sha256_ctx ctx;
						ctx.init();
						bool ok = true;
						for (auto fmt : pot_fmts)
						{
							uint8_vec buf;
							if (!imgtc_level(tc_rgba64, fmt, 0, 2, 1, 0, 3, true, buf))
							{
								ok = false; break;
							}
							ctx.update_u32_le(static_cast<uint32_t>(fmt));
							ctx.update(buf.data(), buf.size());
						}
						if (ok) R.record_hash("imgtc/rgba64_level_yflip_swizzle", ctx.final_digest());
						else R.check_assert("imgtc/rgba64_level_yflip_swizzle", false, "imgtc_level y_flip+swizzle failed");
					}
					{
						const basist::transcoder_texture_format np2_fmts[4] =
						{
							basist::transcoder_texture_format::cTFRGBA32,
							basist::transcoder_texture_format::cTFBC7_RGBA,
							basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA,
							basist::transcoder_texture_format::cTFETC2_RGBA
						};
						sha256_ctx ctx;
						ctx.init();
						bool ok = true;
						for (auto fmt : np2_fmts)
						{
							uint8_vec b0, b1;
							if (!imgtc_level(tc_61x37, fmt, 0, basist::cImageSwizzleDefault, basist::cImageSwizzleDefault, basist::cImageSwizzleDefault, basist::cImageSwizzleDefault, false, b0) ||
								!imgtc_level(tc_61x37, fmt, 0, 0, 3, basist::cImageSwizzleZero, basist::cImageSwizzleOne, true, b1))
							{
								ok = false; break;
							}
							ctx.update_u32_le(static_cast<uint32_t>(fmt));
							ctx.update(b0.data(), b0.size());
							ctx.update(b1.data(), b1.size());
						}
						if (ok) R.record_hash("imgtc/np2_61x37_level", ctx.final_digest());
						else R.check_assert("imgtc/np2_61x37_level", false, "imgtc_level 61x37 failed");
					}
				}
				else
				{
					R.record_expected_skip("imgtc/rgba64_level_default");
					R.record_expected_skip("imgtc/rgba64_level_yflip_swizzle");
					R.record_expected_skip("imgtc/np2_61x37_level");
				}

				// 4B.2: In-memory PNG encoded via miniz -> Wuffs PNG decode through image_transcoder::init(..., cPNG)
				if (has_full_imgtc_fmts && basist::is_image_input_supported(basist::image_format::cPNG))
				{
					uint8_vec png64, png61;
					const bool enc_png_ok = make_png_in_memory(img_rgba64, png64) && make_png_in_memory(img_rt_61x37, png61);
					basist::image_transcoder tc_png64, tc_png61;
					const bool init_png_ok = enc_png_ok &&
						tc_png64.init(png64.data(), static_cast<uint32_t>(png64.size()), basist::image_format::cPNG) && tc_png64.start_transcoding() &&
						tc_png61.init(png61.data(), static_cast<uint32_t>(png61.size()), basist::image_format::cPNG) && tc_png61.start_transcoding();

					uint8_vec raw_rgba, png_rgba;
					const bool rgba_ok = init_png_ok &&
						imgtc_level(tc_rgba64, basist::transcoder_texture_format::cTFRGBA32, 0, -1, -1, -1, -1, false, raw_rgba) &&
						imgtc_level(tc_png64, basist::transcoder_texture_format::cTFRGBA32, 0, -1, -1, -1, -1, false, png_rgba);
					R.check_assert("imgtc/wuffs_png_eq_raw_rgba32", rgba_ok && buffers_equal(raw_rgba, png_rgba));

					const basist::transcoder_texture_format pot_fmts[5] =
					{
						basist::transcoder_texture_format::cTFRGBA32,
						basist::transcoder_texture_format::cTFBC7_RGBA,
						basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA,
						basist::transcoder_texture_format::cTFETC2_RGBA,
						basist::transcoder_texture_format::cTFPVRTC1_4_RGBA
					};
					{
						sha256_ctx ctx;
						ctx.init();
						bool ok = init_png_ok;
						for (auto fmt : pot_fmts)
						{
							if (!ok) break;
							uint8_vec buf;
							if (!imgtc_level(tc_png64, fmt, 0, -1, -1, -1, -1, false, buf)) { ok = false; break; }
							ctx.update_u32_le(static_cast<uint32_t>(fmt));
							ctx.update(buf.data(), buf.size());
						}
						if (ok) R.record_hash("imgtc/png_rgba64_level", ctx.final_digest());
						else R.check_assert("imgtc/png_rgba64_level", false, "Wuffs PNG level transcode failed");
					}
					{
						sha256_ctx ctx;
						ctx.init();
						basist::image_mip_params mp0, mp1;
						mp0.m_fmt = basist::transcoder_texture_format::cTFBC7_RGBA;
						mp0.m_filter = basist::image_mip_filter::cBox;
						mp0.m_srgb_mask = basist::cImageMipSRGBMaskRGB;
						mp0.m_div4_mode = basist::image_mip0_div4_mode::cReplicate;
						mp1.m_fmt = basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA;
						mp1.m_filter = basist::image_mip_filter::cCR4;
						mp1.m_srgb_mask = basist::cImageMipSRGBMaskNone;
						mp1.m_div4_mode = basist::image_mip0_div4_mode::cPointResample;
						uint8_vec m0, m1;
						if (init_png_ok && imgtc_mip_chain(tc_png61, mp0, m0) && imgtc_mip_chain(tc_png61, mp1, m1))
						{
							ctx.update(m0.data(), m0.size());
							ctx.update(m1.data(), m1.size());
							R.record_hash("imgtc/png_61x37_mip", ctx.final_digest());
						}
						else
							R.check_assert("imgtc/png_61x37_mip", false, "Wuffs PNG 61x37 mip chain failed");
					}
				}
				else
				{
					R.record_expected_skip("imgtc/png_rgba64_level");
					R.record_expected_skip("imgtc/png_61x37_mip");
				}

				// 4B.3: Mip-chain goldens (cBox/cCR4 x sRGB/linear, cNormalizeXYZ, div4 cReplicate/cPointResample, y_flip+swizzle GPU)
				if (has_full_imgtc_fmts)
				{
					auto hash_mip_case = [&](const char* name, const basist::image_transcoder& tc, const basist::image_mip_params& mp)
					{
						uint8_vec out;
						if (imgtc_mip_chain(tc, mp, out))
							R.record_hash(name, hash_bytes(out.data(), out.size()));
						else
							R.check_assert(name, false, "transcode_mip_chain failed");
					};

					{
						basist::image_mip_params mp;
						mp.m_fmt = basist::transcoder_texture_format::cTFRGBA32;
						mp.m_filter = basist::image_mip_filter::cBox;
						mp.m_srgb_mask = basist::cImageMipSRGBMaskRGB;
						hash_mip_case("imgtc/mip_box_srgb_rgba32", tc_rgba64, mp);

						mp.m_srgb_mask = basist::cImageMipSRGBMaskNone;
						hash_mip_case("imgtc/mip_box_linear_rgba32", tc_rgba64, mp);

						mp.m_filter = basist::image_mip_filter::cCR4;
						mp.m_srgb_mask = basist::cImageMipSRGBMaskRGB;
						hash_mip_case("imgtc/mip_cr4_srgb_rgba32", tc_rgba64, mp);

						mp.m_srgb_mask = basist::cImageMipSRGBMaskNone;
						hash_mip_case("imgtc/mip_cr4_linear_rgba32", tc_rgba64, mp);
					}
					{
						basist::image_mip_params mp;
						mp.m_fmt = basist::transcoder_texture_format::cTFRGBA32;
						mp.m_filter = basist::image_mip_filter::cBox;
						mp.m_srgb_mask = basist::cImageMipSRGBMaskNone;
						mp.m_fixup = basist::image_mip_fixup::cNormalizeXYZ;
						hash_mip_case("imgtc/mip_norm_xyz_box_rgba32", tc_norm64, mp);

						mp.m_fmt = basist::transcoder_texture_format::cTFBC7_RGBA;
						mp.m_filter = basist::image_mip_filter::cCR4;
						hash_mip_case("imgtc/mip_norm_xyz_cr4_bc7", tc_norm64, mp);
					}
					{
						sha256_ctx ctx;
						ctx.init();
						basist::image_mip_params mp;
						mp.m_filter = basist::image_mip_filter::cBox;
						mp.m_srgb_mask = basist::cImageMipSRGBMaskRGB;
						mp.m_div4_mode = basist::image_mip0_div4_mode::cReplicate;
						uint8_vec b_rgba, b_bc7;
						mp.m_fmt = basist::transcoder_texture_format::cTFRGBA32;
						const bool ok1 = imgtc_mip_chain(tc_61x37, mp, b_rgba);
						mp.m_fmt = basist::transcoder_texture_format::cTFBC7_RGBA;
						const bool ok2 = imgtc_mip_chain(tc_61x37, mp, b_bc7);
						if (ok1 && ok2)
						{
							ctx.update(b_rgba.data(), b_rgba.size());
							ctx.update(b_bc7.data(), b_bc7.size());
							R.record_hash("imgtc/mip_61x37_div4_replicate", ctx.final_digest());
						}
						else
							R.check_assert("imgtc/mip_61x37_div4_replicate", false, "div4 replicate mip chain failed");
					}
					{
						sha256_ctx ctx;
						ctx.init();
						basist::image_mip_params mp;
						mp.m_filter = basist::image_mip_filter::cCR4;
						mp.m_srgb_mask = basist::cImageMipSRGBMaskRGB;
						mp.m_div4_mode = basist::image_mip0_div4_mode::cPointResample;
						uint8_vec b_rgba, b_astc;
						mp.m_fmt = basist::transcoder_texture_format::cTFRGBA32;
						const bool ok1 = imgtc_mip_chain(tc_61x37, mp, b_rgba);
						mp.m_fmt = basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA;
						const bool ok2 = imgtc_mip_chain(tc_61x37, mp, b_astc);
						if (ok1 && ok2)
						{
							ctx.update(b_rgba.data(), b_rgba.size());
							ctx.update(b_astc.data(), b_astc.size());
							R.record_hash("imgtc/mip_61x37_div4_point", ctx.final_digest());
						}
						else
							R.check_assert("imgtc/mip_61x37_div4_point", false, "div4 point resample mip chain failed");
					}
					{
						sha256_ctx ctx;
						ctx.init();
						basist::image_mip_params mp;
						mp.m_y_flip = true;
						mp.m_swizzle[0] = 2; mp.m_swizzle[1] = 1; mp.m_swizzle[2] = 0; mp.m_swizzle[3] = 3;
						mp.m_filter = basist::image_mip_filter::cBox;
						mp.m_srgb_mask = basist::cImageMipSRGBMaskRGB;
						const basist::transcoder_texture_format gpu_fmts[3] =
						{
							basist::transcoder_texture_format::cTFBC7_RGBA,
							basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA,
							basist::transcoder_texture_format::cTFETC2_RGBA
						};
						bool ok = true;
						for (auto fmt : gpu_fmts)
						{
							mp.m_fmt = fmt;
							uint8_vec b;
							if (!imgtc_mip_chain(tc_rgba64, mp, b)) { ok = false; break; }
							ctx.update_u32_le(static_cast<uint32_t>(fmt));
							ctx.update(b.data(), b.size());
						}
						if (ok) R.record_hash("imgtc/mip_rgba64_yflip_swizzle_gpu", ctx.final_digest());
						else R.check_assert("imgtc/mip_rgba64_yflip_swizzle_gpu", false, "mip yflip+swizzle GPU failed");
					}

					// 4B.4: ST vs MT (cDecodeFlagsAllowJobPool) across thread counts on 256x256
					const basist::transcoder_texture_format mt_lvl_fmts[3] =
					{
						basist::transcoder_texture_format::cTFBC7_RGBA,
						basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA,
						basist::transcoder_texture_format::cTFETC2_RGBA
					};
					uint8_vec st_lvl[3];
					bool st_lvl_ok = true;
					{
						sha256_ctx ctx;
						ctx.init();
						for (uint32_t i = 0; i < 3; i++)
						{
							if (!imgtc_level(tc_256, mt_lvl_fmts[i], 0, -1, -1, -1, -1, false, st_lvl[i])) { st_lvl_ok = false; break; }
							ctx.update_u32_le(static_cast<uint32_t>(mt_lvl_fmts[i]));
							ctx.update(st_lvl[i].data(), st_lvl[i].size());
						}
						if (st_lvl_ok) R.record_hash("imgtc/mt256_level_st", ctx.final_digest());
						else R.check_assert("imgtc/mt256_level_st", false, "imgtc 256x256 level ST failed");
					}

					basist::image_mip_params mp_mt0, mp_mt1;
					mp_mt0.m_fmt = basist::transcoder_texture_format::cTFBC7_RGBA;
					mp_mt0.m_filter = basist::image_mip_filter::cBox;
					mp_mt0.m_srgb_mask = basist::cImageMipSRGBMaskRGB;
					mp_mt1.m_fmt = basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA;
					mp_mt1.m_filter = basist::image_mip_filter::cCR4;
					mp_mt1.m_srgb_mask = basist::cImageMipSRGBMaskNone;
					uint8_vec st_mip0, st_mip1;
					const bool st_mip_ok = imgtc_mip_chain(tc_256, mp_mt0, st_mip0) && imgtc_mip_chain(tc_256, mp_mt1, st_mip1);
					if (st_mip_ok)
					{
						sha256_ctx ctx;
						ctx.init();
						ctx.update(st_mip0.data(), st_mip0.size());
						ctx.update(st_mip1.data(), st_mip1.size());
						R.record_hash("imgtc/mt256_mip_st", ctx.final_digest());
					}
					else
						R.check_assert("imgtc/mt256_mip_st", false, "imgtc 256x256 mip ST failed");

					if (!mt_enabled)
					{
						R.record_skipped_invariant("imgtc/mt256_thread_sweep", "single-threaded");
					}
					else if (st_lvl_ok && st_mip_ok)
					{
						bool all_ok = true;
						std::string fdetail;
						for (uint32_t t : sweep_threads)
						{
							job_pool pool(t);
							det_counting_transcoder_job_pool adapter(pool);
							transcoder_job_pool_scope scope(&adapter);

							const bool rt_can_band = (t >= 2u) &&
								(4096ULL > static_cast<uint64_t>(BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS)) &&
								(4096ULL >= static_cast<uint64_t>(BASISU_RT_ENCODE_MIN_THREADED_BLOCKS)) &&
								(((static_cast<uint64_t>(BASISU_RT_ENCODE_MIN_BLOCKS_PER_BAND) + 63ULL) / 64ULL) < 64ULL);
							for (uint32_t i = 0; i < 3; i++)
							{
								adapter.reset();
								uint8_vec cur;
								const bool ok = imgtc_level(tc_256, mt_lvl_fmts[i], basist::cDecodeFlagsAllowJobPool, -1, -1, -1, -1, false, cur);
								if (!ok || !buffers_equal(st_lvl[i], cur) || (rt_can_band && (adapter.get_queued() < 2u)))
								{
									all_ok = false;
									if (fdetail.empty())
										fdetail = string_format("level fmt=%s t=%u ok=%u queued=%llu", basist::basis_get_format_name(mt_lvl_fmts[i]), t, static_cast<uint32_t>(ok), static_cast<unsigned long long>(adapter.get_queued()));
								}
							}
							basist::image_mip_params m0 = mp_mt0, m1 = mp_mt1;
							m0.m_decode_flags = basist::cDecodeFlagsAllowJobPool;
							m1.m_decode_flags = basist::cDecodeFlagsAllowJobPool;
							uint8_vec c0, c1;
							adapter.reset();
							const bool ok0 = imgtc_mip_chain(tc_256, m0, c0);
							const uint64_t q0 = adapter.get_queued();
							adapter.reset();
							const bool ok1 = imgtc_mip_chain(tc_256, m1, c1);
							const uint64_t q1 = adapter.get_queued();
							if (!ok0 || !ok1 || !buffers_equal(st_mip0, c0) || !buffers_equal(st_mip1, c1) || (rt_can_band && ((q0 < 2u) || (q1 < 2u))))
							{
								all_ok = false;
								if (fdetail.empty())
									fdetail = string_format("mip t=%u ok=(%u,%u) queued=(%llu,%llu)", t, static_cast<uint32_t>(ok0), static_cast<uint32_t>(ok1), static_cast<unsigned long long>(q0), static_cast<unsigned long long>(q1));
							}
						}
						R.check_assert("imgtc/mt256_thread_sweep", all_ok, fdetail.empty() ? nullptr : fdetail.c_str());
					}
				}
				else
				{
					R.record_expected_skip("imgtc/mip_box_srgb_rgba32");
					R.record_expected_skip("imgtc/mip_box_linear_rgba32");
					R.record_expected_skip("imgtc/mip_cr4_srgb_rgba32");
					R.record_expected_skip("imgtc/mip_cr4_linear_rgba32");
					R.record_expected_skip("imgtc/mip_norm_xyz_box_rgba32");
					R.record_expected_skip("imgtc/mip_norm_xyz_cr4_bc7");
					R.record_expected_skip("imgtc/mip_61x37_div4_replicate");
					R.record_expected_skip("imgtc/mip_61x37_div4_point");
					R.record_expected_skip("imgtc/mip_rgba64_yflip_swizzle_gpu");
					R.record_expected_skip("imgtc/mt256_level_st");
					R.record_expected_skip("imgtc/mt256_mip_st");
				}
#else
				R.record_expected_skip("imgtc/rgba64_level_default");
				R.record_expected_skip("imgtc/rgba64_level_yflip_swizzle");
				R.record_expected_skip("imgtc/np2_61x37_level");
				R.record_expected_skip("imgtc/png_rgba64_level");
				R.record_expected_skip("imgtc/png_61x37_mip");
				R.record_expected_skip("imgtc/mip_box_srgb_rgba32");
				R.record_expected_skip("imgtc/mip_box_linear_rgba32");
				R.record_expected_skip("imgtc/mip_cr4_srgb_rgba32");
				R.record_expected_skip("imgtc/mip_cr4_linear_rgba32");
				R.record_expected_skip("imgtc/mip_norm_xyz_box_rgba32");
				R.record_expected_skip("imgtc/mip_norm_xyz_cr4_bc7");
				R.record_expected_skip("imgtc/mip_61x37_div4_replicate");
				R.record_expected_skip("imgtc/mip_61x37_div4_point");
				R.record_expected_skip("imgtc/mip_rgba64_yflip_swizzle_gpu");
				R.record_expected_skip("imgtc/mt256_level_st");
				R.record_expected_skip("imgtc/mt256_mip_st");
#endif
			}

			// =====================================================================
			// 4C. basist::hdr_image_transcoder (init_float32 + init_half)
			// =====================================================================
			{
#if BASISD_SUPPORT_HDR_IMAGE_INPUT
				auto hdrimg_mip_chain = [](const basist::hdr_image_transcoder& tc, const basist::hdr_image_mip_params& params, uint8_vec& out_concat, uint8_vec* pLevel0 = nullptr) -> bool
				{
					basist::image_mip_chain_info info;
					if (!tc.get_mip_chain_info(params, info) || (info.m_total_levels == 0))
						return false;
					out_concat.resize(static_cast<size_t>(info.m_total_size_in_bytes));
					memset(out_concat.data(), 0, out_concat.size());
					basist::image_mip_level_dst dsts[basist::cImageMaxMipLevels];
					size_t ofs = 0;
					for (uint32_t k = 0; k < info.m_total_levels; k++)
					{
						dsts[k].m_pData = out_concat.data() + ofs;
						dsts[k].m_size_in_blocks_or_pixels = info.m_levels[k].m_size_in_blocks_or_pixels;
						dsts[k].m_row_pitch_in_blocks_or_pixels = 0;
						ofs += info.m_levels[k].m_size_in_bytes;
					}
					if (!tc.transcode_mip_chain(params, dsts, info.m_total_levels))
						return false;
					if (pLevel0)
					{
						pLevel0->resize(info.m_levels[0].m_size_in_bytes);
						memcpy(pLevel0->data(), out_concat.data(), info.m_levels[0].m_size_in_bytes);
					}
					return true;
				};

				auto hdrimg_level = [](const basist::hdr_image_transcoder& tc, basist::transcoder_texture_format fmt,
					uint32_t flags, basist::image_mip0_div4_mode div4, bool y_flip, uint8_vec& out) -> bool
				{
					const uint32_t sz_bytes = tc.get_image_level_size_in_bytes(fmt, div4);
					const uint32_t unit_b = basist::basis_get_bytes_per_block_or_pixel(fmt);
					if (!sz_bytes || !unit_b || (sz_bytes % unit_b))
						return false;
					out.resize(sz_bytes);
					memset(out.data(), 0, out.size());
					return tc.transcode_image_level(out.data(), sz_bytes / unit_b, fmt, flags, 0, 0, div4, y_flip);
				};

				// Prepare half-float copy of img_hdr64 (3 comps)
				basisu::vector<basist::half_float> hdr64_half(64u * 64u * 3u);
				for (uint32_t y = 0; y < 64u; y++)
				{
					for (uint32_t x = 0; x < 64u; x++)
					{
						const vec4F& p = img_hdr64(x, y);
						const size_t o = (static_cast<size_t>(y) * 64u + x) * 3u;
						hdr64_half[o + 0u] = basist::float_to_half(p[0]);
						hdr64_half[o + 1u] = basist::float_to_half(p[1]);
						hdr64_half[o + 2u] = basist::float_to_half(p[2]);
					}
				}

				basist::hdr_image_transcoder htc_f32_64, htc_half_64, htc_61x37, htc_256x128;
				const bool hinit_ok =
					htc_f32_64.init_float32(reinterpret_cast<const float*>(img_hdr64.get_ptr()), 64u, 64u, 4u, 0u) &&
					htc_half_64.init_half(hdr64_half.data(), 64u, 64u, 3u, 0u) &&
					htc_61x37.init_float32(hdr_61x37.data(), 61u, 37u, 3u, 0u) &&
					htc_256x128.init_float32(hdr_256x128.data(), 256u, 128u, 3u, 0u);
				R.check_assert("hdrimg/init", hinit_ok);

				if (hinit_ok)
				{
					// 4C.1: 64x64 float32 full mip chains: BC6H (def + HQ), ASTC_HDR_4x4 (def + HQ), uncompressed + y_flip
					auto hash_hdr_mip = [&](const char* name, basist::transcoder_texture_format fmt, uint32_t flags, bool check_lvl0)
					{
						basist::hdr_image_mip_params mp;
						mp.m_fmt = fmt;
						mp.m_decode_flags = flags;
						uint8_vec chain, lvl0, single;
						const bool ok_m = hdrimg_mip_chain(htc_f32_64, mp, chain, check_lvl0 ? &lvl0 : nullptr);
						if (ok_m)
							R.record_hash(name, hash_bytes(chain.data(), chain.size()));
						else
							R.check_assert(name, false, "hdr_image_transcoder mip chain failed");
						if (check_lvl0)
						{
							const bool ok_s = hdrimg_level(htc_f32_64, fmt, flags, basist::image_mip0_div4_mode::cNone, false, single);
							R.check_assert((std::string(name) + "_eq_level0").c_str(), ok_m && ok_s && buffers_equal(lvl0, single));
						}
					};

					hash_hdr_mip("hdrimg/hdr64_f32_bc6h_def",     basist::transcoder_texture_format::cTFBC6H,              0, true);
					hash_hdr_mip("hdrimg/hdr64_f32_bc6h_hq",      basist::transcoder_texture_format::cTFBC6H,              basist::cDecodeFlagsHighQuality, false);
					hash_hdr_mip("hdrimg/hdr64_f32_astc4x4_def",  basist::transcoder_texture_format::cTFASTC_HDR_4x4_RGBA, 0, true);
					hash_hdr_mip("hdrimg/hdr64_f32_astc4x4_hq",   basist::transcoder_texture_format::cTFASTC_HDR_4x4_RGBA, basist::cDecodeFlagsHighQuality, false);

					{
						sha256_ctx ctx;
						ctx.init();
						const basist::transcoder_texture_format ufmts[3] =
						{
							basist::transcoder_texture_format::cTFRGBA_HALF,
							basist::transcoder_texture_format::cTFRGB_HALF,
							basist::transcoder_texture_format::cTFRGB_9E5
						};
						bool ok = true;
						for (auto fmt : ufmts)
						{
							basist::hdr_image_mip_params mp;
							mp.m_fmt = fmt;
							mp.m_y_flip = true;
							uint8_vec b;
							if (!hdrimg_mip_chain(htc_f32_64, mp, b)) { ok = false; break; }
							ctx.update_u32_le(static_cast<uint32_t>(fmt));
							ctx.update(b.data(), b.size());
						}
						if (ok) R.record_hash("hdrimg/hdr64_f32_uncomp_yflip_mip", ctx.final_digest());
						else R.check_assert("hdrimg/hdr64_f32_uncomp_yflip_mip", false, "hdr uncompressed mip chain failed");
					}

					// 4C.2: init_half on 64x64
					{
						sha256_ctx ctx;
						ctx.init();
						const basist::transcoder_texture_format fmts[3] =
						{
							basist::transcoder_texture_format::cTFBC6H,
							basist::transcoder_texture_format::cTFASTC_HDR_4x4_RGBA,
							basist::transcoder_texture_format::cTFRGBA_HALF
						};
						bool ok = true;
						for (auto fmt : fmts)
						{
							uint8_vec b;
							if (!hdrimg_level(htc_half_64, fmt, 0, basist::image_mip0_div4_mode::cNone, false, b)) { ok = false; break; }
							ctx.update_u32_le(static_cast<uint32_t>(fmt));
							ctx.update(b.data(), b.size());
						}
						if (ok) R.record_hash("hdrimg/hdr64_half_level", ctx.final_digest());
						else R.check_assert("hdrimg/hdr64_half_level", false, "hdr init_half level failed");
					}

					// 4C.3: Non-div4 61x37 with sanitize edges + y_flip + cReplicate & cPointResample mip chains
					{
						sha256_ctx ctx;
						ctx.init();
						const basist::transcoder_texture_format fmts[3] =
						{
							basist::transcoder_texture_format::cTFBC6H,
							basist::transcoder_texture_format::cTFASTC_HDR_4x4_RGBA,
							basist::transcoder_texture_format::cTFRGBA_HALF
						};
						const basist::image_mip0_div4_mode modes[2] =
						{
							basist::image_mip0_div4_mode::cReplicate,
							basist::image_mip0_div4_mode::cPointResample
						};
						bool ok = true;
						for (auto mode : modes)
						{
							for (auto fmt : fmts)
							{
								basist::hdr_image_mip_params mp;
								mp.m_fmt = fmt;
								mp.m_div4_mode = mode;
								mp.m_y_flip = true;
								uint8_vec b;
								if (!hdrimg_mip_chain(htc_61x37, mp, b)) { ok = false; break; }
								ctx.update_u32_le(static_cast<uint32_t>(mode));
								ctx.update_u32_le(static_cast<uint32_t>(fmt));
								ctx.update(b.data(), b.size());
							}
						}
						if (ok) R.record_hash("hdrimg/np2_61x37_div4_yflip_mip", ctx.final_digest());
						else R.check_assert("hdrimg/np2_61x37_div4_yflip_mip", false, "hdr 61x37 div4+yflip failed");
					}

					// 4C.4: 256x128 (2048 blocks) ST golden + Multi-Thread-Count invariance sweep
					const basist::transcoder_texture_format mt_hdr_fmts[3] =
					{
						basist::transcoder_texture_format::cTFBC6H,
						basist::transcoder_texture_format::cTFASTC_HDR_4x4_RGBA,
						basist::transcoder_texture_format::cTFRGBA_HALF
					};
					uint8_vec st_hdr[3];
					bool st_hdr_ok = true;
					{
						sha256_ctx ctx;
						ctx.init();
						for (uint32_t i = 0; i < 3; i++)
						{
							basist::hdr_image_mip_params mp;
							mp.m_fmt = mt_hdr_fmts[i];
							if (!hdrimg_mip_chain(htc_256x128, mp, st_hdr[i])) { st_hdr_ok = false; break; }
							ctx.update_u32_le(static_cast<uint32_t>(mt_hdr_fmts[i]));
							ctx.update(st_hdr[i].data(), st_hdr[i].size());
						}
						if (st_hdr_ok) R.record_hash("hdrimg/mt256x128_mip_st", ctx.final_digest());
						else R.check_assert("hdrimg/mt256x128_mip_st", false, "hdr 256x128 ST mip chain failed");
					}

					if (!mt_enabled)
					{
						R.record_skipped_invariant("hdrimg/mt256x128_thread_sweep", "single-threaded");
					}
					else if (st_hdr_ok)
					{
						bool all_ok = true;
						std::string fdetail;
						for (uint32_t t : sweep_threads)
						{
							job_pool pool(t);
							det_counting_transcoder_job_pool adapter(pool);
							transcoder_job_pool_scope scope(&adapter);
							const bool hdr_can_band = (t >= 2u) &&
								(2048ULL > static_cast<uint64_t>(BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS)) &&
								(2048ULL >= static_cast<uint64_t>(BASISU_HDR_IMAGE_MIN_THREADED_BLOCKS)) &&
								(((static_cast<uint64_t>(BASISU_HDR_IMAGE_MIN_BLOCKS_PER_BAND) + 63ULL) / 64ULL) < 32ULL);
							for (uint32_t i = 0; i < 3; i++)
							{
								basist::hdr_image_mip_params mp;
								mp.m_fmt = mt_hdr_fmts[i];
								mp.m_decode_flags = basist::cDecodeFlagsAllowJobPool;
								adapter.reset();
								uint8_vec cur;
								const bool ok = hdrimg_mip_chain(htc_256x128, mp, cur);
								const uint64_t q = adapter.get_queued();
								if (!ok || !buffers_equal(st_hdr[i], cur) || (hdr_can_band && (q < 2u)))
								{
									all_ok = false;
									if (fdetail.empty())
										fdetail = string_format("hdr fmt=%s t=%u ok=%u queued=%llu", basist::basis_get_format_name(mt_hdr_fmts[i]), t, static_cast<uint32_t>(ok), static_cast<unsigned long long>(q));
								}
							}
						}
						R.check_assert("hdrimg/mt256x128_thread_sweep", all_ok, fdetail.empty() ? nullptr : fdetail.c_str());
					}
				}
#else
				R.record_expected_skip("hdrimg/hdr64_f32_bc6h_def");
				R.record_expected_skip("hdrimg/hdr64_f32_bc6h_hq");
				R.record_expected_skip("hdrimg/hdr64_f32_astc4x4_def");
				R.record_expected_skip("hdrimg/hdr64_f32_astc4x4_hq");
				R.record_expected_skip("hdrimg/hdr64_f32_uncomp_yflip_mip");
				R.record_expected_skip("hdrimg/hdr64_half_level");
				R.record_expected_skip("hdrimg/np2_61x37_div4_yflip_mip");
				R.record_expected_skip("hdrimg/mt256x128_mip_st");
#endif
			}

			// =====================================================================
			// 4D. fpng2 (checksums, 8-bit/16-bit, palette, extra chunks, SIMD-level
			//     parity 0==1==2==3, striped MT thread-count sweep, lossless round-trip)
			// =====================================================================
			{
#if BASISU_SUPPORT_FPNG
				fpng_simd_level_guard simd_lvl_guard;
				fpng_job_pool_guard null_pool_guard(nullptr);

				const uint32_t initial_simd_lvl = simd_lvl_guard.m_prev;
				const bool sweep_simd_levels = (initial_simd_lvl > 0u);
				const uint32_t max_simd_lvl = sweep_simd_levels ? 3u : 0u;

				auto vec_eq = [](const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) -> bool
				{
					return (a.size() == b.size()) && (a.empty() || (memcmp(a.data(), b.data(), a.size()) == 0));
				};

				// 4D.1: Checksums (fpng_crc32, fpng_adler32, fpng_crc32_combine, fpng_adler32_combine)
				{
					const size_t kBufSize = 73777u; // > 64 KB, odd length
					uint8_vec cbuf(kBufSize);
					basisu::rand rng(0xF902C32Au);
					for (size_t i = 0; i < kBufSize; i++)
					{
						if ((i >= 1024u) && (i < 2048u))
							cbuf[i] = 0u;
						else if ((i >= 2048u) && (i < 3072u))
							cbuf[i] = 255u;
						else if ((i >= 3072u) && (i < 6144u))
							cbuf[i] = static_cast<uint8_t>((i * 13u + 7u) & 255u);
						else
							cbuf[i] = static_cast<uint8_t>(rng.urand32() & 255u);
					}

					static const size_t kOffsets[] = { 0u, 1u, 3u, 7u, 13u, 15u, 31u };
					static const size_t kLengths[] = { 0u, 1u, 2u, 3u, 7u, 15u, 16u, 17u, 31u, 32u, 33u, 63u, 64u, 127u, 255u, 256u, 257u, 511u, 512u, 1024u, 5552u, 5553u, 16384u, 73700u };

					bool csum_parity_ok = true;
					std::string csum_detail;
					det_digest ref_digest;

					for (uint32_t lvl = 0u; lvl <= max_simd_lvl; lvl++)
					{
						if (sweep_simd_levels)
							fpng2::fpng_set_simd_level(lvl);

						sha256_ctx ctx;
						ctx.init();

						// Null pointer edge cases
						const uint32_t null_adler = fpng2::fpng_adler32(nullptr, 0u, fpng2::FPNG_ADLER32_INIT);
						if (null_adler != fpng2::FPNG_ADLER32_INIT)
						{
							csum_parity_ok = false;
							if (csum_detail.empty()) csum_detail = "fpng_adler32(nullptr) != FPNG_ADLER32_INIT";
						}
						ctx.update_u32_le(null_adler);

						for (size_t ofs : kOffsets)
						{
							for (size_t len : kLengths)
							{
								if (ofs + len > kBufSize)
									continue;
								const uint8_t* p = cbuf.data() + ofs;
								const uint32_t c = fpng2::fpng_crc32(p, len, fpng2::FPNG_CRC32_INIT);
								const uint32_t a = fpng2::fpng_adler32(p, len, fpng2::FPNG_ADLER32_INIT);
								const uint32_t mc = static_cast<uint32_t>(buminiz::mz_crc32(0u, p, len));
								const uint32_t ma = static_cast<uint32_t>(buminiz::mz_adler32(1u, p, len));
								if ((c != mc) || (a != ma))
								{
									csum_parity_ok = false;
									if (csum_detail.empty())
										csum_detail = string_format("lvl=%u ofs=%zu len=%zu crc=(%08x vs %08x) adler=(%08x vs %08x)", lvl, ofs, len, c, mc, a, ma);
								}
								ctx.update_u32_le(c);
								ctx.update_u32_le(a);
							}
						}

						// Chained incremental + combine checks on full buffer
						const uint32_t full_crc = fpng2::fpng_crc32(cbuf.data(), kBufSize, fpng2::FPNG_CRC32_INIT);
						const uint32_t full_adler = fpng2::fpng_adler32(cbuf.data(), kBufSize, fpng2::FPNG_ADLER32_INIT);
						static const size_t kSplits[] = { 0u, 1u, 17u, 255u, 256u, 5553u, 32768u, 73776u, 73777u };
						for (size_t sp : kSplits)
						{
							const size_t len2 = kBufSize - sp;
							const uint32_t c1 = fpng2::fpng_crc32(cbuf.data(), sp, fpng2::FPNG_CRC32_INIT);
							const uint32_t c2 = fpng2::fpng_crc32(cbuf.data() + sp, len2, fpng2::FPNG_CRC32_INIT);
							const uint32_t cc = fpng2::fpng_crc32_combine(c1, c2, static_cast<uint64_t>(len2));
							const uint32_t cchain = fpng2::fpng_crc32(cbuf.data() + sp, len2, c1);

							const uint32_t a1 = fpng2::fpng_adler32(cbuf.data(), sp, fpng2::FPNG_ADLER32_INIT);
							const uint32_t a2 = fpng2::fpng_adler32(cbuf.data() + sp, len2, fpng2::FPNG_ADLER32_INIT);
							const uint32_t ac = fpng2::fpng_adler32_combine(a1, a2, static_cast<uint64_t>(len2));
							const uint32_t achain = fpng2::fpng_adler32(cbuf.data() + sp, len2, a1);

							if ((cc != full_crc) || (cchain != full_crc) || (ac != full_adler) || (achain != full_adler))
							{
								csum_parity_ok = false;
								if (csum_detail.empty())
									csum_detail = string_format("combine/chain mismatch at lvl=%u split=%zu", lvl, sp);
							}
							ctx.update_u32_le(cc);
							ctx.update_u32_le(ac);
						}

						const det_digest d = ctx.final_digest();
						if (lvl == 0u)
							ref_digest = d;
						else if (d != ref_digest)
						{
							csum_parity_ok = false;
							if (csum_detail.empty())
								csum_detail = string_format("checksum digest mismatch at SIMD lvl=%u vs lvl=0", lvl);
						}
					}
					if (sweep_simd_levels)
						fpng2::fpng_set_simd_level(initial_simd_lvl);

					R.record_hash("fpng2/checksums_crc32_adler32", ref_digest);
					R.check_assert("fpng2/checksums_simd_and_combine_parity", csum_parity_ok,
						csum_detail.empty() ? nullptr : csum_detail.c_str());
				}

				// 4D.2: 8-bit encoding (1, 2, 3, 4 chans) on non-div4 61x37 across default / SLOWER / FORCE_UNCOMPRESSED
				{
					const uint32_t W = img_rt_61x37.get_width();
					const uint32_t H = img_rt_61x37.get_height();
					const size_t npix = static_cast<size_t>(W) * H;
					uint8_vec src8[4];
					src8[0].resize(npix * 1u);
					src8[1].resize(npix * 2u);
					src8[2].resize(npix * 3u);
					src8[3].resize(npix * 4u);
					for (uint32_t y = 0u; y < H; y++)
					{
						for (uint32_t x = 0u; x < W; x++)
						{
							const size_t idx = static_cast<size_t>(y) * W + x;
							const color_rgba& p = img_rt_61x37(x, y);
							const uint8_t luma = static_cast<uint8_t>((static_cast<uint32_t>(p.r) * 77u + static_cast<uint32_t>(p.g) * 150u + static_cast<uint32_t>(p.b) * 29u) >> 8);
							src8[0][idx] = luma;
							src8[1][idx * 2u + 0u] = luma;
							src8[1][idx * 2u + 1u] = p.a;
							src8[2][idx * 3u + 0u] = p.r;
							src8[2][idx * 3u + 1u] = p.g;
							src8[2][idx * 3u + 2u] = p.b;
							src8[3][idx * 4u + 0u] = p.r;
							src8[3][idx * 4u + 1u] = p.g;
							src8[3][idx * 4u + 2u] = p.b;
							src8[3][idx * 4u + 3u] = p.a;
						}
					}

					static const uint8_t kColorTypes[4] = { 0u, 4u, 2u, 6u };
					const struct { const char* name; uint32_t flags; } enc8_modes[3] =
					{
						{ "fpng2/enc8_61x37_default_ch1234", 0u },
						{ "fpng2/enc8_61x37_slower_ch1234",  fpng2::FPNG_ENCODE_SLOWER },
						{ "fpng2/enc8_61x37_uncomp_ch1234",  fpng2::FPNG_FORCE_UNCOMPRESSED }
					};

					bool simd_ok = true;
					std::string simd_detail;
					bool rt_ok = true;
					std::string rt_detail;

					for (const auto& m : enc8_modes)
					{
						sha256_ctx ctx;
						ctx.init();
						bool mode_ok = true;

						for (uint32_t ch = 1u; ch <= 4u; ch++)
						{
							std::vector<uint8_t> png_ref;
							for (uint32_t lvl = 0u; lvl <= max_simd_lvl; lvl++)
							{
								if (sweep_simd_levels)
									fpng2::fpng_set_simd_level(lvl);
								std::vector<uint8_t> cur;
								const bool ok = fpng2::fpng_encode_image_to_memory(src8[ch - 1u].data(), W, H, ch, cur, m.flags);
								if (!ok || cur.empty())
								{
									mode_ok = false;
									if (simd_detail.empty())
										simd_detail = string_format("enc8 failed mode=%s ch=%u lvl=%u", m.name, ch, lvl);
									break;
								}
								if (lvl == 0u)
									png_ref.swap(cur);
								else if (!vec_eq(png_ref, cur))
								{
									simd_ok = false;
									if (simd_detail.empty())
										simd_detail = string_format("enc8 SIMD mismatch mode=%s ch=%u lvl=%u vs lvl=0", m.name, ch, lvl);
								}
							}
							if (!mode_ok)
								break;

							if (!verify_png_structure_and_crcs(png_ref.data(), png_ref.size(), W, H, 8u, kColorTypes[ch - 1u]))
							{
								rt_ok = false;
								if (rt_detail.empty())
									rt_detail = string_format("enc8 PNG structure/CRC failed mode=%s ch=%u", m.name, ch);
							}
							uint8_vec dec_rgba;
							const uint8_vec exp_rgba = expand_8bit_to_rgba32(src8[ch - 1u].data(), W, H, ch);
							if (!decode_png_to_rgba32(png_ref.data(), png_ref.size(), W, H, dec_rgba) || !buffers_equal(dec_rgba, exp_rgba))
							{
								rt_ok = false;
								if (rt_detail.empty())
									rt_detail = string_format("enc8 lossless round-trip mismatch mode=%s ch=%u", m.name, ch);
							}

							ctx.update_u32_le(ch);
							ctx.update_u64_le(static_cast<uint64_t>(png_ref.size()));
							ctx.update(png_ref.data(), png_ref.size());
						}

						if (mode_ok)
							R.record_hash(m.name, ctx.final_digest());
						else
							R.check_assert(m.name, false, simd_detail.empty() ? "fpng2 8-bit encode failed" : simd_detail.c_str());
					}
					if (sweep_simd_levels)
						fpng2::fpng_set_simd_level(initial_simd_lvl);

					if (sweep_simd_levels)
						R.check_assert("fpng2/enc8_simd_parity", simd_ok, simd_detail.empty() ? nullptr : simd_detail.c_str());
					R.check_assert("fpng2/enc8_lossless_roundtrip", rt_ok, rt_detail.empty() ? nullptr : rt_detail.c_str());
				}

				// 4D.3: 16-bit encoding (1, 2, 3, 4 chans) on non-div4 61x37 across default / SLOWER / FORCE_UNCOMPRESSED
				{
					const uint32_t W = 61u, H = 37u;
					const size_t npix = static_cast<size_t>(W) * H;
					basisu::vector<uint16_t> src16[4];
					src16[0].resize(npix * 1u);
					src16[1].resize(npix * 2u);
					src16[2].resize(npix * 3u);
					src16[3].resize(npix * 4u);
					basisu::rand rng(0xF9160037u);
					for (uint32_t y = 0u; y < H; y++)
					{
						for (uint32_t x = 0u; x < W; x++)
						{
							const size_t idx = static_cast<size_t>(y) * W + x;
							const uint16_t r = ((x < 8u) && (y < 6u)) ? 0u : (((x >= 53u) && (y >= 31u)) ? 65535u : static_cast<uint16_t>((x * 1021u + y * 1597u + (rng.urand32() & 255u)) & 65535u));
							const uint16_t g = static_cast<uint16_t>((y * 1733u + (x ^ y) * 257u + (rng.urand32() & 127u)) & 65535u);
							const uint16_t b = static_cast<uint16_t>(((x * 7u + y * 11u) * 193u + (rng.urand32() & 63u)) & 65535u);
							const uint16_t a = (y < 12u) ? 65535u : static_cast<uint16_t>((x * 911u + y * 571u) & 65535u);
							src16[0][idx] = r;
							src16[1][idx * 2u + 0u] = r;
							src16[1][idx * 2u + 1u] = a;
							src16[2][idx * 3u + 0u] = r;
							src16[2][idx * 3u + 1u] = g;
							src16[2][idx * 3u + 2u] = b;
							src16[3][idx * 4u + 0u] = r;
							src16[3][idx * 4u + 1u] = g;
							src16[3][idx * 4u + 2u] = b;
							src16[3][idx * 4u + 3u] = a;
						}
					}

					static const uint8_t kColorTypes[4] = { 0u, 4u, 2u, 6u };
					const struct { const char* name; uint32_t flags; } enc16_modes[3] =
					{
						{ "fpng2/enc16_61x37_default_ch1234", 0u },
						{ "fpng2/enc16_61x37_slower_ch1234",  fpng2::FPNG_ENCODE_SLOWER },
						{ "fpng2/enc16_61x37_uncomp_ch1234",  fpng2::FPNG_FORCE_UNCOMPRESSED }
					};

					bool simd_ok = true;
					std::string simd_detail;
					bool crc_ok = true;
					std::string crc_detail;

					for (const auto& m : enc16_modes)
					{
						sha256_ctx ctx;
						ctx.init();
						bool mode_ok = true;

						for (uint32_t ch = 1u; ch <= 4u; ch++)
						{
							std::vector<uint8_t> png_ref;
							for (uint32_t lvl = 0u; lvl <= max_simd_lvl; lvl++)
							{
								if (sweep_simd_levels)
									fpng2::fpng_set_simd_level(lvl);
								std::vector<uint8_t> cur;
								const bool ok = fpng2::fpng_encode_image_to_memory16(src16[ch - 1u].data(), W, H, ch, cur, m.flags);
								if (!ok || cur.empty())
								{
									mode_ok = false;
									if (simd_detail.empty())
										simd_detail = string_format("enc16 failed mode=%s ch=%u lvl=%u", m.name, ch, lvl);
									break;
								}
								if (lvl == 0u)
									png_ref.swap(cur);
								else if (!vec_eq(png_ref, cur))
								{
									simd_ok = false;
									if (simd_detail.empty())
										simd_detail = string_format("enc16 SIMD mismatch mode=%s ch=%u lvl=%u vs lvl=0", m.name, ch, lvl);
								}
							}
							if (!mode_ok)
								break;

							if (!verify_png_structure_and_crcs(png_ref.data(), png_ref.size(), W, H, 16u, kColorTypes[ch - 1u]))
							{
								crc_ok = false;
								if (crc_detail.empty())
									crc_detail = string_format("enc16 PNG structure/CRC failed mode=%s ch=%u", m.name, ch);
							}

							ctx.update_u32_le(ch);
							ctx.update_u64_le(static_cast<uint64_t>(png_ref.size()));
							ctx.update(png_ref.data(), png_ref.size());
						}

						if (mode_ok)
							R.record_hash(m.name, ctx.final_digest());
						else
							R.check_assert(m.name, false, simd_detail.empty() ? "fpng2 16-bit encode failed" : simd_detail.c_str());
					}
					if (sweep_simd_levels)
						fpng2::fpng_set_simd_level(initial_simd_lvl);

					if (sweep_simd_levels)
						R.check_assert("fpng2/enc16_simd_parity", simd_ok, simd_detail.empty() ? nullptr : simd_detail.c_str());
					R.check_assert("fpng2/enc16_png_structure_crc", crc_ok, crc_detail.empty() ? nullptr : crc_detail.c_str());

					// 4D.4: Palettized RGB (PLTE) & RGBA (PLTE + tRNS) + extra chunks (AFTER_IHDR, BEFORE_IDAT, AFTER_IDAT)
					{
						static const uint8_t kSrgbData[1] = { 0u };
						static const uint8_t kPhysData[9] = { 0x00u, 0x00u, 0x0Bu, 0x13u, 0x00u, 0x00u, 0x0Bu, 0x13u, 0x01u };
						static const char kTextData[] = "Software\0BasisU_DetTest";
						fpng2::fpng_png_chunk chunks[3];
						memcpy(chunks[0].m_type, "sRGB", 4u); chunks[0].m_pData = kSrgbData; chunks[0].m_size = 1u; chunks[0].m_location = fpng2::FPNG_CHUNK_AFTER_IHDR;
						memcpy(chunks[1].m_type, "pHYs", 4u); chunks[1].m_pData = kPhysData; chunks[1].m_size = 9u; chunks[1].m_location = fpng2::FPNG_CHUNK_BEFORE_IDAT;
						memcpy(chunks[2].m_type, "tEXt", 4u); chunks[2].m_pData = kTextData; chunks[2].m_size = static_cast<uint32_t>(sizeof(kTextData) - 1u); chunks[2].m_location = fpng2::FPNG_CHUNK_AFTER_IDAT;

						const uint32_t pal_rgb_sz = 173u;
						const uint32_t pal_rgba_sz = 211u;
						uint8_vec pal_rgb(pal_rgb_sz * 3u);
						uint8_vec pal_rgba(pal_rgba_sz * 4u);
						basisu::rand prng(0xF9A1E773u);
						for (uint32_t i = 0u; i < pal_rgb_sz; i++)
						{
							pal_rgb[i * 3u + 0u] = static_cast<uint8_t>((i * 5u + (prng.urand32() & 15u)) & 255u);
							pal_rgb[i * 3u + 1u] = static_cast<uint8_t>((i * 11u + 37u) & 255u);
							pal_rgb[i * 3u + 2u] = static_cast<uint8_t>((255u - i) & 255u);
						}
						for (uint32_t i = 0u; i < pal_rgba_sz; i++)
						{
							pal_rgba[i * 4u + 0u] = static_cast<uint8_t>((i * 7u + 13u) & 255u);
							pal_rgba[i * 4u + 1u] = static_cast<uint8_t>((i * 3u + (prng.urand32() & 31u)) & 255u);
							pal_rgba[i * 4u + 2u] = static_cast<uint8_t>((i * 17u + 91u) & 255u);
							pal_rgba[i * 4u + 3u] = (i == 0u) ? 0u : ((i >= 180u) ? 255u : static_cast<uint8_t>((i * 9u + 23u) & 255u));
						}

						uint8_vec idx_rgb(npix), idx_rgba(npix);
						uint8_vec exp_pal_rgb(npix * 4u), exp_pal_rgba(npix * 4u);
						for (uint32_t y = 0u; y < H; y++)
						{
							for (uint32_t x = 0u; x < W; x++)
							{
								const size_t i = static_cast<size_t>(y) * W + x;
								const uint8_t ir = static_cast<uint8_t>(((x * 3u + y * 5u + (prng.urand32() & 3u)) % pal_rgb_sz));
								const uint8_t ia = static_cast<uint8_t>(((x * 5u + y * 7u + (prng.urand32() & 7u)) % pal_rgba_sz));
								idx_rgb[i] = ir;
								idx_rgba[i] = ia;
								exp_pal_rgb[i * 4u + 0u] = pal_rgb[ir * 3u + 0u];
								exp_pal_rgb[i * 4u + 1u] = pal_rgb[ir * 3u + 1u];
								exp_pal_rgb[i * 4u + 2u] = pal_rgb[ir * 3u + 2u];
								exp_pal_rgb[i * 4u + 3u] = 255u;
								exp_pal_rgba[i * 4u + 0u] = pal_rgba[ia * 4u + 0u];
								exp_pal_rgba[i * 4u + 1u] = pal_rgba[ia * 4u + 1u];
								exp_pal_rgba[i * 4u + 2u] = pal_rgba[ia * 4u + 2u];
								exp_pal_rgba[i * 4u + 3u] = pal_rgba[ia * 4u + 3u];
							}
						}

						bool pal_simd_ok = true;
						std::string pal_simd_detail;
						bool pal_rt_ok = true;
						std::string pal_rt_detail;

						auto run_ex_case = [&](const char* case_name, const void* pPixels, uint32_t num_chans, uint32_t bit_depth,
							const fpng2::fpng_encode_params& ep, uint8_t exp_ct,
							const char* const* exp_chunks, size_t num_exp_chunks,
							const uint8_vec* pExp_rgba)
						{
							std::vector<uint8_t> png_ref;
							bool ok_all = true;
							for (uint32_t lvl = 0u; lvl <= max_simd_lvl; lvl++)
							{
								if (sweep_simd_levels)
									fpng2::fpng_set_simd_level(lvl);
								std::vector<uint8_t> cur;
								if (!fpng2::fpng_encode_image_to_memory_ex(pPixels, W, H, num_chans, bit_depth, cur, ep) || cur.empty())
								{
									ok_all = false;
									if (pal_simd_detail.empty())
										pal_simd_detail = string_format("encode_ex failed on %s lvl=%u", case_name, lvl);
									break;
								}
								if (lvl == 0u)
									png_ref.swap(cur);
								else if (!vec_eq(png_ref, cur))
								{
									pal_simd_ok = false;
									if (pal_simd_detail.empty())
										pal_simd_detail = string_format("encode_ex SIMD mismatch on %s lvl=%u vs lvl=0", case_name, lvl);
								}
							}
							if (ok_all)
								R.record_hash(case_name, hash_bytes(png_ref.data(), png_ref.size()));
							else
								R.check_assert(case_name, false, pal_simd_detail.empty() ? "encode_ex failed" : pal_simd_detail.c_str());

							if (ok_all)
							{
								if (!verify_png_structure_and_crcs(png_ref.data(), png_ref.size(), W, H, static_cast<uint8_t>(bit_depth), exp_ct, exp_chunks, num_exp_chunks))
								{
									pal_rt_ok = false;
									if (pal_rt_detail.empty())
										pal_rt_detail = string_format("PNG chunk order/CRC failed on %s", case_name);
								}
								if (pExp_rgba)
								{
									uint8_vec dec_rgba;
									if (!decode_png_to_rgba32(png_ref.data(), png_ref.size(), W, H, dec_rgba) || !buffers_equal(dec_rgba, *pExp_rgba))
									{
										pal_rt_ok = false;
										if (pal_rt_detail.empty())
											pal_rt_detail = string_format("palette lossless round-trip mismatch on %s", case_name);
									}
								}
							}
						};

						fpng2::fpng_encode_params ep_rgb;
						ep_rgb.m_pChunks = chunks;
						ep_rgb.m_num_chunks = 3u;
						ep_rgb.m_pPalette = pal_rgb.data();
						ep_rgb.m_palette_size = pal_rgb_sz;
						ep_rgb.m_palette_chans = 3u;
						static const char* const kPalRgbOrder[] = { "IHDR", "sRGB", "PLTE", "pHYs", "IDAT", "tEXt", "IEND" };
						run_ex_case("fpng2/palette_rgb_extra_chunks", idx_rgb.data(), 1u, 8u, ep_rgb, 3u, kPalRgbOrder, std::size(kPalRgbOrder), &exp_pal_rgb);

						fpng2::fpng_encode_params ep_rgba;
						ep_rgba.m_pChunks = chunks;
						ep_rgba.m_num_chunks = 3u;
						ep_rgba.m_pPalette = pal_rgba.data();
						ep_rgba.m_palette_size = pal_rgba_sz;
						ep_rgba.m_palette_chans = 4u;
						static const char* const kPalRgbaOrder[] = { "IHDR", "sRGB", "PLTE", "tRNS", "pHYs", "IDAT", "tEXt", "IEND" };
						run_ex_case("fpng2/palette_rgba_extra_chunks", idx_rgba.data(), 1u, 8u, ep_rgba, 3u, kPalRgbaOrder, std::size(kPalRgbaOrder), &exp_pal_rgba);

						fpng2::fpng_encode_params ep_16;
						ep_16.m_flags = fpng2::FPNG_ENCODE_SLOWER;
						ep_16.m_pChunks = chunks;
						ep_16.m_num_chunks = 3u;
						static const char* const k16Order[] = { "IHDR", "sRGB", "pHYs", "IDAT", "tEXt", "IEND" };
						run_ex_case("fpng2/enc16_extra_chunks", src16[3].data(), 4u, 16u, ep_16, 6u, k16Order, std::size(k16Order), nullptr);

						if (sweep_simd_levels)
						{
							fpng2::fpng_set_simd_level(initial_simd_lvl);
							R.check_assert("fpng2/palette_chunks_simd_parity", pal_simd_ok, pal_simd_detail.empty() ? nullptr : pal_simd_detail.c_str());
						}
						R.check_assert("fpng2/palette_chunks_roundtrip_and_crc", pal_rt_ok, pal_rt_detail.empty() ? nullptr : pal_rt_detail.c_str());
					}
				}

				// 4D.5: Striped MT Sweep (FPNG_ENCODE_ALLOW_JOB_POOL & FPNG_ENCODE_INDEPENDENT_STRIPES)
				// 8-bit 512x256 RGBA (524 KB -> 3 stripes) + 16-bit 320x288 RGB (553 KB -> 3 stripes)
				{
					const uint32_t W8 = 512u, H8 = 256u;
					uint8_vec big8(static_cast<size_t>(W8) * H8 * 4u);
					basisu::rand rng8(0xF9085122u);
					for (uint32_t y = 0u; y < H8; y++)
					{
						for (uint32_t x = 0u; x < W8; x++)
						{
							const color_rgba& s = img_rt_256x256(x & 255u, y);
							const uint32_t half = (x >= 256u) ? 1u : 0u;
							const size_t o = (static_cast<size_t>(y) * W8 + x) * 4u;
							big8[o + 0u] = static_cast<uint8_t>((static_cast<uint32_t>(s.r) + half * 43u + (y >> 2) + (rng8.urand32() & 3u)) & 255u);
							big8[o + 1u] = static_cast<uint8_t>((static_cast<uint32_t>(s.g) + half * 71u + (x >> 3) + (rng8.urand32() & 3u)) & 255u);
							big8[o + 2u] = static_cast<uint8_t>((static_cast<uint32_t>(s.b) + ((x ^ y) >> 2)) & 255u);
							big8[o + 3u] = (half && (y < 64u)) ? 255u : static_cast<uint8_t>((static_cast<uint32_t>(s.a) + half * 19u) & 255u);
						}
					}

					const uint32_t W16 = 320u, H16 = 288u;
					basisu::vector<uint16_t> big16(static_cast<size_t>(W16) * H16 * 3u);
					basisu::rand rng16(0xF9163202u);
					for (uint32_t y = 0u; y < H16; y++)
					{
						for (uint32_t x = 0u; x < W16; x++)
						{
							const size_t o = (static_cast<size_t>(y) * W16 + x) * 3u;
							big16[o + 0u] = static_cast<uint16_t>((x * 203u + y * 227u + (rng16.urand32() & 63u)) & 65535u);
							big16[o + 1u] = static_cast<uint16_t>(((x ^ y) * 197u + y * 131u + (rng16.urand32() & 31u)) & 65535u);
							big16[o + 2u] = static_cast<uint16_t>((x * 113u + (H16 - 1u - y) * 211u + (rng16.urand32() & 127u)) & 65535u);
						}
					}

					const uint32_t kFlagSingle = 0u;
					const uint32_t kFlagStriped = fpng2::FPNG_ENCODE_ALLOW_JOB_POOL;
					const uint32_t kFlagIndep = fpng2::FPNG_ENCODE_ALLOW_JOB_POOL | fpng2::FPNG_ENCODE_INDEPENDENT_STRIPES;
					const uint32_t kFlagSlowerStriped = fpng2::FPNG_ENCODE_SLOWER | fpng2::FPNG_ENCODE_ALLOW_JOB_POOL;
					const uint32_t kFlags[4] = { kFlagSingle, kFlagStriped, kFlagIndep, kFlagSlowerStriped };

					std::vector<uint8_t> ref8[4];
					std::vector<uint8_t> ref16[4];
					bool enc_ok8 = true, enc_ok16 = true;
					bool simd_ok = true;
					std::string simd_detail;

					for (uint32_t mi = 0u; mi < 4u; mi++)
					{
						for (uint32_t lvl = 0u; lvl <= max_simd_lvl; lvl++)
						{
							if (sweep_simd_levels)
								fpng2::fpng_set_simd_level(lvl);
							std::vector<uint8_t> cur8, cur16;
							const bool ok8 = fpng2::fpng_encode_image_to_memory(big8.data(), W8, H8, 4u, cur8, kFlags[mi]);
							const bool ok16 = fpng2::fpng_encode_image_to_memory16(big16.data(), W16, H16, 3u, cur16, kFlags[mi]);
							if (!ok8 || cur8.empty()) { enc_ok8 = false; break; }
							if (!ok16 || cur16.empty()) { enc_ok16 = false; break; }
							if (lvl == 0u)
							{
								ref8[mi].swap(cur8);
								ref16[mi].swap(cur16);
							}
							else
							{
								if (!vec_eq(ref8[mi], cur8) || !vec_eq(ref16[mi], cur16))
								{
									simd_ok = false;
									if (simd_detail.empty())
										simd_detail = string_format("striped SIMD mismatch mode=%u lvl=%u vs lvl=0", mi, lvl);
								}
							}
						}
					}
					if (sweep_simd_levels)
						fpng2::fpng_set_simd_level(initial_simd_lvl);

					if (enc_ok8)
					{
						R.record_hash("fpng2/striped8_512x256_default", hash_bytes(ref8[1].data(), ref8[1].size()));
						R.record_hash("fpng2/striped8_512x256_indep",   hash_bytes(ref8[2].data(), ref8[2].size()));
						R.record_hash("fpng2/striped8_512x256_slower",  hash_bytes(ref8[3].data(), ref8[3].size()));
					}
					else
					{
						R.check_assert("fpng2/striped8_512x256_default", false, "striped 8-bit encode failed");
						R.check_assert("fpng2/striped8_512x256_indep",   false, "striped 8-bit encode failed");
						R.check_assert("fpng2/striped8_512x256_slower",  false, "striped 8-bit encode failed");
					}
					if (enc_ok16)
					{
						sha256_ctx ctx16;
						ctx16.init();
						for (uint32_t mi = 1u; mi < 4u; mi++)
						{
							ctx16.update_u32_le(kFlags[mi]);
							ctx16.update_u64_le(static_cast<uint64_t>(ref16[mi].size()));
							ctx16.update(ref16[mi].data(), ref16[mi].size());
						}
						R.record_hash("fpng2/striped16_320x288_all", ctx16.final_digest());
					}
					else
					{
						R.check_assert("fpng2/striped16_320x288_all", false, "striped 16-bit encode failed");
					}

					// Assert striped != single-stream AND independent-stripes != striped (both 8-bit and 16-bit)
#if !FPNG_TRAIN_HUFFMAN_TABLES
					R.check_assert("fpng2/striped_distinct_modes",
						enc_ok8 && enc_ok16 &&
						!vec_eq(ref8[1], ref8[0]) && !vec_eq(ref8[2], ref8[1]) &&
						!vec_eq(ref16[1], ref16[0]) && !vec_eq(ref16[2], ref16[1]));
#endif
					if (sweep_simd_levels)
						R.check_assert("fpng2/striped_simd_parity", enc_ok8 && enc_ok16 && simd_ok,
							simd_detail.empty() ? nullptr : simd_detail.c_str());

					// Lossless pixel-exact round-trip for 8-bit striped variants + PNG structure/CRC for both 8-bit and 16-bit
					{
						bool rt_crc_ok = enc_ok8 && enc_ok16;
						std::string rt_crc_detail;
						for (uint32_t mi = 1u; (mi < 4u) && rt_crc_ok; mi++)
						{
							if (!verify_png_structure_and_crcs(ref8[mi].data(), ref8[mi].size(), W8, H8, 8u, 6u))
							{
								rt_crc_ok = false;
								rt_crc_detail = string_format("8-bit striped PNG CRC/structure failed mode=%u", mi);
								break;
							}
							uint8_vec dec8;
							if (!decode_png_to_rgba32(ref8[mi].data(), ref8[mi].size(), W8, H8, dec8) || !buffers_equal(dec8, big8))
							{
								rt_crc_ok = false;
								rt_crc_detail = string_format("8-bit striped lossless round-trip mismatch mode=%u", mi);
								break;
							}
							if (!verify_png_structure_and_crcs(ref16[mi].data(), ref16[mi].size(), W16, H16, 16u, 2u))
							{
								rt_crc_ok = false;
								rt_crc_detail = string_format("16-bit striped PNG CRC/structure failed mode=%u", mi);
								break;
							}
						}
						R.check_assert("fpng2/striped_lossless_roundtrip_and_crc", rt_crc_ok,
							rt_crc_detail.empty() ? nullptr : rt_crc_detail.c_str());
					}

					// Striped MT thread-count sweep: {1, 2, 3, 4, 8, ..., max_threads}
					if (!mt_enabled)
					{
						R.record_skipped_invariant("fpng2/striped_mt_thread_sweep", "single-threaded");
					}
					else if (enc_ok8 && enc_ok16)
					{
						bool all_mt_ok = true;
						std::string fdetail;
						for (uint32_t t : sweep_threads)
						{
							job_pool pool(t);
							det_counting_fpng_job_pool adapter(pool);
							fpng_job_pool_guard pool_scope(&adapter);
#if !FPNG_TRAIN_HUFFMAN_TABLES
							const bool expect_queued = (t >= 2u);
#else
							const bool expect_queued = false;
#endif
							// 8-bit: ALLOW_JOB_POOL, ALLOW_JOB_POOL | INDEPENDENT_STRIPES, SLOWER | ALLOW_JOB_POOL
							for (uint32_t mi = 1u; mi < 4u; mi++)
							{
								adapter.reset();
								std::vector<uint8_t> cur;
								const bool ok = fpng2::fpng_encode_image_to_memory(big8.data(), W8, H8, 4u, cur, kFlags[mi]);
								const uint64_t q = adapter.get_queued();
								if (!ok || !vec_eq(ref8[mi], cur) || (expect_queued && (q < 2u)))
								{
									all_mt_ok = false;
									if (fdetail.empty())
										fdetail = string_format("fpng2 8-bit MT mismatch mode=%u t=%u ok=%u eq=%u queued=%llu",
											mi, t, static_cast<uint32_t>(ok), static_cast<uint32_t>(vec_eq(ref8[mi], cur)), static_cast<unsigned long long>(q));
								}
							}
							// 16-bit: ALLOW_JOB_POOL, ALLOW_JOB_POOL | INDEPENDENT_STRIPES
							for (uint32_t mi = 1u; mi < 3u; mi++)
							{
								adapter.reset();
								std::vector<uint8_t> cur;
								const bool ok = fpng2::fpng_encode_image_to_memory16(big16.data(), W16, H16, 3u, cur, kFlags[mi]);
								const uint64_t q = adapter.get_queued();
								if (!ok || !vec_eq(ref16[mi], cur) || (expect_queued && (q < 2u)))
								{
									all_mt_ok = false;
									if (fdetail.empty())
										fdetail = string_format("fpng2 16-bit MT mismatch mode=%u t=%u ok=%u eq=%u queued=%llu",
											mi, t, static_cast<uint32_t>(ok), static_cast<uint32_t>(vec_eq(ref16[mi], cur)), static_cast<unsigned long long>(q));
								}
							}
						}
						R.check_assert("fpng2/striped_mt_thread_sweep", all_mt_ok,
							fdetail.empty() ? nullptr : fdetail.c_str());
					}
				}
#else
				R.record_expected_skip("fpng2/checksums_crc32_adler32");
				R.record_expected_skip("fpng2/enc8_61x37_default_ch1234");
				R.record_expected_skip("fpng2/enc8_61x37_slower_ch1234");
				R.record_expected_skip("fpng2/enc8_61x37_uncomp_ch1234");
				R.record_expected_skip("fpng2/enc16_61x37_default_ch1234");
				R.record_expected_skip("fpng2/enc16_61x37_slower_ch1234");
				R.record_expected_skip("fpng2/enc16_61x37_uncomp_ch1234");
				R.record_expected_skip("fpng2/palette_rgb_extra_chunks");
				R.record_expected_skip("fpng2/palette_rgba_extra_chunks");
				R.record_expected_skip("fpng2/enc16_extra_chunks");
				R.record_expected_skip("fpng2/striped8_512x256_default");
				R.record_expected_skip("fpng2/striped8_512x256_indep");
				R.record_expected_skip("fpng2/striped8_512x256_slower");
				R.record_expected_skip("fpng2/striped16_320x288_all");
#endif
			}
		}

		// -----------------------------------------------------------------------------
		// Verify canonical full-feature build before allowing -test_determinism_regen
		// -----------------------------------------------------------------------------
		bool check_regen_canonical_features()
		{
			if (!astc_ldr::is_xuastc_ldr_rdo_supported() || !BASISD_SUPPORT_ASTC_HIGHER_OPAQUE_QUALITY || !BASISD_SUPPORT_KTX2_ZSTD ||
				!BASISD_SUPPORT_FULL_ETC2_ENCODER || !BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC ||
				!BASISD_SUPPORT_UASTC || !BASISD_SUPPORT_XUASTC || !BASISD_SUPPORT_UASTC_HDR || !BASISD_SUPPORT_BC7_MODE5 ||
				!BASISD_SUPPORT_IMAGE_INPUT || !BASISD_SUPPORT_HDR_IMAGE_INPUT || !BASISU_SUPPORT_FPNG)
			{
				error_printf("-test_determinism_regen REFUSED: partial-feature build (XUASTC LRDO=%s, ASTC_HIGHER_OPAQUE_QUALITY=%d, KTX2_ZSTD=%d, FULL_ETC2=%d, ASTC_HDR_4X4_RT=%d, UASTC=%d, XUASTC=%d, UASTC_HDR=%d, BC7_MODE5=%d, IMAGE_INPUT=%d, HDR_IMAGE_INPUT=%d, FPNG=%d) cannot generate the canonical golden table.\n",
					astc_ldr::is_xuastc_ldr_rdo_supported() ? "ON" : "OFF",
					static_cast<int>(BASISD_SUPPORT_ASTC_HIGHER_OPAQUE_QUALITY),
					static_cast<int>(BASISD_SUPPORT_KTX2_ZSTD),
					static_cast<int>(BASISD_SUPPORT_FULL_ETC2_ENCODER),
					static_cast<int>(BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC),
					static_cast<int>(BASISD_SUPPORT_UASTC),
					static_cast<int>(BASISD_SUPPORT_XUASTC),
					static_cast<int>(BASISD_SUPPORT_UASTC_HDR),
					static_cast<int>(BASISD_SUPPORT_BC7_MODE5),
					static_cast<int>(BASISD_SUPPORT_IMAGE_INPUT),
					static_cast<int>(BASISD_SUPPORT_HDR_IMAGE_INPUT),
					static_cast<int>(BASISU_SUPPORT_FPNG));
				return false;
			}
#if BASISD_SUPPORT_IMAGE_INPUT
			if (!basist::is_image_input_supported(basist::image_format::cPNG))
			{
				error_printf("-test_determinism_regen REFUSED: Wuffs PNG decoder (BASISD_SUPPORT_IMAGE_DECODER_WUFFS) is disabled.\n");
				return false;
			}
#endif

			const basist::transcoder_texture_format req_etc1s_fmts[] =
			{
				basist::transcoder_texture_format::cTFETC1_RGB,
				basist::transcoder_texture_format::cTFETC2_RGB,
				basist::transcoder_texture_format::cTFETC2_RGBA,
				basist::transcoder_texture_format::cTFETC2_EAC_R11,
				basist::transcoder_texture_format::cTFETC2_EAC_RG11,
				basist::transcoder_texture_format::cTFBC1_RGB,
				basist::transcoder_texture_format::cTFBC3_RGBA,
				basist::transcoder_texture_format::cTFBC4_R,
				basist::transcoder_texture_format::cTFBC5_RG,
				basist::transcoder_texture_format::cTFBC7_RGBA,
				basist::transcoder_texture_format::cTFPVRTC1_4_RGB,
				basist::transcoder_texture_format::cTFPVRTC1_4_RGBA,
				basist::transcoder_texture_format::cTFPVRTC2_4_RGB,
				basist::transcoder_texture_format::cTFPVRTC2_4_RGBA,
				basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA,
				basist::transcoder_texture_format::cTFATC_RGB,
				basist::transcoder_texture_format::cTFATC_RGBA,
				basist::transcoder_texture_format::cTFFXT1_RGB,
				basist::transcoder_texture_format::cTFRGBA32,
				basist::transcoder_texture_format::cTFRGB565,
				basist::transcoder_texture_format::cTFBGR565,
				basist::transcoder_texture_format::cTFRGBA4444
			};
			for (auto fmt : req_etc1s_fmts)
			{
				if (!basist::basis_is_format_supported(fmt, basist::basis_tex_format::cETC1S))
				{
					error_printf("-test_determinism_regen REFUSED: canonical LDR transcoder format %s is compiled out.\n",
						basist::basis_get_format_name(fmt));
					return false;
				}
			}

			const struct { basist::transcoder_texture_format tf; basist::basis_tex_format bf; const char* desc; } req_pairs[] =
			{
				{ basist::transcoder_texture_format::cTFBC7_RGBA,          basist::basis_tex_format::cUASTC_LDR_4x4,              "UASTC_LDR_4x4 -> BC7" },
				{ basist::transcoder_texture_format::cTFBC7_RGBA,          basist::basis_tex_format::cXUBC7,                      "XUBC7 -> BC7" },
				{ basist::transcoder_texture_format::cTFASTC_LDR_6x6_RGBA, basist::basis_tex_format::cXUASTC_LDR_6x6,             "XUASTC_LDR_6x6 -> ASTC_6x6" },
				{ basist::transcoder_texture_format::cTFBC6H,              basist::basis_tex_format::cUASTC_HDR_4x4,              "UASTC_HDR_4x4 -> BC6H" },
				{ basist::transcoder_texture_format::cTFASTC_HDR_4x4_RGBA, basist::basis_tex_format::cUASTC_HDR_4x4,              "UASTC_HDR_4x4 -> ASTC_HDR_4x4" },
				{ basist::transcoder_texture_format::cTFRGB_HALF,          basist::basis_tex_format::cUASTC_HDR_4x4,              "UASTC_HDR_4x4 -> RGB_HALF" },
				{ basist::transcoder_texture_format::cTFRGBA_HALF,         basist::basis_tex_format::cUASTC_HDR_4x4,              "UASTC_HDR_4x4 -> RGBA_HALF" },
				{ basist::transcoder_texture_format::cTFRGB_9E5,           basist::basis_tex_format::cUASTC_HDR_4x4,              "UASTC_HDR_4x4 -> RGB_9E5" },
				{ basist::transcoder_texture_format::cTFASTC_HDR_6x6_RGBA, basist::basis_tex_format::cASTC_HDR_6x6,               "ASTC_HDR_6x6 -> ASTC_HDR_6x6" },
				{ basist::transcoder_texture_format::cTFBC6H,              basist::basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE, "UASTC_HDR_6x6i -> BC6H" },
				{ basist::transcoder_texture_format::cTFASTC_HDR_6x6_RGBA, basist::basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE, "UASTC_HDR_6x6i -> ASTC_HDR_6x6" }
			};
			for (const auto& rp : req_pairs)
			{
				if (!basist::basis_is_format_supported(rp.tf, rp.bf))
				{
					error_printf("-test_determinism_regen REFUSED: canonical transcoder path %s is compiled out.\n", rp.desc);
					return false;
				}
			}

			return true;
		}

		// -----------------------------------------------------------------------------
		// Write basisu_determinism_goldens.inl atomically
		// -----------------------------------------------------------------------------
		bool write_goldens_inl(const char* pOut_path, bool simd_active, const basisu::vector<det_result_row>& rows)
		{
			std::unordered_map<std::string, det_existing_row> existing;
			parse_existing_goldens_file(pOut_path, existing);

			if (!simd_active)
			{
				uint32_t missing_simd_count = 0;
				for (const auto& r : rows)
				{
					auto it = existing.find(r.m_name);
					if (it == existing.end() || (it->second.m_simd.m_sha256.size() != 64) || !it->second.m_has_simd_adler32)
						missing_simd_count++;
				}
				if (missing_simd_count > 0)
				{
					error_printf("-test_determinism_regen FAILED: %u of %u cases have no prior SIMD digest in \"%s\"!\n"
						"  Run SIMD regen first (`basisu -test_determinism_regen %s`), then re-run with `-no_simd`.\n",
						missing_simd_count, static_cast<uint32_t>(rows.size()), pOut_path, pOut_path);
					return false;
				}
				if (existing.size() != rows.size())
				{
					error_printf("-test_determinism_regen FAILED: row count mismatch during -no_simd pass (existing file has %u rows, current run produced %u rows)!\n"
						"  Re-run SIMD regen first (`basisu -test_determinism_regen %s`) so both passes have identical case sets.\n",
						static_cast<uint32_t>(existing.size()), static_cast<uint32_t>(rows.size()), pOut_path);
					return false;
				}
			}

			const std::string temp_path = std::string(pOut_path) + ".tmp";
			FILE* pFile = fopen_safe(temp_path.c_str(), "wb");
			if (!pFile)
			{
				error_printf("-test_determinism_regen: failed creating \"%s\"\n", temp_path.c_str());
				return false;
			}

			fprintf(pFile, "// basisu_determinism_goldens.inl\n");
			fprintf(pFile, "//\n");
			fprintf(pFile, "// AUTO-GENERATED by basisu -test_determinism_regen.\n");
			fprintf(pFile, "// Do NOT edit by hand. To regenerate after an intentional codec/transcoder change:\n");
			fprintf(pFile, "//   1) basisu -test_determinism_regen basisu_determinism_goldens.inl\n");
			fprintf(pFile, "//   2) basisu -no_simd -test_determinism_regen basisu_determinism_goldens.inl\n");
			fprintf(pFile, "//\n");
			fprintf(pFile, "// Columns: { case_name, simd_sha256, simd_adler32, scalar_sha256_or_nullptr, scalar_adler32 }\n");
			fprintf(pFile, "// When scalar_sha256 is nullptr (and scalar_adler32 is 0u), Scalar (-no_simd) MUST match SIMD bit-for-bit.\n");
			fprintf(pFile, "//\n");
			fprintf(pFile, "static const det_golden_entry g_det_goldens[] =\n{\n");

			uint32_t scalar_diff_count = 0;
			uint32_t preserved_scalar_count = 0;

			for (const auto& r : rows)
			{
				if (simd_active)
				{
					auto it = existing.find(r.m_name);
					if ((it != existing.end()) &&
					    it->second.m_has_simd_adler32 &&
					    (it->second.m_simd == r.m_digest) &&
					    it->second.m_has_scalar &&
					    it->second.m_has_scalar_adler32 &&
					    (it->second.m_scalar != r.m_digest))
					{
						preserved_scalar_count++;
						fprintf(pFile, "\t{ \"%s\", \"%s\", 0x%08xu, \"%s\", 0x%08xu },\n",
							r.m_name.c_str(),
							r.m_digest.m_sha256.c_str(), r.m_digest.m_adler32,
							it->second.m_scalar.m_sha256.c_str(), it->second.m_scalar.m_adler32);
					}
					else
					{
						fprintf(pFile, "\t{ \"%s\", \"%s\", 0x%08xu, nullptr, 0u },\n",
							r.m_name.c_str(),
							r.m_digest.m_sha256.c_str(), r.m_digest.m_adler32);
					}
				}
				else
				{
					const auto& ex = existing.at(r.m_name);
					if (ex.m_simd == r.m_digest)
					{
						fprintf(pFile, "\t{ \"%s\", \"%s\", 0x%08xu, nullptr, 0u },\n",
							r.m_name.c_str(),
							ex.m_simd.m_sha256.c_str(), ex.m_simd.m_adler32);
					}
					else
					{
						scalar_diff_count++;
						fprintf(pFile, "\t{ \"%s\", \"%s\", 0x%08xu, \"%s\", 0x%08xu },\n",
							r.m_name.c_str(),
							ex.m_simd.m_sha256.c_str(), ex.m_simd.m_adler32,
							r.m_digest.m_sha256.c_str(), r.m_digest.m_adler32);
					}
				}
			}

			fprintf(pFile, "};\n");

			const bool write_err = (ferror(pFile) != 0);
			const bool close_err = (fclose(pFile) != 0);
			if (write_err || close_err)
			{
				error_printf("-test_determinism_regen: failed writing \"%s\"\n", temp_path.c_str());
				remove(temp_path.c_str());
				return false;
			}

			std::error_code ec;
			std::filesystem::rename(temp_path, pOut_path, ec);
			if (ec)
			{
				error_printf("-test_determinism_regen: failed renaming \"%s\" -> \"%s\" (%s)\n",
					temp_path.c_str(), pOut_path, ec.message().c_str());
				remove(temp_path.c_str());
				return false;
			}

			printf("-test_determinism_regen: wrote %u %s golden hashes to \"%s\"",
				static_cast<uint32_t>(rows.size()),
				simd_active ? "SIMD" : "Scalar",
				pOut_path);
			if (!simd_active)
				printf(" (%u scalar-differs-from-SIMD, %u identical)", scalar_diff_count, static_cast<uint32_t>(rows.size()) - scalar_diff_count);
			else if (preserved_scalar_count > 0)
				printf(" (%u unchanged rows preserved existing scalar hashes)", preserved_scalar_count);
			printf("\n");
			if (simd_active)
				printf("  Next step: run `basisu -no_simd -test_determinism_regen %s` to record any documented Scalar-vs-SIMD diffs.\n", pOut_path);
			return true;
		}
	} // anonymous namespace

	bool basisu_run_determinism_test(const char* pRegen_inl_path, bool verbose, uint32_t num_threads)
	{
		interval_timer total_tm;
		total_tm.start();

		if (!verify_hash_self_test())
			return false;

		if (pRegen_inl_path != nullptr)
		{
			if (!check_regen_canonical_features())
				return false;
		}

		const astcg::simd_isa astcg_isa = astcg::resolve_simd_isa(astcg::cSimdISAAuto);
		const bool simd_active = (astcg_isa != astcg::cSimdISAScalarEmu) && (astcg_isa != astcg::cSimdISAScalar1x);
		if (num_threads == 0)
		{
			num_threads = std::thread::hardware_concurrency();
			if (num_threads < 1) num_threads = 1;
		}

		printf("\n============================================================\n");
		printf("Basis Universal Built-In Determinism Self-Test (%s)\n",
			pRegen_inl_path ? "REGEN MODE" : "VERIFY MODE");
		printf("  Active SIMD: %s (astcg: %s, Transcoder: %s, bc7e: %s, metrics: %s, resampler: %s)\n",
			simd_active ? "ON" : "OFF (Scalar)",
			astcg::get_simd_isa_name(astcg_isa),
			basist::basisu_transcoder_get_simd_kind(),
			bc7e_scalar::bc7e_simd_backend_name(bc7e_scalar::bc7e_get_active_simd_backend()),
			basisu_metrics_engine_tag(),
			fast_resampler_get_simd_enabled() ? "SIMD" : "Scalar");
		printf("  Threads: %u, XUASTC LRDO: %s\n",
			num_threads,
			astc_ldr::is_xuastc_ldr_rdo_supported() ? "ON" : "OFF");
		printf("  Digests: SHA-256 + Adler-32 (mz_adler32)\n");
		printf("============================================================\n");
		fflush(stdout);

		det_runner R;
		R.m_regen = (pRegen_inl_path != nullptr);
		R.m_simd_active = simd_active;
		R.m_verbose = verbose;
		if (!R.m_regen)
			R.init_golden_map();

		job_pool jp(num_threads);

		// Generate all 4 realistic, compressible procedural images (zero external files!)
		const image img_rgb64 = make_img_rgb64();
		const image img_rgba64 = make_img_rgba64();
		const image img_np2_rgba = make_img_np2_rgba();
		const imagef img_hdr64 = make_img_hdr64();

		// Section 1: Init, FP env, inputs, primitives
		if (R.m_verbose)
		{
			printf("\n--- [1/4] Init & Primitives ---\n");
			fflush(stdout);
		}
		interval_timer sec_tm;
		sec_tm.start();
		run_primitives_section(R, jp, img_rgb64, img_rgba64, img_np2_rgba, img_hdr64);
		const double sec1_secs = sec_tm.get_elapsed_secs();
		printf("  [1/4] Init & Primitives:   %3u passed, %u failed (%.2f s)\n", R.m_passed, R.m_failed, sec1_secs);
		fflush(stdout);

		// Section 2: All encoder formats
		if (R.m_verbose)
		{
			printf("\n--- [2/4] Compressor Matrix ---\n");
			fflush(stdout);
		}
		const uint32_t p1 = R.m_passed, f1 = R.m_failed;
		sec_tm.start();
		det_encoded_artifacts art;
		run_encoder_section(R, jp, img_rgb64, img_rgba64, img_np2_rgba, img_hdr64, art);
		const double sec2_secs = sec_tm.get_elapsed_secs();
		printf("  [2/4] Compressor Matrix:   %3u passed, %u failed (%.2f s)\n", R.m_passed - p1, R.m_failed - f1, sec2_secs);
		fflush(stdout);

		// Section 3: Transcoder format sweep across all mip levels + cDecodeFlags*
		if (R.m_verbose)
		{
			printf("\n--- [3/4] Transcoder & Flags ---\n");
			fflush(stdout);
		}
		const uint32_t p2 = R.m_passed, f2 = R.m_failed;
		sec_tm.start();
		run_transcoder_section(R, jp, img_rgba64, img_np2_rgba, art);
		const double sec3_secs = sec_tm.get_elapsed_secs();
		printf("  [3/4] Transcoder & Flags:  %3u passed, %u failed (%.2f s)\n", R.m_passed - p2, R.m_failed - f2, sec3_secs);
		fflush(stdout);

		// Section 4: RT Encode, Image, HDR Image Transcoders & fpng2
		if (R.m_verbose)
		{
			printf("\n--- [4/4] RT Encode, Image, HDR Image & fpng2 ---\n");
			fflush(stdout);
		}
		const uint32_t p3 = R.m_passed, f3 = R.m_failed;
		sec_tm.start();
		run_rt_and_image_section(R, jp, img_rgba64, img_hdr64);
		const double sec4_secs = sec_tm.get_elapsed_secs();
		printf("  [4/4] RT/Image/HDR/fpng2:  %3u passed, %u failed (%.2f s)\n", R.m_passed - p3, R.m_failed - f3, sec4_secs);
		fflush(stdout);

		const double total_secs = total_tm.get_elapsed_secs();

		if (R.m_regen)
		{
			if (R.m_failed > 0 || R.m_skipped > 0)
			{
				error_printf("\n-test_determinism_regen FAILED: %u failures, %u skipped — golden table NOT written! (Regen requires a full-feature, multithreaded canonical run with 0 failures and 0 skips.)\n",
					R.m_failed, R.m_skipped);
				return false;
			}
			const bool wrote = write_goldens_inl(pRegen_inl_path, simd_active, R.m_recorded);
			printf("Total time: %.2f secs (%u hashed cases, %u invariants)\n",
				total_secs, static_cast<uint32_t>(R.m_recorded.size()), R.m_assert_checks);
			return wrote;
		}

		// Verify every entry in basisu_determinism_goldens.inl was either exercised or explicitly expected-skipped.
		uint32_t unexercised_goldens = 0;
		for (size_t i = 0; i < std::size(g_det_goldens); i++)
		{
			const char* pName = g_det_goldens[i].m_pName;
			if (!pName || !g_det_goldens[i].m_pSimd_sha256)
				continue;
			if ((R.m_recorded_names.find(pName) == R.m_recorded_names.end()) &&
			    (R.m_expected_skipped_names.find(pName) == R.m_expected_skipped_names.end()))
			{
				unexercised_goldens++;
				R.m_failed++;
				error_printf("  [FAIL] %s: golden entry in basisu_determinism_goldens.inl was never exercised!\n", pName);
			}
		}

		printf("------------------------------------------------------------\n");
		printf("-test_determinism %s: %u passed (%u SHA-256 + %u invariants), %u failed",
			(R.m_failed == 0) ? "PASSED" : "FAILED",
			R.m_passed,
			static_cast<uint32_t>(R.m_recorded.size()),
			R.m_assert_checks,
			R.m_failed);
		if (unexercised_goldens > 0)
			printf(" (%u unexercised)", unexercised_goldens);
		if (R.m_skipped > 0)
			printf(", %u skipped", R.m_skipped);
		printf(" (%.2f secs)\n", total_secs);
		printf("============================================================\n");
		fflush(stdout);

		return (R.m_failed == 0);
	}
} // namespace basisu
