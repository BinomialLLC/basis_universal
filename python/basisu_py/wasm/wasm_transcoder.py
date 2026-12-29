# basisu_py/wasm/wasm_transcoder.py

import logging
import wasmtime
import ctypes

logger = logging.getLogger(__name__)


class BasisuWasmTranscoder:
    """
    Lowest-level WASM transcoder wrapper.
    Direct mapping to basisu_wasm_transcoder_api.h/.cpp

    NOTE:
      - This layer does NOT interpret formats or block sizes.
      - It only wraps the raw C API (bt_* and basis_* exports).
      - Higher-level logic (TranscoderCore, Transcoder) will build on top.
      - wasmtime returns i32 results as signed: every uint32_t export's result is masked with & 0xFFFFFFFF, so values of
        2^31 or more (e.g. a 2 GB transcoded size) aren't negative. wasm_bool_t results go through bool().
    """

    def __init__(self, wasm_path: str):
        self.wasm_path = wasm_path
        self.engine = None
        self.store = None
        self.memory = None
        self.exports = None

    # ------------------------------------------------------
    # Internal: initialize WASM + WASI
    # ------------------------------------------------------
    def _init_engine(self):
        self.engine = wasmtime.Engine()
        self.store = wasmtime.Store(self.engine)

        wasi = wasmtime.WasiConfig()
        wasi.argv = ["basisu-transcoder"]
        wasi.inherit_stdout()
        wasi.inherit_stderr()
        self.store.set_wasi(wasi)

    def load(self, use_simd: bool = True):
        # use_simd: OK to use the transcoder's SIMD code paths if the module has them (the WASI modules
        # are currently built without SIMD, so this has no effect on them).
        self._init_engine()

        module = wasmtime.Module.from_file(self.engine, self.wasm_path)
        linker = wasmtime.Linker(self.engine)
        linker.define_wasi()

        instance = linker.instantiate(self.store, module)
        self.exports = instance.exports(self.store)
        self.memory = self.exports["memory"]

        # The module is a WASI reactor: _initialize runs the C++ global constructors and must be called exactly once, before any
        # other export. An old command-style module (exports _start) can't be initialized this way (_start would run main()).
        if "_initialize" in self.exports:
            self.exports["_initialize"](self.store)
        elif "_start" in self.exports:
            logger.warning("[WASM Transcoder] %s is an old WASI command-style module (exports _start, not _initialize): its C++ "
                           "global constructors won't be run, so transcoder globals stay uninitialized and results may be wrong. "
                           "Rebuild it as a WASI reactor (-mexec-model=reactor).", self.wasm_path)

        # Mandatory transcoder init. Current modules export bt_init(use_simd_if_available); older modules
        # export bt_init() with no parameter, so check the export's parameter count.
        if "bt_init" in self.exports:
            bt_init = self.exports["bt_init"]
            if len(bt_init.type(self.store).params) == 0:
                bt_init(self.store)
            else:
                bt_init(self.store, 1 if use_simd else 0)

        # Real-time encoding exports with an unexpected parameter count (a future signature change) are treated as missing.
        self._rt_bad_exports = set()
        for name, nparams in (("bt_rt_encode_image", 13), ("bt_rt_encode_image_etc1_rgb_a", 14)):
            if (name in self.exports) and (len(self.exports[name].type(self.store).params) != nparams):
                logger.warning("[WASM Transcoder] %s: %s doesn't take %d parameters, real-time encoding disabled", self.wasm_path, name, nparams)
                self._rt_bad_exports.add(name)

        # Likewise the DDS transcode export: an unexpected parameter count disables DDS support (has_dds() is False).
        self._dds_bad_exports = set()
        for name, nparams in (("bt_dds_transcode_image_level", 12),):
            if (name in self.exports) and (len(self.exports[name].type(self.store).params) != nparams):
                logger.warning("[WASM Transcoder] %s: %s doesn't take %d parameters, DDS transcoding disabled", self.wasm_path, name, nparams)
                self._dds_bad_exports.add(name)

        logger.debug("[WASM Transcoder] Loaded: %s", self.wasm_path)

    # ------------------------------------------------------
    # Linear memory access helpers
    # ------------------------------------------------------
    def _buf(self):
        raw_ptr = self.memory.data_ptr(self.store)
        size = self.memory.data_len(self.store)
        addr = ctypes.addressof(raw_ptr.contents)
        return (ctypes.c_ubyte * size).from_address(addr)

    def write_bytes(self, ptr: int, data: bytes):
        buf = self._buf()
        buf[ptr:ptr + len(data)] = data

    def read_bytes(self, ptr: int, num: int) -> bytes:
        buf = self._buf()
        return bytes(buf[ptr:ptr + num])
        
    # NEW unified names:
    def write_memory(self, ptr, data):
        # Contract (same as the native backend): pass bytes, bytearray, or a C-contiguous
        # 1-D uint8 buffer. This backend copies len(data) elements one byte each, so a
        # 2-D array (len() is its row count) or a non-uint8 array (e.g. float32) fails or
        # writes the wrong bytes; the native backend copies the raw bytes and raises
        # ValueError for a non-C-contiguous buffer. Use arr.tobytes() for anything else.
        self.write_bytes(ptr, data)

    def read_memory(self, ptr, size):
        return self.read_bytes(ptr, size)

    # ------------------------------------------------------
    # Memory alloc/free
    # ------------------------------------------------------
    def alloc(self, size: int) -> int:
        return self.exports["bt_alloc"](self.store, size)

    def free(self, ptr: int):
        return self.exports["bt_free"](self.store, ptr)

    # ------------------------------------------------------
    # High-level functions: version, init, debug
    # ------------------------------------------------------
    def get_version(self) -> int:
        return self.exports["bt_get_version"](self.store) & 0xFFFFFFFF

    def enable_debug_printf(self, flag: bool = True):
        return self.exports["bt_enable_debug_printf"](self.store, 1 if flag else 0)

    # ------------------------------------------------------
    # basis_tex_format helpers
    # ------------------------------------------------------
    def basis_tex_format_is_xuastc_ldr(self, basis_tex_fmt_u32: int) -> bool:
        return bool(self.exports["bt_basis_tex_format_is_xuastc_ldr"](self.store, basis_tex_fmt_u32))

    def basis_tex_format_is_astc_ldr(self, basis_tex_fmt_u32: int) -> bool:
        return bool(self.exports["bt_basis_tex_format_is_astc_ldr"](self.store, basis_tex_fmt_u32))

    def basis_tex_format_is_xubc7(self, basis_tex_fmt_u32: int) -> bool:
        return bool(self.exports["bt_basis_tex_format_is_xubc7"](self.store, basis_tex_fmt_u32))

    def basis_tex_format_get_block_width(self, basis_tex_fmt_u32: int) -> int:
        return self.exports["bt_basis_tex_format_get_block_width"](self.store, basis_tex_fmt_u32) & 0xFFFFFFFF

    def basis_tex_format_get_block_height(self, basis_tex_fmt_u32: int) -> int:
        return self.exports["bt_basis_tex_format_get_block_height"](self.store, basis_tex_fmt_u32) & 0xFFFFFFFF

    def basis_tex_format_is_hdr(self, basis_tex_fmt_u32: int) -> bool:
        return bool(self.exports["bt_basis_tex_format_is_hdr"](self.store, basis_tex_fmt_u32))

    def basis_tex_format_is_ldr(self, basis_tex_fmt_u32: int) -> bool:
        return bool(self.exports["bt_basis_tex_format_is_ldr"](self.store, basis_tex_fmt_u32))

    # ------------------------------------------------------
    # transcoder_texture_format helpers
    # ------------------------------------------------------
    def basis_get_bytes_per_block_or_pixel(self, tfmt_u32: int) -> int:
        return self.exports["bt_basis_get_bytes_per_block_or_pixel"](self.store, tfmt_u32) & 0xFFFFFFFF

    def basis_transcoder_format_has_alpha(self, tfmt_u32: int) -> bool:
        return bool(self.exports["bt_basis_transcoder_format_has_alpha"](self.store, tfmt_u32))

    def basis_transcoder_format_is_hdr(self, tfmt_u32: int) -> bool:
        return bool(self.exports["bt_basis_transcoder_format_is_hdr"](self.store, tfmt_u32))

    def basis_transcoder_format_is_ldr(self, tfmt_u32: int) -> bool:
        return bool(self.exports["bt_basis_transcoder_format_is_ldr"](self.store, tfmt_u32))

    def basis_transcoder_texture_format_is_astc(self, tfmt_u32: int) -> bool:
        return bool(self.exports["bt_basis_transcoder_texture_format_is_astc"](self.store, tfmt_u32))

    def basis_transcoder_format_is_uncompressed(self, tfmt_u32: int) -> bool:
        return bool(self.exports["bt_basis_transcoder_format_is_uncompressed"](self.store, tfmt_u32))

    def basis_get_uncompressed_bytes_per_pixel(self, tfmt_u32: int) -> int:
        return self.exports["bt_basis_get_uncompressed_bytes_per_pixel"](self.store, tfmt_u32) & 0xFFFFFFFF

    def basis_get_block_width(self, tfmt_u32: int) -> int:
        return self.exports["bt_basis_get_block_width"](self.store, tfmt_u32) & 0xFFFFFFFF

    def basis_get_block_height(self, tfmt_u32: int) -> int:
        return self.exports["bt_basis_get_block_height"](self.store, tfmt_u32) & 0xFFFFFFFF

    def basis_get_transcoder_texture_format_from_basis_tex_format(self, basis_tex_fmt_u32: int) -> int:
        return self.exports["bt_basis_get_transcoder_texture_format_from_basis_tex_format"](self.store, basis_tex_fmt_u32) & 0xFFFFFFFF

    def basis_is_format_supported(self, tfmt_u32: int, basis_tex_fmt_u32: int) -> bool:
        return bool(self.exports["bt_basis_is_format_supported"](self.store, tfmt_u32, basis_tex_fmt_u32))

    def _deblock_export(self, name):
        if name not in self.exports:
            raise NotImplementedError(f"{self.wasm_path} predates the will_deblock queries ({name})")  # a RuntimeError
        return self.exports[name]

    def basis_will_deblock(self, tfmt_u32: int, basis_tex_fmt_u32: int, decode_flags: int) -> bool:
        return bool(self._deblock_export("bt_basis_will_deblock")(self.store, tfmt_u32, basis_tex_fmt_u32, decode_flags))

    def basis_compute_transcoded_image_size_in_bytes(self, tfmt_u32: int, orig_width: int, orig_height: int) -> int:
        return self.exports["bt_basis_compute_transcoded_image_size_in_bytes"](
            self.store, tfmt_u32, orig_width, orig_height
        ) & 0xFFFFFFFF

    # ------------------------------------------------------
    # KTX2 handle management
    # ------------------------------------------------------
    def ktx2_open(self, data_ptr: int, data_len: int) -> int:
        return self.exports["bt_ktx2_open"](self.store, data_ptr, data_len)

    def ktx2_close(self, handle: int):
        return self.exports["bt_ktx2_close"](self.store, handle)

    # ------------------------------------------------------
    # Basic KTX2 metadata
    # ------------------------------------------------------
    def ktx2_get_width(self, handle: int) -> int:
        return self.exports["bt_ktx2_get_width"](self.store, handle) & 0xFFFFFFFF

    def ktx2_get_height(self, handle: int) -> int:
        return self.exports["bt_ktx2_get_height"](self.store, handle) & 0xFFFFFFFF

    def ktx2_get_levels(self, handle: int) -> int:
        return self.exports["bt_ktx2_get_levels"](self.store, handle) & 0xFFFFFFFF

    def ktx2_get_faces(self, handle: int) -> int:
        return self.exports["bt_ktx2_get_faces"](self.store, handle) & 0xFFFFFFFF

    def ktx2_get_layers(self, handle: int) -> int:
        return self.exports["bt_ktx2_get_layers"](self.store, handle) & 0xFFFFFFFF

    def ktx2_get_basis_tex_format(self, handle: int) -> int:
        return self.exports["bt_ktx2_get_basis_tex_format"](self.store, handle) & 0xFFFFFFFF

    # KTX2 format checks
    def ktx2_is_etc1s(self, handle: int) -> bool:
        return bool(self.exports["bt_ktx2_is_etc1s"](self.store, handle))

    def ktx2_is_uastc_ldr_4x4(self, handle: int) -> bool:
        return bool(self.exports["bt_ktx2_is_uastc_ldr_4x4"](self.store, handle))

    def ktx2_is_hdr(self, handle: int) -> bool:
        return bool(self.exports["bt_ktx2_is_hdr"](self.store, handle))

    def ktx2_is_hdr_4x4(self, handle: int) -> bool:
        return bool(self.exports["bt_ktx2_is_hdr_4x4"](self.store, handle))

    def ktx2_is_hdr_6x6(self, handle: int) -> bool:
        return bool(self.exports["bt_ktx2_is_hdr_6x6"](self.store, handle))

    def ktx2_is_ldr(self, handle: int) -> bool:
        return bool(self.exports["bt_ktx2_is_ldr"](self.store, handle))

    def ktx2_is_astc_ldr(self, handle: int) -> bool:
        return bool(self.exports["bt_ktx2_is_astc_ldr"](self.store, handle))

    def ktx2_is_xuastc_ldr(self, handle: int) -> bool:
        return bool(self.exports["bt_ktx2_is_xuastc_ldr"](self.store, handle))

    def ktx2_is_xubc7(self, handle: int) -> bool:
        return bool(self.exports["bt_ktx2_is_xubc7"](self.store, handle))

    # Standard BC1-5/BC7 KTX2 files. Older modules lack these exports: has_ktx2_bc() is then False and the high-level wrapper falls back.
    def has_ktx2_bc(self) -> bool:
        return ("bt_ktx2_is_bc" in self.exports) and ("bt_ktx2_get_vk_format" in self.exports) and ("bt_ktx2_is_transcode_format_supported" in self.exports)

    def ktx2_is_bc(self, handle: int) -> bool:
        if not self.has_ktx2_bc():
            return False
        return bool(self.exports["bt_ktx2_is_bc"](self.store, handle))

    def ktx2_get_vk_format(self, handle: int) -> int:
        if not self.has_ktx2_bc():
            raise NotImplementedError(f"{self.wasm_path} predates bt_ktx2_get_vk_format()")
        return self.exports["bt_ktx2_get_vk_format"](self.store, handle) & 0xFFFFFFFF

    def ktx2_is_transcode_format_supported(self, handle: int, tfmt_u32: int) -> bool:
        if not self.has_ktx2_bc():
            raise NotImplementedError(f"{self.wasm_path} predates bt_ktx2_is_transcode_format_supported()")
        return bool(self.exports["bt_ktx2_is_transcode_format_supported"](self.store, handle, tfmt_u32))

    def ktx2_get_block_width(self, handle: int) -> int:
        return self.exports["bt_ktx2_get_block_width"](self.store, handle) & 0xFFFFFFFF

    def ktx2_get_block_height(self, handle: int) -> int:
        return self.exports["bt_ktx2_get_block_height"](self.store, handle) & 0xFFFFFFFF

    def ktx2_get_deblocking_filter_index(self, handle: int) -> int:
        return self.exports["bt_ktx2_get_deblocking_filter_index"](self.store, handle) & 0xFFFFFFFF

    def ktx2_will_deblock(self, handle: int, tfmt_u32: int, decode_flags: int) -> bool:
        return bool(self._deblock_export("bt_ktx2_will_deblock")(self.store, handle, tfmt_u32, decode_flags))

    def ktx2_has_alpha(self, handle: int) -> bool:
        return bool(self.exports["bt_ktx2_has_alpha"](self.store, handle))

    def ktx2_get_dfd_color_model(self, handle: int) -> int:
        return self.exports["bt_ktx2_get_dfd_color_model"](self.store, handle) & 0xFFFFFFFF

    def ktx2_get_dfd_color_primaries(self, handle: int) -> int:
        return self.exports["bt_ktx2_get_dfd_color_primaries"](self.store, handle) & 0xFFFFFFFF

    def ktx2_get_dfd_transfer_func(self, handle: int) -> int:
        return self.exports["bt_ktx2_get_dfd_transfer_func"](self.store, handle) & 0xFFFFFFFF

    def ktx2_is_srgb(self, handle: int) -> bool:
        return bool(self.exports["bt_ktx2_is_srgb"](self.store, handle))

    def ktx2_get_dfd_flags(self, handle: int) -> int:
        return self.exports["bt_ktx2_get_dfd_flags"](self.store, handle) & 0xFFFFFFFF

    def ktx2_get_dfd_total_samples(self, handle: int) -> int:
        return self.exports["bt_ktx2_get_dfd_total_samples"](self.store, handle) & 0xFFFFFFFF

    def ktx2_get_dfd_channel_id0(self, handle: int) -> int:
        return self.exports["bt_ktx2_get_dfd_channel_id0"](self.store, handle) & 0xFFFFFFFF

    def ktx2_get_dfd_channel_id1(self, handle: int) -> int:
        return self.exports["bt_ktx2_get_dfd_channel_id1"](self.store, handle) & 0xFFFFFFFF

    def ktx2_is_video(self, handle: int) -> bool:
        return bool(self.exports["bt_ktx2_is_video"](self.store, handle))

    def ktx2_get_ldr_hdr_upconversion_nit_multiplier(self, handle: int) -> float:
        return self.exports["bt_ktx2_get_ldr_hdr_upconversion_nit_multiplier"](self.store, handle)

    # ------------------------------------------------------
    # Key/value access (by entry index)
    # ------------------------------------------------------
    def _kv_export(self, name):
        if name not in self.exports:
            raise NotImplementedError(f"{self.wasm_path} predates KTX2 key/value access ({name})")  # a RuntimeError
        return self.exports[name]

    def ktx2_get_total_key_values(self, handle: int) -> int:
        return self._kv_export("bt_ktx2_get_total_key_values")(self.store, handle) & 0xFFFFFFFF

    def ktx2_get_key_name_size(self, handle: int, index: int) -> int:
        return self._kv_export("bt_ktx2_get_key_name_size")(self.store, handle, index) & 0xFFFFFFFF

    def ktx2_get_key_name(self, handle: int, index: int, dst_ofs: int, dst_size: int) -> bool:
        return bool(self._kv_export("bt_ktx2_get_key_name")(self.store, handle, index, dst_ofs, dst_size))

    def ktx2_get_key_value_size(self, handle: int, index: int) -> int:
        return self._kv_export("bt_ktx2_get_key_value_size")(self.store, handle, index) & 0xFFFFFFFF

    def ktx2_get_key_value(self, handle: int, index: int, dst_ofs: int, dst_size: int) -> bool:
        return bool(self._kv_export("bt_ktx2_get_key_value")(self.store, handle, index, dst_ofs, dst_size))

    # ------------------------------------------------------
    # Per-level metadata
    # ------------------------------------------------------
    def ktx2_get_level_orig_width(self, h, lvl, layer, face) -> int:
        return self.exports["bt_ktx2_get_level_orig_width"](self.store, h, lvl, layer, face) & 0xFFFFFFFF

    def ktx2_get_level_orig_height(self, h, lvl, layer, face) -> int:
        return self.exports["bt_ktx2_get_level_orig_height"](self.store, h, lvl, layer, face) & 0xFFFFFFFF

    def ktx2_get_level_actual_width(self, h, lvl, layer, face) -> int:
        return self.exports["bt_ktx2_get_level_actual_width"](self.store, h, lvl, layer, face) & 0xFFFFFFFF

    def ktx2_get_level_actual_height(self, h, lvl, layer, face) -> int:
        return self.exports["bt_ktx2_get_level_actual_height"](self.store, h, lvl, layer, face) & 0xFFFFFFFF

    def ktx2_get_level_num_blocks_x(self, h, lvl, layer, face) -> int:
        return self.exports["bt_ktx2_get_level_num_blocks_x"](self.store, h, lvl, layer, face) & 0xFFFFFFFF

    def ktx2_get_level_num_blocks_y(self, h, lvl, layer, face) -> int:
        return self.exports["bt_ktx2_get_level_num_blocks_y"](self.store, h, lvl, layer, face) & 0xFFFFFFFF

    # Capabilities (bt_get_capabilities(), bt_basis_transcoder_format_is_compiled_in()): None if the module predates them.
    def get_capabilities(self):
        if "bt_get_capabilities" not in self.exports:
            return None
        return self.exports["bt_get_capabilities"](self.store) & 0xFFFFFFFF

    def basis_transcoder_format_is_compiled_in(self, tfmt_u32: int):
        if "bt_basis_transcoder_format_is_compiled_in" not in self.exports:
            return None
        return bool(self.exports["bt_basis_transcoder_format_is_compiled_in"](self.store, tfmt_u32))

    # Job pool (bt_set_job_pool_threads()): None if the module predates it.
    def is_job_pool_supported(self):
        if "bt_is_job_pool_supported" not in self.exports:
            return None
        return bool(self.exports["bt_is_job_pool_supported"](self.store))

    def set_job_pool_threads(self, num_extra_threads: int):
        if "bt_set_job_pool_threads" not in self.exports:
            return None
        return bool(self.exports["bt_set_job_pool_threads"](self.store, num_extra_threads))

    def get_job_pool_threads(self):
        if "bt_get_job_pool_threads" not in self.exports:
            return None
        return self.exports["bt_get_job_pool_threads"](self.store) & 0xFFFFFFFF

    # Real-time raster encoding (bt_rt_encode_*): rt_encode_is_format_supported() returns None and the encode functions raise
    # NotImplementedError if the module predates it. The single threaded module has no job pool (rt_flags' ALLOW_JOB_POOL does nothing).
    def _rt_has(self, name):
        return (name in self.exports) and (name not in getattr(self, "_rt_bad_exports", ()))

    def _rt_export(self, name):
        if not self._rt_has(name):
            raise NotImplementedError(f"{self.wasm_path} predates real-time encoding ({name})")  # a RuntimeError
        return self.exports[name]

    def rt_encode_is_format_supported(self, tfmt_u32: int):
        if not (self._rt_has("bt_rt_encode_is_format_supported") and self._rt_has("bt_rt_encode_image")):
            return None
        return bool(self.exports["bt_rt_encode_is_format_supported"](self.store, tfmt_u32))

    def rt_encode_image(self, src_mem_ofs, width, height, num_comps, src_row_pitch_in_bytes,
                        dst_mem_ofs, dst_buf_size_in_blocks, transcoder_texture_format_u32,
                        rt_flags, swizzle, bc7f_flags=0, astc_bc7f_flags=0, dst_row_pitch_in_blocks=0) -> bool:
        return bool(self._rt_export("bt_rt_encode_image")(
            self.store,
            src_mem_ofs, width, height, num_comps, src_row_pitch_in_bytes,
            dst_mem_ofs, dst_buf_size_in_blocks, transcoder_texture_format_u32,
            rt_flags, swizzle, bc7f_flags, astc_bc7f_flags, dst_row_pitch_in_blocks))

    def rt_encode_image_etc1_rgb_a(self, src_mem_ofs, width, height, num_comps, src_row_pitch_in_bytes,
                                   dst_rgb_mem_ofs, dst_rgb_buf_size_in_blocks, dst_alpha_mem_ofs, dst_alpha_buf_size_in_blocks,
                                   rt_flags, swizzle, bc7f_flags=0, astc_bc7f_flags=0, dst_row_pitch_in_blocks=0) -> bool:
        return bool(self._rt_export("bt_rt_encode_image_etc1_rgb_a")(
            self.store,
            src_mem_ofs, width, height, num_comps, src_row_pitch_in_bytes,
            dst_rgb_mem_ofs, dst_rgb_buf_size_in_blocks, dst_alpha_mem_ofs, dst_alpha_buf_size_in_blocks,
            rt_flags, swizzle, bc7f_flags, astc_bc7f_flags, dst_row_pitch_in_blocks))

    def ktx2_get_level_total_blocks(self, h, lvl, layer, face) -> int:
        return self.exports["bt_ktx2_get_level_total_blocks"](self.store, h, lvl, layer, face) & 0xFFFFFFFF

    def ktx2_get_level_transcoded_size_in_bytes(self, h, lvl, layer, face, tfmt_u32: int) -> int:
        return self.exports["bt_ktx2_get_level_transcoded_size_in_bytes"](self.store, h, lvl, layer, face, tfmt_u32) & 0xFFFFFFFF

    def ktx2_get_level_transcoded_size_in_blocks_or_pixels(self, h, lvl, layer, face, tfmt_u32: int) -> int:
        return self.exports["bt_ktx2_get_level_transcoded_size_in_blocks_or_pixels"](self.store, h, lvl, layer, face, tfmt_u32) & 0xFFFFFFFF

    def ktx2_get_level_alpha_flag(self, h, lvl, layer, face) -> bool:
        return bool(self.exports["bt_ktx2_get_level_alpha_flag"](self.store, h, lvl, layer, face))

    def ktx2_get_level_iframe_flag(self, h, lvl, layer, face) -> bool:
        return bool(self.exports["bt_ktx2_get_level_iframe_flag"](self.store, h, lvl, layer, face))

    def has_ktx2_level_num_stripes(self) -> bool:
        """False if the module predates bt_ktx2_get_level_num_stripes()."""
        return "bt_ktx2_get_level_num_stripes" in self.exports

    def ktx2_get_level_num_stripes(self, h, lvl, layer, face) -> int:
        """1 = not striped (every format other than XUASTC LDR / XUBC7 too), 2-16 stripes, 0 = error. NotImplementedError (a
        RuntimeError) if the module predates it."""
        if not self.has_ktx2_level_num_stripes():
            raise NotImplementedError(f"{self.wasm_path} predates bt_ktx2_get_level_num_stripes()")
        return self.exports["bt_ktx2_get_level_num_stripes"](self.store, h, lvl, layer, face) & 0xFFFFFFFF

    # ------------------------------------------------------
    # Transcoding control
    # ------------------------------------------------------
    def ktx2_start_transcoding(self, handle: int) -> bool:
        return bool(self.exports["bt_ktx2_start_transcoding"](self.store, handle))

    def ktx2_create_transcode_state(self) -> int:
        return self.exports["bt_ktx2_create_transcode_state"](self.store)

    def ktx2_destroy_transcode_state(self, handle: int):
        return self.exports["bt_ktx2_destroy_transcode_state"](self.store, handle)

    def ktx2_clear_transcode_state(self, handle: int):
        return self.exports["bt_ktx2_clear_transcode_state"](self.store, handle)

    # ------------------------------------------------------
    # .DDS files (bt_dds_*): has_dds() is False and every dds_* method raises NotImplementedError (a RuntimeError) if the module
    # predates DDS transcoding. Same names and arguments as the native backend's functions.
    # ------------------------------------------------------
    DDS_EXPORTS = (
        "bt_dds_open", "bt_dds_close", "bt_dds_get_width", "bt_dds_get_height", "bt_dds_get_levels", "bt_dds_get_layers",
        "bt_dds_get_faces", "bt_dds_get_format", "bt_dds_get_dds_format", "bt_dds_has_alpha", "bt_dds_is_srgb", "bt_dds_is_hdr",
        "bt_dds_is_transcode_format_supported", "bt_dds_get_level_orig_width", "bt_dds_get_level_orig_height",
        "bt_dds_get_level_transcoded_size_in_bytes", "bt_dds_get_level_transcoded_size_in_blocks_or_pixels",
        "bt_dds_transcode_image_level",
    )

    def _dds_has(self, name):
        return (name in self.exports) and (name not in getattr(self, "_dds_bad_exports", ()))

    def has_dds(self) -> bool:
        return all(self._dds_has(n) for n in self.DDS_EXPORTS)

    def _dds_export(self, name):
        if not self._dds_has(name):
            raise NotImplementedError(f"{self.wasm_path} predates DDS transcoding ({name})")  # a RuntimeError
        return self.exports[name]

    def dds_open(self, data_ptr: int, data_len: int) -> int:
        return self._dds_export("bt_dds_open")(self.store, data_ptr, data_len)

    def dds_close(self, handle: int):
        return self._dds_export("bt_dds_close")(self.store, handle)

    def dds_get_width(self, handle: int) -> int:
        return self._dds_export("bt_dds_get_width")(self.store, handle) & 0xFFFFFFFF

    def dds_get_height(self, handle: int) -> int:
        return self._dds_export("bt_dds_get_height")(self.store, handle) & 0xFFFFFFFF

    def dds_get_levels(self, handle: int) -> int:
        return self._dds_export("bt_dds_get_levels")(self.store, handle) & 0xFFFFFFFF

    def dds_get_layers(self, handle: int) -> int:
        return self._dds_export("bt_dds_get_layers")(self.store, handle) & 0xFFFFFFFF

    def dds_get_faces(self, handle: int) -> int:
        return self._dds_export("bt_dds_get_faces")(self.store, handle) & 0xFFFFFFFF

    def dds_get_format(self, handle: int) -> int:
        return self._dds_export("bt_dds_get_format")(self.store, handle) & 0xFFFFFFFF

    def dds_get_dds_format(self, handle: int) -> int:
        return self._dds_export("bt_dds_get_dds_format")(self.store, handle) & 0xFFFFFFFF

    def dds_has_alpha(self, handle: int) -> bool:
        return bool(self._dds_export("bt_dds_has_alpha")(self.store, handle))

    def dds_is_srgb(self, handle: int) -> bool:
        return bool(self._dds_export("bt_dds_is_srgb")(self.store, handle))

    def dds_is_hdr(self, handle: int) -> bool:
        return bool(self._dds_export("bt_dds_is_hdr")(self.store, handle))

    def dds_is_transcode_format_supported(self, handle: int, tfmt_u32: int) -> bool:
        return bool(self._dds_export("bt_dds_is_transcode_format_supported")(self.store, handle, tfmt_u32))

    def dds_get_level_orig_width(self, h, lvl, layer, face) -> int:
        return self._dds_export("bt_dds_get_level_orig_width")(self.store, h, lvl, layer, face) & 0xFFFFFFFF

    def dds_get_level_orig_height(self, h, lvl, layer, face) -> int:
        return self._dds_export("bt_dds_get_level_orig_height")(self.store, h, lvl, layer, face) & 0xFFFFFFFF

    def dds_get_level_transcoded_size_in_bytes(self, h, lvl, layer, face, tfmt_u32: int) -> int:
        return self._dds_export("bt_dds_get_level_transcoded_size_in_bytes")(self.store, h, lvl, layer, face, tfmt_u32) & 0xFFFFFFFF

    def dds_get_level_transcoded_size_in_blocks_or_pixels(self, h, lvl, layer, face, tfmt_u32: int) -> int:
        return self._dds_export("bt_dds_get_level_transcoded_size_in_blocks_or_pixels")(self.store, h, lvl, layer, face, tfmt_u32) & 0xFFFFFFFF

    def dds_transcode_image_level(self, dds_handle: int, level_index: int, layer_index: int, face_index: int,
                                  output_block_mem_ofs: int, output_blocks_buf_size_in_blocks_or_pixels: int,
                                  transcoder_texture_format_u32: int, decode_flags: int,
                                  output_row_pitch_in_blocks_or_pixels: int = 0, output_rows_in_pixels: int = 0,
                                  channel0: int = -1, channel1: int = -1) -> bool:
        return bool(self._dds_export("bt_dds_transcode_image_level")(
            self.store,
            dds_handle,
            level_index, layer_index, face_index,
            output_block_mem_ofs,
            output_blocks_buf_size_in_blocks_or_pixels,
            transcoder_texture_format_u32,
            decode_flags,
            output_row_pitch_in_blocks_or_pixels,
            output_rows_in_pixels,
            channel0, channel1))

    # ------------------------------------------------------
    # Actual transcoding call
    # ------------------------------------------------------
    def ktx2_transcode_image_level(
        self,
        ktx2_handle: int,
        level_index: int,
        layer_index: int,
        face_index: int,
        output_block_mem_ofs: int,
        output_blocks_buf_size_in_blocks_or_pixels: int,
        transcoder_texture_format_u32: int,
        decode_flags: int,
        output_row_pitch_in_blocks_or_pixels: int = 0,
        output_rows_in_pixels: int = 0,
        channel0: int = -1,   # Source channels (0-3 = R,G,B,A) for BC4/EAC R11 (channel0) and BC5/EAC RG11 (both). -1 = auto (the default): BC4/R11 R; BC5/RG11 R,G, or R,A if a .ktx2/.basis written by basisu has alpha.
        channel1: int = -1,
        state_handle: int = 0,
    ) -> bool:
        return bool(self.exports["bt_ktx2_transcode_image_level"](
            self.store,
            ktx2_handle,
            level_index, layer_index, face_index,
            output_block_mem_ofs,
            output_blocks_buf_size_in_blocks_or_pixels,
            transcoder_texture_format_u32,
            decode_flags,
            output_row_pitch_in_blocks_or_pixels,
            output_rows_in_pixels,
            channel0, channel1,
            state_handle
        ))
