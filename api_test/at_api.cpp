// File: at_api.cpp - basisu_api_test: one input opened through each API that reads its container, behind one transcode() call.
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

// .basis: basisu_transcoder. KTX2: ktx2_transcoder (default state and an explicit ktx2_transcoder_state) and the C API (state 0 and a
// bt_ktx2_create_transcode_state() handle). DDS: dds_transcoder and the C API (bt_dds_open()).
#include "api_test.h"

using namespace basist;

namespace at
{
	const char* api_name(api a)
	{
		switch (a)
		{
		case api::cBasis: return "basis";
		case api::cKTX2: return "ktx2";
		case api::cKTX2State: return "ktx2_state";
		case api::cCAPI: return "capi";
		case api::cCAPIState: return "capi_state";
		case api::cDDS: return "dds";
		case api::cDDSCAPI: return "dds_capi";
		}
		return "?";
	}

	opened::opened(const input& in) : m_in(in)
	{
		const void* pData = in.m_data.data();
		const uint32_t size = in.m_data.size_u32();

		if (in.m_kind == container::cBasis)
		{
			m_apis = { api::cBasis };
			if ((!m_basis.validate_header(pData, size)) || (!m_basis.start_transcoding(pData, size)))
				return;
			// A cubemap's images are its faces (6 per layer); a video's images are its frames.
			m_faces = (m_basis.get_texture_type(pData, size) == cBASISTexTypeCubemapArray) ? 6 : 1;
			m_layers = m_basis.get_total_images(pData, size) / m_faces;
			m_levels = m_basis.get_total_image_levels(pData, size, 0);
		}
		else if (in.m_kind == container::cKTX2)
		{
			m_apis = { api::cKTX2, api::cKTX2State, api::cCAPI, api::cCAPIState };
			if ((!m_ktx2.init(pData, size)) || (!m_ktx2.start_transcoding()))
				return;
			m_capi = bt_ktx2_open(capi_ptr(pData), size);
			if ((!m_capi) || (!bt_ktx2_start_transcoding(m_capi)))
				return;
			m_capi_state = bt_ktx2_create_transcode_state();
			m_levels = m_ktx2.get_levels();
			m_layers = basisu::maximum<uint32_t>(m_ktx2.get_layers(), 1);
			m_faces = m_ktx2.get_faces();
		}
		else
		{
			m_apis = { api::cDDS, api::cDDSCAPI };
			if ((!m_dds.init(pData, size)) || (!m_dds.start_transcoding()))
				return;
			m_dds_capi = bt_dds_open(capi_ptr(pData), size);
			if (!m_dds_capi)
				return;
			// The C API must report what dds_transcoder does.
			if ((bt_dds_get_width(m_dds_capi) != m_dds.get_width()) || (bt_dds_get_height(m_dds_capi) != m_dds.get_height()) ||
				(bt_dds_get_levels(m_dds_capi) != m_dds.get_levels()) || (bt_dds_get_layers(m_dds_capi) != m_dds.get_layers()) ||
				(bt_dds_get_faces(m_dds_capi) != m_dds.get_faces()) || (bt_dds_get_format(m_dds_capi) != (uint32_t)m_dds.get_format()) ||
				(bt_dds_get_dds_format(m_dds_capi) != (uint32_t)m_dds.get_dds_format()) || ((bt_dds_has_alpha(m_dds_capi) != 0) != (m_dds.get_has_alpha() != 0)) ||
				((bt_dds_is_srgb(m_dds_capi) != 0) != m_dds.is_srgb()) || ((bt_dds_is_hdr(m_dds_capi) != 0) != m_dds.is_hdr()))
				return;
			m_levels = m_dds.get_levels();
			m_layers = basisu::maximum<uint32_t>(m_dds.get_layers(), 1);
			m_faces = m_dds.get_faces();
		}
		m_ok = (m_levels > 0);
	}

	opened::~opened()
	{
		bt_ktx2_destroy_transcode_state(m_capi_state);
		bt_ktx2_close(m_capi);
		bt_dds_close(m_dds_capi);
	}

	bool opened::dims(uint32_t level, uint32_t layer, uint32_t face, uint32_t& w, uint32_t& h) const
	{
		if (m_in.m_kind == container::cBasis)
		{
			uint32_t total_blocks = 0;
			return m_basis.get_image_level_desc(m_in.m_data.data(), m_in.m_data.size_u32(), layer * m_faces + face, level, w, h, total_blocks);
		}

		ktx2_image_level_info info;
		const bool ok = (m_in.m_kind == container::cKTX2) ? m_ktx2.get_image_level_info(info, level, layer, face) : m_dds.get_image_level_info(info, level, layer, face);
		w = info.m_orig_width;
		h = info.m_orig_height;
		return ok;
	}

	bool opened::supported(transcoder_texture_format fmt) const
	{
		if (!m_ok)
			return false;
		if (m_in.m_kind == container::cDDS)
			return m_dds.is_transcode_format_supported(fmt);
		return basis_is_format_supported(fmt, m_in.m_fmt);
	}

	bool opened::transcode(api a, const xcode& x, void* pOut, uint32_t out_units)
	{
		switch (a)
		{
		case api::cBasis:
			return m_basis.transcode_image_level(m_in.m_data.data(), m_in.m_data.size_u32(), x.m_layer * m_faces + x.m_face, x.m_level, pOut, out_units,
				x.m_fmt, x.m_flags, x.m_pitch, nullptr, x.m_rows, x.m_c0, x.m_c1);
		case api::cKTX2:
			return m_ktx2.transcode_image_level(x.m_level, x.m_layer, x.m_face, pOut, out_units, x.m_fmt, x.m_flags, x.m_pitch, x.m_rows, x.m_c0, x.m_c1);
		case api::cKTX2State:
			return m_ktx2.transcode_image_level(x.m_level, x.m_layer, x.m_face, pOut, out_units, x.m_fmt, x.m_flags, x.m_pitch, x.m_rows, x.m_c0, x.m_c1, &m_ktx2_state);
		case api::cCAPI:
		case api::cCAPIState:
			return bt_ktx2_transcode_image_level(m_capi, x.m_level, x.m_layer, x.m_face, capi_ptr(pOut), out_units, (uint32_t)x.m_fmt, x.m_flags,
				x.m_pitch, x.m_rows, x.m_c0, x.m_c1, (a == api::cCAPIState) ? m_capi_state : 0) != 0;
		case api::cDDS:
			return m_dds.transcode_image_level(x.m_level, x.m_layer, x.m_face, pOut, out_units, x.m_fmt, x.m_flags, x.m_pitch, x.m_rows, x.m_c0, x.m_c1);
		case api::cDDSCAPI:
			return bt_dds_transcode_image_level(m_dds_capi, x.m_level, x.m_layer, x.m_face, capi_ptr(pOut), out_units, (uint32_t)x.m_fmt, x.m_flags,
				x.m_pitch, x.m_rows, x.m_c0, x.m_c1) != 0;
		}
		return false;
	}

	uint32_t unit_bytes(transcoder_texture_format fmt)
	{
		return basis_get_bytes_per_block_or_pixel(fmt);
	}

	uint32_t out_units(transcoder_texture_format fmt, uint32_t w, uint32_t h)
	{
		// basis_compute_transcoded_image_size_in_bytes() knows the PVRTC1 minimum size rule.
		return basis_compute_transcoded_image_size_in_bytes(fmt, w, h) / unit_bytes(fmt);
	}

	bool pvrtc1_npot(transcoder_texture_format fmt, basis_tex_format src_fmt, uint32_t w, uint32_t h)
	{
		if ((fmt != transcoder_texture_format::cTFPVRTC1_4_RGB) && (fmt != transcoder_texture_format::cTFPVRTC1_4_RGBA))
			return false;
		if ((src_fmt == basis_tex_format::cETC1S) || (src_fmt == basis_tex_format::cUASTC_LDR_4x4))
		{
			w = (w + 3) & ~3u;
			h = (h + 3) & ~3u;
		}
		return !basisu::is_pow2(w) || !basisu::is_pow2(h);
	}

	bool run(opened& o, api a, const xcode& x, uint32_t out_units, bytes& out, uint8_t fill)
	{
		guarded g;
		g.init((size_t)out_units * unit_bytes(x.m_fmt), fill);
		const bool ok = o.transcode(a, x, g.data(), out_units);
		if (!g.guard_ok())
			case_fail("%s wrote past the end of its %u unit output buffer", api_name(a), out_units);
		if (ok)
			expect_etc1_valid(o, a, x, g.data(), g.m_size);
		out = g.payload();
		return ok;
	}
} // namespace at
