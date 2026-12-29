// File: basisu_transcoder_pybind11.cpp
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

// pybind11 native bindings for the transcoder's pure C API basisu_wasm_transcoder_api.h

#include <pybind11/pybind11.h>
#include <stdint.h>

#include "../encoder/basisu_wasm_transcoder_api.h"

namespace py = pybind11;

// wasm_bool_t is uint32_t - convert to Python bool
static inline bool to_bool(wasm_bool_t v) { return v != 0; }

// py::buffer::request() asks for PyBUF_STRIDES, which accepts non-contiguous buffers (e.g. a negative-stride numpy view, whose ptr is
// its first element, not the lowest address). write_memory() copies size * itemsize bytes from ptr, so it requires a C-contiguous buffer.
static bool buffer_is_c_contiguous(const py::buffer_info& info)
{
    // Like CPython's PyBuffer_IsContiguous(): an empty buffer is contiguous (nothing is copied).
    if (!info.size)
        return true;

    py::ssize_t expected_stride = info.itemsize;
    for (py::ssize_t i = info.ndim - 1; i >= 0; i--)
    {
        if ((info.shape[i] > 1) && (info.strides[i] != expected_stride))
            return false;
        expected_stride *= info.shape[i];
    }
    return true;
}

PYBIND11_MODULE(basisu_transcoder_python, m) {
    m.doc() = "Native Basis Universal transcoder (pybind11 binding over basisu_wasm_transcoder_api)";

    // ------------------------------------------------------------------------
    // High-level functions
    // ------------------------------------------------------------------------
    m.def("get_version", &bt_get_version,
          "Get BasisU transcoder version");

    m.def("enable_debug_printf",
          [](bool flag) { bt_enable_debug_printf(flag ? 1u : 0u); },
          "Enable or disable debug printf output");

    m.def("init",
          [](bool use_simd) { bt_init(use_simd ? 1u : 0u); },
          py::arg("use_simd") = true,
          "Initialize transcoder library. use_simd: OK to use the SIMD (SSE 4.1 / ARM64 NEON) code paths if available/compiled in "
          "(checked at runtime). Only the first call has any effect.");

    m.def("alloc", &bt_alloc,
          "Allocate a buffer, returns uint64 offset/pointer");
    m.def("free", &bt_free,
          "Free a buffer allocated by bt_alloc");


    // ------------------------------------------------------------------------
    // basis_tex_format helpers
    // ------------------------------------------------------------------------
    m.def("basis_tex_format_is_xuastc_ldr",
          [](uint32_t fmt) { return to_bool(bt_basis_tex_format_is_xuastc_ldr(fmt)); });

    m.def("basis_tex_format_is_astc_ldr",
          [](uint32_t fmt) { return to_bool(bt_basis_tex_format_is_astc_ldr(fmt)); });

    m.def("basis_tex_format_is_xubc7",
          [](uint32_t fmt) { return to_bool(bt_basis_tex_format_is_xubc7(fmt)); });

    m.def("basis_tex_format_get_block_width",
          &bt_basis_tex_format_get_block_width);

    m.def("basis_tex_format_get_block_height",
          &bt_basis_tex_format_get_block_height);

    m.def("basis_tex_format_is_hdr",
          [](uint32_t fmt) { return to_bool(bt_basis_tex_format_is_hdr(fmt)); });

    m.def("basis_tex_format_is_ldr",
          [](uint32_t fmt) { return to_bool(bt_basis_tex_format_is_ldr(fmt)); });


    // ------------------------------------------------------------------------
    // transcoder_texture_format helpers
    // ------------------------------------------------------------------------
    m.def("basis_get_bytes_per_block_or_pixel",
          &bt_basis_get_bytes_per_block_or_pixel);

    m.def("basis_transcoder_format_has_alpha",
          [](uint32_t tfmt) { return to_bool(bt_basis_transcoder_format_has_alpha(tfmt)); });

    m.def("basis_transcoder_format_is_hdr",
          [](uint32_t tfmt) { return to_bool(bt_basis_transcoder_format_is_hdr(tfmt)); });

    m.def("basis_transcoder_format_is_ldr",
          [](uint32_t tfmt) { return to_bool(bt_basis_transcoder_format_is_ldr(tfmt)); });

    m.def("basis_transcoder_texture_format_is_astc",
          [](uint32_t tfmt) { return to_bool(bt_basis_transcoder_texture_format_is_astc(tfmt)); });

    m.def("basis_transcoder_format_is_uncompressed",
          [](uint32_t tfmt) { return to_bool(bt_basis_transcoder_format_is_uncompressed(tfmt)); });

    m.def("basis_get_uncompressed_bytes_per_pixel",
          &bt_basis_get_uncompressed_bytes_per_pixel);

    m.def("basis_get_block_width",
          &bt_basis_get_block_width);

    m.def("basis_get_block_height",
          &bt_basis_get_block_height);

    m.def("basis_get_transcoder_texture_format_from_basis_tex_format",
          &bt_basis_get_transcoder_texture_format_from_basis_tex_format);

    m.def("basis_is_format_supported",
          [](uint32_t tfmt, uint32_t basis_fmt) {
              return to_bool(bt_basis_is_format_supported(tfmt, basis_fmt));
          });

    m.def("basis_will_deblock",
          [](uint32_t tfmt, uint32_t basis_fmt, uint32_t decode_flags) {
              return to_bool(bt_basis_will_deblock(tfmt, basis_fmt, decode_flags));
          });

    m.def("basis_compute_transcoded_image_size_in_bytes",
          &bt_basis_compute_transcoded_image_size_in_bytes);


    // ------------------------------------------------------------------------
    // KTX2 open/close & basic info
    // ------------------------------------------------------------------------
    m.def("ktx2_open", &bt_ktx2_open,
          "Open a KTX2 image from memory; returns handle");

    m.def("ktx2_close", &bt_ktx2_close,
          "Close a previously opened KTX2 handle");

    m.def("ktx2_get_width",  &bt_ktx2_get_width);
    m.def("ktx2_get_height", &bt_ktx2_get_height);
    m.def("ktx2_get_levels", &bt_ktx2_get_levels);
    m.def("ktx2_get_faces",  &bt_ktx2_get_faces);
    m.def("ktx2_get_layers", &bt_ktx2_get_layers);

    m.def("ktx2_get_basis_tex_format", &bt_ktx2_get_basis_tex_format);

    m.def("ktx2_is_etc1s",
          [](uint64_t h) { return to_bool(bt_ktx2_is_etc1s(h)); });

    m.def("ktx2_is_uastc_ldr_4x4",
          [](uint64_t h) { return to_bool(bt_ktx2_is_uastc_ldr_4x4(h)); });

    m.def("ktx2_is_hdr",
          [](uint64_t h) { return to_bool(bt_ktx2_is_hdr(h)); });

    m.def("ktx2_is_hdr_4x4",
          [](uint64_t h) { return to_bool(bt_ktx2_is_hdr_4x4(h)); });

    m.def("ktx2_is_hdr_6x6",
          [](uint64_t h) { return to_bool(bt_ktx2_is_hdr_6x6(h)); });

    m.def("ktx2_is_ldr",
          [](uint64_t h) { return to_bool(bt_ktx2_is_ldr(h)); });

    m.def("ktx2_is_astc_ldr",
          [](uint64_t h) { return to_bool(bt_ktx2_is_astc_ldr(h)); });

    m.def("ktx2_is_xuastc_ldr",
          [](uint64_t h) { return to_bool(bt_ktx2_is_xuastc_ldr(h)); });

    m.def("ktx2_is_xubc7",
          [](uint64_t h) { return to_bool(bt_ktx2_is_xubc7(h)); });

    // Standard BC1-5/BC7 KTX2 files
    m.def("ktx2_is_bc",
          [](uint64_t h) { return to_bool(bt_ktx2_is_bc(h)); });

    m.def("ktx2_get_vk_format", &bt_ktx2_get_vk_format);

    m.def("ktx2_is_transcode_format_supported",
          [](uint64_t h, uint32_t tfmt) { return to_bool(bt_ktx2_is_transcode_format_supported(h, tfmt)); });

    m.def("ktx2_get_block_width", &bt_ktx2_get_block_width);
	
    m.def("ktx2_get_block_height", &bt_ktx2_get_block_height);

    m.def("ktx2_get_deblocking_filter_index", &bt_ktx2_get_deblocking_filter_index);
    m.def("ktx2_will_deblock",
          [](uint64_t h, uint32_t tfmt, uint32_t decode_flags) {
              return to_bool(bt_ktx2_will_deblock(h, tfmt, decode_flags));
          });

    m.def("ktx2_has_alpha",
          [](uint64_t h) { return to_bool(bt_ktx2_has_alpha(h)); });

    m.def("ktx2_get_dfd_color_model",      &bt_ktx2_get_dfd_color_model);
    m.def("ktx2_get_dfd_color_primaries",  &bt_ktx2_get_dfd_color_primaries);
    m.def("ktx2_get_dfd_transfer_func",    &bt_ktx2_get_dfd_transfer_func);

    m.def("ktx2_is_srgb",
          [](uint64_t h) { return to_bool(bt_ktx2_is_srgb(h)); });

    m.def("ktx2_get_dfd_flags",            &bt_ktx2_get_dfd_flags);
    m.def("ktx2_get_dfd_total_samples",    &bt_ktx2_get_dfd_total_samples);
    m.def("ktx2_get_dfd_channel_id0",      &bt_ktx2_get_dfd_channel_id0);
    m.def("ktx2_get_dfd_channel_id1",      &bt_ktx2_get_dfd_channel_id1);

    m.def("ktx2_is_video",
          [](uint64_t h) { return to_bool(bt_ktx2_is_video(h)); });

    m.def("ktx2_get_ldr_hdr_upconversion_nit_multiplier",
          &bt_ktx2_get_ldr_hdr_upconversion_nit_multiplier);

    // ------------------------------------------------------------------------
    // KTX2 key/value access (by entry index)
    // ------------------------------------------------------------------------
    m.def("ktx2_get_total_key_values", &bt_ktx2_get_total_key_values);
    m.def("ktx2_get_key_name_size",    &bt_ktx2_get_key_name_size);
    m.def("ktx2_get_key_name",
          [](uint64_t h, uint32_t index, uint64_t dst_ofs, uint32_t dst_size) {
              return to_bool(bt_ktx2_get_key_name(h, index, dst_ofs, dst_size));
          });
    m.def("ktx2_get_key_value_size",   &bt_ktx2_get_key_value_size);
    m.def("ktx2_get_key_value",
          [](uint64_t h, uint32_t index, uint64_t dst_ofs, uint32_t dst_size) {
              return to_bool(bt_ktx2_get_key_value(h, index, dst_ofs, dst_size));
          });


    // ------------------------------------------------------------------------
    // KTX2 per-level info
    // ------------------------------------------------------------------------
    m.def("ktx2_get_level_orig_width",
          &bt_ktx2_get_level_orig_width);

    m.def("ktx2_get_level_orig_height",
          &bt_ktx2_get_level_orig_height);

    m.def("ktx2_get_level_actual_width",
          &bt_ktx2_get_level_actual_width);

    m.def("ktx2_get_level_actual_height",
          &bt_ktx2_get_level_actual_height);

    m.def("ktx2_get_level_num_blocks_x",
          &bt_ktx2_get_level_num_blocks_x);

    m.def("ktx2_get_level_num_blocks_y",
          &bt_ktx2_get_level_num_blocks_y);

    m.def("ktx2_get_level_total_blocks",
          &bt_ktx2_get_level_total_blocks);

    m.def("ktx2_get_level_transcoded_size_in_bytes",
          &bt_ktx2_get_level_transcoded_size_in_bytes);

    m.def("ktx2_get_level_transcoded_size_in_blocks_or_pixels",
          &bt_ktx2_get_level_transcoded_size_in_blocks_or_pixels);

    m.def("get_capabilities",
          &bt_get_capabilities);

    m.def("basis_transcoder_format_is_compiled_in",
          [](uint32_t tfmt) { return to_bool(bt_basis_transcoder_format_is_compiled_in(tfmt)); });

    m.def("is_job_pool_supported",
          []() { return to_bool(bt_is_job_pool_supported()); });

    m.def("set_job_pool_threads",
          [](uint32_t num_extra_threads) { return to_bool(bt_set_job_pool_threads(num_extra_threads)); });

    m.def("get_job_pool_threads",
          &bt_get_job_pool_threads);


    // ------------------------------------------------------------------------
    // Real-time raster encoding (bt_rt_encode_*). The encode functions release the GIL (they take plain ints and touch no Python
    // objects): the caller must keep the source and output memory alive, and the source unmodified, until they return.
    // ------------------------------------------------------------------------
    m.def("rt_encode_is_format_supported",
          [](uint32_t tfmt) { return to_bool(bt_rt_encode_is_format_supported(tfmt)); });

    m.def("rt_encode_image",
          [](uint64_t src_mem_ofs, uint32_t width, uint32_t height, uint32_t num_comps, uint32_t src_row_pitch_in_bytes,
             uint64_t dst_mem_ofs, uint32_t dst_buf_size_in_blocks,
             uint32_t transcoder_texture_format_u32,
             uint32_t rt_flags, uint32_t swizzle, uint32_t bc7f_flags, uint32_t astc_bc7f_flags,
             uint32_t dst_row_pitch_in_blocks)
          {
              return to_bool(bt_rt_encode_image(
                  src_mem_ofs, width, height, num_comps, src_row_pitch_in_bytes,
                  dst_mem_ofs, dst_buf_size_in_blocks,
                  transcoder_texture_format_u32,
                  rt_flags, swizzle, bc7f_flags, astc_bc7f_flags,
                  dst_row_pitch_in_blocks));
          },
          py::arg("src_mem_ofs"),
          py::arg("width"),
          py::arg("height"),
          py::arg("num_comps"),
          py::arg("src_row_pitch_in_bytes"),
          py::arg("dst_mem_ofs"),
          py::arg("dst_buf_size_in_blocks"),
          py::arg("transcoder_texture_format_u32"),
          py::arg("rt_flags"),
          py::arg("swizzle"),
          py::arg("bc7f_flags") = 0,
          py::arg("astc_bc7f_flags") = 0,
          py::arg("dst_row_pitch_in_blocks") = 0,
          py::call_guard<py::gil_scoped_release>());

    m.def("rt_encode_image_etc1_rgb_a",
          [](uint64_t src_mem_ofs, uint32_t width, uint32_t height, uint32_t num_comps, uint32_t src_row_pitch_in_bytes,
             uint64_t dst_rgb_mem_ofs, uint32_t dst_rgb_buf_size_in_blocks,
             uint64_t dst_alpha_mem_ofs, uint32_t dst_alpha_buf_size_in_blocks,
             uint32_t rt_flags, uint32_t swizzle, uint32_t bc7f_flags, uint32_t astc_bc7f_flags,
             uint32_t dst_row_pitch_in_blocks)
          {
              return to_bool(bt_rt_encode_image_etc1_rgb_a(
                  src_mem_ofs, width, height, num_comps, src_row_pitch_in_bytes,
                  dst_rgb_mem_ofs, dst_rgb_buf_size_in_blocks,
                  dst_alpha_mem_ofs, dst_alpha_buf_size_in_blocks,
                  rt_flags, swizzle, bc7f_flags, astc_bc7f_flags,
                  dst_row_pitch_in_blocks));
          },
          py::arg("src_mem_ofs"),
          py::arg("width"),
          py::arg("height"),
          py::arg("num_comps"),
          py::arg("src_row_pitch_in_bytes"),
          py::arg("dst_rgb_mem_ofs"),
          py::arg("dst_rgb_buf_size_in_blocks"),
          py::arg("dst_alpha_mem_ofs"),
          py::arg("dst_alpha_buf_size_in_blocks"),
          py::arg("rt_flags"),
          py::arg("swizzle"),
          py::arg("bc7f_flags") = 0,
          py::arg("astc_bc7f_flags") = 0,
          py::arg("dst_row_pitch_in_blocks") = 0,
          py::call_guard<py::gil_scoped_release>());

    m.def("ktx2_get_level_alpha_flag",
          [](uint64_t h, uint32_t level, uint32_t layer, uint32_t face) {
              return to_bool(bt_ktx2_get_level_alpha_flag(h, level, layer, face));
          });

    m.def("ktx2_get_level_iframe_flag",
          [](uint64_t h, uint32_t level, uint32_t layer, uint32_t face) {
              return to_bool(bt_ktx2_get_level_iframe_flag(h, level, layer, face));
          });

    // 1 = not striped (and every format other than XUASTC LDR / XUBC7), 2-16 stripes, 0 = error (see the C API header)
    m.def("ktx2_get_level_num_stripes", &bt_ktx2_get_level_num_stripes);


    // ------------------------------------------------------------------------
    // Transcoding state and operations
    // ------------------------------------------------------------------------
    m.def("ktx2_start_transcoding",
          [](uint64_t h) { return to_bool(bt_ktx2_start_transcoding(h)); });

    m.def("ktx2_create_transcode_state",
          &bt_ktx2_create_transcode_state);

    m.def("ktx2_destroy_transcode_state",
          &bt_ktx2_destroy_transcode_state);

    m.def("ktx2_clear_transcode_state",
          &bt_ktx2_clear_transcode_state);

    m.def("ktx2_transcode_image_level",
          [](uint64_t ktx2_handle,
             uint32_t level_index, uint32_t layer_index, uint32_t face_index,
             uint64_t out_mem_ofs,
             uint32_t out_blocks_or_pixels,
             uint32_t transcoder_texture_format_u32,
             uint32_t decode_flags,
             uint32_t row_pitch_blocks_or_pixels,
             uint32_t rows_in_pixels,
             int channel0, int channel1,
             uint64_t state_handle)
          {
              return to_bool(bt_ktx2_transcode_image_level(
                  ktx2_handle,
                  level_index, layer_index, face_index,
                  out_mem_ofs,
                  out_blocks_or_pixels,
                  transcoder_texture_format_u32,
                  decode_flags,
                  row_pitch_blocks_or_pixels,
                  rows_in_pixels,
                  channel0, channel1,
                  state_handle));
          },
          py::arg("ktx2_handle"),
          py::arg("level_index"),
          py::arg("layer_index"),
          py::arg("face_index"),
          py::arg("output_block_mem_ofs"),
          py::arg("output_blocks_buf_size_in_blocks_or_pixels"),
          py::arg("transcoder_texture_format_u32"),
          py::arg("decode_flags"),
          py::arg("output_row_pitch_in_blocks_or_pixels") = 0,
          py::arg("output_rows_in_pixels") = 0,
          py::arg("channel0") = -1,
          py::arg("channel1") = -1,
          py::arg("state_handle") = 0);

    // ------------------------------------------------------------------------
    // .DDS files (bt_dds_*)
    // These keep the GIL, unlike rt_encode_image(): a DDS handle isn't thread-safe (one handle must not be used by two threads at once), and the
    // Python layer (basisu_py.transcoder) has no lock of its own around a handle, its file buffer or its output buffer. Holding the GIL serializes
    // every call on a handle and keeps another Python thread from closing the handle (and freeing the file buffer it borrows) or freeing the
    // output buffer while a transcode runs.
    // ------------------------------------------------------------------------
    m.def("dds_open", &bt_dds_open,
          "Open a .DDS image from memory; returns a handle (0 if the data isn't a valid/supported DDS file). The memory must stay valid until dds_close().");

    m.def("dds_close", &bt_dds_close,
          "Close a previously opened DDS handle");

    m.def("dds_get_width",  &bt_dds_get_width);
    m.def("dds_get_height", &bt_dds_get_height);
    m.def("dds_get_levels", &bt_dds_get_levels);
    m.def("dds_get_layers", &bt_dds_get_layers);
    m.def("dds_get_faces",  &bt_dds_get_faces);
    m.def("dds_get_format", &bt_dds_get_format);
    m.def("dds_get_dds_format", &bt_dds_get_dds_format);

    m.def("dds_has_alpha",
          [](uint64_t h) { return to_bool(bt_dds_has_alpha(h)); });
    m.def("dds_is_srgb",
          [](uint64_t h) { return to_bool(bt_dds_is_srgb(h)); });
    m.def("dds_is_hdr",
          [](uint64_t h) { return to_bool(bt_dds_is_hdr(h)); });

    m.def("dds_is_transcode_format_supported",
          [](uint64_t h, uint32_t tfmt) { return to_bool(bt_dds_is_transcode_format_supported(h, tfmt)); });

    m.def("dds_get_level_orig_width",  &bt_dds_get_level_orig_width);
    m.def("dds_get_level_orig_height", &bt_dds_get_level_orig_height);

    m.def("dds_get_level_transcoded_size_in_bytes",
          &bt_dds_get_level_transcoded_size_in_bytes);

    m.def("dds_get_level_transcoded_size_in_blocks_or_pixels",
          &bt_dds_get_level_transcoded_size_in_blocks_or_pixels);

    m.def("dds_transcode_image_level",
          [](uint64_t dds_handle,
             uint32_t level_index, uint32_t layer_index, uint32_t face_index,
             uint64_t out_mem_ofs,
             uint32_t out_blocks_or_pixels,
             uint32_t transcoder_texture_format_u32,
             uint32_t decode_flags,
             uint32_t row_pitch_blocks_or_pixels,
             uint32_t rows_in_pixels,
             int channel0, int channel1)
          {
              return to_bool(bt_dds_transcode_image_level(
                  dds_handle,
                  level_index, layer_index, face_index,
                  out_mem_ofs,
                  out_blocks_or_pixels,
                  transcoder_texture_format_u32,
                  decode_flags,
                  row_pitch_blocks_or_pixels,
                  rows_in_pixels,
                  channel0, channel1));
          },
          py::arg("dds_handle"),
          py::arg("level_index"),
          py::arg("layer_index"),
          py::arg("face_index"),
          py::arg("output_block_mem_ofs"),
          py::arg("output_blocks_buf_size_in_blocks_or_pixels"),
          py::arg("transcoder_texture_format_u32"),
          py::arg("decode_flags"),
          py::arg("output_row_pitch_in_blocks_or_pixels") = 0,
          py::arg("output_rows_in_pixels") = 0,
          py::arg("channel0") = -1,
          py::arg("channel1") = -1);

	m.def("read_memory",
	    [](uint64_t ptr, uint32_t size) {
	        return py::bytes((const char*)ptr, size);
	    },
	    "Read `size` bytes starting at native memory address `ptr`");
	
	m.def("write_memory",
	    [](uint64_t dest_ptr, py::buffer src) {
	        py::buffer_info info = src.request();
	        if (!buffer_is_c_contiguous(info))
	            throw py::value_error("write_memory: the source buffer must be C-contiguous");
	        memcpy((void*)dest_ptr, info.ptr, info.size * info.itemsize);
	    },
	    "Write bytes/buffer-like object into native memory at address `ptr`");
}
