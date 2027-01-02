# basisu_constants.py
import enum
import operator

# ============================================================
# .KTX2/.basis file types
# basist::basis_tex_format
# ============================================================
class BasisTexFormat:
    # Original LDR formats
    cETC1S = 0
    cUASTC_LDR_4x4 = 1

    # HDR
    cUASTC_HDR_4x4 = 2
    cASTC_HDR_6x6 = 3
    cUASTC_HDR_6x6 = 4

    # XUASTC supercompressed LDR formats
    cXUASTC_LDR_4x4  = 5
    cXUASTC_LDR_5x4  = 6
    cXUASTC_LDR_5x5  = 7
    cXUASTC_LDR_6x5  = 8
    cXUASTC_LDR_6x6  = 9
    cXUASTC_LDR_8x5  = 10
    cXUASTC_LDR_8x6  = 11
    cXUASTC_LDR_10x5 = 12
    cXUASTC_LDR_10x6 = 13
    cXUASTC_LDR_8x8  = 14
    cXUASTC_LDR_10x8 = 15
    cXUASTC_LDR_10x10= 16
    cXUASTC_LDR_12x10= 17
    cXUASTC_LDR_12x12= 18

    # Standard ASTC LDR
    cASTC_LDR_4x4  = 19
    cASTC_LDR_5x4  = 20
    cASTC_LDR_5x5  = 21
    cASTC_LDR_6x5  = 22
    cASTC_LDR_6x6  = 23
    cASTC_LDR_8x5  = 24
    cASTC_LDR_8x6  = 25
    cASTC_LDR_10x5 = 26
    cASTC_LDR_10x6 = 27
    cASTC_LDR_8x8  = 28
    cASTC_LDR_10x8 = 29
    cASTC_LDR_10x10= 30
    cASTC_LDR_12x10= 31
    cASTC_LDR_12x12= 32

    # Supercompressed BC7
    cXUBC7 = 33

    # Standard (non-Basis) BC1-5/BC7/BC6H KTX2 files: KTX2-read-only formats (never valid in .basis files, the encoder can't produce them)
    cBC1 = 34
    cBC2 = 35
    cBC3 = 36
    cBC4 = 37
    cBC5 = 38
    cBC7 = 39
    cBC6H = 40      # HDR: BC6H UFLOAT (VK_FORMAT_BC6H_UFLOAT_BLOCK)

    # Standard (non-Basis) ASTC HDR 4x4 KTX2 files (VK_FORMAT_ASTC_4x4_SFLOAT_BLOCK, DFD color model ASTC; not UASTC HDR 4x4, which is
    # cUASTC_HDR_4x4): KTX2-read-only like the BC formats above. HDR.
    cASTC_HDR_4x4 = 41

    # Standard (non-Basis) ASTC HDR KTX2 files at the other 2D block sizes (VK_FORMAT_ASTC_WxH_SFLOAT_BLOCK, DFD color model ASTC; ASTC HDR 6x6 is
    # cASTC_HDR_6x6): KTX2-read-only like cASTC_HDR_4x4. HDR. The order is the ASTC LDR order (by total # of samples).
    cASTC_HDR_5x4 = 42
    cASTC_HDR_5x5 = 43
    cASTC_HDR_6x5 = 44
    cASTC_HDR_8x5 = 45
    cASTC_HDR_8x6 = 46
    cASTC_HDR_10x5 = 47
    cASTC_HDR_10x6 = 48
    cASTC_HDR_8x8 = 49
    cASTC_HDR_10x8 = 50
    cASTC_HDR_10x10 = 51
    cASTC_HDR_12x10 = 52
    cASTC_HDR_12x12 = 53

# ============================================================
# Unified quality level: 1-100 (higher=better quality, 100 disables some codec options)
# ============================================================
class BasisQuality:
    MIN = 1
    MAX = 100

# ============================================================
# Unified effort level: 0-10 (0=fastest, 10=very slow, higher=slower but higher potential quality/more features utilized)
# ============================================================
class BasisEffort:
    MIN = 0
    MAX = 10

    SUPER_FAST = 0
    FAST = 2
    NORMAL = 5
    DEFAULT = 2
    SLOW = 8
    VERY_SLOW = 10

# ============================================================
# C-style API flags
# ============================================================
class BasisFlags:
    NONE = 0
    USE_OPENCL      = 1 << 8
    THREADED        = 1 << 9
    DEBUG_OUTPUT    = 1 << 10

    KTX2_OUTPUT     = 1 << 11
    KTX2_UASTC_ZSTD = 1 << 12

    SRGB            = 1 << 13
    GEN_MIPS_CLAMP  = 1 << 14
    GEN_MIPS_WRAP   = 1 << 15

    Y_FLIP          = 1 << 16

    PRINT_STATS     = 1 << 18
    PRINT_STATUS    = 1 << 19

    DEBUG_IMAGES    = 1 << 20

    REC2020         = 1 << 21
    VALIDATE_OUTPUT = 1 << 22

    XUASTC_LDR_FULL_ARITH  	= 0
    XUASTC_LDR_HYBRID      	= 1 << 23
    XUASTC_LDR_FULL_ZSTD   	= 2 << 23
    XUASTC_LDR_CUSTOM       = 3 << 23
    XUASTC_LDR_SYNTAX_SHIFT = 23
    XUASTC_LDR_SYNTAX_MASK  = 3
    
    TEXTURE_TYPE_2D             = 0 << 25
    TEXTURE_TYPE_2D_ARRAY       = 1 << 25
    TEXTURE_TYPE_CUBEMAP_ARRAY  = 2 << 25
    TEXTURE_TYPE_VIDEO_FRAMES   = 3 << 25
    TEXTURE_TYPE_SHIFT          = 25
    TEXTURE_TYPE_MASK           = 3

    # ASTC/XUASTC LDR deblocking control. Default: block sizes >= 80 texels (10x8 or larger) always get
    # deblocking-aware encoding + the deblocking ID in the file, and so do 40-64 texel block sizes
    # (8x5, 8x6, 10x5, 10x6, 8x8) when the LRDO level in effect is > 20 (XUASTC LDR and ASTC LDR; 0 if
    # LRDO isn't compiled in, see Encoder.is_lrdo_supported()) or, XUASTC LDR only, the quality level is
    # in [1,60).
    # DISABLE_DEBLOCKING turns all of it off, FORCE_DEBLOCKING enables it on all block sizes.
    DISABLE_DEBLOCKING          = 1 << 27
    FORCE_DEBLOCKING            = 1 << 28

    # XUBC7 only: BC7 base-encoder selection, packed into a 3-bit field.
    # Field 0 = bc7f (default fast packer); 1-7 = bc7e_scalar at level 0-6 (field = level + 1).
    # Build a bc7e_scalar value as: ((level + 1) << XUBC7_BASE_ENCODER_SHIFT)
    XUBC7_BASE_ENCODER_BC7F     = 0 << 29
    XUBC7_BASE_ENCODER_SHIFT    = 29
    XUBC7_BASE_ENCODER_MASK     = 7

    # Flag bits >= 32 (flags is 64 bits wide; the reserved bits 43-63 make compression fail).
    # XUASTC LDR only: by default every level of a full arith or hybrid file with >= 3 blocks uses
    # model priming, and large levels of every profile (full ZStd too) are split into stripes; such
    # files need a transcoder that supports them. For a full arith or hybrid file that older (released)
    # transcoders can decode, set BOTH. Full ZStd output (Encoder.compress's default) is never primed:
    # XUASTC_LDR_NO_STRIPES alone makes it decodable by older transcoders. XUASTC_LDR_NO_STRIPES also
    # applies to plain ASTC LDR: its LZ-RDO stage (lrdo_level > 0) then codes each level as one strip.
    XUASTC_LDR_NO_MODEL_PRIMING = 1 << 32
    XUASTC_LDR_NO_STRIPES       = 1 << 33

    # Bit 41: normal map / non-photographic data preset (CLI -normal_map), for normal maps, masks,
    # roughness etc.: linear (as if SRGB were off), no ETC1S endpoint/selector RDO, no XUASTC/ASTC LDR
    # deblocking or sharpening. Compression fails if SRGB or FORCE_DEBLOCKING is also set (Encoder.compress's
    # normal_map=True clears SRGB for you). Needs a backend library that knows it (Encoder.get_known_flags()).
    NORMAL_MAP                  = 1 << 41

    # Bit 42: XUBC7 only: exact opaque alpha (CLI -xubc7_exact_opaque_alpha): every fully opaque 4x4 block decodes
    # alpha 255 exactly (bc7f and bc7e_scalar base encoders). Off (the default), BC7 mode 6 may decode opaque alpha
    # as 254 for slightly better RGB. Other formats ignore it. Needs a backend library that knows it
    # (Encoder.get_known_flags(); older libraries reject the bit). Encoder.compress(xubc7_exact_opaque_alpha=True) sets it.
    XUBC7_EXACT_OPAQUE_ALPHA    = 1 << 42

    # Bits 34-40: the unified LRDO level (CLI -lrdo), 0-100 (0 = off, the default); 101-127 make
    # compression fail. Used by XUASTC LDR and plain ASTC LDR (its LZ RDO: smaller output after Zstd,
    # e.g. KTX2_UASTC_ZSTD) (both only if the library was built with XUASTC LDR LRDO, see
    # Encoder.is_lrdo_supported(); otherwise a nonzero level is ignored with a warning) and XUBC7;
    # other formats ignore it. Build the bits with BasisFlags.lrdo_level(level), or pass
    # Encoder.compress(..., lrdo_level=level).
    LRDO_LEVEL_SHIFT            = 34
    LRDO_LEVEL_MASK             = 0x7F

    @staticmethod
    def lrdo_level(level):
        """Return the flag bits for LRDO level `level` (an integer, e.g. int or numpy integer, 0-100; raises ValueError
        otherwise, including for bool, float and str)."""
        try:
            v = None if isinstance(level, bool) else operator.index(level)
        except TypeError:
            v = None
        if v is None or v < 0 or v > 100:
            raise ValueError(f"LRDO level must be an integer in [0,100], got {level!r}")
        return v << BasisFlags.LRDO_LEVEL_SHIFT

    VERBOSE = DEBUG_OUTPUT | PRINT_STATS | PRINT_STATUS   # == BU_COMP_FLAGS_VERBOSE (encoder/basisu_wasm_api_common.h)
    MIPMAP_CLAMP = GEN_MIPS_CLAMP
    MIPMAP_WRAP  = GEN_MIPS_WRAP

# ============================================================
# Compression result codes (bu_comp_params_get_error(), basisu::basis_compressor::error_code)
# Encoder.compress() raises BasisuEncodeError with one of these in .error_code.
# ============================================================
class BasisCompError:
    SUCCESS                      = 0
    FAILED_INITIALIZING          = 1   # basis_compressor::init() failed (e.g. unsupported parameter combination)
    FAILED_READING_SOURCE_IMAGES = 2
    FAILED_VALIDATING            = 3   # e.g. invalid mipmap/array/cubemap dimensions
    FAILED_ENCODE_UASTC          = 4
    FAILED_FRONTEND              = 5
    FAILED_FRONTEND_EXTRACT      = 6
    FAILED_BACKEND               = 7
    FAILED_CREATE_BASIS_FILE     = 8
    FAILED_WRITING_OUTPUT        = 9   # also: out of memory allocating the output
    FAILED_UASTC_RDO_POST_PROCESS = 10
    FAILED_CREATE_KTX2_FILE      = 11
    FAILED_INVALID_PARAMETERS    = 12  # invalid arguments or flags (reserved flag bits, LRDO level > 100, no images...)

    @staticmethod
    def name(code):
        """Return the name of a result code (e.g. "FAILED_INVALID_PARAMETERS"), or "UNKNOWN(code)"."""
        for k, v in vars(BasisCompError).items():
            if k.isupper() and v == code:
                return k
        return f"UNKNOWN({code})"

# ============================================================
# Quality statistic ids (bu_comp_params_get_stat()); Encoder.last_stats uses the lower-case names.
# Measured on the first image (mip level 0) after transcoding the output; 0 if not applicable.
# ============================================================
class BasisOption:
    """Compression option ids (Encoder.compress()'s num_threads / compute_stats / swizzle / force_alpha; low level:
    the backend's set_option_u32(params, id, value)). The C API's BU_OPT_* (basisu_wasm_api_common.h)."""
    NUM_THREADS   = 1   # with BasisFlags.THREADED, the thread count; 0 (default) = the hardware thread count
    COMPUTE_STATS = 2   # 1 (default) = compute the quality stats; 0 = skip them (faster)
    SWIZZLE       = 3   # the source channel of each output channel, one per byte, R in the low byte; default SWIZZLE_IDENTITY
    FORCE_ALPHA   = 4   # 1 = write alpha data even if every source alpha is 255; 0 (default)
    MIP_FILTER    = 5   # mipmap generation filter: BasisMipFilter (default KAISER); HDR sources always use a box filter
    MIP_SMALLEST_DIM = 6  # generate mipmap levels down to this size (1-16384, default 1)
    MIP_RENORMALIZE  = 7  # 1 = renormalize texels as unit vectors (normal maps); 0 (default)
    MIP_FAST      = 8   # 1 (default) = each level from the previous one; 0 = each level from level 0
    ENSURE_DIV4_MODE = 9  # make each image's width/height divisible by 4 (D3D BC): ENSURE_DIV4_NONE (0, default) / _REPLICATE (1) / _RESIZE (2) / _POINT (3)
    TOTAL         = 10

    # ENSURE_DIV4_MODE values (the C API's BU_ENSURE_DIV4_*)
    ENSURE_DIV4_NONE      = 0  # off
    ENSURE_DIV4_REPLICATE = 1  # enlarge by duplicating the right/bottom edge pixels (not for tiling textures)
    ENSURE_DIV4_RESIZE    = 2  # resample to the next multiple of 4 per axis (tent filter; edges clamped, or wrapped with GEN_MIPS_WRAP (which also generates mipmaps) for tiling textures)
    ENSURE_DIV4_POINT     = 3  # enlarge to the next multiple of 4 per axis by nearest-neighbor point sampling (no filtering, both LDR and HDR)

    SWIZZLE_IDENTITY = 0x03020100
    # C API BT_RT_ENCODE_SWIZZLE_DEFAULT (rt_encode only): each byte 0xFF = default. High-level Transcoder.rt_encode(swizzle=...)
    # takes None for the default and rejects raw ints (same as SWIZZLE_IDENTITY); pass this only to low-level bt_rt_encode_image().
    SWIZZLE_DEFAULT  = 0xFFFFFFFF

    @staticmethod
    def swizzle(spec) -> int:
        """Packs a swizzle: a 4 character string of r/g/b/a or 0-3 (e.g. "rrra" or "0003": R,R,R,A, like the tool's -swizzle) or 4
        source channel indices (0-3)."""
        if isinstance(spec, str):
            if (len(spec) != 4) or any(c not in "rgba0123" for c in spec.lower()):
                raise ValueError(f"swizzle {spec!r}: expected 4 characters from r, g, b, a (or 0-3)")
            idx = [("rgba".index(c) if c in "rgba" else int(c)) for c in spec.lower()]
        else:
            idx = list(spec)
            if (len(idx) != 4) or any((not isinstance(i, int)) or (i < 0) or (i > 3) for i in idx):
                raise ValueError(f"swizzle {spec!r}: expected 4 source channel indices 0-3")
        return idx[0] | (idx[1] << 8) | (idx[2] << 16) | (idx[3] << 24)


class BasisMipFilter:
    """BasisOption.MIP_FILTER values (the C API's BU_MIP_FILTER_*)."""
    BOX = 0
    TENT = 1
    BELL = 2
    B_SPLINE = 3
    MITCHELL = 4
    BLACKMAN = 5
    LANCZOS3 = 6
    LANCZOS4 = 7
    LANCZOS6 = 8
    LANCZOS12 = 9
    KAISER = 10
    GAUSSIAN = 11
    CATMULLROM = 12
    QUADRATIC_INTERP = 13
    QUADRATIC_APPROX = 14
    QUADRATIC_MIX = 15
    TOTAL = 16

    @staticmethod
    def from_name(name) -> int:
        """A BasisMipFilter value from a name like "kaiser" or "lanczos3" (or an int, returned as is after a range check)."""
        import numbers
        if isinstance(name, bool):
            raise ValueError(f"mip filter {name!r}: expected a BasisMipFilter value or name")
        if isinstance(name, numbers.Integral):
            if not (0 <= int(name) < BasisMipFilter.TOTAL):
                raise ValueError(f"mip filter {name}: expected 0-{BasisMipFilter.TOTAL - 1}")
            return int(name)
        key = str(name).upper().replace("-", "_")
        val = getattr(BasisMipFilter, key, None)
        if (not isinstance(val, int)) or key == "TOTAL":
            raise ValueError(f"unknown mip filter {name!r}")
        return val


class TranscoderCaps:
    """Transcoder.get_capabilities() bits (the C API's BT_CAP_*)."""
    KTX2      = 1
    KTX2_ZSTD = 2
    SIMD      = 4
    JOB_POOL  = 8
    XUASTC    = 16
    DDS       = 32   # .DDS files (Transcoder.open_dds() etc.; is_dds_supported() also checks the backend has the functions)


class DDSFormat:
    """The exact format stored in a .DDS file (Transcoder.get_dds_info().dds_format; the C API's BT_DDS_FORMAT_*, basist::dds_format)."""
    INVALID   = 0
    BC1       = 1    # DXT1
    BC2       = 2    # DXT2 / DXT3 (always re-encoded: reported as TF_BC3_RGBA, but not byte compatible)
    BC3       = 3    # DXT4 / DXT5
    BC4       = 4    # ATI1 / BC4U / BC4_UNORM
    BC5       = 5    # ATI2 / BC5U / BC5_UNORM
    BC7       = 6
    R5G6B5    = 7
    A1R5G5B5  = 8
    X1R5G5B5  = 9
    A4R4G4B4  = 10
    X4R4G4B4  = 11
    R8G8B8    = 12   # D3DFMT_R8G8B8: B,G,R in memory
    B8G8R8    = 13   # R,G,B in memory
    A8R8G8B8  = 14   # B,G,R,A in memory
    X8R8G8B8  = 15   # B,G,R,X in memory (opaque)
    A8B8G8R8  = 16   # R,G,B,A in memory
    X8B8G8R8  = 17   # R,G,B,X in memory (opaque)
    R8        = 18   # decodes to (R,0,0,255)
    R8G8      = 19   # decodes to (R,G,0,255)
    A8        = 20   # decodes to (0,0,0,A)
    L8        = 21   # decodes to (L,L,L,255)
    A8L8      = 22   # decodes to (L,L,L,A)
    BC6H      = 23   # BC6H_UF16 (HDR)
    TOTAL     = 24

    @staticmethod
    def name(value) -> str:
        """The constant's name for value (e.g. "BC7"), or "UNKNOWN(value)"."""
        for k, v in vars(DDSFormat).items():
            if k.isupper() and k != "TOTAL" and v == value:
                return k
        return f"UNKNOWN({value})"


class BasisStat:
    VALID                = 0   # 1.0 if the stats are valid
    RGB_AVG_PSNR         = 1   # transcoded RGB PSNR (LDR and HDR)
    RGBA_AVG_PSNR        = 2   # LDR
    A_AVG_PSNR           = 3   # LDR
    LUMA_709_PSNR        = 4   # LDR
    LUMA_601_PSNR        = 5   # LDR
    HDR_ASTC_LOG2_PSNR   = 6   # HDR: ASTC HDR log2 RGB PSNR
    HDR_BC6H_PSNR        = 7   # HDR: BC6H RGB PSNR
    HDR_BC6H_LOG2_PSNR   = 8   # HDR: BC6H log2 RGB PSNR
    BC7_RGB_AVG_PSNR     = 9   # LDR: BC7 (native BC7 for XUBC7)
    BC7_RGBA_AVG_PSNR    = 10
    BC7_A_AVG_PSNR       = 11
    BC7_LUMA_709_PSNR    = 12
    PSNR_HVS_M_Y         = 13  # LDR: PSNR-HVS-M of Rec. 601 Y (8-bit)
    TOTAL                = 14

# ============================================================
# Transcoder Texture Formats (GPU block formats)
# basist::transcoder_texture_format; the C API's BT_TF_* values (TranscoderTextureFormat.TF_X == C's BT_TF_X, TOTAL == BT_TF_TOTAL_TEXTURE_FORMATS; C's old unprefixed TF_X
# names are aliases there)
# ============================================================
class TranscoderTextureFormat(enum.IntEnum):
    """
    The transcode targets, an IntEnum: every member is an int (TF.TF_BC7_RGBA == 6, usable as an int argument anywhere, in
    arithmetic, comparisons, dict keys, f"{t:d}"; str()/format() give the number, as for a plain int). Value 7 isn't a member (the
    library's legacy alias of BC7, never a separate target), so iterating gives the 54 targets.
    TOTAL (55) is a plain int class attribute, not a member: range(TF.TOTAL) still works (it includes 7).
    Lookups: TF(6) (ValueError for 7, TOTAL or any other non-member), TF["TF_BC7_RGBA"], TF.from_name("bc7_rgba"), t.name.
    """
    TF_ETC1_RGB       = 0
    TF_ETC2_RGBA      = 1
    TF_BC1_RGB        = 2
    TF_BC3_RGBA       = 3
    TF_BC4_R          = 4
    TF_BC5_RG         = 5
    TF_BC7_RGBA       = 6

    TF_PVRTC1_4_RGB   = 8
    TF_PVRTC1_4_RGBA  = 9

    TF_ASTC_LDR_4X4_RGBA = 10
    TF_ATC_RGB         = 11
    TF_ATC_RGBA        = 12

    # Uncompressed
    TF_RGBA32         = 13
    TF_RGB565         = 14
    TF_BGR565         = 15
    TF_RGBA4444       = 16

    TF_FXT1_RGB       = 17
    TF_PVRTC2_4_RGB   = 18
    TF_PVRTC2_4_RGBA  = 19

    TF_ETC2_EAC_R11   = 20
    TF_ETC2_EAC_RG11  = 21
    TF_BC6H           = 22

    TF_ASTC_HDR_4X4_RGBA = 23

    TF_RGB_HALF       = 24
    TF_RGBA_HALF      = 25
    TF_RGB_9E5        = 26
    TF_ASTC_HDR_6X6_RGBA = 27

    TF_ASTC_LDR_5X4_RGBA = 28
    TF_ASTC_LDR_5X5_RGBA = 29
    TF_ASTC_LDR_6X5_RGBA = 30
    TF_ASTC_LDR_6X6_RGBA = 31
    TF_ASTC_LDR_8X5_RGBA = 32
    TF_ASTC_LDR_8X6_RGBA = 33
    TF_ASTC_LDR_10X5_RGBA = 34
    TF_ASTC_LDR_10X6_RGBA = 35
    TF_ASTC_LDR_8X8_RGBA  = 36
    TF_ASTC_LDR_10X8_RGBA = 37
    TF_ASTC_LDR_10X10_RGBA= 38
    TF_ASTC_LDR_12X10_RGBA= 39
    TF_ASTC_LDR_12X12_RGBA= 40
    TF_ETC2_RGB       = 41  # opaque 8-byte ETC2 RGB (TF_ETC2_RGBA is ETC2 RGBA)

    # ASTC HDR 5x4-12x12: each is only the native (copy) target of the standard ASTC HDR KTX2 file of the same block size
    # (BasisTexFormat.cASTC_HDR_5x4-cASTC_HDR_12x12)
    TF_ASTC_HDR_5X4_RGBA = 42
    TF_ASTC_HDR_5X5_RGBA = 43
    TF_ASTC_HDR_6X5_RGBA = 44
    TF_ASTC_HDR_8X5_RGBA = 45
    TF_ASTC_HDR_8X6_RGBA = 46
    TF_ASTC_HDR_10X5_RGBA = 47
    TF_ASTC_HDR_10X6_RGBA = 48
    TF_ASTC_HDR_8X8_RGBA = 49
    TF_ASTC_HDR_10X8_RGBA = 50
    TF_ASTC_HDR_10X10_RGBA = 51
    TF_ASTC_HDR_12X10_RGBA = 52
    TF_ASTC_HDR_12X12_RGBA = 53

    # BC2 (DXT2/DXT3: explicit 4-bit alpha + 4-color BC1 color): real-time raster encode (rt_encode()) target only
    # (not a .basis/KTX2/DDS transcode target yet).
    TF_BC2_RGBA = 54

    TOTAL = enum.nonmember(55)   # BT_TF_TOTAL_TEXTURE_FORMATS (a plain int, not a member)

    @classmethod
    def from_name(cls, name: str) -> "TranscoderTextureFormat":
        """The member named name, case-insensitive, with or without the TF_ prefix ("TF_BC7_RGBA", "bc7_rgba"). ValueError for an
        unknown name, TypeError for a non-str."""
        if not isinstance(name, str):
            raise TypeError(f"name must be a str, got {type(name).__name__}")
        key = name.strip().upper()
        if not key.startswith("TF_"):
            key = "TF_" + key
        member = cls.__members__.get(key)
        if member is None:
            raise ValueError(f"unknown TranscoderTextureFormat name {name!r}")
        return member

# ============================================================
# Transcoder Decode Flags: the C API's BT_DECODE_FLAGS_* values (TranscodeDecodeFlags.X == C's BT_DECODE_FLAGS_X, except
# TRANSCODE_ALPHA_TO_OPAQUE == BT_DECODE_FLAGS_TRANSCODE_ALPHA_DATA_TO_OPAQUE_FORMATS)
# ============================================================
class TranscodeDecodeFlags:
    PVRTC_DECODE_TO_NEXT_POW2               = 2
    TRANSCODE_ALPHA_TO_OPAQUE               = 4
    BC1_FORBID_THREE_COLOR_BLOCKS           = 8
    OUTPUT_HAS_ALPHA_INDICES                = 16
    HIGH_QUALITY                            = 32
    # was NO_ETC1S_CHROMA_FILTERING (renamed 2026-11-26 to break old callers; ignored; ETC1S chroma filtering is now opt-in: ETC1S_HIGH_QUALITY_CHROMA_FILTERING)
    DEPRECATED_NO_ETC1S_CHROMA_FILTERING    = 64
    NO_DEBLOCK_FILTERING                    = 128
    FORCE_DEBLOCK_FILTERING                 = 512
    XUASTC_LDR_DISABLE_FAST_BC7_TRANSCODING = 1024
    # ALLOW_JOB_POOL: the transcode may use the job pool set with Transcoder.set_job_pool_threads() (native backend; the WASM
    # backend's single threaded module has no threads). The Transcoder's decode/transcode methods add it themselves while a pool is set.
    ALLOW_JOB_POOL                          = 2048
    # ETC2 RGB and ETC2 RGBA: encode the color (ETC2 RGBA: its color half) as plain ETC1 instead of full ETC2 RGB (planar/T/H), see
    # basist::cDecodeFlagsNoFullETC2Encoder (ETC2 RGB output then equals ETC1 RGB's)
    NO_FULL_ETC2_ENCODER                    = 4096
    # BC7 from UASTC LDR 4x4 / XUASTC LDR / ASTC LDR (and DDS/KTX2 sources re-encoded to BC7): opaque blocks decode alpha 255 exactly (default: pure
    # quality, opaque alpha may decode as 254/251), see basist::cDecodeFlagsBC7ExactOpaqueAlpha. For XUASTC LDR this automatically disables the fast
    # direct BC7 paths.
    BC7_EXACT_OPAQUE_ALPHA                  = 8192
    # ETC1S only: the adaptive chroma filter (re-encodes the filtered blocks), see basist::cDecodeFlagsETC1SHighQualityChromaFiltering.
    # Off by default.
    ETC1S_HIGH_QUALITY_CHROMA_FILTERING     = 16384
    # .DDS files (Transcoder.transcode_dds_tfmt() etc.) honor HIGH_QUALITY, NO_FULL_ETC2_ENCODER, BC7_EXACT_OPAQUE_ALPHA and
    # TRANSCODE_ALPHA_TO_OPAQUE (ETC1, ETC2 RGB and PVRTC1 from a source with alpha) on their LDR re-encodes; for BC6H -> ASTC HDR 4x4,
    # HIGH_QUALITY and ALLOW_JOB_POOL (opt-in banded multithreading on large levels) apply; a passthrough (the stored format) and the
    # other BC6H targets ignore every flag.

# ============================================================
# Real-time raster encoding (Transcoder.rt_encode() / rt_encode_etc1_rgb_a()): the C API's BT_RT_ENCODE_FLAGS_* values
# (RTEncodeFlags.X == C's BT_RT_ENCODE_FLAGS_X), basisu_wasm_api_common.h. The swizzle constants BT_RT_ENCODE_SWIZZLE_IDENTITY and
# BT_RT_ENCODE_SWIZZLE_DEFAULT are BasisOption.SWIZZLE_IDENTITY and BasisOption.SWIZZLE_DEFAULT (the same byte layout);
# rt_encode() takes swizzle=None (default), a 4-character string, or 4 indices, like Encoder.compress() (rejecting raw ints).
# ============================================================
class RTEncodeFlags:
    HIGH_QUALITY            = 1   # rt_encode_params::set_high_quality(true): BC1 HQ, BC7 partially analytical, etc2f HQ, 16-table EAC (not ASTC/ETC1/BC4/BC5)
    NO_FULL_ETC2_ENCODER    = 2   # ETC2 RGB and ETC2 RGBA's color as plain ETC1 (ETC2 RGB output then equals ETC1 RGB's)
    ALLOW_JOB_POOL          = 4   # may use the job pool (Transcoder.set_job_pool_threads()); rt_encode() adds it itself while a pool is set
    BC1_HIGHER_QUALITY      = 8   # BC1, BC2's color half, and BC3's color half with cEncodeBC1HigherQuality (slower; replaces HIGH_QUALITY's BC1 setting)
    BC7_EXACT_OPAQUE_ALPHA  = 16  # BC7: opaque blocks decode alpha 255 exactly (default: pure quality, opaque alpha may decode as 254)
    ALL                     = 31  # every known bit (any other bit is rejected)


# ============================================================
# bc7f flags for rt_encode(bc7f_flags=, astc_bc7f_flags=): the C API's BT_RT_ENCODE_BC7F_* presets (RTEncodeBC7F.DEFAULT == C's
# BT_RT_ENCODE_BC7F_DEFAULT) and the individual bc7f::cPackBC7Flag* bits (transcoder/basisu_transcoder_internal.h, e.g.
# USE_2_SUBSETS_RGB == cPackBC7FlagUse2SubsetsRGB).
# ============================================================
class RTEncodeBC7F:
    # Presets
    DEFAULT_FASTEST              = 128   # USE_TRIVIAL_MODE6: solid blocks mode 5, all others mode 6
    DEFAULT_FASTER               = 176
    DEFAULT_FAST                 = 179
    DEFAULT                      = 255   # BC7's default, and ASTC 4x4's
    DEFAULT_PARTIALLY_ANALYTICAL = 1023  # BC7's default with RTEncodeFlags.HIGH_QUALITY

    # Individual bits
    USE_2_SUBSETS_RGB         = 1      # modes 1/3 for RGB blocks
    USE_2_SUBSETS_RGBA        = 2      # mode 7 for RGBA blocks
    USE_3_SUBSETS_RGB         = 4      # also modes 0/2 (needs USE_2_SUBSETS_RGB)
    USE_DUAL_PLANE_RGB        = 8      # modes 4/5 for RGB blocks
    USE_DUAL_PLANE_RGBA       = 16     # modes 4/5 for RGBA blocks
    PBIT_OPT                  = 32
    PBIT_OPT_MODE6            = 64     # opaque alpha may decode as 254 (see EXACT_OPAQUE_ALPHA)
    USE_TRIVIAL_MODE6         = 128    # fast mode 6 on very low variance blocks
    PARTIALLY_ANALYTICAL_RGB  = 256
    PARTIALLY_ANALYTICAL_RGBA = 512
    NON_ANALYTICAL_RGB        = 1024   # very slow (needs PARTIALLY_ANALYTICAL_RGB)
    NON_ANALYTICAL_RGBA       = 2048   # very slow (needs PARTIALLY_ANALYTICAL_RGBA)
    ASTC_COMPATIBLE           = 4096   # only the 2/3 subset partitions ASTC LDR 4x4 also has (ASTC always adds it)
    DISABLE_RGB_DUAL_PLANE    = 8192
    EXACT_OPAQUE_ALPHA        = 16384  # what RTEncodeFlags.BC7_EXACT_OPAQUE_ALPHA adds for BC7

    @staticmethod
    def is_valid(flags) -> bool:
        """True if flags (an int) is a valid bc7f flags value for the library: only the bits through EXACT_OPAQUE_ALPHA,
        USE_3_SUBSETS_RGB needs USE_2_SUBSETS_RGB, NON_ANALYTICAL_RGB(A) needs PARTIALLY_ANALYTICAL_RGB(A). (0 is valid here, but
        rt_encode() rejects it: the C API reads 0 as "the default".)"""
        # KEEP IN SYNC: rt_encode_capi_bc7f_flags_valid() (encoder/basisu_wasm_transcoder_api.cpp) and rt_enc::bc7f_flags_valid()
        # (transcoder/basisu_rt_encode.inl).
        import numbers
        if isinstance(flags, bool) or not isinstance(flags, numbers.Integral):
            return False
        f = int(flags)
        if (f < 0) or (f & ~((RTEncodeBC7F.EXACT_OPAQUE_ALPHA << 1) - 1)):
            return False
        if (f & RTEncodeBC7F.USE_3_SUBSETS_RGB) and not (f & RTEncodeBC7F.USE_2_SUBSETS_RGB):
            return False
        if (f & RTEncodeBC7F.NON_ANALYTICAL_RGB) and not (f & RTEncodeBC7F.PARTIALLY_ANALYTICAL_RGB):
            return False
        if (f & RTEncodeBC7F.NON_ANALYTICAL_RGBA) and not (f & RTEncodeBC7F.PARTIALLY_ANALYTICAL_RGBA):
            return False
        return True
