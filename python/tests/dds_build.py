# Test helpers for the .DDS tests (test_dds_transcode.py): a pure struct .DDS file builder (DX9 and DX10 headers, mipmaps, arrays,
# cubemaps, uncompressed layouts with optional DWORD-padded rows), numpy packers for the uncompressed layouts, and reference decoders
# for them (independent of the library: channel bit replication, the GPU/D3D convention), plus BC2 blocks built from BC1 color blocks.
# Slices are always passed in the DDS disk order: layer, then face, then mip level.
import struct

import numpy as np

DDS_MAGIC = b"DDS "

# DDS_HEADER dwFlags
DDSD_CAPS, DDSD_HEIGHT, DDSD_WIDTH, DDSD_PITCH = 0x1, 0x2, 0x4, 0x8
DDSD_PIXELFORMAT, DDSD_MIPMAPCOUNT, DDSD_LINEARSIZE, DDSD_DEPTH = 0x1000, 0x20000, 0x80000, 0x800000
# DDS_PIXELFORMAT dwFlags
DDPF_ALPHAPIXELS, DDPF_ALPHA, DDPF_FOURCC, DDPF_RGB, DDPF_LUMINANCE = 0x1, 0x2, 0x4, 0x40, 0x20000
# dwCaps / dwCaps2
DDSCAPS_COMPLEX, DDSCAPS_TEXTURE, DDSCAPS_MIPMAP = 0x8, 0x1000, 0x400000
DDSCAPS2_CUBEMAP, DDSCAPS2_CUBEMAP_ALLFACES, DDSCAPS2_VOLUME = 0x200, 0xFC00, 0x200000
# DX10 header
DIM_TEXTURE1D, DIM_TEXTURE2D, DIM_TEXTURE3D = 2, 3, 4
MISC_TEXTURECUBE = 0x4


class DXGI:
    R8G8B8A8_UNORM, R8G8B8A8_UNORM_SRGB = 28, 29
    R8G8_UNORM, R8_UNORM, A8_UNORM = 49, 61, 65
    BC1_UNORM, BC1_UNORM_SRGB, BC2_UNORM, BC2_UNORM_SRGB, BC3_UNORM, BC3_UNORM_SRGB = 71, 72, 74, 75, 77, 78
    BC4_UNORM, BC4_SNORM, BC5_UNORM, BC5_SNORM = 80, 81, 83, 84
    B5G6R5_UNORM, B5G5R5A1_UNORM, B8G8R8A8_UNORM, B8G8R8X8_UNORM = 85, 86, 87, 88
    B8G8R8A8_UNORM_SRGB, B8G8R8X8_UNORM_SRGB = 91, 93
    BC6H_TYPELESS, BC6H_UF16, BC6H_SF16 = 94, 95, 96
    BC7_UNORM, BC7_UNORM_SRGB = 98, 99
    B4G4R4A4_UNORM = 115
    R32G32B32A32_FLOAT = 2


def fourcc(s: str) -> int:
    return struct.unpack("<I", s.encode("ascii"))[0]


# Uncompressed layouts: name -> (bits per pixel, r, g, b, a masks). L8/A8L8/A8/R8/R8G8 use the masks of their single bytes (L/R in r).
LAYOUTS = {
    "R5G6B5":   (16, 0xF800, 0x07E0, 0x001F, 0x0000),
    "A1R5G5B5": (16, 0x7C00, 0x03E0, 0x001F, 0x8000),
    "X1R5G5B5": (16, 0x7C00, 0x03E0, 0x001F, 0x0000),
    "A4R4G4B4": (16, 0x0F00, 0x00F0, 0x000F, 0xF000),
    "X4R4G4B4": (16, 0x0F00, 0x00F0, 0x000F, 0x0000),
    "R8G8B8":   (24, 0xFF0000, 0x00FF00, 0x0000FF, 0),
    "B8G8R8":   (24, 0x0000FF, 0x00FF00, 0xFF0000, 0),
    "A8R8G8B8": (32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000),
    "X8R8G8B8": (32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0),
    "A8B8G8R8": (32, 0x000000FF, 0x0000FF00, 0x00FF0000, 0xFF000000),
    "X8B8G8R8": (32, 0x000000FF, 0x0000FF00, 0x00FF0000, 0),
    "L8":       (8, 0xFF, 0, 0, 0),
    "A8L8":     (16, 0x00FF, 0, 0, 0xFF00),
    "A8":       (8, 0, 0, 0, 0xFF),
    "R8":       (8, 0xFF, 0, 0, 0),
    "R8G8":     (16, 0x00FF, 0xFF00, 0, 0),
}


# The layouts only DX10 has (written with a DX10 header by build_dds()).
DX10_ONLY_LAYOUTS = {"R8": DXGI.R8_UNORM, "R8G8": DXGI.R8G8_UNORM}


def mip_dims(w, h, level):
    return max(1, w >> level), max(1, h >> level)


def box_mips(img, levels):
    """A mip chain (list of HxWxC uint8 arrays) by 2x2 box filtering, each level max(1, dim >> 1)."""
    out = [np.ascontiguousarray(img)]
    for _ in range(1, levels):
        p = out[-1].astype(np.uint32)
        h, w = p.shape[:2]
        nh, nw = max(1, h >> 1), max(1, w >> 1)
        ys = np.minimum(np.arange(nh) * 2, h - 1)
        xs = np.minimum(np.arange(nw) * 2, w - 1)
        ys1 = np.minimum(ys + 1, h - 1)
        xs1 = np.minimum(xs + 1, w - 1)
        s = p[ys][:, xs] + p[ys][:, xs1] + p[ys1][:, xs] + p[ys1][:, xs1]
        out.append(((s + 2) // 4).astype(np.uint8))
    return out


def _quantize(v, mask):
    """8-bit channel values -> the field of mask (the top bits of each value)."""
    if not mask:
        return np.zeros(v.shape, np.uint64)
    shift = (mask & -mask).bit_length() - 1
    bits = bin(mask).count("1")
    return ((v.astype(np.uint64) >> np.uint64(8 - bits)) if bits < 8 else v.astype(np.uint64)) << np.uint64(shift)


def pack_uncompressed(img, layout, dword_pitch=False):
    """HxWx4 uint8 RGBA -> the layout's bytes (rows padded to 4 bytes with zeros if dword_pitch). L8/A8L8 store R as L."""
    bits, rm, gm, bm, am = LAYOUTS[layout]
    h, w = img.shape[:2]
    v = _quantize(img[..., 0], rm) | _quantize(img[..., 1], gm) | _quantize(img[..., 2], bm) | _quantize(img[..., 3], am)
    nbytes = bits // 8
    raw = np.stack([((v >> np.uint64(8 * i)) & np.uint64(0xFF)).astype(np.uint8) for i in range(nbytes)], axis=-1).reshape(h, w * nbytes)
    if dword_pitch:
        pitch = (w * nbytes + 3) & ~3
        padded = np.zeros((h, pitch), np.uint8)
        padded[:, :w * nbytes] = raw
        raw = padded
    return raw.tobytes()


def _replicate(field, bits):
    """A bits-wide field -> 8 bits by MSB-first bit replication (written independently of the library's loop)."""
    field = field.astype(np.uint32)
    if bits >= 8:
        return (field >> (bits - 8)).astype(np.uint8)
    out = np.zeros(field.shape, np.uint32)
    have = 0
    while have < 8:
        out = (out << bits) | field
        have += bits
    return (out >> (have - 8)).astype(np.uint8)


def ref_decode_uncompressed(img, layout):
    """What a DDS layout stores for the RGBA image img, decoded back to RGBA (the expected transcoder RGBA32 output)."""
    bits, rm, gm, bm, am = LAYOUTS[layout]
    out = np.empty(img.shape[:2] + (4,), np.uint8)
    if layout in ("L8", "A8L8"):
        out[..., 0] = out[..., 1] = out[..., 2] = img[..., 0]
        out[..., 3] = img[..., 3] if layout == "A8L8" else 255
        return out
    if layout == "A8":
        out[..., :3] = 0
        out[..., 3] = img[..., 3]
        return out
    if layout in ("R8", "R8G8"):
        out[..., 0] = img[..., 0]
        out[..., 1] = img[..., 1] if layout == "R8G8" else 0
        out[..., 2] = 0
        out[..., 3] = 255
        return out
    for c, m in enumerate((rm, gm, bm, am)):
        if not m:
            out[..., c] = 255
            continue
        n = bin(m).count("1")
        out[..., c] = _replicate(img[..., c].astype(np.uint32) >> (8 - n) if n < 8 else img[..., c], n)
    return out


def _pf(flags=0, fourcc_v=0, bits=0, masks=(0, 0, 0, 0)):
    return struct.pack("<8I", 32, flags, fourcc_v, bits, *masks)


def header(width, height, *, levels=1, pf=None, caps2=0, pitch=None, depth=0, flags=None, size_field=124, pf_size=None):
    """The 128 byte "DDS " + DDS_HEADER. pf: the 32 byte DDS_PIXELFORMAT."""
    f = (DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT | (DDSD_MIPMAPCOUNT if levels > 1 else 0)) if flags is None else flags
    if pitch is not None and flags is None:
        f |= DDSD_PITCH
    caps = DDSCAPS_TEXTURE | ((DDSCAPS_COMPLEX | DDSCAPS_MIPMAP) if levels > 1 else 0) | (DDSCAPS_COMPLEX if caps2 & DDSCAPS2_CUBEMAP else 0)
    if pf_size is not None:
        pf = struct.pack("<I", pf_size) + pf[4:]
    h = struct.pack("<7I", size_field, f, height, width, pitch or 0, depth, levels)
    h += b"\0" * 44 + pf + struct.pack("<4I", caps, caps2, 0, 0) + b"\0" * 4
    assert len(h) == 124
    return DDS_MAGIC + h


def dx10_header(dxgi, *, dim=DIM_TEXTURE2D, misc=0, array_size=1):
    return struct.pack("<5I", dxgi, dim, misc, array_size, 0)


def build_dds(width, height, slices, *, levels=1, fourcc_s=None, dxgi=None, layout=None, dx9_cube=False, cube=False, array_size=1,
              dword_pitch=False, caps2_extra=0, dim=DIM_TEXTURE2D, depth=0):
    """A .DDS file: slices (bytes, in layer, face, mip order) after a DX9 header (fourcc_s, or layout: an uncompressed LAYOUTS name)
    or a DX10 header (dxgi; cube and array_size: DX10 arraySize counts cubes)."""
    caps2 = caps2_extra
    pitch = None
    if layout in DX10_ONLY_LAYOUTS:   # no DX9 form: a DX10 header
        dxgi = DX10_ONLY_LAYOUTS[layout]
        cube, dx9_cube = (cube or dx9_cube), False
    if (layout is not None) and dword_pitch:
        pitch = (width * (LAYOUTS[layout][0] // 8) + 3) & ~3
    if dxgi is not None:
        pf = _pf(DDPF_FOURCC, fourcc("DX10"))
        ext = dx10_header(dxgi, dim=dim, misc=MISC_TEXTURECUBE if cube else 0, array_size=array_size)
        if cube:
            caps2 |= DDSCAPS2_CUBEMAP | DDSCAPS2_CUBEMAP_ALLFACES
    else:
        ext = b""
        if fourcc_s is not None:
            pf = _pf(DDPF_FOURCC, fourcc(fourcc_s))
        else:
            bits, rm, gm, bm, am = LAYOUTS[layout]
            if layout in ("L8", "A8L8"):
                flags = DDPF_LUMINANCE | (DDPF_ALPHAPIXELS if am else 0)
            elif layout == "A8":
                flags = DDPF_ALPHA
            else:
                flags = DDPF_RGB | (DDPF_ALPHAPIXELS if am else 0)
            pf = _pf(flags, 0, bits, (rm, gm, bm, am))
        if dx9_cube:
            caps2 |= DDSCAPS2_CUBEMAP | DDSCAPS2_CUBEMAP_ALLFACES
    return header(width, height, levels=levels, pf=pf, caps2=caps2, pitch=pitch, depth=depth) + ext + b"".join(slices)


def bc2_from_bc1(bc1_blocks: bytes, alpha: np.ndarray) -> bytes:
    """BC2 blocks: 4-bit explicit alpha (from alpha, an HxW uint8 array padded to whole blocks by edge replication, alpha >> 4 per
    texel, one little-endian 16-bit word per row) followed by each BC1 color block."""
    b = np.frombuffer(bc1_blocks, np.uint8).reshape(-1, 8)
    h, w = alpha.shape
    nbx, nby = (w + 3) // 4, (h + 3) // 4
    assert b.shape[0] == nbx * nby
    a = np.pad(alpha, ((0, nby * 4 - h), (0, nbx * 4 - w)), mode="edge") >> 4
    a = a.reshape(nby, 4, nbx, 4).transpose(0, 2, 1, 3).reshape(nby * nbx, 4, 4).astype(np.uint16)
    words = a[:, :, 0] | (a[:, :, 1] << 4) | (a[:, :, 2] << 8) | (a[:, :, 3] << 12)        # (n, 4 rows)
    alpha_bytes = np.ascontiguousarray(words.astype("<u2")).view(np.uint8).reshape(-1, 8)
    return np.concatenate([alpha_bytes, b], axis=1).tobytes()


def bc2_alpha_ref(alpha: np.ndarray) -> np.ndarray:
    """The decoded BC2 alpha of bc2_from_bc1()'s alpha: the 4-bit value * 17."""
    return ((alpha >> 4) * 17).astype(np.uint8)


def slice_order(layers, faces, levels):
    """(layer, face, level) tuples in the DDS disk order."""
    return [(y, f, l) for y in range(layers) for f in range(faces) for l in range(levels)]
