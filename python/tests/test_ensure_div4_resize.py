# ensure_divisible_by_4="resize" (BasisOption.ENSURE_DIV4_MODE = ENSURE_DIV4_RESIZE, the C API's BU_OPT_ENSURE_DIV4_MODE = BU_ENSURE_DIV4_RESIZE): each
# image without supplied mipmap levels is resampled (tent filter, edges clamped by default (GEN_MIPS_WRAP wraps); LDR sRGB data in linear light, HDR in linear float) to the next width
# and height divisible by 4, each axis on its own (61x37 -> 64x40); an image that is already divisible is untouched. The resized image is the texture.
#
# The keyword's validation (bools and unknown values raise ValueError) is in test_ensure_div4.py too; here the resize-specific cases. Printed lines are
# checked in a child process with a piped stdout (see test_ensure_div4.py: the native module's C runtime stdout can't be captured by pytest on Windows).
import os
import struct
import subprocess
import sys

import numpy as np
import pytest

from basisu_py.codec import _CompressOptions, _apply_options
from basisu_py.constants import BasisTexFormat as BTF, BasisFlags, BasisMipFilter, BasisOption

from tests.conftest import get_backend, skip_predates
from tests.helpers import make_swirl, psnr_rgb, LDR_FLAGS, HDR_FLAGS

MIP_FLAGS = LDR_FLAGS | BasisFlags.GEN_MIPS_CLAMP
PYTHON_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def backend_of(encoder):
    """The encoder's backend, or a skip (a failure for the current backends) if it predates the resize mode (id 9 value 2)."""
    b = encoder._native if encoder._native else encoder._wasm
    has = getattr(b, "has_options", None)
    if (getattr(b, "set_option_u32", None) is None) or ((has is not None) and (not has())):
        skip_predates(encoder.backend_name, f"backend predates the compression options ({encoder.backend_name})")
    p = b.new_params()
    try:
        if not b.set_option_u32(p, BasisOption.ENSURE_DIV4_MODE, BasisOption.ENSURE_DIV4_RESIZE):
            skip_predates(encoder.backend_name, f"backend predates ensure_divisible_by_4='resize' ({encoder.backend_name})")
    finally:
        b.delete_params(p)
    return b


def ktx2_size(data):
    """The KTX2 header's pixelWidth, pixelHeight and levelCount (KTX 2.0 spec section 3)."""
    w, h = struct.unpack_from("<II", data, 20)
    levels = struct.unpack_from("<I", data, 40)[0]
    return w, h, levels


def make_hdr_ramp(w, h):
    img = np.zeros((h, w, 4), np.float32)
    img[..., 0] = np.linspace(0.0, 8.0, w)[None, :]
    img[..., 1] = np.linspace(0.1, 2.0, h)[:, None]
    img[..., 2] = 0.5
    img[..., 3] = 1.0
    return img


def _srgb_to_linear(c):
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def _linear_to_srgb(c):
    c = np.clip(c, 0.0, 1.0)
    return np.where(c <= 0.0031308, c * 12.92, 1.055 * (c ** (1.0 / 2.4)) - 0.055)


def _tent_axis(img, axis, dst):
    """Upsamples one axis with a tent (bilinear) kernel, edges clamped: dst texel i samples the source at (i + 0.5) * src / dst - 0.5."""
    src = img.shape[axis]
    pos = (np.arange(dst) + 0.5) * (src / dst) - 0.5
    i0 = np.floor(pos).astype(np.int64)
    f = (pos - i0).astype(np.float64)
    a = np.take(img, np.clip(i0, 0, src - 1), axis=axis)
    b = np.take(img, np.clip(i0 + 1, 0, src - 1), axis=axis)
    shape = [1] * img.ndim
    shape[axis] = dst
    f = f.reshape(shape)
    return a * (1.0 - f) + b * f


def reference_resize_srgb(img, dw, dh):
    """An independent tent (bilinear) upsample of an sRGB uint8 RGBA image in linear light (alpha linear), edges clamped. Not bit exact with the
    library (it's only used to tell a resize from a replicate)."""
    f = img.astype(np.float64) / 255.0
    lin = f.copy()
    lin[..., :3] = _srgb_to_linear(f[..., :3])
    r = _tent_axis(_tent_axis(lin, 1, dw), 0, dh)
    r[..., :3] = _linear_to_srgb(r[..., :3])
    return np.clip(np.round(r * 255.0), 0, 255).astype(np.uint8)


def printed(encoder, call):
    """Runs `call` in a child process with this test's backend and returns the "Resized ..." / "-ensure_divisible_by_4_resize skipped" lines."""
    code = ("import numpy as np\n"
            "from basisu_py.codec import Encoder, EncoderBackend\n"
            "from basisu_py.constants import BasisTexFormat as BTF, BasisFlags\n"
            "from tests.helpers import make_swirl, LDR_FLAGS, HDR_FLAGS\n"
            "MIP_FLAGS = LDR_FLAGS | BasisFlags.GEN_MIPS_CLAMP\n"
            f"enc = Encoder(backend=EncoderBackend.{'NATIVE' if encoder._native else 'WASM'})\n" + call + "\n")
    r = subprocess.run([sys.executable, "-c", code], cwd=PYTHON_DIR, capture_output=True, text=True, timeout=600)
    assert r.returncode == 0, r.stdout + r.stderr
    return [l for l in r.stdout.replace("\r\n", "\n").split("\n") if l.startswith("Resized source image") or ("-ensure_divisible_by_4_resize skipped" in l)]


@pytest.mark.parametrize("alpha", [False, True], ids=["rgb", "rgba"])
@pytest.mark.parametrize("fmt", [BTF.cETC1S, BTF.cUASTC_LDR_4x4, BTF.cXUASTC_LDR_6x6, BTF.cASTC_LDR_12x12, BTF.cXUBC7])
def test_ldr_sizes(encoder, fmt, alpha):
    backend_of(encoder)
    img = make_swirl(61, 37, alpha=alpha)
    kw = dict(format=fmt, quality=100 if fmt == BTF.cETC1S else 75, effort=1, flags=MIP_FLAGS, compute_stats=False, num_threads=1)
    on = encoder.compress(img, ensure_divisible_by_4="resize", **kw)
    assert ktx2_size(on) == (64, 40, 7)
    # not the replicate output, and off leaves the size alone
    assert on != encoder.compress(img, ensure_divisible_by_4="replicate", **kw)
    assert ktx2_size(encoder.compress(img, **kw)) == (61, 37, 6)


def test_hdr_size(encoder):
    backend_of(encoder)
    kw = dict(format=BTF.cUASTC_HDR_4x4, quality=-1, effort=1, flags=HDR_FLAGS, compute_stats=False, num_threads=1)
    img = make_hdr_ramp(61, 37)
    on = encoder.compress(img, ensure_divisible_by_4="resize", **kw)
    assert ktx2_size(on)[:2] == (64, 40)
    assert on != encoder.compress(img, ensure_divisible_by_4="replicate", **kw)


@pytest.mark.parametrize("hdr", [False, True], ids=["ldr", "hdr"])
def test_divisible_input_is_a_no_op(encoder, hdr):
    backend_of(encoder)
    if hdr:
        img = make_hdr_ramp(64, 40)
        kw = dict(format=BTF.cUASTC_HDR_4x4, quality=-1, effort=1, flags=HDR_FLAGS, compute_stats=False, num_threads=1)
    else:
        img = make_swirl(64, 40, alpha=True)
        kw = dict(format=BTF.cXUASTC_LDR_6x6, quality=75, effort=1, flags=MIP_FLAGS, compute_stats=False, num_threads=1)
    on = encoder.compress(img, ensure_divisible_by_4="resize", **kw)
    assert on == encoder.compress(img, **kw)
    assert ktx2_size(on)[:2] == (64, 40)


def test_solid_stays_solid(encoder):
    # A constant image resized with a normalized tent stays that constant: byte-identical to encoding the constant 64x40 image.
    backend_of(encoder)
    img = np.empty((37, 61, 4), np.uint8)
    img[...] = (200, 90, 30, 160)
    big = np.empty((40, 64, 4), np.uint8)
    big[...] = (200, 90, 30, 160)
    kw = dict(format=BTF.cUASTC_LDR_4x4, quality=100, effort=1, flags=MIP_FLAGS, compute_stats=False, num_threads=1)
    assert encoder.compress(img, ensure_divisible_by_4="resize", **kw) == encoder.compress(big, **kw)


def test_resize_is_a_resample(encoder, backend):
    # The decoded resize is close to an independent linear-light tent upsample and much closer than the replicate output is (which keeps the
    # texels in place and duplicates the edge).
    backend_of(encoder)
    tr = get_backend("tr", backend)
    img = make_swirl(61, 37)
    ref = reference_resize_srgb(img, 64, 40)
    kw = dict(format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS, compute_stats=False, num_threads=1)
    resized = tr.decode_rgba(encoder.compress(img, ensure_divisible_by_4="resize", **kw))
    replicated = tr.decode_rgba(encoder.compress(img, ensure_divisible_by_4="replicate", **kw))
    assert resized.shape[:2] == replicated.shape[:2] == (40, 64)
    # the codec's own ceiling on this image: the reference itself, encoded and decoded (UASTC LDR 4x4 is about 34 dB on the swirl)
    ceiling = psnr_rgb(ref, tr.decode_rgba(encoder.compress(ref, **kw)))
    p_resize, p_replicate = psnr_rgb(ref, resized), psnr_rgb(ref, replicated)
    assert p_resize >= ceiling - 0.5, (p_resize, p_replicate, ceiling)
    assert p_resize >= p_replicate + 8.0, (p_resize, p_replicate, ceiling)


def test_messages(encoder):
    backend_of(encoder)
    call = "kw = dict(format=BTF.cUASTC_LDR_4x4, quality=100, effort=1, flags=MIP_FLAGS, compute_stats=False)\n"
    st = "kw['flags'] = MIP_FLAGS | BasisFlags.PRINT_STATUS\n"
    line = ("Resized source image 0 from 61x37 to 64x40: rounded up to multiples of 4; tent filter, scale 1.0, clamped edges, linear-light (sRGB) "
            "filtering, 4 channels (opaque)")
    # one line, only with status output; nothing for a size divisible by 4
    assert printed(encoder, call + st + "enc.compress(make_swirl(61, 37), ensure_divisible_by_4='resize', **kw)") == [line]
    assert printed(encoder, call + "enc.compress(make_swirl(61, 37), ensure_divisible_by_4='resize', **kw)") == []
    assert printed(encoder, call + st + "enc.compress(make_swirl(64, 40), ensure_divisible_by_4='resize', **kw)") == []
    # supplied levels: the image isn't resized; a warning (always printed) unless divisible by 4
    lv = ("def levels(w, h):\n"
          "    out = []\n"
          "    while (w > 1) or (h > 1):\n"
          "        w, h = max(1, w >> 1), max(1, h >> 1)\n"
          "        out.append(make_swirl(w, h))\n"
          "    return out\n"
          "kw = dict(format=BTF.cUASTC_LDR_4x4, quality=100, effort=1, flags=LDR_FLAGS, compute_stats=False)\n")
    warn = ("Warning: -ensure_divisible_by_4_resize skipped for source image 0 (61x37): it has its own mipmap levels, which can't be resized")
    assert printed(encoder, lv + "enc.compress(make_swirl(61, 37), ensure_divisible_by_4='resize', mip_levels=levels(61, 37), **kw)") == [warn]
    assert printed(encoder, lv + "enc.compress(make_swirl(64, 64), ensure_divisible_by_4='resize', mip_levels=levels(64, 64), **kw)") == []


@pytest.mark.parametrize("w,h", [(61, 37), (64, 64)])
def test_supplied_levels_are_not_resized(encoder, w, h):
    backend_of(encoder)
    img = make_swirl(w, h)
    levels = []
    lw, lh = w, h
    while (lw > 1) or (lh > 1):
        lw, lh = max(1, lw >> 1), max(1, lh >> 1)
        levels.append(make_swirl(lw, lh))
    kw = dict(format=BTF.cUASTC_LDR_4x4, quality=100, effort=1, flags=LDR_FLAGS, compute_stats=False, num_threads=1, mip_levels=levels)
    on = encoder.compress(img, ensure_divisible_by_4="resize", **kw)
    assert on == encoder.compress(img, **kw)
    assert ktx2_size(on)[:2] == (w, h)


@pytest.mark.parametrize("value", [True, False, "Resize", "RESIZE", " resize", 2, 3, 2.0, b"resize", BasisOption.ENSURE_DIV4_RESIZE])
def test_invalid_values_rejected(encoder, value):
    # Only None, "replicate", "resize" and "point" (exact lowercase strings); the numeric mode values are for the low level set_option_u32().
    with pytest.raises(ValueError, match="ensure_divisible_by_4"):
        encoder.compress(make_swirl(8, 8), format=BTF.cUASTC_LDR_4x4, quality=100, effort=1, flags=LDR_FLAGS, ensure_divisible_by_4=value)


def test_older_backend_value_error():
    # A backend without compression options, and one from before the resize mode (accepts id 9 values 0/1 only, like the A1-era library).
    opts = _CompressOptions(True, 0, BasisOption.SWIZZLE_IDENTITY, False, None, BasisMipFilter.KAISER, 1, False, True,
                            ensure_div4_mode=BasisOption.ENSURE_DIV4_RESIZE)

    class NoOptions:
        pass

    with pytest.raises(ValueError, match=r"ensure_divisible_by_4='resize' needs a backend library with compression options \(BasisOption.ENSURE_DIV4_MODE = 2\)"):
        _apply_options(NoOptions(), 0, opts)

    class PadOnly:
        def set_option_u32(self, params, opt_id, val):
            return (opt_id != BasisOption.ENSURE_DIV4_MODE) or (val <= 1)

        def add_key_value(self, params, k, v):
            return True

    with pytest.raises(ValueError, match=r"ensure_divisible_by_4='resize' needs a backend library that supports it \(BasisOption.ENSURE_DIV4_MODE = 2\)"):
        _apply_options(PadOnly(), 0, opts)
    # replicate still works on it
    _apply_options(PadOnly(), 0, _CompressOptions(True, 0, BasisOption.SWIZZLE_IDENTITY, False, None, BasisMipFilter.KAISER, 1, False, True,
                                                  ensure_div4_mode=BasisOption.ENSURE_DIV4_REPLICATE))


def test_mode_is_sent_on_every_compress():
    # The mode is sent only when not off (so a library from before the option works with the default), and each compress() uses fresh params:
    # a resize followed by an off encode on the same Encoder can't leave the mode set (checked end to end in test_off_after_resize).
    sent = []

    class Rec:
        def set_option_u32(self, params, opt_id, val):
            sent.append((opt_id, val))
            return True

        def add_key_value(self, params, k, v):
            return True

    for mode in (BasisOption.ENSURE_DIV4_RESIZE, BasisOption.ENSURE_DIV4_NONE, BasisOption.ENSURE_DIV4_REPLICATE, BasisOption.ENSURE_DIV4_POINT):
        sent.clear()
        _apply_options(Rec(), 0, _CompressOptions(True, 0, BasisOption.SWIZZLE_IDENTITY, False, None, BasisMipFilter.KAISER, 1, False, True,
                                                  ensure_div4_mode=mode))
        ids = [v for k, v in sent if k == BasisOption.ENSURE_DIV4_MODE]
        assert ids == ([] if mode == BasisOption.ENSURE_DIV4_NONE else [mode])


def test_off_after_resize(encoder):
    backend_of(encoder)
    img = make_swirl(61, 37)
    kw = dict(format=BTF.cUASTC_LDR_4x4, quality=100, effort=1, flags=LDR_FLAGS, compute_stats=False, num_threads=1)
    off = encoder.compress(img, **kw)
    assert ktx2_size(encoder.compress(img, ensure_divisible_by_4="resize", **kw))[:2] == (64, 40)
    assert encoder.compress(img, **kw) == off


def test_wasm_matches_native():
    # The resize is float math in the resampler: XUBC7 must be byte-identical native vs WASM (as in test_wasm_native_match.py); UASTC LDR 4x4
    # byte-identical or within 0.1 dB RGB PSNR.
    native = get_backend("enc", "native")
    wasm = get_backend("enc", "wasm")
    tr = get_backend("tr", "native")
    for e in (native, wasm):
        backend_of(e)
    img = make_swirl(61, 37, alpha=True)
    kw = dict(quality=75, effort=1, flags=LDR_FLAGS, compute_stats=False, num_threads=1, ensure_divisible_by_4="resize")
    assert native.compress(img, format=BTF.cXUBC7, **kw) == wasm.compress(img, format=BTF.cXUBC7, **kw)
    kw["quality"] = 100
    n = native.compress(img, format=BTF.cUASTC_LDR_4x4, **kw)
    w = wasm.compress(img, format=BTF.cUASTC_LDR_4x4, **kw)
    if n != w:
        ref = reference_resize_srgb(img, 64, 40)
        assert abs(psnr_rgb(ref, tr.decode_rgba(n)) - psnr_rgb(ref, tr.decode_rgba(w))) <= 0.1
