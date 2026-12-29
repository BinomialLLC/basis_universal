# The LRDO level in flags bits 34-40 (BasisFlags.lrdo_level(), Encoder.compress(lrdo_level=)).
import os

import numpy as np
import pytest

from basisu_py.codec import BasisuEncodeError
from basisu_py.constants import BasisTexFormat as BTF, BasisFlags, BasisCompError, TranscoderTextureFormat as TF

from tests.conftest import log
from tests.helpers import make_swirl, psnr_rgb, LDR_FLAGS

LRDO_FORMATS = [
    ("xuastc_6x6_zstd", BTF.cXUASTC_LDR_6x6, BasisFlags.XUASTC_LDR_FULL_ZSTD),
    ("xuastc_6x6_arith", BTF.cXUASTC_LDR_6x6, BasisFlags.XUASTC_LDR_FULL_ARITH),
    ("xuastc_8x6_hybrid", BTF.cXUASTC_LDR_8x6, BasisFlags.XUASTC_LDR_HYBRID),
    ("xubc7", BTF.cXUBC7, 0),
    # plain ASTC LDR: the LZ RDO stage (blocks that compress smaller with Zstd), so KTX2 + Zstd
    ("astc_4x4_zstd", BTF.cASTC_LDR_4x4, BasisFlags.KTX2_UASTC_ZSTD),
    ("astc_8x8_zstd", BTF.cASTC_LDR_8x8, BasisFlags.KTX2_UASTC_ZSTD),
]

ASTC_LDR_FORMATS = [BTF.cASTC_LDR_4x4, BTF.cASTC_LDR_5x4, BTF.cASTC_LDR_5x5, BTF.cASTC_LDR_6x5, BTF.cASTC_LDR_6x6, BTF.cASTC_LDR_8x5,
                    BTF.cASTC_LDR_8x6, BTF.cASTC_LDR_10x5, BTF.cASTC_LDR_10x6, BTF.cASTC_LDR_8x8, BTF.cASTC_LDR_10x8, BTF.cASTC_LDR_10x10,
                    BTF.cASTC_LDR_12x10, BTF.cASTC_LDR_12x12]


def test_lrdo_flag_helper():
    assert BasisFlags.LRDO_LEVEL_SHIFT == 34 and BasisFlags.LRDO_LEVEL_MASK == 0x7F
    assert BasisFlags.lrdo_level(0) == 0
    assert BasisFlags.lrdo_level(50) == 50 << 34
    assert BasisFlags.lrdo_level(100) == 100 << 34
    assert BasisFlags.lrdo_level(np.int32(50)) == 50 << 34
    for bad in (-1, 101, 127, 2.5, True, "10", None):
        with pytest.raises(ValueError):
            BasisFlags.lrdo_level(bad)


def test_is_lrdo_supported(encoder):
    assert encoder.is_lrdo_supported(BTF.cXUBC7) is True
    assert encoder.is_lrdo_supported(BTF.cETC1S) is False
    assert encoder.is_lrdo_supported(BTF.cUASTC_LDR_4x4) is False
    assert encoder.is_lrdo_supported(BTF.cUASTC_HDR_4x4) is False
    assert encoder.is_lrdo_supported(1000) is False
    # XUASTC LDR LRDO is build-optional (BASISU_SUPPORT_XUASTC_LDR_LRDO): either answer is valid unless
    # BASISU_PY_EXPECT_LRDO=1 requires it to be compiled in.
    expect_lrdo = os.environ.get("BASISU_PY_EXPECT_LRDO", "") == "1"
    for fmt in (BTF.cXUASTC_LDR_6x6, BTF.cXUASTC_LDR_12x12):
        s = encoder.is_lrdo_supported(fmt)
        assert isinstance(s, bool)
        if expect_lrdo:
            assert s is True
    log.info("XUASTC LDR LRDO supported: %s", encoder.is_lrdo_supported(BTF.cXUASTC_LDR_6x6))
    # plain ASTC LDR's LZ RDO shares XUASTC LDR's RDO code: supported exactly when XUASTC LDR LRDO is
    for fmt in ASTC_LDR_FORMATS:
        assert encoder.is_lrdo_supported(fmt) is encoder.is_lrdo_supported(BTF.cXUASTC_LDR_6x6), fmt


@pytest.mark.parametrize("name,fmt,profile", LRDO_FORMATS, ids=[c[0] for c in LRDO_FORMATS])
def test_lrdo_changes_output(encoder, transcoder, name, fmt, profile):
    img = make_swirl(96, 96)
    flags = LDR_FLAGS | profile
    q = 100 if fmt in ASTC_LDR_FORMATS else 90  # (plain ASTC LDR has no quality setting: 100 avoids its warning)
    d0 = encoder.compress(img, format=fmt, quality=q, effort=2, flags=flags)
    d50 = encoder.compress(img, format=fmt, quality=q, effort=2, flags=flags, lrdo_level=50)
    d50b = encoder.compress(img, format=fmt, quality=q, effort=2, flags=flags | BasisFlags.lrdo_level(50))
    assert d50 == d50b, "lrdo_level= and the flag bits must give the same output"
    if encoder.is_lrdo_supported(fmt):
        assert d50 != d0, "LRDO level 50 didn't change the output"
    else:
        assert d50 == d0, "LRDO isn't compiled in for this format, but level 50 changed the output"

    p0 = psnr_rgb(img, transcoder.decode_rgba(d0))
    p50 = psnr_rgb(img, transcoder.decode_rgba(d50))
    log.info("%s: lrdo 0: %d bytes %.2f dB, lrdo 50: %d bytes %.2f dB", name, len(d0), p0, len(d50), p50)
    assert p50 > 20.0
    assert len(d50) <= len(d0) * 1.05

    # deterministic
    assert encoder.compress(img, format=fmt, quality=q, effort=2, flags=flags, lrdo_level=50) == d50


# the transcoder target that copies a plain ASTC LDR file's own blocks (same block size)
_ASTC_PASSTHROUGH_TF = {BTF.cASTC_LDR_4x4: TF.TF_ASTC_LDR_4X4_RGBA, BTF.cASTC_LDR_6x6: TF.TF_ASTC_LDR_6X6_RGBA, BTF.cASTC_LDR_8x8: TF.TF_ASTC_LDR_8X8_RGBA, BTF.cASTC_LDR_10x8: TF.TF_ASTC_LDR_10X8_RGBA}


def _ktx2_level0(data):
    """Level 0's bytes of a single-level KTX2 file (Zstd-decompressed if supercompressed), or None without Zstd support."""
    import struct
    scheme = struct.unpack_from("<I", data, 44)[0]
    ofs, ln, uln = struct.unpack_from("<3Q", data, 80)
    raw = bytes(data[ofs:ofs + ln])
    if scheme == 2:
        try:
            import compression.zstd as zstd
        except ImportError:
            try:
                import zstandard
            except ImportError:
                return None, scheme
            return zstandard.ZstdDecompressor().decompress(raw, max_output_size=uln), scheme
        raw = zstd.decompress(raw)
    assert len(raw) == uln
    return raw, scheme


@pytest.mark.parametrize("fmt", [BTF.cASTC_LDR_4x4, BTF.cASTC_LDR_6x6, BTF.cASTC_LDR_8x8, BTF.cASTC_LDR_10x8])
def test_lrdo_plain_astc(encoder, transcoder, fmt):
    """Plain ASTC LDR + LRDO (the LZ RDO stage): different blocks, a smaller Zstd file, still a valid plain ASTC file of that format
    that decodes close to the LRDO 0 output; the same blocks without Zstd (the model assumes Zstd level 6 either way).
    Note: with cAuto == astcg at effort 2, 4x4/6x6/8x8 LRDO 0 use the full 2D ASTC encoder while LRDO 40 uses astcg + LZ-RDO, which by default (the
    library's m_astc_lzrdo_full_cands, not settable from Python) also offers astcg's full ASTC blocks, so LRDO 40 blocks may be outside the XUASTC LDR
    subset (this test doesn't check the subset). 8x8 at LRDO > 20 also turns on SCD/deblocking; 10x8 has SCD on for both LRDO 0 and LRDO 40. Without
    deblocking (4x4/6x6 here) the LZ-RDO stage has no seam penalty."""
    img = make_swirl(128, 96)
    zf = LDR_FLAGS | BasisFlags.KTX2_UASTC_ZSTD
    d0 = encoder.compress(img, format=fmt, effort=2, flags=zf)
    d40 = encoder.compress(img, format=fmt, effort=2, flags=zf, lrdo_level=40)
    if not encoder.is_lrdo_supported(fmt):
        assert d40 == d0, "LRDO isn't compiled in, but level 40 changed the output"
        return
    assert d40 != d0
    assert len(d40) < len(d0), f"LRDO 40 didn't shrink the Zstd file ({len(d40)} vs {len(d0)} bytes)"
    for d in (d0, d40):
        h = transcoder.open(d)
        try:
            assert transcoder.is_astc_ldr(h) and transcoder.get_basis_tex_format(h) == fmt
        finally:
            transcoder.close(h)
    p0 = psnr_rgb(img, transcoder.decode_rgba(d0))
    p40 = psnr_rgb(img, transcoder.decode_rgba(d40))
    log.info("ASTC fmt %d: lrdo 0: %d bytes %.2f dB, lrdo 40: %d bytes %.2f dB", fmt, len(d0), p0, len(d40), p40)
    # 10x8: 2.5 dB bound; 8x8 also turns on SCD/deblocking at LRDO > 20 (4.0 dB bound). 4x4: 6.5 dB, re-baselined 2026-12-08 for the
    # plain-ASTC LZ-RDO seam-off rule (owner OK); was 2.5 (measured 5.06 dB before effort retune, 5.29 dB after; 0.43 dB before the rule).
    # 6x6: 3.5 dB, re-baselined 2026-12-09 after the LZ-RDO effort retune (was 2.5; measured 2.43 dB before retune, 2.499 dB after — 0.001 dB margin).
    max_drop = 6.5 if fmt == BTF.cASTC_LDR_4x4 else (3.5 if fmt == BTF.cASTC_LDR_6x6 else (2.5 if fmt == BTF.cASTC_LDR_10x8 else 4.0))
    assert p40 > 20.0 and p40 > p0 - max_drop, f"LRDO 40: {p40:.2f} dB vs LRDO 0 {p0:.2f} dB (bound {max_drop} dB)"
    # KTX2 without Zstd: the same blocks as the Zstd-6 file (the stage still runs, modelling Zstd level 6). The blocks come from the transcoder's
    # ASTC passthrough (the file's own ASTC format), so this needs no Python Zstd module; the no-Zstd file's raw level 0 proves it's a copy.
    n40 = encoder.compress(img, format=fmt, effort=2, flags=LDR_FLAGS, lrdo_level=40)
    tf = _ASTC_PASSTHROUGH_TF[fmt]
    a = transcoder.transcode_tfmt(d40, tf)
    b = transcoder.transcode_tfmt(n40, tf)
    raw_b, sb = _ktx2_level0(n40)
    assert sb == 0 and raw_b == b, "the ASTC passthrough isn't the no-Zstd file's level data"
    assert a == b, "KTX2 without Zstd: the LZ RDO blocks differ from the Zstd file's"
    raw_a, sa = _ktx2_level0(d40)
    assert sa == 2
    if raw_a is not None:  # (with a Python Zstd module: also the Zstd file's own level data)
        assert raw_a == a


_PLAIN_ASTC_VARIANTS = [
    # (id, format, extra flags, alpha source)
    ("linear_4x4", BTF.cASTC_LDR_4x4, 0, False),
    ("alpha_6x6", BTF.cASTC_LDR_6x6, BasisFlags.SRGB, True),
    ("mips_6x6", BTF.cASTC_LDR_6x6, BasisFlags.SRGB | BasisFlags.GEN_MIPS_CLAMP, False),
]


@pytest.mark.parametrize("name,fmt,extra,alpha", _PLAIN_ASTC_VARIANTS, ids=[v[0] for v in _PLAIN_ASTC_VARIANTS])
def test_lrdo_plain_astc_variants(encoder, transcoder, name, fmt, extra, alpha):
    """Plain ASTC LDR + LRDO 40 with a linear profile, alpha, or mips (KTX2 + Zstd): the file keeps its format, colour space and level count, every
    level transcodes (RGBA32 and the ASTC passthrough), it's smaller than LRDO 0, level 0 is within the PSNR bound, and an opaque source decodes to
    alpha 255 everywhere."""
    img = make_swirl(96, 80, alpha=alpha)
    flags = BasisFlags.KTX2_OUTPUT | BasisFlags.KTX2_UASTC_ZSTD | extra
    d0 = encoder.compress(img, format=fmt, effort=2, flags=flags)
    d40 = encoder.compress(img, format=fmt, effort=2, flags=flags, lrdo_level=40)
    if not encoder.is_lrdo_supported(fmt):
        assert d40 == d0, "LRDO isn't compiled in, but level 40 changed the output"
        return
    assert d40 != d0
    assert len(d40) < len(d0), f"LRDO 40 didn't shrink the Zstd file ({len(d40)} vs {len(d0)} bytes)"
    srgb = bool(extra & BasisFlags.SRGB)
    levels = []
    for d in (d0, d40):
        h = transcoder.open(d)
        try:
            assert transcoder.is_astc_ldr(h) and transcoder.get_basis_tex_format(h) == fmt
            assert transcoder.is_srgb(h) == srgb
            levels.append(transcoder.get_levels(h))
        finally:
            transcoder.close(h)
    want_levels = 7 if extra & BasisFlags.GEN_MIPS_CLAMP else 1  # 96x80: 7 levels down to 1x1
    assert levels == [want_levels, want_levels], levels
    for lvl in range(want_levels):
        rgba = transcoder.decode_rgba(d40, level=lvl)
        assert rgba.shape[0] == max(1, 80 >> lvl) and rgba.shape[1] == max(1, 96 >> lvl), (lvl, rgba.shape)
        if not alpha:
            assert int(rgba[..., 3].min()) == 255, f"level {lvl}: an opaque source decodes to alpha < 255"
        if fmt in _ASTC_PASSTHROUGH_TF:
            assert len(transcoder.transcode_tfmt(d40, _ASTC_PASSTHROUGH_TF[fmt], level=lvl)) > 0
    p0 = psnr_rgb(img, transcoder.decode_rgba(d0))
    p40 = psnr_rgb(img, transcoder.decode_rgba(d40))
    log.info("%s: lrdo 0: %d bytes %.2f dB, lrdo 40: %d bytes %.2f dB", name, len(d0), p0, len(d40), p40)
    assert p40 > 20.0 and p40 > p0 - 4.0, f"LRDO 40: {p40:.2f} dB vs LRDO 0 {p0:.2f} dB"


@pytest.mark.parametrize("fmt", [BTF.cETC1S, BTF.cUASTC_LDR_4x4])
def test_lrdo_ignored_by_other_formats(encoder, fmt):
    img = make_swirl(48, 48)
    d0 = encoder.compress(img, format=fmt, quality=90, effort=2, flags=LDR_FLAGS)
    d50 = encoder.compress(img, format=fmt, quality=90, effort=2, flags=LDR_FLAGS, lrdo_level=50)
    assert d0 == d50


def test_lrdo_kwarg_and_flags_conflict(encoder):
    with pytest.raises(ValueError):
        encoder.compress(make_swirl(16, 16), format=BTF.cXUBC7, flags=LDR_FLAGS | BasisFlags.lrdo_level(10), lrdo_level=20)


@pytest.mark.parametrize("bad_bits", [101 << 34, 127 << 34, 1 << 43, 1 << 63])
def test_invalid_upper_bits_fail(encoder, bad_bits):
    with pytest.raises(BasisuEncodeError) as ei:
        encoder.compress(make_swirl(16, 16), format=BTF.cXUASTC_LDR_6x6, quality=90, effort=2, flags=LDR_FLAGS | bad_bits)
    assert ei.value.error_code == BasisCompError.FAILED_INVALID_PARAMETERS
    assert ei.value.error_name == "FAILED_INVALID_PARAMETERS"
    assert encoder.last_stats is None
