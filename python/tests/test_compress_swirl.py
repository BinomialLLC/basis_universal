# LDR encode + transcode round trips for every major format family, all three XUASTC LDR profiles,
# square and non-square XUASTC block sizes.
import pytest

from basisu_py.constants import BasisTexFormat as BTF, BasisFlags

from tests.conftest import log
from tests.helpers import make_swirl, psnr_rgb, parse_ktx2_header, LDR_FLAGS, XUASTC_PROFILES

# (name, basis_tex_format, block w, block h, extra flags, quality, min RGB PSNR of the RGBA32 decode)
CASES = [
    ("etc1s", BTF.cETC1S, 4, 4, 0, 100, 24.0),
    ("uastc_ldr_4x4", BTF.cUASTC_LDR_4x4, 4, 4, 0, 100, 35.0),
    ("astc_ldr_6x6", BTF.cASTC_LDR_6x6, 6, 6, 0, 100, 28.0),
    ("xubc7", BTF.cXUBC7, 4, 4, 0, 100, 35.0),
    ("xubc7_q75", BTF.cXUBC7, 4, 4, 0, 75, 30.0),
]
for _p, _f in XUASTC_PROFILES.items():
    CASES.append((f"xuastc_6x6_{_p}", BTF.cXUASTC_LDR_6x6, 6, 6, _f, 100, 28.0))
    CASES.append((f"xuastc_8x6_{_p}", BTF.cXUASTC_LDR_8x6, 8, 6, _f, 100, 25.0))
    CASES.append((f"xuastc_8x6_{_p}_q70", BTF.cXUASTC_LDR_8x6, 8, 6, _f, 70, 23.0))
CASES.append(("xuastc_10x5_zstd_q80", BTF.cXUASTC_LDR_10x5, 10, 5, BasisFlags.XUASTC_LDR_FULL_ZSTD, 80, 22.0))


@pytest.mark.parametrize("name,fmt,bw,bh,extra,quality,min_psnr", CASES, ids=[c[0] for c in CASES])
def test_ldr_round_trip(encoder, transcoder, name, fmt, bw, bh, extra, quality, min_psnr):
    w, h = 100, 70  # not a multiple of any block size
    img = make_swirl(w, h, alpha=False)
    data = encoder.compress(img, format=fmt, quality=quality, effort=2, flags=LDR_FLAGS | extra)

    hdr = parse_ktx2_header(data)
    assert (hdr["width"], hdr["height"], hdr["levels"]) == (w, h, 1)

    handle = transcoder.open(data)
    try:
        assert transcoder.get_basis_tex_format(handle) == fmt
        assert (transcoder.get_block_width(handle), transcoder.get_block_height(handle)) == (bw, bh)
        assert transcoder.is_ldr(handle) and not transcoder.is_hdr(handle)
        assert transcoder.is_srgb(handle)

        rgba = transcoder.decode_rgba_handle(handle)
        assert rgba.shape == (h, w, 4)
        p = psnr_rgb(img, rgba)
        log.info("%s: %d bytes, RGB PSNR %.2f dB", name, len(data), p)
        assert p >= min_psnr

        # GPU formats: ASTC (block size from the file) and BC7
        astc, tfmt, abw, abh = transcoder.transcode_handle(handle, "ASTC")
        if fmt != BTF.cETC1S and fmt != BTF.cUASTC_LDR_4x4 and fmt != BTF.cXUBC7:
            assert (abw, abh) == (bw, bh)
        assert len(astc) == ((w + abw - 1) // abw) * ((h + abh - 1) // abh) * 16

        bc7, tfmt, _, _ = transcoder.transcode_handle(handle, "BC7")
        assert len(bc7) == ((w + 3) // 4) * ((h + 3) // 4) * 16
    finally:
        transcoder.close(handle)


def test_ldr_alpha_round_trip(encoder, transcoder):
    img = make_swirl(64, 64, alpha=True)
    data = encoder.compress(img, format=BTF.cXUASTC_LDR_6x6, quality=100, effort=2,
                            flags=LDR_FLAGS | BasisFlags.XUASTC_LDR_FULL_ZSTD)
    handle = transcoder.open(data)
    try:
        assert transcoder.has_alpha(handle)
        rgba = transcoder.decode_rgba_handle(handle)
    finally:
        transcoder.close(handle)
    d = rgba[..., 3].astype(int) - img[..., 3].astype(int)
    assert abs(d).mean() < 4.0
