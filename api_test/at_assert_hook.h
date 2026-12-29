// File: at_assert_hook.h - basisu_api_test: included first by the test's own builds of the transcoder and the transcoder C API
// (at_transcoder.cpp, at_capi.cpp), before transcoder/basisu.h defines the default asserts. Debug builds only (Release: the defaults,
// which are compiled out):
// - BASIST_ASSERT_CALLER_ERROR() records its file, line and function (thread safe) and returns, so the call continues into its failure
//   return. A misuse case requires its expected records (the first one's file and function; see expect_caller_error()), every other case none.
// - A failed BASIST_ASSERT(x) (an internal invariant, not safe to continue past) prints the expression, file, line and case, and aborts.
#pragma once

namespace at
{
	void caller_error(const char* pFile, int line, const char* pFunc);
	[[noreturn]] void assert_failed(const char* pExpr, const char* pFile, int line);
}

#ifndef NDEBUG
#define BASIST_ASSERT_CALLER_ERROR() ::at::caller_error(__FILE__, __LINE__, __func__)
#define BASIST_ASSERT(x) ((x) ? (void)0 : ::at::assert_failed(#x, __FILE__, __LINE__))
#endif
