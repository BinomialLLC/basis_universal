// basisu_uhdr_shim.cpp - the JavaScript interface of the basisu_uhdr module: Ultra HDR (gain map) JPEG files to half float RGBA pixels, with libultrahdr.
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

// Only libultrahdr reads the file's bytes.
//
//   Module.decodeUltraHDR(bytes /*Uint8Array*/) -> one of:
//     { width, height, halfs /*Uint16Array, RGBA half floats*/, gamut, maxBoost }
//     { error }   libultrahdr recognized the file (its probe passed) but couldn't decode it
//     null        not an Ultra HDR file libultrahdr can use, e.g. an ordinary JPEG (or not a Uint8Array)
//
// The pixels are the full HDR rendition, linear light, 1.0 = SDR white, alpha 1.0. Their primaries are the file's own: gamut is "BT.709", "Display P3",
// "BT.2100" or "unspecified" (nothing is converted). maxBoost: the display boost over SDR white that the file was made for (its hdr_capacity_max).
// The reason for null is printed (Module.print). Width and height: 8 to 8192 (libultrahdr's limits).
// Built without C++ exceptions (as our other modules): if a file makes libultrahdr run out of memory, the module aborts and the call throws. Drop the
// module then. Its memory only grows, so drop it after a large image too.
#include <float.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>

#include <emscripten/bind.h>
#include <emscripten/val.h>

#include "ultrahdr_api.h"

using emscripten::val;

static std::string detail(const uhdr_error_info_t& err)
{
	return err.has_detail ? std::string(err.detail) : "error " + std::to_string((int)err.error_code);
}

static val make_error(const std::string& msg)
{
	val result = val::object();
	result.set("error", msg);
	return result;
}

static const char* gamut_name(uhdr_color_gamut_t cg)
{
	switch (cg)
	{
	case UHDR_CG_BT_709: return "BT.709";
	case UHDR_CG_DISPLAY_P3: return "Display P3";
	case UHDR_CG_BT_2100: return "BT.2100";
	default: return "unspecified";
	}
}

static val decode_file(uhdr_codec_private_t* pDec, uint8_t* pFile, size_t file_size)
{
	uhdr_compressed_image_t file;
	memset(&file, 0, sizeof(file));
	file.data = pFile;
	file.data_sz = file.capacity = file_size;
	file.cg = UHDR_CG_UNSPECIFIED;
	file.ct = UHDR_CT_UNSPECIFIED;
	file.range = UHDR_CR_UNSPECIFIED;

	uhdr_error_info_t err = uhdr_dec_set_image(pDec, &file);
	if (err.error_code == UHDR_CODEC_OK)
		err = uhdr_dec_set_out_img_format(pDec, UHDR_IMG_FMT_64bppRGBAHalfFloat);
	if (err.error_code == UHDR_CODEC_OK)
		err = uhdr_dec_set_out_color_transfer(pDec, UHDR_CT_LINEAR);
	if (err.error_code == UHDR_CODEC_OK)
		err = uhdr_dec_set_out_max_display_boost(pDec, FLT_MAX);
	if (err.error_code == UHDR_CODEC_OK)
		err = uhdr_dec_probe(pDec);
	if (err.error_code != UHDR_CODEC_OK)
	{
		printf("basisu_uhdr: not an Ultra HDR file: %s\n", detail(err).c_str());
		return val::null();
	}

	// libultrahdr's own minimum size, which it only checks when encoding. (The probe checks the maximum.)
	if ((uhdr_dec_get_image_width(pDec) < 8) || (uhdr_dec_get_image_height(pDec) < 8))
		return make_error("smaller than 8 x 8");

	err = uhdr_decode(pDec);
	if (err.error_code != UHDR_CODEC_OK)
		return make_error(detail(err));
	const uhdr_raw_image_t* pImg = uhdr_get_decoded_image(pDec);
	const uhdr_gainmap_metadata_t* pMeta = uhdr_dec_get_gainmap_metadata(pDec);
	if ((!pImg) || (!pMeta) || (pImg->fmt != UHDR_IMG_FMT_64bppRGBAHalfFloat))
		return make_error("no decoded image");

	const size_t w = pImg->w, h = pImg->h, stride = pImg->stride[UHDR_PLANE_PACKED];   // in pixels
	uint16_t* pHalfs = static_cast<uint16_t*>(pImg->planes[UHDR_PLANE_PACKED]);
	if (stride != w)
		for (size_t y = 1; y < h; y++)
			memmove(pHalfs + y * w * 4, pHalfs + y * stride * 4, w * 4 * sizeof(uint16_t));

	val result = val::object();
	result.set("width", (int)w);
	result.set("height", (int)h);
	// new Uint16Array(view): a copy outside this module's memory.
	result.set("halfs", val::global("Uint16Array").new_(emscripten::typed_memory_view(w * h * 4, pHalfs)));
	result.set("gamut", std::string(gamut_name(pImg->cg)));
	result.set("maxBoost", pMeta->hdr_capacity_max);
	return result;
}

static val decodeUltraHDR(val bytes)
{
	if (!bytes.instanceof(val::global("Uint8Array")))
		return val::null();

	const size_t file_size = bytes["length"].as<size_t>();
	uint8_t* pFile = static_cast<uint8_t*>(malloc(file_size ? file_size : 1));
	uhdr_codec_private_t* pDec = uhdr_create_decoder();
	val result = val::null();
	if (pFile && pDec)
	{
		val(emscripten::typed_memory_view(file_size, pFile)).call<void>("set", bytes);
		result = decode_file(pDec, pFile, file_size);
	}
	uhdr_release_decoder(pDec);
	free(pFile);
	return result;
}

EMSCRIPTEN_BINDINGS(basisu_uhdr)
{
	emscripten::function("decodeUltraHDR", &decodeUltraHDR);
}
