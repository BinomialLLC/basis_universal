"""Tests for Encoder.compress(..., ensure_divisible_by_4="point") (BasisOption.ENSURE_DIV4_POINT = 3)."""

import os
import struct
import subprocess
import sys

import numpy as np
import pytest

from basisu_py.codec import _CompressOptions, _apply_options
from basisu_py.constants import BasisFlags, BasisMipFilter, BasisOption, BasisTexFormat as BTF
from tests.conftest import get_backend, skip_predates
from tests.helpers import HDR_FLAGS, LDR_FLAGS, make_swirl

PYTHON_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MIP_FLAGS = LDR_FLAGS | BasisFlags.GEN_MIPS_CLAMP


def backend_of(encoder):
    """The encoder's backend, or a skip (a failure for required backends) if it predates the point mode (id 9 value 3)."""
    b = encoder._native if encoder._native else encoder._wasm
    has = getattr(b, "has_options", None)
    if (getattr(b, "set_option_u32", None) is None) or ((has is not None) and (not has())):
        skip_predates(encoder.backend_name, f"backend predates the compression options ({encoder.backend_name})")
    p = b.new_params()
    try:
        if not b.set_option_u32(p, BasisOption.ENSURE_DIV4_MODE, BasisOption.ENSURE_DIV4_POINT):
            skip_predates(encoder.backend_name, f"backend predates ensure_divisible_by_4='point' ({encoder.backend_name})")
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


def point_ref_np(arr, dst_w, dst_h):
    src_h, src_w = arr.shape[:2]
    ys = np.array([((2 * y + 1) * src_h) // (2 * dst_h) for y in range(dst_h)], dtype=np.intp)
    xs = np.array([((2 * x + 1) * src_w) // (2 * dst_w) for x in range(dst_w)], dtype=np.intp)
    return np.ascontiguousarray(arr[np.ix_(ys, xs)])


def capture_status(encoder, call):
    code = ("from basisu_py import Encoder, BasisFlags, BasisTexFormat as BTF\n"
            "from basisu_py.codec import EncoderBackend\n"
            "from tests.helpers import make_swirl, LDR_FLAGS, HDR_FLAGS\n"
            "MIP_FLAGS = LDR_FLAGS | BasisFlags.GEN_MIPS_CLAMP\n"
            f"enc = Encoder(backend=EncoderBackend.{'NATIVE' if encoder._native else 'WASM'})\n" + call + "\n")
    r = subprocess.run([sys.executable, "-c", code], cwd=PYTHON_DIR, capture_output=True, text=True, timeout=600)
    assert r.returncode == 0, r.stdout + r.stderr
    return [l for l in r.stdout.replace("\r\n", "\n").split("\n")
            if l.startswith("Enlarged source image") or ("-ensure_divisible_by_4_point skipped" in l)]


@pytest.mark.parametrize("fmt", [BTF.cETC1S, BTF.cUASTC_LDR_4x4, BTF.cXUASTC_LDR_6x6, BTF.cXUBC7])
def test_point_matches_reference_ldr(encoder, fmt):
    backend_of(encoder)
    img = make_swirl(61, 37, alpha=True)
    kw = dict(format=fmt, quality=100 if fmt == BTF.cETC1S else 75, effort=1, flags=MIP_FLAGS, compute_stats=False, num_threads=1)
    on = encoder.compress(img, ensure_divisible_by_4="point", **kw)
    assert ktx2_size(on) == (64, 40, 7)
    ref = encoder.compress(point_ref_np(img, 64, 40), **kw)
    assert on == ref


def test_point_matches_reference_hdr(encoder):
    backend_of(encoder)
    img = make_hdr_ramp(61, 37)
    kw = dict(format=BTF.cUASTC_HDR_4x4, quality=-1, effort=1, flags=HDR_FLAGS, compute_stats=False, num_threads=1)
    on = encoder.compress(img, ensure_divisible_by_4="point", **kw)
    assert ktx2_size(on)[:2] == (64, 40)
    ref = encoder.compress(point_ref_np(img, 64, 40), **kw)
    assert on == ref


def test_div4_untouched(encoder):
    backend_of(encoder)
    img = make_swirl(64, 40)
    kw = dict(format=BTF.cUASTC_LDR_4x4, quality=100, effort=1, flags=LDR_FLAGS, compute_stats=False, num_threads=1)
    assert encoder.compress(img, ensure_divisible_by_4="point", **kw) == encoder.compress(img, **kw)


def test_status_line_and_supplied_mips_warning(encoder):
    backend_of(encoder)
    lines = capture_status(
        encoder,
        'enc.compress(make_swirl(61, 37), format=BTF.cUASTC_LDR_4x4, quality=75, effort=1, '
        'flags=LDR_FLAGS | BasisFlags.PRINT_STATUS, compute_stats=False, num_threads=1, ensure_divisible_by_4="point")',
    )
    assert lines == ["Enlarged source image 0 from 61x37 to 64x40: point-resampled to multiples of 4 (nearest-neighbor, no filtering)"]

    warn_lines = capture_status(
        encoder,
        'enc.compress(make_swirl(61, 37), format=BTF.cUASTC_LDR_4x4, quality=75, effort=1, '
        'flags=LDR_FLAGS, compute_stats=False, num_threads=1, mip_levels=[make_swirl(30, 18)], ensure_divisible_by_4="point")',
    )
    assert len(warn_lines) == 1 and "-ensure_divisible_by_4_point skipped" in warn_lines[0]


def test_older_backend_rejects_point():
    opts = _CompressOptions(True, 0, BasisOption.SWIZZLE_IDENTITY, False, None, BasisMipFilter.KAISER, 1, False, True,
                            ensure_div4_mode=BasisOption.ENSURE_DIV4_POINT)

    class PrePoint:
        def set_option_u32(self, params, opt_id, val):
            return (opt_id != BasisOption.ENSURE_DIV4_MODE) or (val <= 2)

        def add_key_value(self, params, k, v):
            return True

    with pytest.raises(ValueError, match=r"ensure_divisible_by_4='point' needs a backend library that supports it \(BasisOption.ENSURE_DIV4_MODE = 3\)"):
        _apply_options(PrePoint(), 0, opts)


def test_wasm_matches_native_point():
    # Point-resampling uses exact 64-bit integer arithmetic: XUBC7 and UASTC LDR 4x4 are byte-identical native vs WASM.
    native = get_backend("enc", "native")
    wasm = get_backend("enc", "wasm")
    for e in (native, wasm):
        backend_of(e)
    img = make_swirl(61, 37, alpha=True)
    kw = dict(quality=75, effort=1, flags=LDR_FLAGS, compute_stats=False, num_threads=1, ensure_divisible_by_4="point")
    assert native.compress(img, format=BTF.cXUBC7, **kw) == wasm.compress(img, format=BTF.cXUBC7, **kw)
    assert native.compress(img, format=BTF.cUASTC_LDR_4x4, **kw) == wasm.compress(img, format=BTF.cUASTC_LDR_4x4, **kw)
