"""
test_spin.py: a hands-on spin of an installed basisu wheel (import basisu_py), on both backends: NATIVE (the wheel's C++ modules)
and WASM (the WASI modules under wasmtime).

Covers the encoder (ETC1S, UASTC LDR 4x4, XUASTC LDR at several block sizes / profiles / LRDO levels, ASTC LDR, XUBC7, UASTC HDR
4x4, ASTC HDR 6x6, UASTC HDR 6x6) at several quality levels, the transcoder (to BC1/BC3/BC7/ETC1/ETC2/ASTC/RGBA32 and BC6H/ASTC
HDR/half/9E5, with sizes and decoded quality checked; also standard ASTC HDR 5x4-12x12 KTX2 built from void extents), and the real-time encoders (all 11 targets, with and without HIGH_QUALITY).
Every result is recorded, and NATIVE and WASM must give byte-identical output.

This file uses only the public API and its own reference code (a tiny EXR reader, BC1/BC4 decoders, PSNR): nothing from the
repository's tests, so it can run against an installed wheel from any folder (copy it out of the source tree to be sure basisu_py
comes from the wheel). It needs pytest, numpy and Pillow. See python/WHEELS.md ("The spin tests").

Usage: [SPIN_IMAGES=<dir>] [SPIN_THREADS=N] [SPIN_REPORT=<file>] python -m pytest test_spin.py -q
  SPIN_IMAGES: the folder with kodim03.png, kodim23.png, tough.png, bicycle_alpha.qoi, memorial.exr and atrium.exr (default: the
               repository's test_files, found relative to this file).
  SPIN_THREADS: encoder threads (default 0 = all hardware threads).
  SPIN_REPORT: where to write the JSON report of every encode (settings, sizes, PSNR, time); default spin_report.json in the
               current folder.
"""
import json
import os
import struct
import time

import numpy as np
import pytest

import basisu_py
from basisu_py import (Encoder, Transcoder, BasisTexFormat as F, BasisFlags as BF, TranscoderTextureFormat as T, RTEncodeFlags,
                       BasisuError)
from basisu_py.codec import EncoderBackend
from basisu_py.transcoder import TranscoderBackend
from basisu_py.constants import TranscodeDecodeFlags as TDF

IMG_DIR = os.environ.get("SPIN_IMAGES", os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "test_files"))
REPORT = os.path.abspath(os.environ.get("SPIN_REPORT", "spin_report.json"))
BACKENDS = ["native", "wasm"]
NUM_THREADS = int(os.environ.get("SPIN_THREADS", "0"))   # encoder threads (0 = all); the output is the same either way
TOUGH = {"tough", "bicycle_alpha"}   # stress images: recorded, but exempt from the PSNR floors

RECORDS = []        # one dict per encode / transcode / rt_encode, written to REPORT at the end
OUTPUTS = {}        # (kind, case id) -> {backend: (bytes, quality metric or None, pixel count or None)}, for the NATIVE vs WASM check
# NATIVE and WASM output that isn't byte-identical (native x64/ARM64 vs WASI floating point differences, known and accepted for
# XUASTC/ASTC LDR) must be as good: RGB PSNR vs the original within MAX_PSNR_DIFF dB (LDR) or log2 RMSE within MAX_LOG2_DIFF (HDR),
# and the bitrate within MAX_BPP_DIFF. Outputs without a quality metric (the real-time encoders) must be identical.
MAX_PSNR_DIFF = 0.25
MAX_LOG2_DIFF = 0.01
MAX_BPP_DIFF = 0.1


# --------------------------------------------------------------------------------------------------------------------------------
# Images
# --------------------------------------------------------------------------------------------------------------------------------
def load_ldr(name):
    from PIL import Image
    im = Image.open(os.path.join(IMG_DIR, name))
    return np.asarray(im.convert("RGBA" if "A" in im.getbands() else "RGB"))


def read_exr_half(path):
    """Minimal OpenEXR reader: scanline, uncompressed, HALF channels only. Returns HxWx4 float32 RGBA (A=1 if absent)."""
    b = open(path, "rb").read()
    assert struct.unpack_from("<I", b, 0)[0] == 20000630, "not an EXR file"
    pos, attrs = 8, {}
    while b[pos] != 0:
        e = b.index(b"\0", pos); name = b[pos:e].decode(); pos = e + 1
        e = b.index(b"\0", pos); typ = b[pos:e].decode(); pos = e + 1
        size = struct.unpack_from("<i", b, pos)[0]; pos += 4
        attrs[name] = (typ, b[pos:pos + size]); pos += size
    pos += 1
    assert attrs["compression"][1][0] == 0, "only uncompressed EXRs"
    x0, y0, x1, y1 = struct.unpack("<4i", attrs["dataWindow"][1])
    w, h = x1 - x0 + 1, y1 - y0 + 1
    chans, cl, p = [], attrs["channels"][1], 0
    while cl[p] != 0:
        e = cl.index(b"\0", p); n = cl[p:e].decode(); p = e + 1
        ptype = struct.unpack_from("<i", cl, p)[0]; p += 16
        assert ptype == 1, f"channel {n} isn't HALF"
        chans.append(n)
    offsets = struct.unpack_from(f"<{h}Q", b, pos)
    planes = {c: np.empty((h, w), np.float32) for c in chans}
    for off in offsets:
        y, size = struct.unpack_from("<ii", b, off)
        row = np.frombuffer(b, np.float16, count=w * len(chans), offset=off + 8).reshape(len(chans), w)
        for i, c in enumerate(chans):
            planes[c][y - y0] = row[i]
    one = np.ones((h, w), np.float32)
    return np.stack([planes.get("R", one), planes.get("G", one), planes.get("B", one), planes.get("A", one)], -1)


def crop(a, size):
    h, w = a.shape[:2]
    y, x = (h - size) // 2, (w - size) // 2
    return np.ascontiguousarray(a[y:y + size, x:x + size])


def synthetic_hdr(n=128, peak=1000.0):
    y, x = np.mgrid[0:n, 0:n].astype(np.float32) / (n - 1)
    base = np.stack([x, y, 1 - x * y], -1) * 2.0
    spot = np.exp(-(((x - 0.7) ** 2 + (y - 0.3) ** 2) / 0.003))[..., None] * peak
    rgb = (base + spot * np.array([1.0, 0.9, 0.6], np.float32)).astype(np.float32)
    return np.concatenate([rgb, np.ones((n, n, 1), np.float32)], -1)


def synthetic_normal_map(n=128):
    y, x = np.mgrid[0:n, 0:n].astype(np.float32) / n * 6.2832 * 3
    nx, ny = np.sin(x) * 0.5, np.cos(y) * 0.5
    nz = np.sqrt(np.clip(1 - nx * nx - ny * ny, 0, 1))
    v = np.stack([nx, ny, nz], -1) * 127.5 + 127.5
    return np.concatenate([v, np.full((n, n, 1), 255)], -1).round().astype(np.uint8)


_CACHE = {}


def image(name):
    if name not in _CACHE:
        if name == "kodim23":
            _CACHE[name] = load_ldr("kodim23.png")
        elif name == "kodim03":
            _CACHE[name] = load_ldr("kodim03.png")
        elif name == "tough":
            _CACHE[name] = load_ldr("tough.png")
        elif name == "bicycle_alpha":
            _CACHE[name] = load_ldr("bicycle_alpha.qoi")
        elif name == "normal_map":
            _CACHE[name] = synthetic_normal_map()
        elif name == "memorial":
            _CACHE[name] = crop(read_exr_half(os.path.join(IMG_DIR, "memorial.exr")), 256)
        elif name == "atrium":
            _CACHE[name] = crop(read_exr_half(os.path.join(IMG_DIR, "atrium.exr")), 256)
        elif name == "synthetic_hdr":
            _CACHE[name] = synthetic_hdr()
        else:
            raise KeyError(name)
    return _CACHE[name]


# --------------------------------------------------------------------------------------------------------------------------------
# Metrics and reference decoders
# --------------------------------------------------------------------------------------------------------------------------------
def psnr(a, b):
    mse = np.mean((a.astype(np.float64) - b.astype(np.float64)) ** 2)
    return 99.0 if mse == 0 else 10 * np.log10(255.0 ** 2 / mse)


def ldr_psnrs(src, dec):
    """(RGB PSNR, alpha PSNR or None) of dec (HxWx4) vs src (HxWx3 or HxWx4). RGB is measured only where the source alpha > 0.
    That is a choice of this metric only: the encoder does NOT treat the RGB of fully transparent texels as free (alpha may be data,
    not coverage; the LRDO / ASTC LZ RDO zero-alpha RGB discount is off by default), so this number doesn't see RGB changes there."""
    rgb = psnr(*masked_rgb(src, dec))
    a = psnr(src[..., 3], dec[..., 3]) if src.shape[-1] == 4 else None
    return rgb, a


def masked_rgb(src, dec):
    if src.shape[-1] == 4:
        m = src[..., 3] > 0
        return src[..., :3][m], dec[..., :3][m]
    return src[..., :3], dec[..., :3]


def hdr_log2_rmse(src, dec):
    """RMS of log2 differences over RGB (values floored at 1/256): a scale-free HDR error, lower is better."""
    f = 1.0 / 256
    d = np.log2(np.maximum(src[..., :3], f)) - np.log2(np.maximum(dec[..., :3], f))
    return float(np.sqrt(np.mean(d * d)))


def _bc1_colors(blocks):
    c0 = blocks[:, 0].astype(np.int32) | (blocks[:, 1].astype(np.int32) << 8)
    c1 = blocks[:, 2].astype(np.int32) | (blocks[:, 3].astype(np.int32) << 8)

    def expand(c):
        r, g, b = (c >> 11) & 31, (c >> 5) & 63, c & 31
        return np.stack([(r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)], -1)
    e0, e1 = expand(c0), expand(c1)
    four = (c0 > c1)[:, None]
    p2 = np.where(four, (2 * e0 + e1) // 3, (e0 + e1) // 2)
    p3 = np.where(four, (e0 + 2 * e1) // 3, 0)
    return np.stack([e0, e1, p2, p3], 1)   # (n, 4, 3)


def _selectors(bits, n_bits, count):
    return np.stack([(bits >> (n_bits * i)) & ((1 << n_bits) - 1) for i in range(count)], 1)


def _to_image(texels, w, h):
    nbx, nby = (w + 3) // 4, (h + 3) // 4
    c = texels.shape[-1]
    return texels.reshape(nby, nbx, 4, 4, c).transpose(0, 2, 1, 3, 4).reshape(nby * 4, nbx * 4, c)[:h, :w]


def decode_bc1(data, w, h, four_color=False):
    b = np.frombuffer(data, np.uint8).reshape(-1, 8)
    pal = _bc1_colors(b)
    if four_color:   # BC3's color half always uses the 4-color mode
        e0, e1 = pal[:, 0], pal[:, 1]
        pal = np.stack([e0, e1, (2 * e0 + e1) // 3, (e0 + 2 * e1) // 3], 1)
    sel = _selectors(b[:, 4:8].copy().view("<u4")[:, 0].astype(np.int64), 2, 16)
    tex = np.take_along_axis(pal, sel[..., None].repeat(3, -1), 1)
    return _to_image(tex.astype(np.uint8), w, h)


def decode_bc4(data, w, h, stride=8, offset=0):
    b = np.frombuffer(data, np.uint8).reshape(-1, stride)[:, offset:offset + 8]
    a0, a1 = b[:, 0].astype(np.int32), b[:, 1].astype(np.int32)
    i = np.arange(1, 7)[None]
    eight = np.concatenate([a0[:, None], a1[:, None], ((7 - i) * a0[:, None] + i * a1[:, None]) // 7], 1)
    i = np.arange(1, 5)[None]
    six = np.concatenate([a0[:, None], a1[:, None], ((5 - i) * a0[:, None] + i * a1[:, None]) // 5,
                          np.zeros_like(a0)[:, None], np.full_like(a0, 255)[:, None]], 1)
    pal = np.where((a0 > a1)[:, None], eight, six)
    bits = np.zeros(len(b), np.int64)
    for k in range(6):
        bits |= b[:, 2 + k].astype(np.int64) << (8 * k)
    sel = _selectors(bits, 3, 16)
    return _to_image(np.take_along_axis(pal, sel, 1).astype(np.uint8)[..., None], w, h)[..., 0]


# --------------------------------------------------------------------------------------------------------------------------------
# Fixtures
# --------------------------------------------------------------------------------------------------------------------------------
@pytest.fixture(scope="module")
def coders():
    out = {
        "native": (Encoder(EncoderBackend.NATIVE), Transcoder(TranscoderBackend.NATIVE)),
        "wasm": (Encoder(EncoderBackend.WASM), Transcoder(TranscoderBackend.WASM)),
    }
    for k, (e, t) in out.items():
        assert e.backend_name == k.upper() and t.backend_name == k.upper()
    yield out
    with open(REPORT, "w") as f:
        json.dump({"basisu_py": basisu_py.__version__, "file": basisu_py.__file__, "records": RECORDS}, f, indent=1)


def keep(kind, case, backend, data, metric=None, pixels=None):
    OUTPUTS.setdefault((kind, case), {})[backend] = (bytes(data), metric, pixels)


# --------------------------------------------------------------------------------------------------------------------------------
# Encoder + transcoder: LDR
# --------------------------------------------------------------------------------------------------------------------------------
ZSTD, HYBRID, ARITH = BF.XUASTC_LDR_FULL_ZSTD, BF.XUASTC_LDR_HYBRID, BF.XUASTC_LDR_FULL_ARITH
BASE = BF.KTX2_OUTPUT | BF.SRGB | BF.THREADED

# (id, format, quality, extra kwargs, flags beyond BASE, PSNR floor on kodim23 / bicycle_alpha (RGB))
LDR_CASES = [
    ("etc1s_q1", F.cETC1S, 1, {}, 0, 22),
    ("etc1s_q50", F.cETC1S, 50, {}, 0, 27),
    ("etc1s_q100", F.cETC1S, 100, {}, 0, 29),
    ("uastc4x4_q50", F.cUASTC_LDR_4x4, 50, {}, BF.KTX2_UASTC_ZSTD, 33),
    ("uastc4x4_q100", F.cUASTC_LDR_4x4, 100, {}, BF.KTX2_UASTC_ZSTD, 38),
    ("xuastc4x4_q75", F.cXUASTC_LDR_4x4, 75, {}, ZSTD, 34),
    ("xuastc4x4_q100", F.cXUASTC_LDR_4x4, 100, {}, ZSTD, 38),
    ("xuastc6x6_q50", F.cXUASTC_LDR_6x6, 50, {}, ZSTD, 29),
    ("xuastc6x6_q85_zstd", F.cXUASTC_LDR_6x6, 85, {}, ZSTD, 31),
    ("xuastc6x6_q85_hybrid", F.cXUASTC_LDR_6x6, 85, {}, HYBRID, 31),
    ("xuastc6x6_q85_arith", F.cXUASTC_LDR_6x6, 85, {}, ARITH, 31),
    ("xuastc6x6_q85_effort0", F.cXUASTC_LDR_6x6, 85, {"effort": 0}, ZSTD, 30),
    ("xuastc6x6_q85_effort8", F.cXUASTC_LDR_6x6, 85, {"effort": 8}, ZSTD, 31),
    ("xuastc6x6_q100", F.cXUASTC_LDR_6x6, 100, {}, ZSTD, 32),
    ("xuastc8x8_q75", F.cXUASTC_LDR_8x8, 75, {}, ZSTD, 27),
    ("xuastc8x8_q75_lrdo50", F.cXUASTC_LDR_8x8, 75, {"lrdo_level": 50}, ZSTD, 26),
    ("xuastc12x12_q70", F.cXUASTC_LDR_12x12, 70, {}, ZSTD, 24),
    ("xuastc12x12_q70_lrdo50", F.cXUASTC_LDR_12x12, 70, {"lrdo_level": 50}, ZSTD, 24),
    ("astc4x4_q100", F.cASTC_LDR_4x4, 100, {}, 0, 38),
    ("astc6x6_q75", F.cASTC_LDR_6x6, 75, {}, 0, 30),
    ("astc12x12_q75", F.cASTC_LDR_12x12, 75, {}, 0, 24),
    ("xubc7_q50", F.cXUBC7, 50, {}, 0, 33),
    ("xubc7_q100", F.cXUBC7, 100, {}, 0, 38),
    ("xubc7_q75_lrdo50", F.cXUBC7, 75, {"lrdo_level": 50}, 0, 32),
]
LDR_IMAGES = ["kodim23", "bicycle_alpha", "tough"]

LDR_TARGETS = [T.TF_BC7_RGBA, T.TF_BC1_RGB, T.TF_BC3_RGBA, T.TF_ETC1_RGB, T.TF_ETC2_RGBA, T.TF_RGBA32]


def check_ldr_file(tr, ktx2, src, fmt):
    """Open, inspect, decode and transcode one LDR KTX2 file. Returns (rgb PSNR, alpha PSNR, per-target info)."""
    h = tr.open(ktx2)
    try:
        assert (tr.get_width(h), tr.get_height(h)) == (src.shape[1], src.shape[0])
        assert tr.is_ldr(h) and not tr.is_hdr(h)
        assert tr.get_basis_tex_format(h) == fmt
        kind = {F.cETC1S: tr.is_etc1s, F.cUASTC_LDR_4x4: tr.is_uastc_ldr_4x4, F.cXUBC7: tr.is_xubc7}.get(fmt)
        if kind is None:
            kind = tr.is_xuastc_ldr if F.cXUASTC_LDR_4x4 <= fmt <= F.cXUASTC_LDR_12x12 else tr.is_astc_ldr
        assert kind(h), f"file isn't the format it was encoded as ({fmt})"
        if src.shape[-1] == 4 and (src[..., 3] < 255).any():
            assert tr.has_alpha(h)
        tr.start_transcoding(h)
        dec = tr.decode_rgba_handle(h)
        assert dec.shape == (src.shape[0], src.shape[1], 4) and dec.dtype == np.uint8
        rgb, a = ldr_psnrs(src, dec)

        w, hh = src.shape[1], src.shape[0]
        targets = {}
        native_astc = tr.choose_transcoder_format(h, "ASTC")
        for tf in LDR_TARGETS + [native_astc]:
            data = tr.transcode_tfmt_handle(h, tf)
            assert len(data) == tr.get_level_transcoded_size(h, tf)[0], tr.tfmt_name(tf)
            info = {"bytes": len(data)}
            if tf == T.TF_BC1_RGB:
                info["psnr_rgb"] = round(psnr(*masked_rgb(src, decode_bc1(data, w, hh))), 2)
            elif tf == T.TF_BC3_RGBA:
                info["psnr_rgb"] = round(psnr(*masked_rgb(src, decode_bc1(bytes(np.frombuffer(data, np.uint8).reshape(-1, 16)[:, 8:]), w, hh, True))), 2)
                if src.shape[-1] == 4:
                    info["psnr_a"] = round(psnr(src[..., 3], decode_bc4(data, w, hh, 16, 0)), 2)
            elif tf == T.TF_RGBA32:
                assert np.array_equal(np.frombuffer(data, np.uint8).reshape(dec.shape), dec)
            targets[tr.tfmt_name(tf)] = info
        return rgb, a, targets
    finally:
        tr.close(h)


@pytest.mark.parametrize("backend", BACKENDS)
@pytest.mark.parametrize("img", LDR_IMAGES)
@pytest.mark.parametrize("case", LDR_CASES, ids=[c[0] for c in LDR_CASES])
def test_ldr_encode_transcode(coders, backend, img, case):
    cid, fmt, q, kw, extra, floor = case
    if img == "tough" and not cid.startswith(("etc1s_q50", "uastc4x4_q100", "xuastc6x6_q85_zstd", "xuastc12x12_q70", "astc6x6", "xubc7_q75")):
        pytest.skip("tough.png: a subset of the cases")
    enc, tr = coders[backend]
    if kw.get("lrdo_level") and not enc.is_lrdo_supported(fmt):
        pytest.skip("this backend's library has no LRDO for this format")
    src = image(img)
    t0 = time.perf_counter()
    ktx2 = enc.compress(src, format=fmt, quality=q, flags=BASE | extra, num_threads=NUM_THREADS, **kw)
    secs = time.perf_counter() - t0
    assert isinstance(ktx2, (bytes, bytearray)) and ktx2[:12] == b"\xabKTX 20\xbb\r\n\x1a\n"
    stats = enc.last_stats or {}
    rgb, a, targets = check_ldr_file(tr, ktx2, src, fmt)
    npx = src.shape[0] * src.shape[1]
    keep("ldr", f"{cid}/{img}", backend, ktx2, rgb, npx)
    # UASTC LDR 4x4 RDO (quality < 100) splits the work into min(4, threads) jobs, so its output depends on the thread count: compare
    # a single threaded native encode with WASM (single threaded) too
    if fmt == F.cUASTC_LDR_4x4 and q < 100:
        one = ktx2 if backend == "wasm" else enc.compress(src, format=fmt, quality=q, flags=BASE | extra, num_threads=1, **kw)
        keep("ldr_1thread", f"{cid}/{img}", backend, one, ldr_psnrs(src, tr.decode_rgba(one))[0], npx)
        RECORDS.append({"kind": "uastc_rdo_threads", "case": cid, "image": img, "backend": backend,
                        "threaded_equals_1thread": one == ktx2})
    RECORDS.append({"kind": "ldr", "case": cid, "image": img, "backend": backend, "format": fmt, "quality": q, **kw,
                    "bytes": len(ktx2), "bpp": round(len(ktx2) * 8 / (src.shape[0] * src.shape[1]), 3),
                    "psnr_rgb": round(rgb, 2), "psnr_a": None if a is None else round(a, 2),
                    "lib_rgb_avg_psnr": stats.get("rgb_avg_psnr"), "secs": round(secs, 3), "targets": targets})
    if img not in TOUGH:
        assert rgb >= floor, f"RGB PSNR {rgb:.2f} < {floor}"
        if a is not None:
            assert a >= floor, f"alpha PSNR {a:.2f} < {floor}"
        bc1 = targets["BC1_RGB"]["psnr_rgb"] if "BC1_RGB" in targets else None
        if bc1 is not None:
            assert bc1 >= min(floor, 30) - 4, f"BC1 transcode PSNR {bc1}"


@pytest.mark.parametrize("backend", BACKENDS)
def test_ldr_mipmaps(coders, backend):
    enc, tr = coders[backend]
    src = image("kodim23")
    ktx2 = enc.compress(src, format=F.cXUASTC_LDR_6x6, quality=85, flags=BASE | ZSTD | BF.GEN_MIPS_CLAMP, num_threads=NUM_THREADS)
    h = tr.open(ktx2)
    try:
        levels = tr.get_levels(h)
        assert levels == 1 + int(np.floor(np.log2(max(src.shape[:2]))))
        tr.start_transcoding(h)
        for lv in range(levels):
            w, hh = tr.get_level_orig_width(h, lv), tr.get_level_orig_height(h, lv)
            assert (w, hh) == (max(1, src.shape[1] >> lv), max(1, src.shape[0] >> lv))
            assert tr.decode_rgba_handle(h, lv).shape == (hh, w, 4)
            assert len(tr.transcode_tfmt_handle(h, T.TF_BC7_RGBA, lv)) == tr.get_level_transcoded_size(h, T.TF_BC7_RGBA, lv)[0]
    finally:
        tr.close(h)
    keep("mips", "xuastc6x6_q85", backend, ktx2, ldr_psnrs(src, tr.decode_rgba(ktx2))[0], src.shape[0] * src.shape[1])
    RECORDS.append({"kind": "mips", "backend": backend, "levels": levels, "bytes": len(ktx2)})


@pytest.mark.parametrize("backend", BACKENDS)
def test_normal_map(coders, backend):
    enc, tr = coders[backend]
    src = image("normal_map")
    ktx2 = enc.compress(src, format=F.cUASTC_LDR_4x4, quality=100, normal_map=True,
                        flags=BF.KTX2_OUTPUT | BF.THREADED | BF.KTX2_UASTC_ZSTD, num_threads=NUM_THREADS)
    h = tr.open(ktx2)
    try:
        assert not tr.is_srgb(h)
        dec = tr.decode_rgba(ktx2)
    finally:
        tr.close(h)
    p = psnr(src[..., :3], dec[..., :3])
    keep("normal", "uastc4x4", backend, ktx2, p, src.shape[0] * src.shape[1])
    RECORDS.append({"kind": "normal_map", "backend": backend, "bytes": len(ktx2), "psnr_rgb": round(p, 2)})
    assert p >= 40


# --------------------------------------------------------------------------------------------------------------------------------
# Encoder + transcoder: HDR
# --------------------------------------------------------------------------------------------------------------------------------
# (id, format, quality, effort, max log2 RMSE). UASTC HDR 4x4 has no quality parameter (it has no RDO): only effort changes it.
HDR_CASES = [
    ("uastc_hdr4x4_effort0", F.cUASTC_HDR_4x4, 100, 0, 0.20),
    ("uastc_hdr4x4_effort8", F.cUASTC_HDR_4x4, 100, 8, 0.20),
    ("astc_hdr6x6_q50", F.cASTC_HDR_6x6, 50, 2, 0.35),
    ("astc_hdr6x6_q100", F.cASTC_HDR_6x6, 100, 2, 0.30),
    ("uastc_hdr6x6_q25", F.cUASTC_HDR_6x6, 25, 2, 0.40),
    ("uastc_hdr6x6_q75", F.cUASTC_HDR_6x6, 75, 2, 0.35),
    ("uastc_hdr6x6_q100", F.cUASTC_HDR_6x6, 100, 2, 0.30),
]
HDR_IMAGES = ["memorial", "atrium", "synthetic_hdr"]
HDR_TARGETS = [T.TF_BC6H, T.TF_RGBA_HALF, T.TF_RGB_HALF, T.TF_RGB_9E5]


@pytest.mark.parametrize("backend", BACKENDS)
@pytest.mark.parametrize("img", HDR_IMAGES)
@pytest.mark.parametrize("case", HDR_CASES, ids=[c[0] for c in HDR_CASES])
def test_hdr_encode_transcode(coders, backend, img, case):
    cid, fmt, q, effort, max_err = case
    enc, tr = coders[backend]
    src = image(img)
    t0 = time.perf_counter()
    ktx2 = enc.compress(src, format=fmt, quality=q, effort=effort, flags=BF.KTX2_OUTPUT | BF.THREADED,
                        num_threads=NUM_THREADS)
    secs = time.perf_counter() - t0
    h = tr.open(ktx2)
    try:
        assert tr.is_hdr(h) and not tr.is_ldr(h) and tr.get_basis_tex_format(h) == fmt
        tr.start_transcoding(h)
        dec = tr.decode_rgba_hdr_handle(h, apply_map_range=True)
        assert dec.shape == src.shape and dec.dtype == np.float32 and np.isfinite(dec).all()
        err = hdr_log2_rmse(src, dec)
        targets = {}
        for tf in HDR_TARGETS + [tr.choose_transcoder_format(h, "ASTC")]:
            data = tr.transcode_tfmt_handle(h, tf)
            assert len(data) == tr.get_level_transcoded_size(h, tf)[0], tr.tfmt_name(tf)
            targets[tr.tfmt_name(tf)] = len(data)
        half = np.frombuffer(tr.transcode_tfmt_handle(h, T.TF_RGBA_HALF), np.float16).reshape(src.shape).astype(np.float32)
    finally:
        tr.close(h)
    keep("hdr", f"{cid}/{img}", backend, ktx2, err, src.shape[0] * src.shape[1])
    RECORDS.append({"kind": "hdr", "case": cid, "image": img, "backend": backend, "format": fmt, "quality": q, "effort": effort,
                    "bytes": len(ktx2), "bpp": round(len(ktx2) * 8 / (src.shape[0] * src.shape[1]), 3), "log2_rmse": round(err, 4),
                    "secs": round(secs, 3), "targets": targets})
    if img == "synthetic_hdr":
        max_err += 0.2   # a 1000x highlight with a sharp falloff: much harder than the photos
    assert err <= max_err, f"log2 RMSE {err:.4f} > {max_err}"
    # The half-float transcode is the float decode, rounded to half (before the map range is applied)
    assert hdr_log2_rmse(src, half) <= max_err * 1.5 + 0.05


# --------------------------------------------------------------------------------------------------------------------------------
# Real-time encoders
# --------------------------------------------------------------------------------------------------------------------------------
RT_TARGETS = ["bc1", "bc3", "bc4", "bc5", "bc7", "etc1", "etc2_rgb", "etc2_rgba", "astc4x4", "eac_r11", "eac_rg11"]
RT_FLAGS = {"default": 0, "hq": RTEncodeFlags.HIGH_QUALITY}
RT_IMAGES = ["kodim03", "bicycle_alpha", "tough"]


@pytest.mark.parametrize("backend", BACKENDS)
@pytest.mark.parametrize("img", RT_IMAGES)
@pytest.mark.parametrize("flags", list(RT_FLAGS), ids=list(RT_FLAGS))
@pytest.mark.parametrize("fmt", RT_TARGETS)
def test_rt_encode(coders, backend, img, flags, fmt):
    _, tr = coders[backend]
    assert tr.rt_encode_is_format_supported(fmt)
    src = image(img)
    h, w = src.shape[:2]
    t0 = time.perf_counter()
    out = tr.rt_encode(src, fmt, flags=RT_FLAGS[flags])
    secs = time.perf_counter() - t0
    size, blocks = tr.rt_encode_size(fmt, w, h)
    assert len(out) == size and blocks == ((w + 3) // 4) * ((h + 3) // 4)
    rec = {"kind": "rt", "format": fmt, "flags": flags, "image": img, "backend": backend, "bytes": len(out), "secs": round(secs, 4)}
    rgba = src if src.shape[-1] == 4 else np.concatenate([src, np.full((h, w, 1), 255, np.uint8)], -1)
    if fmt == "bc1":
        rec["psnr_rgb"] = psnr(*masked_rgb(src, decode_bc1(out, w, h)))
    elif fmt == "bc3":
        rec["psnr_rgb"] = psnr(*masked_rgb(src, decode_bc1(bytes(np.frombuffer(out, np.uint8).reshape(-1, 16)[:, 8:]), w, h, True)))
        rec["psnr_a"] = psnr(rgba[..., 3], decode_bc4(out, w, h, 16, 0))
    elif fmt == "bc4":
        rec["psnr_r"] = psnr(rgba[..., 0], decode_bc4(out, w, h))
    elif fmt == "bc5":   # packs R and G
        rec["psnr_r"] = psnr(rgba[..., 0], decode_bc4(out, w, h, 16, 0))
        rec["psnr_g"] = psnr(rgba[..., 1], decode_bc4(out, w, h, 16, 8))
    for k in ("psnr_rgb", "psnr_a", "psnr_r", "psnr_g"):
        if k in rec:
            rec[k] = round(rec[k], 2)
    RECORDS.append(rec)
    keep("rt", f"{fmt}/{flags}/{img}", backend, out)
    # The same call twice gives the same bytes
    assert tr.rt_encode(src, fmt, flags=RT_FLAGS[flags]) == out
    if img not in TOUGH:
        for k in ("psnr_rgb", "psnr_r", "psnr_g"):
            if k in rec:
                assert rec[k] >= 30, f"{k} {rec[k]}"
        if "psnr_a" in rec:
            assert rec["psnr_a"] >= 35, f"psnr_a {rec['psnr_a']}"


@pytest.mark.parametrize("backend", BACKENDS)
def test_rt_encode_variants(coders, backend):
    """Gray and gray+alpha inputs, swizzles, the "two ETC1s" encoder, non-multiple-of-4 sizes."""
    _, tr = coders[backend]
    src = image("bicycle_alpha")
    gray = np.ascontiguousarray(src[..., 1])
    odd = np.ascontiguousarray(src[:61, :37])
    res = {
        "bc4_gray": tr.rt_encode(gray, "bc4"),
        "bc5_gray_alpha": tr.rt_encode(np.ascontiguousarray(src[..., [1, 3]]), "bc5", swizzle="raba"),
        "bc7_swizzle_bgra": tr.rt_encode(src, "bc7", swizzle="bgra"),
        "bc1_odd": tr.rt_encode(odd, "bc1"),
        "astc_odd_hq": tr.rt_encode(odd, "astc", flags=RTEncodeFlags.HIGH_QUALITY),
    }
    assert res["bc4_gray"] == tr.rt_encode(src, "bc4", swizzle="gggg")
    assert len(res["bc1_odd"]) == ((61 + 3) // 4) * ((37 + 3) // 4) * 8
    rgb, alpha = tr.rt_encode_etc1_rgb_a(src)
    assert rgb == tr.rt_encode(src, "etc1") and alpha == tr.rt_encode(src, "etc1", swizzle="aaaa")
    res["etc1_rgb_a"] = rgb + alpha
    for k, v in res.items():
        keep("rt_variant", k, backend, v)


# --------------------------------------------------------------------------------------------------------------------------------
# Standard ASTC HDR 5x4-12x12 KTX2 (KTX2-read-only; the encoder can't make them): a KTX2 built here from HDR void extent blocks
# (each block one constant color), transcoded to its 5 targets (the copy, BC6H with and without HIGH_QUALITY, RGBA/RGB half, RGB 9E5).
# One recorded output per block size (every target concatenated): NATIVE and WASM must be identical.
# --------------------------------------------------------------------------------------------------------------------------------
ASTC_HDR_WXH = [(5, 4), (5, 5), (6, 5), (8, 5), (8, 6), (10, 5), (10, 6), (8, 8), (10, 8), (10, 10), (12, 10), (12, 12)]   # = 42..53
VK_ASTC_SFLOAT_ORDER = [(4, 4), (5, 4), (5, 5), (6, 5), (6, 6), (8, 5), (8, 6), (8, 8), (10, 5), (10, 6), (10, 8), (10, 10), (12, 10),
                        (12, 12)]   # vkFormat 1000066000 + index


def std_astc_hdr_ktx2(w, h, bw, bh, seed):
    nb = ((w + bw - 1) // bw) * ((h + bh - 1) // bh)
    blocks, x = bytearray(), seed
    for _ in range(nb):
        rgb = []
        for _c in range(3):
            x = (x * 1664525 + 1013904223) & 0xFFFFFFFF
            rgb.append(0x2000 + ((x >> 16) % 0x4800))
        blocks += bytes([0xFC] + [0xFF] * 7) + struct.pack("<4H", *rgb, 0x3C00)
    dfd = struct.pack("<IIHHBBBBBBBB8B", 44, 0, 2, 40, 162, 1, 1, 0, bw - 1, bh - 1, 0, 0, 16, 0, 0, 0, 0, 0, 0, 0)
    dfd += struct.pack("<HBBIII", 0, 127, 0xC0, 0, 0xBF800000, 0x3F800000)
    hdr = b"\xabKTX 20\xbb\r\n\x1a\n" + struct.pack("<9I", 1000066000 + VK_ASTC_SFLOAT_ORDER.index((bw, bh)), 1, w, h, 0, 0, 1, 1, 0)
    hdr += struct.pack("<IIIIQQ", 104, 44, 0, 0, 0, 0) + struct.pack("<QQQ", 160, len(blocks), len(blocks))
    f = hdr + dfd
    return f + bytes(160 - len(f)) + bytes(blocks), bytes(blocks)


@pytest.mark.parametrize("backend", BACKENDS)
def test_std_astc_hdr_wxh(coders, backend):
    _, tr = coders[backend]
    for i, (bw, bh) in enumerate(ASTC_HDR_WXH):
        w, h = 4 * bw + 3, 3 * bh + 2
        data, blocks = std_astc_hdr_ktx2(w, h, bw, bh, seed=i + 1)
        native = T(42 + i)
        with tr.open(data) as k:
            assert tr.get_basis_tex_format(k) == 42 + i
            assert set(tr.get_supported_formats(k)) == {native, T.TF_BC6H, T.TF_RGBA_HALF, T.TF_RGB_HALF, T.TF_RGB_9E5}
            out = []
            for t, flags in ((native, 0), (T.TF_BC6H, 0), (T.TF_BC6H, TDF.HIGH_QUALITY), (T.TF_RGBA_HALF, 0), (T.TF_RGB_HALF, 0),
                             (T.TF_RGB_9E5, 0)):
                out.append(tr.transcode_tfmt_handle(k, t, decode_flags=flags))
        assert out[0] == blocks
        assert len(out[1]) == len(out[2]) == ((w + 3) // 4) * ((h + 3) // 4) * 16
        assert len(out[3]) == w * h * 8 and len(out[4]) == w * h * 6 and len(out[5]) == w * h * 4
        keep("astc_hdr_wxh", f"{bw}x{bh}", backend, b"".join(out))
        RECORDS.append({"kind": "astc_hdr_wxh", "backend": backend, "size": f"{bw}x{bh}", "image": f"{w}x{h}", "bytes": sum(map(len, out))})


# --------------------------------------------------------------------------------------------------------------------------------
# Errors and the cross-backend check (keep these last: the check needs the outputs above)
# --------------------------------------------------------------------------------------------------------------------------------
@pytest.mark.parametrize("backend", BACKENDS)
def test_errors(coders, backend):
    enc, tr = coders[backend]
    with pytest.raises(BasisuError):
        tr.open(b"not a ktx2 file at all")
    with pytest.raises(ValueError):
        tr.rt_encode(image("kodim03"), "pvrtc1")
    with pytest.raises(TypeError):
        enc.compress(image("kodim03"), F.cETC1S)   # format is keyword-only
    with pytest.raises(ValueError):
        enc.compress(image("kodim03"), format=F.cXUBC7, lrdo_level=101)


def test_native_vs_wasm():
    """NATIVE and WASM: byte-identical output, or the same quality and bitrate (within MAX_PSNR_DIFF / MAX_LOG2_DIFF and MAX_BPP_DIFF)."""
    assert OUTPUTS, "no outputs recorded (run the whole file)"
    both = {k: v for k, v in OUTPUTS.items() if len(v) == 2}
    identical, within, bad = [], [], []
    for key, v in sorted(both.items()):
        (n, mn, px), (w, mw, _) = v["native"], v["wasm"]
        name = f"{key[0]}:{key[1]}"
        if n == w:
            identical.append(name)
            continue
        if mn is None:
            bad.append({"case": name, "why": "no quality metric: must be identical"})
            continue
        dbpp = (len(w) - len(n)) * 8 / px
        dq = mw - mn
        tol = MAX_LOG2_DIFF if key[0] == "hdr" else MAX_PSNR_DIFF
        rec = {"case": name, "native_bytes": len(n), "wasm_bytes": len(w), "d_bpp": round(dbpp, 4),
               ("d_log2_rmse" if key[0] == "hdr" else "d_psnr"): round(dq, 3)}
        (within if (abs(dbpp) <= MAX_BPP_DIFF and abs(dq) <= tol) else bad).append(rec)
    RECORDS.append({"kind": "native_vs_wasm", "compared": len(both), "identical": len(identical), "within_tolerance": within,
                    "different": bad})
    assert not bad, f"{len(bad)} of {len(both)} outputs differ between NATIVE and WASM: {bad[:20]}"
