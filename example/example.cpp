// File: example.cpp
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

// This minimal LDR/HDR encoding/transcoder example relies on encoder_lib. It shows how to use the encoder in a few different ways, and the transcoder.
// 
// It should be compiled with the preprocessor macros BASISU_SUPPORT_SSE (typically 1) and BASISU_SUPPORT_OPENCL (typically 1). 
// They should be set to the same preprocesor options as the encoder.
// If OpenCL is enabled, the "..\OpenCL" directory should be in your compiler's include path. Additionally, link against "..\OpenCL\lib\opencl64.lib".
#include "../encoder/basisu_comp.h"
#include "../transcoder/basisu_transcoder.h"
#include "../encoder/basisu_gpu_texture.h"
#include "../encoder/basisu_astc_ldr_encode.h"
#include "../encoder/basisu_debug_build.h"

#define USE_ENCODER (1)

#define ENABLE_DEBUG_PRINTF (0)

//#define FORCE_SAN_FAILURE

const bool USE_OPENCL = false;

// Single threaded WASI builds (BASISU_WASM_THREADING=OFF, so BASISU_WASI_THREADS is 0) can't create threads,
// so job pools there must only contain the calling thread (1 total thread). This matches basisu_tool.cpp, and
// get_num_hardware_threads(), which returns 0 there. Returns the TOTAL job pool thread count to use.
static uint32_t get_example_num_threads(uint32_t num_threads)
{
#if defined(__wasi__) && !BASISU_WASI_THREADS
    BASISU_NOTE_UNUSED(num_threads);
    return 1;
#else
    return num_threads;
#endif
}

// The encoder lives in the "basisu" namespace.
// The transcoder lives entirely in the "basist" namespace.
using namespace basisu;

// Quick function to create a visualization of the Mandelbrot set as an float HDR image.
static void create_mandelbrot(imagef& img) 
{
    const int width = 256;
    const int height = 256;
    const int max_iter = 1000;

    // Create a more interesting color palette
    uint8_t palette[256][3];
    for (int i = 0; i < 256; i++) 
    {
        if (i < 64) 
        {
            // Blue to cyan transition
            palette[i][0] = static_cast<uint8_t>(0);                   // Red component
            palette[i][1] = static_cast<uint8_t>(i * 4);               // Green component
            palette[i][2] = static_cast<uint8_t>(255);                 // Blue component
        }
        else if (i < 128) 
        {
            // Cyan to green transition
            palette[i][0] = static_cast<uint8_t>(0);                   // Red component
            palette[i][1] = static_cast<uint8_t>(255);                 // Green component
            palette[i][2] = static_cast<uint8_t>(255 - (i - 64) * 4);  // Blue component
        }
        else if (i < 192) 
        {
            // Green to yellow transition
            palette[i][0] = static_cast<uint8_t>((i - 128) * 4);       // Red component
            palette[i][1] = static_cast<uint8_t>(255);                 // Green component
            palette[i][2] = static_cast<uint8_t>(0);                   // Blue component
        }
        else 
        {
            // Yellow to red transition
            palette[i][0] = static_cast<uint8_t>(255);                 // Red component
            palette[i][1] = static_cast<uint8_t>(255 - (i - 192) * 4); // Green component
            palette[i][2] = static_cast<uint8_t>(0);                   // Blue component
        }
    }

    // Iterate over each pixel in the image
    for (int px = 0; px < width; px++) 
    {
        for (int py = 0; py < height; py++) 
        {
            double x0 = (px - width / 2.0) * 4.0 / width;
            double y0 = (py - height / 2.0) * 4.0 / height;
            double zx = 0.0;
            double zy = 0.0;
            double zx_squared = 0.0;
            double zy_squared = 0.0;
            double x_temp;

            int iter;
            for (iter = 0; iter < max_iter; iter++) 
            {
                zx_squared = zx * zx;
                zy_squared = zy * zy;

                if (zx_squared + zy_squared > 4.0) break;

                // Update z = z^2 + c, but split into real and imaginary parts
                x_temp = zx_squared - zy_squared + x0;
                zy = 2.0 * zx * zy + y0;
                zx = x_temp;
            }

            // Map the number of iterations to a color in the palette
            int color_idx = iter % 256;

            // Set the pixel color in the image
            img.set_clipped(px, py, vec4F(((float)palette[color_idx][0])/128.0f, ((float)palette[color_idx][1])/128.0f, ((float)palette[color_idx][2])/128.0f));
        }
    }
}

// This LDR example function uses the basis_compress() C-style function to compress a ETC1S .KTX2 file.
static bool encode_etc1s()
{
    const uint32_t W = 512, H = 512;

    image img(W, H);
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++)
            img(x, y).set(0, y >> 1, x >> 1, ((x ^ y) & 1) ? 255 : 0);

    basisu::vector<image> source_images;
    source_images.push_back(img);

    size_t file_size = 0;
    uint32_t quality_level = 255;

    // basis_compress() is a simple wrapper around the basis_compressor_params and basis_compressor classes.
    void* pKTX2_data = basis_compress(
        basist::basis_tex_format::cETC1S,
        source_images,
        quality_level | cFlagSRGB | cFlagGenMipsClamp | cFlagThreaded | cFlagPrintStats | cFlagDebug | cFlagPrintStatus | cFlagUseOpenCL | cFlagKTX2, 0.0f,
        &file_size,
        nullptr);

    if (!pKTX2_data)
        return false;

    if (!write_data_to_file("test_etc1s.ktx2", pKTX2_data, file_size))
    {
        basis_free_data(pKTX2_data);
        return false;
    }

    basis_free_data(pKTX2_data);

    return true;
}

// This LDR example function uses the basis_compress() C-style function to compress a UASTC LDR .KTX2 file.
static bool encode_uastc_ldr()
{
    const uint32_t W = 512, H = 512;

    image img(W, H);
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++)
            img(x, y).set(x >> 1, y >> 1, 0, 255);

    basisu::vector<image> source_images;
    source_images.push_back(img);

    size_t file_size = 0;

    // basis_compress() is a simple wrapper around the basis_compressor_params and basis_compressor classes.
    void* pKTX2_data = basis_compress(
        basist::basis_tex_format::cUASTC_LDR_4x4,
        source_images,
        cFlagThreaded | cFlagPrintStats | cFlagDebug | cFlagPrintStatus | cFlagKTX2, 0.0f,
        &file_size,
        nullptr);

    if (!pKTX2_data)
        return false;

    if (!write_data_to_file("test_uastc_ldr_4x4.ktx2", pKTX2_data, file_size))
    {
        basis_free_data(pKTX2_data);
        return false;
    }

    basis_free_data(pKTX2_data);

    return true;
}

// This HDR example function directly uses the basis_compressor_params and basis_compressor classes to compress to a UASTC HDR .KTX2 file.
// These classes expose all encoder functionality (the C-style wrappers used above don't).
static bool encode_uastc_hdr()
{
	const uint32_t W = 256, H = 256;
	
    imagef img(W, H);

#if 1
    create_mandelbrot(img);
#else
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++)
            img(x, y).set(((x ^ y) & 1) ? basist::ASTC_HDR_MAX_VAL : 1000.0f);
#endif

	basis_compressor_params params;
	params.m_hdr = true;
	params.m_source_images_hdr.push_back(img);
	params.m_uastc_hdr_4x4_options.set_quality_level(3);
	params.m_debug = true;
	//params.m_debug_images = true;
	params.m_status_output = true;
	params.m_compute_stats = true;
	params.m_create_ktx2_file = true;
	params.m_write_output_basis_or_ktx2_files = true;
	params.m_out_filename = "test_uastc_hdr.ktx2";
	params.m_perceptual = true;
    
#if 1
    // Create a job pool containing 7 total threads (the calling thread plus 6 additional threads).
    // A job pool must be created, even if threading is disabled.
	const uint32_t NUM_THREADS = get_example_num_threads(7);
	job_pool jp(NUM_THREADS);
	params.m_pJob_pool = &jp;
	params.m_multithreading = true;
#else
    // No threading
    const uint32_t NUM_THREADS = 1;
    job_pool jp(NUM_THREADS);
    params.m_pJob_pool = &jp;
    params.m_multithreading = false;
#endif

	basis_compressor comp;
	if (!comp.init(params))
		return false;

	basisu::basis_compressor::error_code ec = comp.process();
	if (ec != basisu::basis_compressor::cECSuccess)
		return false;
	
	return true;
}

// This example function loads a .KTX2 file and then transcodes it to various compressed/uncompressed texture formats.
// It writes .DDS and .ASTC files. 
// ARM's astcenc tool can be used to unpack the .ASTC file: 
// astcenc-avx2.exe -dh test_uastc_hdr_astc.astc out.exr
static bool transcode_hdr()
{
    // Note: The encoder already initializes the transcoder, but if you haven't initialized the encoder you MUST call this function to initialize the transcoder.
    basist::basisu_transcoder_init(true);

    // Read the .KTX2 file's data into memory.
    uint8_vec ktx2_file_data;
    if (!read_file_to_vec("test_uastc_hdr.ktx2", ktx2_file_data))
        return false;

    // Create the KTX2 transcoder object.
    basist::ktx2_transcoder transcoder;

    // Initialize the transcoder.
    if (!transcoder.init(ktx2_file_data.data(), ktx2_file_data.size_u32()))
        return false;

    const uint32_t width = transcoder.get_width();
    const uint32_t height = transcoder.get_height();

    printf("Texture dimensions: %ux%u, levels: %u\n", width, height, transcoder.get_levels());

    // This example only transcodes UASTC HDR textures.
    if (!transcoder.is_hdr())
        return false;
        
    // Begin transcoding (this will be a no-op with UASTC HDR textures, but you still need to do it. For ETC1S it'll unpack the global codebooks.)
    transcoder.start_transcoding();
            
    // Transcode to BC6H and write a BC6H .DDS file.
    {
        gpu_image tex(texture_format::cBC6HUnsigned, width, height);

        bool status = transcoder.transcode_image_level(0, 0, 0,
            tex.get_ptr(), tex.get_total_blocks(),
            basist::transcoder_texture_format::cTFBC6H, 0);
        if (!status)
            return false;

        gpu_image_vec tex_vec;
        tex_vec.push_back(tex);
        if (!write_compressed_texture_file("test_uastc_hdr_bc6h.dds", tex_vec, false))
            return false;
    }

    // Transcode to ASTC HDR 4x4 and write a ASTC 4x4 HDR .astc file.
    {
        gpu_image tex(texture_format::cASTC_HDR_4x4, width, height);

        bool status = transcoder.transcode_image_level(0, 0, 0,
            tex.get_ptr(), tex.get_total_blocks(),
            basist::transcoder_texture_format::cTFASTC_HDR_4x4_RGBA, 0);
        if (!status)
            return false;

        if (!write_astc_file("test_uastc_hdr_astc.astc", tex.get_ptr(), 4, 4, tex.get_pixel_width(), tex.get_pixel_height()))
            return false;
    }

    // Transcode to RGBA HALF and write an .EXR file.
    {
        basisu::vector<uint16_t> half_img(width * 4 * height);

        bool status = transcoder.transcode_image_level(0, 0, 0,
            half_img.get_ptr(), half_img.size_u32() / 4,
            basist::transcoder_texture_format::cTFRGBA_HALF, 0);
        if (!status)
            return false;

        // Convert FP16 (half float) image to 32-bit float
        imagef float_img(transcoder.get_width(), transcoder.get_height());
        for (uint32_t y = 0; y < transcoder.get_height(); y++)
        {
            for (uint32_t x = 0; x < transcoder.get_height(); x++)
            {
                float_img(x, y).set(
                    basist::half_to_float(half_img[(x + y * width) * 4 + 0]),
                    basist::half_to_float(half_img[(x + y * width) * 4 + 1]),
                    basist::half_to_float(half_img[(x + y * width) * 4 + 2]),
                    1.0f);
            }
        }

        if (!write_exr("test_uastc_hdr_rgba_half.exr", float_img, 3, 0))
            return false;
    }

    return true;
}

// These ASTC HDR/BC6H blocks are from the UASTC HDR spec:
// https://github.com/BinomialLLC/basis_universal/wiki/UASTC-HDR-4x4-Texture-Specification
static const uint8_t g_test_blocks[][16] =
{
    { 252, 255, 255, 255, 255, 255, 255, 255, 118, 19, 118, 19, 118, 19, 0, 60 },   // ASTC HDR
    { 207, 5, 23, 92, 0, 10, 40, 160, 0, 0, 0, 0, 0, 0, 0, 0 },                     // BC6H
    { 252, 255, 255, 255, 255, 255, 255, 255, 0, 60, 0, 60, 0, 60, 0, 60 },
    { 239, 251, 239, 191, 7, 15, 60, 240, 0, 0, 0, 0, 0, 0, 0, 0 },
    { 81, 224, 44, 65, 64, 144, 1, 0, 0, 0, 0, 0, 0, 196, 0, 0 },
    { 3, 18, 72, 32, 241, 202, 43, 175, 0, 0, 0, 0, 0, 0, 143, 0 },
    { 81, 224, 30, 1, 192, 158, 1, 0, 0, 0, 0, 0, 64, 126, 126, 6 },
    { 3, 0, 0, 0, 152, 102, 154, 105, 0, 0, 255, 255, 255, 255, 255, 255 },
    { 66, 224, 12, 85, 210, 123, 1, 0, 0, 0, 0, 0, 39, 39, 39, 39 },
    { 3, 33, 131, 30, 82, 46, 185, 233, 80, 250, 80, 250, 80, 250, 80, 250 },
    { 66, 224, 58, 1, 128, 58, 1, 0, 0, 0, 0, 0, 208, 65, 0, 65 },
    { 35, 148, 80, 66, 1, 0, 0, 0, 250, 95, 255, 255, 245, 95, 80, 255 },
    { 82, 224, 152, 37, 166, 3, 1, 0, 0, 0, 0, 176, 80, 50, 166, 219 },
    { 235, 189, 251, 24, 197, 23, 95, 124, 73, 72, 139, 139, 139, 136, 143, 184 },
    { 82, 224, 166, 45, 176, 3, 1, 0, 0, 0, 0, 40, 76, 72, 19, 0 },
    { 235, 62, 4, 133, 77, 80, 65, 3, 1, 0, 7, 75, 7, 7, 11, 119 },
    { 67, 224, 46, 65, 64, 244, 1, 0, 0, 0, 128, 84, 33, 130, 75, 74 },
    { 227, 139, 47, 190, 0, 11, 44, 176, 54, 63, 3, 111, 3, 111, 51, 63 },
    { 67, 224, 88, 196, 10, 48, 0, 0, 0, 0, 64, 216, 11, 111, 113, 173 },
    { 139, 80, 64, 243, 116, 214, 217, 103, 157, 153, 150, 153, 150, 153, 150, 153 },
    { 83, 224, 2, 128, 128, 40, 1, 0, 0, 0, 118, 163, 46, 204, 20, 183 },
    { 108, 173, 181, 214, 162, 136, 2, 138, 40, 0, 168, 177, 97, 150, 106, 218 },
    { 83, 224, 120, 64, 0, 48, 1, 0, 0, 0, 36, 73, 146, 35, 57, 146 },
    { 160, 150, 90, 106, 113, 192, 113, 23, 64, 23, 148, 56, 137, 147, 36, 73 },
    { 65, 226, 76, 64, 128, 38, 1, 0, 0, 248, 239, 191, 255, 254, 251, 111 },
    { 107, 247, 221, 119, 71, 1, 5, 20, 170, 170, 170, 170, 170, 170, 170, 170 },
    { 65, 226, 76, 64, 128, 38, 1, 0, 0, 248, 239, 191, 255, 254, 219, 239 },
    { 107, 252, 241, 199, 199, 6, 27, 108, 90, 165, 85, 85, 85, 85, 85, 85 },
    { 81, 226, 92, 67, 132, 166, 1, 0, 128, 150, 161, 218, 172, 106, 165, 186 },
    { 35, 55, 220, 110, 3, 231, 27, 111, 18, 226, 17, 17, 18, 17, 79, 17 },
    { 81, 226, 90, 64, 128, 172, 1, 0, 128, 116, 171, 219, 229, 106, 223, 154 },
    { 7, 63, 252, 240, 67, 13, 53, 212, 20, 84, 18, 34, 33, 17, 18, 226 },
    { 66, 226, 100, 1, 128, 152, 0, 0, 216, 238, 190, 222, 216, 222, 216, 222 },
    { 103, 173, 181, 214, 34, 139, 44, 178, 136, 228, 132, 228, 132, 130, 136, 228 },
    { 66, 226, 36, 1, 128, 44, 1, 0, 125, 221, 0, 13, 215, 125, 221, 0 },
    { 3, 0, 0, 0, 160, 132, 18, 74, 0, 187, 190, 235, 176, 0, 187, 190 },
    { 81, 96, 199, 142, 204, 34, 92, 47, 1, 0, 0, 0, 64, 86, 115, 126 },
    { 131, 164, 34, 118, 177, 108, 180, 188, 0, 0, 0, 0, 112, 0, 255, 0 },
    { 81, 96, 47, 9, 124, 112, 126, 254, 0, 0, 0, 0, 64, 122, 134, 129 },
    { 163, 166, 90, 134, 105, 105, 133, 93, 254, 255, 119, 255, 15, 0, 15, 0 },
    { 66, 96, 247, 184, 16, 185, 130, 83, 1, 0, 0, 0, 0, 85, 255, 255 },
    { 35, 175, 188, 160, 202, 47, 70, 11, 1, 0, 0, 0, 85, 85, 255, 255 },
    { 66, 96, 1, 201, 28, 213, 136, 99, 1, 0, 0, 0, 255, 170, 0, 0 },
    { 3, 66, 36, 99, 212, 108, 54, 201, 0, 0, 0, 0, 85, 85, 255, 255 },
    { 82, 96, 9, 211, 16, 199, 126, 81, 1, 0, 0, 100, 167, 135, 73, 118 },
    { 195, 195, 24, 13, 132, 205, 50, 165, 64, 255, 64, 255, 64, 255, 64, 255 },
    { 82, 96, 191, 138, 41, 202, 122, 120, 0, 0, 0, 248, 243, 26, 253, 219 },
    { 11, 234, 82, 17, 136, 238, 61, 252, 72, 184, 4, 248, 132, 68, 64, 68 },
    { 67, 96, 193, 134, 37, 188, 0, 8, 0, 0, 64, 230, 249, 209, 109, 164 },
    { 75, 107, 97, 157, 8, 111, 60, 225, 156, 207, 105, 3, 57, 198, 6, 147 },
    { 67, 96, 245, 43, 102, 246, 107, 32, 0, 0, 64, 170, 2, 15, 85, 148 },
    { 75, 68, 220, 76, 122, 182, 221, 121, 97, 207, 96, 207, 144, 207, 96, 156 },
    { 83, 96, 39, 144, 13, 174, 126, 122, 0, 0, 59, 245, 171, 166, 2, 8 },
    { 78, 162, 134, 118, 73, 238, 0, 195, 18, 0, 160, 159, 50, 43, 64, 65 },
    { 83, 96, 251, 132, 172, 38, 1, 85, 0, 0, 159, 228, 212, 139, 251, 80 },
    { 106, 41, 211, 12, 147, 102, 2, 150, 5, 0, 152, 161, 91, 214, 81, 10 },
    { 65, 98, 91, 63, 178, 78, 59, 69, 0, 228, 51, 44, 243, 217, 170, 203 },
    { 235, 156, 207, 166, 82, 46, 184, 219, 52, 50, 51, 86, 32, 3, 207, 102 },
    { 65, 98, 229, 178, 100, 164, 81, 180, 0, 96, 5, 44, 129, 46, 232, 51 },
    { 43, 220, 52, 123, 162, 145, 73, 19, 49, 201, 32, 250, 32, 252, 32, 252 },
    { 81, 98, 247, 16, 234, 94, 61, 125, 128, 59, 245, 206, 170, 72, 122, 66 },
    { 75, 8, 148, 158, 73, 168, 162, 132, 24, 149, 17, 225, 246, 154, 214, 171 },
    { 81, 98, 79, 241, 45, 197, 14, 98, 128, 11, 208, 6, 112, 1, 112, 0 },
    { 39, 222, 90, 145, 164, 67, 16, 42, 0, 245, 0, 182, 0, 149, 0, 164 },
    { 66, 98, 89, 167, 60, 234, 94, 65, 123, 119, 247, 183, 255, 219, 234, 12 },
    { 39, 165, 26, 90, 63, 179, 76, 66, 48, 87, 219, 255, 237, 239, 238, 222 },
    { 66, 98, 77, 232, 12, 46, 2, 95, 242, 238, 122, 110, 25, 106, 5, 82 },
    { 199, 170, 148, 188, 199, 122, 232, 173, 186, 95, 169, 103, 137, 161, 136, 176 },
    { 81, 40, 2, 78, 90, 161, 75, 48, 58, 97, 43, 16, 0, 195, 3, 97 },
    { 170, 235, 154, 215, 109, 145, 1, 174, 90, 186, 177, 127, 255, 79, 224, 39 },
    { 81, 8, 2, 46, 93, 129, 76, 241, 95, 193, 236, 16, 128, 202, 121, 21 },
    { 242, 111, 189, 217, 36, 112, 152, 33, 241, 89, 128, 143, 248, 142, 239, 248 },
    { 66, 232, 4, 174, 190, 161, 173, 48, 251, 160, 203, 16, 216, 255, 170, 0 },
    { 146, 13, 52, 186, 26, 152, 252, 225, 158, 232, 1, 64, 146, 254, 255, 21 },
    { 66, 104, 13, 174, 130, 80, 21, 41, 66, 176, 20, 9, 32, 8, 165, 127 },
    { 178, 210, 201, 221, 198, 21, 23, 252, 120, 194, 8, 188, 109, 15, 1, 2 },
    { 82, 232, 4, 46, 216, 200, 214, 83, 40, 79, 5, 128, 243, 158, 1, 0 },
    { 193, 54, 154, 92, 16, 80, 80, 161, 146, 229, 1, 0, 0, 222, 246, 5 },
    { 82, 200, 9, 206, 97, 38, 77, 110, 141, 73, 21, 229, 237, 31, 22, 104 },
    { 1, 10, 33, 112, 217, 111, 175, 93, 147, 195, 129, 125, 235, 37, 64, 18 },
    { 67, 136, 85, 238, 154, 126, 225, 184, 235, 87, 132, 97, 75, 229, 150, 178 },
    { 221, 218, 108, 171, 230, 159, 15, 254, 129, 56, 15, 0, 25, 55, 255, 49 },
    { 67, 40, 2, 110, 61, 154, 128, 205, 39, 140, 70, 191, 16, 239, 182, 190 },
    { 161, 216, 160, 113, 144, 107, 174, 217, 38, 161, 189, 13, 25, 71, 31, 217 },
    { 83, 136, 3, 78, 242, 175, 250, 9, 242, 245, 156, 170, 177, 10, 107, 115 },
    { 117, 153, 228, 108, 190, 209, 238, 251, 211, 23, 228, 77, 166, 100, 75, 117 },
    { 83, 200, 9, 110, 6, 104, 61, 242, 111, 61, 255, 103, 203, 18, 221, 214 },
    { 189, 198, 90, 97, 54, 216, 40, 3, 255, 219, 221, 150, 110, 89, 50, 0 },
    { 81, 40, 2, 150, 184, 130, 106, 248, 236, 2, 64, 134, 65, 248, 0, 114 },
    { 1, 23, 28, 96, 223, 25, 151, 27, 28, 163, 1, 224, 255, 255, 31, 0 },
    { 81, 136, 2, 22, 131, 211, 10, 0, 96, 65, 98, 31, 74, 35, 184, 166 },
    { 2, 219, 67, 75, 204, 42, 129, 4, 3, 44, 188, 31, 251, 129, 239, 24 },
    { 66, 40, 2, 22, 229, 136, 130, 104, 69, 64, 136, 8, 247, 130, 0, 95 },
    { 225, 182, 27, 94, 239, 61, 159, 123, 30, 164, 41, 224, 255, 251, 23, 16 },
    { 66, 136, 31, 118, 66, 50, 19, 104, 66, 58, 214, 16, 229, 93, 222, 252 },
    { 162, 220, 87, 223, 220, 206, 8, 208, 128, 61, 2, 14, 161, 18, 132, 74 }
};
const uint32_t NUM_TEST_BLOCKS = (sizeof(g_test_blocks) / sizeof(g_test_blocks[0])) / 2;

static bool block_unpack_and_transcode_example(void)
{
    printf("block_unpack_and_transcode_example:\n");
    
    for (uint32_t test_block_iter = 0; test_block_iter < NUM_TEST_BLOCKS; test_block_iter++)
    {
        printf("-- Test block %u:\n", test_block_iter);

        const uint8_t* pASTC_blk = &g_test_blocks[test_block_iter * 2 + 0][0];
        const uint8_t* pBC6H_blk = &g_test_blocks[test_block_iter * 2 + 1][0];

        // Unpack the physical ASTC block to logical. 
        // Note this is a full ASTC block unpack, and is not specific to UASTC. It does not verify that the block follows the UASTC HDR spec, only ASTC.
        astc_helpers::log_astc_block log_blk;
        bool status = astc_helpers::unpack_block(pASTC_blk, log_blk, 4, 4);
        assert(status);
        if (!status)
        {
            fprintf(stderr, "Could not unpack ASTC HDR block!\n");
            return false;
        }

        // Print out basic block configuration.
        printf("Solid color: %u\n", log_blk.m_solid_color_flag_hdr);
        if (!log_blk.m_solid_color_flag_hdr)
        {
            printf("Num partitions: %u\n", log_blk.m_num_partitions);
            printf("CEMs: %u %u\n", log_blk.m_color_endpoint_modes[0], log_blk.m_color_endpoint_modes[1]);
            printf("Weight ISE range: %u\n", log_blk.m_weight_ise_range);
            printf("Endpoint ISE range: %u\n", log_blk.m_endpoint_ise_range);
        }

        // Try to transcode this block to BC6H. This will fail if the block is not UASTC HDR.
        basist::bc6h_block transcoded_bc6h_blk;
        status = basist::astc_hdr_transcode_to_bc6h(*(const basist::astc_blk*)pASTC_blk, transcoded_bc6h_blk);
        if (!status)
            printf("!");
        assert(status);

        // Make sure our transcoded BC6H block matches the unexpected block from the UASTC HDR spec.
        if (memcmp(&transcoded_bc6h_blk, pBC6H_blk, 16) == 0)
        {
            printf("Block transcoded OK\n");
        }
        else
        {
            fprintf(stderr, "Block did NOT transcode as expected\n");
            return false;
        }
    } // test_block_iter
        
    printf("Transcode test OK\n");

    return true;
}

static void fuzz_uastc_hdr_transcoder_test()
{
    printf("fuzz_uastc_hdr_transcoder_test:\n");

    basisu::rand rg;
    rg.seed(2000);

#ifdef __SANITIZE_ADDRESS__
    const uint32_t NUM_TRIES = 100000000;
#else
    const uint32_t NUM_TRIES = 2000000;
#endif

    for (uint32_t t = 0; t < NUM_TRIES; t++)
    {
        basist::astc_blk astc_blk;
                
        if (rg.frand(0.0f, 1.0f) < .3f)
        {
            // Fully random block
            for (uint32_t k = 0; k < 16; k++)
                ((uint8_t*)&astc_blk)[k] = rg.byte();
        }
        else
        {
            // Take a UASTC HDR block and corrupt it
            uint32_t test_block_index = rg.irand(0, NUM_TEST_BLOCKS - 1);

            const uint8_t* pGood_ASTC_blk = &g_test_blocks[test_block_index * 2 + 0][0];
            memcpy(&astc_blk, pGood_ASTC_blk, 16);

            const uint32_t num_regions = rg.irand(1, 3);
            for (uint32_t k = 0; k < num_regions; k++)
            {
                if (rg.bit())
                {
                    // Flip a run of random bits (1 up to the end of the 128-bit block)
                    const uint32_t bit_index = rg.irand(0, 127);
                    const uint32_t num_bits = rg.irand(1, 128 - bit_index);
                    assert((bit_index + num_bits) <= 128);

                    for (uint32_t i = 0; i < num_bits; i++)
                    {
                        uint32_t bit_ofs = bit_index + i;
                        assert(bit_ofs < 128);

                        uint32_t bit_mask = 1 << (bit_ofs & 7);
                        uint32_t byte_ofs = bit_ofs >> 3;
                        assert(byte_ofs < 16);

                        ((uint8_t*)&astc_blk)[byte_ofs] ^= bit_mask;
                    }
                }
                else
                {
                    // Set a run of bits to random values (1 up to the end of the 128-bit block)
                    const uint32_t bit_index = rg.irand(0, 127);
                    const uint32_t num_bits = rg.irand(1, 128 - bit_index);
                    assert((bit_index + num_bits) <= 128);

                    for (uint32_t i = 0; i < num_bits; i++)
                    {
                        uint32_t bit_ofs = bit_index + i;
                        assert(bit_ofs < 128);

                        uint32_t bit_mask = 1 << (bit_ofs & 7);
                        uint32_t byte_ofs = bit_ofs >> 3;
                        assert(byte_ofs < 16);

                        ((uint8_t*)&astc_blk)[byte_ofs] &= ~bit_mask;

                        if (rg.bit())
                            ((uint8_t*)&astc_blk)[byte_ofs] |= bit_mask;
                    }
                }
            } // k
        }

        basist::bc6h_block bc6h_blk;
        bool status = basist::astc_hdr_transcode_to_bc6h(astc_blk, bc6h_blk);

        if (!(t % 100000))
            printf("%u %u\n", t, status);
    }

    printf("OK\n");
}

// Deterministic random number generator for the artificial test (random_compress_test()). std::mt19937's raw output is fully specified by the
// C++ standard, but std::uniform_int_distribution/std::uniform_real_distribution (used by basisu::rand) aren't: libstdc++, libc++ and MSVC map
// ranges differently, so the same seed would build different images and pick different settings on different platforms. This class maps the
// raw output to ranges itself, so a given seed replays the same test everywhere.
// Important: never make 2+ random draws in one function call's argument list (compilers evaluate arguments in different orders).
class test_rand
{
    std::mt19937 m_mt;

public:
    test_rand() { }
    explicit test_rand(uint32_t s) { seed(s); }

    void seed(uint32_t s) { m_mt.seed(s); }

    uint32_t urand32() { return (uint32_t)m_mt(); }

    // between [l,h]
    // Note: no draw is made when l >= h (it just returns l), so the number of draws depends on the ranges. Changing a range bound (or a value
    // that feeds one) shifts the rest of the sequence, and so changes the images/settings every later draw produces for a given seed.
    int irand(int l, int h)
    {
        assert(l <= h);
        if (l >= h)
            return l;

        const uint64_t range = (uint64_t)((int64_t)h - (int64_t)l) + 1;
        const uint64_t r = ((uint64_t)urand32() * range) >> 32;
        return (int)((int64_t)l + (int64_t)r);
    }

    // p=[0,100]
    bool iprob(int p) { assert((p >= 0) && (p <= 100)); return irand(0, 99) < p; }

    bool bit() { return (urand32() >> 31) != 0; }

    uint8_t byte() { return (uint8_t)(urand32() >> 24); }

    // between [l,h)
    // Note: like irand(), no draw is made when l >= h (it just returns l).
    float frand(float l, float h)
    {
        assert(l <= h);
        if (l >= h)
            return l;

        const double t = (double)(urand32() >> 8) * (1.0 / 16777216.0);
        float x = (float)((double)l + ((double)h - (double)l) * t);

        if (x < l)
            x = l;
        else if (x >= h)
            x = std::nextafter(h, l);

        return x;
    }
};

void wrap_image(const image& src, image& dst, int gridX, int gridY, float maxOffset, bool randomize, test_rand &rnd)
{
    if (gridX < 1) gridX = 1;
    if (gridY < 1) gridY = 1;

    const int vxCountX = gridX + 1;
    const int vxCountY = gridY + 1;
    const int stride = vxCountX;

    const int w = src.get_width();
    const int h = src.get_height();
        
    dst.resize(w, h);

    dst.set_all(g_black_color);

    basisu::vector<vec2F> verts(vxCountX * vxCountY);
    basisu::vector<vec2F> uvs(vxCountX * vxCountY);
    basisu::vector<color_rgba> cols(vxCountX * vxCountY);

    for (int gy = 0; gy <= gridY; ++gy)
    {
        for (int gx = 0; gx <= gridX; ++gx)
        {
            float x = (gx / float(gridX)) * (w - 1);
            float y = (gy / float(gridY)) * (h - 1);

            float rx = x;
            float ry = y;

            if (randomize)
            {
                rx += rnd.frand(-maxOffset, maxOffset);
                ry += rnd.frand(-maxOffset, maxOffset);
            }

            verts[gy * stride + gx] = { rx, ry };

            float u = gx / float(gridX);
            float v = gy / float(gridY);

            u = std::max(0.0f, std::min(1.0f, u));
            v = std::max(0.0f, std::min(1.0f, v));

            uvs[gy * stride + gx] = { u, v };

            color_rgba c(g_white_color);

            cols[gy * stride + gx] = c;
        }
    }

    for (int gy = 0; gy < gridY; ++gy)
    {
        for (int gx = 0; gx < gridX; ++gx)
        {
            int i0 = gy * stride + gx;
            int i1 = i0 + 1;
            int i2 = i0 + stride;
            int i3 = i2 + 1;

            tri2 tA;
            tA.p0 = verts[i0];  tA.p1 = verts[i1];  tA.p2 = verts[i3];
            tA.t0 = uvs[i0];    tA.t1 = uvs[i1];    tA.t2 = uvs[i3];
            tA.c0 = cols[i0];  tA.c1 = cols[i1];  tA.c2 = cols[i3];

            draw_tri2(dst, &src, tA, randomize);

            tri2 tB;
            tB.p0 = verts[i0];  tB.p1 = verts[i3];  tB.p2 = verts[i2];
            tB.t0 = uvs[i0];    tB.t1 = uvs[i3];    tB.t2 = uvs[i2];
            tB.c0 = cols[i0];  tB.c1 = cols[i3];  tB.c2 = cols[i2];

            draw_tri2(dst, &src, tB, randomize);
        } // gx
    } // by

}

enum class codec_class
{
    cETC1S = 0,
    cUASTC_LDR_4x4 = 1,
    cUASTC_HDR_4x4 = 2,
    cASTC_HDR_6x6 = 3,
    cUASTC_HDR_6x6 = 4,
    cASTC_LDR = 5,
    cXUASTC_LDR = 6,
    cXUBC7 = 7,
    cTOTAL
};

// Transcodes an entire .KTX2 file (all mipmap levels, array layers and cubemap faces) to a few common LDR or HDR formats with multithreaded transcoding
// enabled (a global transcoder job pool + cDecodeFlagsAllowJobPool), and verifies each output against a single threaded transcode of the same image.
// Note tiny levels (<= BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS source blocks, default 64) are always transcoded single threaded by the transcoder.
static bool transcode_ktx2_threaded_test(test_rand &rnd, const void* pKTX2_data, size_t ktx2_data_size)
{
    basist::ktx2_transcoder dec;
    if (!dec.init(pKTX2_data, (uint32_t)ktx2_data_size))
    {
        fmt_error_printf("transcode_ktx2_threaded_test: ktx2_transcoder::init() failed\n");
        return false;
    }

    if (!dec.start_transcoding())
    {
        fmt_error_printf("transcode_ktx2_threaded_test: ktx2_transcoder::start_transcoding() failed\n");
        return false;
    }

    const basist::basis_tex_format basis_fmt = dec.get_basis_tex_format();

    // The ASTC format with the file's block size (LDR 4x4-12x12, or HDR 4x4-12x12).
    const basist::transcoder_texture_format astc_fmt = basist::basis_get_transcoder_texture_format_from_basis_tex_format(basis_fmt);

    basisu::vector<basist::transcoder_texture_format> fmts;
    if (dec.is_hdr())
    {
        fmts.push_back(astc_fmt);
        fmts.push_back(basist::transcoder_texture_format::cTFBC6H);
        fmts.push_back(basist::transcoder_texture_format::cTFRGB_HALF);
    }
    else
    {
        fmts.push_back(astc_fmt);
        fmts.push_back(basist::transcoder_texture_format::cTFBC1_RGB);
        fmts.push_back(basist::transcoder_texture_format::cTFBC7_RGBA);
        fmts.push_back(basist::transcoder_texture_format::cTFETC1_RGB);
        fmts.push_back(basist::transcoder_texture_format::cTFETC2_RGB);
        fmts.push_back(basist::transcoder_texture_format::cTFRGB565);
        fmts.push_back(basist::transcoder_texture_format::cTFRGBA32);
    }

    // Create a job pool and make it the transcoder's global job pool while this function runs.
    // num_total_threads is the TOTAL thread count: 1 = calling thread only, 8 = calling thread + 7 extra.
    const uint32_t max_threads = get_example_num_threads(8);

    // Pick a random number of threads, for testing. Always exactly one draw, so the random sequence doesn't depend on the thread count.
    const uint32_t thread_rand = rnd.urand32();
    const uint32_t num_threads = (max_threads > 1) ? (2 + (thread_rand % (max_threads - 1))) : 1;

    job_pool jp(num_threads);

    transcoder_job_pool_adapter jp_adapter(jp);
    transcoder_job_pool_scope jp_scope(&jp_adapter);

    const uint32_t total_layers = maximum<uint32_t>(1, dec.get_layers());
    uint32_t total_transcodes = 0;

    uint8_vec mt_buf, st_buf;

    for (uint32_t fmt_index = 0; fmt_index < fmts.size(); fmt_index++)
    {
        const basist::transcoder_texture_format fmt = fmts[fmt_index];

        if (!basist::basis_is_format_supported(fmt, basis_fmt))
            continue;

        const bool is_uncompressed = basist::basis_transcoder_format_is_uncompressed(fmt);

        for (uint32_t level_index = 0; level_index < dec.get_levels(); level_index++)
        {
            for (uint32_t layer_index = 0; layer_index < total_layers; layer_index++)
            {
                for (uint32_t face_index = 0; face_index < dec.get_faces(); face_index++)
                {
                    basist::ktx2_image_level_info level_info;
                    if (!dec.get_image_level_info(level_info, level_index, layer_index, face_index))
                    {
                        fmt_error_printf("transcode_ktx2_threaded_test: get_image_level_info() failed\n");
                        return false;
                    }

                    // Output size in blocks (or pixels for uncompressed formats), and in bytes.
                    uint32_t total_blocks_or_pixels;
                    if (is_uncompressed)
                    {
                        total_blocks_or_pixels = level_info.m_orig_width * level_info.m_orig_height;
                    }
                    else
                    {
                        const uint32_t bw = basist::basis_get_block_width(fmt), bh = basist::basis_get_block_height(fmt);
                        total_blocks_or_pixels = ((level_info.m_orig_width + bw - 1) / bw) * ((level_info.m_orig_height + bh - 1) / bh);
                    }

                    const size_t total_bytes = (size_t)total_blocks_or_pixels * basist::basis_get_bytes_per_block_or_pixel(fmt);

                    // Fill the two buffers differently, so any output bytes left unwritten by either transcode will be detected.
                    mt_buf.resize(total_bytes);
                    st_buf.resize(total_bytes);
                    memset(mt_buf.data(), 0xCD, total_bytes);
                    memset(st_buf.data(), 0x5A, total_bytes);

                    // Multithreaded (opt-in) transcode.
                    if (!dec.transcode_image_level(level_index, layer_index, face_index, mt_buf.data(), total_blocks_or_pixels, fmt, basist::cDecodeFlagsAllowJobPool))
                    {
                        fmt_error_printf("transcode_ktx2_threaded_test: multithreaded transcode_image_level() failed (fmt {}, level {}, layer {}, face {})\n",
                            basist::basis_get_format_name(fmt), level_index, layer_index, face_index);
                        return false;
                    }

                    // Single threaded transcode, which must give identical output.
                    if (!dec.transcode_image_level(level_index, layer_index, face_index, st_buf.data(), total_blocks_or_pixels, fmt, 0))
                    {
                        fmt_error_printf("transcode_ktx2_threaded_test: single threaded transcode_image_level() failed (fmt {}, level {}, layer {}, face {})\n",
                            basist::basis_get_format_name(fmt), level_index, layer_index, face_index);
                        return false;
                    }

                    if (memcmp(mt_buf.data(), st_buf.data(), total_bytes) != 0)
                    {
                        fmt_error_printf("transcode_ktx2_threaded_test: multithreaded and single threaded outputs differ (fmt {}, level {}, layer {}, face {}, {}x{})\n",
                            basist::basis_get_format_name(fmt), level_index, layer_index, face_index, level_info.m_orig_width, level_info.m_orig_height);
                        return false;
                    }

                    total_transcodes++;

                } // face_index
            } // layer_index
        } // level_index
    } // fmt_index

    fmt_printf("transcode_ktx2_threaded_test: {} transcodes verified (multithreaded == single threaded)\n", total_transcodes);

    return true;
}

// The default seed of the artificial test. Iteration i uses seed (base seed + i), so "-artificial 1 -seed <iteration seed>" replays any iteration.
const uint32_t ARTIFICIAL_TEST_DEFAULT_SEED = 741019868;

// Number of iterations run by default (no command line arguments), and by -artificial without a count.
const uint32_t ARTIFICIAL_TEST_DEFAULT_ITERATIONS = 16;
const uint32_t ARTIFICIAL_TEST_CMD_LINE_ITERATIONS = 16; // was 256

// How the source mipmap levels are supplied.
enum class artificial_mip_mode
{
    cNone = 0,              // no mipmaps
    cGenerate = 1,          // the compressor generates them (cFlagGenMipsClamp/cFlagGenMipsWrap, basis_compress_extra_params mipmap filter options)
    cUserSupplied = 2,      // user-supplied levels via basis_compress_extra_params::m_mip_images/m_mip_images_hdr
    cLegacyExtraImages = 3, // 2D only: user-supplied levels passed as extra source images (the original simple API)
    cTotal
};

// How HDR source images are made from the random LDR images.
enum class artificial_hdr_mode
{
    cRandomScale = 0,       // linear RGB * a random scale (anywhere from tiny to basist::ASTC_HDR_MAX_VAL)
    cUpconvert = 1,         // LDR->HDR upconversion (convert_ldr_to_hdr_image(): optional sRGB->linear, nit multiplier, black bias), like the tool does with LDR inputs
    cTotal
};

// Every randomly chosen setting of one artificial test iteration.
struct artificial_settings
{
    codec_class m_codec_class = codec_class::cETC1S;
    basist::basis_tex_format m_fmt = basist::basis_tex_format::cETC1S;
    bool m_hdr = false;

    basist::basis_texture_type m_tex_type = basist::basis_texture_type::cBASISTexType2D;
    uint32_t m_width = 0, m_height = 0;
    uint32_t m_num_images = 1;                  // array layers, cubemap faces (a multiple of 6) or video frames; 1 for 2D
    bool m_use_a = false;

    artificial_mip_mode m_mip_mode = artificial_mip_mode::cNone;
    uint32_t m_num_user_mip_levels = 0;         // levels after level 0 (cUserSupplied, cLegacyExtraImages)

    uint64_t m_flags = 0;                       // basis_compress() flags_and_quality
    float m_rdo_or_dct_quality = 0.0f;          // basis_compress() uastc_rdo_or_dct_quality
    int m_unified_quality = -1;                 // basis_compress2()-style unified quality level, -1 = not used
    int m_unified_effort = -1;                  // basis_compress2()-style unified effort level, -1 = not used

    bool m_lrdo_format = false;                 // true for XUASTC LDR and XUBC7 (plain ASTC LDR uses the LRDO level too, see m_lz_rdo_level)
    uint32_t m_lrdo_level = 0;                  // LRDO level [0,100], only set for m_lrdo_format formats

    uint32_t m_lz_rdo_level = 0;                // plain ASTC LDR 4x4-12x12 only: LRDO level [0,100] driving its LZ RDO stage, 0 = off

    artificial_hdr_mode m_hdr_mode = artificial_hdr_mode::cRandomScale;
    float m_hdr_scale = 1.0f;                   // cRandomScale
    bool m_hdr_srgb_to_linear = true;           // cUpconvert
    float m_hdr_nit_multiplier = 1.0f;          // cUpconvert
    float m_hdr_black_bias = 0.0f;              // cUpconvert

    basis_compress_extra_params m_extra;
};

static const char* get_codec_class_name(codec_class c)
{
    switch (c)
    {
    case codec_class::cETC1S: return "ETC1S";
    case codec_class::cUASTC_LDR_4x4: return "UASTC_LDR_4x4";
    case codec_class::cUASTC_HDR_4x4: return "UASTC_HDR_4x4";
    case codec_class::cASTC_HDR_6x6: return "ASTC_HDR_6x6";
    case codec_class::cUASTC_HDR_6x6: return "UASTC_HDR_6x6i";
    case codec_class::cASTC_LDR: return "ASTC_LDR";
    case codec_class::cXUASTC_LDR: return "XUASTC_LDR";
    case codec_class::cXUBC7: return "XUBC7";
    default: break;
    }
    return "?";
}

// True for the codec classes with all 14 ASTC block sizes (ASTC LDR and XUASTC LDR 4x4-12x12).
static bool codec_class_has_block_sizes(codec_class c)
{
    return (c == codec_class::cASTC_LDR) || (c == codec_class::cXUASTC_LDR);
}

// The -formats option's names: the lowercase codec class name, plus "<class>_<W>x<H>" for each block size of the 14-size classes.
static const char* get_codec_class_option_name(codec_class c)
{
    switch (c)
    {
    case codec_class::cETC1S: return "etc1s";
    case codec_class::cUASTC_LDR_4x4: return "uastc_ldr_4x4";
    case codec_class::cUASTC_HDR_4x4: return "uastc_hdr_4x4";
    case codec_class::cASTC_HDR_6x6: return "astc_hdr_6x6";
    case codec_class::cUASTC_HDR_6x6: return "uastc_hdr_6x6i";
    case codec_class::cASTC_LDR: return "astc_ldr";
    case codec_class::cXUASTC_LDR: return "xuastc_ldr";
    case codec_class::cXUBC7: return "xubc7";
    default: break;
    }
    return "?";
}

static std::string get_block_size_option_name(codec_class c, uint32_t block_size_index)
{
    return fmt_string("{}_{}x{}", get_codec_class_option_name(c),
        (uint32_t)astc_helpers::g_astc_block_sizes[block_size_index][0], (uint32_t)astc_helpers::g_astc_block_sizes[block_size_index][1]);
}

// Which formats the artificial test may choose (the -formats option). By default every format is allowed, and choose_artificial_settings() then
// makes exactly the same draws as it would with no filter (the allowed lists are the full ranges, in order).
struct artificial_format_filter
{
    // [class][block size index]; classes without block sizes only use index 0.
    bool m_allowed[(uint32_t)codec_class::cTOTAL][astc_helpers::NUM_ASTC_BLOCK_SIZES];

    std::string m_list; // the -formats argument, empty = no filter

    artificial_format_filter() { set_all(true); }

    void set_all(bool val)
    {
        for (uint32_t c = 0; c < (uint32_t)codec_class::cTOTAL; c++)
            for (uint32_t b = 0; b < astc_helpers::NUM_ASTC_BLOCK_SIZES; b++)
                m_allowed[c][b] = val && (codec_class_has_block_sizes((codec_class)c) || (b == 0));
    }

    bool is_class_allowed(codec_class c) const
    {
        for (uint32_t b = 0; b < astc_helpers::NUM_ASTC_BLOCK_SIZES; b++)
            if (m_allowed[(uint32_t)c][b])
                return true;
        return false;
    }

    // The valid names, for error messages.
    static std::string get_valid_names()
    {
        std::string s;
        for (uint32_t c = 0; c < (uint32_t)codec_class::cTOTAL; c++)
        {
            if (s.size())
                s += ", ";
            s += get_codec_class_option_name((codec_class)c);
        }

        for (uint32_t c = 0; c < (uint32_t)codec_class::cTOTAL; c++)
        {
            if (!codec_class_has_block_sizes((codec_class)c))
                continue;

            for (uint32_t b = 0; b < astc_helpers::NUM_ASTC_BLOCK_SIZES; b++)
                s += ", " + get_block_size_option_name((codec_class)c, b);
        }
        return s;
    }

    // Parses a comma-separated list of names (the allowed set is their union). On failure returns false with an error message.
    bool parse(const char* pList, std::string& err)
    {
        set_all(false);
        m_list = pList;

        if (!*pList)
        {
            err = "-formats: the format list is empty";
            return false;
        }

        std::string list(pList);
        size_t pos = 0;
        for (;;)
        {
            const size_t comma = list.find(',', pos);
            const std::string name(list.substr(pos, (comma == std::string::npos) ? std::string::npos : (comma - pos)));

            if (!add_name(name))
            {
                err = name.size() ? ("-formats: unknown format name \"" + name + "\"") : std::string("-formats: empty format name in the list");
                return false;
            }

            if (comma == std::string::npos)
                break;
            pos = comma + 1;
        }

        return true;
    }

private:
    bool add_name(const std::string& name)
    {
        for (uint32_t c = 0; c < (uint32_t)codec_class::cTOTAL; c++)
        {
            if (name == get_codec_class_option_name((codec_class)c))
            {
                for (uint32_t b = 0; b < astc_helpers::NUM_ASTC_BLOCK_SIZES; b++)
                    m_allowed[c][b] = codec_class_has_block_sizes((codec_class)c) || (b == 0);
                return true;
            }

            if (!codec_class_has_block_sizes((codec_class)c))
                continue;

            for (uint32_t b = 0; b < astc_helpers::NUM_ASTC_BLOCK_SIZES; b++)
            {
                if (name == get_block_size_option_name((codec_class)c, b))
                {
                    m_allowed[c][b] = true;
                    return true;
                }
            }
        }
        return false;
    }
};

static const char* get_tex_type_name(basist::basis_texture_type t)
{
    switch (t)
    {
    case basist::basis_texture_type::cBASISTexType2D: return "2D";
    case basist::basis_texture_type::cBASISTexType2DArray: return "2D_array";
    case basist::basis_texture_type::cBASISTexTypeCubemapArray: return "cubemap_array";
    case basist::basis_texture_type::cBASISTexTypeVideoFrames: return "video_frames";
    default: break;
    }
    return "?";
}

static const char* get_comp_error_name(basis_compressor::error_code ec)
{
    switch (ec)
    {
    case basis_compressor::cECSuccess: return "cECSuccess";
    case basis_compressor::cECFailedInitializing: return "cECFailedInitializing";
    case basis_compressor::cECFailedReadingSourceImages: return "cECFailedReadingSourceImages";
    case basis_compressor::cECFailedValidating: return "cECFailedValidating";
    case basis_compressor::cECFailedEncodeUASTC: return "cECFailedEncodeUASTC";
    case basis_compressor::cECFailedFrontEnd: return "cECFailedFrontEnd";
    case basis_compressor::cECFailedFrontendExtract: return "cECFailedFrontendExtract";
    case basis_compressor::cECFailedBackend: return "cECFailedBackend";
    case basis_compressor::cECFailedCreateBasisFile: return "cECFailedCreateBasisFile";
    case basis_compressor::cECFailedWritingOutput: return "cECFailedWritingOutput";
    case basis_compressor::cECFailedUASTCRDOPostProcess: return "cECFailedUASTCRDOPostProcess";
    case basis_compressor::cECFailedCreateKTX2File: return "cECFailedCreateKTX2File";
    case basis_compressor::cECFailedInvalidParameters: return "cECFailedInvalidParameters";
    default: break;
    }
    return "?";
}

// Picks a random image dimension: mostly small/medium, sometimes tiny (1-16, odd sizes, smaller than a block) or large.
static uint32_t choose_artificial_dim(test_rand& rnd, bool allow_large)
{
    const int r = rnd.irand(0, 99);
    if (r < 12)
        return rnd.irand(1, 16);
    if ((r < 45) || (!allow_large))
        return rnd.irand(17, 256);
    if (r < 75)
        return rnd.irand(257, 640);
    return rnd.irand(641, 1024);
}

// Picks an LRDO level [0,100] for the formats that support LRDO: 0 (off) 15% of the time, the endpoints 1 and 100 5% each, otherwise uniform [1,100].
static uint32_t choose_lrdo_level(test_rand& rnd)
{
    const int r = rnd.irand(0, 99);
    if (r < 15)
        return 0;
    if (r < 20)
        return 1;
    if (r < 25)
        return 100;
    return rnd.irand(1, 100);
}

// Picks the LRDO level [0,100] for plain ASTC LDR 4x4-12x12's LZ RDO stage: 0 (off) 25% of the time; otherwise a nonzero level, the endpoints
// 1 and 100 5% each, else uniform [1,100].
static uint32_t choose_astc_ldr_lz_rdo_level(test_rand& rnd)
{
    const int r = rnd.irand(0, 99);
    if (r < 25)
        return 0;
    if (r < 30)
        return 1;
    if (r < 35)
        return 100;
    return rnd.irand(1, 100);
}

// Randomly chooses the format, texture type, dimensions, mipmaps and every codec setting of one artificial test iteration.
// Every format the encoder supports (basis_tex_format_is_encodable()) can be chosen.
// filter limits the formats (-formats); with every format allowed (the default) the draws are exactly those of an unfiltered choice.
static void choose_artificial_settings(test_rand& rnd, const artificial_format_filter& filter, artificial_settings& s)
{
    // Choose a random allowed codec class, then a random allowed block size within it (of the 14 ASTC block sizes for ASTC LDR and XUASTC LDR).
    codec_class allowed_classes[(uint32_t)codec_class::cTOTAL];
    uint32_t num_allowed_classes = 0;
    for (uint32_t c = 0; c < (uint32_t)codec_class::cTOTAL; c++)
        if (filter.is_class_allowed((codec_class)c))
            allowed_classes[num_allowed_classes++] = (codec_class)c;

    assert(num_allowed_classes);
    s.m_codec_class = allowed_classes[rnd.irand(0, (int)num_allowed_classes - 1)];

    uint32_t allowed_block_sizes[astc_helpers::NUM_ASTC_BLOCK_SIZES];
    uint32_t num_allowed_block_sizes = 0;
    for (uint32_t b = 0; b < astc_helpers::NUM_ASTC_BLOCK_SIZES; b++)
        if (filter.m_allowed[(uint32_t)s.m_codec_class][b])
            allowed_block_sizes[num_allowed_block_sizes++] = b;

    switch (s.m_codec_class)
    {
    case codec_class::cETC1S: s.m_fmt = basist::basis_tex_format::cETC1S; break;
    case codec_class::cUASTC_LDR_4x4: s.m_fmt = basist::basis_tex_format::cUASTC_LDR_4x4; break;
    case codec_class::cUASTC_HDR_4x4: s.m_fmt = basist::basis_tex_format::cUASTC_HDR_4x4; s.m_hdr = true; break;
    case codec_class::cASTC_HDR_6x6: s.m_fmt = basist::basis_tex_format::cASTC_HDR_6x6; s.m_hdr = true; break;
    case codec_class::cUASTC_HDR_6x6: s.m_fmt = basist::basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE; s.m_hdr = true; break;
    case codec_class::cASTC_LDR:
    {
        // ASTC LDR 4x4-12x12
        const uint32_t block_variant = allowed_block_sizes[rnd.irand(0, (int)num_allowed_block_sizes - 1)];
        s.m_fmt = (basist::basis_tex_format)((uint32_t)basist::basis_tex_format::cASTC_LDR_4x4 + block_variant);
        break;
    }
    case codec_class::cXUASTC_LDR:
    {
        // XUASTC LDR 4x4-12x12
        const uint32_t block_variant = allowed_block_sizes[rnd.irand(0, (int)num_allowed_block_sizes - 1)];
        s.m_fmt = (basist::basis_tex_format)((uint32_t)basist::basis_tex_format::cXUASTC_LDR_4x4 + block_variant);
        s.m_lrdo_format = true;
        break;
    }
    case codec_class::cXUBC7:
    {
        // XUBC7 supercompressed BC7 (always 4x4, LDR)
        s.m_fmt = basist::basis_tex_format::cXUBC7;
        s.m_lrdo_format = true;
        break;
    }
    default:
        assert(0);
        s.m_fmt = basist::basis_tex_format::cETC1S;
        break;
    }

    assert(basis_tex_format_is_encodable(s.m_fmt));

    // Texture type: 2D, 2D array, cubemap array, or texture video. Multi-image types use smaller images to bound the run time.
    const int tex_type_r = rnd.irand(0, 99);
    if (tex_type_r < 55)
    {
        s.m_tex_type = basist::basis_texture_type::cBASISTexType2D;
        s.m_num_images = 1;
    }
    else if (tex_type_r < 70)
    {
        s.m_tex_type = basist::basis_texture_type::cBASISTexType2DArray;
        s.m_num_images = rnd.irand(1, 4);
    }
    else if (tex_type_r < 85)
    {
        s.m_tex_type = basist::basis_texture_type::cBASISTexTypeCubemapArray;
        const uint32_t num_cubemaps = rnd.irand(1, 2);
        s.m_num_images = 6 * num_cubemaps;
    }
    else
    {
        s.m_tex_type = basist::basis_texture_type::cBASISTexTypeVideoFrames;
        s.m_num_images = rnd.irand(1, 4);
    }

    const bool allow_large = (s.m_tex_type == basist::basis_texture_type::cBASISTexType2D);
    s.m_width = choose_artificial_dim(rnd, allow_large);
    s.m_height = choose_artificial_dim(rnd, allow_large);

    // Cubemap faces must be square.
    if (s.m_tex_type == basist::basis_texture_type::cBASISTexTypeCubemapArray)
        s.m_height = s.m_width;

    // HDR alpha is always 1.0, so only LDR formats use alpha.
    s.m_use_a = rnd.bit();
    if (s.m_hdr)
        s.m_use_a = false;

    // Mipmaps
    uint32_t max_mip_levels = 0; // levels after level 0, down to 1x1
    for (uint32_t d = maximum(s.m_width, s.m_height); d > 1; d >>= 1)
        max_mip_levels++;

    const int mip_r = rnd.irand(0, 99);
    if (mip_r < 45)
        s.m_mip_mode = artificial_mip_mode::cNone;
    else if (mip_r < 80)
        s.m_mip_mode = artificial_mip_mode::cGenerate;
    else if (mip_r < 93)
        s.m_mip_mode = artificial_mip_mode::cUserSupplied;
    else
        s.m_mip_mode = artificial_mip_mode::cLegacyExtraImages;

    // Extra source images are mipmap levels only for plain 2D textures (other texture types treat them as layers/faces/frames).
    if ((s.m_mip_mode == artificial_mip_mode::cLegacyExtraImages) && (s.m_tex_type != basist::basis_texture_type::cBASISTexType2D))
        s.m_mip_mode = artificial_mip_mode::cUserSupplied;

    if ((s.m_mip_mode == artificial_mip_mode::cUserSupplied) || (s.m_mip_mode == artificial_mip_mode::cLegacyExtraImages))
    {
        if (!max_mip_levels)
            s.m_mip_mode = artificial_mip_mode::cNone; // 1x1: no levels after level 0
        else
            s.m_num_user_mip_levels = rnd.irand(1, max_mip_levels);
    }

    // Generic flags
    uint64_t flags = cFlagPrintStats | cFlagValidateOutput | cFlagPrintStatus;

    flags |= cFlagDebug;

    if (rnd.bit())
        flags |= cFlagThreaded;

    // Normal map preset (linear, no deblocking/sharpening/ETC1S endpoint+selector RDO); it can't be combined with cFlagSRGB or cFlagForceDeblocking.
    const bool normal_map = rnd.iprob(8);
    if (normal_map)
        flags |= cFlagNormalMap;

    if ((!normal_map) && (rnd.bit()))
        flags |= cFlagSRGB;

    const bool ktx2 = rnd.bit();
    if (ktx2)
    {
        flags |= cFlagKTX2;

        // KTX2 Zstd supercompression (used by the formats that support it, others ignore it)
        if (rnd.bit())
            flags |= cFlagKTX2UASTCSuperCompression;
    }

    if (s.m_mip_mode == artificial_mip_mode::cGenerate)
        flags |= (rnd.bit() ? cFlagGenMipsClamp : cFlagGenMipsWrap);

    if (rnd.iprob(15))
        flags |= cFlagYFlip;

    if (rnd.bit())
        flags |= cFlagREC2020;

    // Texture type
    flags |= ((uint64_t)s.m_tex_type << cFlagTextureTypeShift);

    // ASTC/XUASTC LDR deblocking: default, disabled or forced (other formats ignore these flags)
    const int deblock_r = rnd.irand(0, 99);
    if (deblock_r < 15)
        flags |= cFlagDisableDeblocking;
    else if ((deblock_r < 30) && (!normal_map))
        flags |= cFlagForceDeblocking;

    // Codec specific settings
    float quality = 0.0f;

    switch (s.m_codec_class)
    {
    case codec_class::cETC1S:
    {
        // ETC1S: random quality level [1,255]
        flags |= (uint32_t)rnd.irand(1, 255);
        break;
    }
    case codec_class::cUASTC_LDR_4x4:
    {
        // UASTC LDR 4x4: optional RDO lambda, random effort level
        if (rnd.bit())
            quality = rnd.frand(0.0f, 10.0f);

        flags |= (uint32_t)rnd.irand(cPackUASTCLevelFastest, cPackUASTCLevelVerySlow);
        break;
    }
    case codec_class::cUASTC_HDR_4x4:
    {
        // UASTC HDR 4x4: random effort level
        flags |= (uint32_t)rnd.irand(uastc_hdr_4x4_codec_options::cMinLevel, uastc_hdr_4x4_codec_options::cMaxLevel);
        break;
    }
    case codec_class::cASTC_HDR_6x6:
    case codec_class::cUASTC_HDR_6x6:
    {
        // RDO ASTC HDR 6x6 or UASTC HDR 6x6i: random effort level, optional RDO lambda
        flags |= (uint32_t)rnd.irand(0, astc_6x6_hdr::ASTC_HDR_6X6_MAX_USER_COMP_LEVEL);

        if (rnd.bit())
            quality = rnd.frand(0.0f, 2000.0f);
        break;
    }
    case codec_class::cASTC_LDR:
    {
        // ASTC LDR 4x4-12x12: random effort level (the weight grid DCT and the XUASTC LDR profile don't apply)
        flags |= (uint32_t)rnd.irand(basisu::astc_ldr::EFFORT_LEVEL_MIN, basisu::astc_ldr::EFFORT_LEVEL_MAX);

        // LZ RDO stage (smaller Zstd-compressed output), driven by the unified LRDO level: on about 75% of the time, at a random nonzero level.
        s.m_lz_rdo_level = choose_astc_ldr_lz_rdo_level(rnd);
        if (s.m_lz_rdo_level)
        {
            flags |= basis_lrdo_level_to_flags(s.m_lz_rdo_level);

            // Its rate model follows the file's Zstd level with KTX2 Zstd supercompression (else it assumes level 6). The generic draw above
            // turns Zstd on for half of the KTX2 files; here also turn it on for half of the rest, so most LZ RDO KTX2 files are Zstd'd.
            if ((flags & cFlagKTX2) && (!(flags & cFlagKTX2UASTCSuperCompression)) && (rnd.bit()))
                flags |= cFlagKTX2UASTCSuperCompression;

            // Its strips follow the XUASTC LDR stripe count: sometimes one strip per level.
            if (rnd.iprob(20))
                flags |= cFlagXUASTCLDRNoStripes;
        }
        break;
    }
    case codec_class::cXUASTC_LDR:
    {
        // XUASTC LDR 4x4-12x12: random profile (full arith, hybrid, full ZStd)
        const uint32_t xuastc_ldr_syntax = rnd.irand((uint32_t)astc_ldr::get_first_xuastc_syntax(), (uint32_t)basist::astc_ldr_t::xuastc_ldr_syntax::cFullZStd);
        flags |= (xuastc_ldr_syntax << cFlagXUASTCLDRSyntaxShift);

        // Random effort level
        flags |= (uint32_t)rnd.irand(basisu::astc_ldr::EFFORT_LEVEL_MIN, basisu::astc_ldr::EFFORT_LEVEL_MAX);

        // Random weight grid DCT quality [1,100] (100 = no DCT), sometimes 0 (DCT not used)
        quality = (float)rnd.irand(BASISU_XUASTC_QUALITY_MIN, BASISU_XUASTC_QUALITY_MAX);

        const int q_special = rnd.irand(0, 11);
        if (q_special == 0)
            quality = 0.0f;
        else if (q_special == 1)
            quality = (float)BASISU_XUASTC_QUALITY_MAX;

        // Model priming and stripes opt-outs (including an explicit v2.5-compatible mode: both disabled,
        // matching CLI -xuastc_25_compatible / WebGL setXUASTCLDR25Compatible(true)).
        const int compat_r = rnd.irand(0, 99);
        if (compat_r < 20)
            flags |= (cFlagXUASTCLDRNoModelPriming | cFlagXUASTCLDRNoStripes); // v2.5 compatible (20%)
        else if (compat_r < 35)
            flags |= cFlagXUASTCLDRNoModelPriming; // unprimed + striped (15%)
        else if (compat_r < 50)
            flags |= cFlagXUASTCLDRNoStripes; // primed + unstriped (15%)

        break;
    }
    case codec_class::cXUBC7:
    {
        // XUBC7: random effort [0,10]
        flags |= (uint32_t)rnd.irand(0, 10);

        // Random weight grid DCT quality [1,100], sometimes forced to 0 (not set) or 100
        quality = (float)rnd.irand(1, 100);

        const int q_special = rnd.irand(0, 11);
        if (q_special == 0)
            quality = 0.0f;
        else if (q_special == 1)
            quality = 100.0f;

        // Randomly exercise the BC7 base encoder: bc7f (default) or bc7e_scalar at a random level [0,6]. Packed into the high flag bits: field value
        // 0=bc7f, 1-7=bc7e_scalar level 0-6 (see cFlagXUBC7BaseEncoder*).
        if (rnd.bit())
        {
            const uint32_t bc7e_level = rnd.irand((int)xbc7::BC7E_SCALAR_MIN_LEVEL, (int)xbc7::BC7E_SCALAR_MAX_LEVEL);
            flags |= ((uint64_t)(bc7e_level + 1) << cFlagXUBC7BaseEncoderShift);
        }

        break;
    }
    default:
    {
        assert(0);
        break;
    }
    }

    // LRDO (XUASTC LDR all block sizes, XUBC7): level [0,100], 0 (off) about 15% of the time. Plain ASTC LDR sets its own (LZ RDO) level above; other formats never set it.
    if (s.m_lrdo_format)
    {
        s.m_lrdo_level = choose_lrdo_level(rnd);
        flags |= basis_lrdo_level_to_flags(s.m_lrdo_level);
    }

    // Sometimes use the unified quality [0,100]/effort [0,10] levels (basis_compress2() style), which override the low-level settings above.
    if (rnd.iprob(20))
    {
        if (rnd.iprob(85))
            s.m_unified_quality = rnd.irand(0, 100);

        if (rnd.iprob(85))
            s.m_unified_effort = rnd.irand(0, 10);

        // Old and new style quality control can't be mixed.
        quality = 0.0f;
    }

    s.m_flags = flags;
    s.m_rdo_or_dct_quality = quality;

    // Extra parameters
    basis_compress_extra_params& e = s.m_extra;

    if ((flags & cFlagThreaded) && (rnd.bit()))
        e.m_num_threads = rnd.irand(1, 8);

    if (rnd.iprob(10))
    {
        for (uint32_t c = 0; c < 4; c++)
            e.m_swizzle[c] = (uint8_t)rnd.irand(0, 3);
    }

    if (rnd.iprob(10))
        e.m_force_alpha = true;

    if (s.m_mip_mode == artificial_mip_mode::cGenerate)
    {
        static const char* const s_mip_filters[] = { "box", "tent", "bell", "b-spline", "mitchell", "blackman", "lanczos3", "lanczos4", "lanczos6", "lanczos12",
            "kaiser", "gaussian", "catmullrom", "quadratic_interp", "quadratic_approx", "quadratic_mix" };
        const uint32_t num_mip_filters = (uint32_t)(sizeof(s_mip_filters) / sizeof(s_mip_filters[0]));

        if (rnd.iprob(40))
        {
            const uint32_t filter_index = rnd.irand(0, num_mip_filters - 1);
            e.m_mip_filter = s_mip_filters[filter_index];
        }

        if (rnd.iprob(25))
            e.m_mip_smallest_dimension = rnd.irand(1, 64);

        e.m_mip_renormalize = rnd.iprob(10);
        e.m_mip_fast = rnd.bit();
    }

    if (rnd.iprob(10))
    {
        const uint32_t v = rnd.urand32();
        basist::add_key_value(e.m_key_values, "ArtificialTestKey", fmt_string("{}", v));
    }

    // Makes any image without supplied mip levels divisible by 4 (1 = replicate: pad by duplicating the edge pixels, 2 = resize: resample with tent,
    // 3 = point: nearest-neighbor point-resample); images with supplied levels just get a warning. One random draw per statement (argument evaluation order differs between compilers).
    if (rnd.iprob(15))
    {
        const uint32_t m = rnd.irand(1, (int)ensure_div4_mode::cTotal - 1);
        e.m_ensure_div4_mode = (ensure_div4_mode)m;
    }

    // HDR source image creation
    if (s.m_hdr)
    {
        s.m_hdr_mode = (artificial_hdr_mode)rnd.irand(0, (int)artificial_hdr_mode::cTotal - 1);

        if (s.m_hdr_mode == artificial_hdr_mode::cRandomScale)
        {
            s.m_hdr_scale = rnd.frand(.0000125f, basist::ASTC_HDR_MAX_VAL) / 255.0f;

            // RDO ASTC HDR 6x6/UASTC HDR 6x6i: HDR content uses lambdas ~250-2000 (chosen above)
        }
        else
        {
            s.m_hdr_srgb_to_linear = rnd.iprob(75);
            s.m_hdr_nit_multiplier = rnd.bit() ? LDR_TO_HDR_NITS : rnd.frand(0.5f, 1000.0f);

            if (rnd.iprob(25))
                s.m_hdr_black_bias = rnd.frand(0.0f, 0.49f);

            // RDO ASTC HDR 6x6/UASTC HDR 6x6i: upconverted LDR/SDR content uses larger lambdas (~1000-10000)
            if (s.m_rdo_or_dct_quality > 0.0f)
                s.m_rdo_or_dct_quality *= 5.0f;
        }
    }
}

// One line describing every chosen setting, printed per iteration and per failure.
static std::string describe_artificial_settings(const artificial_settings& s)
{
    std::string str(fmt_string("fmt={} ({}, basis_tex_format {}) tex_type={} images={} dim={}x{} use_a={} ",
        basist::basis_get_tex_format_name(s.m_fmt), get_codec_class_name(s.m_codec_class), (uint32_t)s.m_fmt,
        get_tex_type_name(s.m_tex_type), s.m_num_images, s.m_width, s.m_height, s.m_use_a));

    static const char* const s_mip_mode_names[] = { "none", "generate", "user_supplied", "legacy_extra_images" };
    str += fmt_string("mips={} user_mip_levels={} ", s_mip_mode_names[(uint32_t)s.m_mip_mode], s.m_num_user_mip_levels);

    const uint64_t f = s.m_flags;
    str += string_format("flags=0x%llX low8=%u ", (unsigned long long)f, (uint32_t)(f & 255));
    str += fmt_string("threaded={} srgb={} normal_map={} ktx2={} zstd={} yflip={} rec2020={} gen_mips={} ",
        (f & cFlagThreaded) != 0, (f & cFlagSRGB) != 0, (f & cFlagNormalMap) != 0, (f & cFlagKTX2) != 0, (f & cFlagKTX2UASTCSuperCompression) != 0,
        (f & cFlagYFlip) != 0, (f & cFlagREC2020) != 0, (f & cFlagGenMipsWrap) ? "wrap" : ((f & cFlagGenMipsClamp) ? "clamp" : "off"));
    str += fmt_string("deblock={} ", (f & cFlagDisableDeblocking) ? "disabled" : ((f & cFlagForceDeblocking) ? "forced" : "default"));

    if (s.m_codec_class == codec_class::cXUASTC_LDR)
    {
        const uint32_t xuastc_syntax = (uint32_t)((f >> cFlagXUASTCLDRSyntaxShift) & cFlagXUASTCLDRSyntaxMask);
        const bool no_priming = (f & cFlagXUASTCLDRNoModelPriming) != 0;
        const bool no_stripes = (f & cFlagXUASTCLDRNoStripes) != 0;
        const bool v25_compat = no_stripes && (no_priming || (xuastc_syntax == (uint32_t)basist::astc_ldr_t::xuastc_ldr_syntax::cFullZStd));
        str += fmt_string("xuastc_syntax={} no_priming={} no_stripes={} v25_compat={} ", xuastc_syntax, no_priming, no_stripes, v25_compat);
    }

    if (s.m_codec_class == codec_class::cXUBC7)
    {
        const uint32_t base_enc = (uint32_t)((f >> cFlagXUBC7BaseEncoderShift) & cFlagXUBC7BaseEncoderMask);
        if (base_enc)
            str += fmt_string("xubc7_base=bc7e_scalar level {} ", base_enc - 1);
        else
            str += "xubc7_base=bc7f ";
    }

    if (s.m_lrdo_format)
        str += fmt_string("lrdo_level={} ", s.m_lrdo_level);

    if (s.m_codec_class == codec_class::cASTC_LDR)
        str += fmt_string("lz_rdo_level={} no_stripes={} ", s.m_lz_rdo_level, (f & cFlagXUASTCLDRNoStripes) != 0);

    str += string_format("rdo_or_dct_quality=%.9g unified_quality=%i unified_effort=%i ", s.m_rdo_or_dct_quality, s.m_unified_quality, s.m_unified_effort);

    if (s.m_hdr)
    {
        if (s.m_hdr_mode == artificial_hdr_mode::cRandomScale)
            str += string_format("hdr=random_scale scale=%.9g ", s.m_hdr_scale);
        else
            str += string_format("hdr=upconvert srgb_to_linear=%u nit_mult=%.9g black_bias=%.9g ", (uint32_t)s.m_hdr_srgb_to_linear, s.m_hdr_nit_multiplier, s.m_hdr_black_bias);
    }

    const basis_compress_extra_params& e = s.m_extra;
    str += fmt_string("threads={} swizzle={}{}{}{} force_alpha={} mip_filter={} mip_smallest={} mip_renorm={} mip_fast={} key_values={} ensure_div4={}",
        e.m_num_threads, (uint32_t)e.m_swizzle[0], (uint32_t)e.m_swizzle[1], (uint32_t)e.m_swizzle[2], (uint32_t)e.m_swizzle[3], e.m_force_alpha,
        e.m_mip_filter.size() ? e.m_mip_filter.c_str() : "default", e.m_mip_smallest_dimension, e.m_mip_renormalize, e.m_mip_fast, e.m_key_values.size_u32(),
        (uint32_t)e.m_ensure_div4_mode);

    return str;
}

static color_rgba random_color(test_rand& rnd, bool use_a)
{
    color_rgba c;
    c.r = rnd.byte();
    c.g = rnd.byte();
    c.b = rnd.byte();
    c.a = use_a ? rnd.byte() : 255;
    return c;
}

static color_rgba random_tri_color(test_rand& rnd)
{
    color_rgba c;
    c.r = (uint8_t)rnd.irand(100, 255);
    c.g = (uint8_t)rnd.irand(100, 255);
    c.b = (uint8_t)rnd.irand(100, 255);
    c.a = (uint8_t)rnd.irand(1, 255);
    return c;
}

// Creates a random LDR test image: random fills, lines, circles, text, gradients/noise boxes, textured triangles from real images, random alpha, warping.
static void create_artificial_ldr_image(test_rand& rnd, uint32_t w, uint32_t h, bool use_a, const image* pTest_images, uint32_t num_images, image& src_img)
{
    src_img.resize(w, h, w, random_color(rnd, use_a));

    if (rnd.irand(0, 7) >= 1)
    {
        const uint32_t nt = rnd.irand(0, 1000);

        for (uint32_t k = 0; k < nt; k++)
        {
            const color_rgba c(random_color(rnd, use_a));

            uint32_t r = rnd.irand(0, 25);
            if (r == 0)
            {
                uint32_t xs = rnd.irand(0, w - 1);
                uint32_t xe = rnd.irand(0, w - 1);
                if (xs > xe)
                    std::swap(xs, xe);

                uint32_t ys = rnd.irand(0, h - 1);
                uint32_t ye = rnd.irand(0, h - 1);
                if (ys > ye)
                    std::swap(ys, ye);

                src_img.fill_box(xs, ys, xe - xs + 1, ye - ys + 1, c);
            }
            else if (r <= 5)
            {
                uint32_t xs = rnd.irand(0, w - 1);
                uint32_t xe = rnd.irand(0, w - 1);

                uint32_t ys = rnd.irand(0, h - 1);
                uint32_t ye = rnd.irand(0, h - 1);

                basisu::draw_line(src_img, xs, ys, xe, ye, c);
            }
            else if (r == 6)
            {
                uint32_t cx = rnd.irand(0, w - 1);
                uint32_t cy = rnd.irand(0, h - 1);
                uint32_t ra = rnd.irand(0, 100);

                basisu::draw_circle(src_img, cx, cy, ra, c);
            }
            else if (r < 10)
            {
                uint32_t x = rnd.irand(0, w - 1);
                uint32_t y = rnd.irand(0, h - 1);
                uint32_t sx = rnd.irand(1, 3);
                uint32_t sy = rnd.irand(1, 3);

                uint32_t l = rnd.irand(1, 10);

                char buf[32] = {};
                for (uint32_t j = 0; j < l; j++)
                    buf[j] = (char)rnd.irand(32, 127);

                const bool alpha_only = rnd.bit();
                src_img.debug_text(x, y, sx, sy, c, nullptr, alpha_only, "%s", buf);
            }
            else if (r < 12)
            {
                uint32_t xs = rnd.irand(0, w - 1);
                uint32_t ys = rnd.irand(0, h - 1);

                uint32_t xl = rnd.irand(1, 100);
                uint32_t yl = rnd.irand(1, 100);

                uint32_t xe = minimum<int>(xs + xl - 1, w - 1);
                uint32_t ye = minimum<int>(ys + yl - 1, h - 1);

                color_rgba cols[4];
                cols[0] = c;
                for (uint32_t j = 1; j < 4; j++)
                    cols[j] = random_color(rnd, use_a);

                const bool a_only = rnd.bit();
                const bool rgb_only = rnd.bit();
                const bool noise_flag = rnd.irand(0, 9) == 0;

                for (uint32_t y = ys; y <= ye; y++)
                {
                    float fy = (ye != ys) ? (float(y - ys) / float(ye - ys)) : 0;

                    for (uint32_t x = xs; x <= xe; x++)
                    {
                        float fx = (xe != xs) ? (float(x - xs) / float(xe - xs)) : 0;

                        color_rgba q;
                        if (noise_flag)
                        {
                            for (uint32_t j = 0; j < 4; j++)
                                q[j] = rnd.byte();
                        }
                        else
                        {
                            for (uint32_t j = 0; j < 4; j++)
                            {
                                float lx0 = lerp((float)cols[0][j], (float)cols[1][j], fx);
                                float lx1 = lerp((float)cols[2][j], (float)cols[3][j], fx);

                                int ly = (int)std::round(lerp(lx0, lx1, fy));

                                q[j] = (uint8_t)clamp(ly, 0, 255);
                            }
                        }

                        if (a_only)
                            src_img(x, y).a = q.a;
                        else if (rgb_only)
                        {
                            src_img(x, y).r = q.r;
                            src_img(x, y).g = q.g;
                            src_img(x, y).b = q.b;
                        }
                        else
                            src_img(x, y) = q;
                    } // x
                } // y
            }
            else if ((r < 20) && (num_images))
            {
                uint32_t image_index = rnd.irand(0, num_images - 1);

                const image& img = pTest_images[image_index];
                if (img.get_width())
                {
                    float tw = (float)rnd.irand(1, minimum<int>(128, img.get_width()));
                    float th = (float)rnd.irand(1, minimum<int>(128, img.get_height()));

                    float u = (float)rnd.irand(0, img.get_width() - (int)tw);
                    float v = (float)rnd.irand(0, img.get_height() - (int)th);

                    u /= (float)img.get_width();
                    v /= (float)img.get_height();

                    tw /= (float)img.get_width();
                    th /= (float)img.get_height();

                    float dx = (float)rnd.irand(0, src_img.get_width() - 1);
                    float dy = (float)rnd.irand(0, src_img.get_height() - 1);

                    float dw = (float)rnd.irand(1, minimum<int>(256, img.get_width()));
                    float dh = (float)rnd.irand(1, minimum<int>(256, img.get_height()));

                    tri2 tri;
                    tri.p0.set(dx, dy);
                    tri.t0.set(u, v);

                    tri.p1.set(dx + dw, dy);
                    tri.t1.set(u + tw, v);

                    tri.p2.set(dx + dw, dy + dh);
                    tri.t2.set(u + tw, v + th);

                    bool alpha_blend = rnd.bit();

                    if (alpha_blend)
                    {
                        tri.c0 = random_tri_color(rnd);
                        tri.c1 = random_tri_color(rnd);
                        tri.c2 = random_tri_color(rnd);
                    }
                    else
                    {
                        tri.c0 = g_white_color;
                        tri.c1 = g_white_color;
                        tri.c2 = g_white_color;
                    }

                    draw_tri2(src_img, &img, tri, alpha_blend);

                    tri.p0.set(dx, dy);
                    tri.t0.set(u, v);

                    tri.p1.set(dx + dw, dy + dh);
                    tri.t1.set(u + tw, v + th);
                    tri.c1 = tri.c2;

                    tri.p2.set(dx, dy + dh);
                    tri.t2.set(u, v + th);
                    tri.c2 = random_tri_color(rnd);

                    draw_tri2(src_img, &img, tri, alpha_blend);
                }
            }
            else
            {
                const uint32_t x = rnd.irand(0, w - 1);
                const uint32_t y = rnd.irand(0, h - 1);
                src_img(x, y) = c;
            }
        }
    }

    if ((use_a) && (rnd.irand(0, 3) >= 2))
    {
        const uint32_t nt = rnd.irand(0, 1000);

        for (uint32_t k = 0; k < nt; k++)
        {
            const uint32_t x = rnd.irand(0, w - 1);
            const uint32_t y = rnd.irand(0, h - 1);
            src_img(x, y).a = rnd.byte();
        }
    }

    if (rnd.bit())
    {
        int gridX = rnd.irand(8, 24);
        int gridY = rnd.irand(8, 24);
        float maxOffset = rnd.frand(0.0f, (float)maximum(gridX, gridY));

        image tmp_img;
        wrap_image(src_img, tmp_img, gridX, gridY, maxOffset, true, rnd);
        src_img.swap(tmp_img);
    }

    if (!use_a)
    {
        for (uint32_t y = 0; y < h; y++)
            for (uint32_t x = 0; x < w; x++)
                src_img(x, y).a = 255;
    }
}

// 2x2 box filter downsample to max(1, w/2) x max(1, h/2) (clamped at odd edges), for user-supplied mipmap levels.
static void downsample_2x(const image& src, image& dst)
{
    const uint32_t sw = src.get_width(), sh = src.get_height();
    const uint32_t dw = maximum<uint32_t>(1, sw >> 1), dh = maximum<uint32_t>(1, sh >> 1);

    dst.resize(dw, dh);

    for (uint32_t y = 0; y < dh; y++)
    {
        const uint32_t y0 = minimum(y * 2, sh - 1), y1 = minimum(y * 2 + 1, sh - 1);

        for (uint32_t x = 0; x < dw; x++)
        {
            const uint32_t x0 = minimum(x * 2, sw - 1), x1 = minimum(x * 2 + 1, sw - 1);

            color_rgba& d = dst(x, y);
            for (uint32_t c = 0; c < 4; c++)
                d[c] = (uint8_t)((src(x0, y0)[c] + src(x1, y0)[c] + src(x0, y1)[c] + src(x1, y1)[c] + 2) >> 2);
        }
    }
}

static void convert_artificial_ldr_to_hdr(const artificial_settings& s, const image& ldr_img, imagef& hdr_img)
{
    if (s.m_hdr_mode == artificial_hdr_mode::cUpconvert)
    {
        convert_ldr_to_hdr_image(hdr_img, ldr_img, s.m_hdr_srgb_to_linear, s.m_hdr_nit_multiplier, s.m_hdr_black_bias);
    }
    else
    {
        hdr_img.resize(ldr_img.get_width(), ldr_img.get_height());

        for (uint32_t y = 0; y < ldr_img.get_height(); y++)
        {
            for (uint32_t x = 0; x < ldr_img.get_width(); x++)
            {
                hdr_img(x, y)[0] = (float)ldr_img(x, y).r * s.m_hdr_scale;
                hdr_img(x, y)[1] = (float)ldr_img(x, y).g * s.m_hdr_scale;
                hdr_img(x, y)[2] = (float)ldr_img(x, y).b * s.m_hdr_scale;
            }
        }
    }

    // HDR alpha is always 1.0
    for (uint32_t y = 0; y < hdr_img.get_height(); y++)
        for (uint32_t x = 0; x < hdr_img.get_width(); x++)
            hdr_img(x, y)[3] = 1.0f;
}

// The total compressor thread count basis_compress_internal() uses for these settings on this machine.
static uint32_t resolve_artificial_comp_threads(const artificial_settings& s)
{
    if (!(s.m_flags & cFlagThreaded))
        return 1;

    if (s.m_extra.m_num_threads)
        return minimum<uint32_t>(s.m_extra.m_num_threads, cMaxCompressThreads);

    return maximum<uint32_t>(1, get_num_hardware_threads());
}

// FNV-1a hash of the source images, printed per iteration to check that a seed builds the same images on every platform.
static uint32_t hash_ldr_images(const basisu::vector<image>& imgs, const basisu::vector< basisu::vector<image> >& mips)
{
    uint32_t hash = 2166136261U;

    auto hash_image = [&hash](const image& img)
    {
        for (uint32_t y = 0; y < img.get_height(); y++)
        {
            for (uint32_t x = 0; x < img.get_width(); x++)
            {
                for (uint32_t c = 0; c < 4; c++)
                {
                    hash ^= img(x, y)[c];
                    hash *= 16777619U;
                }
            }
        }
    };

    for (uint32_t i = 0; i < imgs.size(); i++)
        hash_image(imgs[i]);

    for (uint32_t i = 0; i < mips.size(); i++)
        for (uint32_t j = 0; j < mips[i].size(); j++)
            hash_image(mips[i][j]);

    return hash;
}

// The artificial test: builds random images (random pieces of real images stitched together, scribbles, random sizes, mipmaps, arrays, cubemaps,
// video frames) and compresses them with random formats and settings, validating each output (cFlagValidateOutput, plus a multithreaded vs. single
// threaded transcode of every .KTX2 file). Iteration i uses seed (base_seed + i). The main point of this test is to exercise lots of internal code paths.
// Returns false if any iteration failed (or the test images couldn't be loaded).
bool random_compress_test(uint32_t num_iterations = ARTIFICIAL_TEST_DEFAULT_ITERATIONS, uint32_t base_seed = ARTIFICIAL_TEST_DEFAULT_SEED,
    const artificial_format_filter& filter = artificial_format_filter())
{
    fmt_printf("Artificial random compression test: {} iterations, base seed {}\n", num_iterations, base_seed);

    // The replay command needs the same -formats list (it changes the draws).
    const std::string replay_formats(filter.m_list.size() ? (" -formats " + filter.m_list) : std::string());
    if (filter.m_list.size())
        fmt_printf("Format filter: -formats {}\n", filter.m_list);

    const uint32_t num_images = 18;
    image test_images[num_images + 1];

    for (uint32_t i = 0; i < num_images; i++)
    {
        if (!load_png(fmt_string("../test_files/kodim{02}.png", 1 + i).c_str(), test_images[i]))
        {
            fmt_error_printf("Failed loading a PNG file from ../test_files!\n");
            return false;
        }
    }

    test_rand rnd;

    struct result
    {
        uint32_t m_seed;
        basist::basis_tex_format m_fmt;
        float m_psnr1;
        float m_psnr2;
    };
    basisu::vector<result> results;

    struct failure
    {
        uint32_t m_iteration; // 1-based
        uint32_t m_seed;
        uint32_t m_comp_threads;
        std::string m_settings;
        std::string m_error;
    };
    basisu::vector<failure> failures;

    for (uint32_t i = 0; i < num_iterations; i++)
    {
        const uint32_t seed = base_seed + i;

        fmt_printf("------------------------------ Iteration {} of {}, Seed: {}\n", i + 1, num_iterations, seed);
        rnd.seed(seed);

        // Choose every setting first (then build the images), so the settings line can be printed before anything that might crash.
        artificial_settings s;
        choose_artificial_settings(rnd, filter, s);

        const std::string settings_desc(describe_artificial_settings(s));
        fmt_printf("Settings: seed={} {}\n", seed, settings_desc);

        // The compressor thread count this machine resolves the settings to (a failure that depends on it needs the same count to replay).
        // Printed on its own line, so the Settings lines stay identical across machines.
        const uint32_t comp_threads = resolve_artificial_comp_threads(s);
        fmt_printf("Compressor threads: {}\n", comp_threads);

        // Create the random LDR source images (one per layer/face/frame), and their user-supplied mipmap levels.
        basisu::vector<image> ldr_images(s.m_num_images);
        basisu::vector< basisu::vector<image> > ldr_mips;

        for (uint32_t img_index = 0; img_index < s.m_num_images; img_index++)
            create_artificial_ldr_image(rnd, s.m_width, s.m_height, s.m_use_a, test_images, num_images, ldr_images[img_index]);

        if (s.m_num_user_mip_levels)
        {
            ldr_mips.resize(s.m_num_images);

            for (uint32_t img_index = 0; img_index < s.m_num_images; img_index++)
            {
                ldr_mips[img_index].resize(s.m_num_user_mip_levels);

                for (uint32_t l = 0; l < s.m_num_user_mip_levels; l++)
                    downsample_2x(l ? ldr_mips[img_index][l - 1] : ldr_images[img_index], ldr_mips[img_index][l]);
            }
        }

        fmt_printf("Source images: {}, has alpha: {}, hash: {}\n", ldr_images.size_u32(), ldr_images[0].has_alpha(), hash_ldr_images(ldr_images, ldr_mips));

        //save_png("test.png", ldr_images[0]);

        basis_compress_extra_params extra(s.m_extra);

        basisu::vector<image> comp_ldr_images;
        basisu::vector<imagef> comp_hdr_images;

        if (s.m_hdr)
        {
            for (uint32_t img_index = 0; img_index < s.m_num_images; img_index++)
            {
                imagef hdr_img;
                convert_artificial_ldr_to_hdr(s, ldr_images[img_index], hdr_img);
                comp_hdr_images.push_back(hdr_img);
            }

            if (s.m_mip_mode == artificial_mip_mode::cUserSupplied)
            {
                extra.m_mip_images_hdr.resize(s.m_num_images);
                for (uint32_t img_index = 0; img_index < s.m_num_images; img_index++)
                {
                    extra.m_mip_images_hdr[img_index].resize(s.m_num_user_mip_levels);
                    for (uint32_t l = 0; l < s.m_num_user_mip_levels; l++)
                        convert_artificial_ldr_to_hdr(s, ldr_mips[img_index][l], extra.m_mip_images_hdr[img_index][l]);
                }
            }
            else if (s.m_mip_mode == artificial_mip_mode::cLegacyExtraImages)
            {
                for (uint32_t l = 0; l < s.m_num_user_mip_levels; l++)
                {
                    imagef hdr_img;
                    convert_artificial_ldr_to_hdr(s, ldr_mips[0][l], hdr_img);
                    comp_hdr_images.push_back(hdr_img);
                }
            }

            //write_exr("test.exr", comp_hdr_images[0], 3, 0);
        }
        else
        {
            comp_ldr_images = ldr_images;

            if (s.m_mip_mode == artificial_mip_mode::cUserSupplied)
            {
                extra.m_mip_images = ldr_mips;
            }
            else if (s.m_mip_mode == artificial_mip_mode::cLegacyExtraImages)
            {
                for (uint32_t l = 0; l < s.m_num_user_mip_levels; l++)
                    comp_ldr_images.push_back(ldr_mips[0][l]);
            }
        }

        size_t comp_size = 0;
        image_stats stats;
        basis_compressor::error_code ec = basis_compressor::cECSuccess;

        void* pComp_data = basisu::basis_compress_internal(s.m_fmt,
            s.m_hdr ? nullptr : &comp_ldr_images, s.m_hdr ? &comp_hdr_images : nullptr,
            s.m_flags, s.m_rdo_or_dct_quality, &comp_size, &stats,
            s.m_unified_quality, s.m_unified_effort, &ec, &extra);

        if (!pComp_data)
        {
            const std::string err(fmt_string("basis_compress_internal() failed: error code {} ({})", (uint32_t)ec, get_comp_error_name(ec)));
            fflush(stdout);
            fmt_error_printf("Iteration {} (seed {}) failed: {}\n", i + 1, seed, err);
            failures.push_back(failure{ i + 1, seed, comp_threads, settings_desc, err });
            continue;
        }

        // For .KTX2 files: also transcode the entire texture ourselves with multithreaded transcoding enabled.
        if (s.m_flags & cFlagKTX2)
        {
            if (!transcode_ktx2_threaded_test(rnd, pComp_data, comp_size))
            {
                basisu::basis_free_data(pComp_data);

                const std::string err("transcode_ktx2_threaded_test() failed");
                fflush(stdout);
                fmt_error_printf("Iteration {} (seed {}) failed: {}\n", i + 1, seed, err);
                failures.push_back(failure{ i + 1, seed, comp_threads, settings_desc, err });
                continue;
            }
        }

        basisu::basis_free_data(pComp_data);

        const float psnr1 = stats.m_basis_rgba_avg_psnr ? stats.m_basis_rgba_avg_psnr : stats.m_basis_rgb_avg_psnr;
        const float psnr2 = stats.m_bc7_rgba_avg_psnr ? stats.m_bc7_rgba_avg_psnr : stats.m_basis_rgb_avg_bc6h_psnr;

        results.push_back(result{ seed, s.m_fmt, psnr1, psnr2 });

    } // i

    printf("PSNR Results:\n");

    for (uint32_t i = 0; i < results.size(); i++)
        fmt_printf("{},{},{},{}\n", results[i].m_seed, (uint32_t)results[i].m_fmt, results[i].m_psnr1, results[i].m_psnr2);

    printf("\n");

    for (uint32_t i = 0; i < results.size(); i++)
        fmt_printf("seed={} tex_mode={}, psnr1={}, psnr2={}\n", results[i].m_seed, (uint32_t)results[i].m_fmt, results[i].m_psnr1, results[i].m_psnr2);

    // Success here is not failing, and essentially not crashing or asserting or SAN'ing.
    // The failure details and the summary go to stdout (so a "| tee" of stdout keeps them), and each failure is also reported on stderr.
    for (uint32_t i = 0; i < failures.size(); i++)
    {
        const failure& f = failures[i];

        fmt_printf("Failed iteration {} of {}, seed {}, compressor threads {}: {}\n  Settings: {}\n  Replay: example -artificial 1 -seed {}{}\n",
            f.m_iteration, num_iterations, f.m_seed, f.m_comp_threads, f.m_error, f.m_settings, f.m_seed, replay_formats);

        fflush(stdout);
        fmt_error_printf("Artificial test iteration {} (seed {}) failed: {} (replay: example -artificial 1 -seed {}{})\n", f.m_iteration, f.m_seed, f.m_error, f.m_seed, replay_formats);
    }

    fmt_printf("Artificial test summary: iterations: {}, passed: {}, failed: {}, base seed: {}\n",
        num_iterations, num_iterations - failures.size_u32(), failures.size_u32(), base_seed);
    fflush(stdout);

    if (failures.size())
        return false;

    printf("Success\n");

    return true;
}

static bool test_compress_etc1s()
{
    printf("test_compress_etc1s:\n");

    const uint32_t W = 256, H = 256;

    image img(W, H);
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++)
            img(x, y).set(((x ^ y) & 1) ? 255 : 0);

    basis_compressor_params params;

    // Set the format to ETC1S using the recommended unified method.
    params.set_format_mode_and_quality_effort(basist::basis_tex_format::cETC1S, 75, 3);

    // Input is sRGB
    params.set_srgb_options(true);

    // Provide the HDR source image.
    params.m_source_images.push_back(img);

    // Enable debug/status output and statistics.
    params.m_debug = true;
    params.m_status_output = true;
    params.m_compute_stats = true;

    // Write a .KTX2 file to disk.
    params.m_create_ktx2_file = true;
    params.m_write_output_basis_or_ktx2_files = true;
    params.m_out_filename = "test_etc1s.ktx2";

    // Create a job pool. A job pool MUST always be created, even if threading is disabled.
    // num_total_threads is the TOTAL thread count: 1 = calling thread only, 7 = calling thread + 6 extra.
    const uint32_t NUM_THREADS = get_example_num_threads(7);
    job_pool jp(NUM_THREADS);
    params.m_pJob_pool = &jp;
    params.m_multithreading = true;

    // Initialize and run the compressor.
    basis_compressor comp;
    if (!comp.init(params))
        return false;

    basisu::basis_compressor::error_code ec = comp.process();
    if (ec != basisu::basis_compressor::cECSuccess)
        return false;

    return true;
}

static bool test_compress_uastc_ldr_4x4()
{
    printf("test_compress_uastc_ldr_4x4:\n");

    const uint32_t W = 256, H = 256;

    image img(W, H);
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++)
            img(x, y).set(((x ^ y) & 1) ? 255 : 0);

    basis_compressor_params params;

    // Set the format to UASTC LDR 4x4 using the recommended unified method.
    params.set_format_mode_and_quality_effort(basist::basis_tex_format::cUASTC_LDR_4x4, 75, 3);

    // Input is sRGB
    params.set_srgb_options(true);

    // Provide the HDR source image.
    params.m_source_images.push_back(img);

    // Enable debug/status output and statistics.
    params.m_debug = true;
    params.m_status_output = true;
    params.m_compute_stats = true;

    // Write a .KTX2 file to disk.
    params.m_create_ktx2_file = true;
    params.m_write_output_basis_or_ktx2_files = true;
    params.m_out_filename = "test_uastc_ldr_4x4.ktx2";

    // Create a job pool. A job pool MUST always be created, even if threading is disabled.
    // num_total_threads is the TOTAL thread count: 1 = calling thread only, 7 = calling thread + 6 extra.
    const uint32_t NUM_THREADS = get_example_num_threads(7);
    job_pool jp(NUM_THREADS);
    params.m_pJob_pool = &jp;
    params.m_multithreading = true;

    // Initialize and run the compressor.
    basis_compressor comp;
    if (!comp.init(params))
        return false;

    basisu::basis_compressor::error_code ec = comp.process();
    if (ec != basisu::basis_compressor::cECSuccess)
        return false;

    return true;
}

static bool test_compress_uastc_hdr_4x4()
{
    printf("test_compress_uastc_hdr_4x4:\n");

    const uint32_t W = 256, H = 256;

    imagef img(W, H);
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++)
            img(x, y).set(((x ^ y) & 1) ? basist::ASTC_HDR_MAX_VAL : 1000.0f);

    basis_compressor_params params;

    // Set the format to UASTC HDR 4x4 using the recommended unified method.
    params.set_format_mode_and_quality_effort(basist::basis_tex_format::cUASTC_HDR_4x4, 100, 8);

    // This sets the low-level UASTC HDR 4x4 codec quality level directly (overriding set_format_mode_and_quality_effort()'s unified effort level set previously).
    //params.m_uastc_hdr_4x4_options.set_quality_level(3);

    // Use perceptual channel weights (2,3,1) for RGB error metrics instead of uniform (1,1,1).
    params.set_srgb_options(true);

    // Provide the HDR source image.
    params.m_source_images_hdr.push_back(img);

    // Enable debug/status output and statistics.
    params.m_debug = true;
    params.m_status_output = true;
    params.m_compute_stats = true;

    // Write a .KTX2 file to disk.
    params.m_create_ktx2_file = true;
    params.m_write_output_basis_or_ktx2_files = true;
    params.m_out_filename = "test_uastc_hdr_4x4.ktx2";

    // Create a job pool. A job pool MUST always be created, even if threading is disabled.
    // num_total_threads is the TOTAL thread count: 1 = calling thread only, 7 = calling thread + 6 extra.
    const uint32_t NUM_THREADS = get_example_num_threads(7);
    job_pool jp(NUM_THREADS);
    params.m_pJob_pool = &jp;
    params.m_multithreading = true;

    // Initialize and run the compressor.
    basis_compressor comp;
    if (!comp.init(params))
        return false;

    basisu::basis_compressor::error_code ec = comp.process();
    if (ec != basisu::basis_compressor::cECSuccess)
        return false;

    return true;
}

static bool test_compress_astc_hdr_6x6()
{
    printf("test_compress_astc_hdr_6x6:\n");

    const uint32_t W = 256, H = 256;

    imagef img(W, H);
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++)
            img(x, y).set(((x ^ y) & 1) ? basist::ASTC_HDR_MAX_VAL : 1000.0f);

    basis_compressor_params params;

    // Set the format to UASTC HDR 4x4 using the recommended unified method.
    params.set_format_mode_and_quality_effort(basist::basis_tex_format::cASTC_HDR_6x6, 100, 8);

    params.set_srgb_options(true);

    // Provide the HDR source image.
    params.m_source_images_hdr.push_back(img);

    // Enable debug/status output and statistics.
    params.m_debug = true;
    params.m_status_output = true;
    params.m_compute_stats = true;

    // Write a .KTX2 file to disk.
    params.m_create_ktx2_file = true;
    params.m_write_output_basis_or_ktx2_files = true;
    params.m_out_filename = "test_astc_hdr_6x6.ktx2";

    // Create a job pool. A job pool MUST always be created, even if threading is disabled.
    // num_total_threads is the TOTAL thread count: 1 = calling thread only, 7 = calling thread + 6 extra.
    const uint32_t NUM_THREADS = get_example_num_threads(7);
    job_pool jp(NUM_THREADS);
    params.m_pJob_pool = &jp;
    params.m_multithreading = true;

    // Initialize and run the compressor.
    basis_compressor comp;
    if (!comp.init(params))
        return false;

    basisu::basis_compressor::error_code ec = comp.process();
    if (ec != basisu::basis_compressor::cECSuccess)
        return false;

    return true;
}

static bool test_compress_uastc_hdr_6x6i()
{
    printf("test_compress_uastc_hdr_6x6i:\n");

    const uint32_t W = 256, H = 256;

    imagef img(W, H);
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++)
            img(x, y).set(((x ^ y) & 1) ? basist::ASTC_HDR_MAX_VAL : 1000.0f);

    basis_compressor_params params;

    // Set the format to UASTC HDR 6x6i using the recommended unified method.
    params.set_format_mode_and_quality_effort(basist::basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE, 75, 8);

    params.set_srgb_options(true);

    // Provide the HDR source image.
    params.m_source_images_hdr.push_back(img);

    // Enable debug/status output and statistics.
    params.m_debug = true;
    params.m_status_output = true;
    params.m_compute_stats = true;

    // Write a .KTX2 file to disk.
    params.m_create_ktx2_file = true;
    params.m_write_output_basis_or_ktx2_files = true;
    params.m_out_filename = "test_uastc_hdr_6x6i.ktx2";

    // Create a job pool. A job pool MUST always be created, even if threading is disabled.
    // num_total_threads is the TOTAL thread count: 1 = calling thread only, 7 = calling thread + 6 extra.
    const uint32_t NUM_THREADS = get_example_num_threads(7);
    job_pool jp(NUM_THREADS);
    params.m_pJob_pool = &jp;
    params.m_multithreading = true;

    // Initialize and run the compressor.
    basis_compressor comp;
    if (!comp.init(params))
        return false;

    basisu::basis_compressor::error_code ec = comp.process();
    if (ec != basisu::basis_compressor::cECSuccess)
        return false;

    return true;
}

static bool test_compress_astc_ldr_6x6()
{
    printf("test_compress_astc_ldr_6x6:\n");

    const uint32_t W = 256, H = 256;

    image img(W, H);
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++)
            img(x, y).set(((x ^ y) & 1) ? 255 : 0);

    basis_compressor_params params;

    // Set the format to ASTC LDR 6x6 using the recommended unified method.
    params.set_format_mode_and_quality_effort(basist::basis_tex_format::cASTC_LDR_6x6, 75, 3);

    // Input is sRGB
    params.set_srgb_options(true);

    // Provide the HDR source image.
    params.m_source_images.push_back(img);

    // Enable debug/status output and statistics.
    params.m_debug = true;
    params.m_status_output = true;
    params.m_compute_stats = true;

    // Write a .KTX2 file to disk.
    params.m_create_ktx2_file = true;
    params.m_write_output_basis_or_ktx2_files = true;
    params.m_out_filename = "test_astc_ldr_6x6.ktx2";
    
    // enable Zstd supercompression
    params.m_ktx2_uastc_supercompression = basist::KTX2_SS_ZSTANDARD;
    // enable automatic mipmap generation
    params.m_mip_gen = true;

    // Create a job pool. A job pool MUST always be created, even if threading is disabled.
    // num_total_threads is the TOTAL thread count: 1 = calling thread only, 7 = calling thread + 6 extra.
    const uint32_t NUM_THREADS = get_example_num_threads(7);
    job_pool jp(NUM_THREADS);
    params.m_pJob_pool = &jp;
    params.m_multithreading = true;

    // Initialize and run the compressor.
    basis_compressor comp;
    if (!comp.init(params))
        return false;

    basisu::basis_compressor::error_code ec = comp.process();
    if (ec != basisu::basis_compressor::cECSuccess)
        return false;

    return true;
}

static bool test_compress_xuastc_ldr_6x6()
{
    printf("test_compress_xuastc_ldr_6x6:\n");

    const uint32_t W = 256, H = 256;

    image img(W, H);
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++)
            img(x, y).set(((x ^ y) & 1) ? 255 : 0);

    basis_compressor_params params;

    // Set the format to XUASTC LDR 6x6 using the recommended unified method.
    params.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUASTC_LDR_6x6, 75, 3);

    // Input is sRGB
    params.set_srgb_options(true);

    // Provide the HDR source image.
    params.m_source_images.push_back(img);

    // Enable debug/status output and statistics.
    params.m_debug = true;
    params.m_status_output = true;
    params.m_compute_stats = true;

    // Write a .KTX2 file to disk.
    params.m_create_ktx2_file = true;
    params.m_write_output_basis_or_ktx2_files = true;
    params.m_out_filename = "test_xuastc_ldr_6x6.ktx2";
    
    // enable automatic mipmap generation
    params.m_mip_gen = true;

    // Create a job pool. A job pool MUST always be created, even if threading is disabled.
    // num_total_threads is the TOTAL thread count: 1 = calling thread only, 7 = calling thread + 6 extra.
    const uint32_t NUM_THREADS = get_example_num_threads(7);
    job_pool jp(NUM_THREADS);
    params.m_pJob_pool = &jp;
    params.m_multithreading = true;

    // Initialize and run the compressor.
    basis_compressor comp;
    if (!comp.init(params))
        return false;

    basisu::basis_compressor::error_code ec = comp.process();
    if (ec != basisu::basis_compressor::cECSuccess)
        return false;

    return true;
}

// Wrap a mip from an available built-in packer in a custom payload.
static bool test_xuastc_custom_pack()
{
    using syntax = basist::astc_ldr_t::xuastc_ldr_syntax;
    static const syntax inner = astc_ldr::get_first_xuastc_syntax();
    static_assert((int)syntax::cCustom == 3 && (int)syntax::cTotal == 4, "XUASTC profile IDs");
    static_assert(std::is_trivially_copyable<param<float>>::value && std::is_trivially_copyable<param<uint32_t>>::value,
        "Ordinary floating-point and unsigned parameters must remain trivially copyable");

    job_pool jobs(1);
    basis_compressor_params params;
    params.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUASTC_LDR_4x4, 100, 1);
    params.m_pJob_pool = &jobs;
    params.m_status_output = false;
    param<int>& profile = params.m_xuastc_ldr_syntax;
    profile = param<int>(0, 0, (int)syntax::cFullZStd);
    profile = (int)syntax::cCustom;
    params.m_xuastc_pack = [](syntax requested, const astc_ldr::xuastc_mip_writer& write_mip, uint8_vec& output)
    {
        uint8_vec native;
        if (requested != syntax::cCustom || !write_mip(inner, native))
            return false;
        output.push_back(basist::astc_ldr_t::XUASTC_LDR_CUSTOM_SYNTAX);
        return output.try_append(native);
    };

    // Each 4x4 block has an exactly representable color.
    image src(8, 4);
    for (uint32_t y = 0; y < src.get_height(); ++y)
        for (uint32_t x = 0; x < src.get_width(); ++x)
            src(x, y) = (x < 4) ? color_rgba(255, 0, 0, 255) : color_rgba(0, 0, 255, 255);
    params.m_source_images.push_back(src);

    basis_compressor compressor;
    if (!compressor.init(params) || compressor.process() != basis_compressor::cECSuccess)
        return false;
    const uint8_vec& file = compressor.get_output_basis_file();
    basist::basisu_transcoder transcoder;
    basist::basisu_image_level_info level;
    if (!transcoder.start_transcoding(file.data(), file.size_u32()) ||
        !transcoder.get_image_level_info(file.data(), file.size_u32(), level, 0, 0) ||
        level.m_rgb_file_ofs >= file.size() || file[level.m_rgb_file_ofs] != basist::astc_ldr_t::XUASTC_LDR_CUSTOM_SYNTAX)
        return false;

    image decoded(src.get_width(), src.get_height());
    basist::astc_ldr_t::set_xuastc_custom_unpacker([](const uint8_t* data, size_t size, uint8_vec& native)
    {
        return size > 1 && data[0] == basist::astc_ldr_t::XUASTC_LDR_CUSTOM_SYNTAX && data[1] == (uint8_t)inner &&
            native.try_append(data + 1, size - 1);
    });
    const bool ok = transcoder.transcode_image_level(file.data(), file.size_u32(), 0, 0,
        decoded.get_ptr(), decoded.get_total_pixels(), basist::transcoder_texture_format::cTFRGBA32);
    basist::astc_ldr_t::set_xuastc_custom_unpacker(nullptr);
    return ok && decoded.get_pixels() == src.get_pixels();
}

static bool test_compress_xubc7()
{
    printf("test_compress_xubc7:\n");

    const uint32_t W = 256, H = 256;

    image img(W, H);
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++)
            img(x, y).set(((x ^ y) & 1) ? 255 : 0);

    basis_compressor_params params;

    // Set the format to XUBC7 (supercompressed BC7) using the recommended unified method.
    params.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUBC7, 75, 3);

    // Input is sRGB
    params.set_srgb_options(true);

    // Select the higher-quality (slower) bc7e_scalar BC7 base encoder instead of the
    // default fast built-in bc7f packer, and set its quality level [0,6].
    params.m_xubc7_encoder = (int)basisu::xbc7::bc7_encoder_type::cBC7E_Scalar;
    params.m_xubc7_bc7e_scalar_level = 4;

    // Provide the source image.
    params.m_source_images.push_back(img);

    // Enable debug/status output and statistics.
    params.m_debug = true;
    params.m_status_output = true;
    params.m_compute_stats = true;

    // Write a .KTX2 file to disk.
    params.m_create_ktx2_file = true;
    params.m_write_output_basis_or_ktx2_files = true;
    params.m_out_filename = "test_xubc7.ktx2";

    // enable automatic mipmap generation
    params.m_mip_gen = true;

    // Create a job pool. A job pool MUST always be created, even if threading is disabled.
    // num_total_threads is the TOTAL thread count: 1 = calling thread only, 7 = calling thread + 6 extra.
    const uint32_t NUM_THREADS = get_example_num_threads(7);
    job_pool jp(NUM_THREADS);
    params.m_pJob_pool = &jp;
    params.m_multithreading = true;

    // Initialize and run the compressor.
    basis_compressor comp;
    if (!comp.init(params))
        return false;

    basisu::basis_compressor::error_code ec = comp.process();
    if (ec != basisu::basis_compressor::cECSuccess)
        return false;

    return true;
}

// View the resulting texture video .basis file using the webgl/video_test WebGL sample.
static bool test_compress_etc1s_texture_video(bool write_ktx2_flag, bool gen_mips_flag)
{
    printf("test_compress_etc1s_texture_video:\n");

    const uint32_t NUM_FRAMES = 50;
    const uint32_t W = 384, H = 256;

    basis_compressor_params params;

    // Set the format to ETC1S using the recommended unified method.
    params.set_format_mode_and_quality_effort(basist::basis_tex_format::cETC1S, 75, 3);

    // Input is sRGB
    params.set_srgb_options(true);

    params.m_mip_gen = gen_mips_flag;

    // Create the frames to compress
    for (uint32_t frame_index = 0; frame_index < NUM_FRAMES; frame_index++)
    {
        image img(W, H);

        img.debug_text(frame_index, 20, 1, 1, g_white_color, &g_black_color, false, "%s", fmt_string("Frame {}", frame_index).c_str());

        // Provide the HDR source image.
        params.m_source_images.push_back(img);
    }

    // Enable debug/status output and statistics.
    params.m_debug = true;
    params.m_status_output = true;
    params.m_compute_stats = true;

    // Set the texture type to video frames, which will cause the compressor to treat the images as a texture video sequence (using skip blocks).
	params.m_tex_type = basist::basis_texture_type::cBASISTexTypeVideoFrames;
    
    // Write a .basis file to disk. (.KTX2 supports texture video too, but our current texture video WebGL sample only supports .basis.)
    params.m_write_output_basis_or_ktx2_files = true;
    if (write_ktx2_flag)
    {
        params.m_create_ktx2_file = true;
        params.m_out_filename = gen_mips_flag ? "test_etc1s_texture_video_mips.ktx2" : "test_etc1s_texture_video.ktx2";
    }
    else
    {
        params.m_out_filename = gen_mips_flag ? "test_etc1s_texture_video_mips.basis" : "test_etc1s_texture_video.basis";
    }

    // Create a job pool. A job pool MUST always be created, even if threading is disabled.
    // num_total_threads is the TOTAL thread count: 1 = calling thread only, 7 = calling thread + 6 extra.
    const uint32_t NUM_THREADS = get_example_num_threads(7);
    job_pool jp(NUM_THREADS);
    params.m_pJob_pool = &jp;
    params.m_multithreading = true;

    // Initialize and run the compressor.
    basis_compressor comp;
    if (!comp.init(params))
        return false;

    basisu::basis_compressor::error_code ec = comp.process();
    if (ec != basisu::basis_compressor::cECSuccess)
        return false;

    return true;
}

// View the resulting texture video .basis file using the webgl/video_test WebGL sample.
static bool test_compress_xuastc_ldr_texture_video(bool write_ktx2_flag, bool gen_mips_flag)
{
    printf("test_compress_xuastc_ldr_texture_video:\n");

    // 32-bit builds (e.g. WASI/wasm32) cap XUASTC LDR at BASISU_32BIT_MAX_SOURCE_TEXELS (4M level 0 texels in total, see basisu_comp.h):
    // 50 frames of 384x256 is 4.9M, so use 40 frames (3.9M) there.
    const uint32_t NUM_FRAMES = (sizeof(void*) == 4) ? 40 : 50;
    const uint32_t W = 384, H = 256;

    basis_compressor_params params;

    // Set the format to XUASTC LDR using the recommended unified method.
    params.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUASTC_LDR_8x8, 75, 3);

    // Input is sRGB
    params.set_srgb_options(true);

    params.m_mip_gen = gen_mips_flag;

    // Create the frames to compress
    for (uint32_t frame_index = 0; frame_index < NUM_FRAMES; frame_index++)
    {
        image img(W, H);

        img.debug_text(frame_index, 20, 1, 1, g_white_color, &g_black_color, false, "%s", fmt_string("Frame {}", frame_index).c_str());

        // Provide the HDR source image.
        params.m_source_images.push_back(img);
    }

    // Enable debug/status output and statistics.
    params.m_debug = true;
    params.m_status_output = true;
    params.m_compute_stats = true;

    // Set the texture type to video frames, which will cause the compressor to treat the images as a texture video sequence (using skip blocks).
    params.m_tex_type = basist::basis_texture_type::cBASISTexTypeVideoFrames;

    // Write a .basis file to disk. (.KTX2 supports texture video too, but our current texture video WebGL sample only supports .basis.)
    params.m_write_output_basis_or_ktx2_files = true;
    if (write_ktx2_flag)
    {
        params.m_create_ktx2_file = true;
        params.m_out_filename = gen_mips_flag ? "test_xuastc_ldr_texture_video_mips.ktx2" : "test_xuastc_ldr_texture_video.ktx2";
    }
    else
    {
        params.m_out_filename = gen_mips_flag ?  "test_xuastc_ldr_texture_video_mips.basis" : "test_xuastc_ldr_texture_video.basis";
    }

    // Create a job pool. A job pool MUST always be created, even if threading is disabled.
    // num_total_threads is the TOTAL thread count: 1 = calling thread only, 7 = calling thread + 6 extra.
    const uint32_t NUM_THREADS = get_example_num_threads(7);
    job_pool jp(NUM_THREADS);
    params.m_pJob_pool = &jp;
    params.m_multithreading = true;

    // Initialize and run the compressor.
    basis_compressor comp;
    if (!comp.init(params))
        return false;

    basisu::basis_compressor::error_code ec = comp.process();
    if (ec != basisu::basis_compressor::cECSuccess)
        return false;

    return true;
}

static bool test_compress_uastc_hdr_6x6i_array_custom_mipmap()
{
    printf("test_compress_uastc_hdr_6x6i_array_custom_mipmap:\n");

    const uint32_t ARRAY_SIZE = 2;
    const uint32_t W = 384, H = 256;

    basis_compressor_params params;

    // Set the format to UASTC HDR 6x6i using the recommended unified method.
    params.set_format_mode_and_quality_effort(basist::basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE, 75, 3);

    // Input is linear
    params.set_srgb_options(false);

    // Create the array slices
    for (uint32_t array_index = 0; array_index < ARRAY_SIZE; array_index++)
    {
        int cur_w = W, cur_h = H;
        int mip_index = 0;

        // Create the mipmaps
        params.m_source_images_hdr.enlarge(1);
        params.m_source_mipmap_images_hdr.enlarge(1);

        do
        {
            image img(cur_w, cur_h);

            img.debug_text(0, 10, 1, 1, g_white_color, &g_black_color, false, "%s", fmt_string("{} {} {}x{}", array_index, mip_index, cur_w, cur_h).c_str());

            // Upconvert LDR to HDR
            imagef hdr_img;
            convert_ldr_to_hdr_image(hdr_img, img, true, 100.0f, 0.0f);

			// Add the source image for this mip level. The first mip level goes in m_source_images, and the remaining mip levels go in m_source_mipmap_images.
            if (!mip_index)
                params.m_source_images_hdr[array_index] = hdr_img;
            else
                params.m_source_mipmap_images_hdr[array_index].push_back(hdr_img);

            ++mip_index;

            cur_w = maximum(1, cur_w / 2);
            cur_h = maximum(1, cur_h / 2);

        } while ((cur_w > 1) || (cur_h > 1));

    } // array_index
        
    // Enable debug/status output and statistics.
    params.m_debug = true;
    params.m_status_output = true;
    params.m_compute_stats = true;

    // Set the texture type to video frames, which will cause the compressor to treat the images as a texture video sequence (using skip blocks).
    params.m_tex_type = basist::basis_texture_type::cBASISTexType2DArray;

    // Write a .ktx2 file to disk.
    params.m_create_ktx2_file = true;
    params.m_write_output_basis_or_ktx2_files = true;
    params.m_out_filename = "test_uastc_hdr_6x6i_array_custom_mips.ktx2";

    // Create a job pool. A job pool MUST always be created, even if threading is disabled.
    // num_total_threads is the TOTAL thread count: 1 = calling thread only, 7 = calling thread + 6 extra.
    const uint32_t NUM_THREADS = get_example_num_threads(7);
    job_pool jp(NUM_THREADS);
    params.m_pJob_pool = &jp;
    params.m_multithreading = true;

    // Initialize and run the compressor.
    basis_compressor comp;
    if (!comp.init(params))
        return false;

    basisu::basis_compressor::error_code ec = comp.process();
    if (ec != basisu::basis_compressor::cECSuccess)
        return false;

    return true;
}

// Creates a KTX2 ETC1S cubemap texture file
static bool test_compress_etc1s_cubemap(bool tex_array_flag)
{
    printf("test_compress_etc1s_cubemap:\n");
        
    // In KTX2, cubemap faces must be square.
    const uint32_t W = 256, H = 256;

    basis_compressor_params params;

    // Set the format to ETC1S using the recommended unified method.
    params.set_format_mode_and_quality_effort(basist::basis_tex_format::cETC1S, 75, 3);

    // Input is sRGB
    params.set_srgb_options(true);

    // Standard face order
    static const char* s_pFace_names[6] = { "+X", "-X", "+Y", "-Y", "+Z", "-Z" };

	const uint32_t num_layers = tex_array_flag ? 3 : 1;
        
    // Create the 6 faces to compress (for arrays, feed in 6*X)
    for (uint32_t layer_index = 0; layer_index < num_layers; layer_index++)
    {
        for (uint32_t face_index = 0; face_index < 6; face_index++)
        {
            image img(W, H);

            img.debug_text(0, 10, 1, 1, g_white_color, &g_black_color, false, "%s", fmt_string("Layer {}, Face {} {}", layer_index, face_index, s_pFace_names[face_index]).c_str());

            // Provide the HDR source image.
            params.m_source_images.push_back(img);
        }
    }

    // Enable debug/status output and statistics.
    params.m_debug = true;
    params.m_status_output = true;
    params.m_compute_stats = true;

    // Set the texture type to cubemap/cubemap array
    params.m_tex_type = basist::basis_texture_type::cBASISTexTypeCubemapArray;

    params.m_mip_gen = true;

    // Write a .basis file to disk. (.KTX2 supports texture video too, but our current texture video WebGL sample only supports .basis.)
    params.m_write_output_basis_or_ktx2_files = true;
    params.m_create_ktx2_file = true;
    params.m_out_filename = tex_array_flag ? "test_etc1s_cubemap_array.ktx2" : "test_etc1s_cubemap.ktx2";

    // Create a job pool. A job pool MUST always be created, even if threading is disabled.
    // num_total_threads is the TOTAL thread count: 1 = calling thread only, 7 = calling thread + 6 extra.
    const uint32_t NUM_THREADS = get_example_num_threads(7);
    job_pool jp(NUM_THREADS);
    params.m_pJob_pool = &jp;
    params.m_multithreading = true;

    // Initialize and run the compressor.
    basis_compressor comp;
    if (!comp.init(params))
        return false;

    basisu::basis_compressor::error_code ec = comp.process();
    if (ec != basisu::basis_compressor::cECSuccess)
        return false;

    return true;
}

static bool lowlevel_compression_tests()
{
    // basisu_encoder_init() MUST have been called before this point.
    basisu_encoder_init();
                                
    if (!test_compress_etc1s())
        return false;

    if (!test_compress_uastc_ldr_4x4())
        return false;

    if (!test_compress_uastc_hdr_4x4())
        return false;

    if (!test_compress_astc_hdr_6x6())
        return false;

    if (!test_compress_uastc_hdr_6x6i())
        return false;

    if (!test_compress_astc_ldr_6x6())
        return false;

    if (!test_compress_xuastc_ldr_6x6())
        return false;

    if (!test_compress_xubc7())
        return false;

    for (uint32_t ktx2_iter = 0; ktx2_iter < 2; ktx2_iter++)
    {
        for (uint32_t mips_iter = 0; mips_iter < 2; mips_iter++)
        {
            if (!test_compress_etc1s_texture_video(ktx2_iter != 0, mips_iter != 0))
                return false;

            if (!test_compress_xuastc_ldr_texture_video(ktx2_iter != 0, mips_iter != 0))
                return false;
        
        } // mips_iter

    } // ktx2_iter

    if (!test_compress_uastc_hdr_6x6i_array_custom_mipmap())
        return false;

    if (!test_compress_etc1s_cubemap(false))
        return false;

    if (!test_compress_etc1s_cubemap(true))
        return false;
                
    printf("lowlevel_compression_tests: Compression OK\n");
        
    return true;
}

#ifdef FORCE_SAN_FAILURE
static void force_san_failure()
{
    // Purposely do things that should trigger the address sanitizer
    int arr[5] = { 0, 1, 2, 3, 4 };
    printf("Out of bounds element: %d\n", arr[10]);

    //uint8_t* p = (uint8_t *)malloc(10);
    //p[10] = 99;

    //uint8_t* p = (uint8_t *)malloc(10);
    //free(p);
    //p[0] = 99;
}
#endif // FORCE_SAN_FAILURE

static void print_usage()
{
    printf("Usage: example [options]\n"
        "With no options, runs every example and test (including %u iterations of the artificial test, base seed %u).\n"
        " -artificial [N]: Only run the artificial test: N (default %u) random images compressed with random formats/settings (incl. XUASTC/XUBC7 LRDO and ASTC LDR LZ RDO), then validated.\n"
        "    Debug builds are much slower: use a smaller N there.\n"
        " -seed S: The artificial test's base seed (default %u). Iteration i uses seed S+i, so \"-artificial 1 -seed <iteration seed>\" replays it.\n"
        " -formats <list>: Only valid with -artificial. Limits the random formats to a comma-separated list (the union of the names); the\n"
        "    codec class is chosen uniformly among the allowed ones, then the block size among its allowed sizes. Everything else stays random.\n"
        "    Changes the random sequence: replay an iteration with the same -formats list. Names: etc1s, uastc_ldr_4x4, uastc_hdr_4x4,\n"
        "    astc_hdr_6x6, uastc_hdr_6x6i, astc_ldr, xuastc_ldr, xubc7 (astc_ldr/xuastc_ldr = all 14 block sizes), or one block size:\n"
        "    astc_ldr_WxH, xuastc_ldr_WxH (4x4, 5x4, 5x5, 6x5, 6x6, 8x5, 8x6, 10x5, 10x6, 8x8, 10x8, 10x10, 12x10, 12x12).\n"
        "    Example: example -artificial 500 -formats astc_ldr,xuastc_ldr_6x6\n"
        " -help: Print this help.\n"
        "The exit code is nonzero if anything failed.\n",
        ARTIFICIAL_TEST_DEFAULT_ITERATIONS, ARTIFICIAL_TEST_DEFAULT_SEED, ARTIFICIAL_TEST_CMD_LINE_ITERATIONS, ARTIFICIAL_TEST_DEFAULT_SEED);
}

// Parses a decimal uint32_t, returns false if pStr isn't one.
static bool parse_uint32(const char* pStr, uint32_t& val)
{
    if ((!pStr) || (!*pStr))
        return false;

    uint64_t v = 0;
    for (const char* p = pStr; *p; ++p)
    {
        if ((*p < '0') || (*p > '9'))
            return false;

        v = v * 10 + (uint64_t)(*p - '0');
        if (v > UINT32_MAX)
            return false;
    }

    val = (uint32_t)v;
    return true;
}

int main(int arg_c, char* arg_v[])
{
    basisu_print_debug_build_banner(); // first line of Debug builds: "DEBUG build (assertions enabled)" (encoder/basisu_debug_build.h)

#if USE_ENCODER
    if ((arg_c == 2) && (strcmp(arg_v[1], "--test-xuastc-custom-pack") == 0))
    {
        basisu_encoder_init(USE_OPENCL, false);
        return test_xuastc_custom_pack() ? EXIT_SUCCESS : EXIT_FAILURE;
    }
#endif

    // Command line options. With none, everything runs as before.
    bool artificial_only = false;
    uint32_t artificial_iterations = ARTIFICIAL_TEST_CMD_LINE_ITERATIONS;
    uint32_t artificial_seed = ARTIFICIAL_TEST_DEFAULT_SEED;
    artificial_format_filter format_filter; // every format allowed unless -formats is given
    bool have_format_filter = false;

    for (int arg_index = 1; arg_index < arg_c; arg_index++)
    {
        const char* pArg = arg_v[arg_index];

        if ((strcmp(pArg, "-help") == 0) || (strcmp(pArg, "--help") == 0) || (strcmp(pArg, "-h") == 0))
        {
            print_usage();
            return EXIT_SUCCESS;
        }
        else if (strcmp(pArg, "-artificial") == 0)
        {
            artificial_only = true;

            // Optional iteration count: a following token that starts with a digit must be a valid count.
            if ((arg_index + 1 < arg_c) && (arg_v[arg_index + 1][0] >= '0') && (arg_v[arg_index + 1][0] <= '9'))
            {
                uint32_t n = 0;
                if ((!parse_uint32(arg_v[arg_index + 1], n)) || (!n))
                {
                    fprintf(stderr, "-artificial: invalid iteration count \"%s\" (must be a decimal number from 1 to 4294967295)\n", arg_v[arg_index + 1]);
                    return EXIT_FAILURE;
                }

                artificial_iterations = n;
                arg_index++;
            }
        }
        else if (strcmp(pArg, "-seed") == 0)
        {
            if ((arg_index + 1 >= arg_c) || (!parse_uint32(arg_v[arg_index + 1], artificial_seed)))
            {
                fprintf(stderr, "-seed needs a seed value (a decimal number from 0 to 4294967295)\n");
                return EXIT_FAILURE;
            }

            arg_index++;
        }
        else if (strcmp(pArg, "-formats") == 0)
        {
            if (arg_index + 1 >= arg_c)
            {
                fprintf(stderr, "-formats needs a comma-separated list of formats. Valid names: %s\n", artificial_format_filter::get_valid_names().c_str());
                return EXIT_FAILURE;
            }

            std::string err;
            if (!format_filter.parse(arg_v[arg_index + 1], err))
            {
                fprintf(stderr, "%s. Valid names: %s\n", err.c_str(), artificial_format_filter::get_valid_names().c_str());
                return EXIT_FAILURE;
            }

            have_format_filter = true;
            arg_index++;
        }
        else
        {
            fprintf(stderr, "Unknown option: %s\n", pArg);
            print_usage();
            return EXIT_FAILURE;
        }
    }

    if (have_format_filter && (!artificial_only))
    {
        fprintf(stderr, "-formats is only valid with -artificial\n");
        return EXIT_FAILURE;
    }

#if BASISU_DEBUG_CHECKS
    printf("DEBUG\n");
#endif
#ifdef __SANITIZE_ADDRESS__
    printf("__SANITIZE_ADDRESS__\n");
#endif

#ifdef FORCE_SAN_FAILURE
    force_san_failure();
#endif
        
#if USE_ENCODER
	basisu_encoder_init(USE_OPENCL, false);

#if ENABLE_DEBUG_PRINTF
    enable_debug_printf(true);
#endif
                
    if (artificial_only)
    {
        // Only run the artificial test
        if (!random_compress_test(artificial_iterations, artificial_seed, format_filter))
        {
            fprintf(stderr, "random_compress_test() failed!\n");
            return EXIT_FAILURE;
        }

        return EXIT_SUCCESS;
    }

    if (!random_compress_test(ARTIFICIAL_TEST_DEFAULT_ITERATIONS, artificial_seed))
    {
        fprintf(stderr, "random_compress_test() failed!\n");
        return EXIT_FAILURE;
    }

    if (!lowlevel_compression_tests())
    {
        fprintf(stderr, "lowlevel_compression_tests() failed!\n");
        return EXIT_FAILURE;
    }
            
    if (!block_unpack_and_transcode_example())
    {
        fprintf(stderr, "block_unpack_and_transcode_example() failed!\n");
        return EXIT_FAILURE;
    }

    fuzz_uastc_hdr_transcoder_test();
    
    if (!encode_etc1s())
    {
        fprintf(stderr, "encode_etc1s() failed!\n");
        return EXIT_FAILURE;
    }

    if (!encode_uastc_hdr())
    {
        fprintf(stderr, "encode_uastc_hdr() failed!\n");
        return EXIT_FAILURE;
    }

    if (!encode_uastc_ldr())
    {
        fprintf(stderr, "encode_uastc_ldr() failed!\n");
        return EXIT_FAILURE;
    }
#endif

    if (!transcode_hdr())
    {
        fprintf(stderr, "transcode_hdr() failed!\n");
        return EXIT_FAILURE;
    }

    printf("All functions succeeded\n");

	return EXIT_SUCCESS;
}
