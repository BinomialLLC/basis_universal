#!/usr/bin/env python3
"""
transcode_dds_file.py
Transcode one image of a .DDS file to a GPU format (or RGBA32) with basisu_py's Transcoder (Transcoder.transcode_dds_tfmt_handle()).

Usage:
    python3 transcode_dds_file.py input.dds --format bc7 [--level N] [--layer N] [--face N] [--hq] [--exact-opaque-alpha]
        [--no-full-etc2] [--transcode-channels C0 C1] [--backend auto|native|wasm] [-o out.dds|out.ktx|out.bin]

Formats: LDR files: bc1 bc3 bc4 bc5 bc7 etc1 etc2_rgb etc2_rgba eac_r11 eac_rg11 astc4x4 pvrtc1 rgba32; HDR (BC6H) files: bc6h
astc_hdr4x4. A BC1/BC3/BC4/BC5/BC7/BC6H file's own format is a copy (passthrough); the others are decoded and re-encoded with the
real-time encoders.
pvrtc1 (power of 2 sizes only) is RGBA for files with alpha, else RGB.
Output: .dds (BC1-BC7, BC6H), .ktx (KTX1: the BC, ETC, EAC and ASTC 4x4 formats) or .bin (the raw blocks or pixels, any format);
the default is <input>_<format>.dds, .ktx or .bin.
"""

# Python Dependencies (beyond basisu_py): numpy (and wasmtime for the WASM backend)

import argparse
import os
import sys

from basisu_py import Transcoder, TranscodeDecodeFlags, TranscoderTextureFormat as TF
from basisu_py.transcoder import TranscoderBackend

# Writers located in same directory as this script
from dds_writer import DDSWriter
from ktx_writer import write_ktx1_file, KTX_GL_FORMATS

BACKENDS = {"auto": TranscoderBackend.AUTO, "native": TranscoderBackend.NATIVE, "wasm": TranscoderBackend.WASM}

FORMATS = {
    "bc1": TF.TF_BC1_RGB, "bc3": TF.TF_BC3_RGBA, "bc4": TF.TF_BC4_R, "bc5": TF.TF_BC5_RG, "bc7": TF.TF_BC7_RGBA,
    "etc1": TF.TF_ETC1_RGB, "etc2_rgb": TF.TF_ETC2_RGB, "etc2_rgba": TF.TF_ETC2_RGBA, "eac_r11": TF.TF_ETC2_EAC_R11,
    "eac_rg11": TF.TF_ETC2_EAC_RG11, "astc4x4": TF.TF_ASTC_LDR_4X4_RGBA, "pvrtc1": None, "rgba32": TF.TF_RGBA32,
    "bc6h": TF.TF_BC6H, "astc_hdr4x4": TF.TF_ASTC_HDR_4X4_RGBA,
}

# DDS output: (DXGI format, bits per pixel); BC6H/BC7 get a DX10 header
DDS_FORMATS = {"bc1": (71, 4), "bc3": (77, 8), "bc4": (80, 4), "bc5": (83, 8), "bc7": (98, 8), "bc6h": (95, 8)}


def main():
    ap = argparse.ArgumentParser(description="Transcode one image of a .DDS file (basisu_py).")
    ap.add_argument("input")
    ap.add_argument("--format", required=True, choices=list(FORMATS))
    ap.add_argument("--level", type=int, default=0)
    ap.add_argument("--layer", type=int, default=0)
    ap.add_argument("--face", type=int, default=0)
    ap.add_argument("--hq", action="store_true", help="TranscodeDecodeFlags.HIGH_QUALITY (LDR re-encodes)")
    ap.add_argument("--exact-opaque-alpha", action="store_true", help="TranscodeDecodeFlags.BC7_EXACT_OPAQUE_ALPHA (BC7 re-encodes)")
    ap.add_argument("--no-full-etc2", action="store_true", help="TranscodeDecodeFlags.NO_FULL_ETC2_ENCODER (ETC2 re-encodes as ETC1)")
    ap.add_argument("--transcode-channels", nargs=2, type=int, default=(-1, -1), metavar=("C0", "C1"),
                    help="Source channels (0-3 = R,G,B,A) for BC4/EAC R11 (channel0) and BC5/EAC RG11 (both). -1 = auto (the default): BC4/R11 R; BC5/RG11 R,G. Same-format copies (BC4 to BC4, BC5 to BC5) are not re-encoded and ignore them.")
    ap.add_argument("--backend", choices=list(BACKENDS), default="auto")
    ap.add_argument("-o", "--output", help="output file (.dds, .ktx or .bin)")
    args = ap.parse_args()
    if any(c < -1 or c > 3 for c in args.transcode_channels):
        ap.error(f"--transcode-channels: expected two integers in [-1,3], got {args.transcode_channels[0]} {args.transcode_channels[1]}")

    with open(args.input, "rb") as f:
        data = f.read()

    tr = Transcoder(backend=BACKENDS[args.backend])
    if not tr.is_dds_supported():
        print(f"The {tr.backend_name} backend's library predates DDS transcoding.", file=sys.stderr)
        return 1

    flags = ((TranscodeDecodeFlags.HIGH_QUALITY if args.hq else 0) |
             (TranscodeDecodeFlags.BC7_EXACT_OPAQUE_ALPHA if args.exact_opaque_alpha else 0) |
             (TranscodeDecodeFlags.NO_FULL_ETC2_ENCODER if args.no_full_etc2 else 0))

    with tr.open_dds(data) as h:
        info = tr.get_dds_info(h)
        tfmt = FORMATS[args.format]
        if tfmt is None:   # pvrtc1
            tfmt = TF.TF_PVRTC1_4_RGBA if info.has_alpha else TF.TF_PVRTC1_4_RGB
        if not tr.is_dds_format_supported(h, tfmt):
            names = ", ".join(n for n, t in FORMATS.items() if t is not None and tr.is_dds_format_supported(h, t))
            print(f"{args.input} ({info.dds_format_name}, {info.width}x{info.height}) can't be transcoded to {args.format} "
                  f"(supported here: {names or 'none'})", file=sys.stderr)
            return 1
        li = tr.get_dds_level_info(h, args.level, args.layer, args.face)
        out = tr.transcode_dds_tfmt_handle(h, tfmt, args.level, args.layer, args.face, decode_flags=flags,
                                         channel0=args.transcode_channels[0], channel1=args.transcode_channels[1])

    passthrough = (tfmt == info.tfmt) and info.tfmt_is_passthrough
    print(f"{args.input}: {info.dds_format_name} {info.width}x{info.height}, level {args.level} layer {args.layer} face {args.face} "
          f"({li.width}x{li.height}) -> {tr.tfmt_name(tfmt)}{' (passthrough)' if passthrough else ''}: {len(out)} bytes")

    if args.output:
        path = args.output
    else:
        ext = ".dds" if args.format in DDS_FORMATS else (".ktx" if args.format in KTX_GL_FORMATS else ".bin")
        path = f"{os.path.splitext(args.input)[0]}_{args.format}{ext}"

    ext = os.path.splitext(path)[1].lower()
    if ext == ".dds":
        if args.format not in DDS_FORMATS:
            print(f".dds output supports {', '.join(DDS_FORMATS)} only: use .ktx or .bin", file=sys.stderr)
            return 1
        dxgi, bpp = DDS_FORMATS[args.format]
        if not DDSWriter().save_dds(path, width=li.width, height=li.height, blocks=out, pixel_format_bpp=bpp, dxgi_format=dxgi,
                                    srgb=info.is_srgb, force_dx10_header=args.format in ("bc7", "bc6h")):
            print(f"Failed writing {path}", file=sys.stderr)
            return 1
    elif ext == ".ktx":
        if args.format not in KTX_GL_FORMATS:
            print(f".ktx output supports {', '.join(KTX_GL_FORMATS)} only: use .bin", file=sys.stderr)
            return 1
        write_ktx1_file(path, out, li.width, li.height, *KTX_GL_FORMATS[args.format])
    else:
        with open(path, "wb") as f:
            f.write(out)
    print(f"Wrote {path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
