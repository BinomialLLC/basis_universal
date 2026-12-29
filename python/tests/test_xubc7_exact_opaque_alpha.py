# BasisFlags.XUBC7_EXACT_OPAQUE_ALPHA (bit 42, the CLI's -xubc7_exact_opaque_alpha) and Encoder.compress(xubc7_exact_opaque_alpha=True).
#
# XUBC7 only: every fully opaque 4x4 block decodes alpha 255 exactly, with the bc7f or the bc7e_scalar base encoder. Off (the
# default), BC7 mode 6 may decode opaque alpha as 254 for slightly better RGB; the off tests check that such 254s exist on these
# images, so the on tests prove something.
import re

import numpy as np
import pytest

from basisu_py.constants import BasisTexFormat as BTF, BasisFlags

from tests.conftest import REPO, get_backend, missing_env_file, skip_predates, log
from tests.helpers import make_natural, make_swirl, LDR_FLAGS

TOUGH = REPO / "test_files" / "tough.png"

BC7E_L2 = (2 + 1) << BasisFlags.XUBC7_BASE_ENCODER_SHIFT
ENCODERS = [("bc7f", BasisFlags.XUBC7_BASE_ENCODER_BC7F), ("bc7e_l2", BC7E_L2)]


def need_flag(encoder):
    known = encoder.get_known_flags()
    if (known is None) or (not (known & BasisFlags.XUBC7_EXACT_OPAQUE_ALPHA)):
        skip_predates(encoder.backend_name, f"backend predates BasisFlags.XUBC7_EXACT_OPAQUE_ALPHA ({encoder.backend_name})")


def opaque_images():
    imgs = [("natural", make_natural(97, 61))]  # odd size: partial edge blocks
    if TOUGH.exists():   # else test_exact_opaque_alpha() fails or skips after the images it has
        try:
            from PIL import Image
        except ImportError:
            Image = None
        if Image is not None:
            imgs.append(("tough", np.asarray(Image.open(TOUGH).convert("RGBA")).copy()))
    return imgs


def alpha_counts(transcoder, data):
    a = transcoder.decode_rgba(data)[..., 3]
    return int(np.count_nonzero(a != 255)), int(np.count_nonzero(a == 254))


def test_exact_flag_constant_and_known(encoder):
    assert BasisFlags.XUBC7_EXACT_OPAQUE_ALPHA == 1 << 42
    need_flag(encoder)
    known = encoder.get_known_flags()
    assert known & BasisFlags.XUBC7_EXACT_OPAQUE_ALPHA
    assert known >> 43 == 0


def test_exact_kwarg_needs_the_flag(encoder):
    known = encoder.get_known_flags()
    if (known is not None) and (known & BasisFlags.XUBC7_EXACT_OPAQUE_ALPHA):
        pytest.skip("backend supports BasisFlags.XUBC7_EXACT_OPAQUE_ALPHA")
    with pytest.raises(ValueError):
        encoder.compress(make_swirl(16, 16), format=BTF.cXUBC7, xubc7_exact_opaque_alpha=True)


@pytest.mark.parametrize("enc_name,enc_bits", ENCODERS, ids=[n for n, _ in ENCODERS])
@pytest.mark.parametrize("quality,lrdo", [(100, 0), (75, 0), (75, 40)], ids=["q100", "q75", "q75_lrdo40"])
def test_exact_opaque_alpha(encoder, transcoder, enc_name, enc_bits, quality, lrdo):
    need_flag(encoder)
    total_254 = 0
    for img_name, img in opaque_images():
        assert np.all(img[..., 3] == 255)
        flags = LDR_FLAGS | enc_bits
        kw = dict(format=BTF.cXUBC7, quality=quality, effort=2, lrdo_level=lrdo)
        off = encoder.compress(img, flags=flags, **kw)
        # the kwarg and the flag bit are the same encode
        on = encoder.compress(img, flags=flags, xubc7_exact_opaque_alpha=True, **kw)
        assert encoder.compress(img, flags=flags | BasisFlags.XUBC7_EXACT_OPAQUE_ALPHA, **kw) == on
        off_bad, off_254 = alpha_counts(transcoder, off)
        on_bad, _ = alpha_counts(transcoder, on)
        log.info("%s %s q%d lrdo %d: off %d bytes (%d alpha != 255), on %d bytes (%d)", enc_name, img_name, quality, lrdo,
                 len(off), off_bad, len(on), on_bad)
        assert on_bad == 0, f"{enc_name} {img_name}: {on_bad} texels decode alpha != 255 with exact opaque alpha"
        total_254 += off_254
        if off_bad:
            assert on != off
    # The default (off) really does decode some opaque alpha as 254 here, so the check above proves the option works.
    assert total_254 > 0, f"{enc_name}: no alpha 254 with the option off; the test images no longer exercise it"
    if not TOUGH.exists():
        missing_env_file("BASISU_PY_REPO_DIR", "test_files/tough.png isn't there: only the generated image was checked")


def test_exact_mips_to_1x1(encoder, transcoder):
    need_flag(encoder)
    img = make_natural(37, 29)
    for _, enc_bits in ENCODERS:
        data = encoder.compress(img, format=BTF.cXUBC7, quality=90, effort=2, xubc7_exact_opaque_alpha=True,
                                flags=LDR_FLAGS | enc_bits | BasisFlags.GEN_MIPS_CLAMP)
        h = transcoder.open(data)
        try:
            levels = transcoder.get_levels(h)
            assert levels == 6  # 37x29 -> 1x1
            for lvl in range(levels):
                a = transcoder.decode_rgba_handle(h, level=lvl)[..., 3]
                assert np.all(a == 255), f"level {lvl}"
        finally:
            transcoder.close(h)


def test_exact_ignored_by_other_formats(encoder):
    need_flag(encoder)
    img = make_swirl(64, 64)
    for fmt in (BTF.cETC1S, BTF.cUASTC_LDR_4x4, BTF.cXUASTC_LDR_6x6, BTF.cASTC_LDR_6x6):
        a = encoder.compress(img, format=fmt, quality=80, effort=2, flags=LDR_FLAGS)
        b = encoder.compress(img, format=fmt, quality=80, effort=2, flags=LDR_FLAGS, xubc7_exact_opaque_alpha=True)
        assert a == b, fmt


def test_exact_alpha_image_keeps_translucent_texels(encoder, transcoder):
    # An image with alpha: the option only changes opaque blocks, translucent texels still round-trip closely.
    need_flag(encoder)
    img = make_swirl(64, 64, alpha=True)
    data = encoder.compress(img, format=BTF.cXUBC7, quality=100, effort=2, flags=LDR_FLAGS, xubc7_exact_opaque_alpha=True)
    a = transcoder.decode_rgba(data)[..., 3].astype(np.int32)
    src = img[..., 3].astype(np.int32)
    assert np.max(np.abs(a - src)) <= 16
    for by in range(0, 64, 4):
        for bx in range(0, 64, 4):
            if np.all(src[by:by + 4, bx:bx + 4] == 255):
                assert np.all(a[by:by + 4, bx:bx + 4] == 255), (bx, by)


def test_exact_wasm_matches_native():
    native = get_backend("enc", "native")
    wasm = get_backend("enc", "wasm")
    need_flag(native)
    need_flag(wasm)
    img = make_natural()
    for _, enc_bits in ENCODERS:
        for lrdo in (0, 50):
            kw = dict(format=BTF.cXUBC7, quality=75, effort=2, flags=LDR_FLAGS | enc_bits, lrdo_level=lrdo, xubc7_exact_opaque_alpha=True)
            assert native.compress(img, **kw) == wasm.compress(img, **kw), (enc_bits, lrdo)


def test_comp_flags_mirror_c_header():
    # BasisFlags mirrors every BU_COMP_FLAGS_* define of the C header (values and names).
    common = REPO / "encoder" / "basisu_wasm_api_common.h"
    if not common.exists():
        missing_env_file("BASISU_PY_REPO_DIR", "not in a source tree (the C headers aren't there)")
    defs = dict(re.findall(r"#define\s+BU_COMP_FLAGS_(\w+)\s+(\([0-9xXa-fA-FuUL <]+\))", common.read_text()))
    assert "XUBC7_EXACT_OPAQUE_ALPHA" in defs and "NORMAL_MAP" in defs
    for name, expr in defs.items():
        value = eval(re.sub(r"(?<=[0-9a-fA-F])(ULL|u)\b", "", expr))  # noqa: S307 - our own header's integer constants
        assert getattr(BasisFlags, name) == value, name
