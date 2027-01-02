# HDR encode + transcode round trips (UASTC HDR 4x4, ASTC HDR 6x6, UASTC HDR 6x6i), and the HDR map range
# (KTXmapRange) for source values too large for ASTC HDR.
import numpy as np
import pytest

from basisu_py.constants import BasisTexFormat as BTF, TranscoderTextureFormat as TF

from tests.conftest import log
from tests.helpers import make_hdr, log2_rgb_error, HDR_FLAGS

CASES = [
    ("uastc_hdr_4x4", BTF.cUASTC_HDR_4x4, 4, 4, 0.10),
    ("astc_hdr_6x6", BTF.cASTC_HDR_6x6, 6, 6, 0.15),
    ("uastc_hdr_6x6i", BTF.cUASTC_HDR_6x6, 6, 6, 0.15),
]


@pytest.mark.parametrize("name,fmt,bw,bh,max_log2_err", CASES, ids=[c[0] for c in CASES])
def test_hdr_round_trip(encoder, transcoder, name, fmt, bw, bh, max_log2_err):
    w, h = 50, 38
    img = make_hdr(w, h)
    data = encoder.compress(img, format=fmt, quality=100, effort=2, flags=HDR_FLAGS)

    handle = transcoder.open(data)
    try:
        assert transcoder.is_hdr(handle) and not transcoder.is_ldr(handle)
        assert transcoder.get_basis_tex_format(handle) == fmt
        assert (transcoder.get_block_width(handle), transcoder.get_block_height(handle)) == (bw, bh)

        dec = transcoder.decode_rgba_hdr_handle(handle)
        assert dec.shape == (h, w, 4) and dec.dtype == np.float32
        assert np.all(np.isfinite(dec))
        err = log2_rgb_error(img, dec)
        log.info("%s: %d bytes, mean |log2 error| %.4f", name, len(data), err)
        assert err <= max_log2_err

        # values in range: the map range is the identity
        assert transcoder.get_hdr_map_range(handle) == (1.0, 0.0)
        dec2 = transcoder.decode_rgba_hdr_handle(handle, apply_map_range=True)
        assert np.array_equal(dec, dec2)

        bc6h, tfmt, _, _ = transcoder.transcode_handle(handle, "BC6H")
        assert tfmt == TF.TF_BC6H and len(bc6h) == ((w + 3) // 4) * ((h + 3) // 4) * 16
    finally:
        transcoder.close(handle)


# max_log2_err: this image spans ~27 stops in 32x32 texels, which ASTC HDR 6x6 handles worse (the same error at any scale)
@pytest.mark.parametrize("name,fmt,max_log2_err", [("uastc_hdr_4x4", BTF.cUASTC_HDR_4x4, 0.2), ("astc_hdr_6x6", BTF.cASTC_HDR_6x6, 0.6)])
def test_hdr_map_range(encoder, transcoder, name, fmt, max_log2_err):
    # Peak far above the ASTC HDR maximum (65216): the encoder scales the image down and writes the scale.
    img = make_hdr(32, 32, peak=1.0e6)
    peak = float(img[..., :3].max())
    data = encoder.compress(img, format=fmt, quality=100, effort=2, flags=HDR_FLAGS)

    handle = transcoder.open(data)
    try:
        mr = transcoder.get_hdr_map_range(handle)
        assert mr is not None
        scale, offset = mr
        log.info("%s: KTXmapRange scale %f offset %f (peak %f)", name, scale, offset, peak)
        assert offset == 0.0
        assert scale == pytest.approx(peak / 65216.0, rel=1e-3)

        raw = transcoder.decode_rgba_hdr_handle(handle)            # default: values as stored
        mapped = transcoder.decode_rgba_hdr_handle(handle, apply_map_range=True)
    finally:
        transcoder.close(handle)

    assert float(raw[..., :3].max()) <= 65504.0
    assert np.array_equal(mapped[..., 3], raw[..., 3])
    assert float(mapped[..., :3].max()) == pytest.approx(peak, rel=0.1)
    assert np.allclose(mapped[..., :3], raw[..., :3] * np.float32(scale), rtol=1e-6)
    assert log2_rgb_error(img, mapped) < max_log2_err

    # the high-level helper agrees
    mapped2 = transcoder.decode_rgba_hdr(data, apply_map_range=True)
    assert np.array_equal(mapped, mapped2)
