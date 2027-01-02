# Real-time raster encoding tests: Transcoder.rt_encode() / rt_encode_etc1_rgb_a() / rt_encode_is_format_supported() (basist::
# basisu_rt_encode_image() through the C API's bt_rt_encode_*), on both backends.
#
# A backend whose library predates real-time encoding skips the per-backend tests (rt_or_skip(); a backend in BASISU_PY_REQUIRE_BACKENDS fails them). Tests that deliberately pass
# caller errors to the library are skipped with BASISU_PY_DEBUG_MODULE=1 (the Debug module guard run: a Debug library asserts on
# caller errors, so a clean run of this file with a Debug native module shows that the Python checks catch all of them).
# BASISU_EXE=<path to the basisu tool> enables the byte-exact comparison against the tool's -rt_encode output.
import os
import re
import shutil
import subprocess
import threading

import numpy as np
import pytest

from basisu_py import BasisOption, RTEncodeBC7F as B7, RTEncodeFlags as RF, Transcoder, TranscoderTextureFormat as TF
from basisu_py.transcoder import RT_ENCODE_FORMATS, TranscoderBackend, _rt_check_size, _rt_native_pitch

from tests import rt_ref
from tests.conftest import REPO, get_backend, log, missing_env_file, skip_predates
from tests.helpers import make_natural, make_swirl

ETC1X2 = "etc1x2"   # rt_encode_etc1_rgb_a() (the two planes concatenated)
RT_TARGETS = list(RT_ENCODE_FORMATS)
ALL_TARGETS = RT_TARGETS + [ETC1X2]
NAMES = {TF.TF_BC1_RGB: "bc1", TF.TF_BC2_RGBA: "bc2", TF.TF_BC3_RGBA: "bc3", TF.TF_BC4_R: "bc4", TF.TF_BC5_RG: "bc5", TF.TF_BC7_RGBA: "bc7",
         TF.TF_ETC1_RGB: "etc1", TF.TF_ETC2_RGB: "etc2_rgb", TF.TF_ETC2_RGBA: "etc2_rgba", TF.TF_ASTC_LDR_4X4_RGBA: "astc4x4",
         TF.TF_ETC2_EAC_R11: "eac_r11", TF.TF_ETC2_EAC_RG11: "eac_rg11", ETC1X2: "etc1x2"}
BPB = {t: (16 if t in (TF.TF_BC2_RGBA, TF.TF_BC3_RGBA, TF.TF_BC5_RG, TF.TF_BC7_RGBA, TF.TF_ETC2_RGBA, TF.TF_ASTC_LDR_4X4_RGBA, TF.TF_ETC2_EAC_RG11) else 8)
       for t in RT_TARGETS}
IDS = [NAMES[t] for t in ALL_TARGETS]


def debug_module():
    return os.environ.get("BASISU_PY_DEBUG_MODULE", "") not in ("", "0")


def rt_or_skip(tr):
    if not tr.rt_encode_is_format_supported(TF.TF_BC7_RGBA):
        skip_predates(tr.backend_name, f"{tr.backend_name} backend predates rt_encode (or was built without XUASTC)")
    return tr


@pytest.fixture
def rt(transcoder):
    return rt_or_skip(transcoder)


def enc(tr, img, t, **kw):
    """rt_encode(), or for ETC1X2 rt_encode_etc1_rgb_a()'s two planes concatenated."""
    if t == ETC1X2:
        r, a = tr.rt_encode_etc1_rgb_a(img, **kw)
        assert len(r) == len(a)
        return r + a
    return tr.rt_encode(img, t, **kw)


def make_rgba(w, h):
    """make_natural() with a varying alpha channel (HxWx4 uint8)."""
    img = make_natural(w, h)
    img[..., 3] = make_swirl(w, h, alpha=True)[..., 3]
    return img


def stress_image(name):
    """test_files/tough.png (RGB) or bicycle_alpha.qoi (RGBA) as a uint8 array; skip if missing or unreadable (QOI: Pillow 9.5+)."""
    p = REPO / "test_files" / name
    if not p.exists():
        missing_env_file("BASISU_PY_REPO_DIR", f"{p} not found")
    try:
        from PIL import Image
        with Image.open(p) as im:
            im = im.convert("RGBA" if ("A" in im.mode or im.mode == "P") else "RGB")
            return np.array(im)
    except Exception as e:  # noqa: BLE001
        pytest.skip(f"can't load {p}: {e}")


def blocks(data, bpb):
    return np.frombuffer(data, np.uint8).reshape(-1, bpb)


# ---------------------------------------------------------------------------
# 7.1 Basics
# ---------------------------------------------------------------------------
def test_supported_targets(rt):
    for t in range(TF.TOTAL):
        assert rt.rt_encode_is_format_supported(t) == (t in RT_TARGETS), rt.tfmt_name(t)
    for v in (TF.TOTAL, -1, 10 ** 6, 2 ** 32 + TF.TF_BC7_RGBA, True, None, 1.5, "bogus", b"bc7", [6]):
        assert rt.rt_encode_is_format_supported(v) is False, repr(v)
    assert rt.rt_encode_is_format_supported(np.int32(TF.TF_BC7_RGBA)) is True
    for name, t in (("bc7", TF.TF_BC7_RGBA), ("bc2", TF.TF_BC2_RGBA), (" BC2 ", TF.TF_BC2_RGBA), ("ETC2_RGB", TF.TF_ETC2_RGB),
                    ("astc4x4", TF.TF_ASTC_LDR_4X4_RGBA), (" BC1 ", TF.TF_BC1_RGB), ("astc", TF.TF_ASTC_LDR_4X4_RGBA),
                    ("etc2", TF.TF_ETC2_RGBA), ("EAC_RG11", TF.TF_ETC2_EAC_RG11), ("etc2_eac_r11", TF.TF_ETC2_EAC_R11)):
        assert rt.rt_encode_is_format_supported(name), name
    img = make_rgba(9, 7)
    for t in RT_TARGETS:
        assert rt.rt_encode(img, NAMES[t]) == rt.rt_encode(img, t) == rt.rt_encode(img, np.uint8(t))


@pytest.mark.parametrize("w,h", [(1, 1), (4, 4), (5, 3), (17, 9), (64, 64)])
def test_output_size_and_layout(rt, w, h):
    img = make_rgba(64, 64)[:h, :w]
    for t in ALL_TARGETS:
        tt = TF.TF_ETC1_RGB if t == ETC1X2 else t
        out = enc(rt, img, t)
        size = rt.basis_compute_transcoded_image_size_in_bytes(tt, w, h)
        assert type(out) is bytes
        assert len(out) == size * (2 if t == ETC1X2 else 1) == ((w + 3) // 4) * ((h + 3) // 4) * BPB[tt] * (2 if t == ETC1X2 else 1)
        assert enc(rt, img, t) == out
        assert rt.rt_encode_size(tt, w, h) == (size, size // BPB[tt])


def test_etc1_rgb_a_returns_a_pair(rt):
    img = make_rgba(13, 9)
    res = rt.rt_encode_etc1_rgb_a(img)
    assert isinstance(res, tuple) and len(res) == 2 and all(type(p) is bytes for p in res)


# ---------------------------------------------------------------------------
# 7.2 Native == WASM, byte-identical
# ---------------------------------------------------------------------------
def both_backends():
    n = rt_or_skip(get_backend("tr", "native"))
    w = rt_or_skip(get_backend("tr", "wasm"))
    return n, w


FLAG_SETS = [0, RF.HIGH_QUALITY, RF.HIGH_QUALITY | RF.BC1_HIGHER_QUALITY | RF.BC7_EXACT_OPAQUE_ALPHA, RF.NO_FULL_ETC2_ENCODER]
PRESETS = [B7.DEFAULT_FASTEST, B7.DEFAULT_FASTER, B7.DEFAULT_FAST, B7.DEFAULT, B7.DEFAULT_PARTIALLY_ANALYTICAL]


def comps_views(img4):
    """The 1-4 component versions of an HxWx4 image: HxW gray, HxWx2 gray + alpha, HxWx3 RGB, HxWx4 RGBA."""
    return [img4[..., 0], img4[..., [0, 3]], img4[..., :3], img4]


@pytest.mark.parametrize("t", ALL_TARGETS, ids=IDS)
def test_rt_native_wasm_identical(t):
    n, w = both_backends()
    for (iw, ih) in ((67, 45), (128, 96)):
        img4 = make_rgba(iw, ih)
        for flags in FLAG_SETS:
            for img in comps_views(img4):
                a, b = enc(n, img, t, flags=flags), enc(w, img, t, flags=flags)
                assert a == b, f"{NAMES[t]} {iw}x{ih} {img.shape} flags {flags}: native != WASM"
        for swz in ("bgra", "rrra"):
            assert enc(n, img4, t, swizzle=swz) == enc(w, img4, t, swizzle=swz)
    if t in (TF.TF_BC7_RGBA, TF.TF_ASTC_LDR_4X4_RGBA):
        key = "bc7f_flags" if t == TF.TF_BC7_RGBA else "astc_bc7f_flags"
        img4 = make_rgba(67, 45)
        for p in PRESETS + [B7.DEFAULT | B7.EXACT_OPAQUE_ALPHA, B7.DEFAULT_PARTIALLY_ANALYTICAL | B7.NON_ANALYTICAL_RGB]:
            for flags in (0, RF.HIGH_QUALITY):
                assert n.rt_encode(img4, t, flags=flags, **{key: p}) == w.rt_encode(img4, t, flags=flags, **{key: p}), f"{key} {p}"


# A few targets only: the WASM backend's memory copies are slow for these sizes (~30 s budget for the file on WASM).
STRESS_TARGETS = [TF.TF_BC1_RGB, TF.TF_BC7_RGBA, TF.TF_ETC2_RGBA, TF.TF_ASTC_LDR_4X4_RGBA, TF.TF_ETC2_EAC_RG11]


@pytest.mark.parametrize("name", ["tough.png", "bicycle_alpha.qoi"])
def test_rt_native_wasm_identical_stress_images(name):
    n, w = both_backends()
    img = stress_image(name)
    for t in STRESS_TARGETS + ([ETC1X2] if img.shape[2] == 4 else []):
        for flags in (0, RF.HIGH_QUALITY):
            assert enc(n, img, t, flags=flags) == enc(w, img, t, flags=flags), f"{name} {NAMES[t]} flags {flags}: native != WASM"


# ---------------------------------------------------------------------------
# 7.3 Threading
# ---------------------------------------------------------------------------
def test_rt_job_pool():
    n = rt_or_skip(get_backend("tr", "native"))
    if not n.is_job_pool_supported():
        pytest.skip("the native backend has no job pool")
    assert n.get_job_pool_threads() == 0
    # 1030x517: 258x130 = 33540 blocks; 256x128: 2048 blocks (images of 1024+ blocks are split into bands)
    imgs = [make_rgba(1030, 517), make_rgba(256, 128)]
    serial = {(i, t): enc(n, img, t) for i, img in enumerate(imgs) for t in ALL_TARGETS}
    for threads in (1, 3, 7):
        assert n.set_job_pool_threads(threads)
        try:
            assert n.get_job_pool_threads() == threads
            for (i, t), ref in serial.items():
                assert enc(n, imgs[i], t) == ref, f"{NAMES[t]} image {i}, {threads} threads"
                assert enc(n, imgs[i], t, flags=RF.ALLOW_JOB_POOL) == ref
        finally:
            assert n.set_job_pool_threads(0)
    assert n.get_job_pool_threads() == 0


def test_rt_pool_flag_passed(rt, monkeypatch):
    # While a pool is set, rt_encode() passes RTEncodeFlags.ALLOW_JOB_POOL (4), not TranscodeDecodeFlags.ALLOW_JOB_POOL (2048).
    seen = []
    for name in ("rt_encode_image", "rt_encode_image_etc1_rgb_a"):
        orig = getattr(rt._backend, name)
        flags_arg = 8 if name == "rt_encode_image" else 9

        def rec(*args, _orig=orig, _i=flags_arg):
            seen.append(args[_i])
            return _orig(*args)
        monkeypatch.setattr(rt._backend, name, rec)
    img = make_rgba(16, 8)
    ref = (rt.rt_encode(img, TF.TF_BC7_RGBA, flags=RF.HIGH_QUALITY), rt.rt_encode_etc1_rgb_a(img))
    assert seen == [RF.HIGH_QUALITY, 0]
    monkeypatch.setattr(rt, "get_job_pool_threads", lambda: 2)   # as if a pool were set (the WASM backend can't have one)
    seen.clear()
    assert (rt.rt_encode(img, TF.TF_BC7_RGBA, flags=RF.HIGH_QUALITY), rt.rt_encode_etc1_rgb_a(img)) == ref
    assert seen == [RF.HIGH_QUALITY | RF.ALLOW_JOB_POOL, RF.ALLOW_JOB_POOL]


def test_rt_wasm_no_pool(monkeypatch):
    w = rt_or_skip(get_backend("tr", "wasm"))
    img = make_rgba(67, 45)
    for t in ALL_TARGETS:
        assert enc(w, img, t, flags=RF.ALLOW_JOB_POOL) == enc(w, img, t)
    assert not w.is_job_pool_supported()
    calls = []
    real = w._backend.set_job_pool_threads
    monkeypatch.setattr(w._backend, "set_job_pool_threads", lambda n: (calls.append(n), real(n))[1])
    assert not w.set_job_pool_threads(2)   # no pool support: False from Python (the library isn't called: a caller error there)
    assert calls == []
    assert w.get_job_pool_threads() == 0


@pytest.mark.parametrize("use_pool", [False, True], ids=["serial", "pool"])
def test_rt_python_threads(use_pool):
    # The native encode releases the GIL: several Python threads encoding at once (one Transcoder) give the serial output.
    n = rt_or_skip(get_backend("tr", "native"))
    if use_pool and not n.is_job_pool_supported():
        pytest.skip("the native backend has no job pool")
    img = make_rgba(1030, 517)
    targets = [TF.TF_BC7_RGBA, TF.TF_ETC2_RGBA, TF.TF_ASTC_LDR_4X4_RGBA, ETC1X2]
    ref = {t: enc(n, img, t) for t in targets}
    results, errors = {}, []

    def work(i):
        try:
            for t in targets:
                results[(i, t)] = enc(n, img, t)
        except BaseException as e:  # noqa: BLE001 - reported below
            errors.append(e)

    if use_pool:
        assert n.set_job_pool_threads(3)
    try:
        threads = [threading.Thread(target=work, args=(i,)) for i in range(4)]
        for th in threads:
            th.start()
        for th in threads:
            th.join()
    finally:
        if use_pool:
            assert n.set_job_pool_threads(0)
    assert not errors, errors
    for (i, t), out in results.items():
        assert out == ref[t], f"thread {i} {NAMES[t]}"
    assert len(results) == 4 * len(targets)


# ---------------------------------------------------------------------------
# 7.4 Edge sizes and padding: sizes that aren't multiples of 4 are padded by replicating the last column/row
# ---------------------------------------------------------------------------
def test_rt_edge_padding(rt):
    big = make_rgba(260, 12)
    for (w, h) in ((1, 1), (1, 7), (7, 1), (2, 2), (3, 5), (4, 4), (5, 5), (4, 9), (17, 9), (257, 3)):
        img = np.ascontiguousarray(big[:h, :w])
        padded = np.pad(img, ((0, (-h) % 4), (0, (-w) % 4), (0, 0)), mode="edge")
        for t in ALL_TARGETS:
            assert enc(rt, img, t) == enc(rt, padded, t), f"{NAMES[t]} {w}x{h}"
            if t in (TF.TF_BC4_R, TF.TF_ETC1_RGB):
                assert enc(rt, img[..., 0], t) == enc(rt, padded[..., 0], t)


# ---------------------------------------------------------------------------
# 7.5 Component counts and swizzles
# ---------------------------------------------------------------------------
def test_rt_components_and_swizzles(rt):
    img4 = make_rgba(37, 21)
    g, a = img4[..., 0], img4[..., 3]
    full = np.full_like(g, 255)
    for t in ALL_TARGETS:
        e = lambda im, **kw: enc(rt, im, t, **kw)  # noqa: E731
        # expansion: 1 = g,g,g,255; 2 = g,g,g,a; 3 = r,g,b,255
        # With explicit swizzle="rgba", 2-component input always expands to g,g,g,a; with default swizzle=None,
        # BC5/EAC RG11 store gray and alpha (same as swizzle="raba"), while all other targets still match g,g,g,a.
        assert e(g) == e(g[..., None]) == e(np.stack([g, g, g, full], axis=-1)), NAMES[t]
        ga2 = np.stack([g, a], axis=-1)
        ga4 = np.stack([g, g, g, a], axis=-1)
        assert e(ga2, swizzle="rgba") == e(ga4), NAMES[t]
        if t in (TF.TF_BC5_RG, TF.TF_ETC2_EAC_RG11):
            assert e(ga2) == e(ga4, swizzle="raba") == e(ga2, swizzle="raba"), NAMES[t]
            assert e(ga2) != e(ga2, swizzle="rgba"), NAMES[t]
        else:
            assert e(ga2) == e(ga4), NAMES[t]
        assert e(img4[..., :3]) == e(np.dstack([img4[..., :3], full])), NAMES[t]
        # the swizzle: out[i] = rgba[s[i]]
        for s in ("rgba", "bgra", "rrra", "aaaa", "rgbg", "0123", "3210"):
            perm = ["rgba0123".index(c) % 4 for c in s]
            assert e(img4, swizzle=s) == e(np.ascontiguousarray(img4[..., perm])), f"{NAMES[t]} {s}"
        assert e(img4, swizzle=[2, 1, 0, 3]) == e(img4, swizzle=(np.int64(2), np.uint8(1), 0, 3)) == e(img4, swizzle="bgra")
        assert e(img4, swizzle=np.array([2, 1, 0, 3])) == e(img4, swizzle="bgra")
        assert e(img4, swizzle=None) == e(img4) == e(img4, swizzle="rgba")
        # the swizzle is applied after the expansion: a 1 component image's A is 255
        assert e(g, swizzle="aaaa") == e(np.full((21, 37, 4), 255, np.uint8)), NAMES[t]
    # BC5 / EAC RG11: 3/4-comp default is R,G; 2-comp default (swizzle=None) stores gray and alpha (same as swizzle="raba");
    # explicit swizzle="rgba" on 2-comp overrides the default to (gray, gray).
    rg = np.ascontiguousarray(img4[..., :2])
    ra = np.ascontiguousarray(img4[..., [0, 3]])
    for t in (TF.TF_BC5_RG, TF.TF_ETC2_EAC_RG11):
        assert rt.rt_encode(img4, t) == rt.rt_encode(img4[..., :3], t) == rt.rt_encode(rg, t) == rt.rt_encode(rg, t, swizzle="raba")
        assert rt.rt_encode(ra, t) == rt.rt_encode(ra, t, swizzle="raba") == rt.rt_encode(img4, t, swizzle="raba") == rt.rt_encode(img4, t, swizzle="rabg")
        assert rt.rt_encode(ra, t) != rt.rt_encode(ra, t, swizzle="rgba")
        assert rt.rt_encode(img4, t) != rt.rt_encode(img4, t, swizzle="raba")
    # "two ETC1s" == ETC1 of the swizzled RGB and ETC1 of the swizzled A as gray
    for s in (None, "bgra", "rgbr"):
        s3 = "a" if s is None else s[3]
        assert rt.rt_encode_etc1_rgb_a(img4, swizzle=s) == (rt.rt_encode(img4, TF.TF_ETC1_RGB, swizzle=s),
                                                            rt.rt_encode(img4, TF.TF_ETC1_RGB, swizzle=s3 * 4)), s


# ---------------------------------------------------------------------------
# 7.6 Flags, each isolated
# ---------------------------------------------------------------------------
def test_rt_flags_isolated(rt):
    img = make_rgba(67, 45)
    opaque = make_natural(67, 45)
    base = {t: enc(rt, img, t) for t in ALL_TARGETS}

    def changed(flags, im=img, ref=base, **kw):
        return {t for t in ALL_TARGETS if (enc(rt, im, t, flags=flags) if not kw or t == ETC1X2 else enc(rt, im, t, flags=flags, **kw)) != ref[t]}

    # NO_FULL_ETC2_ENCODER: ETC2 RGB == ETC1, ETC2 RGBA's color half == ETC1; nothing else changes
    assert rt.rt_encode(img, TF.TF_ETC2_RGB, flags=RF.NO_FULL_ETC2_ENCODER) == base[TF.TF_ETC1_RGB]
    etc2a = blocks(rt.rt_encode(img, TF.TF_ETC2_RGBA, flags=RF.NO_FULL_ETC2_ENCODER), 16)
    assert etc2a[:, 8:].tobytes() == base[TF.TF_ETC1_RGB]
    assert changed(RF.NO_FULL_ETC2_ENCODER) <= {TF.TF_ETC2_RGB, TF.TF_ETC2_RGBA}
    assert changed(RF.NO_FULL_ETC2_ENCODER) == {TF.TF_ETC2_RGB, TF.TF_ETC2_RGBA}

    # HIGH_QUALITY: BC1 HQ, BC7 partially analytical, etc2f HQ, 16-table EAC; not ASTC, ETC1, BC4, BC5
    hq = changed(RF.HIGH_QUALITY)
    assert not (hq & {TF.TF_ASTC_LDR_4X4_RGBA, TF.TF_ETC1_RGB, ETC1X2, TF.TF_BC4_R, TF.TF_BC5_RG}), hq
    assert {TF.TF_BC1_RGB, TF.TF_BC7_RGBA, TF.TF_ETC2_RGB, TF.TF_ETC2_EAC_R11} <= hq, hq

    # BC1_HIGHER_QUALITY: only BC1, BC2's color half, and BC3's color half
    bc1hq = changed(RF.BC1_HIGHER_QUALITY)
    assert bc1hq == {TF.TF_BC1_RGB, TF.TF_BC2_RGBA, TF.TF_BC3_RGBA}, bc1hq
    bc2 = blocks(rt.rt_encode(img, TF.TF_BC2_RGBA, flags=RF.BC1_HIGHER_QUALITY), 16)
    assert bc2[:, :8].tobytes() == blocks(base[TF.TF_BC2_RGBA], 16)[:, :8].tobytes()
    bc3 = blocks(rt.rt_encode(img, TF.TF_BC3_RGBA, flags=RF.BC1_HIGHER_QUALITY), 16)
    assert bc3[:, :8].tobytes() == blocks(base[TF.TF_BC3_RGBA], 16)[:, :8].tobytes()

    # BC7_EXACT_OPAQUE_ALPHA: only BC7 (on an opaque image), a no-op with the FASTEST/FASTER/FAST presets
    obase = {t: enc(rt, opaque, t) for t in ALL_TARGETS}
    assert changed(RF.BC7_EXACT_OPAQUE_ALPHA, opaque, obase) == {TF.TF_BC7_RGBA}
    for p in (B7.DEFAULT_FASTEST, B7.DEFAULT_FASTER, B7.DEFAULT_FAST):
        assert rt.rt_encode(opaque, TF.TF_BC7_RGBA, bc7f_flags=p, flags=RF.BC7_EXACT_OPAQUE_ALPHA) == \
            rt.rt_encode(opaque, TF.TF_BC7_RGBA, bc7f_flags=p), p
    # ... and it's the EXACT_OPAQUE_ALPHA bc7f bit
    assert rt.rt_encode(opaque, TF.TF_BC7_RGBA, flags=RF.BC7_EXACT_OPAQUE_ALPHA) == \
        rt.rt_encode(opaque, TF.TF_BC7_RGBA, bc7f_flags=B7.DEFAULT | B7.EXACT_OPAQUE_ALPHA)

    # bc7f_flags: the defaults, and they only affect BC7 (astc_bc7f_flags: only ASTC)
    assert rt.rt_encode(img, TF.TF_BC7_RGBA, bc7f_flags=B7.DEFAULT) == base[TF.TF_BC7_RGBA]
    assert rt.rt_encode(img, TF.TF_BC7_RGBA, flags=RF.HIGH_QUALITY, bc7f_flags=B7.DEFAULT_PARTIALLY_ANALYTICAL) == \
        rt.rt_encode(img, TF.TF_BC7_RGBA, flags=RF.HIGH_QUALITY)
    assert rt.rt_encode(img, TF.TF_ASTC_LDR_4X4_RGBA, astc_bc7f_flags=B7.DEFAULT) == base[TF.TF_ASTC_LDR_4X4_RGBA]
    assert changed(0, bc7f_flags=B7.DEFAULT_FASTEST) == {TF.TF_BC7_RGBA}
    assert changed(0, astc_bc7f_flags=B7.DEFAULT_FASTEST) == {TF.TF_ASTC_LDR_4X4_RGBA}


@pytest.mark.parametrize("flags", [0, RF.HIGH_QUALITY], ids=["default", "hq"])
def test_rt_decompositions(rt, flags):
    # Two-half formats == their halves' single-channel encodes (BC3 = BC4(A) + BC1, BC5 = BC4(R) + BC4(G), EAC RG11 = R11(R) + R11(G),
    # ETC2 RGBA = R11(A) + ETC2 RGB). With HIGH_QUALITY on both sides (R11 alone and ETC2 RGBA's alpha both use the 16-table EAC encoder).
    img = make_rgba(67, 45)
    e = lambda t, **kw: rt.rt_encode(img, t, flags=flags, **kw)  # noqa: E731
    halves = lambda t, **kw: (blocks(e(t, **kw), 16)[:, :8].tobytes(), blocks(e(t, **kw), 16)[:, 8:].tobytes())  # noqa: E731
    assert halves(TF.TF_BC2_RGBA)[1] == e(TF.TF_BC1_RGB)
    assert halves(TF.TF_BC3_RGBA) == (e(TF.TF_BC4_R, swizzle="aaaa"), e(TF.TF_BC1_RGB))
    assert halves(TF.TF_BC5_RG) == (e(TF.TF_BC4_R), e(TF.TF_BC4_R, swizzle="gggg"))
    assert halves(TF.TF_ETC2_EAC_RG11) == (e(TF.TF_ETC2_EAC_R11), e(TF.TF_ETC2_EAC_R11, swizzle="gggg"))
    assert halves(TF.TF_BC5_RG, swizzle="raba") == (e(TF.TF_BC4_R), e(TF.TF_BC4_R, swizzle="aaaa"))
    assert halves(TF.TF_ETC2_EAC_RG11, swizzle="raba") == (e(TF.TF_ETC2_EAC_R11), e(TF.TF_ETC2_EAC_R11, swizzle="aaaa"))
    assert halves(TF.TF_ETC2_RGBA) == (e(TF.TF_ETC2_EAC_R11, swizzle="aaaa"), e(TF.TF_ETC2_RGB))


# ---------------------------------------------------------------------------
# 7.7 Strides and non-contiguous input: each equals the contiguous copy's output
# ---------------------------------------------------------------------------
STRIDE_TARGETS = [TF.TF_BC1_RGB, TF.TF_BC4_R, TF.TF_BC7_RGBA, TF.TF_ETC2_RGBA, ETC1X2]


def test_rt_strides(rt):
    w, h = 29, 19
    big = make_rgba(64, 48)
    img4 = np.ascontiguousarray(big[3:3 + h, 5:5 + w])
    padded = np.zeros((h, w + 13, 4), np.uint8)
    padded[:, :w] = img4
    ro = img4.copy()
    ro.flags.writeable = False
    g_big = np.ascontiguousarray(big[..., 1])
    cases = [
        ("crop", big[3:3 + h, 5:5 + w]),
        ("row padded", padded[:, :w]),
        ("flipud", np.flipud(img4)),
        ("fliplr", np.fliplr(img4)),
        ("fortran", np.asfortranarray(img4)),
        ("rgb of rgba", img4[..., :3]),
        ("r+a of rgba", img4[..., [0, 3]]),
        ("strided channels", img4[..., 0:4:3]),
        ("read-only", ro),
        ("2-D row stride", g_big[::2, :w]),
        ("2-D pixel stride", g_big[:h, ::2]),
        ("2-D crop", g_big[3:3 + h, 5:5 + w]),
        ("1 row", big[7:8, :w]),
        ("1 column", big[:h, 9:10]),
        ("transposed", np.ascontiguousarray(img4.transpose(1, 0, 2)).transpose(1, 0, 2)),
    ]
    for name, view in cases:
        contig = np.ascontiguousarray(view)
        for t in STRIDE_TARGETS:
            assert enc(rt, view, t) == enc(rt, contig, t), f"{name} {NAMES[t]}"
    assert np.asarray(ro).flags.writeable is False   # not modified


def test_rt_native_pitch():
    # The native backend reads the array's memory directly (pitch = the row stride) only when each row's texels are contiguous.
    big = np.zeros((48, 64, 4), np.uint8)
    assert _rt_native_pitch(big, 64, 48, 4) == 256
    assert _rt_native_pitch(big[3:20, 5:30], 25, 17, 4) == 256
    assert _rt_native_pitch(big[::2], 64, 24, 4) == 512
    assert _rt_native_pitch(big[7:8], 64, 1, 4) == 0
    for view in (np.flipud(big), np.fliplr(big), np.asfortranarray(big), big[..., :3], big[..., [0, 3]], big[:, ::2]):
        assert _rt_native_pitch(view, view.shape[1], view.shape[0], view.shape[2]) is None
    g = np.zeros((48, 64), np.uint8)
    assert _rt_native_pitch(g, 64, 48, 1) == 64
    assert _rt_native_pitch(g[:, ::2], 32, 48, 1) is None
    assert _rt_native_pitch(np.zeros((48, 64, 1), np.uint8), 64, 48, 1) == 64


def test_rt_pillow_images(rt):
    Image = pytest.importorskip("PIL.Image")
    img4 = make_rgba(23, 17)
    for mode, arr in (("L", img4[..., 0]), ("LA", img4[..., [0, 3]]), ("RGB", img4[..., :3]), ("RGBA", img4)):
        pil = Image.fromarray(np.ascontiguousarray(arr))
        assert pil.mode == mode
        for t in (TF.TF_BC7_RGBA, TF.TF_BC4_R):
            assert rt.rt_encode(pil, t) == rt.rt_encode(np.asarray(pil), t) == rt.rt_encode(arr, t), mode
        assert rt.rt_encode_etc1_rgb_a(pil) == rt.rt_encode_etc1_rgb_a(arr)
    for mode in ("P", "I;16", "1", "F", "CMYK"):
        with pytest.raises(ValueError):
            rt.rt_encode(Image.new(mode, (8, 8)), TF.TF_BC7_RGBA)


# ---------------------------------------------------------------------------
# 7.8 Invalid inputs raise, and never reach the library
# ---------------------------------------------------------------------------
@pytest.fixture
def no_library(rt, monkeypatch):
    def fail(*args, **kw):
        pytest.fail("an invalid argument reached the library")
    monkeypatch.setattr(rt._backend, "rt_encode_image", fail)
    monkeypatch.setattr(rt._backend, "rt_encode_image_etc1_rgb_a", fail)
    return rt


def test_rt_invalid_inputs(no_library):
    tr = no_library
    img = make_rgba(8, 8)
    bc7 = TF.TF_BC7_RGBA

    def bad(exc, image=img, tfmt=bc7, **kw):
        with pytest.raises(exc):
            tr.rt_encode(image, tfmt, **kw)
        if tfmt == bc7 and not ({"bc7f_flags", "astc_bc7f_flags"} & set(kw)):
            with pytest.raises(exc):
                tr.rt_encode_etc1_rgb_a(image, **kw)

    for image in ([[1, 2], [3, 4]], b"\0" * 64, None, "img.png", memoryview(b"\0" * 64)):
        bad(TypeError, image=image)
    for dt in (np.float32, np.uint16, np.int8, np.bool_, np.int64):
        bad(ValueError, image=img.astype(dt))
    for shape in ((8,), (8, 8, 4, 1), (8, 8, 0), (8, 8, 5), (0, 8, 4), (8, 0, 4), (0, 8), (8, 0)):
        bad(ValueError, image=np.zeros(shape, np.uint8))
    for tfmt in (TF.TF_PVRTC1_4_RGB, TF.TF_RGBA32, TF.TF_BC6H, TF.TF_ASTC_LDR_6X6_RGBA, TF.TF_ASTC_HDR_4X4_RGBA, -1, TF.TOTAL, 2 ** 32 + 6,
                 "bogus", "etc1x2", "pvrtc1"):
        with pytest.raises(ValueError):
            tr.rt_encode(img, tfmt)
    for tfmt in (True, 1.0, None, [6], b"bc7"):
        with pytest.raises(TypeError):
            tr.rt_encode(img, tfmt)
    for flags in (32, 1 << 40, -1, RF.ALL + 1):
        bad(ValueError, flags=flags)
    for flags in (True, 1.0, None, "1"):
        bad(TypeError, flags=flags)
    for swz in ("rgb", "rgbx", "rgbaa", "", [0, 1, 2, 4], [0, 1, 2], [0, 1, 2, -1], [0, 1, 2, True], [0, 1, 2, 1.0],
                0x03020100, BasisOption.SWIZZLE_DEFAULT, 0, True, 1.5, np.uint32(0x03020100), np.uint32(BasisOption.SWIZZLE_DEFAULT), object()):
        bad(ValueError, swizzle=swz)
    for key in ("bc7f_flags", "astc_bc7f_flags"):
        for v in (0, B7.USE_3_SUBSETS_RGB, B7.NON_ANALYTICAL_RGB, B7.NON_ANALYTICAL_RGBA | B7.PARTIALLY_ANALYTICAL_RGB, 1 << 15, -1, 2 ** 32 + 255):
            bad(ValueError, **{key: v})
        for v in (True, 255.0, "255"):
            bad(TypeError, **{key: v})
    # the etc1x2 encoder doesn't take bc7f flags
    with pytest.raises(TypeError):
        tr.rt_encode_etc1_rgb_a(img, bc7f_flags=B7.DEFAULT)


def test_rt_size_limits(no_library):
    # Zero-stride views: huge shapes without the memory. The output size must fit in 32 bits (bytes and blocks).
    huge = np.lib.stride_tricks.as_strided(np.zeros(1, np.uint8), shape=(65536, 65536, 4), strides=(0, 0, 0))
    with pytest.raises(ValueError):
        no_library.rt_encode(huge, TF.TF_BC7_RGBA)        # 2^28 blocks of 16 bytes = 2^32 bytes
    with pytest.raises(ValueError):
        no_library.rt_encode_etc1_rgb_a(np.lib.stride_tricks.as_strided(np.zeros(1, np.uint8), shape=(131072, 65536), strides=(0, 0)))
    assert _rt_check_size(65536, 65532, 4, 16) == (65536 * 65532, 16384 * 16383)
    for (w, h, nc, bpb) in ((65536, 65536, 4, 16), (131072, 65536, 1, 8), (2 ** 32, 1, 1, 8), (1, 2 ** 32, 1, 8),
                            (2 ** 31, 1, 2, 8), (262144, 262144, 1, 8)):
        with pytest.raises(ValueError):
            _rt_check_size(w, h, nc, bpb)
    with pytest.raises(ValueError):
        no_library.rt_encode_size(TF.TF_BC7_RGBA, 65536, 65536)
    for wh in ((0, 4), (4, 0), (-1, 4), (4.0, 4), (True, 4)):
        with pytest.raises(ValueError):
            no_library.rt_encode_size(TF.TF_BC7_RGBA, *wh)


# ---------------------------------------------------------------------------
# 7.10 Older backend libraries degrade gracefully (no rt_encode: NotImplementedError, rt_encode_is_format_supported() False)
# ---------------------------------------------------------------------------
class _HiddenExports:
    """A WASM module's exports, minus some names (as if the module predated them)."""
    def __init__(self, exports, hidden):
        self._exports, self._hidden = exports, set(hidden)

    def __contains__(self, name):
        return (name not in self._hidden) and (name in self._exports)

    def __getitem__(self, name):
        if name in self._hidden:
            raise KeyError(name)
        return self._exports[name]


RT_EXPORTS = ("bt_rt_encode_is_format_supported", "bt_rt_encode_image", "bt_rt_encode_image_etc1_rgb_a")


def check_no_rt(tr):
    img = make_rgba(8, 8)
    assert tr.rt_encode_is_format_supported(TF.TF_BC7_RGBA) is False
    with pytest.raises(NotImplementedError):
        tr.rt_encode(img, TF.TF_BC7_RGBA)
    with pytest.raises(NotImplementedError):
        tr.rt_encode_etc1_rgb_a(img)
    with pytest.raises(RuntimeError):   # NotImplementedError is a RuntimeError
        tr.rt_encode(img, "bc1")


def test_rt_older_backend(transcoder, monkeypatch):
    tr = transcoder
    if tr.backend_name == "NATIVE":
        for name in ("rt_encode_is_format_supported", "rt_encode_image", "rt_encode_image_etc1_rgb_a"):
            monkeypatch.delattr(tr._backend, name, raising=False)
        check_no_rt(tr)
        assert Transcoder(backend=TranscoderBackend.NATIVE).backend_name == "NATIVE"   # _bind_backend() doesn't need them
        check_no_rt(Transcoder(backend=TranscoderBackend.NATIVE))
    else:
        w = tr._backend
        monkeypatch.setattr(w, "exports", _HiddenExports(w.exports, RT_EXPORTS))
        check_no_rt(tr)
        assert w.rt_encode_is_format_supported(TF.TF_BC7_RGBA) is None
        with pytest.raises(NotImplementedError):
            w.rt_encode_image(1, 4, 4, 4, 0, 1, 1, TF.TF_BC7_RGBA, 0, BasisOption.SWIZZLE_IDENTITY)
        with pytest.raises(NotImplementedError):
            w.rt_encode_image_etc1_rgb_a(1, 4, 4, 4, 0, 1, 1, 1, 1, 0, BasisOption.SWIZZLE_IDENTITY)
        monkeypatch.undo()
        # an export with an unexpected signature counts as missing
        monkeypatch.setattr(w, "_rt_bad_exports", {"bt_rt_encode_image"})
        check_no_rt(tr)
        monkeypatch.undo()
    # only the encode function missing (rt_encode_is_format_supported() can't promise what rt_encode() can't do)
    if tr.rt_encode_is_format_supported(TF.TF_BC7_RGBA):
        def no_fn(name):
            raise NotImplementedError(f"test: no {name}")
        monkeypatch.setattr(tr, "_rt_fn", no_fn)
        with pytest.raises(NotImplementedError):
            tr.rt_encode(make_rgba(8, 8), TF.TF_BC7_RGBA)


# ---------------------------------------------------------------------------
# 7.11 Reference checks: independent BC1/BC2/BC3/BC4/BC5 decoders, solid in = solid out, the basisu tool's output
# ---------------------------------------------------------------------------
# PSNR floors (dB) on make_rgba() / make_swirl() (131x97): measured 31.4-32.1 (BC1), 32.0-32.7 (BC2), 32.6-33.3 (BC3), 41.7-41.9 (BC4) and 44.2-44.4
# (BC5) dB, the same with and without HIGH_QUALITY / BC1_HIGHER_QUALITY within 0.3 dB.
PSNR_FLOORS = {TF.TF_BC1_RGB: 30.0, TF.TF_BC2_RGBA: 30.0, TF.TF_BC3_RGBA: 31.0, TF.TF_BC4_R: 40.0, TF.TF_BC5_RG: 42.0}


def decode(t, data, w, h):
    """The decoded packed channels (HxWxC uint8) of a BC1/BC2/BC3/BC4/BC5 output."""
    if t == TF.TF_BC1_RGB:
        return rt_ref.decode_bc1(data, w, h)
    if t == TF.TF_BC2_RGBA:
        return rt_ref.decode_bc2(data, w, h)
    if t == TF.TF_BC3_RGBA:
        return rt_ref.decode_bc3(data, w, h)
    if t == TF.TF_BC4_R:
        return rt_ref.decode_bc4(data, w, h)[..., None]
    return rt_ref.decode_bc5(data, w, h)


def packed(t, img4):
    """The channels t packs (after the identity swizzle): BC1 RGB, BC2/BC3 RGBA, BC4 R, BC5 R and G."""
    return {TF.TF_BC1_RGB: img4[..., :3], TF.TF_BC2_RGBA: img4, TF.TF_BC3_RGBA: img4, TF.TF_BC4_R: img4[..., :1], TF.TF_BC5_RG: img4[..., :2]}[t]


@pytest.mark.parametrize("image", ["natural", "swirl"])
def test_rt_reference_decode_psnr(rt, image):
    w, h = 131, 97
    img4 = make_rgba(w, h) if image == "natural" else make_swirl(w, h, alpha=True)
    for t, floor in PSNR_FLOORS.items():
        for flags in (0, RF.HIGH_QUALITY, RF.BC1_HIGHER_QUALITY):
            p = rt_ref.psnr(decode(t, rt.rt_encode(img4, t, flags=flags), w, h), packed(t, img4))
            log.info("rt_encode %s %s flags %d: %.2f dB", NAMES[t], image, flags, p)
            assert p >= floor, f"{NAMES[t]} {image} flags {flags}: {p:.2f} dB < {floor}"


SOLIDS = [(0, 0, 0, 255), (255, 255, 255, 255), (37, 201, 99, 180), (128, 128, 128, 0), (1, 254, 3, 77), (200, 16, 240, 255)]


def test_rt_solid_in_solid_out(rt):
    w, h = 13, 11
    for flags in (0, RF.HIGH_QUALITY):
        for c in SOLIDS:
            img = np.empty((h, w, 4), np.uint8)
            img[:] = c
            for t in ALL_TARGETS:
                out = enc(rt, img, t, flags=flags)
                bpb = 8 if t == ETC1X2 else BPB[t]
                b = blocks(out, bpb)
                n = b.shape[0] // (2 if t == ETC1X2 else 1)
                for plane in ((b[:n], b[n:]) if t == ETC1X2 else (b,)):
                    assert (plane == plane[0]).all(), f"{NAMES[t]} {c}: a solid image gave different blocks"
                if t in PSNR_FLOORS:
                    dec = decode(t, out, w, h)
                    assert (dec == dec[0, 0]).all(), f"{NAMES[t]} {c} flags {flags}: decodes to {np.unique(dec.reshape(-1, dec.shape[2]), axis=0)}"
                    if t == TF.TF_BC2_RGBA:
                        rgb_err = np.abs(dec[0, 0, :3].astype(int) - packed(t, img)[0, 0, :3].astype(int)).max()
                        assert rgb_err <= 4, f"bc2 {c}: decodes to {dec[0, 0]} (rgb error {rgb_err})"
                        want_a = ((c[3] + 8) // 17) * 17
                        assert int(dec[0, 0, 3]) == want_a, f"bc2 {c}: alpha {dec[0, 0, 3]} != {want_a}"
                    else:
                        err = np.abs(dec[0, 0].astype(int) - packed(t, img)[0, 0].astype(int)).max()
                        assert err <= (0 if t == TF.TF_BC4_R else 4), f"{NAMES[t]} {c}: decodes to {dec[0, 0]} (error {err})"


def test_rt_bc2_all_256_alphas(rt):
    # Every 8-bit alpha value 0..255 rounds to the nearest 4-bit multiple of 17: q = (a + 8) // 17, decoded = q * 17.
    img = make_rgba(16, 16).copy()
    img[..., 3] = np.arange(256, dtype=np.uint8).reshape(16, 16)
    for flags in (0, RF.HIGH_QUALITY, RF.BC1_HIGHER_QUALITY):
        out = rt.rt_encode(img, TF.TF_BC2_RGBA, flags=flags)
        assert blocks(out, 16)[:, 8:].tobytes() == rt.rt_encode(img, TF.TF_BC1_RGB, flags=flags)
        dec = rt_ref.decode_bc2(out, 16, 16)
        want_a = ((img[..., 3].astype(np.int32) + 8) // 17) * 17
        assert np.array_equal(dec[..., 3], want_a.astype(np.uint8))


def test_rt_checker_blocks(rt):
    # A checker of solid 4x4 blocks: each block is the block of the matching solid image (blocks are encoded independently).
    c0, c1 = SOLIDS[2], SOLIDS[5]
    w, h = 24, 16
    yb, xb = np.mgrid[0:h, 0:w] // 4
    img = np.where(((xb + yb) & 1)[..., None] == 0, np.array(c0, np.uint8), np.array(c1, np.uint8)).astype(np.uint8)
    sel = (((np.arange(4)[:, None] + np.arange(6)[None, :]) & 1) == 0).reshape(-1)
    for t in ALL_TARGETS:
        bpb = 8 if t == ETC1X2 else BPB[t]
        solid = [blocks(enc(rt, np.full((4, 4, 4), c, np.uint8), t), bpb) for c in (c0, c1)]
        b = blocks(enc(rt, img, t), bpb)
        planes = 2 if t == ETC1X2 else 1
        for p in range(planes):
            bp = b[p * 24:(p + 1) * 24]
            assert (bp[sel] == solid[0][p]).all() and (bp[~sel] == solid[1][p]).all(), NAMES[t]
        if t in PSNR_FLOORS:
            dec = decode(t, enc(rt, img, t), w, h)
            assert np.array_equal(dec, np.where(((xb + yb) & 1)[..., None] == 0, dec[0, 0], dec[0, 4])), NAMES[t]


RT_TOOL_CHANS = {1: [0], 2: [0, 3], 3: [0, 1, 2], 4: [0, 1, 2, 3]}   # basisu -rt_comps N: 1 = R, 2 = R + A, 3 = RGB, 4 = RGBA


def run_rt_tool(exe, tmp_path, png, fmt, comps, opts, swizzle):
    is_bc = fmt in ("bc1", "bc2", "bc3", "bc4", "bc5", "bc7")
    out = tmp_path / f"out_{fmt}.{'dds' if is_bc else 'ktx'}"
    swz_args = [] if swizzle is None else ["-swizzle", swizzle]
    cmd = [exe, "-rt_encode", "-rt_format", fmt, "-rt_comps", str(comps)] + swz_args + ["-output_file", str(out)] + opts + [str(png)]
    r = subprocess.run(cmd, cwd=tmp_path, capture_output=True, text=True)
    assert r.returncode == 0, f"{' '.join(cmd)}\n{r.stdout}\n{r.stderr}"
    if swizzle is None:
        assert "swizzle default," in r.stdout, r.stdout
    if fmt == "etc1x2":
        return (rt_ref.ktx1_payload((tmp_path / "out_etc1x2_rgb.ktx").read_bytes()) +
                rt_ref.ktx1_payload((tmp_path / "out_etc1x2_a.ktx").read_bytes()))
    data = out.read_bytes()
    return rt_ref.dds_payload(data) if is_bc else rt_ref.ktx1_payload(data)


def test_rt_matches_basisu_tool(rt, tmp_path):
    exe = os.environ.get("BASISU_EXE")
    if not exe or not (shutil.which(exe) or shutil.which(exe + ".exe")):   # .exe: Python 3.11's which() ignores PATHEXT for a path
        missing_env_file("BASISU_EXE", "no basisu tool to compare with its -rt_encode output")
    Image = pytest.importorskip("PIL.Image")
    img4 = make_rgba(67, 45)
    png = tmp_path / "src.png"
    Image.fromarray(img4).save(png)
    cases = ([(c, [], None) for c in (1, 2, 3, 4)] + [(2, [], "rgba"), (4, [], "rgba")] +
             [(4, ["-rt_hq"], None), (4, ["-rt_no_full_etc2"], None), (4, [], "bgra"), (3, ["-rt_hq"], "rrrg")])
    flag_of = {"-rt_hq": RF.HIGH_QUALITY, "-rt_no_full_etc2": RF.NO_FULL_ETC2_ENCODER, "-rt_exact_opaque_alpha": RF.BC7_EXACT_OPAQUE_ALPHA}
    for t in ALL_TARGETS:
        extra = [(4, ["-rt_exact_opaque_alpha"], None)] if t == TF.TF_BC7_RGBA else []
        for comps, opts, swz in cases + extra:
            tool = run_rt_tool(exe, tmp_path, png, NAMES[t], comps, opts, swz)
            flags = sum(flag_of[o] for o in opts)
            src = img4[..., RT_TOOL_CHANS[comps]]
            assert enc(rt, src, t, flags=flags, swizzle=swz) == tool, f"{NAMES[t]} -rt_comps {comps} {opts} -swizzle {swz}"
    # the stress images (RGB tough.png, RGBA bicycle_alpha.qoi)
    for name in ("tough.png", "bicycle_alpha.qoi"):
        img = stress_image(name)
        comps = img.shape[2]
        for t in (TF.TF_BC7_RGBA, TF.TF_ETC2_RGBA, ETC1X2):
            tool = run_rt_tool(exe, tmp_path, REPO / "test_files" / name, NAMES[t], comps, [], None)
            assert enc(rt, img, t) == tool, f"{name} {NAMES[t]}"


# ---------------------------------------------------------------------------
# 7.12 The constants mirror the C headers
# ---------------------------------------------------------------------------
BC7F_BITS = {"Use2SubsetsRGB": "USE_2_SUBSETS_RGB", "Use2SubsetsRGBA": "USE_2_SUBSETS_RGBA", "Use3SubsetsRGB": "USE_3_SUBSETS_RGB",
             "UseDualPlaneRGB": "USE_DUAL_PLANE_RGB", "UseDualPlaneRGBA": "USE_DUAL_PLANE_RGBA", "PBitOpt": "PBIT_OPT",
             "PBitOptMode6": "PBIT_OPT_MODE6", "UseTrivialMode6": "USE_TRIVIAL_MODE6", "PartiallyAnalyticalRGB": "PARTIALLY_ANALYTICAL_RGB",
             "PartiallyAnalyticalRGBA": "PARTIALLY_ANALYTICAL_RGBA", "NonAnalyticalRGB": "NON_ANALYTICAL_RGB",
             "NonAnalyticalRGBA": "NON_ANALYTICAL_RGBA", "ASTCCompatible": "ASTC_COMPATIBLE", "DisableRGBDualPlane": "DISABLE_RGB_DUAL_PLANE",
             "ExactOpaqueAlpha": "EXACT_OPAQUE_ALPHA"}
BC7F_PRESETS = {"DEFAULT_FASTEST", "DEFAULT_FASTER", "DEFAULT_FAST", "DEFAULT", "DEFAULT_PARTIALLY_ANALYTICAL"}


def test_rt_constants_match_c_headers():
    common = REPO / "encoder" / "basisu_wasm_api_common.h"
    internal = REPO / "transcoder" / "basisu_transcoder_internal.h"
    if not (common.exists() and internal.exists()):
        missing_env_file("BASISU_PY_REPO_DIR", "not in a source tree (the C headers aren't there)")
    defs = dict(re.findall(r"#define\s+BT_RT_ENCODE_(FLAGS_\w+|BC7F_\w+|SWIZZLE_\w+)\s+(\S+)", common.read_text()))
    flags = {k[6:]: int(v, 0) for k, v in defs.items() if k.startswith("FLAGS_")}
    presets = {k[5:]: int(v, 0) for k, v in defs.items() if k.startswith("BC7F_")}
    swizzles = {k: int(v, 0) for k, v in defs.items() if k.startswith("SWIZZLE_")}
    assert flags and presets and set(swizzles) == {"SWIZZLE_IDENTITY", "SWIZZLE_DEFAULT"}
    assert swizzles["SWIZZLE_IDENTITY"] == BasisOption.SWIZZLE_IDENTITY
    assert swizzles["SWIZZLE_DEFAULT"] == BasisOption.SWIZZLE_DEFAULT
    assert flags == {k: v for k, v in vars(RF).items() if k.isupper() and k != "ALL"}
    assert set(presets) == BC7F_PRESETS
    for k, v in presets.items():
        assert getattr(B7, k) == v, k
    bits = {m: int(v) for m, v in re.findall(r"\bcPackBC7Flag(\w+)\s*=\s*(\d+)\s*,", internal.read_text())}
    assert set(bits) == set(BC7F_BITS), set(bits) ^ set(BC7F_BITS)
    for m, v in bits.items():
        assert getattr(B7, BC7F_BITS[m]) == v, m
    assert {k for k, v in vars(B7).items() if k.isupper()} == BC7F_PRESETS | set(BC7F_BITS.values())
    all_bits = 0
    for v in flags.values():
        all_bits |= v
    assert RF.ALL == all_bits


BC7F_CHECK_VALUES = [1, 3, 4, 5, 255, 1023, 1024, 1280, 2048, 2560, 3967, 4096, 16384, 32767, 1 << 15, (1 << 15) | 255, 0x10000]


def test_rt_bc7f_is_valid():
    expect = {1: True, 3: True, 4: False, 5: True, 255: True, 1023: True, 1024: False, 1280: True, 2048: False, 2560: True, 3967: True,
              4096: True, 16384: True, 32767: True, 1 << 15: False, (1 << 15) | 255: False, 0x10000: False}
    for v in BC7F_CHECK_VALUES:
        assert B7.is_valid(v) == expect[v], v
        assert B7.is_valid(np.int32(v)) == expect[v], v
    for v in (0, B7.DEFAULT_FASTEST, B7.DEFAULT_FASTER, B7.DEFAULT_FAST, B7.DEFAULT, B7.DEFAULT_PARTIALLY_ANALYTICAL):
        assert B7.is_valid(v)
    for v in (-1, True, 1.0, "255", None):
        assert not B7.is_valid(v)


def test_rt_bc7f_rules_match_library(rt):
    # The library agrees with RTEncodeBC7F.is_valid() (calling the low-level binding directly: invalid values are caller errors).
    if debug_module():
        pytest.skip("passes invalid bc7f flags to the library (a Debug module asserts)")
    src, dst = rt._alloc(64), rt._alloc(16)
    assert src and dst
    try:
        rt._write(src, bytes(range(64)))
        for v in BC7F_CHECK_VALUES:
            for key in ("bc7f_flags", "astc_bc7f_flags"):
                kw = {key: v}
                tf = TF.TF_BC7_RGBA if key == "bc7f_flags" else TF.TF_ASTC_LDR_4X4_RGBA
                ok = rt._backend.rt_encode_image(src, 4, 4, 4, 0, dst, 1, tf, 0, BasisOption.SWIZZLE_IDENTITY, kw.get("bc7f_flags", 0),
                                                kw.get("astc_bc7f_flags", 0), 0)
                assert ok == B7.is_valid(v), f"{key} {v}"
        # Low-level bt_rt_encode_image() accepts BasisOption.SWIZZLE_DEFAULT (0xFFFFFFFF) and matches high-level swizzle=None.
        img2 = make_rgba(4, 4)[..., [0, 3]].copy()
        rt._write(src, img2.tobytes())
        for tf in (TF.TF_BC5_RG, TF.TF_ETC2_EAC_RG11):
            ok = rt._backend.rt_encode_image(src, 4, 4, 2, 0, dst, 1, tf, 0, BasisOption.SWIZZLE_DEFAULT, 0, 0, 0)
            assert ok and rt._read(dst, 16) == rt.rt_encode(img2, tf), NAMES[tf]
            ok = rt._backend.rt_encode_image(src, 4, 4, 2, 0, dst, 1, tf, 0, BasisOption.SWIZZLE_IDENTITY, 0, 0, 0)
            assert ok and rt._read(dst, 16) == rt.rt_encode(img2, tf, swizzle="rgba"), NAMES[tf]
    finally:
        rt._free(dst)
        rt._free(src)
