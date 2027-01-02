# ensure_divisible_by_4="replicate" (BasisOption.ENSURE_DIV4_MODE = ENSURE_DIV4_REPLICATE, the C API's BU_OPT_ENSURE_DIV4_MODE = BU_ENSURE_DIV4_REPLICATE): each image without supplied mipmap levels is
# enlarged by edge duplication to the next width and height divisible by 4 before compression (for D3D BC textures); the padded image is the texture.
#
# The library prints one line per padded image with PRINT_STATUS (and, always, a warning for an image with supplied levels) to stdout. The native module has its own C
# runtime, whose stdout pytest's capfd can't redirect on Windows, so the printed lines are checked in a child process with a piped stdout.
import os
import struct
import subprocess
import sys

import numpy as np
import pytest

from basisu_py.codec import _CompressOptions, _apply_options
from basisu_py.constants import BasisTexFormat as BTF, BasisFlags, BasisMipFilter, BasisOption

from tests.conftest import skip_predates
from tests.helpers import make_swirl, LDR_FLAGS, HDR_FLAGS

MIP_FLAGS = LDR_FLAGS | BasisFlags.GEN_MIPS_CLAMP
PYTHON_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def backend_of(encoder):
    b = encoder._native if encoder._native else encoder._wasm
    has = getattr(b, "has_options", None)
    if (getattr(b, "set_option_u32", None) is None) or ((has is not None) and (not has())):
        skip_predates(encoder.backend_name, f"backend predates the compression options ({encoder.backend_name})")
    p = b.new_params()
    try:
        if not b.set_option_u32(p, BasisOption.ENSURE_DIV4_MODE, 0):
            skip_predates(encoder.backend_name, f"backend predates ensure_divisible_by_4 ({encoder.backend_name})")
    finally:
        b.delete_params(p)
    return b


def ktx2_size(data):
    """The KTX2 header's pixelWidth, pixelHeight and levelCount (KTX 2.0 spec section 3)."""
    w, h = struct.unpack_from("<II", data, 20)
    levels = struct.unpack_from("<I", data, 40)[0]
    return w, h, levels


def msg(w, h):
    return f"Enlarged source image 0 from {w}x{h} to {(w + 3) & ~3}x{(h + 3) & ~3}: padded to multiples of 4 by duplicating the last column and row (no filtering)"


def warning(w, h):
    return f"Warning: -ensure_divisible_by_4_replicate skipped for source image 0 ({w}x{h}): it has its own mipmap levels, which can't be padded"


def pad4(img):
    """The image padded like the option does: the right column and bottom row repeated up to a multiple of 4."""
    h, w = img.shape[:2]
    return np.pad(img, ((0, ((h + 3) & ~3) - h), (0, ((w + 3) & ~3) - w), (0, 0)), mode="edge")


def printed(encoder, call):
    """Runs `call` (Python code using enc, np, BTF, BasisFlags, make_swirl, LDR_FLAGS, HDR_FLAGS, MIP_FLAGS) in a child process with this test's
    backend, and returns the "Enlarged ..." / "Warning: -ensure_divisible_by_4_replicate ..." lines it printed."""
    code = ("import numpy as np\n"
            "from basisu_py.codec import Encoder, EncoderBackend\n"
            "from basisu_py.constants import BasisTexFormat as BTF, BasisFlags\n"
            "from tests.helpers import make_swirl, LDR_FLAGS, HDR_FLAGS\n"
            "MIP_FLAGS = LDR_FLAGS | BasisFlags.GEN_MIPS_CLAMP\n"
            f"enc = Encoder(backend=EncoderBackend.{'NATIVE' if encoder._native else 'WASM'})\n" + call + "\n")
    r = subprocess.run([sys.executable, "-c", code], cwd=PYTHON_DIR, capture_output=True, text=True, timeout=600)
    assert r.returncode == 0, r.stdout + r.stderr
    return [l for l in r.stdout.replace("\r\n", "\n").split("\n") if l.startswith("Enlarged source image") or ("-ensure_divisible_by_4_replicate skipped" in l)]


def test_option_id():
    assert BasisOption.ENSURE_DIV4_MODE == 9
    assert BasisOption.TOTAL == 10
    assert (BasisOption.ENSURE_DIV4_NONE, BasisOption.ENSURE_DIV4_REPLICATE, BasisOption.ENSURE_DIV4_RESIZE, BasisOption.ENSURE_DIV4_POINT) == (0, 1, 2, 3)
    assert not hasattr(BasisOption, "ENSURE_DIVISIBLE_BY_4")   # renamed (unreleased), no alias


def test_set_get_clear(encoder):
    # Id 9 is the mode (the C API's BU_OPT_ENSURE_DIV4_MODE): 0 = off, 1 = replicate (pad), 2 = resize, 3 = point; 4 is rejected, the value unchanged.
    b = backend_of(encoder)
    p = b.new_params()
    try:
        assert b.get_option_u32(p, BasisOption.ENSURE_DIV4_MODE) == 0
        assert b.set_option_u32(p, BasisOption.ENSURE_DIV4_MODE, BasisOption.ENSURE_DIV4_REPLICATE)
        assert b.get_option_u32(p, BasisOption.ENSURE_DIV4_MODE) == 1
        assert b.set_option_u32(p, BasisOption.ENSURE_DIV4_MODE, BasisOption.ENSURE_DIV4_RESIZE)
        assert b.get_option_u32(p, BasisOption.ENSURE_DIV4_MODE) == 2
        assert b.set_option_u32(p, BasisOption.ENSURE_DIV4_MODE, BasisOption.ENSURE_DIV4_POINT)
        assert b.get_option_u32(p, BasisOption.ENSURE_DIV4_MODE) == 3
        assert not b.set_option_u32(p, BasisOption.ENSURE_DIV4_MODE, 4)
        assert b.get_option_u32(p, BasisOption.ENSURE_DIV4_MODE) == 3
        assert b.params_clear(p)
        assert b.get_option_u32(p, BasisOption.ENSURE_DIV4_MODE) == 0
    finally:
        b.delete_params(p)


@pytest.mark.parametrize("fmt", [BTF.cETC1S, BTF.cUASTC_LDR_4x4, BTF.cXUASTC_LDR_6x6, BTF.cASTC_LDR_12x12, BTF.cXUBC7])
def test_pads_like_a_prepadded_source(encoder, fmt):
    backend_of(encoder)
    img = make_swirl(61, 37, alpha=True)
    kw = dict(format=fmt, quality=100 if fmt == BTF.cETC1S else 75, effort=1, flags=MIP_FLAGS, compute_stats=False, num_threads=1)
    on = encoder.compress(img, ensure_divisible_by_4="replicate", **kw)
    assert ktx2_size(on) == (64, 40, 7)
    # byte identity with the option-off encode of the pre-padded image
    assert on == encoder.compress(pad4(img), **kw)
    # off: unchanged size
    assert ktx2_size(encoder.compress(img, **kw)) == (61, 37, 6)


def test_messages(encoder):
    backend_of(encoder)
    call = "kw = dict(format=BTF.cUASTC_LDR_4x4, quality=100, effort=1, flags=MIP_FLAGS, compute_stats=False)\n"
    # padded: one line, which is status output (PRINT_STATUS; none without it); off: nothing; a size divisible by 4: nothing
    st = "kw['flags'] = MIP_FLAGS | BasisFlags.PRINT_STATUS\n"
    assert printed(encoder, call + st + "enc.compress(make_swirl(61, 37), ensure_divisible_by_4='replicate', **kw)") == [msg(61, 37)]
    assert printed(encoder, call + "enc.compress(make_swirl(61, 37), ensure_divisible_by_4='replicate', **kw)") == []
    assert printed(encoder, call + "enc.compress(make_swirl(61, 37), **kw)") == []
    assert printed(encoder, call + "enc.compress(make_swirl(64, 40), ensure_divisible_by_4='replicate', **kw)") == []
    # supplied levels: a warning unless divisible by 4
    lv = ("def levels(w, h):\n"
          "    out = []\n"
          "    while (w > 1) or (h > 1):\n"
          "        w, h = max(1, w >> 1), max(1, h >> 1)\n"
          "        out.append(make_swirl(w, h))\n"
          "    return out\n"
          "kw = dict(format=BTF.cUASTC_LDR_4x4, quality=100, effort=1, flags=LDR_FLAGS, compute_stats=False)\n")
    assert printed(encoder, lv + "enc.compress(make_swirl(61, 37), ensure_divisible_by_4='replicate', mip_levels=levels(61, 37), **kw)") == [warning(61, 37)]
    assert printed(encoder, lv + "enc.compress(make_swirl(64, 64), ensure_divisible_by_4='replicate', mip_levels=levels(64, 64), **kw)") == []


def test_hdr(encoder):
    backend_of(encoder)
    img = np.zeros((37, 61, 4), np.float32)
    img[..., 0] = np.linspace(0.0, 8.0, 61)[None, :]
    img[..., 1] = np.linspace(0.1, 2.0, 37)[:, None]
    img[..., 2] = 0.5
    img[..., 3] = 1.0
    kw = dict(format=BTF.cUASTC_HDR_4x4, quality=-1, effort=1, flags=HDR_FLAGS, compute_stats=False, num_threads=1)
    on = encoder.compress(img, ensure_divisible_by_4="replicate", **kw)
    assert ktx2_size(on)[:2] == (64, 40)
    assert on == encoder.compress(pad4(img), **kw)


def test_divisible_input_is_a_no_op(encoder):
    backend_of(encoder)
    img = make_swirl(64, 40)
    kw = dict(format=BTF.cXUASTC_LDR_6x6, quality=75, effort=1, flags=MIP_FLAGS, compute_stats=False, num_threads=1)
    assert encoder.compress(img, ensure_divisible_by_4="replicate", **kw) == encoder.compress(img, **kw)


@pytest.mark.parametrize("w,h", [(61, 37), (64, 64)])
def test_supplied_levels_are_not_padded(encoder, w, h):
    backend_of(encoder)
    img = make_swirl(w, h)
    levels = []
    lw, lh = w, h
    while (lw > 1) or (lh > 1):
        lw, lh = max(1, lw >> 1), max(1, lh >> 1)
        levels.append(make_swirl(lw, lh))
    kw = dict(format=BTF.cUASTC_LDR_4x4, quality=100, effort=1, flags=LDR_FLAGS, compute_stats=False, num_threads=1, mip_levels=levels)
    on = encoder.compress(img, ensure_divisible_by_4="replicate", **kw)
    assert on == encoder.compress(img, **kw)
    assert ktx2_size(on)[:2] == (w, h)


def test_older_backend_value_error():
    # A backend without compression options, and one that rejects the id (a library from before the option, id 9): ValueError.
    opts = _CompressOptions(True, 0, BasisOption.SWIZZLE_IDENTITY, False, None, BasisMipFilter.KAISER, 1, False, True,
                            ensure_div4_mode=BasisOption.ENSURE_DIV4_REPLICATE)

    class NoOptions:
        pass

    with pytest.raises(ValueError, match="ensure_divisible_by_4='replicate' needs a backend library with compression options"):
        _apply_options(NoOptions(), 0, opts)

    class Old:
        def set_option_u32(self, params, opt_id, val):
            return opt_id < BasisOption.ENSURE_DIV4_MODE

        def add_key_value(self, params, k, v):
            return True

    with pytest.raises(ValueError, match="ensure_divisible_by_4='replicate'"):
        _apply_options(Old(), 0, opts)
    # off: the option isn't sent, so the old backend works
    _apply_options(Old(), 0, _CompressOptions(True, 0, BasisOption.SWIZZLE_IDENTITY, False, None, BasisMipFilter.KAISER, 1, False, True))


@pytest.mark.parametrize("value", [True, False, 1, 0, "Replicate", "pad", ""])
def test_old_and_invalid_values_rejected(encoder, value):
    # The old bool form (unreleased) is gone: True would silently mean one of the modes, so bools are rejected, like any other value
    # but None / "replicate" / "resize" / "point". Checked before the backend is touched.
    with pytest.raises(ValueError, match="ensure_divisible_by_4"):
        encoder.compress(make_swirl(8, 8), format=BTF.cUASTC_LDR_4x4, quality=100, effort=1, flags=LDR_FLAGS, ensure_divisible_by_4=value)


def test_bool_message_names_the_modes(encoder):
    with pytest.raises(ValueError, match=r"booleans aren't accepted; use None \(off\), \"replicate\", \"resize\" or \"point\""):
        encoder.compress(make_swirl(8, 8), format=BTF.cUASTC_LDR_4x4, quality=100, effort=1, flags=LDR_FLAGS, ensure_divisible_by_4=True)
