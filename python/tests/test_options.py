# Compression options (BU_OPT_*: the generic bu_comp_params_set_option_u32() / get), key/value writing, and the transcoder's capability query.
import ctypes

import numpy as np
import pytest

from basisu_py.constants import BasisTexFormat as BTF, BasisFlags, BasisOption, BasisStat, TranscoderCaps, TranscoderTextureFormat as TF

from tests.conftest import skip_predates
from tests.helpers import make_swirl, LDR_FLAGS


def backend_of(encoder):
    b = encoder._native if encoder._native else encoder._wasm
    has = getattr(b, "has_options", None)
    if (getattr(b, "set_option_u32", None) is None) or ((has is not None) and (not has())):
        skip_predates(encoder.backend_name, f"backend predates the compression options ({encoder.backend_name})")
    return b


class Params:
    """A low level comp params object with one 16x16 RGBA image."""
    def __init__(self, encoder, b):
        self.b, self.p, self.ptr = b, b.new_params(), None
        rgba = make_swirl(16, 16, alpha=True).tobytes()
        self.ptr = b.alloc(len(rgba))
        if encoder._native:
            ctypes.memmove(self.ptr, rgba, len(rgba))
        else:
            b.write_bytes(self.ptr, rgba)
        assert b.set_image_rgba32(self.p, 0, self.ptr, 16, 16, 64)

    def close(self):
        self.b.delete_params(self.p)
        self.b.free(self.ptr)


def test_option_defaults_set_get(encoder):
    b = backend_of(encoder)
    p = Params(encoder, b)
    try:
        assert b.get_option_u32(p.p, BasisOption.NUM_THREADS) == 0
        assert b.get_option_u32(p.p, BasisOption.COMPUTE_STATS) == 1
        assert b.get_option_u32(p.p, BasisOption.SWIZZLE) == BasisOption.SWIZZLE_IDENTITY
        assert b.get_option_u32(p.p, BasisOption.FORCE_ALPHA) == 0
        assert b.set_option_u32(p.p, BasisOption.NUM_THREADS, 3) and b.get_option_u32(p.p, BasisOption.NUM_THREADS) == 3
        assert b.set_option_u32(p.p, BasisOption.SWIZZLE, 0x03000000) and b.get_option_u32(p.p, BasisOption.SWIZZLE) == 0x03000000
        # invalid ids and values are rejected and change nothing
        for opt, val in ((0, 1), (BasisOption.TOTAL, 1), (12345, 0), (BasisOption.COMPUTE_STATS, 2), (BasisOption.FORCE_ALPHA, 2),
                         (BasisOption.SWIZZLE, 0x04020100)):
            assert not b.set_option_u32(p.p, opt, val)
        assert b.get_option_u32(p.p, BasisOption.SWIZZLE) == 0x03000000
        assert b.get_option_u32(p.p, 12345) == 0
        # clear() resets every option to its default
        assert b.params_clear(p.p)
        assert b.get_option_u32(p.p, BasisOption.NUM_THREADS) == 0
        assert b.get_option_u32(p.p, BasisOption.SWIZZLE) == BasisOption.SWIZZLE_IDENTITY
    finally:
        p.close()


def test_compute_stats_option_low_level(encoder):
    b = backend_of(encoder)
    p = Params(encoder, b)
    try:
        assert b.set_option_u32(p.p, BasisOption.COMPUTE_STATS, 0)
        assert b.compress(p.p, BTF.cUASTC_LDR_4x4, 80, 2, LDR_FLAGS, 0.0)
        assert b.get_stat(p.p, BasisStat.VALID) == 0.0
        assert b.set_option_u32(p.p, BasisOption.COMPUTE_STATS, 1)
        assert b.compress(p.p, BTF.cUASTC_LDR_4x4, 80, 2, LDR_FLAGS, 0.0)
        assert b.get_stat(p.p, BasisStat.VALID) == 1.0
    finally:
        p.close()


def test_swizzle_helper():
    assert BasisOption.swizzle("rgba") == BasisOption.SWIZZLE_IDENTITY
    assert BasisOption.swizzle("rrra") == 0x03000000 == BasisOption.swizzle("0003")
    assert BasisOption.swizzle((2, 1, 0, 3)) == 0x03000102
    for bad in ("rgb", "rgbx", "0124", (0, 1, 2), (0, 1, 2, 4), (0, 1, 2, -1)):
        with pytest.raises(ValueError):
            BasisOption.swizzle(bad)


@pytest.mark.parametrize("fmt", [BTF.cETC1S, BTF.cUASTC_LDR_4x4, BTF.cXUASTC_LDR_6x6], ids=["etc1s", "uastc", "xuastc_6x6"])
def test_swizzle_equals_preswizzled_source(encoder, fmt):
    backend_of(encoder)
    img = make_swirl(64, 64, alpha=True)
    for spec, idx in (("bgra", [2, 1, 0, 3]), ("rrra", [0, 0, 0, 3]), ("aaar", [3, 3, 3, 0])):
        swz = encoder.compress(img, format=fmt, quality=80, effort=2, flags=LDR_FLAGS, swizzle=spec, compute_stats=False)
        pre = encoder.compress(np.ascontiguousarray(img[..., idx]), format=fmt, quality=80, effort=2, flags=LDR_FLAGS, compute_stats=False)
        assert swz == pre, spec


def test_force_alpha(encoder, transcoder):
    backend_of(encoder)
    img = make_swirl(32, 32, alpha=False)
    for fmt in (BTF.cETC1S, BTF.cUASTC_LDR_4x4):
        for force in (False, True):
            data = encoder.compress(img, format=fmt, quality=80, effort=2, flags=LDR_FLAGS, force_alpha=force)
            h = transcoder.open(data)
            try:
                assert transcoder.has_alpha(h) == force
            finally:
                transcoder.close(h)


def test_key_values_round_trip(encoder, transcoder):
    backend_of(encoder)
    kv = {"MyBinary": b"\x00\x01\x02\xff", "MyString": "hello", "Empty": b""}
    data = encoder.compress(make_swirl(16, 16), format=BTF.cUASTC_LDR_4x4, quality=80, effort=2, flags=LDR_FLAGS, key_values=kv)
    h = transcoder.open(data)
    try:
        assert transcoder.get_key_value(h, "MyBinary") == b"\x00\x01\x02\xff"
        assert transcoder.get_key_value(h, "MyString") == b"hello\x00"
        assert transcoder.get_key_value(h, "Empty") == b""
        assert transcoder.get_key_value(h, "KTXwriter") is not None  # the library's own keys are still there
    finally:
        transcoder.close(h)


@pytest.mark.parametrize("key,value", [("KTXorientation", b"rd"), ("ktxfoo", b"x"), ("BasisULibVers", b"1"), ("DeblockFilterID", b"1"),
                                       ("LDRUpconversionMultiplier", b"1"), ("", b"x"), ("x" * 256, b"x"), ("Big", b"x" * 65537),
                                       ("Nul\x00Key", b"x")],
                         ids=["ktx_prefix", "ktx_lower", "libvers", "deblock", "ldr_up", "empty_key", "long_key", "big_value", "nul_in_key"])
def test_key_values_rejected(encoder, key, value):
    backend_of(encoder)
    with pytest.raises(ValueError):
        encoder.compress(make_swirl(16, 16), format=BTF.cUASTC_LDR_4x4, quality=80, effort=2, flags=LDR_FLAGS, key_values={key: value})


def test_key_value_low_level_count_and_clear(encoder):
    b = backend_of(encoder)
    p = Params(encoder, b)
    try:
        assert b.get_total_key_values(p.p) == 0
        assert b.add_key_value(p.p, b"A", b"1") and b.add_key_value(p.p, b"B", b"2")
        assert b.add_key_value(p.p, b"A", b"3")  # replaces A
        assert b.get_total_key_values(p.p) == 2
        assert b.clear_key_values(p.p)
        assert b.get_total_key_values(p.p) == 0
    finally:
        p.close()


def test_transcoder_capabilities(transcoder):
    caps = transcoder.get_capabilities()
    if caps is None:
        skip_predates(transcoder.backend_name, f"backend predates bt_get_capabilities ({transcoder.backend_name})")
    assert caps & TranscoderCaps.KTX2
    assert caps & TranscoderCaps.KTX2_ZSTD
    assert caps & TranscoderCaps.XUASTC
    assert bool(caps & TranscoderCaps.JOB_POOL) == transcoder.is_job_pool_supported()
    assert transcoder.transcoder_format_is_compiled_in(TF.TF_BC7_RGBA)
    assert transcoder.transcoder_format_is_compiled_in(TF.TF_RGBA32)
    assert not transcoder.transcoder_format_is_compiled_in(TF.TOTAL)


def test_swizzle_with_generated_mips(encoder):
    # The mipmap path swizzles separately: a GEN_MIPS encode with a swizzle equals the encode of the pre-swizzled source.
    backend_of(encoder)
    img = make_swirl(64, 48, alpha=True)
    flags = LDR_FLAGS | BasisFlags.GEN_MIPS_CLAMP
    for fmt in (BTF.cETC1S, BTF.cUASTC_LDR_4x4):
        swz = encoder.compress(img, format=fmt, quality=80, effort=2, flags=flags, swizzle="0003", compute_stats=False)
        pre = encoder.compress(np.ascontiguousarray(img[..., [0, 0, 0, 3]]), format=fmt, quality=80, effort=2, flags=flags, compute_stats=False)
        assert swz == pre


def test_key_values_basis_output(encoder):
    # .basis output (no KTX2 flag) has its own key/value writer: extra keys are written, reserved ones still fail.
    backend_of(encoder)
    flags = BasisFlags.SRGB
    plain = encoder.compress(make_swirl(16, 16), format=BTF.cUASTC_LDR_4x4, quality=80, effort=2, flags=flags)
    with_kv = encoder.compress(make_swirl(16, 16), format=BTF.cUASTC_LDR_4x4, quality=80, effort=2, flags=flags, key_values={"MyKey": b"0123456789"})
    assert with_kv[:2] == plain[:2] and len(with_kv) > len(plain) and b"MyKey" in with_kv and b"0123456789" in with_kv
    with pytest.raises(ValueError):
        encoder.compress(make_swirl(16, 16), format=BTF.cUASTC_LDR_4x4, quality=80, effort=2, flags=flags, key_values={"BasisULibVers": b"1"})


def test_options_need_a_backend_with_options(encoder, monkeypatch):
    # A backend library without the options: swizzle/force_alpha/key_values raise (they'd change the output), num_threads/compute_stats don't.
    b = encoder._native if encoder._native else encoder._wasm
    if getattr(b, "has_options", None) is not None:
        monkeypatch.setattr(b, "has_options", lambda: False)   # the WASM wrapper: as if the module had no option exports
    else:
        monkeypatch.delattr(b, "set_option_u32", raising=False)  # the native module: as if it predated the setter
    img = make_swirl(16, 16)
    for kw in ({"swizzle": "rrra"}, {"force_alpha": True}, {"key_values": {"A": b"1"}}):
        with pytest.raises(ValueError):
            encoder.compress(img, format=BTF.cUASTC_LDR_4x4, quality=80, effort=2, flags=LDR_FLAGS, **kw)
    assert encoder.compress(img, format=BTF.cUASTC_LDR_4x4, quality=80, effort=2, flags=LDR_FLAGS, num_threads=2, compute_stats=False)
