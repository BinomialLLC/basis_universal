Python API details
==================

The reference for `basisu_py`. [README.md](README.md) has the short summary.

Contents: [Quick start](#quick-start) ·
[Encoding](#encoding) · [Errors](#errors) · [Opening KTX2 files](#opening-ktx2-files) ·
[Decoding and transcoding](#decoding-and-transcoding) · [File information](#file-information) ·
[Key/values and HDR scale](#keyvalues-and-hdr-scale) · [Standard BC and ASTC HDR KTX2 files](#standard-bc-and-astc-hdr-ktx2-files) ·
[DDS files](#dds-files) · [Real-time encoding](#real-time-encoding) · [Threading and the job pool](#threading-and-the-job-pool) ·
[Format enums](#format-enums) · [Low-level access](#low-level-access) · [Older backend libraries](#older-backend-libraries) ·
[Changes from earlier versions](#changes-from-earlier-versions)


Quick start
-----------

```python
import numpy as np
from basisu_py import Encoder, Transcoder, BasisTexFormat, TranscoderTextureFormat as TF

img = np.random.default_rng(1).integers(0, 256, (64, 64, 4), dtype=np.uint8)

enc = Encoder()
ktx2 = enc.compress(img, format=BasisTexFormat.cXUASTC_LDR_6x6, quality=75, effort=3)
print(enc.last_stats["rgb_avg_psnr"])

tr = Transcoder()
with tr.open(ktx2) as h:
    info = tr.get_ktx2_info(h)                      # width, height, format_name, ...
    rgba = tr.decode_rgba_handle(h)                 # 64x64x4 uint8
    bc7 = tr.transcode_tfmt_handle(h, TF.TF_BC7_RGBA)  # GPU blocks, bytes
```

- Both classes pick a backend: the native extension if it loads, else the WASM module (needs `wasmtime`).
  Force one with `Encoder("native")` / `Encoder("wasm")` (same for `Transcoder`).
  `.backend_name` is `"NATIVE"` or `"WASM"`.
- Versions: `basisu_py.__version__` (e.g. `"3.00"`), `Encoder.get_version()` / `Transcoder.get_version()` (e.g. `300`).


Encoding
--------

`Encoder.compress(image, *, ...)` returns the compressed file as `bytes` (KTX2 with the default flags).
Everything after `image` is keyword-only.

**Input images**

| Input | Treated as |
|---|---|
| numpy `uint8`, HxWx3 or HxWx4 | LDR (RGB gets alpha 255) |
| numpy `float32`, HxWx3 or HxWx4 | HDR (RGB gets alpha 1.0) |
| Pillow image (any mode) | LDR, converted to RGBA |

`compress_float32(arr, **kwargs)` is the same as `compress()` but requires a `float32` array.

**Main arguments**

| Argument | Default | Meaning |
|---|---|---|
| `format` | `-1` | A `BasisTexFormat`. `-1` = `cXUASTC_LDR_6x6` for LDR input, `cUASTC_HDR_6x6` for HDR input. |
| `quality` | `100` | Unified quality level, 1-100 (`BasisQuality`). |
| `effort` | `2` | Unified effort level, 0-10 (`BasisEffort`). |
| `flags` | `KTX2_OUTPUT \| SRGB \| THREADED \| XUASTC_LDR_FULL_ZSTD` | `BasisFlags` bits. |
| `lrdo_level` | `0` | LRDO level 0-100 (0 = off), like the CLI's `-lrdo`. |

`quality` and `effort` are the C API's unified levels (`bu_compress_texture()`'s `quality_level` / `effort_level`).

**Codec-specific quality.** To use the older per-codec controls instead:

- Pass `quality=-1` and put the codec-specific level in the low 8 bits of `flags`.
- Optionally pass `low_level_quality=` (the C API's low-level float). Examples: XUASTC LDR weight grid DCT quality (1-100), UASTC LDR 4x4 RDO quality scalar. `0.0` (the default) = not used.
- `low_level_quality` with any other `quality` raises `ValueError`.
- See the wiki's C API compression page, "Quality and Effort: Which Setting Wins".

**LRDO**

- Used by XUASTC LDR, plain ASTC LDR and XUBC7. Other formats ignore it.
- Plain ASTC LDR (`cASTC_LDR_4x4`-`cASTC_LDR_12x12`): LZ RDO, which picks blocks that compress smaller with Zstd. Use it with
  `BasisFlags.KTX2_UASTC_ZSTD` (its model assumes Zstd level 6; without Zstd the output is meant to be compressed later).
- `Encoder.is_lrdo_supported(format)` says whether it has an effect with the loaded library. XUASTC LDR LRDO (which plain ASTC
  LDR's LZ RDO shares) is a build option.
- Alternative: OR `BasisFlags.lrdo_level(N)` into `flags` (bits 34-40). Don't use both: that raises `ValueError`.

**Other options** (the C API's `BU_OPT_*` options, `BasisOption`)

| Argument | Default | Meaning |
|---|---|---|
| `num_threads` | `0` | Thread count with `BasisFlags.THREADED`. 0 = all hardware threads. |
| `swizzle` | `None` | Source channel for each output channel: `"rrra"`, `"0003"` or 4 indices. |
| `force_alpha` | `False` | Write alpha even if every source alpha is 255. |
| `normal_map` | `False` | Normal maps, masks, roughness, etc. Clears `SRGB`, sets `BasisFlags.NORMAL_MAP` (CLI `-normal_map`). |
| `xubc7_exact_opaque_alpha` | `False` | XUBC7 only: opaque blocks decode alpha 255 exactly (CLI `-xubc7_exact_opaque_alpha`, `BasisFlags.XUBC7_EXACT_OPAQUE_ALPHA`). Off, BC7 mode 6 may decode opaque alpha as 254. |
| `key_values` | `None` | Extra KTX2 key/values: `{"MyKey": b"bytes" or "text"}`. |
| `compute_stats` | `True` | `False` skips the statistics pass (faster, same output). |
| `ensure_divisible_by_4` | `None` | `"replicate"`, `"resize"`, or `"point"`: make the image's width and height divisible by 4 (e.g. 61x37 -> 64x40) before compression, by duplicating its right/bottom edge pixels (`-ensure_divisible_by_4_replicate`), resampling with the tent filter (`-ensure_divisible_by_4_resize`), or nearest-neighbor point sampling (`-ensure_divisible_by_4_point`). `BasisOption.ENSURE_DIV4_MODE`. See below. |

- The thread count doesn't change the output, with one exception: UASTC LDR 4x4 with RDO (quality < 100) splits its RDO pass into min(4, threads) parts.
- `key_values`: `str` values are stored as UTF-8 plus a 0 terminator. Keys starting with `KTX`/`ktx`, the library's own keys, and keys made only of 0x7F bytes (e.g. `"\x7f"`, the KTX2 writer's alignment padding key) are reserved; using one raises `ValueError`.

```python
ktx2 = enc.compress(img, format=BasisTexFormat.cXUBC7, quality=80, lrdo_level=40,
                    swizzle="rgba", key_values={"MyKey": "hello"})
```

- `ensure_divisible_by_4`: some D3D10/11/12 devices require a block-compressed (BC) texture's top mip level to have a width and height divisible by 4 ([`D3D12_FEATURE_DATA_D3D12_OPTIONS8::UnalignedBlockTexturesSupported`](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_feature_data_d3d12_options8) = FALSE). With this set, an image of any size (e.g. a photo) becomes a valid BC texture on them without changing it by hand. Each dimension rounds up to the next multiple of 4 on its own; an image that is already divisible is untouched. `None` (the default) is off. `"replicate"` (`BasisOption.ENSURE_DIV4_REPLICATE`) duplicates the right/bottom edge pixels: not for tiling textures (the duplicated edge breaks the wrap). `"resize"` (`BasisOption.ENSURE_DIV4_RESIZE`) resamples the image with the tent filter (the filter can't be changed from Python; LDR sRGB data is filtered in linear light, HDR in linear float), edges clamped, or wrapped with `BasisFlags.GEN_MIPS_WRAP` (which also generates mipmaps): use that for tiling textures; small images stretch noticeably (5 -> 8 is +60%). `"point"` (`BasisOption.ENSURE_DIV4_POINT`) enlarges the image using nearest-neighbor point sampling (no filtering, blur, or ringing, for both LDR and HDR; spreads the 1–3 duplicated columns/rows across the image). The new image is the texture: the output records the new size (size D3D textures from KTX2 `pixelWidth/Height`), generated mips follow it (61x37 -> 64x40, 32x20, 16x10, ...), and the quality stats are measured against it. With status output (`BasisFlags.PRINT_STATUS`) one line is printed per padded, resized, or point-resampled image. With `mip_levels` the image is left alone (supplied levels can't be padded, resized, or point-resampled): a warning is printed if it isn't divisible by 4. True/False and any other value raise `ValueError` (the old boolean form is gone: use `"replicate"` where you passed `True`). Needs a backend library that supports the mode (`ValueError` otherwise; `"resize"` and `"point"` need newer backends).

**Mipmaps**

Generated mipmaps: set `BasisFlags.GEN_MIPS_CLAMP` or `GEN_MIPS_WRAP` in `flags`, then optionally:

| Argument | Default | Meaning |
|---|---|---|
| `mip_filter` | `None` (kaiser) | A `BasisMipFilter` value or name, e.g. `"lanczos3"`. HDR sources always use a box filter. |
| `mip_smallest_dim` | `None` (1) | Stop at this size. |
| `mip_renormalize` | `False` | Renormalize texels as unit vectors (normal maps, LDR only). The levels are made from the swizzled image, so with a `swizzle` its RGB is renormalized (a warning is printed). |
| `mip_fast` | `True` | Filter each level from the previous one (`False`: from level 0). |

```python
from basisu_py import BasisFlags
flags = BasisFlags.KTX2_OUTPUT | BasisFlags.SRGB | BasisFlags.THREADED | BasisFlags.GEN_MIPS_CLAMP
ktx2 = enc.compress(img, format=BasisTexFormat.cETC1S, flags=flags, mip_filter="lanczos3")
```

Your own mipmaps: `compress(img, ..., mip_levels=[level1, level2, ...])`.

- Up to 15 levels, the same kind of image as `img` (Pillow/`uint8` or `float32`).
- Each level is half the size of the previous one (rounded down, minimum 1).
- Don't also set the `GEN_MIPS` flags.
- C API: `bu_comp_params_set_image_level_rgba32()` / `_float_rgba()`.

Arrays, cubemaps and video aren't exposed by `compress()`. Use the low-level backend objects (see tests/test_mips.py).

**Statistics**

- After a successful `compress()`, `Encoder.last_stats` is a dict of quality numbers measured on the transcoded output.
- Keys are the lower-case `BasisStat` names: `rgb_avg_psnr`, `rgba_avg_psnr`, `luma_709_psnr`, `psnr_hvs_m_y` (LDR), `hdr_astc_log2_psnr` (HDR), and more. Values that don't apply are 0.
- `last_stats` is `None` after a failed call or with `compute_stats=False`.

**Encoder queries**

| Method | Returns |
|---|---|
| `get_version()` | Library version, e.g. `300`. |
| `get_known_flags()` | Mask of the `flags` bits the library accepts. Any other bit makes compression fail. |
| `is_lrdo_supported(format)` | Whether `lrdo_level` has an effect for this format. |
| `get_error_string(code)` | Text for a `BasisCompError` code (`bu_get_error_string()`). |


Errors
------

| Exception | When |
|---|---|
| `TypeError` | Wrong argument type (e.g. a `bool` or `str` where an int is needed). |
| `ValueError` | Out of range argument, or a target the file can't be transcoded to (including PVRTC1 when the file fails the power-of-2 rule — 4x4 padded block grid for ETC1S / UASTC LDR 4x4, level-0 pixel dimensions for other LDR formats — with a backend that exposes the per-file check). The message lists the supported targets. |
| `BasisuError` (a `RuntimeError`) | Base class for library failures and failed allocations. |
| `BasisuEncodeError` (a `BasisuError`) | `Encoder.compress()` failed. |
| `BasisuTranscodeError` (a `BasisuError`) | Invalid file data in `open()` / `open_dds()`, or a failed transcode (e.g. corrupt data, or PVRTC1 non-power-of-2 on an older backend without the per-file check). |
| `NotImplementedError` | The backend library predates the feature (see [Older backend libraries](#older-backend-libraries)). |

- Arguments are checked in Python before the library is called. This covers the KTX2, DDS and real-time encode methods and the `basis_*` helpers.
- `BasisuEncodeError` has `.error_code` (a `BasisCompError` value), `.error_name` and `.error_string` (the library's description). The message includes it.

```python
from basisu_py import BasisuEncodeError
try:
    enc.compress(img, flags=1 << 60)       # a reserved flag bit
except BasisuEncodeError as e:
    print(e.error_name, e.error_string)    # FAILED_INVALID_PARAMETERS ...
```


Opening KTX2 files
------------------

- `Transcoder.open(data)` returns a `KTX2Handle`. It keeps its own copy of the data. `data` can be any buffer (`bytes`, `bytearray`, `memoryview`, a NumPy array of any shape or dtype, `array.array`): its raw bytes, in C order, are the file. Anything else (e.g. `str` or `list`) raises `TypeError`. `open_dds()` takes the same.
- Close it with `h.close()`, `tr.close(h)`, or a `with` block. Closing twice is fine. `h.closed` tells you if it's closed.
- A closed handle, or one from another `Transcoder`, raises `ValueError`.
- Handles can't be copied or pickled.
- A `Transcoder` and its handles must not be used from several threads at once.
- Methods without `_handle` in their name take file data and open/close it for you. Use the handle versions when you read several images from one file.


Decoding and transcoding
------------------------

| Method | Returns |
|---|---|
| `decode_rgba(data, level=0, layer=0, face=0)` | HxWx4 `uint8` (LDR files). |
| `decode_rgba_hdr(data, level=0, layer=0, face=0, apply_map_range=False)` | HxWx4 `float32` (HDR files). |
| `transcode_tfmt(data, tfmt, level=0, layer=0, face=0, decode_flags=0, channel0=-1, channel1=-1)` | `bytes`: the image in `TranscoderTextureFormat` `tfmt`. |
| `transcode(data, family, ...)` | `(bytes, tfmt, block_width, block_height)`. Block size is `None` for uncompressed targets. |

Each has a `..._handle(h, ...)` version (e.g. `transcode_tfmt_handle(h, tfmt)`).

- `level`: 0 to `get_levels() - 1`.
- `layer`: 0 to `max(get_layers(), 1) - 1`. `get_layers()` is 0 for a file that isn't an array.
- `face`: 0 to `get_faces() - 1` (6 faces for cubemaps, else 1).
- `decode_flags`: `TranscodeDecodeFlags` bits, e.g. `HIGH_QUALITY` (slower, higher quality paths of some formats; no effect on ETC1S) or `ETC1S_HIGH_QUALITY_CHROMA_FILTERING` (ETC1S only: the adaptive chroma filter, off by default, for BC7, BC1, BC3, opaque ASTC LDR 4x4, ETC2 RGBA/RGB and RGBA32 output). `DEPRECATED_NO_ETC1S_CHROMA_FILTERING` (64, was `NO_ETC1S_CHROMA_FILTERING`) is ignored.
- `channel0` / `channel1`: the source channel (0-3 = R, G, B, A) for BC4/EAC R11 (`channel0`) and BC5/EAC RG11 (both). -1 = auto (the default); other values raise `ValueError`. Auto: BC4/R11 get R; BC5/RG11 get R,A if a file written by basisu has alpha, else R,G (before v3.0, opaque files got G = 255). Explicit channels are honoured, ETC1S included (0-2 = its color slice, 3 = its alpha slice), except by same-format copies (a BC4/BC5 .dds or standard BC .ktx2 transcoded to its own format), which are not re-encoded and ignore the channels. Only ETC1S fails on a missing channel: channel 3 for BC4/BC5/EAC R11/RG11 from an ETC1S file without alpha raises `BasisuTranscodeError` ("channel 3 (alpha) requested as channel1 of BC5_RG, but the source has no alpha (ETC1S without alpha slices)"); other opaque sources read alpha as 255, and a DDS/standard BC source's missing channels read as constants.
- Output is always tightly packed. Get its size with `get_level_transcoded_size(h, tfmt, level, layer, face)`, which returns `(size_in_bytes, size_in_blocks_or_pixels)`.
- Decoding the wrong kind of file (e.g. `decode_rgba()` on HDR) raises `ValueError`.
- The methods call `start_transcoding()` for you.

**Family names.** `transcode()` and `choose_transcoder_format(h, family)` take a family name and pick the target:

`ASTC`, `BC1`, `BC3`, `BC4`, `BC5`, `BC6H`, `BC7`, `PVRTC1`, `PVRTC2`, `ETC1`, `ETC2_RGB`, `ETC2` (= `ETC2_RGBA`), `ETC2_EAC_R11`, `ETC2_EAC_RG11`, `ATC`, `FXT1`, `RGBA32`, `RGB_HALF`, `RGBA_HALF`, `RGB_9E5`.

- `ASTC` picks the file's own ASTC block size.
- `PVRTC1`, `PVRTC2` and `ATC` pick RGB or RGBA from the file's alpha.
- An unknown family, or an LDR target for an HDR file (or the reverse), raises `ValueError`.

```python
data, tfmt, bw, bh = tr.transcode(ktx2, "BC7")
```


File information
----------------

`get_ktx2_info(h)` returns a frozen `KTX2Info`:

| Fields | Notes |
|---|---|
| `width`, `height`, `levels`, `layers`, `faces`, `is_cubemap` | `layers` 0 = not an array. |
| `basis_tex_format`, `format_name` | e.g. `cXUASTC_LDR_6x6` / `"XUASTC LDR 6x6"`. |
| `block_width`, `block_height` | The file's block size. |
| `has_alpha`, `is_srgb`, `is_hdr`, `is_ldr`, `is_video` | |
| `is_etc1s`, `is_uastc_ldr_4x4`, `is_xuastc_ldr`, `is_astc_ldr`, `is_xubc7`, `is_hdr_4x4`, `is_hdr_6x6`, `is_bc` | Format tests. |
| `vk_format` | The header's vkFormat (0 for Basis formats). |
| `deblocking_filter_index` | 0 if the file has none. |
| `dfd_flags`, `dfd_total_samples`, `dfd_channel_id0/1`, `dfd_color_model`, `dfd_color_primaries`, `dfd_transfer_func` | Data Format Descriptor fields. |
| `hdr_map_range` | HDR files: `(scale, offset)`, else `None`. |
| `ldr_hdr_upconversion_nit_multiplier` | |

Every field also has its own method, e.g. `get_width(h)`, `is_srgb(h)`, `get_dfd_color_model(h)`.

`get_ktx2_level_info(h, level=0, layer=0, face=0)` returns a frozen `KTX2LevelInfo`:
`orig_width/height`, `actual_width/height` (rounded up to whole blocks), `num_blocks_x/y`, `total_blocks`, `alpha_flag`, `iframe_flag`, `num_stripes`.

**Supported targets**

- `get_supported_formats(h)` lists every `TranscoderTextureFormat` the file can be transcoded to.
- `is_format_supported(h, tfmt)` answers for one target. It returns `False` for an invalid `tfmt` instead of raising.
- PVRTC1 (`TF_PVRTC1_4_RGB` / `TF_PVRTC1_4_RGBA`) is only listed for power-of-2 LDR KTX2 files (4x4 padded block grid for ETC1S / UASTC LDR 4x4, level-0 pixel dimensions for the other LDR formats) when using a backend that exposes the per-file check (`bt_ktx2_is_transcode_format_supported`); older backends fall back to `basis_is_format_supported()` and fail at transcode time with `BasisuTranscodeError`.
- ASTC LDR and XUASTC LDR files support their own block size and ASTC 4x4 (a real-time re-encode).

**Stripes**

- `get_level_num_stripes(h, level, layer, face)` (C API `bt_ktx2_get_level_num_stripes()`).
- Only XUASTC LDR and XUBC7 images can be striped. 1 = not striped; 2-16 = the image can transcode on several threads with a [job pool](#threading-and-the-job-pool).
- 0 means the stripe data can't be read (corrupt file).

**Target properties**

`format_info(tfmt)` returns a frozen `TranscoderFormatInfo`:

| Field | Notes |
|---|---|
| `tfmt`, `name` | e.g. `"TF_BC7_RGBA"`. |
| `is_compressed`, `block_width`, `block_height` | Uncompressed targets are 1x1. |
| `bytes_per_block_or_pixel` | Also as `bytes_per_block` / `bytes_per_pixel` (`None` for the other kind). |
| `is_hdr`, `is_astc`, `has_alpha` | |
| `num_channels` | 1 for BC4/EAC R11, 2 for BC5/EAC RG11, else 4 with alpha, 3 without. |

`tfmt` may also be a name: `format_info("BC7_RGBA")`.

**Deblocking queries.** `will_deblock(h, tfmt, decode_flags=0)` says whether transcoding an XUASTC LDR / ASTC LDR file to `tfmt` applies the CPU deblocking filter. `basis_will_deblock(tfmt, basis_tex_format, decode_flags=0)` is the low-level rule without a file: with no file there's no `DeblockFilterID` key, so with neither deblocking flag block sizes of 10x8 and larger deblock. Files (.basis and KTX2 alike) follow their key instead: deblocked by default exactly when the key is present.


Key/values and HDR scale
------------------------

| Method | Returns |
|---|---|
| `get_key_names(h)` | Key names, in file order. |
| `get_key_values(h)` | `{name: bytes}`. |
| `get_key_value(h, name)` | The stored bytes, or `None`. |
| `get_key_value_str(h, name)` | The value as text (trailing 0 bytes removed, strict UTF-8), or `None`. A binary value raises `UnicodeDecodeError`. |
| `get_hdr_map_range(h)` | `(scale, offset)` from the `KTXmapRange` key, or `None`. |

HDR files carry `KTXmapRange` when the source values were too large for ASTC HDR and the encoder scaled them down.
`decode_rgba_hdr(data, apply_map_range=True)` applies it to RGB. The default (`False`) returns the values as stored.


Standard BC and ASTC HDR KTX2 files
-----------------------------------

`open()` also reads standard (non-Basis) KTX2 files, e.g. from KTX-Software, astcenc + `ktx create`, PVRTexTool or basisu_pack.
These formats are read-only: the encoder can't produce them.

| File | `BasisTexFormat` | Targets |
|---|---|---|
| BC1-5, BC7 | `cBC1`..`cBC7` | The same targets and output as the same data in a DDS file. PVRTC1 only at power of 2 sizes. |
| BC6H | `cBC6H` | BC6H, ASTC HDR 4x4, RGB/RGBA half, RGB 9E5. |
| ASTC HDR 4x4 | `cASTC_HDR_4x4` | The same as UASTC HDR 4x4: ASTC HDR 4x4 (a copy), BC6H, RGB/RGBA half, RGB 9E5. |
| ASTC HDR 5x4 ... 12x12 (not 6x6) | `cASTC_HDR_5x4` (42) ... `cASTC_HDR_12x12` (53) | Its own block size's `TF_ASTC_HDR_WxH_RGBA` (a copy; same numbers 42-53), BC6H, RGB/RGBA half, RGB 9E5. |

- Standard ASTC HDR 6x6 files report `cASTC_HDR_6x6`, with the same kind of targets: ASTC HDR 6x6 (a copy), BC6H, RGB/RGBA half, RGB 9E5.
- `is_bc(h)` is `True` for the BC files. `get_vk_format(h)` returns the header's vkFormat.
- `is_hdr_4x4(h)` is `True` for both UASTC HDR 4x4 and ASTC HDR 4x4. Use `get_basis_tex_format(h)` to tell them apart.
- `is_hdr_4x4(h)` and `is_hdr_6x6(h)` are `False` for ASTC HDR 5x4-12x12. Use the format or block size.
- BC6H from these ASTC HDR files is a real-time re-encode. For 5x4-12x12, `TranscodeDecodeFlags.HIGH_QUALITY` changes it.


DDS files
---------

`Transcoder.open_dds(data)` returns a `DDSHandle`. It works like a `KTX2Handle`. The DDS and KTX2 methods don't accept each other's handles (`TypeError`).

```python
with tr.open_dds(open("in.dds", "rb").read()) as h:
    info = tr.get_dds_info(h)
    rgba = tr.decode_dds_rgba_handle(h)                          # HxWx4 uint8
    etc2 = tr.transcode_dds_tfmt_handle(h, TF.TF_ETC2_RGBA)      # bytes
```

| Method | Returns |
|---|---|
| `get_dds_info(h)` | `DDSInfo` (below). |
| `get_dds_level_info(h, level, layer, face)` | `DDSLevelInfo`: `width`, `height`. |
| `get_dds_supported_formats(h)`, `is_dds_format_supported(h, tfmt)` | Supported targets. |
| `get_dds_level_transcoded_size(h, tfmt, level, layer, face)` | `(size_in_bytes, size_in_blocks_or_pixels)`. |
| `transcode_dds_tfmt[_handle](..., tfmt, level, layer, face, decode_flags, channel0, channel1)` | `bytes`. BC5/EAC RG11 default to R,G (pass 0, 3 for R,A). |
| `decode_dds_rgba[_handle](...)` | HxWx4 `uint8` (LDR files). |
| `decode_dds_rgba_hdr[_handle](...)` | HxWx4 `float32` (BC6H files). |

`DDSInfo` fields: `width`, `height`, `levels`, `layers` (0 = not an array), `faces`, `is_cubemap`, `has_alpha`, `is_srgb`, `is_hdr`, `tfmt` (the stored format as a `TranscoderTextureFormat`), `dds_format` (`DDSFormat`), `dds_format_name`, `tfmt_is_passthrough`.

**Sources:** BC1-BC5, BC7, BC6H (unsigned), and uncompressed 8/16/24/32-bit RGB(A), L8, A8L8, A8, R8, R8G8. DX9 and DX10 headers. Mipmaps, cubemaps, arrays and cube arrays. Not 1D or volume textures, signed or float formats.

**Targets**

- LDR files: BC1, BC3, BC4, BC5, BC7, ETC1, ETC2 RGB/RGBA, EAC R11/RG11, ASTC LDR 4x4, PVRTC1 (power of 2 only), RGBA32, RGB565, BGR565, RGBA4444.
- BC6H files: BC6H, ASTC HDR 4x4, RGB/RGBA half, RGB 9E5.
- BC1/BC3/BC4/BC5/BC7/BC6H to their own format, and A8B8G8R8 to RGBA32, copy the stored bytes (`tfmt_is_passthrough`).
- Everything else is decoded and re-encoded with the real-time encoders. That includes BC2 and the other uncompressed layouts.

**Notes**

- `has_alpha` describes the format, not the texels: BC1 reports `True`.
- `is_srgb` is a hint. It is `False` for DX10 `_UNORM` formats that have an `_SRGB` variant, BC4/BC5/BC6H, R8/R8G8 and A8; otherwise `True` (DX9 files carry no colorspace).
- `decode_flags`: `HIGH_QUALITY`, `NO_FULL_ETC2_ENCODER`, `BC7_EXACT_OPAQUE_ALPHA`, and `TRANSCODE_ALPHA_TO_OPAQUE` apply to the LDR re-encodes; for BC6H -> ASTC HDR 4x4, `HIGH_QUALITY` and `ALLOW_JOB_POOL` apply; a passthrough and the other BC6H targets ignore them.
- `use_job_pool` is used by BC6H -> ASTC HDR 4x4 on large levels (>= 1024 blocks by default); other DDS transcodes stay single threaded.
- `Transcoder.is_dds_supported()` is `False` with a backend library that predates DDS support.
- Command line examples: `python3 explode_dds_file.py input.dds`, `python3 transcode_dds_file.py input.dds --format etc2_rgba`. On Windows, run `py` (for the Python 3.11+ version where `basisu` or your built `.pyd` modules are installed) in place of `python3`.


Real-time encoding
------------------

Encodes a plain 8-bit image straight to GPU 4x4 blocks, with no KTX2 file (`basist::basisu_rt_encode_image()`).

```python
blocks = tr.rt_encode(img, "bc7")                 # bytes, raster order
nbytes, nblocks = tr.rt_encode_size("bc7", 64, 64)
rgb, alpha = tr.rt_encode_etc1_rgb_a(img)         # "two ETC1s": RGB and alpha as gray
```

`rt_encode(image, tfmt, *, flags=0, swizzle=None, bc7f_flags=None, astc_bc7f_flags=None, use_job_pool=None)`

- **Output:** ceil(w/4) x ceil(h/4) blocks, tightly packed, the same layout `transcode_tfmt()` returns. Both backends give identical bytes.
- **Targets:** BC1, BC2, BC3, BC4, BC5, BC7, ETC1, ETC2 RGB/RGBA, ASTC 4x4, EAC R11/RG11. `rt_encode_is_format_supported(tfmt)` checks one.
- **`tfmt`** is a `TranscoderTextureFormat` value or a name: `bc1 bc2 bc3 bc4 bc5 bc7 etc1 etc2_rgb etc2_rgba astc4x4 eac_r11 eac_rg11`, plus `etc2` (= etc2_rgba) and `astc` (= astc4x4).
- **`image`:** numpy `uint8` HxW or HxWx1 (gray), HxWx2 (gray + alpha), HxWx3 or HxWx4, any strides; or a Pillow L, LA, RGB or RGBA image.
- **Channels:** BC5 and EAC RG11 pack R and G. With the default swizzle (`swizzle=None`), 2-component (gray, alpha) input to BC5 and EAC RG11 stores gray and alpha. Any swizzle entry you set, even to its identity value (`swizzle="rgba"`), makes the swizzle explicit: unset entries then mean their own channel (0,1,2,3). To pack R and A from 3- or 4-component input, use `swizzle="raba"`.
- **`flags`:** `RTEncodeFlags` bits: `HIGH_QUALITY`, `NO_FULL_ETC2_ENCODER`, `BC1_HIGHER_QUALITY`, `BC7_EXACT_OPAQUE_ALPHA`.
- **`bc7f_flags` / `astc_bc7f_flags`:** BC7 / ASTC 4x4 encoder settings (`RTEncodeBC7F`). `None` = the default.
- The native backend releases the GIL during the encode, so several Python threads can encode at once. The WASM backend is single threaded.
- Command line example: `python3 rt_encode_image.py input.png --format bc7 --hq`. On Windows, run `py` (for the Python 3.11+ version where `basisu` or your built `.pyd` modules are installed) in place of `python3`.


Threading and the job pool
--------------------------

The transcoder can spread large XUASTC LDR, XUBC7, UASTC HDR 4x4 and ASTC HDR levels (and real-time encodes) over extra threads.

```python
if tr.is_job_pool_supported():
    tr.set_job_pool_threads(4)      # 4 extra worker threads
    ...                             # decode/transcode as usual
    tr.set_job_pool_threads(0)      # done
```

- `set_job_pool_threads(n)` returns `False` if the pool can't be set (no job pool support, or more than 256 threads).
- `get_job_pool_threads()` returns the current count (0 = no pool).
- The native backend's pool is process wide. The WASM backend has none.
- While a pool is set, the decode/transcode methods and `rt_encode()` use it automatically. The output is the same.
- Per call, `use_job_pool=False` keeps one call on the calling thread without tearing the pool down. `None` (default) and `True` use the pool if one is set.
- `get_capabilities()` returns `TranscoderCaps` bits (`KTX2`, `KTX2_ZSTD`, `SIMD`, `JOB_POOL`, `XUASTC`, `DDS`).
- `transcoder_format_is_compiled_in(tfmt)` says whether this build can produce a target at all.
- `Transcoder(use_simd=False)` disables all optional transcoder SIMD paths (SSE 4.1, WASM SIMD, ARM64 NEON). Only the first initialization has an effect (per process for native).


Format enums
------------

| Class | What |
|---|---|
| `BasisTexFormat` | File formats (`cETC1S`, `cUASTC_LDR_4x4`, `cXUASTC_LDR_6x6`, `cXUBC7`, `cUASTC_HDR_6x6`, ...). |
| `TranscoderTextureFormat` | Transcode targets (`TF_BC7_RGBA`, `TF_RGBA32`, ...). An `IntEnum`. |
| `BasisFlags`, `BasisQuality`, `BasisEffort`, `BasisOption`, `BasisMipFilter`, `BasisStat`, `BasisCompError` | Encoder constants. |
| `TranscodeDecodeFlags`, `TranscoderCaps`, `RTEncodeFlags`, `RTEncodeBC7F`, `DDSFormat` | Transcoder constants. |

`TranscoderTextureFormat` members are ints, so they work anywhere an int does. It also has:

```python
TF(6)                       # TF.TF_BC7_RGBA
TF["TF_BC7_RGBA"]
TF.from_name("bc7_rgba")    # case-insensitive, TF_ prefix optional
TF.TF_BC7_RGBA.name         # "TF_BC7_RGBA"
list(TF)                    # the 54 targets
```

- Value 7 (the library's legacy BC7 alias) isn't a member.
- `TF.TOTAL` (55) is a plain int, so `range(TF.TOTAL)` works.
- `Transcoder.tfmt_name(tfmt)` returns the name, or `"UNKNOWN(n)"`.


Low-level access
----------------

- The `Transcoder`'s format helpers are public and take no pointers: `basis_get_block_width(tfmt)`, `basis_get_bytes_per_block_or_pixel(tfmt)`, `basis_is_format_supported(tfmt, basis_tex_format)`, `basis_compute_transcoded_image_size_in_bytes(tfmt, w, h)`, `basis_tex_format_is_hdr(fmt)`, and the others named `basis_*`. They map to the C API's `bt_basis_*` functions and check their arguments first.
- The raw C functions that take pointers or raw handles (`ktx2_*`, memory access) are private (`_`-prefixed). Use the handle methods.
- The KTX2 level queries also exist one at a time: `get_level_orig_width(h, level)`, `get_level_num_blocks_x(...)`, `get_level_alpha_flag(...)`, etc.
- `start_transcoding(h)` is called for you by the methods that need it.


Older backend libraries
-----------------------

The package can load a backend library older than itself. Features the library lacks:

- **Degrade quietly** when the result would be the same: e.g. `get_capabilities()` returns `None`, and `num_threads` / `compute_stats` are skipped.
- **Per-file format check fallback:** Backends predating `bt_ktx2_is_transcode_format_supported()` (or without KTX2 BC support) fall back to `basis_is_format_supported()`, so PVRTC1 stays listed for non-power-of-2 KTX2 files and raises `BasisuTranscodeError` at transcode time instead of `ValueError`.
- **Raise** when the result would differ: `ValueError` for `swizzle`, `force_alpha`, `key_values`, the mip options, `ensure_divisible_by_4`, `mip_levels`, `normal_map` and `xubc7_exact_opaque_alpha`; `NotImplementedError` for DDS, real-time encoding, key/value reads, stripes and the deblocking queries.


Changes from earlier versions
-----------------------------

- `Transcoder.open()` raises `BasisuTranscodeError` on invalid data. It used to return a 0 handle.
- `Transcoder.open()` and `open_dds()` (and the methods that take file data) read any buffer's raw bytes. Before, `open()` took its size from `len()`, so a 2-D or non-uint8 NumPy array or an `array.array` was read wrongly (on the native backend it overflowed the copy), and `open_dds()` refused anything but `bytes`, `bytearray` and `memoryview`.
- `BasisFlags.VERBOSE` now includes `DEBUG_OUTPUT`, like the C API's `BU_COMP_FLAGS_VERBOSE`.
- A bad KTX2 level, layer, face or target raises `ValueError` (it used to raise `BasisuTranscodeError` from the library).
- `choose_transcoder_format()`, `transcode()` and `transcode_handle()` raise `ValueError` for an unknown family. They used to fall back to RGBA32 / RGBA half.
- `TranscoderTextureFormat` is an `IntEnum` (it was a plain class of ints). Values still work as ints, and `str()` still gives the number, but `repr()` now gives `<TranscoderTextureFormat.TF_BC7_RGBA: 6>`, and the format lists the `Transcoder` returns contain members.


Fast LDR metrics
----------------

When `compute_stats=True` is used on LDR encodes, the encoder backend uses the optimized bitwise-exact fast LDR PSNR implementation by default (`BASISU_DEFAULT_USE_FAST_METRICS=1`, inheriting the compiled library default; HDR stats are unchanged). LDR PSNR is unconditionally 0-ULP bitwise-exact vs. the original reference oracle across all platforms. There is currently no Python/C-API runtime toggle to switch back to the reference oracle or enable live verification (`-no_fast_metrics` / `-verify_fast_metrics` in the `basisu` / `basisu_pack` CLIs, and `basisu_set_use_fast_metrics()` / `basisu_set_verify_fast_metrics()` or `basis_compressor_params::m_use_fast_metrics` / `m_verify_fast_metrics` in C++).
