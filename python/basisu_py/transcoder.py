# basisu_py/transcoder.py
import numpy as np
from dataclasses import dataclass, field
from typing import Optional, Tuple
from pathlib import Path

from basisu_py.errors import BasisuTranscodeError
from basisu_py.constants import (
    BasisTexFormat,
    TranscoderTextureFormat,
    TranscodeDecodeFlags,
    TranscoderCaps,
    DDSFormat,
    RTEncodeFlags,
    RTEncodeBC7F,
    BasisOption,
)

import importlib
import ctypes
import logging
import numbers
import struct

logger = logging.getLogger(__name__)


# ---------------------------------------------------------------------------
# Real-time raster encoding (Transcoder.rt_encode()): argument checks. Every caller error is caught here, before the library is
# called: the library asserts on caller errors in Debug builds.
# ---------------------------------------------------------------------------

# The targets (basisu_rt_encode_is_format_supported()), and their names: the basisu tool's -rt_format names (case-insensitive), plus
# "astc" (= astc4x4), "etc2" (= etc2_rgba, as in choose_transcoder_format()) and the TF_ names' etc2_eac_r11 / etc2_eac_rg11.
RT_ENCODE_FORMATS = (
    TranscoderTextureFormat.TF_BC1_RGB, TranscoderTextureFormat.TF_BC2_RGBA, TranscoderTextureFormat.TF_BC3_RGBA,
    TranscoderTextureFormat.TF_BC4_R, TranscoderTextureFormat.TF_BC5_RG, TranscoderTextureFormat.TF_BC7_RGBA,
    TranscoderTextureFormat.TF_ETC1_RGB, TranscoderTextureFormat.TF_ETC2_RGB, TranscoderTextureFormat.TF_ETC2_RGBA,
    TranscoderTextureFormat.TF_ASTC_LDR_4X4_RGBA, TranscoderTextureFormat.TF_ETC2_EAC_R11, TranscoderTextureFormat.TF_ETC2_EAC_RG11,
)

_RT_FORMAT_NAMES = {
    "bc1": TranscoderTextureFormat.TF_BC1_RGB,
    "bc2": TranscoderTextureFormat.TF_BC2_RGBA,
    "bc3": TranscoderTextureFormat.TF_BC3_RGBA,
    "bc4": TranscoderTextureFormat.TF_BC4_R,
    "bc5": TranscoderTextureFormat.TF_BC5_RG,
    "bc7": TranscoderTextureFormat.TF_BC7_RGBA,
    "etc1": TranscoderTextureFormat.TF_ETC1_RGB,
    "etc2_rgb": TranscoderTextureFormat.TF_ETC2_RGB,
    "etc2_rgba": TranscoderTextureFormat.TF_ETC2_RGBA,
    "etc2": TranscoderTextureFormat.TF_ETC2_RGBA,
    "astc4x4": TranscoderTextureFormat.TF_ASTC_LDR_4X4_RGBA,
    "astc": TranscoderTextureFormat.TF_ASTC_LDR_4X4_RGBA,
    "eac_r11": TranscoderTextureFormat.TF_ETC2_EAC_R11,
    "etc2_eac_r11": TranscoderTextureFormat.TF_ETC2_EAC_R11,
    "eac_rg11": TranscoderTextureFormat.TF_ETC2_EAC_RG11,
    "etc2_eac_rg11": TranscoderTextureFormat.TF_ETC2_EAC_RG11,
}


def _rt_tfmt(tfmt) -> int:
    """tfmt (a TranscoderTextureFormat value or an rt_encode() format name) -> a TranscoderTextureFormat value in range."""
    if isinstance(tfmt, str):
        t = _RT_FORMAT_NAMES.get(tfmt.strip().lower())
        if t is None:
            raise ValueError(f"unknown rt_encode() format {tfmt!r}: expected one of {', '.join(_RT_FORMAT_NAMES)}, "
                             "or a TranscoderTextureFormat value")
        return t
    if isinstance(tfmt, bool) or not isinstance(tfmt, numbers.Integral):
        raise TypeError(f"tfmt must be a TranscoderTextureFormat value (int) or a format name, got {type(tfmt).__name__}")
    t = int(tfmt)
    if not (0 <= t < TranscoderTextureFormat.TOTAL):
        raise ValueError(f"tfmt {t} is out of range (0-{TranscoderTextureFormat.TOTAL - 1})")
    return t


def _rt_flags(flags) -> int:
    if isinstance(flags, bool) or not isinstance(flags, numbers.Integral):
        raise TypeError(f"flags must be an int (RTEncodeFlags bits), got {type(flags).__name__}")
    f = int(flags)
    if (f < 0) or (f & ~RTEncodeFlags.ALL):
        raise ValueError(f"flags {f:#x} has unknown bits (see RTEncodeFlags)")
    return f


def _rt_swizzle(swizzle) -> int:
    """None (default: BasisOption.SWIZZLE_DEFAULT; 2-component gray+alpha input to BC5/EAC RG11 stores gray and alpha, all other
    inputs/formats use identity), a 4 character string ("rgba", "rrra", "0003") or 4 source channel indices 0-3 -> the packed swizzle.
    A packed int isn't accepted (the C API's 0 is R,R,R,R, not the identity)."""
    if swizzle is None:
        return BasisOption.SWIZZLE_DEFAULT
    if isinstance(swizzle, (bool, numbers.Number)):
        raise ValueError(f"swizzle {swizzle!r}: pass a 4 character string (e.g. \"rgba\") or 4 source channel indices, not a packed int")
    if isinstance(swizzle, str):
        return BasisOption.swizzle(swizzle)
    try:
        idx = list(swizzle)
    except TypeError:
        raise ValueError(f"swizzle {swizzle!r}: expected a 4 character string or 4 source channel indices 0-3") from None
    if any(isinstance(i, bool) or not isinstance(i, numbers.Integral) for i in idx):
        raise ValueError(f"swizzle {swizzle!r}: expected 4 source channel indices 0-3")
    return BasisOption.swizzle([int(i) for i in idx])


def _rt_bc7f(name, value) -> int:
    """bc7f_flags / astc_bc7f_flags: None -> 0 (the C API's default); else a nonzero valid bc7f flags value (RTEncodeBC7F)."""
    if value is None:
        return 0
    if isinstance(value, bool) or not isinstance(value, numbers.Integral):
        raise TypeError(f"{name} must be None or an int (RTEncodeBC7F), got {type(value).__name__}")
    v = int(value)
    if v == 0:
        raise ValueError(f"{name}=0: pass None for the default (the C API can't request bc7f's flags value 0)")
    if not RTEncodeBC7F.is_valid(v):
        raise ValueError(f"{name} {v:#x} is invalid (see RTEncodeBC7F.is_valid())")
    return v


def _rt_image(image):
    """image -> (array, width, height, num_comps): a numpy uint8 HxW / HxWxC (C = 1-4) array, or a Pillow L/LA/RGB/RGBA image."""
    if isinstance(image, np.ndarray):
        arr = image
    else:
        try:
            from PIL import Image as _PILImage   # lazily: transcoder.py doesn't need Pillow otherwise
        except ImportError:
            _PILImage = None
        if (_PILImage is None) or (not isinstance(image, _PILImage.Image)):
            raise TypeError(f"rt_encode() needs a numpy uint8 array or a Pillow image, got {type(image).__name__}")
        if image.mode not in ("L", "LA", "RGB", "RGBA"):
            raise ValueError(f"rt_encode(): unsupported Pillow image mode {image.mode!r} (L, LA, RGB or RGBA): use img.convert(\"RGB\") "
                             "or img.convert(\"RGBA\")")
        arr = np.asarray(image)
    if arr.dtype != np.uint8:
        raise ValueError(f"rt_encode() needs uint8 data, got {arr.dtype}")
    if arr.ndim == 2:
        nc = 1
    elif (arr.ndim == 3) and (1 <= arr.shape[2] <= 4):
        nc = arr.shape[2]
    else:
        raise ValueError(f"rt_encode() needs an HxW or HxWxC (C = 1-4) array, got shape {arr.shape}")
    h, w = arr.shape[0], arr.shape[1]
    if (w == 0) or (h == 0):
        raise ValueError(f"rt_encode(): empty image ({w}x{h})")
    return arr, w, h, nc


def _rt_check_size(w, h, nc, bytes_per_block):
    """The C API's size limits (basisu_rt_encode.inl validate(); read_memory() takes a uint32 size). Returns (out_bytes, out_blocks)."""
    if (w > 0xFFFFFFFF) or (h > 0xFFFFFFFF) or (w * nc > 0xFFFFFFFF):
        raise ValueError(f"rt_encode(): image too large ({w}x{h}, {nc} components)")
    blocks = ((w + 3) // 4) * ((h + 3) // 4)
    out_bytes = blocks * bytes_per_block
    if (blocks > 0xFFFFFFFF) or (out_bytes > 0xFFFFFFFF):
        raise ValueError(f"rt_encode(): output too large ({blocks} blocks, {out_bytes} bytes; the limit is 2^32 - 1 bytes)")
    return out_bytes, blocks


def _rt_native_pitch(arr, w, h, nc):
    """The source row pitch (bytes; 0 = tight) if the native backend can read arr's memory as is (each row's texels contiguous,
    a positive row stride that fits 32 bits), else None (copy with np.ascontiguousarray())."""
    s = arr.strides
    if arr.ndim == 3:
        if (nc > 1) and (s[2] != 1):
            return None
        if (w > 1) and (s[1] != nc):
            return None
    elif (w > 1) and (s[1] != 1):
        return None
    if h == 1:
        return 0
    if (s[0] < w * nc) or (s[0] > 0xFFFFFFFF):
        return None
    return s[0]


def _buffer_bytes(obj, what, kind):
    """Return the raw bytes of a buffer-protocol object (bytes, bytearray, memoryview, NumPy array, array.array, ...), in C order
    (a non-contiguous buffer is copied in C order too). The byte count is len() of the result, never len(obj): len() of a
    multi-dimensional or non-byte buffer is its first dimension, and write_memory() copies the whole buffer. TypeError for an
    object without the buffer protocol (str, list, ...)."""
    if isinstance(obj, str):
        raise TypeError(f"{what} needs bytes-like {kind} file data (a buffer), got str")
    try:
        mv = memoryview(obj)
    except TypeError:
        raise TypeError(f"{what} needs bytes-like {kind} file data (a buffer), got {type(obj).__name__}") from None
    with mv:
        return mv.tobytes()


# ---------------------------------------------------------------------------
# Enum to select backend
# ---------------------------------------------------------------------------


class TranscoderBackend:
    NATIVE = "native"
    WASM = "wasm"
    AUTO = "auto"


# ---------------------------------------------------------------------------
# Wrapper classes storing pointer+handle
# ---------------------------------------------------------------------------
@dataclass(eq=False)  # identity equality: two handle objects are only interchangeable if they're the same object
class _TranscoderHandle:
    """The shared base of KTX2Handle and DDSHandle (private: the two handle types are distinct, neither is a subclass of the other)."""
    ptr: int
    handle: int
    _owner: "Transcoder" = field(default=None, repr=False, compare=False)  # the Transcoder that opened it
    _token: object = field(default=None, repr=False, compare=False)        # identifies this open in the owner's table

    @property
    def closed(self):
        return (self.handle == 0) or (self._owner is None) or (self._owner._live_entry(self) is None)

    def close(self):
        if self.closed:
            return
        self._owner.close(self)

    def __copy__(self):
        raise TypeError(f"{type(self).__name__} can't be copied")

    def __deepcopy__(self, memo):
        raise TypeError(f"{type(self).__name__} can't be copied")

    def __reduce__(self):
        raise TypeError(f"{type(self).__name__} can't be pickled")

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc, tb):
        self.close()
        return False


@dataclass(eq=False)
class KTX2Handle(_TranscoderHandle):
    """
    An open KTX2 file, returned by Transcoder.open(). Close it with Transcoder.close(h) or h.close(), or use it as a
    context manager ("with tr.open(data) as h: ..."). Closing is idempotent; using a closed handle raises ValueError.
    A handle is bound to the Transcoder that opened it: using it with another Transcoder raises ValueError. The
    Transcoder tracks its open handles, so a copy of a handle (or one built by hand) can't be used to reach a closed
    or foreign file. A Transcoder and its handles must not be used from several threads at once. (The Transcoder's raw
    ktx2_* backend attributes take raw handles and do no validation: use the wrapper methods.)
    """


@dataclass(eq=False)
class DDSHandle(_TranscoderHandle):
    """
    An open .DDS file, returned by Transcoder.open_dds(). The same rules as KTX2Handle: close it with Transcoder.close(h) or
    h.close(), or use it as a context manager; closing is idempotent; a closed handle, or one used with another Transcoder,
    raises ValueError; it can't be copied or pickled. The DDS methods take only a DDSHandle and the KTX2 methods only a KTX2Handle
    (the other type raises TypeError). Not thread-safe: don't use a handle (or its Transcoder) from several threads at once.
    """


@dataclass(frozen=True)
class DDSInfo:
    """Transcoder.get_dds_info(): a .DDS file's header information."""
    width: int
    height: int
    levels: int          # mipmap levels (>= 1)
    layers: int          # array layers: 0 = not an array (the KTX2 convention), so the layer indices are 0 to max(layers, 1) - 1
    faces: int           # 6 for cubemaps, else 1
    is_cubemap: bool
    has_alpha: bool      # format level, not a scan of the texels: True for BC1 (1-bit punchthrough alpha), BC2, BC3, BC7, alpha layouts
    is_srgb: bool        # a hint: False for DX10 *_UNORM formats that have an *_SRGB variant, BC4/BC5/BC6H, R8/R8G8 and A8; else True
                         # (DX10 *_SRGB, DX10 16-bit color, and DX9 files, which carry no colorspace)
    is_hdr: bool         # BC6H: only the HDR targets (TF_BC6H, TF_ASTC_HDR_4X4_RGBA, TF_RGB_HALF, TF_RGBA_HALF, TF_RGB_9E5)
    tfmt: int            # the closest TranscoderTextureFormat: BC1/BC3/BC4/BC5/BC7/BC6H; BC2: TF_BC3_RGBA (a hint); 16-bit layouts:
                         # TF_RGB565 (6-bit green) or TF_RGBA4444; other uncompressed layouts: TF_RGBA32. See tfmt_is_passthrough.
    dds_format: int      # the exact stored format, a DDSFormat value
    dds_format_name: str

    @property
    def tfmt_is_passthrough(self) -> bool:
        """True when transcoding to tfmt copies the stored bytes: BC1, BC3, BC4, BC5, BC7, BC6H, and A8B8G8R8 (R,G,B,A in memory, e.g.
        DX10 R8G8B8A8_UNORM) to TF_RGBA32. Every other source (BC2, the 16-bit, 24-bit, BGR(A)/X8 and byte layouts) is decoded and
        re-encoded, even to its own tfmt."""
        return self.dds_format in _DDS_PASSTHROUGH_FORMATS


_DDS_PASSTHROUGH_FORMATS = frozenset((DDSFormat.BC1, DDSFormat.BC3, DDSFormat.BC4, DDSFormat.BC5, DDSFormat.BC7, DDSFormat.BC6H,
                                      DDSFormat.A8B8G8R8))


@dataclass(frozen=True)
class DDSLevelInfo:
    """Transcoder.get_dds_level_info(): one image's original dimensions in texels (block targets: ceil(width / 4) x ceil(height / 4) blocks)."""
    width: int
    height: int


@dataclass(frozen=True)
class KTX2Info:
    """Transcoder.get_ktx2_info(): a KTX2 file's header information (the KTX2 counterpart of DDSInfo). Every field is the value of
    the matching KTX2 query method (get_width(), is_srgb(), get_dfd_color_model()...)."""
    width: int
    height: int
    levels: int                  # mipmap levels (>= 1)
    layers: int                  # array layers: 0 = not an array, so the layer indices are 0 to max(layers, 1) - 1
    faces: int                   # 6 for cubemaps, else 1
    is_cubemap: bool
    basis_tex_format: int        # a BasisTexFormat value
    format_name: str             # e.g. "ETC1S", "UASTC LDR 4x4", "XUASTC LDR 6x6", "ASTC LDR 8x8", "XUBC7", "UASTC HDR 4x4", "ASTC HDR 6x6", "ASTC HDR 10x8", "BC7"
    block_width: int             # the file's block size (4x4 for ETC1S / UASTC LDR 4x4 / UASTC HDR 4x4 / XUBC7)
    block_height: int
    has_alpha: bool
    is_srgb: bool
    is_hdr: bool
    is_ldr: bool
    is_video: bool
    is_etc1s: bool
    is_uastc_ldr_4x4: bool
    is_xuastc_ldr: bool
    is_astc_ldr: bool
    is_xubc7: bool
    is_hdr_4x4: bool             # UASTC HDR 4x4 or standard ASTC HDR 4x4 (BasisTexFormat.cASTC_HDR_4x4); see basis_tex_format
    is_hdr_6x6: bool             # ASTC HDR 6x6 or UASTC HDR 6x6 (intermediate). Both False for standard ASTC HDR 5x4-12x12 (block_width/height)
    deblocking_filter_index: int  # the DeblockFilterID key's value (0 if the file has none)
    dfd_flags: int
    dfd_total_samples: int
    dfd_channel_id0: int
    dfd_channel_id1: int
    dfd_color_model: int
    dfd_color_primaries: int
    dfd_transfer_func: int
    hdr_map_range: Optional[Tuple[float, float]]  # HDR files: (scale, offset) from the "KTXmapRange" key (see get_hdr_map_range()), else None (also for
                                 # every LDR file, and with a backend library that predates KTX2 key/value access)
    ldr_hdr_upconversion_nit_multiplier: float
    is_bc: bool = False          # a standard BC1-5/BC7/BC6H KTX2 file (basis_tex_format BasisTexFormat.cBC1..cBC6H, KTX2-read-only; BC6H is HDR)
    vk_format: int = 0           # the header's vkFormat (0 = VK_FORMAT_UNDEFINED for the Basis supercompressed formats; e.g. 145 = BC7_UNORM).
                                 # 0 with a backend library that predates bt_ktx2_get_vk_format()


@dataclass(frozen=True)
class KTX2LevelInfo:
    """Transcoder.get_ktx2_level_info(): one image (mipmap level, array layer, cubemap face) of a KTX2 file."""
    level: int
    layer: int
    face: int
    orig_width: int              # the image's dimensions in texels
    orig_height: int
    actual_width: int            # orig_width/height rounded up to whole blocks (the file's block size)
    actual_height: int
    num_blocks_x: int            # the file's blocks (its own block size)
    num_blocks_y: int
    total_blocks: int
    alpha_flag: bool
    iframe_flag: bool            # video: True for I-frames
    num_stripes: Optional[int]   # XUASTC LDR / XUBC7: the image's stripe count (1 = not striped, 2-16: the stripes can be transcoded in
                                 # parallel with a job pool); every other format: 1. 0 if the image's stripe data can't be read (corrupt
                                 # file data). None with a backend library that predates the query.


@dataclass(frozen=True)
class TranscoderFormatInfo:
    """Transcoder.format_info(tfmt): one transcode target's properties (from the library's basis_* format helpers)."""
    tfmt: int                    # the TranscoderTextureFormat member
    name: str                    # its constant's name, e.g. "TF_BC7_RGBA"
    is_compressed: bool          # False for the uncompressed targets (RGBA32, RGB565, BGR565, RGBA4444, RGB/RGBA half, RGB 9E5)
    block_width: int             # compressed: the block size in texels (e.g. 4x4, ASTC 6x6, FXT1 8x4); uncompressed: 1x1 (one pixel)
    block_height: int
    bytes_per_block_or_pixel: int  # compressed: bytes per block; uncompressed: bytes per pixel
    is_hdr: bool
    is_astc: bool
    has_alpha: bool              # the library's basis_transcoder_format_has_alpha(): the target can store alpha
    num_channels: int            # 1 (BC4, EAC R11), 2 (BC5, EAC RG11), 4 for targets with alpha, else 3

    @property
    def bytes_per_block(self):
        """Bytes per block of a compressed target, None for an uncompressed one."""
        return self.bytes_per_block_or_pixel if self.is_compressed else None

    @property
    def bytes_per_pixel(self):
        """Bytes per pixel of an uncompressed target, None for a compressed one."""
        return None if self.is_compressed else self.bytes_per_block_or_pixel


_ONE_CHANNEL_TFMTS = frozenset((TranscoderTextureFormat.TF_BC4_R, TranscoderTextureFormat.TF_ETC2_EAC_R11))
_TWO_CHANNEL_TFMTS = frozenset((TranscoderTextureFormat.TF_BC5_RG, TranscoderTextureFormat.TF_ETC2_EAC_RG11))


def _ktx2_format_name(btf, block_width, block_height) -> str:
    """A KTX2 file's format as a short name, from its BasisTexFormat value and block size."""
    fixed = {BasisTexFormat.cETC1S: "ETC1S", BasisTexFormat.cUASTC_LDR_4x4: "UASTC LDR 4x4", BasisTexFormat.cUASTC_HDR_4x4: "UASTC HDR 4x4",
             BasisTexFormat.cASTC_HDR_6x6: "ASTC HDR 6x6", BasisTexFormat.cUASTC_HDR_6x6: "UASTC HDR 6x6", BasisTexFormat.cXUBC7: "XUBC7",
             BasisTexFormat.cBC1: "BC1", BasisTexFormat.cBC2: "BC2", BasisTexFormat.cBC3: "BC3", BasisTexFormat.cBC4: "BC4", BasisTexFormat.cBC5: "BC5",
             BasisTexFormat.cBC7: "BC7", BasisTexFormat.cBC6H: "BC6H", BasisTexFormat.cASTC_HDR_4x4: "ASTC HDR 4x4"}
    if btf in fixed:
        return fixed[btf]
    if BasisTexFormat.cXUASTC_LDR_4x4 <= btf <= BasisTexFormat.cXUASTC_LDR_12x12:
        return f"XUASTC LDR {block_width}x{block_height}"
    if BasisTexFormat.cASTC_LDR_4x4 <= btf <= BasisTexFormat.cASTC_LDR_12x12:
        return f"ASTC LDR {block_width}x{block_height}"
    if BasisTexFormat.cASTC_HDR_5x4 <= btf <= BasisTexFormat.cASTC_HDR_12x12:
        return f"ASTC HDR {block_width}x{block_height}"
    return f"basis tex format {btf}"


def _use_job_pool_arg(use_job_pool):
    """use_job_pool: None (use the job pool if one is set), True (the same, explicitly) or False (never)."""
    if (use_job_pool is not None) and (not isinstance(use_job_pool, bool)):
        raise TypeError(f"use_job_pool must be None, True or False, got {type(use_job_pool).__name__}")
    return use_job_pool


# The backend function names DDS transcoding needs (lazily looked up: a backend library that predates them still loads).
_DDS_FUNCS = (
    "dds_open", "dds_close", "dds_get_width", "dds_get_height", "dds_get_levels", "dds_get_layers", "dds_get_faces",
    "dds_get_format", "dds_get_dds_format", "dds_has_alpha", "dds_is_srgb", "dds_is_hdr", "dds_is_transcode_format_supported",
    "dds_get_level_orig_width", "dds_get_level_orig_height", "dds_get_level_transcoded_size_in_bytes",
    "dds_get_level_transcoded_size_in_blocks_or_pixels", "dds_transcode_image_level",
)

_DDS_MIN_FILE_SIZE = 128   # "DDS " + the 124 byte DDS_HEADER

def _int_arg(name, value, lo, hi) -> int:
    """An int argument in [lo, hi]: TypeError for a non-int (bool included), ValueError if out of range. Used by the KTX2 and DDS
    methods and the basis_* helpers, so that no caller-supplied value reaches the library unchecked (it asserts on caller errors in
    Debug builds)."""
    if isinstance(value, bool) or not isinstance(value, numbers.Integral):
        raise TypeError(f"{name} must be an int, got {type(value).__name__}")
    v = int(value)
    if not (lo <= v <= hi):
        raise ValueError(f"{name} {v} is out of range ({lo}-{hi})")
    return v


_dds_int = _int_arg


def _channel_arg(name, value) -> int:
    """channel0/channel1: an int in [-1, 3] (-1 = auto (the default), 0-3 = R, G, B, A). TypeError for a non-int, ValueError (the
    CLIs' -transcode_channels wording) if out of range."""
    if isinstance(value, bool) or not isinstance(value, numbers.Integral):
        raise TypeError(f"{name} must be an int, got {type(value).__name__}")
    v = int(value)
    if not (-1 <= v <= 3):
        raise ValueError(f"{name}: expected an integer in [-1,3], got {v}")
    return v

_MAX_JOB_POOL_EXTRA_THREADS = 256   # the C API's BT_MAX_JOB_POOL_EXTRA_THREADS

# basist::basis_tex_format's value count (cTotalFormats): BasisTexFormat has no TOTAL member.
_BASIS_TEX_FORMAT_TOTAL = 1 + max(v for k, v in vars(BasisTexFormat).items() if k.startswith("c") and isinstance(v, int))


def _tfmt_arg(tfmt, name="tfmt") -> int:
    """A TranscoderTextureFormat value (int, 0 to TOTAL - 1)."""
    return _int_arg(name, tfmt, 0, TranscoderTextureFormat.TOTAL - 1)


def _btf_arg(basis_tex_fmt, name="basis_tex_fmt") -> int:
    """A BasisTexFormat value (int, 0 to cASTC_HDR_12x12, the last value)."""
    return _int_arg(name, basis_tex_fmt, 0, _BASIS_TEX_FORMAT_TOTAL - 1)


def _flags_arg(decode_flags) -> int:
    """decode_flags: TranscodeDecodeFlags bits, a uint32 (the C API's type)."""
    return _int_arg("decode_flags", decode_flags, 0, 0xFFFFFFFF)


def _basis_tex_format_name(btf) -> str:
    for k, v in vars(BasisTexFormat).items():
        if k.startswith("c") and v == btf:
            return k
    return f"UNKNOWN({btf})"


# The pointer-free basis_* helpers (public Transcoder attributes): every argument is checked before the library is called (their C API
# functions assert on an out of range format in Debug builds). Name -> the argument checks, in order.
_BASIS_HELPER_ARGS = {
    "basis_tex_format_is_xuastc_ldr": (_btf_arg,),
    "basis_tex_format_is_astc_ldr": (_btf_arg,),
    "basis_tex_format_is_xubc7": (_btf_arg,),
    "basis_tex_format_get_block_width": (_btf_arg,),
    "basis_tex_format_get_block_height": (_btf_arg,),
    "basis_tex_format_is_hdr": (_btf_arg,),
    "basis_tex_format_is_ldr": (_btf_arg,),
    "basis_get_bytes_per_block_or_pixel": (_tfmt_arg,),
    "basis_transcoder_format_has_alpha": (_tfmt_arg,),
    "basis_transcoder_format_is_hdr": (_tfmt_arg,),
    "basis_transcoder_format_is_ldr": (_tfmt_arg,),
    "basis_transcoder_texture_format_is_astc": (_tfmt_arg,),
    "basis_transcoder_format_is_uncompressed": (_tfmt_arg,),
    "basis_get_uncompressed_bytes_per_pixel": (_tfmt_arg,),
    "basis_get_block_width": (_tfmt_arg,),
    "basis_get_block_height": (_tfmt_arg,),
    "basis_get_transcoder_texture_format_from_basis_tex_format": (_btf_arg,),
    "basis_is_format_supported": (_tfmt_arg, _btf_arg),
    "basis_compute_transcoded_image_size_in_bytes": (_tfmt_arg, lambda v: _int_arg("orig_width", v, 1, 0xFFFFFFFF),
                                                     lambda v: _int_arg("orig_height", v, 1, 0xFFFFFFFF)),
}


def _checked_helper(fn, name, checks):
    def helper(*args):
        if len(args) != len(checks):
            raise TypeError(f"{name}() takes {len(checks)} argument{'s' if len(checks) != 1 else ''} ({len(args)} given)")
        return fn(*(check(a) for check, a in zip(checks, args)))
    helper.__name__ = helper.__qualname__ = name
    helper.__doc__ = (f"The C API's bt_{name}(). Raises TypeError for a non-int (or bool) argument, ValueError for an out of range one "
                      "(checked before the library is called).")
    return helper


# ---------------------------------------------------------------------------
# Main Transcoder class
# ---------------------------------------------------------------------------
class Transcoder:
    def __init__(self, backend=TranscoderBackend.AUTO, use_simd=True):
        """
        backend:  TranscoderBackend.AUTO (native, falling back to WASM), NATIVE or WASM.
        use_simd: OK to use the transcoder's optional SIMD (SSE 4.1, WASM SIMD, ARM64 NEON) code paths if they are compiled into the
                  backend and supported by the CPU (checked at runtime). Transcoder output is 100% bit-identical between scalar and
                  all SIMD backends (including the XUASTC LDR weight-grid IDCT).
                  Only the first transcoder initialization has any effect (native backend: once per process; WASM: per instance).
        """
        self._native = None
        self._wasm = None
        self._live = {}   # open KTX2 handles: raw handle -> (token of the KTX2Handle returned by open(), data pointer)
        self._dds_live = {}   # open DDS handles: raw handle -> (token of the DDSHandle returned by open_dds(), data pointer, DDSInfo)
        self.backend_name = None
        self._backend = None

        use_native = False

        # ------------------------------------------------------------------
        # Try native backend first if AUTO or NATIVE
        # ------------------------------------------------------------------
        if backend in (TranscoderBackend.AUTO, TranscoderBackend.NATIVE):
            try:
                native_mod = importlib.import_module("basisu_py.basisu_transcoder_python")
                try:
                    native_mod.init(bool(use_simd))
                except TypeError:
                    # Older native modules bind init() without the use_simd argument
                    native_mod.init()
                self._native = native_mod
                self._backend = native_mod
                self.backend_name = "NATIVE"
                use_native = True
                logger.debug("[Transcoder] Using native backend")
            except Exception as e:
                if backend == TranscoderBackend.NATIVE:
                    # Caller explicitly requested native - fail hard
                    raise BasisuTranscodeError(f"Native transcoder backend failed: {e}")
                logger.info("[Transcoder] Native backend unavailable, falling back to WASM: %s", e)
                self._native = None

        # ------------------------------------------------------------------
        # Fallback to WASM if native is not being used
        # ------------------------------------------------------------------
        if not use_native:
            try:
                from basisu_py.wasm.wasm_transcoder import BasisuWasmTranscoder
            except Exception as e:
                raise BasisuTranscodeError(
                    f"WASM backend cannot be imported: {e}\n"
                    "Ensure that:\n"
                    " - 'wasmtime' is installed\n"
                    " - basisu_py/wasm/*.wasm files are present in the install\n"
                )

            wasm_path = Path(__file__).parent / "wasm" / "basisu_transcoder_module_st.wasm"
            self._wasm = BasisuWasmTranscoder(str(wasm_path))
            self._wasm.load(use_simd)
            self._backend = self._wasm
            self.backend_name = "WASM"
            logger.debug("[Transcoder] Using WASM backend")

        # Finally, bind the unified API to whichever backend we chose
        self._bind_backend(self._backend)

    # -----------------------------------------------------------------------
    # Unified backend binding (native or wasm)
    # -----------------------------------------------------------------------
    def _bind_backend(self, b):
        self._backend = b

        # ------------------ memory operations ------------------
        memory_mapping = [
            ("_alloc",  "alloc"),
            ("_free",   "free"),
            ("_write",  "write_memory"),
            ("_read",   "read_memory"),
        ]

        # ------------------ KTX2 core ------------------
        basis_mapping = [
            # basis_tex_format helpers
            ("basis_tex_format_is_xuastc_ldr", "basis_tex_format_is_xuastc_ldr"),
            ("basis_tex_format_is_astc_ldr",   "basis_tex_format_is_astc_ldr"),
            ("basis_tex_format_is_xubc7",      "basis_tex_format_is_xubc7"),
            ("basis_tex_format_get_block_width",  "basis_tex_format_get_block_width"),
            ("basis_tex_format_get_block_height", "basis_tex_format_get_block_height"),
            ("basis_tex_format_is_hdr", "basis_tex_format_is_hdr"),
            ("basis_tex_format_is_ldr", "basis_tex_format_is_ldr"),

            # transcoder_texture_format helpers
            ("basis_get_bytes_per_block_or_pixel",          "basis_get_bytes_per_block_or_pixel"),
            ("basis_transcoder_format_has_alpha",           "basis_transcoder_format_has_alpha"),
            ("basis_transcoder_format_is_hdr",              "basis_transcoder_format_is_hdr"),
            ("basis_transcoder_format_is_ldr",              "basis_transcoder_format_is_ldr"),
            ("basis_transcoder_texture_format_is_astc",     "basis_transcoder_texture_format_is_astc"),
            ("basis_transcoder_format_is_uncompressed",     "basis_transcoder_format_is_uncompressed"),
            ("basis_get_uncompressed_bytes_per_pixel",      "basis_get_uncompressed_bytes_per_pixel"),
            ("basis_get_block_width",                       "basis_get_block_width"),
            ("basis_get_block_height",                      "basis_get_block_height"),
            ("basis_get_transcoder_texture_format_from_basis_tex_format","basis_get_transcoder_texture_format_from_basis_tex_format"),
            ("basis_is_format_supported",                   "basis_is_format_supported"),
            ("basis_compute_transcoded_image_size_in_bytes","basis_compute_transcoded_image_size_in_bytes"),
        ]
        
        ktx2_mapping = [
        
            ("ktx2_open",  "ktx2_open"),
            ("ktx2_close", "ktx2_close"),

            ("ktx2_get_width",   "ktx2_get_width"),
            ("ktx2_get_height",  "ktx2_get_height"),
            ("ktx2_get_levels",  "ktx2_get_levels"),
            ("ktx2_get_faces",   "ktx2_get_faces"),
            ("ktx2_get_layers",  "ktx2_get_layers"),

            ("ktx2_get_basis_tex_format", "ktx2_get_basis_tex_format"),

            ("ktx2_get_block_width",  "ktx2_get_block_width"),
            ("ktx2_get_block_height", "ktx2_get_block_height"),
            ("ktx2_get_deblocking_filter_index", "ktx2_get_deblocking_filter_index"),
            
            ("ktx2_has_alpha",        "ktx2_has_alpha"),

            # flags
            ("ktx2_is_hdr",            "ktx2_is_hdr"),
            ("ktx2_is_hdr_4x4",        "ktx2_is_hdr_4x4"),
            ("ktx2_is_hdr_6x6",        "ktx2_is_hdr_6x6"),
            ("ktx2_is_ldr",            "ktx2_is_ldr"),
            ("ktx2_is_srgb",           "ktx2_is_srgb"),
            ("ktx2_is_etc1s",          "ktx2_is_etc1s"),
            ("ktx2_is_uastc_ldr_4x4",  "ktx2_is_uastc_ldr_4x4"),
            ("ktx2_is_xuastc_ldr",     "ktx2_is_xuastc_ldr"),
            ("ktx2_is_astc_ldr",       "ktx2_is_astc_ldr"),
            ("ktx2_is_xubc7",          "ktx2_is_xubc7"),
            ("ktx2_is_video",          "ktx2_is_video"),
            ("ktx2_get_ldr_hdr_upconversion_nit_multiplier", "ktx2_get_ldr_hdr_upconversion_nit_multiplier"),
            
            # DFD access
            ("ktx2_get_dfd_flags", "ktx2_get_dfd_flags"),
            ("ktx2_get_dfd_total_samples", "ktx2_get_dfd_total_samples"),
            ("ktx2_get_dfd_channel_id0", "ktx2_get_dfd_channel_id0"),
            ("ktx2_get_dfd_channel_id1", "ktx2_get_dfd_channel_id1"),
            ("ktx2_get_dfd_color_model", "ktx2_get_dfd_color_model"),
            ("ktx2_get_dfd_color_primaries", "ktx2_get_dfd_color_primaries"),
            ("ktx2_get_dfd_transfer_func", "ktx2_get_dfd_transfer_func"),

            # per-level info
            ("ktx2_get_level_orig_width",    "ktx2_get_level_orig_width"),
            ("ktx2_get_level_orig_height",   "ktx2_get_level_orig_height"),
            ("ktx2_get_level_actual_width",  "ktx2_get_level_actual_width"),
            ("ktx2_get_level_actual_height", "ktx2_get_level_actual_height"),

            ("ktx2_get_level_num_blocks_x", "ktx2_get_level_num_blocks_x"),
            ("ktx2_get_level_num_blocks_y", "ktx2_get_level_num_blocks_y"),
            ("ktx2_get_level_total_blocks", "ktx2_get_level_total_blocks"),

            ("ktx2_get_level_alpha_flag",  "ktx2_get_level_alpha_flag"),
            ("ktx2_get_level_iframe_flag", "ktx2_get_level_iframe_flag"),
                        
            # transcoding
            ("ktx2_start_transcoding",   "ktx2_start_transcoding"),
            ("ktx2_transcode_image_level", "ktx2_transcode_image_level"),
            
            # version
            ("_get_version_fn", "get_version"),
        ]

        # Apply all mappings. The memory and ktx2_* functions take raw pointers / handles, so they're private (_ktx2_open etc.): the
        # public methods take KTX2Handles. The basis_* format helpers take no pointers and stay public.
        for public_name, backend_name in memory_mapping:
            setattr(self, public_name, getattr(b, backend_name))
        for public_name, backend_name in ktx2_mapping:
            setattr(self, public_name if public_name.startswith("_") else "_" + public_name, getattr(b, backend_name))
        for public_name, backend_name in basis_mapping:
            setattr(self, public_name, _checked_helper(getattr(b, backend_name), public_name, _BASIS_HELPER_ARGS[public_name]))

    # -----------------------------------------------------------------------
    # Public version query
    # -----------------------------------------------------------------------
    def get_version(self):
        return self._get_version_fn()

    # -----------------------------------------------------------------------
    # Enable library debug printing to stdout (also set BASISU_FORCE_DEVEL_MESSAGES to 1 in transcoder/basisu.h)
    # -----------------------------------------------------------------------        
    def enable_debug_printf(self, flag: bool = True):
        return self._backend.enable_debug_printf(flag)

    # -----------------------------------------------------------------------
    # KTX2 Handle API: open/close + all queries
    # -----------------------------------------------------------------------
    def open(self, ktx2_bytes: bytes) -> KTX2Handle:
        """
        Open KTX2 file data. Raises BasisuTranscodeError (a RuntimeError) if the data isn't a valid/supported KTX2 file (or memory
        allocation fails), TypeError if the argument doesn't support the buffer protocol. ktx2_bytes: bytes, bytearray, memoryview or any
        buffer (e.g. a NumPy array of any shape or dtype, array.array): its raw bytes in C order are the file. The returned handle keeps a
        copy of the data until close().
        """
        data = _buffer_bytes(ktx2_bytes, "open()", "KTX2")
        size = len(data)
        if size > 0xFFFFFFFF:
            raise BasisuTranscodeError(f"open(): KTX2 data too large ({size} bytes)")
        ptr = self._alloc(size)
        if not ptr:
            raise BasisuTranscodeError(f"open(): failed allocating {size} bytes")
        handle = 0
        try:
            self._write(ptr, data)
            handle = self._ktx2_open(ptr, size)
            if not handle:
                raise BasisuTranscodeError(f"open(): not a valid or supported KTX2 file ({size} bytes)")
            token = object()
            self._live[handle] = (token, ptr)   # the table, not the KTX2Handle object, owns the data pointer
            return KTX2Handle(ptr, handle, self, token)
        except BaseException:
            self._live.pop(handle, None)
            try:
                if handle:
                    self._ktx2_close(handle)
            finally:
                self._free(ptr)
            raise

    def _table(self, handle):
        """The open-handle table for a handle object's type (KTX2Handle: _live, DDSHandle: _dds_live)."""
        return self._dds_live if isinstance(handle, DDSHandle) else self._live

    def _live_entry(self, ktx2_handle):
        """Return this Transcoder's table entry ((token, ptr) for KTX2, (token, ptr, DDSInfo) for DDS) for a KTX2Handle or
        DDSHandle, or None if it isn't currently open here."""
        if (ktx2_handle.handle == 0) or (ktx2_handle._token is None) or (ktx2_handle._owner is not self):
            return None
        entry = self._table(ktx2_handle).get(ktx2_handle.handle)
        if (entry is None) or (entry[0] is not ktx2_handle._token):
            return None
        return entry

    @staticmethod
    def _forget(ktx2_handle):
        """Mark a handle object closed and drop its reference to the Transcoder."""
        ktx2_handle.handle = 0
        ktx2_handle.ptr = 0
        ktx2_handle._owner = None

    def _h(self, ktx2_handle: KTX2Handle):
        """
        Validate a handle and return its raw backend handle. Raises TypeError if it isn't a KTX2Handle, ValueError if
        it was opened by a different Transcoder, or if it's closed / not currently open in this Transcoder (e.g. a copy
        of a handle that has since been closed, or one built by hand).
        """
        if not isinstance(ktx2_handle, KTX2Handle):
            raise TypeError(f"expected a KTX2Handle returned by Transcoder.open(), got {type(ktx2_handle).__name__}")
        if (ktx2_handle._owner is not None) and (ktx2_handle._owner is not self):
            raise ValueError("KTX2 handle belongs to a different Transcoder")
        if self._live_entry(ktx2_handle) is None:
            if ktx2_handle._owner is self:
                self._forget(ktx2_handle)   # a stale copy of a closed handle: release the Transcoder
            raise ValueError("KTX2 handle is closed (or wasn't returned by this Transcoder's open())")
        return ktx2_handle.handle

    # -----------------------------------------------------------------------
    # KTX2 argument checks. Every caller-supplied value is checked here before the library is called (the library asserts on caller
    # errors in Debug builds; a Release library returns 0/false): TypeError for a non-int (bool included), ValueError for an out of range
    # value or an unsupported target. Both backends behave the same.
    # -----------------------------------------------------------------------
    def _ktx2_indices(self, h, level, layer, face):
        """level 0 to levels - 1, layer 0 to max(layers, 1) - 1 (layers 0 = not an array), face 0 to faces - 1 (faces is 1 or 6)."""
        lv = _int_arg("level", level, 0, int(self._ktx2_get_levels(h)) - 1)
        ly = _int_arg("layer", layer, 0, max(int(self._ktx2_get_layers(h)), 1) - 1)
        fc = _int_arg("face", face, 0, int(self._ktx2_get_faces(h)) - 1)
        return lv, ly, fc

    def _ktx2_level_args(self, ktx2_handle, level, layer, face):
        """(raw handle, level, layer, face), all checked."""
        h = self._h(ktx2_handle)
        return (h,) + self._ktx2_indices(h, level, layer, face)

    def _ktx2_file_supports_fn(self):
        """The backend's per-file ktx2_is_transcode_format_supported(handle, tfmt), or None if its library predates it."""
        b = self._backend
        has = getattr(b, "has_ktx2_bc", None)
        if (has is not None) and (not has()):
            return None
        return getattr(b, "ktx2_is_transcode_format_supported", None)

    def _ktx2_supports(self, h, t: int) -> bool:
        """Can the KTX2 file (raw handle h) be transcoded to tfmt t? The library's per-file check when the backend has it (it adds the
        checks that need the file, e.g. PVRTC1's power of 2 rule across all LDR KTX2 formats), else basis_is_format_supported(t, basis_tex_format)."""
        fn = self._ktx2_file_supports_fn()
        if fn is not None:
            return bool(fn(h, int(t)))
        return bool(self._backend.basis_is_format_supported(int(t), int(self._ktx2_get_basis_tex_format(h))))

    def _ktx2_supported_formats(self, h) -> list:
        """Every TranscoderTextureFormat value the KTX2 file (raw handle h) can be transcoded to with this backend (without 7, the
        library's legacy alias of TF_BC7_RGBA). For error messages."""
        return [t for t in TranscoderTextureFormat if self._ktx2_supports(h, int(t))]

    def get_supported_formats(self, ktx2_handle: KTX2Handle) -> list:
        """
        Every target (TranscoderTextureFormat members, sorted by value) this KTX2 file can be transcoded to with this backend: the
        library's per-file ktx2_is_transcode_format_supported() check (or basis_is_format_supported() on older backends), the rule
        transcode_tfmt_handle() enforces. Without 7 (the
        library's legacy alias of TF_BC7_RGBA). ASTC: an ASTC LDR / XUASTC LDR NxN file supports its own block size and
        TF_ASTC_LDR_4X4_RGBA (a real-time re-encode from N > 4); ASTC HDR 6x6 / UASTC HDR 6x6 files TF_ASTC_HDR_6X6_RGBA, UASTC HDR 4x4 and
        standard ASTC HDR 4x4 TF_ASTC_HDR_4X4_RGBA, standard ASTC HDR 5x4-12x12 only their own block size's TF_ASTC_HDR_WxH_RGBA. A BC1-5/BC7
        file supports the same targets as the same BC data in a DDS file (get_dds_supported_formats()). With a backend that has the per-file check, PVRTC1 is only listed for power of 2 LDR files (4x4 block grid for ETC1S / UASTC LDR 4x4, level-0 pixel dimensions for the other LDR formats).
        The KTX2 counterpart of get_dds_supported_formats(). TypeError / ValueError for a bad handle.
        """
        return self._ktx2_supported_formats(self._h(ktx2_handle))

    def is_format_supported(self, ktx2_handle: KTX2Handle, tfmt) -> bool:
        """True if the KTX2 file can be transcoded to tfmt, i.e. transcode_tfmt_handle() accepts it (see get_supported_formats()). Never
        raises for a bad tfmt (a non-int or out of range value: False); the handle is checked as usual. 7 (not a TranscoderTextureFormat
        member, the library's legacy BC7 alias) is answered by the library like any value, as is_dds_format_supported() does. The KTX2
        counterpart of is_dds_format_supported()."""
        h = self._h(ktx2_handle)
        if isinstance(tfmt, bool) or not isinstance(tfmt, numbers.Integral) or not (0 <= int(tfmt) < TranscoderTextureFormat.TOTAL):
            return False
        return self._ktx2_supports(h, int(tfmt))

    def is_bc(self, ktx2_handle: KTX2Handle) -> bool:
        """True for a standard BC1-5/BC7/BC6H KTX2 file (basis_tex_format BasisTexFormat.cBC1..cBC6H; BC6H is HDR): KTX2-read-only,
        transcoded like the same BC data in a DDS file. False with a backend library that predates BC KTX2 support (it can't open these files)."""
        fn = getattr(self._backend, "ktx2_is_bc", None)
        return bool(fn(self._h(ktx2_handle))) if fn is not None else False

    def get_vk_format(self, ktx2_handle: KTX2Handle) -> int:
        """The KTX2 header's vkFormat (0 = VK_FORMAT_UNDEFINED, used by the Basis supercompressed formats). NotImplementedError if the
        backend library predates bt_ktx2_get_vk_format()."""
        h = self._h(ktx2_handle)
        b = self._backend
        has = getattr(b, "has_ktx2_bc", None)
        fn = getattr(b, "ktx2_get_vk_format", None)
        if (fn is None) or ((has is not None) and (not has())):
            raise NotImplementedError(f"The {self.backend_name} transcoder backend predates bt_ktx2_get_vk_format()")
        return int(fn(h))

    def get_ktx2_info(self, ktx2_handle: KTX2Handle) -> KTX2Info:
        """The KTX2 file's header information as a KTX2Info (width, height, levels, layers, faces, basis_tex_format, format_name, block size,
        the format flags, the DFD fields, hdr_map_range, ...): the KTX2 counterpart of get_dds_info(). Read from the library on each call.
        Calls start_transcoding() first (is_video is only fully valid after it: an ETC1S file with P-frames but no KTXanimData key is
        recognized as video there); if that fails (e.g. corrupt data), the header fields are still returned and is_video reflects only the
        KTXanimData key."""
        h = self._h(ktx2_handle)
        try:
            self.start_transcoding(ktx2_handle)
        except BasisuTranscodeError:
            pass
        btf = int(self._ktx2_get_basis_tex_format(h))
        bw, bh = int(self._ktx2_get_block_width(h)), int(self._ktx2_get_block_height(h))
        faces = int(self._ktx2_get_faces(h))
        is_hdr = bool(self._ktx2_is_hdr(h))
        map_range = None
        if is_hdr:
            try:
                map_range = self.get_hdr_map_range(ktx2_handle)
            except NotImplementedError:
                map_range = None
        return KTX2Info(
            width=int(self._ktx2_get_width(h)), height=int(self._ktx2_get_height(h)), levels=int(self._ktx2_get_levels(h)),
            layers=int(self._ktx2_get_layers(h)), faces=faces, is_cubemap=(faces == 6), basis_tex_format=btf,
            format_name=_ktx2_format_name(btf, bw, bh), block_width=bw, block_height=bh,
            has_alpha=bool(self._ktx2_has_alpha(h)), is_srgb=bool(self._ktx2_is_srgb(h)), is_hdr=is_hdr, is_ldr=bool(self._ktx2_is_ldr(h)),
            is_video=bool(self._ktx2_is_video(h)), is_etc1s=bool(self._ktx2_is_etc1s(h)), is_uastc_ldr_4x4=bool(self._ktx2_is_uastc_ldr_4x4(h)),
            is_xuastc_ldr=bool(self._ktx2_is_xuastc_ldr(h)), is_astc_ldr=bool(self._ktx2_is_astc_ldr(h)), is_xubc7=bool(self._ktx2_is_xubc7(h)),
            is_hdr_4x4=bool(self._ktx2_is_hdr_4x4(h)), is_hdr_6x6=bool(self._ktx2_is_hdr_6x6(h)),
            deblocking_filter_index=int(self._ktx2_get_deblocking_filter_index(h)),
            dfd_flags=int(self._ktx2_get_dfd_flags(h)), dfd_total_samples=int(self._ktx2_get_dfd_total_samples(h)),
            dfd_channel_id0=int(self._ktx2_get_dfd_channel_id0(h)), dfd_channel_id1=int(self._ktx2_get_dfd_channel_id1(h)),
            dfd_color_model=int(self._ktx2_get_dfd_color_model(h)), dfd_color_primaries=int(self._ktx2_get_dfd_color_primaries(h)),
            dfd_transfer_func=int(self._ktx2_get_dfd_transfer_func(h)), hdr_map_range=map_range,
            ldr_hdr_upconversion_nit_multiplier=float(self._ktx2_get_ldr_hdr_upconversion_nit_multiplier(h)),
            is_bc=self.is_bc(ktx2_handle), vk_format=self._vk_format_or_0(h))

    def _vk_format_or_0(self, h) -> int:
        b = self._backend
        has = getattr(b, "has_ktx2_bc", None)
        fn = getattr(b, "ktx2_get_vk_format", None)
        if (fn is None) or ((has is not None) and (not has())):
            return 0
        return int(fn(h))

    def _num_stripes_fn(self):
        """The backend's ktx2_get_level_num_stripes(), or None if its library predates it (looked up lazily, like the DDS functions)."""
        b = self._backend
        has = getattr(b, "has_ktx2_level_num_stripes", None)
        if (has is not None) and (not has()):
            return None
        return getattr(b, "ktx2_get_level_num_stripes", None)

    def get_level_num_stripes(self, ktx2_handle: KTX2Handle, level=0, layer=0, face=0) -> int:
        """
        The number of stripes of one image (the C API's bt_ktx2_get_level_num_stripes(), ktx2_transcoder::get_image_level_num_stripes()):
        1 for an image that isn't split into stripes, else 2-16. Only XUASTC LDR and XUBC7 images can be striped; every other format
        returns 1. A count > 1 means the image's transcode can run on several threads with a job pool (set_job_pool_threads()). 0 if the
        image's stripe data can't be read (corrupt file data). Calls start_transcoding() for you. TypeError / ValueError for bad
        arguments (checked first), NotImplementedError (a RuntimeError) if the backend library predates the query, BasisuTranscodeError
        if start_transcoding() fails (corrupt global data, e.g. ETC1S codebooks).
        """
        h, lv, ly, fc = self._ktx2_level_args(ktx2_handle, level, layer, face)
        fn = self._num_stripes_fn()
        if fn is None:
            raise NotImplementedError(f"The {self.backend_name} transcoder backend predates bt_ktx2_get_level_num_stripes()")
        self.start_transcoding(ktx2_handle)
        return int(fn(h, lv, ly, fc))

    def get_ktx2_level_info(self, ktx2_handle: KTX2Handle, level=0, layer=0, face=0) -> KTX2LevelInfo:
        """
        One image's information as a KTX2LevelInfo (orig_width/height, actual_width/height, num_blocks_x/y, total_blocks, alpha_flag,
        iframe_flag, num_stripes): the KTX2 counterpart of get_dds_level_info(). Calls start_transcoding() for you (iframe_flag and
        num_stripes need it). num_stripes is None with a backend library that predates the query. TypeError / ValueError for bad
        arguments (level 0 to levels - 1, layer 0 to max(layers, 1) - 1, face 0 to faces - 1); BasisuTranscodeError if
        start_transcoding() fails (corrupt global data, e.g. ETC1S codebooks; get_ktx2_info() still returns the header fields then).
        """
        h, lv, ly, fc = self._ktx2_level_args(ktx2_handle, level, layer, face)
        self.start_transcoding(ktx2_handle)
        fn = self._num_stripes_fn()
        return KTX2LevelInfo(
            level=lv, layer=ly, face=fc,
            orig_width=int(self._ktx2_get_level_orig_width(h, lv, ly, fc)), orig_height=int(self._ktx2_get_level_orig_height(h, lv, ly, fc)),
            actual_width=int(self._ktx2_get_level_actual_width(h, lv, ly, fc)),
            actual_height=int(self._ktx2_get_level_actual_height(h, lv, ly, fc)),
            num_blocks_x=int(self._ktx2_get_level_num_blocks_x(h, lv, ly, fc)), num_blocks_y=int(self._ktx2_get_level_num_blocks_y(h, lv, ly, fc)),
            total_blocks=int(self._ktx2_get_level_total_blocks(h, lv, ly, fc)),
            alpha_flag=bool(self._ktx2_get_level_alpha_flag(h, lv, ly, fc)), iframe_flag=bool(self._ktx2_get_level_iframe_flag(h, lv, ly, fc)),
            num_stripes=(int(fn(h, lv, ly, fc)) if fn is not None else None))

    def format_info(self, tfmt) -> TranscoderFormatInfo:
        """
        A transcode target's properties as a TranscoderFormatInfo (name, block size, bytes per block or pixel, compressed, HDR, ASTC,
        alpha, channel count), from the library's basis_* helpers (num_channels from the target's layout). tfmt: a TranscoderTextureFormat
        value (an int), or a name for TranscoderTextureFormat.from_name() ("BC7_RGBA", "TF_ETC2_RGBA"). TypeError for another type,
        ValueError for 7, an out of range value or an unknown name.
        """
        if isinstance(tfmt, str):
            t = TranscoderTextureFormat.from_name(tfmt)
        else:
            v = _tfmt_arg(tfmt)
            if v == 7:
                raise ValueError("tfmt 7 isn't a transcode target (the library's legacy alias of TF_BC7_RGBA)")
            t = TranscoderTextureFormat(v)
        b = self._backend
        compressed = not bool(b.basis_transcoder_format_is_uncompressed(int(t)))
        has_alpha = bool(b.basis_transcoder_format_has_alpha(int(t)))
        if t in _ONE_CHANNEL_TFMTS:
            chans = 1
        elif t in _TWO_CHANNEL_TFMTS:
            chans = 2
        else:
            chans = 4 if has_alpha else 3
        return TranscoderFormatInfo(
            tfmt=t, name=t.name, is_compressed=compressed,
            block_width=int(b.basis_get_block_width(int(t))) if compressed else 1,
            block_height=int(b.basis_get_block_height(int(t))) if compressed else 1,
            bytes_per_block_or_pixel=int(b.basis_get_bytes_per_block_or_pixel(int(t))),
            is_hdr=bool(b.basis_transcoder_format_is_hdr(int(t))), is_astc=bool(b.basis_transcoder_texture_format_is_astc(int(t))),
            has_alpha=has_alpha, num_channels=chans)

    def _ktx2_check_channels_available(self, h, t, channel0, channel1):
        """BasisuTranscodeError if explicit channels can't be honoured for tfmt t, with the reason (the library just fails). The only
        such case: channel 3 (alpha) for BC4/BC5/EAC R11/EAC RG11 from an ETC1S file without alpha slices (the other codecs always
        decode RGBA, reading A as 255 when opaque). The same check and wording as the basisu tool's -transcode_channels."""
        one = t in (TranscoderTextureFormat.TF_BC4_R, TranscoderTextureFormat.TF_ETC2_EAC_R11)
        two = t in (TranscoderTextureFormat.TF_BC5_RG, TranscoderTextureFormat.TF_ETC2_EAC_RG11)
        if (not one) and (not two):
            return
        c0_alpha, c1_alpha = (channel0 == 3), (two and (channel1 == 3))
        if (not c0_alpha) and (not c1_alpha):
            return
        if (not bool(self._ktx2_is_etc1s(h))) or bool(self._ktx2_has_alpha(h)):
            return
        name = self.tfmt_name(t)
        name = name[3:] if name.startswith("TF_") else name
        raise BasisuTranscodeError(f"channel0={channel0}, channel1={channel1}: channel 3 (alpha) requested as "
                                   f"{'channel0' if c0_alpha else 'channel1'} of {name}, but the source has no alpha "
                                   "(ETC1S without alpha slices)")

    def _ktx2_require_format(self, h, t):
        """ValueError if the file can't be transcoded to tfmt t (the C API's bt_ktx2_transcode_image_level() asserts on that)."""
        if self._ktx2_supports(h, int(t)):
            return
        btf = int(self._ktx2_get_basis_tex_format(h))
        supported = ", ".join(self.tfmt_name(x) for x in self._ktx2_supported_formats(h))
        hint = ""
        if (bool(self._backend.basis_is_format_supported(int(t), btf)) and
                (t in (TranscoderTextureFormat.TF_PVRTC1_4_RGB, TranscoderTextureFormat.TF_PVRTC1_4_RGBA)) and
                self._ktx2_supports(h, int(TranscoderTextureFormat.TF_RGBA32))):
            hint = " (PVRTC1 needs power of 2 dimensions)"
        file_hdr = bool(self._ktx2_is_hdr(h))
        if file_hdr != bool(self._backend.basis_transcoder_format_is_hdr(t)):
            hint = (" (an HDR file needs an HDR target: decode_rgba_hdr_handle(), TF_RGBA_HALF, TF_BC6H...)" if file_hdr else
                    " (an LDR file needs an LDR target: decode_rgba_handle(), TF_RGBA32, TF_BC7_RGBA...)")
        raise ValueError(f"this KTX2 file ({_basis_tex_format_name(btf)}) can't be transcoded to {self.tfmt_name(t)} with this backend"
                         f"{hint} (supported: {supported or 'none'})")

    def close(self, ktx2_handle):
        """
        Close a handle returned by open() (a KTX2Handle) or open_dds() (a DDSHandle). Closing an already closed handle (or a copy
        of one) does nothing. Raises TypeError if it isn't a KTX2Handle or DDSHandle, ValueError if it was opened by a different
        Transcoder (it stays open) or wasn't returned by open() / open_dds() at all.
        """
        if not isinstance(ktx2_handle, (KTX2Handle, DDSHandle)):
            raise TypeError(f"expected a KTX2Handle or DDSHandle (from Transcoder.open() / open_dds()), got {type(ktx2_handle).__name__}")
        dds = isinstance(ktx2_handle, DDSHandle)
        kind = "DDS" if dds else "KTX2"
        if (ktx2_handle._owner is not None) and (ktx2_handle._owner is not self):
            raise ValueError(f"{kind} handle belongs to a different Transcoder")
        if ktx2_handle.handle == 0:
            return
        if ktx2_handle._token is None:
            raise ValueError(f"{kind} handle wasn't returned by Transcoder.{'open_dds' if dds else 'open'}()")
        entry = self._live_entry(ktx2_handle)
        if entry is None:
            self._forget(ktx2_handle)  # already closed via another copy of this handle
            return
        h = ktx2_handle.handle
        p = entry[1]  # free the pointer recorded by open(), never the (mutable) one in the handle object
        # Mark it closed first, so nothing (even an exception below) can lead to a double free
        del self._table(ktx2_handle)[h]
        self._forget(ktx2_handle)
        try:
            if dds:
                self._backend.dds_close(h)   # (not _dds_fn(): a handle that's open can always be closed)
            else:
                self._ktx2_close(h)
        finally:
            self._free(p)

    # ---- Basic queries ----
    def get_width(self, ktx2_handle: KTX2Handle):
        return self._ktx2_get_width(self._h(ktx2_handle))

    def get_height(self, ktx2_handle: KTX2Handle):
        return self._ktx2_get_height(self._h(ktx2_handle))

    def get_levels(self, ktx2_handle: KTX2Handle):
        return self._ktx2_get_levels(self._h(ktx2_handle))

    def get_faces(self, ktx2_handle: KTX2Handle):
        return self._ktx2_get_faces(self._h(ktx2_handle))

    def get_layers(self, ktx2_handle: KTX2Handle):
        return self._ktx2_get_layers(self._h(ktx2_handle))

    def get_basis_tex_format(self, ktx2_handle: KTX2Handle):
        return self._ktx2_get_basis_tex_format(self._h(ktx2_handle))
        
    def has_alpha(self, ktx2_handle: KTX2Handle) -> bool:
        """
        Return true if the KTX2 container has alpha.
        """
        return bool(self._ktx2_has_alpha(self._h(ktx2_handle)))

    # ---- Format flags ----
    def is_hdr(self, ktx2_handle):    return bool(self._ktx2_is_hdr(self._h(ktx2_handle)))
    # is_hdr_4x4(): UASTC HDR 4x4 or standard ASTC HDR 4x4; is_hdr_6x6(): ASTC HDR 6x6 or UASTC HDR 6x6. Both False for standard ASTC HDR
    # 5x4-12x12 KTX2 files (BasisTexFormat.cASTC_HDR_5x4-cASTC_HDR_12x12): use get_basis_tex_format() / get_block_width() / get_block_height().
    def is_hdr_4x4(self, ktx2_handle):    return bool(self._ktx2_is_hdr_4x4(self._h(ktx2_handle)))
    def is_hdr_6x6(self, ktx2_handle):    return bool(self._ktx2_is_hdr_6x6(self._h(ktx2_handle)))
    def is_ldr(self, ktx2_handle):    return bool(self._ktx2_is_ldr(self._h(ktx2_handle)))
    def is_srgb(self, ktx2_handle):   return bool(self._ktx2_is_srgb(self._h(ktx2_handle)))
    def is_video(self, ktx2_handle):   return bool(self._ktx2_is_video(self._h(ktx2_handle)))
    def get_ldr_hdr_upconversion_nit_multiplier(self, ktx2_handle):   return self._ktx2_get_ldr_hdr_upconversion_nit_multiplier(self._h(ktx2_handle))
    def is_etc1s(self, ktx2_handle):  return bool(self._ktx2_is_etc1s(self._h(ktx2_handle)))
    def is_uastc_ldr_4x4(self, ktx2_handle):  return bool(self._ktx2_is_uastc_ldr_4x4(self._h(ktx2_handle)))
    def is_xuastc_ldr(self, ktx2_handle): return bool(self._ktx2_is_xuastc_ldr(self._h(ktx2_handle)))
    def is_astc_ldr(self, ktx2_handle):   return bool(self._ktx2_is_astc_ldr(self._h(ktx2_handle)))
    def is_xubc7(self, ktx2_handle):      return bool(self._ktx2_is_xubc7(self._h(ktx2_handle)))
    
    # ---- DFD access
    def get_dfd_flags(self, ktx2_handle):   return self._ktx2_get_dfd_flags(self._h(ktx2_handle))
    def get_dfd_total_samples(self, ktx2_handle):   return self._ktx2_get_dfd_total_samples(self._h(ktx2_handle))
    def get_dfd_color_model(self, ktx2_handle):   return self._ktx2_get_dfd_color_model(self._h(ktx2_handle))
    def get_dfd_color_primaries(self, ktx2_handle):   return self._ktx2_get_dfd_color_primaries(self._h(ktx2_handle))
    def get_dfd_transfer_func(self, ktx2_handle):   return self._ktx2_get_dfd_transfer_func(self._h(ktx2_handle))
    def get_dfd_channel_id0(self, ktx2_handle):   return self._ktx2_get_dfd_channel_id0(self._h(ktx2_handle))
    def get_dfd_channel_id1(self, ktx2_handle):   return self._ktx2_get_dfd_channel_id1(self._h(ktx2_handle))

    # ---- Block dimensions ----
    def get_block_width(self, ktx2_handle):  return self._ktx2_get_block_width(self._h(ktx2_handle))
    def get_block_height(self, ktx2_handle): return self._ktx2_get_block_height(self._h(ktx2_handle))
    def get_deblocking_filter_index(self, ktx2_handle): return self._ktx2_get_deblocking_filter_index(self._h(ktx2_handle))

    # ---- Deblocking queries (raise NotImplementedError, a RuntimeError, if the backend library predates them) ----
    def _deblock_fn(self, name):
        fn = getattr(self._backend, name, None)
        if fn is None:
            raise NotImplementedError(f"The {self.backend_name} transcoder backend predates the will_deblock queries ({name})")
        return fn

    def will_deblock(self, ktx2_handle, tfmt: int, decode_flags: int = 0) -> bool:
        """
        XUASTC LDR / ASTC LDR files: True if transcode_image_level() to tfmt (TranscoderTextureFormat) with decode_flags applies the CPU deblocking
        filter (with neither deblocking flag, the file's DeblockFilterID decides). E.g. ASTC LDR 4x4 (TranscoderTextureFormat.TF_ASTC_LDR_4X4_RGBA) is always supported from
        these files: from NxN (N > 4) files it's a re-encode, deblocked when this returns True. False for other formats and unsupported pairs.
        TypeError for a non-int (or bool) tfmt / decode_flags, ValueError for an out of range one (checked before the library is called).
        """
        h = self._h(ktx2_handle)
        tfmt = _tfmt_arg(tfmt)
        decode_flags = _flags_arg(decode_flags)
        return bool(self._deblock_fn("ktx2_will_deblock")(h, tfmt, decode_flags))

    def basis_will_deblock(self, tfmt: int, basis_tex_fmt: int, decode_flags: int = 0) -> bool:
        """The container-less low-level policy of will_deblock(), from the source's basis_tex_format (a BasisTexFormat value):
        there's no file and so no DeblockFilterID key, so with neither deblocking flag block sizes of 10x8 and larger deblock.
        Files (.basis and KTX2 alike) instead follow their DeblockFilterID key: use will_deblock() for a KTX2 file.
        TypeError / ValueError for a bad argument, as will_deblock()."""
        tfmt = _tfmt_arg(tfmt)
        basis_tex_fmt = _btf_arg(basis_tex_fmt)
        decode_flags = _flags_arg(decode_flags)
        return bool(self._deblock_fn("basis_will_deblock")(tfmt, basis_tex_fmt, decode_flags))

    # -----------------------------------------------------------------------
    # KTX2 key/value data (raises NotImplementedError, a RuntimeError, if the backend library predates key/value access)
    # -----------------------------------------------------------------------
    def _kv_fn(self, name):
        fn = getattr(self._backend, name, None)
        if fn is None:
            raise NotImplementedError(f"The {self.backend_name} transcoder backend predates KTX2 key/value access ({name})")
        return fn

    def _kv_read(self, ktx2_handle: KTX2Handle, index: int, size_fn: str, get_fn: str) -> bytes:
        size = self._kv_fn(size_fn)(self._h(ktx2_handle), index)
        ptr = self._alloc(size + 1)  # +1: never a 0 byte allocation (the library also writes a 0 terminator)
        if not ptr:
            raise BasisuTranscodeError(f"Failed allocating {size + 1} bytes")
        try:
            if not self._kv_fn(get_fn)(self._h(ktx2_handle), index, ptr, size + 1):
                raise BasisuTranscodeError(f"{get_fn}() failed for key/value index {index}")
            return self._read(ptr, size)
        finally:
            self._free(ptr)

    def get_total_key_values(self, ktx2_handle: KTX2Handle) -> int:
        return self._kv_fn("ktx2_get_total_key_values")(self._h(ktx2_handle))

    def get_key_names(self, ktx2_handle: KTX2Handle) -> list:
        """Return the KTX2 file's key names (str, UTF-8 decoded; invalid UTF-8 bytes are replaced), in file order."""
        return [self._kv_read(ktx2_handle, i, "ktx2_get_key_name_size", "ktx2_get_key_name").decode("utf-8", errors="replace")
                for i in range(self.get_total_key_values(ktx2_handle))]

    def get_key_values(self, ktx2_handle: KTX2Handle) -> dict:
        """Return all key/value pairs as {key name (str): value (bytes, exactly as stored in the file)}."""
        result = {}
        for i in range(self.get_total_key_values(ktx2_handle)):
            name = self._kv_read(ktx2_handle, i, "ktx2_get_key_name_size", "ktx2_get_key_name").decode("utf-8", errors="replace")
            result[name] = self._kv_read(ktx2_handle, i, "ktx2_get_key_value_size", "ktx2_get_key_value")
        return result

    def get_key_value(self, ktx2_handle: KTX2Handle, key_name: str):
        """
        Return the value (bytes, exactly as stored: binary values are raw, text values may include their own 0 terminator)
        of the key named key_name, or None if the file doesn't have it.
        """
        if not isinstance(key_name, str):
            raise TypeError(f"key_name must be a str, got {type(key_name).__name__}")
        want = key_name.encode("utf-8")
        for i in range(self.get_total_key_values(ktx2_handle)):
            if self._kv_read(ktx2_handle, i, "ktx2_get_key_name_size", "ktx2_get_key_name") == want:
                return self._kv_read(ktx2_handle, i, "ktx2_get_key_value_size", "ktx2_get_key_value")
        return None

    def get_key_value_str(self, ktx2_handle: KTX2Handle, key_name: str):
        """
        Return the value of the key named key_name as text: the stored bytes with every trailing 0 byte removed, decoded as UTF-8
        (strict). None if the file doesn't have the key. A value that isn't valid UTF-8 (e.g. a binary value such as "KTXmapRange")
        raises UnicodeDecodeError (a ValueError): use get_key_value() for binary data. TypeError for a non-str key_name;
        NotImplementedError if the backend library predates KTX2 key/value access.
        """
        v = self.get_key_value(ktx2_handle, key_name)
        if v is None:
            return None
        return v.rstrip(b"\0").decode("utf-8")

    def get_hdr_map_range(self, ktx2_handle: KTX2Handle):
        """
        Return (scale, offset) from the "KTXmapRange" key the encoder writes to HDR files, or None if the file doesn't
        have a valid one (e.g. LDR files; a value with a non-finite scale/offset or scale <= 0 is ignored with a logged
        warning). The original HDR values = decoded values * scale + offset. scale is 1.0 (offset 0.0) unless the
        source image's values were too large for ASTC HDR and the encoder had to scale them down.
        decode_rgba_hdr(..., apply_map_range=True) applies it for you.
        """
        v = self.get_key_value(ktx2_handle, "KTXmapRange")
        if v is None or len(v) != 8:
            return None
        scale, offset = struct.unpack("<ff", v)
        if not (np.isfinite(scale) and np.isfinite(offset)) or scale <= 0.0:
            logger.warning("[Transcoder] Ignoring invalid KTXmapRange key value (scale %r, offset %r)", scale, offset)
            return None
        return float(scale), float(offset)
    
    # -----------------------------------------------------------------------
    # Explicit: start transcoding on an already-open KTX2 file
    # -----------------------------------------------------------------------
    def start_transcoding(self, ktx2_handle: KTX2Handle):
        """
        Must be called before per-level iframe flags become valid.
        """
        ok = self._ktx2_start_transcoding(self._h(ktx2_handle))
        if not ok:
            raise BasisuTranscodeError("start_transcoding() failed")
        return True

    # ---- Level info ----
    def get_level_orig_width(self, ktx2_handle, level, layer=0, face=0):
        return self._ktx2_get_level_orig_width(*self._ktx2_level_args(ktx2_handle, level, layer, face))

    def get_level_orig_height(self, ktx2_handle, level, layer=0, face=0):
        return self._ktx2_get_level_orig_height(*self._ktx2_level_args(ktx2_handle, level, layer, face))
        
    def get_level_actual_width(self, ktx2_handle, level, layer=0, face=0):
        return self._ktx2_get_level_actual_width(*self._ktx2_level_args(ktx2_handle, level, layer, face))

    def get_level_actual_height(self, ktx2_handle, level, layer=0, face=0):
        return self._ktx2_get_level_actual_height(*self._ktx2_level_args(ktx2_handle, level, layer, face))

    def get_level_num_blocks_x(self, ktx2_handle, level, layer=0, face=0):
        return self._ktx2_get_level_num_blocks_x(*self._ktx2_level_args(ktx2_handle, level, layer, face))

    def get_level_num_blocks_y(self, ktx2_handle, level, layer=0, face=0):
        return self._ktx2_get_level_num_blocks_y(*self._ktx2_level_args(ktx2_handle, level, layer, face))

    # -----------------------------------------------------------------------
    # Multithreaded transcoding (opt-in): the transcoder's job pool
    # -----------------------------------------------------------------------
    def get_capabilities(self):
        """TranscoderCaps bits of this backend's transcoder (KTX2, KTX2_ZSTD, SIMD, JOB_POOL, XUASTC, DDS), or None if the backend library
        predates the query."""
        fn = getattr(self._backend, "get_capabilities", None)
        return fn() if fn else None

    def transcoder_format_is_compiled_in(self, tfmt: int):
        """True if this build can transcode to tfmt (TranscoderTextureFormat) from some source format (False for a non-int or out of
        range tfmt); None if the backend library predates the query."""
        fn = getattr(self._backend, "basis_transcoder_format_is_compiled_in", None)
        if fn is None:
            return None
        if isinstance(tfmt, bool) or not isinstance(tfmt, numbers.Integral) or not (0 <= int(tfmt) < TranscoderTextureFormat.TOTAL):
            return False
        return bool(fn(int(tfmt)))

    def is_job_pool_supported(self) -> bool:
        """True if set_job_pool_threads() can create a pool (False for the WASM backend's single threaded module, or a backend
        library that predates it)."""
        fn = getattr(self._backend, "is_job_pool_supported", None)
        return bool(fn()) if fn else False

    def set_job_pool_threads(self, num_extra_threads: int) -> bool:
        """
        Creates the transcoder's job pool with num_extra_threads extra worker threads (0 = no pool, the default). While a pool is set,
        this object's decode/transcode methods pass TranscodeDecodeFlags.ALLOW_JOB_POOL, so large XUASTC LDR, XUBC7, UASTC HDR 4x4, ASTC HDR 4x4-12x12 and other levels
        transcode on several threads; the output is the same. Each of those methods (and rt_encode()) takes use_job_pool=False to
        leave the pool out of one call without tearing it down. The pool is process wide for the native backend (shared by every
        Transcoder). Returns False if it can't be set (see is_job_pool_supported(), or > 256 threads). Set it back to 0 when done.
        """
        if isinstance(num_extra_threads, bool) or not isinstance(num_extra_threads, numbers.Integral):
            raise TypeError(f"set_job_pool_threads(): num_extra_threads must be an int, got {type(num_extra_threads).__name__}")
        num_extra_threads = int(num_extra_threads)
        if num_extra_threads < 0:
            raise ValueError("set_job_pool_threads(): num_extra_threads must be >= 0")
        fn = getattr(self._backend, "set_job_pool_threads", None)
        if fn is None:
            return num_extra_threads == 0
        # The C API's caller errors (asserts in Debug builds) are answered here: more than BT_MAX_JOB_POOL_EXTRA_THREADS, or threads
        # requested from a build without job pool support.
        if (num_extra_threads > _MAX_JOB_POOL_EXTRA_THREADS) or ((num_extra_threads > 0) and (not self.is_job_pool_supported())):
            return False
        ok = fn(num_extra_threads)
        return (num_extra_threads == 0) if ok is None else bool(ok)

    def get_job_pool_threads(self) -> int:
        """The job pool's extra worker thread count (0 = no pool)."""
        fn = getattr(self._backend, "get_job_pool_threads", None)
        n = fn() if fn else None
        return int(n) if n else 0

    def _pool_flags(self, use_job_pool=None) -> int:
        # ALLOW_JOB_POOL while a pool is set (a no-op flag without one), unless the call passed use_job_pool=False
        if use_job_pool is False:
            return 0
        return TranscodeDecodeFlags.ALLOW_JOB_POOL if self.get_job_pool_threads() else 0

    def _rt_pool_flags(self, use_job_pool=None) -> int:
        # rt_encode()'s rt_flags version of _pool_flags() (a different bit: RTEncodeFlags.ALLOW_JOB_POOL)
        if use_job_pool is False:
            return 0
        return RTEncodeFlags.ALLOW_JOB_POOL if self.get_job_pool_threads() else 0

    def get_level_total_blocks(self, ktx2_handle, level, layer=0, face=0):
        return self._ktx2_get_level_total_blocks(*self._ktx2_level_args(ktx2_handle, level, layer, face))

    def get_level_transcoded_size(self, ktx2_handle, tfmt, level=0, layer=0, face=0):
        """
        Output buffer size for transcoding this level to tfmt (TranscoderTextureFormat) with a tight layout.
        Returns (size_in_bytes, size_in_blocks_or_pixels): the bytes to allocate, and the same size in the unit
        ktx2_transcode_image_level() takes. Doesn't check that the file can be transcoded to tfmt.
        Raises TypeError for a non-int (or bool) argument, ValueError for an out of range tfmt, level, layer (0 to max(layers, 1) - 1)
        or face (0 to faces - 1), BasisuTranscodeError (a RuntimeError) if the size is 0 (too large for 32 bits).
        """
        h = self._h(ktx2_handle)
        tfmt = _tfmt_arg(tfmt)
        level, layer, face = self._ktx2_indices(h, level, layer, face)
        try:
            size_in_bytes = self._backend.ktx2_get_level_transcoded_size_in_bytes(h, level, layer, face, tfmt)
            size_in_units = self._backend.ktx2_get_level_transcoded_size_in_blocks_or_pixels(h, level, layer, face, tfmt)
        except (AttributeError, KeyError):
            # Backend library built before bt_ktx2_get_level_transcoded_size_*(): same result from the static helpers.
            ow = self._ktx2_get_level_orig_width(h, level, layer, face)
            oh = self._ktx2_get_level_orig_height(h, level, layer, face)
            size_in_bytes = self.basis_compute_transcoded_image_size_in_bytes(tfmt, ow, oh) if (ow and oh) else 0
            size_in_units = (size_in_bytes // self.basis_get_bytes_per_block_or_pixel(tfmt)) if size_in_bytes else 0
        if (size_in_bytes == 0) or (size_in_units == 0):
            raise BasisuTranscodeError(f"transcoded size is 0 for tfmt={tfmt}, level={level}, layer={layer}, face={face}")
        return size_in_bytes, size_in_units

    def get_level_alpha_flag(self, ktx2_handle, level, layer=0, face=0):
        return bool(self._ktx2_get_level_alpha_flag(*self._ktx2_level_args(ktx2_handle, level, layer, face)))

    def get_level_iframe_flag(self, ktx2_handle, level, layer=0, face=0):
        return bool(self._ktx2_get_level_iframe_flag(*self._ktx2_level_args(ktx2_handle, level, layer, face)))

    # -----------------------------------------------------------------------
    # Transcode one level of an open KTX2 handle to tfmt with a tight layout, returned as bytes. Used by the decode/transcode
    # methods below. The output buffer is freed on every path (including an exception from _read()).
    # -----------------------------------------------------------------------
    def _transcode_level_bytes(self, ktx2_handle: KTX2Handle, tfmt, level, layer, face, decode_flags=0, channel0=-1, channel1=-1,
                               fail_msg="ktx2_transcode_image_level failed", use_job_pool=None):
        # Every argument the C API's bt_ktx2_transcode_image_level() treats as a caller error is checked first: the handle, tfmt
        # (range, and supported for this file — including PVRTC1's power of 2 rule when the backend has the per-file check),
        # level/layer/face, decode_flags and channel0/channel1. start_transcoding() is always called, and the output buffer is the
        # exact tight size. Left to the library: file data errors (and NPOT PVRTC1 on older backends without the per-file check),
        # both BasisuTranscodeError.
        h = self._h(ktx2_handle)
        tfmt = _tfmt_arg(tfmt)
        level, layer, face = self._ktx2_indices(h, level, layer, face)
        decode_flags = _flags_arg(decode_flags)
        channel0 = _channel_arg("channel0", channel0)
        channel1 = _channel_arg("channel1", channel1)
        use_job_pool = _use_job_pool_arg(use_job_pool)
        if use_job_pool is False:
            decode_flags &= ~TranscodeDecodeFlags.ALLOW_JOB_POOL   # False: never, even if the caller's decode_flags have it
        self._ktx2_require_format(h, tfmt)
        self._ktx2_check_channels_available(h, tfmt, channel0, channel1)

        out_size, out_units = self.get_level_transcoded_size(ktx2_handle, tfmt, level, layer, face)

        out_ptr = self._alloc(out_size)
        if not out_ptr:
            raise BasisuTranscodeError(f"Failed allocating {out_size} bytes for the transcoded level")
        try:
            # MUST start transcoding before ANY decode
            if not self._ktx2_start_transcoding(self._h(ktx2_handle)):
                raise BasisuTranscodeError("start_transcoding failed")

            ok = self._ktx2_transcode_image_level(
                self._h(ktx2_handle),
                level, layer, face,
                out_ptr,
                out_units,
                tfmt,
                decode_flags | self._pool_flags(use_job_pool),
                0,  # row_pitch_in_blocks_or_pixels
                0,  # rows_in_pixels
                channel0, channel1,
                0   # no per-thread state object
            )
            if not ok:
                raise BasisuTranscodeError(fail_msg)

            return self._read(out_ptr, out_size)
        finally:
            self._free(out_ptr)

    # -----------------------------------------------------------------------
    # Low-level: Decode RGBA8 from an already-open KTX2 handle
    # -----------------------------------------------------------------------
    def decode_rgba_handle(self, ktx2_handle: KTX2Handle, level=0, layer=0, face=0, *, use_job_pool=None):
        """
        Low-level fast decode. Requires an already-open KTX2Handle.
        Returns HxWx4 uint8 NumPy array.
        use_job_pool: see transcode_tfmt_handle().
        Raises TypeError / ValueError for bad arguments (level, layer, face: see transcode_tfmt_handle(); an HDR file raises ValueError:
        use decode_rgba_hdr_handle()), BasisuTranscodeError if the transcode fails (e.g. corrupt file data).
        """
        w = self.get_level_orig_width(ktx2_handle, level, layer, face)    # (checks the handle and the indices)
        h = self.get_level_orig_height(ktx2_handle, level, layer, face)

        raw_bytes = self._transcode_level_bytes(ktx2_handle, TranscoderTextureFormat.TF_RGBA32, level, layer, face,
                                                fail_msg="transcode_image_level failed", use_job_pool=use_job_pool)

        arr = np.frombuffer(raw_bytes, dtype=np.uint8)
        return arr.reshape((h, w, 4))

    # -----------------------------------------------------------------------
    # High-level: Decode RGBA8 directly from KTX2 file data
    # -----------------------------------------------------------------------       
    def decode_rgba(self, ktx2_bytes: bytes, level=0, layer=0, face=0, *, use_job_pool=None):
        """
        High-level convenience decode. Opens the KTX2 file bytes for you. use_job_pool: see transcode_tfmt_handle().
        """
        ktx2_handle = self.open(ktx2_bytes)
        try:
            return self.decode_rgba_handle(ktx2_handle, level, layer, face, use_job_pool=use_job_pool)
        finally:
            self.close(ktx2_handle)     
            
    # -----------------------------------------------------------------------
    # Low-level: Decode HDR (RGBA float32) from open KTX2
    # -----------------------------------------------------------------------
    def decode_rgba_hdr_handle(self, ktx2_handle: KTX2Handle, level=0, layer=0, face=0, apply_map_range=False, *, use_job_pool=None):
        """
        Low-level HDR decode. Returns HxWx4 float32 NumPy array. use_job_pool: see transcode_tfmt_handle().
        apply_map_range: False (the default) returns the decoded values as stored. True applies the file's HDR scale
                         ("KTXmapRange" key, see get_hdr_map_range()) to RGB, giving the original values when the encoder
                         had to scale down a source image whose values were too large for ASTC HDR. No-op if the key is
                         missing or invalid, or if the backend library predates KTX2 key/value access (logs a warning).
        Raises TypeError / ValueError for bad arguments (level, layer, face: see transcode_tfmt_handle(); an LDR file raises
        ValueError: use decode_rgba_handle()), BasisuTranscodeError if the transcode fails (e.g. corrupt file data).
        """
        w = self.get_level_orig_width(ktx2_handle, level, layer, face)    # (checks the handle and the indices)
        h = self.get_level_orig_height(ktx2_handle, level, layer, face)

        raw_bytes = self._transcode_level_bytes(ktx2_handle, TranscoderTextureFormat.TF_RGBA_HALF, level, layer, face,
                                                fail_msg="transcode_image_level failed", use_job_pool=use_job_pool)

        arr = np.frombuffer(raw_bytes, dtype=np.float16).astype(np.float32).reshape((h, w, 4))

        if apply_map_range:
            try:
                map_range = self.get_hdr_map_range(ktx2_handle)
            except NotImplementedError as e:
                logger.warning("[Transcoder] apply_map_range ignored (no map range applied): %s", e)
                map_range = None
            if map_range is not None:
                scale, offset = map_range
                arr[..., :3] = arr[..., :3] * np.float32(scale) + np.float32(offset)

        return arr

    # -----------------------------------------------------------------------
    # High-level: Decode HDR (RGBA float32) from KTX2 file data
    # -----------------------------------------------------------------------       
    def decode_rgba_hdr(self, ktx2_bytes: bytes, level=0, layer=0, face=0, apply_map_range=False, *, use_job_pool=None):
        """
        High-level convenience HDR decode. Opens the KTX2 file bytes for you.
        apply_map_range: see decode_rgba_hdr_handle() (default False: values as stored, unscaled; True on a backend
                         without KTX2 key/value access logs a warning and applies no map range).
        use_job_pool: see transcode_tfmt_handle().
        """
        ktx2_handle = self.open(ktx2_bytes)
        try:
            return self.decode_rgba_hdr_handle(ktx2_handle, level, layer, face, apply_map_range, use_job_pool=use_job_pool)
        finally:
            self.close(ktx2_handle)     

    # -----------------------------------------------------------------------
    # Low-level: General-purpose transcode using a chosen TranscoderTextureFormat format
    # -----------------------------------------------------------------------
    def transcode_tfmt_handle(self, ktx2_handle: KTX2Handle, tfmt: int,
                      level=0, layer=0, face=0, decode_flags=0,
                      channel0=-1, channel1=-1, *, use_job_pool=None):
        """
        Low-level direct transcoding from an already-open KTX2 handle.

        Parameters:
            ktx2_handle: KTX2Handle        -> already-open KTX2
            tfmt: int              -> TranscoderTextureFormat to transcode to (for ASTC: block size and LDR/HDR MUST match the KTX2 file - except TF_ASTC_LDR_4X4_RGBA, which every ASTC LDR / XUASTC LDR file supports (a real-time re-encode from NxN files, see will_deblock()); for HDR: must be a HDR texture format)
            level/layer/face: int  -> which image slice to decode: level 0 to get_levels() - 1, layer 0 to max(get_layers(), 1) - 1
                                      (layers 0 = not an array), face 0 to get_faces() - 1 (faces is 6 for cubemaps, else 1)
            decode_flags: int      -> TranscodeDecodeFlags bits, 0 to 2^32 - 1 (ALLOW_JOB_POOL is added while a job pool is set)
            channel0, channel1: int -> Source channels (0-3 = R,G,B,A) for BC4/EAC R11 (channel0) and BC5/EAC RG11 (both). -1 = auto (the default): BC4/R11 R; BC5/RG11 R,G, or R,A if a .ktx2/.basis written by basisu has alpha. ValueError outside -1..3.
            use_job_pool (keyword only) -> None (the default): pass TranscodeDecodeFlags.ALLOW_JOB_POOL while a job pool is set
                                       (set_job_pool_threads()); True: the same (a no-op without a pool); False: never pass it for this
                                       call (also cleared from decode_flags), so the level transcodes on the calling thread. The output
                                       is the same either way. TypeError for anything but None/True/False.
        The output is always tightly packed (no custom row pitch or row count).

        Returns: bytes (transcoded GPU texture data or uncompressed image)

        Every argument is checked before the library is called: TypeError for a non-int (or bool) argument, ValueError for an out of
        range one or a tfmt the file can't be transcoded to (including PVRTC1 when the file fails the power-of-2 rule — 4x4 padded
        block grid for ETC1S / UASTC LDR 4x4, level-0 pixel dimensions for other LDR formats — with a backend that has the per-file
        check; the message lists the supported targets). BasisuTranscodeError (a RuntimeError) if the transcode itself fails (e.g.
        corrupt file data, or PVRTC1 non-power-of-2 on an older backend without the per-file check).
        """

        return self._transcode_level_bytes(ktx2_handle, tfmt, level, layer, face, decode_flags, channel0, channel1,
                                           use_job_pool=use_job_pool)

    # -----------------------------------------------------------------------
    # High-level: General-purpose transcode (opens the KTX2 for you)
    # tfmt: the TranscoderTextureFormat to transcode too
    # -----------------------------------------------------------------------
    def transcode_tfmt(self, ktx2_bytes: bytes, tfmt: int,
                  level=0, layer=0, face=0, decode_flags=0,
                  channel0=-1, channel1=-1, *, use_job_pool=None):
        """
        High-level convenience wrapper for transcode_tfmt_handle().
        Automatically opens/closes the KTX2 file.
        """
        ktx2_handle = self.open(ktx2_bytes)
        try:
            return self.transcode_tfmt_handle(
                ktx2_handle, tfmt,
                level=level,
                layer=layer,
                face=face,
                decode_flags=decode_flags,
                channel0=channel0,
                channel1=channel1,
                use_job_pool=use_job_pool
            )
        finally:
            self.close(ktx2_handle)

    # -----------------------------------------------------------------------
    # Low-level: choose a specific transcoder_texture_format from a family string
    # -----------------------------------------------------------------------
    def choose_transcoder_format(self, ktx2_handle: KTX2Handle, family: str) -> int:
        """
        Given an already-opened KTX2 and a desired family string, choose a concrete
        TranscoderTextureFormat enum.

        family: one of:
          "ASTC", "BC1", "BC3", "BC4", "BC5", "BC6H", "BC7",
          "PVRTC1", "PVRTC2",
          "ETC1", "ETC2_RGB", "ETC2" (= "ETC2_RGBA"), "ETC2_EAC_R11", "ETC2_EAC_RG11",
          "ATC", "FXT1",
          "RGBA32", "RGB_HALF", "RGBA_HALF",
          "RGB_9E5"

        Returns:
          int: TranscoderTextureFormat value
        """

        if not isinstance(family, str):
            raise TypeError(f"family must be a str (e.g. \"BC7\"), got {type(family).__name__}")
        s = family.strip().upper().replace(" ", "")
        hdr_tex = self.is_hdr(ktx2_handle)
        has_alpha = self.has_alpha(ktx2_handle)
        basis_fmt = self.get_basis_tex_format(ktx2_handle)

        tfmt = None

        # -------------------------------------------------------------------
        # Uncompressed families
        # -------------------------------------------------------------------
        if s in ("RGBA32", "RGBA8", "UNCOMPRESSED"):
            tfmt = TranscoderTextureFormat.TF_RGBA32

        elif s in ("RGBHALF", "RGB_HALF", "RGB16F"):
            tfmt = TranscoderTextureFormat.TF_RGB_HALF

        elif s in ("RGBAHALF", "RGBA_HALF", "RGBA16F"):
            tfmt = TranscoderTextureFormat.TF_RGBA_HALF

        elif s in ("RGB9E5", "RGB_9E5"):
            tfmt = TranscoderTextureFormat.TF_RGB_9E5

        # -------------------------------------------------------------------
        # BC families
        # -------------------------------------------------------------------
        elif s == "BC1":
            tfmt = TranscoderTextureFormat.TF_BC1_RGB
        elif s == "BC3":
            tfmt = TranscoderTextureFormat.TF_BC3_RGBA
        elif s == "BC4":
            tfmt = TranscoderTextureFormat.TF_BC4_R
        elif s == "BC5":
            tfmt = TranscoderTextureFormat.TF_BC5_RG
        elif s == "BC6H":
            tfmt = TranscoderTextureFormat.TF_BC6H
        elif s == "BC7":
            tfmt = TranscoderTextureFormat.TF_BC7_RGBA

        # -------------------------------------------------------------------
        # PVRTC families
        # -------------------------------------------------------------------
        elif s == "PVRTC1":
            tfmt = (TranscoderTextureFormat.TF_PVRTC1_4_RGBA
                    if has_alpha else TranscoderTextureFormat.TF_PVRTC1_4_RGB)

        elif s == "PVRTC2":
            tfmt = (TranscoderTextureFormat.TF_PVRTC2_4_RGBA
                    if has_alpha else TranscoderTextureFormat.TF_PVRTC2_4_RGB)

        # -------------------------------------------------------------------
        # ETC / EAC families
        # -------------------------------------------------------------------
        elif s == "ETC1":
            tfmt = TranscoderTextureFormat.TF_ETC1_RGB

        # "ETC2" = ETC2 RGBA (EAC alpha + color, 16 bytes per block) for every file, opaque ones too; use "ETC2_RGB" for the opaque
        # 8-byte format.
        elif s in ("ETC2", "ETC2_RGBA", "ETC2RGBA"):
            tfmt = TranscoderTextureFormat.TF_ETC2_RGBA

        elif s in ("ETC2_RGB", "ETC2RGB"):
            tfmt = TranscoderTextureFormat.TF_ETC2_RGB

        elif s in ("ETC2_EAC_R11", "EAC_R11"):
            tfmt = TranscoderTextureFormat.TF_ETC2_EAC_R11

        elif s in ("ETC2_EAC_RG11", "EAC_RG11"):
            tfmt = TranscoderTextureFormat.TF_ETC2_EAC_RG11

        # -------------------------------------------------------------------
        # ATC / FXT
        # -------------------------------------------------------------------
        elif s == "ATC":
            tfmt = (TranscoderTextureFormat.TF_ATC_RGBA
                    if has_alpha else TranscoderTextureFormat.TF_ATC_RGB)

        elif s == "FXT1":
            tfmt = TranscoderTextureFormat.TF_FXT1_RGB

        # -------------------------------------------------------------------
        # ASTC family
        # -------------------------------------------------------------------
        elif s == "ASTC":
            # Let BasisU decide correct ASTC format (block size + LDR/HDR)
            tfmt = self.basis_get_transcoder_texture_format_from_basis_tex_format(basis_fmt)

        else:
            raise ValueError(
                f"Unknown transcoder format family {family!r}: expected one of ASTC, BC1, BC3, BC4, BC5, BC6H, BC7, "
                "PVRTC1, PVRTC2, ETC1, ETC2_RGB, ETC2 (= ETC2_RGBA), ETC2_EAC_R11, ETC2_EAC_RG11, ATC, FXT1, RGBA32, RGB_HALF, RGBA_HALF, RGB_9E5")

        # -------------------------------------------------------------------
        # Validate HDR/LDR compatibility (optional but recommended)
        # -------------------------------------------------------------------
        # Use helpers to ensure we don't do HDR->LDR or LDR->HDR accidentally.
        is_tfmt_hdr = self.basis_transcoder_format_is_hdr(tfmt)
        if hdr_tex and not is_tfmt_hdr:
            raise ValueError(f"Requested {family} (LDR transcoder format) for HDR KTX2.")
        if not hdr_tex and is_tfmt_hdr:
            raise ValueError(f"Requested {family} (HDR transcoder format) for LDR KTX2.")

        return tfmt

    # -----------------------------------------------------------------------
    # Low-level: General-purpose transcode using a family string
    # from an already opened ktx2 file.
    # Returns:
    #   (data_bytes, chosen_tfmt, block_width, block_height)
    # -----------------------------------------------------------------------
    def transcode_handle(
        self,
        ktx2_handle: KTX2Handle,
        family: str,
        level=0,
        layer=0,
        face=0,
        decode_flags=0,
        channel0=-1,
        channel1=-1,
        *,
        use_job_pool=None
    ):
        """
        Low-level direct transcoding from an already-open KTX2 handle,
        using a high-level family string such as:
            "BC7", "BC3", "BC1", "ETC1", "ETC2_RGB", "ETC2" (ETC2 RGBA), "ASTC", "PVRTC1",
            "RGBA32", "RGB_HALF", "RGBA_HALF", "RGB_9E5", etc.
        See choose_transcoder_format(). The other arguments (use_job_pool included) and the errors are as for transcode_tfmt_handle(); a non-str family
        raises TypeError, an unknown one ValueError.
        Returns:
            (data_bytes, tfmt, block_width, block_height)
        """

        # Decide the exact transcoder format (BC1/BC7/etc.)
        tfmt = self.choose_transcoder_format(ktx2_handle, family)

        # Transcode the level, as bytes
        data_bytes = self._transcode_level_bytes(ktx2_handle, tfmt, level, layer, face, decode_flags, channel0, channel1,
                                                 use_job_pool=use_job_pool)

        # Determine block dims for this texture format
        if self.basis_transcoder_format_is_uncompressed(tfmt):
            bw = None
            bh = None
        else:
            bw = self.basis_get_block_width(tfmt)
            bh = self.basis_get_block_height(tfmt)

        return data_bytes, tfmt, bw, bh

    # -----------------------------------------------------------------------
    # High-level: one-shot transcode using a family string
    # directly from ktx2 file data. (Slower if you're transcoding multiple 
    # levels/faces/layers.)
    # -----------------------------------------------------------------------
    def transcode(
        self,
        ktx2_bytes: bytes,
        family: str,
        level=0,
        layer=0,
        face=0,
        decode_flags=0,
        channel0=-1,
        channel1=-1,
        *,
        use_job_pool=None
    ):
        """
        High-level version of transcode_handle().
        Calls transcode_handle() internally.

        Returns:
            (data_bytes, tfmt, block_width, block_height)
        """
        ktx2_handle = self.open(ktx2_bytes)
        try:
            return self.transcode_handle(
                ktx2_handle,
                family,
                level=level,
                layer=layer,
                face=face,
                decode_flags=decode_flags,
                channel0=channel0,
                channel1=channel1,
                use_job_pool=use_job_pool
            )
        finally:
            self.close(ktx2_handle)

    # -----------------------------------------------------------------------
    # .DDS files (basist::dds_transcoder through the C API's bt_dds_*). Every argument is validated here, before the library is
    # called (the library asserts on caller errors in Debug builds). The backend functions are looked up when called: a backend
    # library that predates DDS transcoding still loads, is_dds_supported() is then False and the DDS methods raise
    # NotImplementedError (a RuntimeError).
    #
    # Like the KTX2 methods, a bad argument raises TypeError / ValueError (checked here) and a failed transcode BasisuTranscodeError.
    # The output is always tight (no row pitch: the C API's clipping to a smaller pitch/rows isn't exposed), and BC6H -> ASTC HDR 4x4
    # can use the job pool on large levels when ALLOW_JOB_POOL is set. The native backend keeps the GIL during DDS calls.
    # -----------------------------------------------------------------------
    def _dds_available(self) -> bool:
        b = self._backend
        has = getattr(b, "has_dds", None)
        if has is not None:
            return bool(has())
        return all(hasattr(b, n) for n in _DDS_FUNCS)

    def _dds_fn(self, name):
        if not self._dds_available():
            raise NotImplementedError(f"The {self.backend_name} transcoder backend predates DDS transcoding ({name})")
        return getattr(self._backend, name)

    def is_dds_supported(self) -> bool:
        """True if this backend can open .DDS files (TranscoderCaps.DDS is set and the backend library has the DDS functions)."""
        caps = self.get_capabilities()
        return bool(caps and (caps & TranscoderCaps.DDS)) and self._dds_available()

    def open_dds(self, dds_bytes) -> DDSHandle:
        """
        Open .DDS file data (bytes-like). Returns a DDSHandle (close it, or use it as a context manager); the handle keeps a copy of
        the data until close(). Raises BasisuTranscodeError (a RuntimeError) if the data isn't a valid/supported DDS file or memory
        allocation fails, NotImplementedError if the backend predates DDS transcoding, TypeError if the argument doesn't support the buffer
        protocol (any buffer is accepted, like open()).
        Supported: BC1-BC5, BC7, BC6H (unsigned) and uncompressed 8/16/24/32-bit RGB(A)/luminance/alpha layouts, DX9 and DX10 headers,
        mipmaps, cubemaps, arrays and cube arrays (not 1D or volume textures, signed or float formats).
        """
        data = _buffer_bytes(dds_bytes, "open_dds()", "DDS")
        size = len(data)
        dds_open = self._dds_fn("dds_open")
        if size < _DDS_MIN_FILE_SIZE:
            raise BasisuTranscodeError(f"open_dds(): not a valid DDS file ({size} bytes; a DDS file has at least {_DDS_MIN_FILE_SIZE})")
        if size > 0xFFFFFFFF:
            raise BasisuTranscodeError(f"open_dds(): DDS data too large ({size} bytes)")
        ptr = self._alloc(size)
        if not ptr:
            raise BasisuTranscodeError(f"open_dds(): failed allocating {size} bytes")
        handle = 0
        try:
            self._write(ptr, data)
            handle = dds_open(ptr, size)
            if not handle:
                raise BasisuTranscodeError(f"open_dds(): not a valid or supported DDS file ({size} bytes)")
            b = self._backend
            fmt = int(b.dds_get_dds_format(handle))
            faces = int(b.dds_get_faces(handle))
            info = DDSInfo(width=int(b.dds_get_width(handle)), height=int(b.dds_get_height(handle)), levels=int(b.dds_get_levels(handle)),
                           layers=int(b.dds_get_layers(handle)), faces=faces, is_cubemap=(faces == 6),
                           has_alpha=bool(b.dds_has_alpha(handle)), is_srgb=bool(b.dds_is_srgb(handle)), is_hdr=bool(b.dds_is_hdr(handle)),
                           tfmt=int(b.dds_get_format(handle)), dds_format=fmt, dds_format_name=DDSFormat.name(fmt))
            token = object()
            self._dds_live[handle] = (token, ptr, info)   # the table, not the DDSHandle object, owns the data pointer
            return DDSHandle(ptr, handle, self, token)
        except BaseException:
            self._dds_live.pop(handle, None)
            try:
                if handle:
                    self._backend.dds_close(handle)
            finally:
                self._free(ptr)
            raise

    def _hd(self, dds_handle: DDSHandle):
        """Validate a DDSHandle and return (raw backend handle, DDSInfo). TypeError if it isn't a DDSHandle (a KTX2Handle included),
        ValueError if it was opened by a different Transcoder or is closed / not open in this Transcoder."""
        if not isinstance(dds_handle, DDSHandle):
            raise TypeError(f"expected a DDSHandle returned by Transcoder.open_dds(), got {type(dds_handle).__name__}")
        if (dds_handle._owner is not None) and (dds_handle._owner is not self):
            raise ValueError("DDS handle belongs to a different Transcoder")
        entry = self._live_entry(dds_handle)
        if entry is None:
            if dds_handle._owner is self:
                self._forget(dds_handle)
            raise ValueError("DDS handle is closed (or wasn't returned by this Transcoder's open_dds())")
        return dds_handle.handle, entry[2]

    @staticmethod
    def _dds_indices(info: DDSInfo, level, layer, face):
        lv = _dds_int("level", level, 0, info.levels - 1)
        ly = _dds_int("layer", layer, 0, max(info.layers, 1) - 1)
        fc = _dds_int("face", face, 0, info.faces - 1)
        return lv, ly, fc

    def get_dds_info(self, dds_handle: DDSHandle) -> DDSInfo:
        """The file's header information (DDSInfo: width, height, levels, layers, faces, is_cubemap, has_alpha, is_srgb, is_hdr, tfmt,
        dds_format, dds_format_name)."""
        return self._hd(dds_handle)[1]

    def get_dds_level_info(self, dds_handle: DDSHandle, level=0, layer=0, face=0) -> DDSLevelInfo:
        """One image's original dimensions (DDSLevelInfo: width, height). layer: 0 to max(layers, 1) - 1; face: 0-5 for cubemaps."""
        h, info = self._hd(dds_handle)
        lv, ly, fc = self._dds_indices(info, level, layer, face)
        return DDSLevelInfo(width=int(self._dds_fn("dds_get_level_orig_width")(h, lv, ly, fc)),
                            height=int(self._dds_fn("dds_get_level_orig_height")(h, lv, ly, fc)))

    def is_dds_format_supported(self, dds_handle: DDSHandle, tfmt) -> bool:
        """True if the file can be transcoded to tfmt (a TranscoderTextureFormat value) with this backend. Never raises for a bad tfmt
        (a non-int or out of range value: False); the handle is checked as usual. PVRTC1 needs power of 2 dimensions."""
        h, _ = self._hd(dds_handle)
        if isinstance(tfmt, bool) or not isinstance(tfmt, numbers.Integral) or not (0 <= int(tfmt) < TranscoderTextureFormat.TOTAL):
            return False
        return bool(self._dds_fn("dds_is_transcode_format_supported")(h, int(tfmt)))

    def get_dds_supported_formats(self, dds_handle: DDSHandle) -> list:
        """Every TranscoderTextureFormat value the file can be transcoded to (TranscoderTextureFormat members, sorted; without 7, the
        library's legacy alias of TF_BC7_RGBA)."""
        h, _ = self._hd(dds_handle)
        fn = self._dds_fn("dds_is_transcode_format_supported")
        return [t for t in TranscoderTextureFormat if fn(h, int(t))]

    def _dds_tfmt(self, tfmt) -> int:
        return _dds_int("tfmt", tfmt, 0, TranscoderTextureFormat.TOTAL - 1)

    def get_dds_level_transcoded_size(self, dds_handle: DDSHandle, tfmt, level=0, layer=0, face=0):
        """(size_in_bytes, size_in_blocks_or_pixels) of this image transcoded to tfmt with a tight layout (PVRTC1: levels smaller than
        8x8 texels count the GL-sized 2x2 block minimum). Doesn't check that the target is supported (see is_dds_format_supported()).
        TypeError / ValueError for bad arguments; BasisuTranscodeError if the size is 0 (too large for 32 bits)."""
        h, info = self._hd(dds_handle)
        t = self._dds_tfmt(tfmt)
        lv, ly, fc = self._dds_indices(info, level, layer, face)
        size_in_bytes = self._dds_fn("dds_get_level_transcoded_size_in_bytes")(h, lv, ly, fc, t)
        size_in_units = self._dds_fn("dds_get_level_transcoded_size_in_blocks_or_pixels")(h, lv, ly, fc, t)
        if (not size_in_bytes) or (not size_in_units):
            raise BasisuTranscodeError(f"DDS transcoded size is 0 for tfmt={t}, level={lv}, layer={ly}, face={fc}")
        return int(size_in_bytes), int(size_in_units)

    def transcode_dds_tfmt_handle(self, dds_handle: DDSHandle, tfmt, level=0, layer=0, face=0, decode_flags=0,
                                  channel0=-1, channel1=-1, *, use_job_pool=None) -> bytes:
        """
        Transcode one image (level, layer, face) of an open DDS file to tfmt (a TranscoderTextureFormat value), tightly packed (the
        size get_dds_level_transcoded_size() gives). BC1/BC3/BC4/BC5/BC7/BC6H files transcoded to their own tfmt, and A8B8G8R8 to
        RGBA32, are a copy of the stored bytes (get_dds_info().tfmt_is_passthrough); everything else is decoded and re-encoded with
        the real-time encoders (BC2 and the other uncompressed layouts too, even to their own tfmt). LDR sources: BC1/BC3/BC4/BC5/BC7,
        ETC1, ETC2 RGB/RGBA, EAC R11/RG11, ASTC LDR 4x4, PVRTC1 (power of 2 only), RGBA32, RGB565, BGR565, RGBA4444. BC6H: BC6H, ASTC HDR
        4x4, RGB_HALF, RGBA_HALF (alpha 1.0), RGB_9E5. See get_dds_supported_formats().
        decode_flags: TranscodeDecodeFlags (HIGH_QUALITY, NO_FULL_ETC2_ENCODER, BC7_EXACT_OPAQUE_ALPHA, TRANSCODE_ALPHA_TO_OPAQUE apply
                      to the LDR re-encodes; for BC6H -> ASTC HDR 4x4, HIGH_QUALITY and ALLOW_JOB_POOL apply; a passthrough and the other
                      BC6H targets ignore them).
        channel0, channel1: Source channels (0-3 = R,G,B,A) for BC4/EAC R11 (channel0) and BC5/EAC RG11 (both). -1 = auto (the default): BC4/R11 R; BC5/RG11 R,G.
        use_job_pool (keyword only): the same argument and flag handling as the KTX2 methods (None: TranscodeDecodeFlags.ALLOW_JOB_POOL
                      is passed while a job pool is set; True: the same; False: never, also cleared from decode_flags). Used by BC6H ->
                      ASTC HDR 4x4 on large levels (>= 1024 blocks by default); other DDS transcodes stay single threaded.
        Raises TypeError / ValueError for bad arguments (an unsupported target lists the supported ones), BasisuTranscodeError if an
        allocation or the transcode fails, NotImplementedError if the backend predates DDS transcoding.
        """
        h, info = self._hd(dds_handle)
        t = self._dds_tfmt(tfmt)
        lv, ly, fc = self._dds_indices(info, level, layer, face)
        flags = _dds_int("decode_flags", decode_flags, 0, 0xFFFFFFFF)
        c0 = _channel_arg("channel0", channel0)
        c1 = _channel_arg("channel1", channel1)
        use_job_pool = _use_job_pool_arg(use_job_pool)
        if use_job_pool is False:
            flags &= ~TranscodeDecodeFlags.ALLOW_JOB_POOL
        flags |= self._pool_flags(use_job_pool)
        if not self._dds_fn("dds_is_transcode_format_supported")(h, t):
            supported = ", ".join(self.tfmt_name(x) for x in self.get_dds_supported_formats(dds_handle))
            raise ValueError(f"this DDS file ({info.dds_format_name}, {info.width}x{info.height}) can't be transcoded to {self.tfmt_name(t)} "
                             f"with this backend (supported: {supported or 'none'})")
        out_size, out_units = self.get_dds_level_transcoded_size(dds_handle, t, lv, ly, fc)
        fn = self._dds_fn("dds_transcode_image_level")
        out_ptr = self._alloc(out_size)
        if not out_ptr:
            raise BasisuTranscodeError(f"Failed allocating {out_size} bytes for the transcoded DDS level")
        try:
            if not fn(h, lv, ly, fc, out_ptr, out_units, t, flags, 0, 0, c0, c1):
                raise BasisuTranscodeError(f"dds_transcode_image_level failed ({info.dds_format_name} -> {self.tfmt_name(t)}, level {lv}, "
                                           f"layer {ly}, face {fc})")
            return self._read(out_ptr, out_size)
        finally:
            self._free(out_ptr)

    def transcode_dds_tfmt(self, dds_bytes, tfmt, level=0, layer=0, face=0, decode_flags=0, channel0=-1, channel1=-1, *,
                           use_job_pool=None) -> bytes:
        """transcode_dds_tfmt_handle() on DDS file data (opens and closes it for you). use_job_pool: see transcode_dds_tfmt_handle()
        (used by BC6H -> ASTC HDR 4x4 on large levels)."""
        with self.open_dds(dds_bytes) as h:
            return self.transcode_dds_tfmt_handle(h, tfmt, level=level, layer=layer, face=face, decode_flags=decode_flags,
                                                  channel0=channel0, channel1=channel1, use_job_pool=use_job_pool)

    def decode_dds_rgba_handle(self, dds_handle: DDSHandle, level=0, layer=0, face=0, decode_flags=0, *, use_job_pool=None):
        """Decode one image of an LDR DDS file to an HxWx4 uint8 RGBA array (ValueError for a BC6H file: use decode_dds_rgba_hdr_handle()).
        BC4 decodes to (R,0,0,255), BC5 to (R,G,0,255), A8 to (0,0,0,A), L8 to (L,L,L,255). use_job_pool: accepted for API symmetry
        (LDR RGBA decode stays single threaded)."""
        _, info = self._hd(dds_handle)
        if info.is_hdr:
            raise ValueError("decode_dds_rgba_handle(): this DDS file is HDR (BC6H): use decode_dds_rgba_hdr_handle()")
        li = self.get_dds_level_info(dds_handle, level, layer, face)
        raw = self.transcode_dds_tfmt_handle(dds_handle, TranscoderTextureFormat.TF_RGBA32, level, layer, face, decode_flags,
                                             use_job_pool=use_job_pool)
        return np.frombuffer(raw, dtype=np.uint8).reshape((li.height, li.width, 4))

    def decode_dds_rgba(self, dds_bytes, level=0, layer=0, face=0, decode_flags=0, *, use_job_pool=None):
        """decode_dds_rgba_handle() on DDS file data (opens and closes it for you)."""
        with self.open_dds(dds_bytes) as h:
            return self.decode_dds_rgba_handle(h, level, layer, face, decode_flags, use_job_pool=use_job_pool)

    def decode_dds_rgba_hdr_handle(self, dds_handle: DDSHandle, level=0, layer=0, face=0, *, use_job_pool=None):
        """Decode one image of a BC6H DDS file to an HxWx4 float32 array (from TF_RGBA_HALF: alpha is 1.0). ValueError for an LDR file.
        use_job_pool: accepted for API symmetry (RGBA_HALF decode stays single threaded)."""
        _, info = self._hd(dds_handle)
        if not info.is_hdr:
            raise ValueError("decode_dds_rgba_hdr_handle(): this DDS file is LDR: use decode_dds_rgba_handle()")
        li = self.get_dds_level_info(dds_handle, level, layer, face)
        raw = self.transcode_dds_tfmt_handle(dds_handle, TranscoderTextureFormat.TF_RGBA_HALF, level, layer, face,
                                             use_job_pool=use_job_pool)
        return np.frombuffer(raw, dtype=np.float16).astype(np.float32).reshape((li.height, li.width, 4))

    def decode_dds_rgba_hdr(self, dds_bytes, level=0, layer=0, face=0, *, use_job_pool=None):
        """decode_dds_rgba_hdr_handle() on DDS file data (opens and closes it for you)."""
        with self.open_dds(dds_bytes) as h:
            return self.decode_dds_rgba_hdr_handle(h, level, layer, face, use_job_pool=use_job_pool)

    # -----------------------------------------------------------------------
    # Real-time raster encoding: plain 8-bit images -> GPU 4x4 blocks (basist::basisu_rt_encode_image(), no KTX2 file involved).
    # Raises NotImplementedError (a RuntimeError) if the backend library predates it.
    # -----------------------------------------------------------------------
    def _rt_fn(self, name):
        fn = getattr(self._backend, name, None)
        if fn is None:
            raise NotImplementedError(f"The {self.backend_name} transcoder backend predates real-time encoding ({name})")
        return fn

    def rt_encode_is_format_supported(self, tfmt) -> bool:
        """
        True if rt_encode() supports tfmt (a TranscoderTextureFormat value or a format name, see rt_encode()) with this backend:
        TF_BC1_RGB, TF_BC2_RGBA, TF_BC3_RGBA, TF_BC4_R, TF_BC5_RG, TF_BC7_RGBA, TF_ETC1_RGB, TF_ETC2_RGB, TF_ETC2_RGBA, TF_ASTC_LDR_4X4_RGBA,
        TF_ETC2_EAC_R11 and TF_ETC2_EAC_RG11. False for every other value (never raises), for a library built without
        BASISD_SUPPORT_XUASTC, and for a backend library that predates real-time encoding.
        """
        try:
            t = _rt_tfmt(tfmt)
        except (TypeError, ValueError):
            return False
        fn = getattr(self._backend, "rt_encode_is_format_supported", None)
        r = fn(t) if fn else None
        return bool(r) if r is not None else False

    def _rt_require(self, tfmt: int):
        """Raises NotImplementedError if the backend predates real-time encoding, ValueError if tfmt isn't an rt_encode() target."""
        fn = getattr(self._backend, "rt_encode_is_format_supported", None)
        r = fn(tfmt) if fn else None
        if r is None:
            raise NotImplementedError(f"The {self.backend_name} transcoder backend predates real-time encoding")
        if not r:
            supported = ", ".join(self.tfmt_name(t) for t in RT_ENCODE_FORMATS if fn(t))
            raise ValueError(f"rt_encode() doesn't support {self.tfmt_name(tfmt)} with this backend (supported: {supported or 'none'})")

    def rt_encode_size(self, tfmt, width: int, height: int):
        """(size_in_bytes, size_in_blocks) of rt_encode()'s output for a width x height image: ceil(w/4) * ceil(h/4) blocks."""
        t = _rt_tfmt(tfmt)
        for v in (width, height):
            if isinstance(v, bool) or not isinstance(v, numbers.Integral) or (int(v) <= 0):
                raise ValueError(f"rt_encode_size(): width and height must be ints > 0, got {width!r}x{height!r}")
        return _rt_check_size(int(width), int(height), 1, self.basis_get_bytes_per_block_or_pixel(t))

    def _rt_source(self, arr, w, h, nc, keep):
        """Return (src_ptr, src_row_pitch_in_bytes, ptr_to_free) for the source pixels. keep (a list) holds every array whose memory
        is passed, until the call returns (the native encode runs with the GIL released)."""
        if self.backend_name == "NATIVE":
            pitch = _rt_native_pitch(arr, w, h, nc)
            src = arr
            if pitch is None:
                src = np.ascontiguousarray(arr)
                pitch = 0
            keep.append(src)
            return src.ctypes.data, pitch, 0
        data = np.ascontiguousarray(arr).tobytes()
        ptr = self._alloc(len(data))
        if not ptr:
            raise BasisuTranscodeError(f"rt_encode(): failed allocating {len(data)} bytes")
        try:
            self._write(ptr, data)
        except BaseException:
            self._free(ptr)
            raise
        return ptr, 0, ptr

    def rt_encode(self, image, tfmt, *, flags=0, swizzle=None, bc7f_flags=None, astc_bc7f_flags=None, use_job_pool=None) -> bytes:
        """
        Real-time encode an 8-bit image to tfmt's 4x4 blocks (basist::basisu_rt_encode_image()). Returns bytes: ceil(w/4) * ceil(h/4)
        blocks (8 or 16 bytes each) in raster order, tightly packed, the layout transcode_tfmt() returns (see rt_encode_size(); a block
        view: np.frombuffer(out, np.uint8).reshape(ceil(h/4), ceil(w/4), bytes_per_block)). The output is the same on every backend.

        image: a numpy uint8 array HxW or HxWx1 (gray), HxWx2 (gray + alpha), HxWx3 (RGB) or HxWx4 (RGBA), any strides (slice it to
               pass fewer channels, e.g. img[..., :3]); or a Pillow L, LA, RGB or RGBA image. Each texel is expanded to RGBA (gray g:
               g,g,g,255; gray + alpha: g,g,g,a; RGB: r,g,b,255), then swizzled, then packed: BC1/ETC1/ETC2 RGB pack RGB, BC2/BC3/ETC2
               RGBA/BC7/ASTC 4x4 RGBA, BC4/EAC R11 R, and BC5/EAC RG11 pack R and G. With the default swizzle, 2-component (gray,
               alpha) input to BC5 and EAC RG11 stores gray and alpha. Any swizzle entry you set, even to its identity value, makes
               the swizzle explicit: unset entries then mean their own channel (0,1,2,3). To pack R and A from 3- or 4-component
               input, use swizzle="raba".
        tfmt:  TF_BC1_RGB, TF_BC2_RGBA, TF_BC3_RGBA, TF_BC4_R, TF_BC5_RG, TF_BC7_RGBA, TF_ETC1_RGB, TF_ETC2_RGB, TF_ETC2_RGBA,
               TF_ASTC_LDR_4X4_RGBA, TF_ETC2_EAC_R11 or TF_ETC2_EAC_RG11 (see rt_encode_is_format_supported()), or a name
               (case-insensitive): bc1 bc2 bc3 bc4 bc5 bc7 etc1 etc2_rgb etc2_rgba astc4x4 eac_r11 eac_rg11, "etc2" = etc2_rgba, "astc" = astc4x4.
        flags: RTEncodeFlags bits (HIGH_QUALITY, NO_FULL_ETC2_ENCODER, BC1_HIGHER_QUALITY, BC7_EXACT_OPAQUE_ALPHA). ALLOW_JOB_POOL is
               added while a job pool is set (set_job_pool_threads(); large images then encode on several threads, same output).
        swizzle: None (default — 2-component gray+alpha to BC5/EAC RG11 stores gray and alpha; all other cases use identity),
               a 4 character string of r/g/b/a or 0-3 ("rgba", "rrra", "0003") or 4 source channel indices, applied after
               the RGBA expansion. Passing an explicit swizzle (even "rgba") always overrides the default. (Not a packed int.)
        bc7f_flags / astc_bc7f_flags: BC7 / ASTC 4x4 only (ignored by other targets): None = the default (BC7: RTEncodeBC7F.DEFAULT,
               or DEFAULT_PARTIALLY_ANALYTICAL with HIGH_QUALITY; ASTC: DEFAULT), else a nonzero valid RTEncodeBC7F value (0 raises
               ValueError: the C API reads it as "the default").
        use_job_pool: None (the default) adds RTEncodeFlags.ALLOW_JOB_POOL while a job pool is set; True the same; False never passes
               it for this call (also cleared from flags). The output is the same either way.

        Raises TypeError / ValueError for bad arguments (checked before the library is called), NotImplementedError if the backend
        library predates real-time encoding, BasisuTranscodeError (a RuntimeError) if an allocation fails. The native backend releases the GIL during the
        encode, so several Python threads may encode at once (even with one Transcoder); don't modify the image meanwhile. The WASM
        backend is single threaded and must not be used from several threads.
        """
        arr, w, h, nc = _rt_image(image)
        t = _rt_tfmt(tfmt)
        self._rt_require(t)
        rt_flags = _rt_flags(flags)
        sw = _rt_swizzle(swizzle)
        b7 = _rt_bc7f("bc7f_flags", bc7f_flags)
        a7 = _rt_bc7f("astc_bc7f_flags", astc_bc7f_flags)
        use_job_pool = _use_job_pool_arg(use_job_pool)
        out_bytes, out_blocks = _rt_check_size(w, h, nc, self.basis_get_bytes_per_block_or_pixel(t))
        fn = self._rt_fn("rt_encode_image")
        if use_job_pool is False:
            rt_flags &= ~RTEncodeFlags.ALLOW_JOB_POOL
        rt_flags |= self._rt_pool_flags(use_job_pool)

        keep = []
        src_ptr, src_pitch, src_free = self._rt_source(arr, w, h, nc, keep)
        out_ptr = 0
        try:
            out_ptr = self._alloc(out_bytes)
            if not out_ptr:
                raise BasisuTranscodeError(f"rt_encode(): failed allocating {out_bytes} bytes")
            if not fn(src_ptr, w, h, nc, src_pitch, out_ptr, out_blocks, t, rt_flags, sw, b7, a7, 0):
                raise BasisuTranscodeError("rt_encode_image() failed (unexpected: the arguments were validated)")
            return self._read(out_ptr, out_bytes)
        finally:
            if out_ptr:
                self._free(out_ptr)
            if src_free:
                self._free(src_free)
            del keep

    def rt_encode_etc1_rgb_a(self, image, *, flags=0, swizzle=None, use_job_pool=None):
        """
        "Two ETC1s" (basist::basisu_rt_encode_image_etc1_rgb_a()): returns (rgb_blocks, alpha_blocks), two TF_ETC1_RGB textures as
        bytes, R,G,B and A as gray, each the size and layout of rt_encode(image, TF_ETC1_RGB). The same as rt_encode(image,
        TF_ETC1_RGB, swizzle=s) and rt_encode(image, TF_ETC1_RGB, swizzle=s[3] * 4), with the source read once. image, flags,
        swizzle and use_job_pool: see rt_encode().
        """
        arr, w, h, nc = _rt_image(image)
        self._rt_require(TranscoderTextureFormat.TF_ETC1_RGB)
        rt_flags = _rt_flags(flags)
        sw = _rt_swizzle(swizzle)
        use_job_pool = _use_job_pool_arg(use_job_pool)
        out_bytes, out_blocks = _rt_check_size(w, h, nc, self.basis_get_bytes_per_block_or_pixel(TranscoderTextureFormat.TF_ETC1_RGB))
        fn = self._rt_fn("rt_encode_image_etc1_rgb_a")
        if use_job_pool is False:
            rt_flags &= ~RTEncodeFlags.ALLOW_JOB_POOL
        rt_flags |= self._rt_pool_flags(use_job_pool)

        keep = []
        src_ptr, src_pitch, src_free = self._rt_source(arr, w, h, nc, keep)
        rgb_ptr = a_ptr = 0
        try:
            rgb_ptr = self._alloc(out_bytes)
            a_ptr = self._alloc(out_bytes) if rgb_ptr else 0   # two allocations: the planes can't overlap
            if not (rgb_ptr and a_ptr):
                raise BasisuTranscodeError(f"rt_encode_etc1_rgb_a(): failed allocating 2 x {out_bytes} bytes")
            if not fn(src_ptr, w, h, nc, src_pitch, rgb_ptr, out_blocks, a_ptr, out_blocks, rt_flags, sw, 0, 0, 0):
                raise BasisuTranscodeError("rt_encode_image_etc1_rgb_a() failed (unexpected: the arguments were validated)")
            return self._read(rgb_ptr, out_bytes), self._read(a_ptr, out_bytes)
        finally:
            if a_ptr:
                self._free(a_ptr)
            if rgb_ptr:
                self._free(rgb_ptr)
            if src_free:
                self._free(src_free)
            del keep

    def tfmt_name(self, tfmt: int):
        """Return the TranscoderTextureFormat constant's name for tfmt (e.g. "TF_BC7_RGBA"), or "UNKNOWN(tfmt)"."""
        try:
            return TranscoderTextureFormat(tfmt).name
        except (ValueError, TypeError):
            return f"UNKNOWN({tfmt})"
