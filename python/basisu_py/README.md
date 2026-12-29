basisu_py
=========

Python support for the Basis Universal KTX2 compressor and transcoder (which
also reads .DDS files). It's
layered on the library's plain C API (`bu_*` compression, `bt_*` transcoding,
see the wiki's "Pure C API" pages), using either:

- native modules (`basisu_python` / `basisu_transcoder_python`, `.so` on
  Linux/macOS, `.pyd` on Windows, built for one Python version — prebuilt
  native wheels for Python 3.11+ are published on PyPI via `pip install basisu`,
  or build from source), or
- the WASM fallback: the single threaded WASI modules in `wasm/`
  (`basisu_module_st.wasm`, `basisu_transcoder_module_st.wasm`), run with the
  `wasmtime` package. Slower, and single threaded (no encoder threads, no
  transcoder job pool).

`Encoder()` and `Transcoder()` try native first and fall back to WASM
(`backend="native"` / `"wasm"` forces one). License: Apache 2.0.

Compressing
-----------

```python
import numpy as np
from basisu_py import Encoder, BasisTexFormat, BasisFlags

enc = Encoder()
img = np.zeros((256, 256, 4), np.uint8)          # HxWx3/4 uint8 (LDR), float32 (HDR), or a Pillow image
ktx2 = enc.compress(img, format=BasisTexFormat.cXUASTC_LDR_6x6, quality=75, effort=3,
                    flags=BasisFlags.KTX2_OUTPUT | BasisFlags.SRGB | BasisFlags.THREADED)
print(enc.last_stats["rgb_avg_psnr"])            # quality stats of the transcoded output
```

- `quality` (1-100) and `effort` (0-10) are the C API's unified levels; they
  override the codec-specific level in the low 8 bits of `flags` (use
  `quality=-1` / `effort=-1` to use those instead).
- Keyword options (the C API's `BU_OPT_*`): `num_threads`, `compute_stats`,
  `swizzle` (e.g. `"rrra"`), `force_alpha`, `key_values` (a dict of KTX2
  key/values to write), `normal_map`, `xubc7_exact_opaque_alpha` (XUBC7:
  every fully opaque block decodes alpha 255 exactly, bc7f or bc7e_scalar),
  `lrdo_level`, and for generated mipmaps
  (`BasisFlags.GEN_MIPS_CLAMP` / `GEN_MIPS_WRAP`) `mip_filter` (a
  `BasisMipFilter` value or a name like `"lanczos3"`), `mip_smallest_dim`,
  `mip_renormalize`, `mip_fast`, and `ensure_divisible_by_4` (`None`,
  `"replicate"`, `"resize"`, or `"point"`: make the width/height divisible by 4
  by edge duplication, tent-filter resample (for tiling textures, with
  `GEN_MIPS_WRAP`, which also generates mipmaps: the resize follows the mip
  clamp/wrap mode), or nearest-neighbor point sampling (no filtering, both LDR
  and HDR), for D3D
  devices that need a BC texture's top mip level divisible by 4,
  [UnalignedBlockTexturesSupported](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_feature_data_d3d12_options8)
  = FALSE; off by default; `"replicate"` isn't meant for cubemaps, whose
  padded edge texels would break the seams between faces, and cubemaps are
  normally authored square, typically power-of-2, so they need none of these).
- User-supplied mipmap levels: `mip_levels=[level1, level2, ...]` (up to 15,
  the same kind of image as `image`, each half the size of the previous level).
- `low_level_quality` is the C API's low-level float quality
  (`bu_compress_texture()`'s last parameter, e.g. the XUASTC LDR weight grid
  DCT quality or the UASTC LDR 4x4 RDO quality scalar), used only with
  `quality=-1`.
- `Encoder.compress()` takes one 2D image (and its mipmap levels). Arrays,
  cubemaps and video need the low-level backend (`enc._native` or
  `enc._wasm`: `new_params()`, `set_image_rgba32()`, `set_image_level_rgba32()`,
  `set_option_u32()`, `compress()`, ...), which mirrors the C API one to one.
- Errors raise `BasisuEncodeError` with `.error_code` (`BasisCompError`) and
  `.error_string` (the library's description of it, also in the message).
  Everything after `image` is keyword-only.

Transcoding
-----------

```python
from basisu_py import Transcoder, TranscoderTextureFormat as TF

tr = Transcoder()
with tr.open(ktx2) as h:
    rgba = tr.decode_rgba_handle(h)                  # HxWx4 uint8 (decode_rgba_hdr_handle() for HDR)
    if tr.is_job_pool_supported():
        tr.set_job_pool_threads(3)                   # opt-in threaded transcoding (same output)
    bc7 = tr.transcode_tfmt_handle(h, TF.TF_BC7_RGBA, level=0)
    size_bytes, size_blocks = tr.get_level_transcoded_size(h, TF.TF_BC7_RGBA, 0)
    tr.set_job_pool_threads(0)
```

- The decode/transcode methods call `start_transcoding()` themselves, and pass
  `TranscodeDecodeFlags.ALLOW_JOB_POOL` while a job pool is set. Each of them,
  the DDS methods and `rt_encode()` / `rt_encode_etc1_rgb_a()` take the keyword
  `use_job_pool`: `None` (the default) = that behavior, `True` = the same,
  `False` = never pass the flag for this call (the pool stays set for the
  others). The output is the same either way. (For DDS, the job pool is used
  for large BC6H → ASTC HDR 4x4 transcodes with non-overlapping buffers; all
  other DDS transcodes are single-threaded per call.)
- File information, the KTX2 counterparts of the DDS calls:
  `get_ktx2_info(h)` (a frozen `KTX2Info`: width, height, levels, layers,
  faces, `basis_tex_format`, `format_name` such as `"XUASTC LDR 6x6"`,
  `"ETC1S"` or `"UASTC HDR 4x4"`, block size, `has_alpha`, `is_srgb`,
  `is_hdr`, `is_video`, the `is_etc1s`/`is_xuastc_ldr`/... flags,
  `deblocking_filter_index`, the DFD fields, `hdr_map_range` (HDR files,
  else `None`), `ldr_hdr_upconversion_nit_multiplier`, `is_bc`, `vk_format`),
  `get_ktx2_level_info(h, level=0, layer=0, face=0)` (a frozen
  `KTX2LevelInfo`: orig/actual width and height, block counts, alpha and
  I-frame flags, `num_stripes`), `get_supported_formats(h)` (the targets
  `transcode_tfmt_handle()` accepts for the file) and
  `is_format_supported(h, tfmt)`. Standard BC1-5/BC7 and BC6H (HDR) KTX2 files (KTX2-read-only)
  open like any other KTX2 file and transcode like the same BC data in a .DDS
  file; `is_bc(h)` and `get_vk_format(h)` identify them. Standard ASTC HDR 4x4
  KTX2 files (`BasisTexFormat.cASTC_HDR_4x4`, KTX2-read-only) transcode to the
  same targets as UASTC HDR 4x4; `is_hdr_4x4(h)` is True for both. Standard
  ASTC HDR KTX2 files at the other 12 block sizes (`BasisTexFormat.cASTC_HDR_5x4`
  = 42 ... `cASTC_HDR_12x12` = 53, KTX2-read-only) transcode to their own
  size's `TF_ASTC_HDR_<W>X<H>_RGBA` (42-53, a copy of the blocks), BC6H,
  RGB/RGBA half and RGB 9E5; `is_hdr_4x4(h)`/`is_hdr_6x6(h)` are False for them.
- `get_level_num_stripes(h, level, layer, face)`: 1 for an image that isn't
  split into stripes (and for every format other than XUASTC LDR and XUBC7),
  else 2-16 (the stripes can be transcoded on several threads with a job
  pool); 0 if the image's stripe data can't be read. It and
  `get_ktx2_level_info()` call `start_transcoding()`, so they raise
  `BasisuTranscodeError` if that fails (corrupt data). A backend library that
  predates it raises `NotImplementedError` (`KTX2LevelInfo.num_stripes` is
  then `None`).
- `format_info(tfmt)` (a frozen `TranscoderFormatInfo`: name, block size,
  `bytes_per_block_or_pixel`, `is_compressed`, `is_hdr`, `is_astc`,
  `has_alpha`, `num_channels`) for any target; `tfmt` may also be a name like
  `"BC7_RGBA"`.
- `get_capabilities()` (`TranscoderCaps` bits), `transcoder_format_is_compiled_in()`,
  `will_deblock()`, `get_key_values()` / `get_key_value()` (bytes),
  `get_key_value_str()` (text: trailing 0 bytes removed, strict UTF-8, so a
  binary value raises `UnicodeDecodeError`; `None` if the key is missing),
  `get_hdr_map_range()`.
- `KTX2Handle`s are bound to their `Transcoder`; using a closed handle raises
  `ValueError`.
- Bad arguments raise `TypeError`/`ValueError` before the library is called,
  as for DDS: a non-int (or `bool`) level, layer, face, `tfmt`,
  `decode_flags` or channel is a `TypeError`; an out of range one (level 0 to
  `get_levels() - 1`, layer 0 to `max(get_layers(), 1) - 1`, face 0 to
  `get_faces() - 1`, channels -1 to 3) or a target the file can't be
  transcoded to (including PVRTC1 when the file fails the power-of-2 rule —
  4x4 padded block grid for ETC1S / UASTC LDR 4x4, level-0 pixel dimensions
  for other LDR formats — with a backend that exposes the per-file check;
  the message lists the supported ones) a `ValueError`. The
  `basis_*` helpers check their format arguments the same way (and
  `basis_compute_transcoded_image_size_in_bytes()` needs a width and height
  >= 1; out of range values used to give 0/False, now they raise), and take
  positional arguments only. `transcoder_format_is_compiled_in()` returns
  `False` for any invalid value. A failed
  transcode (e.g. corrupt file data, or PVRTC1 non-power-of-2 on an older
  backend without the per-file check) raises
  `BasisuTranscodeError`.

DDS files
---------

```python
from basisu_py import Transcoder, TranscoderTextureFormat as TF, DDSFormat

tr = Transcoder()
with tr.open_dds(dds_bytes) as h:                    # a DDSHandle (BasisuTranscodeError for invalid data)
    info = tr.get_dds_info(h)                        # DDSInfo: width, height, levels, layers, faces, is_hdr, dds_format_name...
    rgba = tr.decode_dds_rgba_handle(h, level=0, layer=0, face=0)   # HxWx4 uint8 (BC6H: decode_dds_rgba_hdr_handle())
    for tfmt in tr.get_dds_supported_formats(h):
        data = tr.transcode_dds_tfmt_handle(h, tfmt)                # tight, get_dds_level_transcoded_size(h, tfmt)[0] bytes
```

- Sources: BC1-BC5, BC7, BC6H (unsigned) and uncompressed RGB(A)/luminance/
  alpha layouts (`DDSFormat`), DX9 and DX10 headers, mipmaps, cubemaps,
  arrays (`info.layers` 0 = not an array) and cube arrays.
- BC1/BC3/BC4/BC5/BC7/BC6H files transcoded to their own format
  (`info.tfmt`), and A8B8G8R8 to RGBA32, are a copy of the stored bytes
  (`info.tfmt_is_passthrough`); everything else, BC2 and the other
  uncompressed layouts included, is decoded and re-encoded with the
  real-time encoders. LDR and HDR (BC6H) targets don't mix.
- `decode_flags`: `HIGH_QUALITY`, `NO_FULL_ETC2_ENCODER`,
  `BC7_EXACT_OPAQUE_ALPHA` and `TRANSCODE_ALPHA_TO_OPAQUE` apply to the LDR
  re-encodes; BC6H → ASTC HDR 4x4 honors `HIGH_QUALITY` and `ALLOW_JOB_POOL`
  (large levels with non-overlapping buffers); passthroughs and other BC6H
  targets ignore them.
- Bad arguments raise `TypeError`/`ValueError` before the library is called
  (an unsupported target lists the supported ones). Handles follow the
  `KTX2Handle` rules and aren't thread-safe; `close()` takes both kinds.
- See `../explode_dds_file.py` and `../transcode_dds_file.py`.

Real-time encoding
------------------

`Transcoder` can also encode plain 8-bit images straight to GPU 4x4 block
formats (the transcoder's real-time encoders, no KTX2 file involved):

```python
import numpy as np
from PIL import Image
from basisu_py import Transcoder, TranscoderTextureFormat as TF, RTEncodeFlags

tr = Transcoder()
img = np.asarray(Image.open("in.png").convert("RGBA"))   # HxW, HxWx2, HxWx3 or HxWx4 uint8 (or a Pillow image)
bc7 = tr.rt_encode(img, TF.TF_BC7_RGBA, flags=RTEncodeFlags.HIGH_QUALITY)
rgb, a = tr.rt_encode_etc1_rgb_a(img)               # "two ETC1s": R,G,B and A as gray
bc5 = tr.rt_encode(img, TF.TF_BC5_RG)                # R and G for 3/4 comps, gray and alpha for 2 comps (swizzle="raba" for R and A from RGBA)
blocks = np.frombuffer(bc7, np.uint8).reshape((img.shape[0] + 3) // 4, (img.shape[1] + 3) // 4, 16)
```

- Targets: `TF_BC1_RGB`, `TF_BC2_RGBA`, `TF_BC3_RGBA`, `TF_BC4_R`, `TF_BC5_RG`,
  `TF_BC7_RGBA`, `TF_ETC1_RGB`, `TF_ETC2_RGB`, `TF_ETC2_RGBA`,
  `TF_ASTC_LDR_4X4_RGBA`, `TF_ETC2_EAC_R11`, `TF_ETC2_EAC_RG11` (see
  `rt_encode_is_format_supported()`), or the `basisu -rt_format` names (`"bc7"`,
  `"etc2_rgb"`, `"astc4x4"`, ...).
- The output is `bytes`: ceil(w/4) x ceil(h/4) blocks in raster order, the
  layout `transcode_tfmt()` returns, byte-identical on both backends.
- Channels: 1 component is gray (g,g,g,255), 2 is gray + alpha (g,g,g,a),
  3 is RGB. The `swizzle` (e.g. `"rrra"`) is applied after that. BC5 and EAC
  RG11 pack R and G. With the default swizzle (`swizzle=None`), 2-component
  (gray, alpha) input to BC5 and EAC RG11 stores gray and alpha. Any swizzle
  entry you set, even to its identity value (`swizzle="rgba"`), makes the
  swizzle explicit: unset entries then mean their own channel (0,1,2,3). To
  pack R and A from 3- or 4-component input, pass `swizzle="raba"`.
- `flags`: `RTEncodeFlags` bits (`HIGH_QUALITY`, `NO_FULL_ETC2_ENCODER`,
  `BC1_HIGHER_QUALITY`, `BC7_EXACT_OPAQUE_ALPHA`). `bc7f_flags=` /
  `astc_bc7f_flags=` take `RTEncodeBC7F` values (`None` = the default).
- With a job pool set (`set_job_pool_threads(n)`, native backend), large images
  encode on several threads. The native backend releases the GIL while it
  encodes.
- See `../rt_encode_image.py` for a command line example (the Python version of
  `basisu -rt_encode`).

Constants
---------

`basisu_py.constants` has the C API's constants as classes: `BasisTexFormat`
(`BTF_*`), `BasisFlags` (`BU_COMP_FLAGS_*`), `BasisQuality`, `BasisEffort`,
`BasisOption` (`BU_OPT_*`), `BasisMipFilter` (`BU_MIP_FILTER_*`),
`BasisCompError`, `BasisStat`, `TranscoderTextureFormat` (`BT_TF_*`),
`TranscodeDecodeFlags` (`BT_DECODE_FLAGS_*`), `TranscoderCaps` (`BT_CAP_*`),
`RTEncodeFlags` (`BT_RT_ENCODE_FLAGS_*`), `RTEncodeBC7F` (`BT_RT_ENCODE_BC7F_*`
and the bc7f flag bits) and `DDSFormat` (`BT_DDS_FORMAT_*`), all also importable
from `basisu_py` itself.
(`BasisOption.SWIZZLE_IDENTITY` is `BT_RT_ENCODE_SWIZZLE_IDENTITY`, and
`BasisOption.SWIZZLE_DEFAULT` is `BT_RT_ENCODE_SWIZZLE_DEFAULT`; high-level
`rt_encode(swizzle=...)` takes `None` for the default and rejects raw ints.)
ETC1S chroma filtering is `TranscodeDecodeFlags.ETC1S_HIGH_QUALITY_CHROMA_FILTERING`
(off by default); `HIGH_QUALITY` has no effect on ETC1S, and
`DEPRECATED_NO_ETC1S_CHROMA_FILTERING` (was `NO_ETC1S_CHROMA_FILTERING`) is
ignored.
The Python names don't change with the C API's `BT_` prefix (e.g.
`TranscoderTextureFormat.TF_RGBA32` is `BT_TF_RGBA32`).
`TranscoderTextureFormat` is an `IntEnum`: its members are ints everywhere an
int works (arguments, comparisons, `f"{t:d}"`; `str()` gives the number), and
it adds `t.name`, `TranscoderTextureFormat(6)` and
`TranscoderTextureFormat.from_name("bc7_rgba")`. Iterating it gives the 54
targets (7, the library's legacy BC7 alias, isn't a member); `TOTAL` (55) is a
plain int, not a member. The other constant classes are plain classes of ints.

64-bit flags
------------

`flags` is 64 bits wide: bits 32-42 hold `XUASTC_LDR_NO_MODEL_PRIMING`,
`XUASTC_LDR_NO_STRIPES`, the LRDO level (`BasisFlags.lrdo_level(n)`),
`NORMAL_MAP` and `XUBC7_EXACT_OPAQUE_ALPHA`; bits 43-63 are reserved and make
compression fail. Python ints
carry all 64 bits to both backends (the WASM backend passes them as a WASM
`i64`; only JavaScript hosts need `BigInt` for these, and for the `uint64_t`
offsets and handles). Build flags with `|` from the `BasisFlags` constants and
keep them non-negative: a negative value is rejected (on the WASM backend it
reaches the library as a value with the reserved high bits set).
`Encoder.get_known_flags()` returns the bits the loaded library accepts.

See `../README.md` for building the modules and running the tests.
