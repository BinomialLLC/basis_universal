# basisu_py/codec.py

import importlib
import logging
import numpy as np
import ctypes

from .errors import BasisuError
from .constants import BasisTexFormat, BasisQuality, BasisEffort, BasisFlags, BasisCompError, BasisStat, BasisOption, BasisMipFilter
from pathlib import Path

logger = logging.getLogger(__name__)

# (name, id) of every BasisStat value Encoder.last_stats reports
_STAT_IDS = [(k.lower(), v) for k, v in vars(BasisStat).items() if k.isupper() and k not in ("VALID", "TOTAL")]

# compress()'s ensure_divisible_by_4 values -> BasisOption.ENSURE_DIV4_MODE values
_ENSURE_DIV4_MODES = {
    None: BasisOption.ENSURE_DIV4_NONE,
    "replicate": BasisOption.ENSURE_DIV4_REPLICATE,
    "resize": BasisOption.ENSURE_DIV4_RESIZE,
    "point": BasisOption.ENSURE_DIV4_POINT,
}
_ENSURE_DIV4_NAMES = {v: k for k, v in _ENSURE_DIV4_MODES.items()}


def _ensure_div4_mode(value):
    """compress()'s ensure_divisible_by_4 (None, "replicate", "resize" or "point") -> its BasisOption.ENSURE_DIV4_MODE value. Anything else,
    including True/False (True would silently mean one of the modes), raises ValueError."""
    # bool first: True == 1 and hash(True) == hash(1), so it must never reach the dict lookup
    if isinstance(value, bool):
        raise ValueError(f"compress(): ensure_divisible_by_4={value!r}: booleans aren't accepted; use None (off), \"replicate\", \"resize\" or \"point\"")
    if (value is None) or (isinstance(value, str) and (value in _ENSURE_DIV4_MODES)):
        return _ENSURE_DIV4_MODES[value]
    raise ValueError(f"compress(): ensure_divisible_by_4={value!r}: expected None (off), \"replicate\", \"resize\" or \"point\"")


class _CompressOptions:
    def __init__(self, compute_stats, num_threads, swizzle, force_alpha, key_values, mip_filter, mip_smallest_dim, mip_renormalize, mip_fast,
                 ensure_div4_mode=BasisOption.ENSURE_DIV4_NONE):
        self.compute_stats, self.num_threads, self.swizzle, self.force_alpha = bool(compute_stats), int(num_threads), int(swizzle), bool(force_alpha)
        self.mip_filter, self.mip_smallest_dim, self.mip_renormalize, self.mip_fast = int(mip_filter), int(mip_smallest_dim), bool(mip_renormalize), bool(mip_fast)
        self.ensure_div4_mode = int(ensure_div4_mode)   # a BasisOption.ENSURE_DIV4_* value (see _ensure_div4_mode())
        self.key_values = []
        for k, v in (key_values or {}).items():
            kb = k.encode("utf-8") if isinstance(k, str) else bytes(k)
            vb = (v.encode("utf-8") + b"\0") if isinstance(v, str) else bytes(v)
            self.key_values.append((kb, vb))


def _apply_options(enc, params, opts):
    # The BU_OPT_* options and key/values through the backend's generic setter. A backend library that predates it: num_threads and
    # compute_stats are skipped (the output is the same), but swizzle / force_alpha / key_values would change it, so they raise.
    set_opt = getattr(enc, "set_option_u32", None)
    if (set_opt is None) or (getattr(enc, "has_options", lambda: True)() is False):
        if opts.ensure_div4_mode != BasisOption.ENSURE_DIV4_NONE:
            raise ValueError(f"compress(): ensure_divisible_by_4={_ENSURE_DIV4_NAMES.get(opts.ensure_div4_mode, opts.ensure_div4_mode)!r} needs a "
                             f"backend library with compression options (BasisOption.ENSURE_DIV4_MODE = {opts.ensure_div4_mode})")
        if ((opts.swizzle != BasisOption.SWIZZLE_IDENTITY) or opts.force_alpha or opts.key_values or (opts.mip_filter != BasisMipFilter.KAISER) or
                (opts.mip_smallest_dim != 1) or opts.mip_renormalize or (not opts.mip_fast)):
            # (ensure_divisible_by_4 raised its own error above.)
            raise ValueError("compress(): swizzle, force_alpha, key_values and the mip options need a backend library with compression options")
        return
    for opt_id, val in ((BasisOption.COMPUTE_STATS, 1 if opts.compute_stats else 0), (BasisOption.NUM_THREADS, opts.num_threads),
                        (BasisOption.SWIZZLE, opts.swizzle), (BasisOption.FORCE_ALPHA, 1 if opts.force_alpha else 0)) + (
                        # the mip options only when not at their defaults, so a library from before them still works without them
                        ((BasisOption.MIP_FILTER, opts.mip_filter),) if opts.mip_filter != BasisMipFilter.KAISER else ()) + (
                        ((BasisOption.MIP_SMALLEST_DIM, opts.mip_smallest_dim),) if opts.mip_smallest_dim != 1 else ()) + (
                        ((BasisOption.MIP_RENORMALIZE, 1),) if opts.mip_renormalize else ()) + (
                        ((BasisOption.MIP_FAST, 0),) if not opts.mip_fast else ()) + (
                        ((BasisOption.ENSURE_DIV4_MODE, opts.ensure_div4_mode),) if opts.ensure_div4_mode != BasisOption.ENSURE_DIV4_NONE else ()):
        if not set_opt(params, opt_id, val):
            if opt_id == BasisOption.ENSURE_DIV4_MODE:
                raise ValueError(f"compress(): ensure_divisible_by_4={_ENSURE_DIV4_NAMES.get(val, val)!r} needs a backend library that supports it "
                                 f"(BasisOption.ENSURE_DIV4_MODE = {val})")
            raise ValueError(f"compress(): option {opt_id} = {val} was rejected")
    for k, v in opts.key_values:
        if not enc.add_key_value(params, k, v):
            raise ValueError(f"compress(): key/value {k!r} was rejected (invalid or reserved key, or a value over 64 KB)")


def _alloc_checked(enc, size, what):
    # enc.alloc() (bu_alloc()) returns 0 when it fails: never write through that pointer (on the native backend it's address 0).
    ptr = enc.alloc(size)
    if not ptr:
        raise BasisuError(f"compress(): failed allocating {size} bytes for {what}")
    return ptr


def _set_mip_levels(enc, params, mip_levels, is_hdr, write, ptrs):
    # User-supplied levels 1+ of source image 0: mip_levels is a list of (bytes, w, h). write(ptr, data) copies data into the backend's
    # memory; the allocations go into ptrs (the caller frees them). The library checks the level sizes when compressing.
    set_level = getattr(enc, "set_image_level_float_rgba" if is_hdr else "set_image_level_rgba32", None)
    for level, (data, w, h) in enumerate(mip_levels, start=1):
        ptr = _alloc_checked(enc, len(data), f"mip level {level}")
        ptrs.append(ptr)
        write(ptr, data)
        ok = set_level(params, 0, level, ptr, w, h, w * (16 if is_hdr else 4)) if set_level else None
        if ok is None:
            raise ValueError("compress(): mip_levels needs a backend library with user-supplied mipmap levels")
        if not ok:
            raise ValueError(f"compress(): mip level {level} ({w}x{h}) was rejected")


def _read_stats(get_stat, params):
    # get_stat: the backend's get_stat(params, stat_id), or None if it doesn't have one (older library)
    if get_stat is None or not get_stat(params, BasisStat.VALID):
        return None
    return {name: float(get_stat(params, stat_id)) for name, stat_id in _STAT_IDS}

class BasisuEncodeError(BasisuError):
    """
    Raised by Encoder.compress() when the encoder fails.
    error_code: a BasisCompError code (bu_comp_params_get_error()), or None if the backend library predates it.
    error_string: the library's description of the code (bu_get_error_string()), or None if the library predates it.
    """
    def __init__(self, message, error_code=None, error_string=None):
        self.error_code = error_code
        self.error_name = BasisCompError.name(error_code) if error_code is not None else None
        self.error_string = error_string
        if error_code is not None:
            message = f"{message} (error {error_code}: {error_string if error_string else self.error_name})"
        super().__init__(message)

def _encode_error(enc, params, message):
    # The BasisuEncodeError for a failed compress() on backend enc; get_error/get_error_string are missing in older libraries.
    get_error = getattr(enc, "get_error", None)
    code = get_error(params) if get_error else None
    get_string = getattr(enc, "get_error_string", None)
    string = get_string(code) if (get_string and code is not None) else None
    return BasisuEncodeError(message, code, string)


def _is_pil_image(obj):
    # Pillow is an optional dependency, imported only here: a caller passing a Pillow image has it installed
    try:
        from PIL import Image
    except ImportError:
        return False
    return isinstance(obj, Image.Image)


class EncoderBackend:
    NATIVE = "native"
    WASM = "wasm"
    AUTO = "auto"

class Encoder:

    def __init__(self, backend=EncoderBackend.AUTO):
        self.backend = backend
        self._native = None
        self._wasm = None
        self.backend_name = None

        # Quality statistics of the last successful compress() call, measured on the transcoded output: a dict
        # {lower-case BasisStat name: float}, e.g. last_stats["rgb_avg_psnr"]; None before the first successful
        # call, after a failed one, or if the backend library predates the stats API.
        self.last_stats = None

        # ------------------------------------------------------------------
        # Try native first (AUTO or NATIVE modes)
        # ------------------------------------------------------------------
        if backend in (EncoderBackend.AUTO, EncoderBackend.NATIVE):
            try:
                import basisu_py.basisu_python as native_encoder
                native_encoder.init()

                self._native = native_encoder
                self._wasm = None
                self.backend_name = "NATIVE"

                logger.debug("[Encoder] Using native backend")
                return

            except Exception as e:
                if backend == EncoderBackend.NATIVE:
                    raise BasisuError(
                        f"[Encoder] Native backend requested but unavailable: {e}"
                    )
                logger.info("[Encoder] Native unavailable; falling back to WASM: %s", e)

        # ------------------------------------------------------------------
        # Fallback to WASM (AUTO or explicitly WASM)
        # ------------------------------------------------------------------
        try:
            from basisu_py.wasm.wasm_encoder import BasisuWasmEncoder
        except Exception as e:
            raise BasisuError(
                f"[Encoder] WASM backend cannot be imported: {e}\n"
                "Make sure wasmtime is installed and basisu_py/wasm/*.wasm exist."
            )

        wasm_path = Path(__file__).parent / "wasm" / "basisu_module_st.wasm"
        self._wasm = BasisuWasmEncoder(str(wasm_path))
        self._wasm.load()
        self._native = None
        self.backend_name = "WASM"

        logger.debug("[Encoder] Using WASM backend")
            

    # ------------------------------------------------------
    # Public API
    # ------------------------------------------------------
    def compress(self,
                 image,
                 *,
                 format=-1,
                 quality=BasisQuality.MAX,
                 effort=BasisEffort.DEFAULT,
                 flags=BasisFlags.KTX2_OUTPUT | BasisFlags.SRGB | BasisFlags.THREADED | BasisFlags.XUASTC_LDR_FULL_ZSTD,
                 lrdo_level=0,
                 normal_map=False,
                 xubc7_exact_opaque_alpha=False,
                 compute_stats=True,
                 num_threads=0,
                 swizzle=None,
                 force_alpha=False,
                 key_values=None,
                 mip_filter=None,
                 mip_smallest_dim=None,
                 mip_renormalize=False,
                 mip_fast=True,
                 mip_levels=None,
                 ensure_divisible_by_4=None,
                 low_level_quality=0.0):
        """
        lrdo_level: the unified LRDO level, 0-100 (0 = off, the default; same as the CLI's -lrdo). Used by XUASTC LDR
                    and plain ASTC LDR (its LZ RDO: the blocks are chosen so the file compresses smaller with Zstd;
                    use BasisFlags.KTX2_UASTC_ZSTD) (both only if the library was built with XUASTC LDR LRDO, see
                    is_lrdo_supported()) and XUBC7, ignored by other formats. It's ORed into flags (BasisFlags.lrdo_level()); don't also set the LRDO bits in flags.
        normal_map: True for normal maps and other non-photographic data (masks, roughness...): clears BasisFlags.SRGB
                    and sets BasisFlags.NORMAL_MAP (the CLI's -normal_map preset). Raises ValueError if the backend
                    library predates the flag.
        xubc7_exact_opaque_alpha: XUBC7 only: True sets BasisFlags.XUBC7_EXACT_OPAQUE_ALPHA (the CLI's -xubc7_exact_opaque_alpha):
                    every fully opaque 4x4 block decodes alpha 255 exactly, with the bc7f or bc7e_scalar base encoder (off, the
                    default, BC7 mode 6 may decode opaque alpha as 254 for slightly better RGB; on costs a little size and RGB
                    quality). Other formats ignore it. Raises ValueError if the backend library predates the flag.
        compute_stats: False skips the quality statistics pass (an extra transcode of the output and PSNR measurements),
                    which makes compression faster; last_stats is then None. The compressed output is the same.
        num_threads: with BasisFlags.THREADED (in the default flags), the number of threads to use; 0 (the default) = all hardware
                    threads. The compressed output is the same for any thread count, except UASTC LDR 4x4 with RDO (quality < 100):
                    its RDO pass splits the image into min(4, threads) parts, so the output (and its size and quality, slightly)
                    depends on the thread count up to 4. Ignored by backends that predate it and by the single threaded WASM module
                    (which then encodes like num_threads=1).
        swizzle:    None (identity), or which source channel each output channel comes from: a string like "rrra" (R,R,R,A) or 4
                    channel indices (see BasisOption.swizzle()).
        force_alpha: True writes alpha data even if every source alpha is 255.
        key_values: None, or a dict of extra KTX2/.basis key/value pairs: str keys (UTF-8, 1-255 bytes; the "KTX"/"ktx" prefix, the
                    library's own keys and keys made only of 0x7F bytes, e.g. "\\x7f", are reserved), bytes or str values (str: UTF-8 plus a
                    terminating 0, like the library's own keys).
        mip_filter, mip_smallest_dim, mip_renormalize, mip_fast: mipmap generation (with BasisFlags.GEN_MIPS_CLAMP / GEN_MIPS_WRAP in
                    flags): the filter (a BasisMipFilter value or name like "lanczos3"; None = kaiser), the smallest level's largest dimension
                    (None = 1), renormalize texels as unit vectors (normal maps; LDR only), and filter each level from the previous one (True)
                    or level 0. HDR sources are always box filtered.
        swizzle, force_alpha, key_values and the mip options need a backend library with compression options (ValueError otherwise).
        mip_levels: None, or a list of user-supplied mipmap levels 1, 2, ... (up to 15) of `image` (level 0), each the same kind of image
                    as `image` (Pillow or uint8 for LDR, float32 for HDR) and half the size of the previous level (rounded down, minimum
                    1). Don't also set BasisFlags.GEN_MIPS_CLAMP / GEN_MIPS_WRAP. Needs a backend library with user-supplied levels
                    (ValueError otherwise); an invalid level chain makes compression fail (BasisuEncodeError).
        ensure_divisible_by_4: None (the default: off), "replicate", "resize" or "point": makes `image`'s width and height divisible by 4 before
                    compression, rounding each up to the next multiple of 4 on its own (e.g. 61x37 -> 64x40); an image that is already
                    divisible is untouched. The output records the new size, and generated mips follow it. Some D3D10/11/12 devices need a BC
                    texture's top mip level divisible by 4 (UnalignedBlockTexturesSupported = FALSE, see
                    https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_feature_data_d3d12_options8).
                    "replicate" duplicates the right/bottom edge pixels (CLI -ensure_divisible_by_4_replicate): not for tiling textures.
                    "resize" resamples the image with the tent filter (CLI -ensure_divisible_by_4_resize; the filter can't be changed here);
                    edges clamped, or wrapped with BasisFlags.GEN_MIPS_WRAP (use that for tiling textures; it also generates mipmaps); LDR
                    sRGB data is filtered in linear light, HDR in linear float.
                    "point" enlarges the image using nearest-neighbor point sampling (CLI -ensure_divisible_by_4_point; no filtering, blur,
                    or ringing, for both LDR and HDR). Not with mip_levels
                    (supplied levels can't be padded, resized, or point-resampled: a warning is printed if `image` isn't divisible by 4). With status output
                    (BasisFlags.PRINT_STATUS) it prints one line when it pads, resizes, or point-resamples. True/False and other values raise ValueError (the
                    modes are named). Needs a backend library that supports the mode (ValueError otherwise; "resize" and "point" need newer ones).
        low_level_quality: the C API's low-level float quality (bu_compress_texture()'s last parameter), for quality=-1 only (with
                    the codec-specific level in the low 8 bits of flags): the UASTC LDR 4x4 RDO quality scalar (> 0 enables RDO),
                    the XUASTC LDR weight grid DCT quality (1-100; 0 = no DCT), the UASTC HDR 6x6 lambda, ... 0.0 (the default) = not
                    used. ValueError if it's not 0.0 and quality isn't -1.
        """
        if num_threads < 0:
            raise ValueError("compress(): num_threads must be >= 0")
        ensure_div4_mode = _ensure_div4_mode(ensure_divisible_by_4)
        low_level_quality = float(low_level_quality)
        if (low_level_quality != 0.0) and (quality != -1):
            raise ValueError("compress(): low_level_quality is only used with quality=-1")
        if normal_map:
            known = self.get_known_flags()
            if (known is None) or (not (known & BasisFlags.NORMAL_MAP)):
                raise ValueError("compress(): normal_map=True needs a backend library that supports BasisFlags.NORMAL_MAP")
            flags = (flags & ~BasisFlags.SRGB) | BasisFlags.NORMAL_MAP
        if xubc7_exact_opaque_alpha:
            known = self.get_known_flags()
            if (known is None) or (not (known & BasisFlags.XUBC7_EXACT_OPAQUE_ALPHA)):
                raise ValueError("compress(): xubc7_exact_opaque_alpha=True needs a backend library that supports BasisFlags.XUBC7_EXACT_OPAQUE_ALPHA")
            flags |= BasisFlags.XUBC7_EXACT_OPAQUE_ALPHA

        if lrdo_level:
            if flags & (BasisFlags.LRDO_LEVEL_MASK << BasisFlags.LRDO_LEVEL_SHIFT):
                raise ValueError("compress(): pass the LRDO level either as lrdo_level or in flags, not both")
            flags |= BasisFlags.lrdo_level(lrdo_level)

        rgba_bytes, w, h, is_hdr = self._convert_input_to_rgba_bytes(image)

        levels = []
        for i, level_image in enumerate(mip_levels or []):
            data, lw, lh, level_hdr = self._convert_input_to_rgba_bytes(level_image)
            if level_hdr != is_hdr:
                raise ValueError(f"compress(): mip_levels[{i}] must be {'float32 (HDR)' if is_hdr else 'LDR (Pillow or uint8)'} like image")
            levels.append((data, lw, lh))
        if len(levels) > 15:
            raise ValueError("compress(): at most 15 mip_levels (levels 1-15)")

        # Auto-select format if user passed -1
        if format == -1:
            if is_hdr:
                format = BasisTexFormat.cUASTC_HDR_6x6
            else:
                format = BasisTexFormat.cXUASTC_LDR_6x6

        self.last_stats = None

        opts = _CompressOptions(compute_stats, num_threads, BasisOption.swizzle(swizzle) if swizzle is not None else BasisOption.SWIZZLE_IDENTITY,
                                force_alpha, key_values,
                                BasisMipFilter.from_name(mip_filter) if mip_filter is not None else BasisMipFilter.KAISER,
                                1 if mip_smallest_dim is None else int(mip_smallest_dim), mip_renormalize, mip_fast, ensure_div4_mode)
        if self._native:
            return self._compress_native(rgba_bytes, w, h, format, quality, effort, flags, is_hdr, opts, levels, low_level_quality)
        else:
            return self._compress_wasm(rgba_bytes, w, h, format, quality, effort, flags, is_hdr, opts, levels, low_level_quality)
            
    def get_version(self):
        """Return the backend library's version, BASISU_LIB_VERSION (e.g. 300 for v3.00)."""
        b = self._native if self._native else self._wasm
        return b.get_version()

    def get_known_flags(self):
        """
        Return the mask of `flags` bits the backend library accepts (compress() fails if any other bit is set),
        or None if the library predates this query (it then accepts only bits 0-33, i.e. no LRDO level field).
        """
        b = self._native if self._native else self._wasm
        fn = getattr(b, "get_known_flags", None)
        return fn() if fn else None

    def get_error_string(self, error_code):
        """
        Return the backend library's readable description of a BasisCompError code (its name and a short explanation;
        "unknown error" for an unknown code), or None if the library predates bu_get_error_string().
        """
        b = self._native if self._native else self._wasm
        fn = getattr(b, "get_error_string", None)
        return fn(error_code) if fn else None

    def is_lrdo_supported(self, format):
        """
        Return True if compress(..., lrdo_level=N) has an effect for this BasisTexFormat with the backend library:
        XUBC7 always, XUASTC LDR and plain ASTC LDR if the library was built with XUASTC LDR LRDO, False otherwise
        (other formats ignore it; libraries predating this query can't take an LRDO level at all).
        """
        b = self._native if self._native else self._wasm
        fn = getattr(b, "is_lrdo_supported", None)
        return bool(fn(format)) if fn else False

    def compress_float32(self, arr, **kwargs):
        if not isinstance(arr, np.ndarray) or arr.dtype != np.float32:
            raise ValueError("compress_float32 requires float32 NumPy HxWx4 array")

        return self.compress(arr, **kwargs)

    # ------------------------------------------------------
    # Native backend
    # ------------------------------------------------------
    def _compress_native(self, bytes_data, w, h, fmt, quality, effort, flags, is_hdr, opts, mip_levels, low_level_quality):
        enc = self._native

        params = enc.new_params()

        buf_ptr = None
        level_ptrs = []
        try:
            buf_ptr = _alloc_checked(enc, len(bytes_data), "the source image")

            # Write raw bytes (uint8 or float32)
            ctypes.memmove(buf_ptr, bytes_data, len(bytes_data))

            if is_hdr:
                ok = enc.set_image_float_rgba(params, 0, buf_ptr, w, h, w * 16)  # 4 floats = 16 bytes per pixel
            else:
                ok = enc.set_image_rgba32(params, 0, buf_ptr, w, h, w * 4)

            if not ok:
                raise BasisuError("Native encoder: set_image failed (HDR or LDR)")

            _set_mip_levels(enc, params, mip_levels, is_hdr, lambda ptr, data: ctypes.memmove(ptr, data, len(data)), level_ptrs)

            _apply_options(enc, params, opts)

            ok = enc.compress(params, fmt, quality, effort, flags, low_level_quality)
            if not ok:
                raise _encode_error(enc, params, "Native encoder: compress() failed")

            size = enc.get_comp_data_size(params)
            ofs = enc.get_comp_data_ofs(params)
            blob = enc.read_memory(ofs, size)
            self.last_stats = _read_stats(getattr(enc, "get_stat", None), params) if opts.compute_stats else None
            return blob

        finally:
            enc.delete_params(params)
            if buf_ptr:
                enc.free(buf_ptr)
            for ptr in level_ptrs:
                enc.free(ptr)

    # ------------------------------------------------------
    # WASM backend
    # ------------------------------------------------------
    def _compress_wasm(self, bytes_data, w, h, fmt, quality, effort, flags, is_hdr, opts, mip_levels, low_level_quality):
        enc = self._wasm

        params = enc.new_params()

        buf_ptr = None
        level_ptrs = []
        try:
            buf_ptr = _alloc_checked(enc, len(bytes_data), "the source image")
            enc.write_bytes(buf_ptr, bytes_data)

            if is_hdr:
                ok = enc.set_image_float_rgba(params, 0, buf_ptr, w, h, w * 16)
            else:
                ok = enc.set_image_rgba32(params, 0, buf_ptr, w, h, w * 4)

            if not ok:
                raise BasisuError("WASM encoder: set_image failed (HDR or LDR)")

            _set_mip_levels(enc, params, mip_levels, is_hdr, enc.write_bytes, level_ptrs)

            _apply_options(enc, params, opts)

            ok = enc.compress(params, fmt, quality, effort, flags, low_level_quality)
            if not ok:
                raise _encode_error(enc, params, "WASM encoder: compress() failed")

            size = enc.get_comp_data_size(params)
            ofs = enc.get_comp_data_ofs(params)
            blob = enc.read_bytes(ofs, size)
            self.last_stats = _read_stats(enc.get_stat, params) if opts.compute_stats else None
            return blob

        finally:
            enc.delete_params(params)
            if buf_ptr:
                enc.free(buf_ptr)
            for ptr in level_ptrs:
                enc.free(ptr)

    # ------------------------------------------------------
    # Image conversion
    # ------------------------------------------------------
    def _convert_input_to_rgba_bytes(self, image):
        """
        Accept:
          - Pillow Image (LDR) -> returns uint8 bytes
          - NumPy uint8 LDR -> returns uint8 bytes
          - NumPy float32 HDR -> returns float32 bytes
        Returns (bytes, width, height, is_hdr)
        """

        # Pillow image -> LDR
        if (not isinstance(image, np.ndarray)) and _is_pil_image(image):
            image = image.convert("RGBA")
            arr = np.array(image, dtype=np.uint8)
            h, w = arr.shape[:2]
            return arr.tobytes(), w, h, False

        # NumPy array
        elif isinstance(image, np.ndarray):

            # HDR float32 image
            if image.dtype == np.float32:
                if image.ndim != 3 or image.shape[2] not in (3,4):
                    raise ValueError("HDR NumPy image must be HxWx3 or HxWx4 float32")

                h, w, c = image.shape

                # Expand RGB -> RGBA if needed
                if c == 3:
                    alpha = np.ones((h, w, 1), dtype=np.float32)
                    arr = np.concatenate([image, alpha], axis=2)
                else:
                    arr = image

                return arr.tobytes(), w, h, True

            # LDR uint8 image
            if image.dtype == np.uint8:
                if image.ndim != 3 or image.shape[2] not in (3,4):
                    raise ValueError("LDR NumPy image must be HxWx3 or HxWx4 uint8")

                h, w, c = image.shape

                if c == 3:
                    alpha = np.full((h, w, 1), 255, dtype=np.uint8)
                    arr = np.concatenate([image, alpha], axis=2)
                else:
                    arr = image

                return arr.tobytes(), w, h, False

            raise ValueError("NumPy image must be uint8 (LDR) or float32 (HDR)")

        else:
            raise TypeError("compress() expects Pillow Image or NumPy array")
