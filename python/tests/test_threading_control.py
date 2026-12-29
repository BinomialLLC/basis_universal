# Threading control: Encoder.compress(num_threads=) and the transcoder job pool (Transcoder.set_job_pool_threads()).
import pytest

from basisu_py.constants import BasisTexFormat as BTF, BasisFlags, TranscoderTextureFormat as TF, TranscodeDecodeFlags as TDF

from tests.helpers import make_swirl, make_hdr, LDR_FLAGS, HDR_FLAGS, dfd_flip
from tests.helpers import ASTC_HDR_WXH_FORMAT, make_std_astc_hdr_ktx2, astc_hdr_void_extent_mosaic


def test_compress_num_threads_same_output(encoder):
    img = make_swirl(256, 256, alpha=True)
    flags = LDR_FLAGS | BasisFlags.THREADED
    ref = encoder.compress(img, format=BTF.cXUASTC_LDR_6x6, quality=80, effort=2, flags=flags)
    for n in (1, 3):
        assert encoder.compress(img, format=BTF.cXUASTC_LDR_6x6, quality=80, effort=2, flags=flags, num_threads=n) == ref
    with pytest.raises(ValueError):
        encoder.compress(img, format=BTF.cXUASTC_LDR_6x6, num_threads=-1)


def test_job_pool(encoder, transcoder):
    assert transcoder.get_job_pool_threads() == 0
    assert transcoder.set_job_pool_threads(0)
    if not transcoder.is_job_pool_supported():
        # the WASM backend's single threaded module (or an older backend library): no pool
        assert not transcoder.set_job_pool_threads(2)
        assert transcoder.get_job_pool_threads() == 0
        pytest.skip(f"no job pool in this backend ({transcoder.backend_name})")
    data = encoder.compress(make_swirl(512, 384, alpha=True), format=BTF.cXUASTC_LDR_6x6, quality=80, effort=2, flags=LDR_FLAGS)
    h = transcoder.open(data)
    try:
        serial = {t: transcoder.transcode_tfmt_handle(h, t) for t in (TF.TF_RGBA32, TF.TF_BC7_RGBA, TF.TF_ASTC_LDR_4X4_RGBA)}
        serial_rgba = transcoder.decode_rgba_handle(h)
        for n in (1, 3):
            assert transcoder.set_job_pool_threads(n)
            assert transcoder.get_job_pool_threads() == n
            try:
                for t, ref in serial.items():
                    assert transcoder.transcode_tfmt_handle(h, t) == ref
                assert (transcoder.decode_rgba_handle(h) == serial_rgba).all()
            finally:
                assert transcoder.set_job_pool_threads(0)
        assert transcoder.get_job_pool_threads() == 0
        assert not transcoder.set_job_pool_threads(257)
        with pytest.raises(ValueError):
            transcoder.set_job_pool_threads(-1)
    finally:
        transcoder.close(h)


# Every KTX2 format the job pool threads, with the targets each one's threaded paths cover. 512x384 = 12288 4x4 blocks (6x6: 5958):
# above BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS (64) and two ETC1S chroma filter bands (BASISU_ETC1S_CHROMA_FILTER_MIN_BLOCKS_PER_BAND, 1024).
POOL_CASES = [
    ("etc1s", BTF.cETC1S, False, (TF.TF_RGBA32, TF.TF_BC7_RGBA, TF.TF_ETC1_RGB, TF.TF_ETC2_RGBA, TF.TF_BC1_RGB, TF.TF_BC3_RGBA)),
    ("uastc_ldr_4x4", BTF.cUASTC_LDR_4x4, False, (TF.TF_RGBA32, TF.TF_BC7_RGBA, TF.TF_ETC2_RGBA, TF.TF_ASTC_LDR_4X4_RGBA, TF.TF_BC3_RGBA)),
    ("xuastc_ldr_8x6", BTF.cXUASTC_LDR_8x6, False, (TF.TF_RGBA32, TF.TF_BC7_RGBA, TF.TF_ETC2_RGBA, TF.TF_ASTC_LDR_8X6_RGBA)),
    ("xubc7", BTF.cXUBC7, False, (TF.TF_RGBA32, TF.TF_BC7_RGBA, TF.TF_ETC2_RGBA, TF.TF_ASTC_LDR_4X4_RGBA)),
    ("uastc_hdr_4x4", BTF.cUASTC_HDR_4x4, True, (TF.TF_RGBA_HALF, TF.TF_BC6H, TF.TF_ASTC_HDR_4X4_RGBA, TF.TF_RGB_9E5)),
    # Standard ASTC HDR 4x4 (KTX2-read-only, not encodable): the DFD-flip twin of the UASTC HDR 4x4 file (model 167 -> 162), so its BC6H
    # goes through the ASTC decode + real-time BC6H encoder bands; 12288 blocks is above the 2048-block band minimum.
    ("astc_hdr_4x4", BTF.cASTC_HDR_4x4, True, (TF.TF_RGBA_HALF, TF.TF_RGB_HALF, TF.TF_BC6H, TF.TF_ASTC_HDR_4X4_RGBA, TF.TF_RGB_9E5)),
    ("astc_hdr_6x6", BTF.cASTC_HDR_6x6, True, (TF.TF_RGBA_HALF, TF.TF_BC6H, TF.TF_ASTC_HDR_6X6_RGBA)),
    ("uastc_hdr_6x6", BTF.cUASTC_HDR_6x6, True, (TF.TF_RGBA_HALF, TF.TF_BC6H, TF.TF_ASTC_HDR_6X6_RGBA)),
    # Standard ASTC HDR WxH (KTX2-read-only, not encodable): a 512x384 mosaic of HDR void extent blocks (each block a different color),
    # 5x4: 9888 blocks; 6x5: 6622; 10x6: 3328 (the band minimum is 256 blocks for 5x4 and 6x5, 128 for 10x6: many bands at 1, 3 and 7 extra
    # threads). BC6H bands hold whole BC6H block rows: 1 (H = 4), 4 (H = 5)
    # or 2 (H = 6) source block rows per BC6H row.
    ("astc_hdr_5x4", BTF.cASTC_HDR_5x4, True, (TF.TF_RGBA_HALF, TF.TF_RGB_HALF, TF.TF_BC6H, TF.TF_ASTC_HDR_5X4_RGBA, TF.TF_RGB_9E5)),
    ("astc_hdr_6x5", BTF.cASTC_HDR_6x5, True, (TF.TF_RGBA_HALF, TF.TF_RGB_HALF, TF.TF_BC6H, TF.TF_ASTC_HDR_6X5_RGBA, TF.TF_RGB_9E5)),
    ("astc_hdr_10x6", BTF.cASTC_HDR_10x6, True, (TF.TF_RGBA_HALF, TF.TF_RGB_HALF, TF.TF_BC6H, TF.TF_ASTC_HDR_10X6_RGBA, TF.TF_RGB_9E5)),
]


@pytest.mark.parametrize("name,fmt,hdr,targets", POOL_CASES, ids=[c[0] for c in POOL_CASES])
def test_job_pool_transcode_same_output(encoder, transcoder, name, fmt, hdr, targets):
    """KTX2 transcoding with the job pool gives the same bytes as without it, for every format and target (and with
    TranscodeDecodeFlags.HIGH_QUALITY, which turns on XUASTC/XUBC7's slower BC7 paths and 2-subset patterns in the real-time BC6H encoder
    for BC6H from ASTC HDR 6x6, UASTC HDR 6x6i and standard ASTC HDR 4x4-12x12, and with ETC1S_HIGH_QUALITY_CHROMA_FILTERING, which turns on
    ETC1S chroma filtering and its threaded post-pass)."""
    if not transcoder.is_job_pool_supported():
        pytest.skip(f"no job pool in this backend ({transcoder.backend_name})")
    assert transcoder.get_job_pool_threads() == 0
    wxh = {f: dims for dims, f in ASTC_HDR_WXH_FORMAT.items()}
    if fmt in wxh:
        bw, bh = wxh[fmt]
        data = make_std_astc_hdr_ktx2(512, 384, bw, bh, astc_hdr_void_extent_mosaic(((512 + bw - 1) // bw) * ((384 + bh - 1) // bh), seed=7))
    elif fmt == BTF.cASTC_HDR_4x4:
        data = dfd_flip(encoder.compress(make_hdr(512, 384), format=BTF.cUASTC_HDR_4x4, quality=100, effort=2, flags=HDR_FLAGS))
    elif hdr:
        q = 100 if fmt == BTF.cUASTC_HDR_4x4 else 75   # UASTC HDR 4x4 has no quality parameter (it warns below 100)
        data = encoder.compress(make_hdr(512, 384), format=fmt, quality=q, effort=2, flags=HDR_FLAGS)
    else:
        data = encoder.compress(make_swirl(512, 384, alpha=True), format=fmt, quality=75, effort=2, flags=LDR_FLAGS)
    h = transcoder.open(data)
    try:
        assert transcoder.get_basis_tex_format(h) == fmt
        cases = [(t, f) for t in targets for f in (0, TDF.HIGH_QUALITY, TDF.ETC1S_HIGH_QUALITY_CHROMA_FILTERING)]
        serial = {(t, f): transcoder.transcode_tfmt_handle(h, t, decode_flags=f) for t, f in cases}
        for n in (1, 3, 7):
            assert transcoder.set_job_pool_threads(n)
            try:
                for (t, f), ref in serial.items():
                    assert transcoder.transcode_tfmt_handle(h, t, decode_flags=f) == ref, \
                        f"{name} -> {transcoder.tfmt_name(t)}, flags {f}, {n} extra threads"
            finally:
                assert transcoder.set_job_pool_threads(0)
    finally:
        transcoder.close(h)
