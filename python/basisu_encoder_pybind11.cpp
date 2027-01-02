// File: basisu_encoder_pybind11.cpp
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

// pybind11 native bindings for the compressor's pure C API basisu_wasm_api.h
#include <pybind11/pybind11.h>
#include <pybind11/stl.h>
#include <stdint.h>

// include the basisu compression plain C API
#include "../encoder/basisu_wasm_api.h"   

namespace py = pybind11;

// Convert wasm_bool_t (uint32_t) ? Python bool
static inline bool to_bool(uint32_t v) { return v != 0; }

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

PYBIND11_MODULE(basisu_python, m) {
    m.doc() = "Native Basis Universal encoder (pybind11 binding over basisu_wasm_api)";

    //
    // Initialization / Version
    //
    m.def("init", &bu_init, "Initialize the BasisU codec library");
    m.def("get_version", &bu_get_version, "Return BASISU_LIB_VERSION");

    //
    // Capability queries
    //
    m.def("get_known_flags", &bu_get_known_flags,
          "Return the mask of flags_and_quality bits this library accepts");
    m.def("is_lrdo_supported",
          [](uint32_t basis_tex_format) { return to_bool(bu_is_lrdo_supported(basis_tex_format)); },
          py::arg("basis_tex_format"),
          "Return True if the LRDO level has an effect when compressing to this basis_tex_format");

    //
    // Memory allocation helpers
    //
    m.def("alloc", &bu_alloc,
          "Allocate memory inside native heap and return pointer as uint64");
    m.def("free", &bu_free,
          "Free previously allocated pointer");

    //
    // Compression params handles
    //
    m.def("new_params", &bu_new_comp_params,
          "Create a new comp_params struct inside native heap");
    m.def("delete_params",
          [](uint64_t h) { return to_bool(bu_delete_comp_params(h)); },
          "Destroy a comp_params struct");

    m.def("params_clear",
          [](uint64_t h) { return to_bool(bu_comp_params_clear(h)); },
          "Clear comp_params struct");

    //
    // Image upload API
    //
    m.def("set_image_rgba32",
          [](uint64_t params, uint32_t index,
             uint64_t img_ptr, uint32_t w, uint32_t h, uint32_t pitch) {
              return to_bool(bu_comp_params_set_image_rgba32(
                  params, index, img_ptr, w, h, pitch));
          },
          "Set 8-bit RGBA32 image into parameters");

    m.def("set_image_level_rgba32",
          [](uint64_t params, uint32_t index, uint32_t level,
             uint64_t img_ptr, uint32_t w, uint32_t h, uint32_t pitch) {
              return to_bool(bu_comp_params_set_image_level_rgba32(
                  params, index, level, img_ptr, w, h, pitch));
          },
          "Set mipmap level `level` (1+) of 8-bit RGBA32 source image `index` (a layer/face/frame)");

    m.def("set_image_level_float_rgba",
          [](uint64_t params, uint32_t index, uint32_t level,
             uint64_t img_ptr, uint32_t w, uint32_t h, uint32_t pitch) {
              return to_bool(bu_comp_params_set_image_level_float_rgba(
                  params, index, level, img_ptr, w, h, pitch));
          },
          "Set mipmap level `level` (1+) of float RGBA source image `index`");

    m.def("set_image_float_rgba",
          [](uint64_t params, uint32_t index,
             uint64_t img_ptr, uint32_t w, uint32_t h, uint32_t pitch) {
              return to_bool(bu_comp_params_set_image_float_rgba(
                  params, index, img_ptr, w, h, pitch));
          },
          "Set float32 RGBA image into parameters");

    //
    // Compression
    //
	m.def("compress",
      [](uint64_t params,
         int tex_format,
         int quality,
         int effort,
         uint64_t flags,
         float rdo_quality)
      {
          return to_bool(bu_compress_texture(
              params, tex_format, quality, effort, flags, rdo_quality));
      },
      py::arg("params"),
      py::arg("tex_format"),
      py::arg("quality"),
      py::arg("effort"),
      py::arg("flags"),
      py::arg("rdo_quality") = 0.0f
	);		  

    m.def("get_error",
          &bu_comp_params_get_error,
          "Return the BU_COMP_ERROR_* result of the last compress() call on these params (0 = success)");

    m.def("get_error_string",
          [](uint32_t error_code) {
              std::string s(bu_get_error_string(error_code, 0, 0), '\0');
              bu_get_error_string(error_code, (uint64_t)(uintptr_t)&s[0], (uint32_t)s.size() + 1);
              return s;
          },
          py::arg("error_code"),
          "Return a readable description of a BU_COMP_ERROR_* code (its name and a short explanation; \"unknown error\" for an unknown code)");

    m.def("set_option_u32",
          [](uint64_t h, uint32_t option_id, uint32_t value) { return to_bool(bu_comp_params_set_option_u32(h, option_id, value)); },
          py::arg("params"), py::arg("option_id"), py::arg("value"),
          "Set a BU_OPT_* compression option for the following compress() calls on these params (False: unknown id or invalid value)");

    m.def("get_option_u32",
          &bu_comp_params_get_option_u32,
          py::arg("params"), py::arg("option_id"),
          "Return a BU_OPT_* compression option's value (0 for an unknown id)");

    m.def("add_key_value",
          [](uint64_t h, py::bytes key, py::bytes value) {
              const std::string k = key, v = value;
              return to_bool(bu_comp_params_add_key_value(h, (uint64_t)(uintptr_t)k.data(), (uint32_t)k.size(),
                  (uint64_t)(uintptr_t)v.data(), (uint32_t)v.size()));
          },
          py::arg("params"), py::arg("key"), py::arg("value"),
          "Add a key/value pair (bytes) to the output file of the following compress() calls on these params");

    m.def("clear_key_values",
          [](uint64_t h) { return to_bool(bu_comp_params_clear_key_values(h)); },
          py::arg("params"));

    m.def("get_total_key_values",
          &bu_comp_params_get_total_key_values,
          py::arg("params"));

    m.def("get_stat",
          &bu_comp_params_get_stat,
          py::arg("params"), py::arg("stat_id"),
          "Return a BU_STAT_* quality statistic of the last successful compress() call on these params");

    //
    // Output blob access
    //
    m.def("get_comp_data_size",
          &bu_comp_params_get_comp_data_size,
          "Return size (bytes) of compressed output");
    m.def("get_comp_data_ofs",
          &bu_comp_params_get_comp_data_ofs,
          "Return pointer (uint64) to compressed output buffer");
		  
	// Memory read/write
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
