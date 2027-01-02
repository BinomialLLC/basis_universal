// basisu_exr_shim.cpp - the JavaScript interface of the basisu_exr module: .exr files to float RGBA pixels, with tinyexr.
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

// Only tinyexr reads the file's bytes.
//
//   Module.decodeEXR(bytes /*Uint8Array*/) -> { width, height, pixels /*Float32Array, RGBA*/ }, or null.
//
// null: not an .exr tinyexr can read, corrupt, larger than 16384 on a side, or too large for the module's memory. The reason is printed (Module.print).
// Built without C++ exceptions (as our other modules): if a hostile file still makes tinyexr run out of memory, the module aborts and the call throws.
// So use one module per file and drop it afterwards, as the page does: that also gives its memory back.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <emscripten/bind.h>
#include <emscripten/val.h>

#include "../../encoder/3rdparty/tinyexr.h"

using emscripten::val;

static const int64_t MAX_DIM = 16384;   // HDRImage's limit (basist::BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION)

// Reads only the header. False if the file can't be loaded: a bad header, too large on a side, or not enough memory to decode it.
// LoadEXRFromMemory() doesn't check its last allocation (the RGBA image), so this makes sure it fits first.
static bool check_header(const unsigned char* pFile, size_t file_size, const char** ppErr)
{
	EXRVersion version;
	if (ParseEXRVersionFromMemory(&version, pFile, file_size) != TINYEXR_SUCCESS)
	{
		printf("basisu_exr: not an .exr file\n");
		return false;
	}
	if (version.multipart || version.non_image)
	{
		printf("basisu_exr: multipart and deep .exr files aren't supported\n");
		return false;
	}

	EXRHeader header;
	InitEXRHeader(&header);
	if (ParseEXRHeaderFromMemory(&header, &version, pFile, file_size, ppErr) != TINYEXR_SUCCESS)
	{
		FreeEXRHeader(&header);
		return false;
	}

	const int64_t width = (int64_t)header.data_window.max_x - header.data_window.min_x + 1;
	const int64_t height = (int64_t)header.data_window.max_y - header.data_window.min_y + 1;
	const int64_t num_channels = header.num_channels;
	const bool tiled = header.tiled != 0;
	const int64_t tile_w = tiled ? header.tile_size_x : 1, tile_h = tiled ? header.tile_size_y : 1;
	const bool mipmapped = tiled && (header.tile_level_mode == TINYEXR_TILE_MIPMAP_LEVELS), ripmapped = tiled && (header.tile_level_mode == TINYEXR_TILE_RIPMAP_LEVELS);
	FreeEXRHeader(&header);

	if ((width < 1) || (height < 1) || (width > MAX_DIM) || (height > MAX_DIM) || (tile_w < 1) || (tile_h < 1) || (tile_w > MAX_DIM) || (tile_h > MAX_DIM))
	{
		printf("basisu_exr: unsupported size %lld x %lld (the limit is %lld)\n", (long long)width, (long long)height, (long long)MAX_DIM);
		return false;
	}

	// tinyexr holds every channel as 32-bit values (tiles whole, also at the edges) and some bookkeeping per tile, then makes the float RGBA image.
	const double tiles_x = (double)((width + tile_w - 1) / tile_w), tiles_y = (double)((height + tile_h - 1) / tile_h);
	const double tile_bytes = (double)(tile_w * tile_h) * 4.0 * (double)num_channels + (tiled ? (128.0 + 32.0 * (double)num_channels) : 0.0);
	// tinyexr loads every level, and each one has at least one whole tile. At most 15 levels per axis (MAX_DIM), so these are upper bounds.
	const double tiles = mipmapped ? (2.0 * tiles_x * tiles_y + 15.0) : ripmapped ? ((2.0 * tiles_x + 15.0) * (2.0 * tiles_y + 15.0)) : (tiles_x * tiles_y);
	const double needed = tiles * tile_bytes + (double)width * (double)height * 16.0;
	void* p = (needed < (double)INT32_MAX) ? malloc((size_t)needed) : nullptr;
	if (!p)
	{
		printf("basisu_exr: %lld x %lld, %lld channels: not enough memory\n", (long long)width, (long long)height, (long long)num_channels);
		return false;
	}
	free(p);
	return true;
}

static val decode_exr_file(const unsigned char* pFile, size_t file_size, const char** ppErr)
{
	if (!check_header(pFile, file_size, ppErr))
		return val::null();

	float* pRGBA = nullptr;
	int width = 0, height = 0;
	if ((LoadEXRFromMemory(&pRGBA, &width, &height, pFile, file_size, ppErr) != TINYEXR_SUCCESS) || (!pRGBA))
	{
		free(pRGBA);
		return val::null();
	}

	val result = val::object();
	result.set("width", width);
	result.set("height", height);
	// new Float32Array(view): a copy outside this module's memory.
	result.set("pixels", val::global("Float32Array").new_(emscripten::typed_memory_view((size_t)width * (size_t)height * 4, pRGBA)));
	free(pRGBA);
	return result;
}

static val decodeEXR(val bytes)
{
	if (!bytes.instanceof(val::global("Uint8Array")))
		return val::null();

	const size_t file_size = bytes["length"].as<size_t>();
	unsigned char* pFile = static_cast<unsigned char*>(malloc(file_size ? file_size : 1));
	if (!pFile)
		return val::null();

	val(emscripten::typed_memory_view(file_size, pFile)).call<void>("set", bytes);
	const char* pErr = nullptr;
	const val result = decode_exr_file(pFile, file_size, &pErr);
	if (pErr)
	{
		printf("basisu_exr: %s\n", pErr);
		FreeEXRErrorMessage(pErr);
	}
	free(pFile);
	return result;
}

EMSCRIPTEN_BINDINGS(basisu_exr)
{
	emscripten::function("decodeEXR", &decodeEXR);
}
