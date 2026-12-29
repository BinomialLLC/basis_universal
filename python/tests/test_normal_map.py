# BasisFlags.NORMAL_MAP (bit 41, the CLI's -normal_map preset) and Encoder.compress(normal_map=True).
import pytest

from basisu_py.codec import BasisuEncodeError
from basisu_py.constants import BasisTexFormat as BTF, BasisFlags, BasisCompError

from tests.conftest import skip_predates
from tests.helpers import make_swirl, LDR_FLAGS

LINEAR_FLAGS = BasisFlags.KTX2_OUTPUT
NM_FORMATS = [("etc1s", BTF.cETC1S), ("uastc", BTF.cUASTC_LDR_4x4), ("xuastc_6x6", BTF.cXUASTC_LDR_6x6),
              ("xuastc_12x12", BTF.cXUASTC_LDR_12x12), ("astc_6x6", BTF.cASTC_LDR_6x6), ("xubc7", BTF.cXUBC7)]


def need_normal_map(encoder):
    known = encoder.get_known_flags()
    if (known is None) or (not (known & BasisFlags.NORMAL_MAP)):
        skip_predates(encoder.backend_name, f"backend predates BasisFlags.NORMAL_MAP ({encoder.backend_name})")


def test_normal_map_known_flag(encoder):
    assert BasisFlags.NORMAL_MAP == 1 << 41
    need_normal_map(encoder)
    assert encoder.get_known_flags() & BasisFlags.NORMAL_MAP


def test_normal_map_kwarg_needs_the_flag(encoder):
    known = encoder.get_known_flags()
    if (known is not None) and (known & BasisFlags.NORMAL_MAP):
        pytest.skip("backend supports BasisFlags.NORMAL_MAP")
    with pytest.raises(ValueError):
        encoder.compress(make_swirl(16, 16), format=BTF.cXUASTC_LDR_6x6, normal_map=True)


@pytest.mark.parametrize("name,fmt", NM_FORMATS, ids=[n for n, _ in NM_FORMATS])
def test_normal_map_encodes_linear(encoder, transcoder, name, fmt):
    need_normal_map(encoder)
    img = make_swirl(64, 64)
    data = encoder.compress(img, format=fmt, quality=80, effort=2, flags=LINEAR_FLAGS | BasisFlags.NORMAL_MAP)
    # normal_map=True on the default (sRGB) flags is the same encode
    assert encoder.compress(img, format=fmt, quality=80, effort=2, flags=LINEAR_FLAGS | BasisFlags.SRGB, normal_map=True) == data
    h = transcoder.open(data)
    try:
        assert not transcoder.is_srgb(h)
        # no deblocking: no DeblockFilterID in the file (the default deblocks XUASTC 12x12)
        assert transcoder.get_deblocking_filter_index(h) == 0
        assert transcoder.decode_rgba_handle(h).shape == (64, 64, 4)
    finally:
        transcoder.close(h)


def test_normal_map_changes_etc1s_and_xuastc_12x12(encoder, transcoder):
    need_normal_map(encoder)
    # Beyond plain linear: ETC1S endpoint/selector RDO and XUASTC 12x12 deblocking are off. (Quality 30: at high quality
    # ETC1S RDO can find nothing to merge on a small smooth image, e.g. this one at quality 80, and the outputs match.)
    img = make_swirl(64, 64)
    for fmt in (BTF.cETC1S, BTF.cXUASTC_LDR_12x12):
        nm = encoder.compress(img, format=fmt, quality=30, effort=2, flags=LINEAR_FLAGS | BasisFlags.NORMAL_MAP)
        lin = encoder.compress(img, format=fmt, quality=30, effort=2, flags=LINEAR_FLAGS)
        assert nm != lin
    lin = encoder.compress(img, format=BTF.cXUASTC_LDR_12x12, quality=80, effort=2, flags=LINEAR_FLAGS)
    h = transcoder.open(lin)
    try:
        assert transcoder.get_deblocking_filter_index(h) != 0
    finally:
        transcoder.close(h)


@pytest.mark.parametrize("bad", [BasisFlags.SRGB, BasisFlags.FORCE_DEBLOCKING], ids=["srgb", "force_deblocking"])
def test_normal_map_contradictions_fail(encoder, bad):
    need_normal_map(encoder)
    with pytest.raises(BasisuEncodeError) as ei:
        encoder.compress(make_swirl(16, 16), format=BTF.cXUASTC_LDR_6x6, quality=90, effort=2, flags=LINEAR_FLAGS | BasisFlags.NORMAL_MAP | bad)
    assert ei.value.error_code == BasisCompError.FAILED_INVALID_PARAMETERS
    assert encoder.last_stats is None
