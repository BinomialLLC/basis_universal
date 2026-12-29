// File: at_etc1sdef.cpp - basisu_api_test group "etc1sdef": ETC1S's default codebook size settings in basis_compressor_params. With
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

// m_quality_level -1 and neither m_etc1s_max_endpoint_clusters nor m_etc1s_max_selector_clusters set (all three are the construction
// defaults), ETC1S uses quality level BASISU_DEFAULT_QUALITY (128), the basisu command line tool's default; one cluster count alone, or one
// outside [1,BASISU_MAX_*_CLUSTERS], is a caller error. Cases:
// - etc1sdef/defaults: untouched params (ETC1S by default) encode, byte-identical (KTX2 and .basis) to m_quality_level = 128, and the status
//   line says quality 128.
// - etc1sdef/set_format_mode: set_format_mode(cETC1S) alone (the JS BasisEncoder's setFormatMode(0)), the same output.
// - etc1sdef/set_format_mode_and_quality_effort: (cETC1S, -1, -1, true), the same output; (cETC1S, 50, -1, true) maps to 128, the same output.
// - etc1sdef/clusters: both cluster counts set (quality -1) still control the codebooks directly: 64/64 succeeds and differs from the default.
// - etc1sdef/hdr_input: HDR source images with one cluster count set: not ETC1S (UASTC HDR 4x4), so no error.
// - etc1sdef/bad_clusters (Release only: Debug asserts, a caller error): only one cluster count set, or one above its maximum, with quality -1:
//   init() fails and the error names m_quality_level and the cluster count members.
#include "api_test.h"
#include "at_stdout_capture.h"
#include <functional>
#include <string>

using namespace basist;

namespace at
{
	struct etc1sdef_result
	{
		bool m_init_ok = false;
		basisu::basis_compressor::error_code m_ec = basisu::basis_compressor::cECFailedInitializing;
		bytes m_basis, m_ktx2;
		std::string m_out, m_err;
	};

	static basisu::image etc1sdef_image()
	{
		basisu::image img(64, 48);
		for (uint32_t y = 0; y < 48; y++)
			for (uint32_t x = 0; x < 64; x++)
				img(x, y).set((int)(x * 7 + y) & 255, (int)(y * 5) & 255, (int)((x ^ y) * 9) & 255, 255);
		return img;
	}

	// Encodes etc1sdef_image() (or an HDR gradient) as KTX2 + .basis with the params left at their defaults apart from setup().
	static etc1sdef_result etc1sdef_encode(const std::function<void(basisu::basis_compressor_params&)>& setup, bool hdr = false, bool status = false)
	{
		etc1sdef_result r;
		basisu::job_pool jpool(2);
		basisu::basis_compressor_params params;
		if (hdr)
		{
			basisu::imagef img(32, 32);
			for (uint32_t y = 0; y < 32; y++)
				for (uint32_t x = 0; x < 32; x++)
					img(x, y).set(0.01f + 4.0f * (float)x / 31.0f, 0.5f + 0.25f * (float)y / 31.0f, 0.25f, 1.0f);
			params.m_source_images_hdr.push_back(img);
		}
		else
			params.m_source_images.push_back(etc1sdef_image());
		params.m_status_output = status;
		params.m_create_ktx2_file = true;
		params.m_multithreading = true;
		params.m_pJob_pool = &jpool;
		setup(params);

		basisu::basis_compressor comp;
		stdout_capture cap_err(stderr);
		stdout_capture cap;
		r.m_init_ok = comp.init(params);
		if (r.m_init_ok)
		{
			r.m_ec = comp.process();
			if (r.m_ec == basisu::basis_compressor::cECSuccess)
			{
				r.m_basis = comp.get_output_basis_file();
				r.m_ktx2 = comp.get_output_ktx2_file();
			}
		}
		r.m_out = cap.finish();
		r.m_err = cap_err.finish();
		return r;
	}

	static bool etc1sdef_ok(const etc1sdef_result& r, const char* pWhat)
	{
		if ((r.m_ec != basisu::basis_compressor::cECSuccess) || (!r.m_ktx2.size()) || (!r.m_basis.size()))
		{
			case_fail("%s: init %s, error %u (expected success), stderr \"%s\"", pWhat, r.m_init_ok ? "ok" : "failed", (uint32_t)r.m_ec, r.m_err.c_str());
			return false;
		}
		return true;
	}

	static void etc1sdef_expect_same(const etc1sdef_result& r, const etc1sdef_result& ref, const char* pWhat)
	{
		if (!etc1sdef_ok(r, pWhat))
			return;
		if ((r.m_ktx2 != ref.m_ktx2) || (r.m_basis != ref.m_basis))
			case_fail("%s: output differs from the m_quality_level 128 encode (KTX2 %zu vs %zu bytes, .basis %zu vs %zu bytes)", pWhat,
				(size_t)r.m_ktx2.size(), (size_t)ref.m_ktx2.size(), (size_t)r.m_basis.size(), (size_t)ref.m_basis.size());
	}

	void check_etc1s_defaults()
	{
		if (!group_enabled("etc1sdef"))
			return;

		// The reference: an explicit quality level 128 (what the basisu tool's default sets).
		etc1sdef_result ref;
		if (!g_opts.m_list)
			ref = etc1sdef_encode([](basisu::basis_compressor_params& p) { p.m_quality_level = basisu::BASISU_DEFAULT_QUALITY; }, false, true);
		const bool ref_ok = (ref.m_ec == basisu::basis_compressor::cECSuccess) && ref.m_ktx2.size() && ref.m_basis.size();
		if ((!ref_ok) && (!g_opts.m_list))
			setup_fail("etc1sdef: the m_quality_level 128 reference encode failed (error %u)", (uint32_t)ref.m_ec);

		const char* const pStatus = "Mode: ETC1S Quality (0-255): 128, Comp Level (Effort, 0-6): 2\n";

		// ---- etc1sdef/defaults
		if (case_begin("etc1sdef/defaults"))
		{
			const etc1sdef_result r = etc1sdef_encode([](basisu::basis_compressor_params&) {}, false, true);
			if (ref_ok)
				etc1sdef_expect_same(r, ref, "untouched params");
			if (r.m_out.find(pStatus) == std::string::npos)
				case_fail("the status output has no \"%s\" line: \"%s\"", pStatus, r.m_out.c_str());
			if (ref.m_out != r.m_out)
				case_fail("the status output differs from the quality 128 encode's: \"%s\" vs \"%s\"", r.m_out.c_str(), ref.m_out.c_str());
			case_end();
		}

		// ---- etc1sdef/set_format_mode
		if (case_begin("etc1sdef/set_format_mode"))
		{
			const etc1sdef_result r = etc1sdef_encode([](basisu::basis_compressor_params& p) { p.set_format_mode(basis_tex_format::cETC1S); });
			if (ref_ok)
				etc1sdef_expect_same(r, ref, "set_format_mode(cETC1S)");
			case_end();
		}

		// ---- etc1sdef/set_format_mode_and_quality_effort
		if (case_begin("etc1sdef/set_format_mode_and_quality_effort"))
		{
			const etc1sdef_result r = etc1sdef_encode([](basisu::basis_compressor_params& p) { p.set_format_mode_and_quality_effort(basis_tex_format::cETC1S, -1, -1, true); });
			if (ref_ok)
				etc1sdef_expect_same(r, ref, "set_format_mode_and_quality_effort(cETC1S, -1, -1, true)");

			// Unified quality 50 maps to ETC1S quality round(0.5 * 255) = 128.
			const etc1sdef_result r50 = etc1sdef_encode([](basisu::basis_compressor_params& p) { p.set_format_mode_and_quality_effort(basis_tex_format::cETC1S, 50, -1, true); });
			if (ref_ok)
				etc1sdef_expect_same(r50, ref, "set_format_mode_and_quality_effort(cETC1S, 50, -1, true)");
			case_end();
		}

		// ---- etc1sdef/clusters: explicit codebook sizes are still used directly
		if (case_begin("etc1sdef/clusters"))
		{
			const etc1sdef_result r = etc1sdef_encode([](basisu::basis_compressor_params& p) { p.m_etc1s_max_endpoint_clusters = 64; p.m_etc1s_max_selector_clusters = 64; });
			if (etc1sdef_ok(r, "64/64 clusters") && ref_ok && (r.m_ktx2 == ref.m_ktx2))
				case_fail("64/64 clusters: the same output as quality 128 (the cluster counts were ignored)");
			const etc1sdef_result r2 = etc1sdef_encode([](basisu::basis_compressor_params& p) { p.m_etc1s_max_endpoint_clusters = 64; p.m_etc1s_max_selector_clusters = 64; });
			if (etc1sdef_ok(r2, "64/64 clusters (again)") && (r2.m_ktx2 != r.m_ktx2))
				case_fail("64/64 clusters: two encodes differ");
			case_end();
		}

		// ---- etc1sdef/hdr_input: not ETC1S, so the ETC1S cluster settings aren't checked
		if (case_begin("etc1sdef/hdr_input"))
		{
			const etc1sdef_result r = etc1sdef_encode([](basisu::basis_compressor_params& p) { p.m_etc1s_max_endpoint_clusters = 64; }, true);
			etc1sdef_ok(r, "HDR images with one cluster count set");
			case_end();
		}

#ifdef NDEBUG
		// ---- etc1sdef/bad_clusters (Release only: Debug asserts, a caller error)
		if (case_begin("etc1sdef/bad_clusters"))
		{
			struct bad { const char* m_pName; uint32_t m_endpoints, m_selectors; const char* m_pMsg; };
			static const bad s_bad[] = {
				{ "endpoints only", 64, 0, "needs both m_etc1s_max_endpoint_clusters and m_etc1s_max_selector_clusters set (got 64 and 0)" },
				{ "selectors only", 0, 64, "needs both m_etc1s_max_endpoint_clusters and m_etc1s_max_selector_clusters set (got 0 and 64)" },
				{ "endpoints too many", basisu::BASISU_MAX_ENDPOINT_CLUSTERS + 1, 64, "m_etc1s_max_endpoint_clusters (16129) must be [1,16128]" },
				{ "selectors too many", 64, basisu::BASISU_MAX_SELECTOR_CLUSTERS + 1, "m_etc1s_max_selector_clusters (16129) must be [1,16128]" },
			};
			for (const bad& b : s_bad)
			{
				const uint32_t e = b.m_endpoints, s = b.m_selectors;
				const etc1sdef_result r = etc1sdef_encode([e, s](basisu::basis_compressor_params& p) { p.m_etc1s_max_endpoint_clusters = e; p.m_etc1s_max_selector_clusters = s; });
				if (r.m_init_ok)
					case_fail("%s: init() succeeded (process error %u)", b.m_pName, (uint32_t)r.m_ec);
				if ((r.m_err.find(b.m_pMsg) == std::string::npos) || (r.m_err.find("m_quality_level -1") == std::string::npos))
					case_fail("%s: stderr \"%s\" lacks \"%s\" / \"m_quality_level -1\"", b.m_pName, r.m_err.c_str(), b.m_pMsg);

				// The same counts with a quality level set: the counts are unused (too many still fails in the frontend, as before).
				if ((e <= basisu::BASISU_MAX_ENDPOINT_CLUSTERS) && (s <= basisu::BASISU_MAX_SELECTOR_CLUSTERS))
				{
					const etc1sdef_result q = etc1sdef_encode([e, s](basisu::basis_compressor_params& p) { p.m_etc1s_max_endpoint_clusters = e; p.m_etc1s_max_selector_clusters = s; p.m_quality_level = basisu::BASISU_DEFAULT_QUALITY; });
					if (ref_ok)
						etc1sdef_expect_same(q, ref, b.m_pName);
				}
			}
			case_end();
		}
#endif
	}
} // namespace at
