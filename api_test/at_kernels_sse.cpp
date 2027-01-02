// File: at_kernels_sse.cpp - basisu_api_test's own copy of encoder/basisu_kernels_sse.cpp with leaf-kernel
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

// SIMD dispatch verification counters (replaces basisu_encoder's object at link time, zero overhead in production).
#include <atomic>
#include <stdint.h>

namespace at
{
	static constexpr uint32_t cCppspmdSimdKernelCount = 7u;
	static std::atomic<uint64_t> g_cppspmd_simd_calls[cCppspmdSimdKernelCount];

	uint64_t encoder_internal_cppspmd_simd_calls(uint32_t kernel_id)
	{
		return (kernel_id < cCppspmdSimdKernelCount) ? g_cppspmd_simd_calls[kernel_id].load(std::memory_order_relaxed) : 0u;
	}

	void encoder_internal_reset_cppspmd_simd_calls()
	{
		for (uint32_t i = 0; i < cCppspmdSimdKernelCount; i++)
			g_cppspmd_simd_calls[i].store(0u, std::memory_order_relaxed);
	}
}

#define BASISU_CPPSPMD_SIMD_DISPATCH_HOOK(kernel_id) (::at::g_cppspmd_simd_calls[(uint32_t)(kernel_id)].fetch_add(1u, std::memory_order_relaxed))

#include "../encoder/basisu_kernels_sse.cpp"
