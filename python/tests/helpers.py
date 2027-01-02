# Shared helpers for the basisu_py tests: procedural test images, metrics, a minimal KTX2 key/value parser, FNV-1a 64, and the
# UASTC HDR 4x4 -> standard ASTC HDR 4x4 DFD flip.
import struct

import numpy as np

from basisu_py.constants import BasisFlags

# Default test flags: KTX2 + sRGB, no THREADED (the tests limit the number of encoder threads).
LDR_FLAGS = BasisFlags.KTX2_OUTPUT | BasisFlags.SRGB
HDR_FLAGS = BasisFlags.KTX2_OUTPUT

XUASTC_PROFILES = {
    "arith": BasisFlags.XUASTC_LDR_FULL_ARITH,
    "hybrid": BasisFlags.XUASTC_LDR_HYBRID,
    "zstd": BasisFlags.XUASTC_LDR_FULL_ZSTD,
}


def make_swirl(w=128, h=128, alpha=False):
    """Procedural RGBA8 swirl pattern (HxWx4 uint8). alpha=True adds a varying alpha channel."""
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    dx = x - w / 2.0
    dy = y - h / 2.0
    dist = np.hypot(dx, dy)
    ang = np.arctan2(dy, dx)
    img = np.empty((h, w, 4), dtype=np.uint8)
    img[..., 0] = ((np.sin(dist * 0.15) * 0.5 + 0.5) * 255).astype(np.uint8)
    img[..., 1] = ((np.sin(ang * 3.0) * 0.5 + 0.5) * 255).astype(np.uint8)
    img[..., 2] = ((np.cos(dist * 0.10 + ang * 2.0) * 0.5 + 0.5) * 255).astype(np.uint8)
    if alpha:
        img[..., 3] = ((np.cos(dist * 0.05) * 0.5 + 0.5) * 255).astype(np.uint8)
    else:
        img[..., 3] = 255
    return img


def make_natural(w=192, h=192):
    """Deterministic 'natural-ish' RGBA8 image (HxWx4 uint8): smooth gradients, hard-edged shapes and hashed noise.
    Integer math only, so it's identical on every platform and numpy version."""
    y, x = np.mgrid[0:h, 0:w].astype(np.int64)
    # integer hash noise (0-255)
    hsh = (x * 73856093) ^ (y * 19349663)
    hsh = ((hsh ^ (hsh >> 13)) & 0xFFFFFFFF) * 1274126177  # < 2^62: no int64 overflow
    noise = (hsh >> 16) & 255
    r = (x * 255) // max(1, w - 1)
    g = (y * 255) // max(1, h - 1)
    b = ((x + y) * 255) // max(1, w + h - 2)
    # a few hard-edged shapes
    disc = ((x - w // 3) ** 2 + (y - h // 3) ** 2) < (w // 5) ** 2
    rect = (x > w // 2) & (x < (w * 7) // 8) & (y > h // 2) & (y < (h * 5) // 6)
    stripes = ((x // 5 + y // 7) & 1) == 1
    r = np.where(disc, 230, r)
    g = np.where(disc, 40, g)
    b = np.where(rect, 20, np.where(stripes & (y < h // 4), 250, b))
    img = np.empty((h, w, 4), dtype=np.uint8)
    img[..., 0] = np.clip(r + (noise - 128) // 6, 0, 255)
    img[..., 1] = np.clip(g + (noise - 128) // 8, 0, 255)
    img[..., 2] = np.clip(b + (noise - 128) // 10, 0, 255)
    img[..., 3] = 255
    return img


def make_hdr(w=64, h=64, peak=16.0):
    """Procedural HDR float32 RGBA image (HxWx4) with values up to about `peak`."""
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    fx = x / max(1, w - 1)
    fy = y / max(1, h - 1)
    img = np.empty((h, w, 4), dtype=np.float32)
    img[..., 0] = peak * fx * fx + 0.01
    img[..., 1] = peak * 0.5 * (np.sin(fx * 9.0 + fy * 4.0) * 0.5 + 0.5) + 0.01
    img[..., 2] = peak * 0.25 * fy + 0.01
    img[..., 3] = 1.0
    return img


def psnr_rgb(a, b):
    """PSNR (dB) over the RGB channels of two uint8 HxWx4 images."""
    d = a[..., :3].astype(np.float64) - b[..., :3].astype(np.float64)
    mse = float(np.mean(d * d))
    if mse == 0.0:
        return 999.0
    return 10.0 * np.log10(255.0 * 255.0 / mse)


def log2_rgb_error(a, b, floor=0.25):
    """Mean absolute log2 error over RGB of two float HxWx4 images (values below `floor` count as `floor`)."""
    la = np.log2(np.maximum(a[..., :3].astype(np.float64), floor))
    lb = np.log2(np.maximum(b[..., :3].astype(np.float64), floor))
    return float(np.mean(np.abs(la - lb)))


KTX2_IDENTIFIER = b"\xabKTX 20\xbb\r\n\x1a\n"


def parse_ktx2_header(data):
    """Return the KTX2 header fields we test against (independent of the library)."""
    assert data[:12] == KTX2_IDENTIFIER, "not a KTX2 file"
    (vk_format, type_size, width, height, depth, layers, faces, levels, sc) = struct.unpack_from("<9I", data, 12)
    return {"width": width, "height": height, "layers": layers, "faces": faces, "levels": levels, "supercompression": sc}


def parse_ktx2_key_values(data):
    """Independent KTX2 key/value data parser: returns [(key bytes, value bytes)] in file order."""
    assert data[:12] == KTX2_IDENTIFIER, "not a KTX2 file"
    kvd_ofs, kvd_len = struct.unpack_from("<II", data, 56)
    out = []
    pos = kvd_ofs
    end = kvd_ofs + kvd_len
    while pos + 4 <= end:
        (n,) = struct.unpack_from("<I", data, pos)
        pos += 4
        if n == 0 or pos + n > end:
            break
        kv = data[pos:pos + n]
        nul = kv.index(b"\0")
        out.append((kv[:nul], kv[nul + 1:]))
        pos += n
        pos += (4 - (pos & 3)) & 3
    return out


def fnv1a64(data) -> int:
    """FNV-1a 64 of a bytes-like object (the hash api_test and ktx2_test_files/astc_hdr_4x4/*.txt use)."""
    h = 0xCBF29CE484222325
    for b in bytes(data):
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


VK_ASTC_4x4_SFLOAT = 1000066000
KTX2_DF_MODEL_ASTC, KTX2_DF_MODEL_UASTC_HDR_4X4 = 162, 167


def dfd_flip(ktx2: bytes) -> bytes:
    """A UASTC HDR 4x4 KTX2 (DFD color model 167) -> its standard ASTC HDR 4x4 twin (the same blocks): model 162, sample qualifiers 0xC0
    (float | signed), sampleLower/Upper -1.0/1.0. The same as api_test's astc_hdr4x4_dfd_flip()."""
    f = bytearray(ktx2)
    assert struct.unpack_from("<I", f, 12)[0] == VK_ASTC_4x4_SFLOAT
    dfd_ofs, dfd_len = struct.unpack_from("<II", f, 48)
    assert dfd_len == 44 and struct.unpack_from("<I", f, dfd_ofs)[0] == 44
    assert f[dfd_ofs + 12] == KTX2_DF_MODEL_UASTC_HDR_4X4 and (f[dfd_ofs + 31] & 0xF0) == 0x80
    f[dfd_ofs + 12] = KTX2_DF_MODEL_ASTC
    f[dfd_ofs + 31] = (f[dfd_ofs + 31] & 0x0F) | 0xC0
    struct.pack_into("<II", f, dfd_ofs + 36, 0xBF800000, 0x3F800000)
    return bytes(f)


# Standard ASTC HDR KTX2 at every 2D block size: (block width, block height) -> vkFormat VK_FORMAT_ASTC_WxH_SFLOAT_BLOCK (1000066000-13, the
# Vulkan order), and the 12 KTX2-read-only basis_tex_format values 42-53 (BasisTexFormat.cASTC_HDR_5x4 ... cASTC_HDR_12x12, the ASTC LDR
# "total samples" order) with their copy targets (TF_ASTC_HDR_5X4_RGBA = 42 ... TF_ASTC_HDR_12X12_RGBA = 53, the same numbers).
VK_ASTC_SFLOAT = {dims: 1000066000 + i for i, dims in enumerate(
    [(4, 4), (5, 4), (5, 5), (6, 5), (6, 6), (8, 5), (8, 6), (8, 8), (10, 5), (10, 6), (10, 8), (10, 10), (12, 10), (12, 12)])}
ASTC_HDR_WXH_SIZES = [(5, 4), (5, 5), (6, 5), (8, 5), (8, 6), (10, 5), (10, 6), (8, 8), (10, 8), (10, 10), (12, 10), (12, 12)]
ASTC_HDR_WXH_FORMAT = {dims: 42 + i for i, dims in enumerate(ASTC_HDR_WXH_SIZES)}   # (bw, bh) -> basis_tex_format == copy target


def astc_dfd_162(bw, bh) -> bytes:
    """The standard 44-byte DFD of an ASTC SFLOAT KTX2 (independent of the library): color model ASTC (162), BT.709, linear, texel block
    bw x bh x 1, one 128-bit sample, qualifiers float | signed, sampleLower/Upper -1.0/1.0 (what KTX-Software writes)."""
    dfd = struct.pack("<IIHHBBBBBBBB8B", 44, 0, 2, 40, KTX2_DF_MODEL_ASTC, 1, 1, 0, bw - 1, bh - 1, 0, 0, 16, 0, 0, 0, 0, 0, 0, 0)
    dfd += struct.pack("<HBBIII", 0, 127, 0xC0, 0, 0xBF800000, 0x3F800000)
    assert len(dfd) == 44
    return dfd


def make_std_astc_hdr_ktx2(width, height, bw, bh, blocks: bytes) -> bytes:
    """A minimal standard ASTC HDR KTX2 of any 2D block size (one level, no array/cube, no supercompression), built here (independent of
    the library): vkFormat VK_FORMAT_ASTC_<bw>x<bh>_SFLOAT_BLOCK and astc_dfd_162(bw, bh)."""
    assert len(blocks) == ((width + bw - 1) // bw) * ((height + bh - 1) // bh) * 16
    dfd = astc_dfd_162(bw, bh)
    dfd_ofs, data_ofs = 80 + 24, 160
    hdr = KTX2_IDENTIFIER + struct.pack("<9I", VK_ASTC_SFLOAT[(bw, bh)], 1, width, height, 0, 0, 1, 1, 0)
    hdr += struct.pack("<IIIIQQ", dfd_ofs, len(dfd), 0, 0, 0, 0)
    hdr += struct.pack("<QQQ", data_ofs, len(blocks), len(blocks))
    f = hdr + dfd
    return f + bytes(data_ofs - len(f)) + blocks


def astc_hdr_void_extent(r, g, b, a=0x3C00) -> bytes:
    """An ASTC HDR void extent block (constant color, no extent coordinates) with the given half float bit patterns."""
    return bytes([0xFC, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF]) + struct.pack("<4H", r, g, b, a)


def astc_hdr_void_extent_mosaic(num_blocks, seed=1) -> bytes:
    """num_blocks HDR void extent blocks, each a different positive color (deterministic LCG; one draw per channel, in order)."""
    out = bytearray()
    s = seed & 0xFFFFFFFF
    for _ in range(num_blocks):
        ch = []
        for _c in range(3):
            s = (s * 1664525 + 1013904223) & 0xFFFFFFFF
            ch.append(0x2000 + ((s >> 16) % 0x4800))     # positive finite halfs, about 2^-7 .. 2^10
        out += astc_hdr_void_extent(*ch)
    return bytes(out)
