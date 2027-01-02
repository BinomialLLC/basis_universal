# basisu: Basis Universal for Python

> [!NOTE]
> **Not yet published on PyPI.** This file is the PyPI package description template (`pyproject.toml`). Until wheels are uploaded to PyPI, install locally from a repo checkout using `python/build_wheel.py` (below), or run directly from `python/` with `pip install numpy wasmtime`. See [`python/README.md`](README.md) and [`python/WHEELS.md`](WHEELS.md).

Python bindings for [Basis Universal](https://github.com/BinomialLLC/basis_universal), Binomial's supercompressed GPU texture
codec. Encode images to KTX2 files (ETC1S, UASTC LDR/HDR, XUASTC LDR, ASTC LDR/HDR, XUBC7) and transcode KTX2 files to the GPU
formats every platform uses (BC1-BC7, ASTC, ETC1/ETC2, PVRTC, uncompressed RGBA and more). It also reads .DDS files (BC1-BC7, BC6H
and uncompressed) and transcodes them to the same formats, reads standard KTX2 files (e.g. from Khronos KTX-Software) holding BC1-BC7,
BC6H, ASTC LDR or ASTC HDR (every 2D block size, 4x4 to 12x12) blocks, and real-time encodes plain images straight to GPU block formats.

```sh
# Build and install a local wheel from a repo checkout (add --pure for a zero-compiler WASM wheel):
python python/build_wheel.py build_wheel_work dist
pip install dist/basisu-*.whl
```

The import name is `basisu_py`. Python 3.11 or later.

**This is an alpha of the Python API:** it works and is tested, but it may still change between releases.

## Backends

`Encoder()` and `Transcoder()` use the native extension modules when there's one for your platform and Python version, and
otherwise fall back to the bundled WASM modules (run with [wasmtime](https://pypi.org/project/wasmtime/)). The WASM fallback
is slower and single threaded, and produces deterministic, bit-exact output matching the native backend across codecs. `backend="native"` or
`backend="wasm"` forces one; `.backend_name` says which one you got.

## Compressing

```python
import numpy as np
from basisu_py import Encoder, BasisTexFormat, BasisFlags

enc = Encoder()
img = np.zeros((256, 256, 4), np.uint8)   # HxWx3/4 uint8 (LDR), HxWx3/4 float32 (HDR), or a Pillow image
ktx2 = enc.compress(img, format=BasisTexFormat.cXUASTC_LDR_6x6, quality=75, effort=3,
                    flags=BasisFlags.KTX2_OUTPUT | BasisFlags.SRGB | BasisFlags.THREADED)
print(enc.last_stats["rgb_avg_psnr"])     # quality statistics of the transcoded output
```

`quality` (1-100) and `effort` (0-10) are the library's unified levels. Other options: `lrdo_level` (lossy rate-distortion
optimization, 0-100, for XUASTC LDR, plain ASTC LDR and XUBC7), `normal_map`, `xubc7_exact_opaque_alpha` (XUBC7: opaque blocks decode
alpha 255 exactly), `swizzle`, `num_threads`, `key_values`, generated or user-supplied mipmaps. Everything after the image is keyword-only. Errors raise `BasisuEncodeError` with the library's error code and description;
transcoder errors raise `BasisuTranscodeError`. Both are `BasisuError`s, which are `RuntimeError`s.

## Transcoding

```python
from basisu_py import Transcoder, TranscoderTextureFormat as TF

tr = Transcoder()
with tr.open(ktx2) as h:
    rgba = tr.decode_rgba_handle(h)                     # HxWx4 uint8 (decode_rgba_hdr_handle() for HDR files)
    bc7 = tr.transcode_tfmt_handle(h, TF.TF_BC7_RGBA)   # the level's BC7 blocks
```

## Transcoding DDS files

```python
from basisu_py import Transcoder, TranscoderTextureFormat as TF

tr = Transcoder()
with tr.open_dds(dds_bytes) as h:
    info = tr.get_dds_info(h)                                 # width, height, levels, layers, faces, dds_format_name, is_hdr...
    rgba = tr.decode_dds_rgba_handle(h, level=0)              # HxWx4 uint8 (decode_dds_rgba_hdr_handle() for BC6H files)
    etc2 = tr.transcode_dds_tfmt_handle(h, TF.TF_ETC2_RGBA)   # re-encoded with the real-time encoders
```

Sources: BC1-BC5, BC7, BC6H (unsigned) and uncompressed RGB(A), luminance and alpha layouts, DX9 and DX10 headers, with mipmaps,
cubemaps and arrays. BC1/BC3/BC4/BC5/BC7/BC6H files are copied to their own format; other targets (BC1-BC7, ETC1/ETC2, EAC, ASTC 4x4, PVRTC1, RGBA32, RGB565/BGR565, RGBA4444;
BC6H files: BC6H, ASTC HDR 4x4, half float) are decoded and re-encoded. `get_dds_supported_formats(h)` lists them.

## Real-time encoding

```python
blocks = tr.rt_encode(img, TF.TF_BC7_RGBA)   # numpy uint8 image (or Pillow) -> BC7 blocks, no KTX2 file
```

Targets: BC1, BC2, BC3, BC4, BC5, BC7, ETC1, ETC2 RGB/RGBA, ASTC 4x4, EAC R11/RG11.

## Documentation and license

- Source, the command line tool and the C/C++ library: https://github.com/BinomialLLC/basis_universal
- Documentation: https://github.com/BinomialLLC/basis_universal/wiki

Apache License 2.0. The license files (including the third-party licenses) are in the package's metadata.
