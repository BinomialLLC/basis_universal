#!/usr/bin/env python3
"""
rt_encode_image.py
Real-time encode an 8-bit image to a GPU 4x4 block format with basisu_py's Transcoder.rt_encode() (the Python version of
"basisu -rt_encode").

Usage:
    python3 rt_encode_image.py input.png --format bc7 [--hq] [--bc1-higher-quality] [--exact-opaque-alpha] [--no-full-etc2]
        [--swizzle rgba] [--comps 1-4] [--threads N] [--backend auto|native|wasm] [-o out.dds|out.ktx|out.astc|out.bin]

Formats: bc1 bc2 bc3 bc4 bc5 bc7 etc1 etc1x2 etc2_rgb etc2_rgba astc4x4 eac_r11 eac_rg11. Output: .dds (BC formats), .astc (astc4x4),
.ktx (KTX1, any format) or .bin (the raw blocks); the default is <input>_rt_<format>.dds/.astc/.ktx. etc1x2 ("two ETC1s",
rt_encode_etc1_rgb_a()) writes <out>_rgb.ktx and <out>_a.ktx.
--comps: the image's channels to encode, like the tool's -rt_comps: 1 = R (as gray), 2 = R + A, 3 = RGB, 4 = RGBA
(default: 4 if the image has alpha, else 3).
"""

# Python Dependencies (beyond basisu_py): numpy, pillow (and wasmtime for the WASM backend)

import argparse
import os
import sys
import time

import numpy as np
from PIL import Image

from basisu_py import Transcoder, RTEncodeFlags, TranscoderTextureFormat as TF

# Writers located in same directory as this script
from astc_writer import write_astc_file
from dds_writer import DDSWriter
from ktx_writer import write_ktx1_file, KTX_GL_FORMATS

FORMATS = {
    "bc1": TF.TF_BC1_RGB, "bc2": TF.TF_BC2_RGBA, "bc3": TF.TF_BC3_RGBA, "bc4": TF.TF_BC4_R, "bc5": TF.TF_BC5_RG, "bc7": TF.TF_BC7_RGBA,
    "etc1": TF.TF_ETC1_RGB, "etc1x2": TF.TF_ETC1_RGB, "etc2_rgb": TF.TF_ETC2_RGB, "etc2_rgba": TF.TF_ETC2_RGBA,
    "astc4x4": TF.TF_ASTC_LDR_4X4_RGBA, "eac_r11": TF.TF_ETC2_EAC_R11, "eac_rg11": TF.TF_ETC2_EAC_RG11,
}

# BC formats: (DXGI format, bits per pixel) for the DDS writer
DDS_FORMATS = {"bc1": (71, 4), "bc2": (74, 8), "bc3": (77, 8), "bc4": (80, 4), "bc5": (83, 8), "bc7": (98, 8)}

CHANNELS = {1: [0], 2: [0, 3], 3: [0, 1, 2], 4: [0, 1, 2, 3]}   # --comps -> the RGBA image's channels


def write_output(path, fmt, blocks, w, h):
    ext = os.path.splitext(path)[1].lower()
    if ext == ".dds":
        dxgi, bpp = DDS_FORMATS[fmt]
        if not DDSWriter().save_dds(path, width=w, height=h, blocks=blocks, pixel_format_bpp=bpp, dxgi_format=dxgi,
                                    force_dx10_header=(fmt == "bc7")):
            raise RuntimeError(f"failed writing {path}")
    elif ext == ".astc":
        write_astc_file(path, blocks, 4, 4, w, h)   # prints its own "Wrote" line
        return
    elif ext == ".ktx":
        write_ktx1_file(path, blocks, w, h, *KTX_GL_FORMATS["etc1" if fmt == "etc1x2" else fmt])
    else:
        with open(path, "wb") as f:
            f.write(blocks)
    print(f"Wrote {path} ({len(blocks)} bytes)")


def main():
    ap = argparse.ArgumentParser(description="Real-time encode an image to a GPU block format (basisu_py Transcoder.rt_encode()).")
    ap.add_argument("input")
    ap.add_argument("--format", required=True, choices=list(FORMATS))
    ap.add_argument("--hq", action="store_true", help="RTEncodeFlags.HIGH_QUALITY (BC1, BC7, ETC2, EAC)")
    ap.add_argument("--bc1-higher-quality", action="store_true", help="RTEncodeFlags.BC1_HIGHER_QUALITY (BC1, BC2, BC3; slower)")
    ap.add_argument("--exact-opaque-alpha", action="store_true", help="RTEncodeFlags.BC7_EXACT_OPAQUE_ALPHA (BC7)")
    ap.add_argument("--no-full-etc2", action="store_true", help="RTEncodeFlags.NO_FULL_ETC2_ENCODER (ETC2 color as plain ETC1)")
    ap.add_argument("--swizzle", default=None, help="4 characters of r/g/b/a or 0-3, applied after the 1-4 component expansion. With the default swizzle, 2-component (gray, alpha) input to BC5 and EAC RG11 stores gray and alpha. Any swizzle entry you set, even to its identity value, makes the swizzle explicit: unset entries then mean their own channel (0,1,2,3).")
    ap.add_argument("--comps", type=int, choices=[1, 2, 3, 4], default=None)
    ap.add_argument("--threads", type=int, default=0, help="job pool extra threads (native backend); checks threaded == serial output")
    ap.add_argument("--backend", choices=["auto", "native", "wasm"], default="auto")
    ap.add_argument("-o", "--output", default=None)
    args = ap.parse_args()

    fmt = args.format
    if args.output is None:
        base = os.path.splitext(os.path.basename(args.input))[0]
        ext = ".dds" if fmt in DDS_FORMATS else (".astc" if fmt == "astc4x4" else ".ktx")
        args.output = f"{base}_rt_{fmt}{ext}"
    out_ext = os.path.splitext(args.output)[1].lower()
    if (out_ext == ".dds" and fmt not in DDS_FORMATS) or (out_ext == ".astc" and fmt != "astc4x4"):
        print(f"Error: {out_ext} output isn't available for --format {fmt} (use .ktx or .bin)")
        return 1

    with Image.open(args.input) as im:
        has_alpha = ("A" in im.mode) or (im.mode == "P" and "transparency" in im.info)
        rgba = np.asarray(im.convert("RGBA"))
    comps = args.comps if args.comps else (4 if has_alpha else 3)
    src = rgba[..., CHANNELS[comps]] if comps > 1 else rgba[..., 0]   # an HxWxC view: rt_encode() takes any strides
    h, w = rgba.shape[:2]

    flags = ((RTEncodeFlags.HIGH_QUALITY if args.hq else 0) | (RTEncodeFlags.BC1_HIGHER_QUALITY if args.bc1_higher_quality else 0) |
             (RTEncodeFlags.BC7_EXACT_OPAQUE_ALPHA if args.exact_opaque_alpha else 0) |
             (RTEncodeFlags.NO_FULL_ETC2_ENCODER if args.no_full_etc2 else 0))

    tr = Transcoder(backend=args.backend)
    if not tr.rt_encode_is_format_supported(FORMATS[fmt]):
        print(f"Error: the {tr.backend_name} backend can't real-time encode {fmt} (it may predate rt_encode: rebuild the native module)")
        return 1

    def encode():
        if fmt == "etc1x2":
            return tr.rt_encode_etc1_rgb_a(src, flags=flags, swizzle=args.swizzle)
        return tr.rt_encode(src, FORMATS[fmt], flags=flags, swizzle=args.swizzle)

    # One warm-up encode, then the best of 3 (serial)
    out = encode()
    secs = 1e30
    for _ in range(3):
        t0 = time.perf_counter()
        encode()
        secs = min(secs, time.perf_counter() - t0)
    print(f"{args.input}: {w}x{h}, {comps} component(s), {fmt}, flags {flags:#x}, swizzle {args.swizzle or 'default'}, backend {tr.backend_name}: "
          f"{secs * 1000.0:.3f} ms, {w * h / secs / 1e6:.2f} Mpix/s (serial)")

    if args.threads > 0:
        if not tr.is_job_pool_supported():
            print(f"--threads: the {tr.backend_name} backend has no job pool, skipped")
        elif not tr.set_job_pool_threads(args.threads):
            print(f"--threads: set_job_pool_threads({args.threads}) failed")
        else:
            try:
                threaded = encode()
                secs = 1e30
                for _ in range(3):
                    t0 = time.perf_counter()
                    encode()
                    secs = min(secs, time.perf_counter() - t0)
            finally:
                tr.set_job_pool_threads(0)
            print(f"  {args.threads} extra threads: {secs * 1000.0:.3f} ms, {w * h / secs / 1e6:.2f} Mpix/s, "
                  f"output {'==' if threaded == out else '!='} serial")
            if threaded != out:
                return 1

    if fmt == "etc1x2":
        root, ext = os.path.splitext(args.output)
        write_output(f"{root}_rgb{ext}", fmt, out[0], w, h)
        write_output(f"{root}_a{ext}", fmt, out[1], w, h)
    else:
        write_output(args.output, fmt, out, w, h)
    return 0


if __name__ == "__main__":
    sys.exit(main())
