# channel0/channel1 (source channel indices 0-3 for 1-/2-component targets: BC4/EAC R11 use channel 0, BC5/EAC RG11 use channels 0
# and 1. -1 = auto (the default): BC4/R11 R; BC5/RG11 R,G, or R,A if a .ktx2/.basis written by basisu has alpha) on the KTX2 transcode functions:
# omitting them is byte-identical to passing -1, -1; explicit channels reach the transcoder (BC4/BC5 of an opaque UASTC LDR 4x4 / XUASTC
# LDR 4x4 file give the source R / G); the defaults resolve to R,G (opaque) / R,A (alpha), ETC1S included; channel 3 of an opaque ETC1S
# file fails (BasisuTranscodeError); out of range values raise ValueError.
import numpy as np
import pytest

from basisu_py.constants import BasisTexFormat as BTF, TranscoderTextureFormat as TF
from basisu_py.errors import BasisuTranscodeError

from tests.helpers import make_swirl, LDR_FLAGS

W, H = 64, 40
ONE_TWO_CHANNEL = (TF.TF_BC4_R, TF.TF_BC5_RG, TF.TF_ETC2_EAC_R11, TF.TF_ETC2_EAC_RG11)


def decode_bc4(blocks, w, h):
    """Decodes BC4 (unsigned) 8-byte blocks to a HxW uint8 image (the standard 8-value / 6-value palettes, rounded)."""
    bw, bh = (w + 3) // 4, (h + 3) // 4
    b = np.frombuffer(blocks, dtype=np.uint8).reshape(bh * bw, 8)
    out = np.zeros((bh * 4, bw * 4), dtype=np.uint8)
    for i, blk in enumerate(b):
        r0, r1 = int(blk[0]), int(blk[1])
        if r0 > r1:
            pal = [r0, r1] + [((7 - k) * r0 + k * r1 + 3) // 7 for k in range(1, 7)]
        else:
            pal = [r0, r1] + [((5 - k) * r0 + k * r1 + 2) // 5 for k in range(1, 5)] + [0, 255]
        bits = int.from_bytes(bytes(blk[2:8]), "little")
        by, bx = divmod(i, bw)
        for t in range(16):
            out[by * 4 + t // 4, bx * 4 + t % 4] = pal[(bits >> (3 * t)) & 7]
    return out[:h, :w]


@pytest.fixture(params=[BTF.cUASTC_LDR_4x4, BTF.cXUASTC_LDR_4x4], ids=["uastc4x4", "xuastc4x4"])
def opaque_ktx2(request, encoder):
    img = make_swirl(W, H)   # opaque: alpha 255
    return img, encoder.compress(img, format=request.param, quality=100, effort=2, flags=LDR_FLAGS)


def test_default_channels_byte_identical(transcoder, opaque_ktx2):
    img, data = opaque_ktx2
    h = transcoder.open(data)
    try:
        transcoder.start_transcoding(h)
        for tf in ONE_TWO_CHANNEL:
            omitted = transcoder.transcode_tfmt_handle(h, tf)
            assert transcoder.transcode_tfmt_handle(h, tf, channel0=-1, channel1=-1) == omitted
            assert transcoder.transcode_tfmt_handle(h, tf, 0, 0, 0, 0, -1, -1) == omitted   # positional, same order
            assert transcoder.transcode_tfmt(data, tf, channel0=-1, channel1=-1) == omitted
    finally:
        transcoder.close(h)


def test_explicit_channels_reach_transcoder(transcoder, opaque_ktx2):
    img, data = opaque_ktx2
    src_r, src_g = img[..., 0].astype(int), img[..., 1].astype(int)
    h = transcoder.open(data)
    try:
        transcoder.start_transcoding(h)
        bc5 = transcoder.transcode_tfmt_handle(h, TF.TF_BC5_RG, channel0=0, channel1=1)
        blocks = np.frombuffer(bc5, dtype=np.uint8).reshape(-1, 16)
        r = decode_bc4(blocks[:, :8].tobytes(), W, H).astype(int)
        g = decode_bc4(blocks[:, 8:].tobytes(), W, H).astype(int)
        assert np.abs(r - src_r).mean() < 8.0
        assert np.abs(g - src_g).mean() < 8.0, "BC5 channel1=1 should hold the source green"

        bc4_g = decode_bc4(transcoder.transcode_tfmt_handle(h, TF.TF_BC4_R, channel0=1), W, H).astype(int)
        assert np.abs(bc4_g - src_g).mean() < 8.0, "BC4 channel0=1 should hold the source green"

        # EAC R11/RG11: explicit G differs from explicit R (the swirl's R and G differ).
        assert (transcoder.transcode_tfmt_handle(h, TF.TF_ETC2_EAC_RG11, channel0=0, channel1=1) !=
                transcoder.transcode_tfmt_handle(h, TF.TF_ETC2_EAC_RG11, channel0=0, channel1=0))
        assert (transcoder.transcode_tfmt_handle(h, TF.TF_ETC2_EAC_R11, channel0=1) !=
                transcoder.transcode_tfmt_handle(h, TF.TF_ETC2_EAC_R11, channel0=0))
    finally:
        transcoder.close(h)


@pytest.mark.parametrize("fmt", [BTF.cETC1S, BTF.cUASTC_LDR_4x4, BTF.cXUASTC_LDR_4x4, BTF.cXUBC7], ids=["etc1s", "uastc4x4", "xuastc4x4", "xubc7"])
@pytest.mark.parametrize("alpha", [False, True], ids=["opaque", "alpha"])
def test_default_rg_channels(transcoder, encoder, fmt, alpha):
    # BC5/RG11 default (-1, -1): R,G for a file without alpha, R,A for one with alpha (basisu v3.0); BC4/R11: R.
    img = make_swirl(W, H, alpha=alpha)
    data = encoder.compress(img, format=fmt, quality=100 if fmt != BTF.cETC1S else 75, effort=2, flags=LDR_FLAGS)
    h = transcoder.open(data)
    try:
        transcoder.start_transcoding(h)
        second = 3 if alpha else 1
        for tf in (TF.TF_BC5_RG, TF.TF_ETC2_EAC_RG11):
            assert transcoder.transcode_tfmt_handle(h, tf) == transcoder.transcode_tfmt_handle(h, tf, channel0=0, channel1=second)
        for tf in (TF.TF_BC4_R, TF.TF_ETC2_EAC_R11):
            assert transcoder.transcode_tfmt_handle(h, tf) == transcoder.transcode_tfmt_handle(h, tf, channel0=0)
        # The default's 2nd channel holds the source's G (opaque) or A (alpha).
        bc5 = np.frombuffer(transcoder.transcode_tfmt_handle(h, TF.TF_BC5_RG), dtype=np.uint8).reshape(-1, 16)
        g = decode_bc4(bc5[:, 8:].tobytes(), W, H).astype(int)
        assert np.abs(g - img[..., second].astype(int)).mean() < 8.0
        if (fmt == BTF.cETC1S) and (not alpha):
            # ETC1S without alpha slices has no channel 3: a precise error (the basisu tool's -transcode_channels wording).
            with pytest.raises(BasisuTranscodeError, match=r"channel 3 \(alpha\) requested as channel1 of BC5_RG, but the source has no "
                                                           r"alpha \(ETC1S without alpha slices\)"):
                transcoder.transcode_tfmt_handle(h, TF.TF_BC5_RG, channel0=0, channel1=3)
            with pytest.raises(BasisuTranscodeError, match=r"requested as channel0 of ETC2_EAC_R11"):
                transcoder.transcode_tfmt_handle(h, TF.TF_ETC2_EAC_R11, channel0=3)
            with pytest.raises(BasisuTranscodeError, match=r"requested as channel0 of BC5_RG"):
                transcoder.transcode_tfmt_handle(h, TF.TF_BC5_RG, channel0=3, channel1=3)
            # BC4/R11 don't use channel1, and the other targets ignore both.
            transcoder.transcode_tfmt_handle(h, TF.TF_BC4_R, channel0=0, channel1=3)
            transcoder.transcode_tfmt_handle(h, TF.TF_BC7_RGBA, channel0=3, channel1=3)
        else:
            # Channel 3 works with alpha slices, and the other opaque sources read alpha as 255.
            transcoder.transcode_tfmt_handle(h, TF.TF_BC5_RG, channel0=0, channel1=3)
    finally:
        transcoder.close(h)


@pytest.mark.parametrize("c0,c1", [(4, -1), (-2, -1), (0, 4), (0, -2)])
def test_out_of_range_channels_raise(transcoder, opaque_ktx2, c0, c1):
    _, data = opaque_ktx2
    h = transcoder.open(data)
    try:
        with pytest.raises(ValueError, match=r"expected an integer in \[-1,3\]"):
            transcoder.transcode_tfmt_handle(h, TF.TF_BC5_RG, channel0=c0, channel1=c1)
    finally:
        transcoder.close(h)
