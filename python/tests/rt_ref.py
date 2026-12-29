# Reference helpers for the real-time encoding tests (test_rt_encode.py): small vectorized numpy decoders for BC1, BC2, BC3, BC4 and BC5
# (independent of the library), and payload parsers for the basisu tool's -rt_encode output files (.dds, KTX1 .ktx).
import struct

import numpy as np


def _blocks(data, w, h, bpb):
    nbx, nby = (w + 3) // 4, (h + 3) // 4
    b = np.frombuffer(data, dtype=np.uint8)
    assert b.size == nbx * nby * bpb, f"{b.size} bytes, expected {nbx * nby * bpb}"
    return b.reshape(nby * nbx, bpb), nbx, nby


def _to_image(texels, nbx, nby, w, h):
    """texels: (nblocks, 16, C) in block raster order, texels row-major within a block -> HxWxC cropped to w x h."""
    c = texels.shape[-1]
    img = texels.reshape(nby, nbx, 4, 4, c).transpose(0, 2, 1, 3, 4).reshape(nby * 4, nbx * 4, c)
    return img[:h, :w]


def _decode_bc1_blocks(b, force_four_color=False):
    """b: (n, 8) uint8 BC1 blocks -> (n, 16, 3) uint8 RGB (3-color mode: index 3 = black)."""
    c0 = b[:, 0].astype(np.uint32) | (b[:, 1].astype(np.uint32) << 8)
    c1 = b[:, 2].astype(np.uint32) | (b[:, 3].astype(np.uint32) << 8)
    sel = b[:, 4].astype(np.uint32) | (b[:, 5].astype(np.uint32) << 8) | (b[:, 6].astype(np.uint32) << 16) | (b[:, 7].astype(np.uint32) << 24)

    def rgb(c):
        r, g, bb = (c >> 11) & 31, (c >> 5) & 63, c & 31
        return np.stack([(r << 3) | (r >> 2), (g << 2) | (g >> 4), (bb << 3) | (bb >> 2)], axis=-1).astype(np.int32)

    p0, p1 = rgb(c0), rgb(c1)
    four = (c0 > c1) if not force_four_color else np.ones(c0.shape, bool)
    four = four[:, None]
    p2 = np.where(four, (2 * p0 + p1 + 1) // 3, (p0 + p1) // 2)
    p3 = np.where(four, (p0 + 2 * p1 + 1) // 3, 0)
    pal = np.stack([p0, p1, p2, p3], axis=1)                       # (n, 4, 3)
    idx = (sel[:, None] >> (2 * np.arange(16, dtype=np.uint32))[None, :]) & 3   # (n, 16)
    return np.take_along_axis(pal, idx[:, :, None].astype(np.int64), axis=1).astype(np.uint8)


def _decode_bc4_blocks(b):
    """b: (n, 8) uint8 BC4 blocks -> (n, 16) uint8."""
    a0, a1 = b[:, 0].astype(np.int32), b[:, 1].astype(np.int32)
    bits = np.zeros(b.shape[0], dtype=np.uint64)
    for i in range(6):
        bits |= b[:, 2 + i].astype(np.uint64) << np.uint64(8 * i)
    idx = ((bits[:, None] >> (3 * np.arange(16, dtype=np.uint64))[None, :]) & np.uint64(7)).astype(np.int64)
    i8 = np.arange(1, 7)
    eight = np.concatenate([a0[:, None], a1[:, None], ((7 - i8)[None, :] * a0[:, None] + i8[None, :] * a1[:, None] + 3) // 7], axis=1)
    i6 = np.arange(1, 5)
    six = np.concatenate([a0[:, None], a1[:, None], ((5 - i6)[None, :] * a0[:, None] + i6[None, :] * a1[:, None] + 2) // 5,
                          np.zeros((b.shape[0], 1), np.int32), np.full((b.shape[0], 1), 255, np.int32)], axis=1)
    pal = np.where((a0 > a1)[:, None], eight, six)
    return np.take_along_axis(pal, idx, axis=1).astype(np.uint8)


def decode_bc1(data, w, h):
    """BC1 -> HxWx3 uint8."""
    b, nbx, nby = _blocks(data, w, h, 8)
    return _to_image(_decode_bc1_blocks(b), nbx, nby, w, h)


def decode_bc4(data, w, h):
    """BC4 -> HxW uint8."""
    b, nbx, nby = _blocks(data, w, h, 8)
    return _to_image(_decode_bc4_blocks(b)[:, :, None], nbx, nby, w, h)[..., 0]


def decode_bc2(data, w, h):
    """BC2 -> HxWx4 uint8 (explicit 4-bit alpha nibbles * 17 in bytes 0-7, BC1 color in bytes 8-15, always 4-color mode)."""
    b, nbx, nby = _blocks(data, w, h, 16)
    rgb = _decode_bc1_blocks(b[:, 8:], force_four_color=True)
    ab = b[:, :8]
    a = np.empty((b.shape[0], 16), dtype=np.uint8)
    a[:, 0::2] = (ab & 0x0F) * 17
    a[:, 1::2] = (ab >> 4) * 17
    return _to_image(np.concatenate([rgb, a[:, :, None]], axis=2), nbx, nby, w, h)


def decode_bc3(data, w, h):
    """BC3 -> HxWx4 uint8 (alpha in bytes 0-7, BC1 color in bytes 8-15, always 4-color mode)."""
    b, nbx, nby = _blocks(data, w, h, 16)
    rgb = _decode_bc1_blocks(b[:, 8:], force_four_color=True)
    a = _decode_bc4_blocks(b[:, :8])
    return _to_image(np.concatenate([rgb, a[:, :, None]], axis=2), nbx, nby, w, h)


def decode_bc5(data, w, h):
    """BC5 -> HxWx2 uint8 (R, G)."""
    b, nbx, nby = _blocks(data, w, h, 16)
    rg = np.stack([_decode_bc4_blocks(b[:, :8]), _decode_bc4_blocks(b[:, 8:])], axis=2)
    return _to_image(rg, nbx, nby, w, h)


def psnr(a, b):
    """PSNR (dB) of two same-shape uint8 arrays (999.0 if identical)."""
    d = a.astype(np.float64) - b.astype(np.float64)
    mse = float(np.mean(d * d))
    return 999.0 if mse == 0.0 else 10.0 * np.log10(255.0 * 255.0 / mse)


def dds_payload(data):
    """The block data of a single-level .dds file (128-byte header, plus 20 bytes with a DX10 header)."""
    assert data[:4] == b"DDS ", "not a DDS file"
    fourcc = data[84:88]
    return data[128 + (20 if fourcc == b"DX10" else 0):]


def ktx1_payload(data):
    """The first image's data of a KTX1 file (64-byte header, bytesOfKeyValueData at offset 60, then a 4-byte imageSize)."""
    assert data[:12] == b"\xabKTX 11\xbb\r\n\x1a\n", "not a KTX1 file"
    (kvd,) = struct.unpack_from("<I", data, 60)
    ofs = 64 + kvd
    (size,) = struct.unpack_from("<I", data, ofs)
    return data[ofs + 4:ofs + 4 + size]
