# basisu_py/wasm/wasm_encoder.py

import logging
import wasmtime
import ctypes

from ..errors import BasisuError
from ..constants import BasisTexFormat, BasisQuality, BasisEffort, BasisFlags

logger = logging.getLogger(__name__)


class BasisuWasmEncoder:
    # wasmtime returns i32 results as signed: every uint32_t export's result is masked with & 0xFFFFFFFF (uint64_t ones, where a
    # value can reach 2^63, with & 0xFFFFFFFFFFFFFFFF), so large values aren't negative.
    def __init__(self, wasm_path):
        self.wasm_path = wasm_path
        self.engine = None
        self.store = None
        self.memory = None
        self.exports = None

    # ------------------------------------------------------
    # Initialize WASM + WASI
    # ------------------------------------------------------
    def _init_engine(self):
        self.engine = wasmtime.Engine()
        self.store = wasmtime.Store(self.engine)

        wasi = wasmtime.WasiConfig()
        wasi.argv = ["basisu-wasm"]
        wasi.inherit_stdout()
        wasi.inherit_stderr()
        self.store.set_wasi(wasi)

    def load(self):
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
            logger.warning("[WASM Encoder] %s is an old WASI command-style module (exports _start, not _initialize): its C++ "
                           "global constructors won't be run, so encoder globals stay uninitialized and results may be wrong. "
                           "Rebuild it as a WASI reactor (-mexec-model=reactor).", self.wasm_path)

        # Initialize if present
        if "bu_init" in self.exports:
            self.exports["bu_init"](self.store)

        logger.debug("[WASM Encoder] Loaded: %s", self.wasm_path)

    # ------------------------------------------------------
    # Access raw linear memory buffer
    # ------------------------------------------------------
    def _buf(self):
        raw_ptr = self.memory.data_ptr(self.store)
        size = self.memory.data_len(self.store)
        addr = ctypes.addressof(raw_ptr.contents)
        return (ctypes.c_ubyte * size).from_address(addr)

    # ------------------------------------------------------
    # Version
    # ------------------------------------------------------
    def get_version(self):
        return self.exports["bu_get_version"](self.store) & 0xFFFFFFFF

    # ------------------------------------------------------
    # Capability queries (None/False if the module predates them)
    # ------------------------------------------------------
    def get_known_flags(self):
        if "bu_get_known_flags" not in self.exports:
            return None
        # wasm i64 results are signed: return the unsigned 64-bit mask
        return self.exports["bu_get_known_flags"](self.store) & 0xFFFFFFFFFFFFFFFF

    def is_lrdo_supported(self, basis_tex_format):
        if "bu_is_lrdo_supported" not in self.exports:
            return False
        return bool(self.exports["bu_is_lrdo_supported"](self.store, basis_tex_format))

    # ------------------------------------------------------
    # Memory alloc/free
    # ------------------------------------------------------
    def alloc(self, size):
        return self.exports["bu_alloc"](self.store, size)

    def free(self, ptr):
        self.exports["bu_free"](self.store, ptr)

    # ------------------------------------------------------
    # Params
    # ------------------------------------------------------
    def new_params(self):
        return self.exports["bu_new_comp_params"](self.store)

    def delete_params(self, params):
        return self.exports["bu_delete_comp_params"](self.store, params)

    # ------------------------------------------------------
    # Image input
    # ------------------------------------------------------
    def params_clear(self, params):
        return bool(self.exports["bu_comp_params_clear"](self.store, params))

    def set_image_rgba32(self, params, index, ptr, w, h, pitch):
        return self.exports["bu_comp_params_set_image_rgba32"](
            self.store, params, index, ptr, w, h, pitch
        )

    def set_image_level_rgba32(self, params, index, level, ptr, w, h, pitch):
        # Mipmap level `level` (1+) of source image `index` (None if the module predates it)
        if "bu_comp_params_set_image_level_rgba32" not in self.exports:
            return None
        return bool(self.exports["bu_comp_params_set_image_level_rgba32"](self.store, params, index, level, ptr, w, h, pitch))

    def set_image_level_float_rgba(self, params, index, level, ptr, w, h, pitch):
        if "bu_comp_params_set_image_level_float_rgba" not in self.exports:
            return None
        return bool(self.exports["bu_comp_params_set_image_level_float_rgba"](self.store, params, index, level, ptr, w, h, pitch))

    def set_image_float_rgba(self, params, index, ptr, w, h, pitch):
        return self.exports["bu_comp_params_set_image_float_rgba"](
            self.store, params, index, ptr, w, h, pitch
        )

    # ------------------------------------------------------
    # Compression
    # ------------------------------------------------------
    def compress(self, params, fmt, quality, effort, flags, rdo):
        return bool(self.exports["bu_compress_texture"](
            self.store, params, fmt, quality, effort, flags, rdo
        ))

    def get_error(self, params):
        # BasisCompError code of the last compress() call (None if the module predates bu_comp_params_get_error)
        if "bu_comp_params_get_error" not in self.exports:
            return None
        return self.exports["bu_comp_params_get_error"](self.store, params) & 0xFFFFFFFF

    def get_error_string(self, error_code):
        # Readable description of a BasisCompError code (None if the module predates bu_get_error_string)
        if "bu_get_error_string" not in self.exports:
            return None
        f = self.exports["bu_get_error_string"]
        n = f(self.store, error_code, 0, 0) & 0xFFFFFFFF
        ptr = self.alloc(n + 1)
        if not ptr:
            raise BasisuError(f"get_error_string(): failed allocating {n + 1} bytes")
        try:
            f(self.store, error_code, ptr, n + 1)
            return bytes(self.read_memory(ptr, n)).decode("utf-8", "replace")
        finally:
            self.free(ptr)

    # Compression options (BU_OPT_*) and key/values: None if the module predates them.
    def has_options(self) -> bool:
        return "bu_comp_params_set_option_u32" in self.exports

    def set_option_u32(self, params, option_id: int, value: int):
        if not self.has_options():
            return None
        return bool(self.exports["bu_comp_params_set_option_u32"](self.store, params, option_id, value))

    def get_option_u32(self, params, option_id: int):
        if not self.has_options():
            return None
        return self.exports["bu_comp_params_get_option_u32"](self.store, params, option_id) & 0xFFFFFFFF

    def add_key_value(self, params, key: bytes, value: bytes):
        if "bu_comp_params_add_key_value" not in self.exports:
            return None
        k = self.alloc(max(1, len(key)))
        v = self.alloc(max(1, len(value))) if k else 0
        try:
            if not (k and v):
                raise BasisuError(f"add_key_value(): failed allocating {len(key)} + {len(value)} bytes")
            self.write_bytes(k, key)
            if value:
                self.write_bytes(v, value)
            return bool(self.exports["bu_comp_params_add_key_value"](self.store, params, k, len(key), v, len(value)))
        finally:
            self.free(k)
            self.free(v)

    def clear_key_values(self, params):
        if "bu_comp_params_clear_key_values" not in self.exports:
            return None
        return bool(self.exports["bu_comp_params_clear_key_values"](self.store, params))

    def get_total_key_values(self, params):
        if "bu_comp_params_get_total_key_values" not in self.exports:
            return None
        return self.exports["bu_comp_params_get_total_key_values"](self.store, params) & 0xFFFFFFFF

    def get_stat(self, params, stat_id):
        # BasisStat value of the last successful compress() call (None if the module predates bu_comp_params_get_stat)
        if "bu_comp_params_get_stat" not in self.exports:
            return None
        return self.exports["bu_comp_params_get_stat"](self.store, params, stat_id)

    # ------------------------------------------------------
    # Output blob
    # ------------------------------------------------------
    def get_comp_data_size(self, params):
        return self.exports["bu_comp_params_get_comp_data_size"](self.store, params)

    def get_comp_data_ofs(self, params):
        return self.exports["bu_comp_params_get_comp_data_ofs"](self.store, params)

    # ------------------------------------------------------
    # Raw memory I/O
    # ------------------------------------------------------
    def write_bytes(self, ptr, data):
        buf = self._buf()
        buf[ptr:ptr + len(data)] = data

    def read_bytes(self, ptr, size):
        buf = self._buf()
        return bytes(buf[ptr:ptr + size])
        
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
