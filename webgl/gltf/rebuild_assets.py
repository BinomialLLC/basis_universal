#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Binomial LLC. All Rights Reserved.
"""
Rebuilds the Basis Universal v3.0 glTF 2.0 showcase assets in webgl/gltf/assets/
using the exact tuned per-texture encoding settings:

  - 9 KTX2 models  (*_v3.glb)   via `basisu` (KHR_texture_basisu, full native resolution,
                                zero UASTC_LDR_4x4, zero DeblockFilterID)
  - 9 Image models (*_jpeg.glb) via MozJPEG `cjpeg` (-tune-psnr -notrellis -notrellis-dc),
                                and Lossless & Near-Lossless WebP `cwebp` (EXT_texture_webp)
  - Optional: 2 HDR IBL environment maps (*.ktx2) via `basisu` from Poly Haven 1K EXRs

Usage examples:
  python3 rebuild_assets.py --dry-run
  python3 rebuild_assets.py --models avocado,toycar --mode both
  python3 rebuild_assets.py --mode ktx2 --basisu ../../bin/basisu
  python3 rebuild_assets.py --mode both --hdr

Requirements:
  - Python 3.8+ with Pillow (`pip install pillow`)
  - `basisu` CLI binary (from this repository's build)
  - MozJPEG `cjpeg` (with `-tune-psnr -notrellis -notrellis-dc -rgb`) for `--mode image|both`
  - libwebp `cwebp` (for ToyCar Lossless & Near-Lossless WebP maps) for `--mode image|both`
"""

import argparse
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import urllib.request
from pathlib import Path

from PIL import Image


SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent.parent
DEFAULT_OUT_DIR = SCRIPT_DIR / "assets"
DEFAULT_CACHE_DIR = Path.home() / ".cache" / "basisu_gltf_showcase_src"

KHRONOS_BASE = "https://raw.githubusercontent.com/KhronosGroup/glTF-Sample-Assets/main/Models"

# ---------------------------------------------------------------------------
# Exact tuned encoding recipes for all 9 showcase models (native resolution, all CC0-1.0)
# ---------------------------------------------------------------------------
# Note on `basisu` flag ordering:
#   `-normal_map` disables sRGB/channel-weights/sharpen/deblocking and ETC1S RDO;
#   placing explicit `-lrdo <N>` after `-normal_map` keeps intent explicit.
#
# Note on MozJPEG `-sample H0xV0,H1xV1,H2xV2`:
#   Larger factors mean higher resolution:
#     - YCbCr 4:2:0 = 2x2,1x1,1x1
#     - YCbCr 4:2:2 = 2x1,1x1,1x1
#     - YCbCr 4:4:4 = 1x1,1x1,1x1
#     - RGB   4:4:4 = -rgb -sample 1x1,1x1,1x1
#     - RGB   B-2x2 = -rgb -sample 2x2,2x2,1x1  (keeps R/G full-res, subsamples only B/Z)
#   Always pass `-tune-psnr -notrellis -notrellis-dc -optimize` on 3D PBR textures.

MODELS = {
    "boombox": {
        "source_glb": "BoomBox.glb",
        "source_url": f"{KHRONOS_BASE}/BoomBox/glTF-Binary/BoomBox.glb",
        "textures": [
            {
                "idx": 0, "role": "albedo", "ktx2_name": "BoomBox_baseColor.ktx2",
                "basisu": ["-ktx2", "-xuastc_ldr_8x8", "-xuastc_arith", "-quality", "80", "-effort", "6", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "ycc420", "quality": 80},
            },
            {
                "idx": 1, "role": "orm", "ktx2_name": "BoomBox_metallicRoughness.ktx2",
                "basisu": ["-ktx2", "-xubc7", "-quality", "80", "-effort", "6", "-linear", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_444", "quality": 90},
            },
            {
                "idx": 2, "role": "normal", "ktx2_name": "BoomBox_normal.ktx2",
                "basisu": ["-ktx2", "-xubc7", "-quality", "100", "-lrdo", "0", "-effort", "6", "-normal_map", "-mip_renorm", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_444", "quality": 92},
            },
            {
                "idx": 3, "role": "emissive", "ktx2_name": "BoomBox_emissive.ktx2",
                "basisu": ["-ktx2", "-q", "255", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "ycc420", "quality": 80},
            },
        ],
    },
    "avocado": {
        "source_glb": "Avocado.glb",
        "source_url": f"{KHRONOS_BASE}/Avocado/glTF-Binary/Avocado.glb",
        "textures": [
            {
                "idx": 0, "role": "albedo", "ktx2_name": "Avocado_baseColor.ktx2",
                "basisu": ["-ktx2", "-xuastc_ldr_8x8", "-xuastc_arith", "-quality", "70", "-lrdo", "30", "-effort", "6", "-xuastc_no_deblocking", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "ycc420", "quality": 80},
            },
            {
                "idx": 1, "role": "orm", "ktx2_name": "Avocado_metallicRoughness.ktx2",
                "basisu": ["-ktx2", "-q", "255", "-linear", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_444", "quality": 80},
            },
            {
                "idx": 2, "role": "normal", "ktx2_name": "Avocado_normal.ktx2",
                "basisu": ["-ktx2", "-xubc7", "-quality", "65", "-normal_map", "-lrdo", "30", "-effort", "8", "-mip_renorm", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_B2x2", "quality": 88},
            },
        ],
    },
    "lantern": {
        "source_glb": "Lantern.glb",
        "source_url": f"{KHRONOS_BASE}/Lantern/glTF-Binary/Lantern.glb",
        "textures": [
            {
                "idx": 0, "role": "albedo",
                "basisu": ["-ktx2", "-xuastc_ldr_8x8", "-xuastc_arith", "-quality", "80", "-effort", "6", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "ycc422", "quality": 80},
            },
            {
                "idx": 1, "role": "orm",
                "basisu": ["-ktx2", "-xuastc_ldr_6x6", "-xuastc_arith", "-quality", "80", "-effort", "6", "-linear", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_444", "quality": 80},
            },
            {
                "idx": 2, "role": "normal",
                "basisu": ["-ktx2", "-xubc7", "-quality", "100", "-lrdo", "0", "-effort", "6", "-normal_map", "-mip_renorm", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_444", "quality": 88},
            },
            {
                "idx": 3, "role": "emissive",
                "basisu": ["-ktx2", "-q", "255", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "ycc420", "quality": 80},
            },
        ],
    },
    "barramundifish": {
        "source_glb": "BarramundiFish.glb",
        "source_url": f"{KHRONOS_BASE}/BarramundiFish/glTF-Binary/BarramundiFish.glb",
        "textures": [
            {
                "idx": 0, "role": "albedo",
                "basisu": ["-ktx2", "-xuastc_ldr_6x6", "-xuastc_arith", "-quality", "80", "-effort", "6", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "ycc420", "quality": 80},
            },
            {
                "idx": 1, "role": "orm",
                "basisu": ["-ktx2", "-xuastc_ldr_6x6", "-xuastc_arith", "-quality", "80", "-effort", "6", "-linear", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_444", "quality": 80},
            },
            {
                "idx": 2, "role": "normal",
                "basisu": ["-ktx2", "-xubc7", "-quality", "100", "-lrdo", "0", "-effort", "6", "-normal_map", "-mip_renorm", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_444", "quality": 88},
            },
        ],
    },
    "corset": {
        "source_glb": "Corset.glb",
        "source_url": f"{KHRONOS_BASE}/Corset/glTF-Binary/Corset.glb",
        "textures": [
            {
                "idx": 0, "role": "albedo",
                "basisu": ["-ktx2", "-xubc7", "-quality", "80", "-effort", "6", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "ycc422", "quality": 86},
            },
            {
                "idx": 1, "role": "orm",
                "basisu": ["-ktx2", "-xuastc_ldr_6x6", "-xuastc_arith", "-quality", "80", "-effort", "6", "-linear", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_444", "quality": 80},
            },
            {
                "idx": 2, "role": "normal",
                "basisu": ["-ktx2", "-xubc7", "-quality", "100", "-lrdo", "0", "-effort", "6", "-normal_map", "-mip_renorm", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_444", "quality": 88},
            },
        ],
    },
    "waterbottle": {
        "source_glb": "WaterBottle.glb",
        "source_url": f"{KHRONOS_BASE}/WaterBottle/glTF-Binary/WaterBottle.glb",
        "textures": [
            {
                "idx": 0, "role": "albedo", "ktx2_name": "WaterBottle_baseColor.ktx2",
                "basisu": ["-ktx2", "-xuastc_ldr_8x8", "-xuastc_arith", "-quality", "80", "-effort", "6", "-xuastc_no_deblocking", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "ycc422", "quality": 80},
            },
            {
                "idx": 1, "role": "orm", "ktx2_name": "WaterBottle_metallicRoughness.ktx2",
                "basisu": ["-ktx2", "-xuastc_ldr_6x6", "-xuastc_arith", "-quality", "80", "-effort", "6", "-linear", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_444", "quality": 86},
            },
            {
                "idx": 2, "role": "normal", "ktx2_name": "WaterBottle_normal.ktx2",
                "basisu": ["-ktx2", "-xubc7", "-quality", "100", "-lrdo", "0", "-effort", "6", "-normal_map", "-mip_renorm", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_B2x2", "quality": 88},
            },
            {
                "idx": 3, "role": "emissive", "ktx2_name": "WaterBottle_emissive.ktx2",
                "basisu": ["-ktx2", "-q", "255", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "ycc420", "quality": 80},
            },
        ],
    },
    "toycar": {
        "source_glb": "ToyCar.glb",
        "source_url": f"{KHRONOS_BASE}/ToyCar/glTF-Binary/ToyCar.glb",
        "textures": [
            {
                "idx": 0, "role": "normal",  # Car body normal (1024x1024)
                "basisu": ["-ktx2", "-xuastc_ldr_4x4", "-xuastc_arith", "-quality", "100", "-effort", "8", "-normal_map", "-mip_renorm", "-mipmap"],
                "image": {"kind": "webp_lossless", "z": 9},
            },
            {
                "idx": 1, "role": "emissive",  # Car body emissive (1024x1024)
                "basisu": ["-ktx2", "-xuastc_ldr_4x4", "-xuastc_arith", "-quality", "80", "-effort", "8", "-xuastc_no_deblocking", "-mipmap"],
                "image": {"kind": "webp_lossless", "z": 9},
            },
            {
                "idx": 2, "role": "albedo",  # Car body flames/checkerboards (1024x1024)
                "basisu": ["-ktx2", "-xubc7", "-xubc7_bc7e_scalar", "-xubc7_bc7e_scalar_level", "4", "-quality", "80", "-effort", "8", "-mipmap"],
                "image": {"kind": "webp_lossless", "z": 9},
            },
            {
                "idx": 3, "role": "orm",  # Car body ORM (1024x1024)
                "basisu": ["-ktx2", "-xuastc_ldr_4x4", "-xuastc_arith", "-quality", "80", "-effort", "8", "-linear", "-xuastc_no_deblocking", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_444", "quality": 80},
            },
            {
                "idx": 4, "role": "normal",  # Velvet fabric normal (512x512)
                "basisu": ["-ktx2", "-xubc7", "-quality", "100", "-normal_map", "-lrdo", "0", "-effort", "8", "-mip_renorm", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_B2x2", "quality": 88},
            },
            {
                "idx": 5, "role": "gray",  # Velvet fabric AO (1024x1024)
                "basisu": ["-ktx2", "-q", "255", "-effort", "8", "-linear", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "gray", "quality": 85},
            },
            {
                "idx": 6, "role": "albedo",  # Velvet fabric albedo (512x512)
                "basisu": ["-ktx2", "-xuastc_ldr_6x6", "-xuastc_arith", "-quality", "80", "-effort", "8", "-mipmap"],
                "image": {"kind": "webp_near_lossless", "near_lossless": 40, "z": 9},
            },
            {
                "idx": 7, "role": "clearcoat",  # Car body clearcoat (1024x1024)
                "basisu": ["-ktx2", "-xubc7", "-xubc7_bc7e_scalar", "-xubc7_bc7e_scalar_level", "4", "-quality", "100", "-effort", "8", "-linear", "-mipmap"],
                "image": {"kind": "webp_lossless", "z": 9},
            },
        ],
    },
    "scifihelmet": {
        "source_kind": "gltf",
        "source_dir": "SciFiHelmet",
        "source_gltf": "SciFiHelmet.gltf",
        "source_base_url": f"{KHRONOS_BASE}/SciFiHelmet/glTF",
        "textures": [
            {
                "idx": 0, "role": "albedo", "ktx2_name": "SciFiHelmet_BaseColor.ktx2",
                "basisu": ["-ktx2", "-xuastc_ldr_8x8", "-xuastc_arith", "-quality", "80", "-lrdo", "25", "-effort", "8", "-xuastc_no_deblocking", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "ycc422", "quality": 82},
            },
            {
                "idx": 1, "role": "orm", "ktx2_name": "SciFiHelmet_MetallicRoughness.ktx2",
                "basisu": ["-ktx2", "-xuastc_ldr_8x8", "-xuastc_arith", "-quality", "80", "-lrdo", "25", "-effort", "8", "-linear", "-xuastc_no_deblocking", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_444", "quality": 82},
            },
            {
                "idx": 2, "role": "normal", "ktx2_name": "SciFiHelmet_Normal.ktx2",
                "basisu": ["-ktx2", "-xuastc_ldr_8x8", "-xuastc_arith", "-effort", "9", "-quality", "90", "-lrdo", "25", "-linear", "-mip_renorm", "-xuastc_no_deblocking", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_444", "quality": 88},
            },
            {
                "idx": 3, "role": "ao", "ktx2_name": "SciFiHelmet_AmbientOcclusion.ktx2",
                "basisu": ["-ktx2", "-xuastc_ldr_10x10", "-xuastc_arith", "-quality", "85", "-lrdo", "25", "-effort", "8", "-linear", "-xuastc_no_deblocking", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "gray", "quality": 85},
            },
        ],
    },
    "flighthelmet": {
        "source_kind": "gltf",
        "source_dir": "FlightHelmet",
        "source_gltf": "FlightHelmet.gltf",
        "source_base_url": f"{KHRONOS_BASE}/FlightHelmet/glTF",
        "textures": [
            # RubberWoodMat (2048x2048)
            {
                "idx": 0, "role": "normal", "ktx2_name": "FlightHelmet_RubberWood_Normal.ktx2",
                "basisu": ["-ktx2", "-xuastc_ldr_8x8", "-xuastc_arith", "-effort", "8", "-quality", "85", "-lrdo", "25", "-linear", "-mip_renorm", "-xuastc_no_deblocking", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_B2x2", "quality": 86},
            },
            {
                "idx": 1, "role": "orm", "ktx2_name": "FlightHelmet_RubberWood_ORM.ktx2",
                "basisu": ["-ktx2", "-xuastc_ldr_8x8", "-xuastc_arith", "-quality", "80", "-lrdo", "25", "-effort", "8", "-linear", "-xuastc_no_deblocking", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_444", "quality": 80},
            },
            {
                "idx": 2, "role": "albedo", "ktx2_name": "FlightHelmet_RubberWood_BaseColor.ktx2",
                "basisu": ["-ktx2", "-xuastc_ldr_8x8", "-xuastc_arith", "-quality", "80", "-lrdo", "25", "-effort", "8", "-xuastc_no_deblocking", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "ycc420", "quality": 80},
            },
            # GlassPlasticMat (2048x2048)
            {
                "idx": 3, "role": "normal", "ktx2_name": "FlightHelmet_GlassPlastic_Normal.ktx2",
                "basisu": ["-ktx2", "-xuastc_ldr_8x8", "-xuastc_arith", "-effort", "8", "-quality", "85", "-lrdo", "25", "-linear", "-mip_renorm", "-xuastc_no_deblocking", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_444", "quality": 86},
            },
            {
                "idx": 4, "role": "orm", "ktx2_name": "FlightHelmet_GlassPlastic_ORM.ktx2",
                "basisu": ["-ktx2", "-xuastc_ldr_8x8", "-xuastc_arith", "-quality", "80", "-lrdo", "25", "-effort", "8", "-linear", "-xuastc_no_deblocking", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_444", "quality": 80},
            },
            {
                "idx": 5, "role": "albedo", "ktx2_name": "FlightHelmet_GlassPlastic_BaseColor.ktx2",
                "basisu": ["-ktx2", "-xuastc_ldr_8x8", "-xuastc_arith", "-quality", "80", "-lrdo", "25", "-effort", "8", "-xuastc_no_deblocking", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "ycc420", "quality": 80},
            },
            # MetalPartsMat (2048x2048)
            {
                "idx": 6, "role": "normal", "ktx2_name": "FlightHelmet_MetalParts_Normal.ktx2",
                "basisu": ["-ktx2", "-xuastc_ldr_8x8", "-xuastc_arith", "-effort", "8", "-quality", "85", "-lrdo", "25", "-linear", "-mip_renorm", "-xuastc_no_deblocking", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_444", "quality": 86},
            },
            {
                "idx": 7, "role": "orm", "ktx2_name": "FlightHelmet_MetalParts_ORM.ktx2",
                "basisu": ["-ktx2", "-xuastc_ldr_8x8", "-xuastc_arith", "-quality", "80", "-lrdo", "25", "-effort", "8", "-linear", "-xuastc_no_deblocking", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_444", "quality": 80},
            },
            {
                "idx": 8, "role": "albedo", "ktx2_name": "FlightHelmet_MetalParts_BaseColor.ktx2",
                "basisu": ["-ktx2", "-xuastc_ldr_8x8", "-xuastc_arith", "-quality", "80", "-lrdo", "25", "-effort", "8", "-xuastc_no_deblocking", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "ycc420", "quality": 80},
            },
            # LeatherPartsMat (2048x2048)
            {
                "idx": 9, "role": "normal", "ktx2_name": "FlightHelmet_LeatherParts_Normal.ktx2",
                "basisu": ["-ktx2", "-xuastc_ldr_8x8", "-xuastc_arith", "-effort", "8", "-quality", "85", "-lrdo", "25", "-linear", "-mip_renorm", "-xuastc_no_deblocking", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_B2x2", "quality": 86},
            },
            {
                "idx": 10, "role": "orm", "ktx2_name": "FlightHelmet_LeatherParts_ORM.ktx2",
                "basisu": ["-ktx2", "-xuastc_ldr_8x8", "-xuastc_arith", "-quality", "80", "-lrdo", "25", "-effort", "8", "-linear", "-xuastc_no_deblocking", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_444", "quality": 80},
            },
            {
                "idx": 11, "role": "albedo", "ktx2_name": "FlightHelmet_LeatherParts_BaseColor.ktx2",
                "basisu": ["-ktx2", "-xuastc_ldr_8x8", "-xuastc_arith", "-quality", "80", "-lrdo", "25", "-effort", "8", "-xuastc_no_deblocking", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "ycc420", "quality": 80},
            },
            # LensesMat (1024x1024, KHR_materials_transmission)
            {
                "idx": 12, "role": "normal", "ktx2_name": "FlightHelmet_Lenses_Normal.ktx2",
                "basisu": ["-ktx2", "-xuastc_ldr_8x8", "-xuastc_arith", "-effort", "8", "-quality", "85", "-lrdo", "25", "-linear", "-mip_renorm", "-xuastc_no_deblocking", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_444", "quality": 88},
            },
            {
                "idx": 13, "role": "orm", "ktx2_name": "FlightHelmet_Lenses_ORM.ktx2",
                "basisu": ["-ktx2", "-xuastc_ldr_8x8", "-xuastc_arith", "-quality", "80", "-lrdo", "25", "-effort", "8", "-linear", "-xuastc_no_deblocking", "-mipmap"],
                "image": {"kind": "jpeg", "profile": "rgb_444", "quality": 80},
            },
            {
                "idx": 14, "role": "albedo", "ktx2_name": "FlightHelmet_Lenses_BaseColor.ktx2",
                "basisu": ["-ktx2", "-xuastc_ldr_8x8", "-xuastc_arith", "-quality", "80", "-lrdo", "25", "-effort", "8", "-xuastc_no_deblocking", "-mipmap"],
                "image": {"kind": "webp_lossless", "z": 9},
            },
        ],
    },
}

HDR_ENVS = [
    {
        "out_name": "studio_small_09_hdr.ktx2",
        "source_exr": "studio_small_09_1k.exr",
        "source_url": "https://dl.polyhaven.org/file/ph-assets/HDRIs/exr/1k/studio_small_09_1k.exr",
        "basisu": ["-ktx2", "-uastc_hdr_4x4", "-mipmap"],
    },
    {
        "out_name": "royal_esplanade_hdr_6x6i.ktx2",
        "source_exr": "royal_esplanade_1k.exr",
        "source_url": "https://dl.polyhaven.org/file/ph-assets/HDRIs/exr/1k/royal_esplanade_1k.exr",
        "basisu": ["-ktx2", "-uastc_hdr_6x6i", "-quality", "100", "-mipmap"],
    },
]

CJPEG_BASE_ARGS = ["-tune-psnr", "-notrellis", "-notrellis-dc", "-optimize"]

CJPEG_PROFILES = {
    "ycc420":   ["-sample", "2x2,1x1,1x1"],
    "ycc422":   ["-sample", "2x1,1x1,1x1"],
    "ycc444":   ["-sample", "1x1,1x1,1x1"],
    "rgb_444":  ["-rgb", "-sample", "1x1,1x1,1x1"],
    "rgb_B2x2": ["-rgb", "-sample", "2x2,2x2,1x1"],
    "gray":     ["-grayscale"],
}


def find_tool(explicit, candidates):
    if explicit:
        return explicit
    for c in candidates:
        p = Path(c)
        if p.is_file():
            return str(p)
        found = shutil.which(c)
        if found:
            return found
    return None


def download_cached(url, dest_path, dry_run=False):
    if dest_path.is_file() and dest_path.stat().st_size > 0:
        return
    if dry_run:
        print(f"  [dry-run] download {url} -> {dest_path}")
        return
    dest_path.parent.mkdir(parents=True, exist_ok=True)
    print(f"  Downloading {url} -> {dest_path} ...", flush=True)
    tmp = dest_path.with_suffix(dest_path.suffix + ".part")
    urllib.request.urlretrieve(url, tmp)
    os.replace(tmp, dest_path)


def load_gltf_as_glb_parts(gltf_dir, gltf_name, base_url, dry_run=False):
    """Downloads a multi-file .gltf + .bin + external images into gltf_dir and converts to (j, bin_data) with embedded image bufferViews."""
    gltf_path = gltf_dir / gltf_name
    download_cached(f"{base_url}/{gltf_name}", gltf_path, dry_run=dry_run)
    if dry_run:
        return None, None
    j = json.loads(gltf_path.read_text("utf-8"))
    if len(j.get("buffers", [])) != 1:
        raise RuntimeError(f"{gltf_path}: expected 1 buffer, found {len(j.get('buffers', []))}")
    buf_def = j["buffers"][0]
    bin_path = gltf_dir / buf_def["uri"]
    download_cached(f"{base_url}/{buf_def['uri']}", bin_path, dry_run=False)
    new_bin = bytearray(bin_path.read_bytes())
    buf_def.pop("uri", None)

    bvs = j.setdefault("bufferViews", [])
    for im in j.get("images", []):
        uri = im.pop("uri")
        im_path = gltf_dir / uri
        download_cached(f"{base_url}/{uri}", im_path, dry_run=False)
        raw = im_path.read_bytes()
        while len(new_bin) % 4 != 0:
            new_bin.append(0)
        bv_idx = len(bvs)
        bvs.append({"buffer": 0, "byteOffset": len(new_bin), "byteLength": len(raw)})
        new_bin.extend(raw)
        im["bufferView"] = bv_idx
        if not im.get("mimeType"):
            low = uri.lower()
            im["mimeType"] = "image/jpeg" if low.endswith((".jpg", ".jpeg")) else ("image/webp" if low.endswith(".webp") else "image/png")
    while len(new_bin) % 4 != 0:
        new_bin.append(0)
    buf_def["byteLength"] = len(new_bin)
    return j, bytes(new_bin)


def parse_glb(glb_path):
    buf = glb_path.read_bytes()
    magic, version, _ = struct.unpack_from("<III", buf, 0)
    if magic != 0x46546C67 or version != 2:
        raise RuntimeError(f"Not a valid glTF 2.0 GLB: {glb_path}")
    jlen, jtype = struct.unpack_from("<II", buf, 12)
    if jtype != 0x4E4F534A:
        raise RuntimeError(f"Missing JSON chunk in {glb_path}")
    j = json.loads(buf[20:20 + jlen].decode("utf-8"))
    boff = 20 + jlen
    blen, btype = struct.unpack_from("<II", buf, boff)
    if btype != 0x004E4942:
        raise RuntimeError(f"Missing BIN chunk in {glb_path}")
    bin_data = buf[boff + 8:boff + 8 + blen]
    return j, bin_data


def pack_glb(j, old_bin, replacements, out_path, mode):
    """
    Rebuilds a GLB replacing image bufferViews with encoded bytes.
    replacements: dict[img_idx -> dict(data, mime_type, name)]
    mode: "ktx2" (sets KHR_texture_basisu) or "image" (sets EXT_texture_webp for image/webp)
    """
    j = json.loads(json.dumps(j))
    img_bvs = {im["bufferView"]: idx for idx, im in enumerate(j["images"])}
    if len(img_bvs) != len(j["images"]):
        raise RuntimeError("Source GLB shares a bufferView across multiple images.")

    new_bin = bytearray()
    for bv_idx, bv in enumerate(j["bufferViews"]):
        while len(new_bin) % 4 != 0:
            new_bin.append(0)
        new_off = len(new_bin)
        if bv_idx in img_bvs and img_bvs[bv_idx] in replacements:
            im_idx = img_bvs[bv_idx]
            rep = replacements[im_idx]
            raw = rep["data"]
            j["images"][im_idx]["mimeType"] = rep["mime_type"]
            if rep.get("name"):
                j["images"][im_idx]["name"] = rep["name"]
            else:
                j["images"][im_idx].pop("name", None)
        else:
            old_off = bv.get("byteOffset", 0)
            raw = old_bin[old_off:old_off + bv["byteLength"]]
        bv["byteOffset"] = new_off
        bv["byteLength"] = len(raw)
        new_bin.extend(raw)

    while len(new_bin) % 4 != 0:
        new_bin.append(0)
    j["buffers"][0]["byteLength"] = len(new_bin)

    ext_used = list(j.get("extensionsUsed", []))
    ext_req = list(j.get("extensionsRequired", []))

    if mode == "ktx2":
        for t in j.get("textures", []):
            src = t.get("source")
            if src is not None:
                t.pop("source", None)
                t.setdefault("extensions", {})["KHR_texture_basisu"] = {"source": src}
        if "KHR_texture_basisu" not in ext_used:
            ext_used.append("KHR_texture_basisu")
        if "KHR_texture_basisu" not in ext_req:
            ext_req.append("KHR_texture_basisu")
    elif mode == "image":
        has_webp = False
        for t in j.get("textures", []):
            src = t.get("source")
            if src is not None and src in replacements and replacements[src]["mime_type"] == "image/webp":
                t.pop("source", None)
                t.setdefault("extensions", {})["EXT_texture_webp"] = {"source": src}
                has_webp = True
        if has_webp:
            if "EXT_texture_webp" not in ext_used:
                ext_used.append("EXT_texture_webp")
            if "EXT_texture_webp" not in ext_req:
                ext_req.append("EXT_texture_webp")

    if ext_used:
        j["extensionsUsed"] = ext_used
    if ext_req:
        j["extensionsRequired"] = ext_req

    json_bytes = json.dumps(j, separators=(",", ":")).encode("utf-8")
    while len(json_bytes) % 4 != 0:
        json_bytes += b" "

    total_len = 12 + 8 + len(json_bytes) + 8 + len(new_bin)
    out = bytearray()
    out.extend(struct.pack("<III", 0x46546C67, 2, total_len))
    out.extend(struct.pack("<II", len(json_bytes), 0x4E4F534A))
    out.extend(json_bytes)
    out.extend(struct.pack("<II", len(new_bin), 0x004E4942))
    out.extend(new_bin)

    out_path.parent.mkdir(parents=True, exist_ok=True)
    tmp_path = out_path.with_suffix(out_path.suffix + ".tmp")
    tmp_path.write_bytes(out)
    os.replace(tmp_path, out_path)
    return len(out)


def run_cmd(cmd, dry_run=False):
    if dry_run:
        print("  [dry-run]", " ".join(str(x) for x in cmd))
        return
    res = subprocess.run(cmd, stdin=subprocess.DEVNULL, capture_output=True, text=True)
    if res.returncode != 0:
        print("COMMAND FAILED:", " ".join(str(x) for x in cmd), file=sys.stderr)
        if res.stdout:
            print(res.stdout[-1500:], file=sys.stderr)
        if res.stderr:
            print(res.stderr[-1500:], file=sys.stderr)
        raise SystemExit(res.returncode)


def extract_source_images(j, bin_data, work_dir, model_name):
    """Extracts each embedded GLB image at native resolution to PNG (+ PPM/PGM for cjpeg)."""
    paths = {}
    for idx, im in enumerate(j["images"]):
        bv = j["bufferViews"][im["bufferView"]]
        off = bv.get("byteOffset", 0)
        raw = bin_data[off:off + bv["byteLength"]]
        mime = (im.get("mimeType") or "").strip().lower()
        src_ext = ".jpg" if mime == "image/jpeg" else (".webp" if mime == "image/webp" else ".png")
        orig_path = work_dir / f"{model_name}_img{idx}_orig{src_ext}"
        orig_path.write_bytes(raw)

        # Normalize to lossless PNG (for basisu / cwebp) and PPM/PGM (for MozJPEG cjpeg)
        png_path = work_dir / f"{model_name}_img{idx}.png"
        ppm_path = work_dir / f"{model_name}_img{idx}.ppm"
        pgm_path = work_dir / f"{model_name}_img{idx}.pgm"
        with Image.open(orig_path) as pil_im:
            if src_ext == ".png":
                shutil.copyfile(orig_path, png_path)
            else:
                pil_im.save(png_path, format="PNG")
            pil_im.convert("RGB").save(ppm_path, format="PPM")
            pil_im.convert("L").save(pgm_path, format="PPM")
        paths[idx] = {"orig": orig_path, "mime_type": im.get("mimeType") or "image/png", "orig_name": im.get("name"), "png": png_path, "ppm": ppm_path, "pgm": pgm_path}
    return paths


def rebuild_model(model_name, spec, args, tools, work_dir):
    print(f"\n=== {model_name} ===", flush=True)
    is_gltf_src = spec.get("source_kind") == "gltf"
    if is_gltf_src:
        gltf_dir = args.cache_dir / spec["source_dir"]
        if args.dry_run:
            load_gltf_as_glb_parts(gltf_dir, spec["source_gltf"], spec["source_base_url"], dry_run=True)
    else:
        src_glb = args.cache_dir / spec["source_glb"]
        download_cached(spec["source_url"], src_glb, dry_run=args.dry_run)

    if args.dry_run:
        basisu_bin = tools["basisu"] or "basisu"
        cjpeg_bin = tools["cjpeg"] or "cjpeg"
        cwebp_bin = tools["cwebp"] or "cwebp"
        for t in spec["textures"]:
            if args.mode in ("ktx2", "both"):
                print(f"  [dry-run] img[{t['idx']}] KTX2: {basisu_bin} {' '.join(t['basisu'])}")
            if args.mode in ("image", "both"):
                img_spec = t["image"]
                if img_spec["kind"] == "webp_lossless":
                    print(f"  [dry-run] img[{t['idx']}] WebP: {cwebp_bin} -lossless -z {img_spec['z']}")
                elif img_spec["kind"] == "webp_near_lossless":
                    print(f"  [dry-run] img[{t['idx']}] WebP: {cwebp_bin} -near_lossless {img_spec['near_lossless']} -z {img_spec['z']}")
                elif img_spec["kind"] == "passthrough":
                    print(f"  [dry-run] img[{t['idx']}] Pass: preserve upstream image bytes as-is (no recompression)")
                else:
                    prof = CJPEG_PROFILES[img_spec["profile"]]
                    print(f"  [dry-run] img[{t['idx']}] JPEG: {cjpeg_bin} {' '.join(CJPEG_BASE_ARGS + prof + ['-quality', str(img_spec['quality'])])}")
        return

    if is_gltf_src:
        j, bin_data = load_gltf_as_glb_parts(args.cache_dir / spec["source_dir"], spec["source_gltf"], spec["source_base_url"], dry_run=False)
    else:
        j, bin_data = parse_glb(src_glb)
    if len(j["images"]) != len(spec["textures"]):
        raise RuntimeError(f"{model_name}: expected {len(spec['textures'])} images, found {len(j['images'])}")

    extracted = extract_source_images(j, bin_data, work_dir, model_name)

    if args.mode in ("ktx2", "both"):
        ktx2_reps = {}
        for t in spec["textures"]:
            idx = t["idx"]
            out_ktx2 = work_dir / f"{model_name}_img{idx}.ktx2"
            cmd = [tools["basisu"]] + t["basisu"] + ["-output_file", str(out_ktx2), str(extracted[idx]["png"])]
            t0 = time.monotonic()
            run_cmd(cmd, dry_run=args.dry_run)
            if not args.dry_run:
                run_cmd([tools["basisu"], "-validate", str(out_ktx2)])
                raw = out_ktx2.read_bytes()
                if b"DeblockFilterID" in raw:
                    raise RuntimeError(f"{model_name} img[{idx}] unexpectedly emitted DeblockFilterID!")
                ktx2_reps[idx] = {
                    "data": raw,
                    "mime_type": "image/ktx2",
                    "name": t.get("ktx2_name"),
                }
                print(f"  [KTX2 ] img[{idx}] {t['role']:10s} -> {len(raw)/1024:7.1f} KiB ({time.monotonic()-t0:.1f}s)", flush=True)
        if not args.dry_run:
            out_glb = args.out_dir / f"{model_name}_v3.glb"
            sz = pack_glb(j, bin_data, ktx2_reps, out_glb, mode="ktx2")
            print(f"  => {out_glb.name}: {sz:,d} B ({sz/1048576:.2f} MiB)", flush=True)

    if args.mode in ("image", "both"):
        img_reps = {}
        for t in spec["textures"]:
            idx = t["idx"]
            img_spec = t["image"]
            t0 = time.monotonic()
            if img_spec["kind"] == "webp_lossless":
                name = f"{model_name}_img{idx}_{t['role']}_webp_lossless.webp"
                out_file = work_dir / name
                cmd = [tools["cwebp"], "-quiet", "-lossless", "-z", str(img_spec["z"]), str(extracted[idx]["png"]), "-o", str(out_file)]
                run_cmd(cmd, dry_run=args.dry_run)
                if not args.dry_run:
                    raw = out_file.read_bytes()
                    img_reps[idx] = {"data": raw, "mime_type": "image/webp", "name": name}
                    print(f"  [WebP ] img[{idx}] {t['role']:10s} -> {len(raw)/1024:7.1f} KiB ({time.monotonic()-t0:.1f}s) lossless", flush=True)
            elif img_spec["kind"] == "webp_near_lossless":
                nl = img_spec["near_lossless"]
                name = f"{model_name}_img{idx}_{t['role']}_webp_nl{nl}.webp"
                out_file = work_dir / name
                cmd = [tools["cwebp"], "-quiet", "-near_lossless", str(nl), "-z", str(img_spec["z"]), str(extracted[idx]["png"]), "-o", str(out_file)]
                run_cmd(cmd, dry_run=args.dry_run)
                if not args.dry_run:
                    raw = out_file.read_bytes()
                    img_reps[idx] = {"data": raw, "mime_type": "image/webp", "name": name}
                    print(f"  [WebP ] img[{idx}] {t['role']:10s} -> {len(raw)/1024:7.1f} KiB ({time.monotonic()-t0:.1f}s) near_lossless={nl}", flush=True)
            elif img_spec["kind"] == "passthrough":
                if not args.dry_run:
                    raw = extracted[idx]["orig"].read_bytes()
                    mime = extracted[idx]["mime_type"]
                    ext = ".jpg" if mime == "image/jpeg" else (".webp" if mime == "image/webp" else ".png")
                    name = extracted[idx]["orig_name"] or f"{model_name}_img{idx}_{t['role']}_orig{ext}"
                    img_reps[idx] = {"data": raw, "mime_type": mime, "name": name}
                    print(f"  [Pass ] img[{idx}] {t['role']:10s} -> {len(raw)/1024:7.1f} KiB ({time.monotonic()-t0:.1f}s) upstream {mime} as-is", flush=True)
            elif img_spec["kind"] == "jpeg":
                prof = img_spec["profile"]
                q = img_spec["quality"]
                name = f"{model_name}_img{idx}_{t['role']}_{prof}_notrellis_q{q}.jpg"
                out_file = work_dir / name
                src_pnm = extracted[idx]["pgm"] if prof == "gray" else extracted[idx]["ppm"]
                cmd = [tools["cjpeg"]] + CJPEG_BASE_ARGS + CJPEG_PROFILES[prof] + ["-quality", str(q), "-outfile", str(out_file), str(src_pnm)]
                run_cmd(cmd, dry_run=args.dry_run)
                if not args.dry_run:
                    raw = out_file.read_bytes()
                    img_reps[idx] = {"data": raw, "mime_type": "image/jpeg", "name": name}
                    print(f"  [JPEG ] img[{idx}] {t['role']:10s} -> {len(raw)/1024:7.1f} KiB ({time.monotonic()-t0:.1f}s) {prof} q={q}", flush=True)
            else:
                raise RuntimeError(f"Unknown image kind: {img_spec['kind']}")
        if not args.dry_run:
            out_glb = args.out_dir / f"{model_name}_jpeg.glb"
            sz = pack_glb(j, bin_data, img_reps, out_glb, mode="image")
            print(f"  => {out_glb.name}: {sz:,d} B ({sz/1048576:.2f} MiB)", flush=True)


def rebuild_hdr_envs(args, tools, work_dir):
    print("\n=== HDR Environment Maps ===", flush=True)
    basisu_bin = tools["basisu"] or "basisu"
    if not args.dry_run:
        args.out_dir.mkdir(parents=True, exist_ok=True)
    for env in HDR_ENVS:
        src_exr = args.cache_dir / env["source_exr"]
        download_cached(env["source_url"], src_exr, dry_run=args.dry_run)
        out_ktx2 = args.out_dir / env["out_name"]
        tmp_ktx2 = work_dir / env["out_name"]
        cmd = [basisu_bin] + env["basisu"] + ["-output_file", str(out_ktx2 if args.dry_run else tmp_ktx2), str(src_exr)]
        t0 = time.monotonic()
        run_cmd(cmd, dry_run=args.dry_run)
        if not args.dry_run:
            run_cmd([basisu_bin, "-validate", str(tmp_ktx2)])
            dest_tmp = out_ktx2.with_suffix(out_ktx2.suffix + ".tmp")
            shutil.copyfile(tmp_ktx2, dest_tmp)
            os.replace(dest_tmp, out_ktx2)
            sz = out_ktx2.stat().st_size
            print(f"  => {out_ktx2.name}: {sz:,d} B ({sz/1024:.1f} KiB) in {time.monotonic()-t0:.1f}s", flush=True)


def main():
    parser = argparse.ArgumentParser(description="Rebuild webgl/gltf showcase KTX2 & ImageFile GLBs with tuned settings.")
    parser.add_argument("--models", default="all", help="Comma-separated model names or 'all' (default: all)")
    parser.add_argument("--mode", choices=["ktx2", "image", "both"], default="both", help="Which asset variants to build")
    parser.add_argument("--hdr", action="store_true", help="Also rebuild the 2 Poly Haven HDR .ktx2 environment maps")
    parser.add_argument("--basisu", default="", help="Path to basisu CLI executable")
    parser.add_argument("--cjpeg", default="", help="Path to MozJPEG cjpeg executable")
    parser.add_argument("--cwebp", default="", help="Path to libwebp cwebp executable")
    parser.add_argument("--cache-dir", type=Path, default=DEFAULT_CACHE_DIR, help="Directory for downloaded upstream GLBs/EXRs")
    parser.add_argument("--out-dir", type=Path, default=DEFAULT_OUT_DIR, help="Output directory (default: webgl/gltf/assets)")
    parser.add_argument("--dry-run", action="store_true", help="Print commands without encoding")
    args = parser.parse_args()

    if args.models.strip().lower() == "all":
        selected = list(MODELS.keys())
    else:
        selected = [m.strip().lower() for m in args.models.split(",") if m.strip()]
        unknown = [m for m in selected if m not in MODELS]
        if unknown:
            parser.error(f"Unknown model(s): {', '.join(unknown)}. Valid: {', '.join(MODELS.keys())}")

    tools = {
        "basisu": find_tool(args.basisu, [str(REPO_ROOT / "bin" / "basisu"), str(REPO_ROOT / "bin" / "basisu.exe"), "basisu"]),
        "cjpeg": find_tool(args.cjpeg, ["/usr/local/bin/cjpeg", "cjpeg"]),
        "cwebp": find_tool(args.cwebp, ["/usr/bin/cwebp", "/usr/local/bin/cwebp", "cwebp"]),
    }

    if not args.dry_run:
        needs_cjpeg = args.mode in ("image", "both") and any(
            t["image"]["kind"] == "jpeg" for m in selected for t in MODELS[m]["textures"]
        )
        needs_cwebp = args.mode in ("image", "both") and any(
            t["image"]["kind"].startswith("webp") for m in selected for t in MODELS[m]["textures"]
        )
        if (args.mode in ("ktx2", "both") or args.hdr) and not tools["basisu"]:
            parser.error("basisu executable not found; pass --basisu PATH")
        if needs_cjpeg and not tools["cjpeg"]:
            parser.error("MozJPEG cjpeg executable not found; pass --cjpeg PATH")
        if needs_cwebp and not tools["cwebp"]:
            parser.error("cwebp executable not found (needed for WebP maps); pass --cwebp PATH")

    t_start = time.monotonic()
    with tempfile.TemporaryDirectory(prefix="basisu_gltf_rebuild_") as td:
        work_dir = Path(td)
        for m in selected:
            rebuild_model(m, MODELS[m], args, tools, work_dir)
        if args.hdr:
            rebuild_hdr_envs(args, tools, work_dir)
    print(f"\nDone in {time.monotonic() - t_start:.1f}s.")


if __name__ == "__main__":
    main()
