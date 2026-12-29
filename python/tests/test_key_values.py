# KTX2 key/value access (bt_ktx2_get_total_key_values etc.), checked against an independent KVD parser.
from basisu_py.constants import BasisTexFormat as BTF, BasisFlags

from tests.helpers import make_swirl, make_hdr, parse_ktx2_key_values, LDR_FLAGS, HDR_FLAGS


def _check_against_parser(transcoder, data):
    want = parse_ktx2_key_values(data)
    assert want, "the file has no key/value data"
    h = transcoder.open(data)
    try:
        assert transcoder.get_total_key_values(h) == len(want)
        names = transcoder.get_key_names(h)
        assert [n.encode("utf-8") for n in names] == [k for k, _ in want]
        kv = transcoder.get_key_values(h)
        assert {k.encode("utf-8"): v for k, v in kv.items()} == dict(want)
        for k, v in want:
            assert transcoder.get_key_value(h, k.decode("utf-8")) == v
        assert transcoder.get_key_value(h, "NoSuchKey") is None
        return kv, h
    except Exception:
        transcoder.close(h)
        raise


def test_ldr_key_values(encoder, transcoder):
    data = encoder.compress(make_swirl(32, 32), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS)
    kv, h = _check_against_parser(transcoder, data)
    try:
        assert kv["KTXwriter"].startswith(b"Basis Universal")
        assert "KTXmapRange" not in kv
        assert transcoder.get_hdr_map_range(h) is None
    finally:
        transcoder.close(h)


def test_hdr_key_values(encoder, transcoder):
    data = encoder.compress(make_hdr(32, 32), format=BTF.cUASTC_HDR_4x4, quality=100, effort=2, flags=HDR_FLAGS)
    kv, h = _check_against_parser(transcoder, data)
    try:
        assert len(kv["KTXmapRange"]) == 8
        assert transcoder.get_hdr_map_range(h) == (1.0, 0.0)
    finally:
        transcoder.close(h)


def test_deblocking_key(encoder, transcoder):
    # 10x8 (>= 80 texels) gets the deblocking filter ID by default
    data = encoder.compress(make_swirl(80, 64), format=BTF.cXUASTC_LDR_10x8, quality=100, effort=2,
                            flags=LDR_FLAGS | BasisFlags.XUASTC_LDR_FULL_ZSTD)
    kv, h = _check_against_parser(transcoder, data)
    try:
        assert kv["DeblockFilterID"].startswith(b"1")
        assert transcoder.get_deblocking_filter_index(h) == 1
    finally:
        transcoder.close(h)

    data = encoder.compress(make_swirl(80, 64), format=BTF.cXUASTC_LDR_10x8, quality=100, effort=2,
                            flags=LDR_FLAGS | BasisFlags.XUASTC_LDR_FULL_ZSTD | BasisFlags.DISABLE_DEBLOCKING)
    kv, h = _check_against_parser(transcoder, data)
    try:
        assert "DeblockFilterID" not in kv
        assert transcoder.get_deblocking_filter_index(h) == 0
    finally:
        transcoder.close(h)


def test_low_level_key_value_api(encoder, transcoder):
    # sizes exclude terminators, a larger destination gets a 0 byte appended. (A too small destination or an invalid index is a caller
    # error, which asserts in Debug builds of the library, so it isn't probed here.)
    data = encoder.compress(make_swirl(16, 16), format=BTF.cETC1S, quality=100, effort=2, flags=LDR_FLAGS)
    want = parse_ktx2_key_values(data)
    b = transcoder._backend
    h = transcoder.open(data)
    try:
        hh = h.handle
        n = b.ktx2_get_total_key_values(hh)
        assert n == len(want)
        for i, (k, v) in enumerate(want):
            ks = b.ktx2_get_key_name_size(hh, i)
            vs = b.ktx2_get_key_value_size(hh, i)
            assert (ks, vs) == (len(k), len(v))
            ptr = transcoder._alloc(max(ks, vs) + 8)
            try:
                transcoder._write(ptr, b"\xee" * (max(ks, vs) + 8))
                assert b.ktx2_get_key_name(hh, i, ptr, ks)          # exact size: no terminator written
                assert transcoder._read(ptr, ks + 1) == k + b"\xee"
                assert b.ktx2_get_key_name(hh, i, ptr, ks + 1)      # one more: terminator
                assert transcoder._read(ptr, ks + 1) == k + b"\0"
                assert b.ktx2_get_key_value(hh, i, ptr, vs + 1)
                assert transcoder._read(ptr, vs + 1) == v + b"\0"
            finally:
                transcoder._free(ptr)
    finally:
        transcoder.close(h)


def test_hdr_map_range_invalid_and_missing_api(encoder, transcoder, monkeypatch):
    import struct
    import numpy as np
    data = encoder.compress(make_hdr(16, 16), format=BTF.cUASTC_HDR_4x4, quality=100, effort=2, flags=HDR_FLAGS)
    plain = transcoder.decode_rgba_hdr(data)
    h = transcoder.open(data)
    try:
        # invalid values from foreign files are ignored (None, with a logged warning)
        for scale, offset in ((0.0, 0.0), (-2.0, 0.0), (float("nan"), 0.0), (float("inf"), 0.0), (1.0, float("inf"))):
            monkeypatch.setattr(transcoder, "get_key_value", lambda hnd, name, s=scale, o=offset: struct.pack("<ff", s, o))
            assert transcoder.get_hdr_map_range(h) is None
        monkeypatch.undo()

        # a backend without key/value access: apply_map_range=True applies no map range instead of raising
        def no_kv(name):
            raise NotImplementedError(f"test: no {name}")
        monkeypatch.setattr(transcoder, "_kv_fn", no_kv)
        assert np.array_equal(transcoder.decode_rgba_hdr_handle(h, apply_map_range=True), plain)
    finally:
        transcoder.close(h)
