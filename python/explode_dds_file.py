#!/usr/bin/env python3
"""
explode_dds_file.py
Print a .DDS file's information (header, every level/layer/face, the targets it can be transcoded to) and decode every image with
basisu_py's Transcoder (Transcoder.open_dds() / decode_dds_rgba_handle() / decode_dds_rgba_hdr_handle()).

Usage:
    python3 explode_dds_file.py input.dds [--info-only] [--backend auto|native|wasm] [--outdir DIR]

Writes rgba_L<level>_Y<layer>_F<face>.png for LDR files; for HDR (BC6H) files rgba_L<level>_Y<layer>_F<face>.npy (HxWx4 float32) and a
preview .png (RGB clamped to 0-1, then sRGB encoded). The output folder defaults to the current folder.
"""

# Python Dependencies (beyond basisu_py): numpy, pillow (and wasmtime for the WASM backend)

import argparse
import os
import sys

import numpy as np
from PIL import Image

from basisu_py import Transcoder, DDSFormat
from basisu_py.transcoder import TranscoderBackend

BACKENDS = {"auto": TranscoderBackend.AUTO, "native": TranscoderBackend.NATIVE, "wasm": TranscoderBackend.WASM}


def srgb_preview(rgba32f):
    """HDR preview: RGB clamped to [0, 1], sRGB encoded, alpha 255."""
    rgb = np.clip(rgba32f[..., :3], 0.0, 1.0)
    rgb = np.where(rgb <= 0.0031308, rgb * 12.92, 1.055 * np.power(rgb, 1.0 / 2.4) - 0.055)
    out = np.empty(rgba32f.shape[:2] + (4,), np.uint8)
    out[..., :3] = np.round(rgb * 255.0).astype(np.uint8)
    out[..., 3] = 255
    return out


def main():
    ap = argparse.ArgumentParser(description="Print a .DDS file's information and decode every image (basisu_py).")
    ap.add_argument("input")
    ap.add_argument("--info-only", action="store_true", help="print the information only, decode nothing")
    ap.add_argument("--backend", choices=list(BACKENDS), default="auto")
    ap.add_argument("--outdir", default=".", help="output folder (created if missing)")
    args = ap.parse_args()

    with open(args.input, "rb") as f:
        data = f.read()

    tr = Transcoder(backend=BACKENDS[args.backend])
    print(f"Backend: {tr.backend_name}")
    if not tr.is_dds_supported():
        print("This backend's library predates DDS transcoding.", file=sys.stderr)
        return 1

    with tr.open_dds(data) as h:
        i = tr.get_dds_info(h)
        print(f"\nFile: {args.input} ({len(data)} bytes)")
        print(f"  Size:        {i.width}x{i.height}")
        print(f"  Levels:      {i.levels}")
        print(f"  Layers:      {i.layers}  (0 = not an array)")
        print(f"  Faces:       {i.faces}  (cubemap: {i.is_cubemap})")
        print(f"  DDS format:  {i.dds_format_name} ({i.dds_format})")
        print(f"  Stored as:   {tr.tfmt_name(i.tfmt)} ({i.tfmt})" + ("" if i.tfmt_is_passthrough else "  (a hint: converted, not copied)"))
        print(f"  Has alpha:   {i.has_alpha}  (format level)")
        print(f"  sRGB:        {i.is_srgb}  (a hint)")
        print(f"  HDR:         {i.is_hdr}")

        supported = tr.get_dds_supported_formats(h)
        print(f"\nSupported targets ({len(supported)}):")
        for t in supported:
            print(f"  {t:2d} {tr.tfmt_name(t)}" + ("  (passthrough)" if (t == i.tfmt and i.tfmt_is_passthrough) else ""))

        print("\nImages (level, layer, face):")
        print("  Level Layer Face   Width x Height   Blocks    " + ("RGBA_HALF bytes" if i.is_hdr else "RGBA32 bytes"))
        layers = max(i.layers, 1)
        for level in range(i.levels):
            for layer in range(layers):
                for face in range(i.faces):
                    li = tr.get_dds_level_info(h, level, layer, face)
                    size, _ = tr.get_dds_level_transcoded_size(h, 25 if i.is_hdr else 13, level, layer, face)
                    print(f"  {level:5d} {layer:5d} {face:4d}   {li.width:5d} x {li.height:<6d}   {(li.width + 3) // 4:3d}x{(li.height + 3) // 4:<4d}  {size}")

        if args.info_only:
            return 0

        os.makedirs(args.outdir, exist_ok=True)
        print()
        for level in range(i.levels):
            for layer in range(layers):
                for face in range(i.faces):
                    base = os.path.join(args.outdir, f"rgba_L{level}_Y{layer}_F{face}")
                    if i.is_hdr:
                        img = tr.decode_dds_rgba_hdr_handle(h, level, layer, face)
                        np.save(base + ".npy", img)
                        Image.fromarray(srgb_preview(img)).save(base + ".png")
                        print(f"  Wrote {base}.npy ({img.shape[1]}x{img.shape[0]} float32, max {float(img[..., :3].max()):.4g}) and {base}.png")
                    else:
                        img = tr.decode_dds_rgba_handle(h, level, layer, face)
                        Image.fromarray(img).save(base + ".png")
                        print(f"  Wrote {base}.png ({img.shape[1]}x{img.shape[0]})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
