# The KTX2 info / format conveniences: TranscoderTextureFormat as an IntEnum, Transcoder.get_supported_formats() /
# is_format_supported(), get_ktx2_info() / get_ktx2_level_info() (KTX2Info / KTX2LevelInfo), get_level_num_stripes() (the C API's
# bt_ktx2_get_level_num_stripes()), format_info() (TranscoderFormatInfo), the use_job_pool argument and get_key_value_str().
import enum
import pickle

import numpy as np
import pytest

from basisu_py.constants import (BasisFlags, BasisTexFormat as BTF, RTEncodeFlags as RF, TranscodeDecodeFlags as DF,
                                 TranscoderTextureFormat as TF)
from basisu_py import KTX2Info, KTX2LevelInfo, TranscoderFormatInfo

from tests.conftest import skip_predates
from tests.helpers import make_hdr, make_swirl, LDR_FLAGS, HDR_FLAGS


# ---------------------------------------------------------------------------------------------------------------------------------------
# TranscoderTextureFormat as an IntEnum (no backend needed)
# ---------------------------------------------------------------------------------------------------------------------------------------
def test_tf_intenum_compat():
    assert issubclass(TF, enum.IntEnum)
    assert isinstance(TF.TF_BC7_RGBA, int) and TF.TF_BC7_RGBA == 6 and TF.TF_ETC2_RGB == 41
    # TOTAL stays a plain int (not a member), the gap at 7 isn't a member
    assert TF.TOTAL == 55 and type(TF.TOTAL) is int
    assert len(TF) == 54 and [int(t) for t in TF] == [t for t in range(55) if t != 7]
    assert "TOTAL" not in TF.__members__
    for bad in (7, 55, -1):
        with pytest.raises(ValueError):
            TF(bad)
    # int behaviour: formatting, arithmetic, dict keys, comparisons
    t = TF.TF_ASTC_LDR_6X6_RGBA
    assert f"{t}" == "31" and f"{t:d}" == "31" and str(t) == "31" and f"{t:#x}" == "0x1f" and "%d" % t == "31"
    assert t + 1 == 32 and {31: "x"}[t] == "x" and t < TF.TOTAL and hash(t) == hash(31)
    assert pickle.loads(pickle.dumps(t)) is t
    # name lookups
    assert TF["TF_BC1_RGB"] is TF.TF_BC1_RGB and TF(2).name == "TF_BC1_RGB"
    for name in ("TF_BC7_RGBA", "bc7_rgba", " Bc7_Rgba ", "tf_bc7_rgba"):
        assert TF.from_name(name) is TF.TF_BC7_RGBA
    with pytest.raises(ValueError):
        TF.from_name("BC8")
    with pytest.raises(ValueError):
        TF.from_name("TOTAL")
    with pytest.raises(TypeError):
        TF.from_name(6)


def test_tf_members_accepted_everywhere(transcoder):
    # Members go to both backends' raw functions as ints (pybind11 / wasmtime take int subclasses).
    for t in TF:
        assert transcoder.basis_get_bytes_per_block_or_pixel(t) == transcoder.basis_get_bytes_per_block_or_pixel(int(t))
        assert transcoder.tfmt_name(t) == t.name == transcoder.tfmt_name(int(t))
    assert transcoder.tfmt_name(7) == "UNKNOWN(7)" and transcoder.tfmt_name(TF.TOTAL) == "UNKNOWN(55)"


# ---------------------------------------------------------------------------------------------------------------------------------------
# Test files
# ---------------------------------------------------------------------------------------------------------------------------------------
_FILES = {}


def _file(encoder, kind):
    key = (encoder.backend_name, kind)
    if key not in _FILES:
        if kind == "etc1s":
            d = encoder.compress(make_swirl(40, 24, alpha=True), format=BTF.cETC1S, quality=60, effort=2, flags=LDR_FLAGS | BasisFlags.GEN_MIPS_CLAMP)
        elif kind == "uastc":
            d = encoder.compress(make_swirl(32, 32), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS)
        elif kind == "xuastc6x6":
            d = encoder.compress(make_swirl(48, 30), format=BTF.cXUASTC_LDR_6x6, quality=75, effort=2, flags=LDR_FLAGS)
        elif kind == "astc8x5":
            d = encoder.compress(make_swirl(40, 20), format=BTF.cASTC_LDR_8x5, quality=75, effort=2, flags=LDR_FLAGS)
        elif kind == "xuastc_striped":   # 256x256 XUASTC LDR 4x4: level 0 is split into 2 stripes by default
            d = encoder.compress(make_swirl(256, 256), format=BTF.cXUASTC_LDR_4x4, quality=75, effort=2, flags=LDR_FLAGS | BasisFlags.GEN_MIPS_CLAMP)
        elif kind == "xuastc_unstriped":
            d = encoder.compress(make_swirl(256, 256), format=BTF.cXUASTC_LDR_4x4, quality=75, effort=2,
                                 flags=LDR_FLAGS | BasisFlags.XUASTC_LDR_NO_STRIPES)
        elif kind == "xubc7":
            d = encoder.compress(make_swirl(512, 256), format=BTF.cXUBC7, quality=75, effort=2, flags=LDR_FLAGS)
        elif kind == "hdr4x4":
            d = encoder.compress(make_hdr(32, 32), format=BTF.cUASTC_HDR_4x4, quality=100, effort=2, flags=HDR_FLAGS)
        elif kind == "hdr6x6":
            d = encoder.compress(make_hdr(36, 24), format=BTF.cASTC_HDR_6x6, quality=100, effort=2, flags=HDR_FLAGS)
        else:
            raise KeyError(kind)
        _FILES[key] = d
    return _FILES[key]


ALL_KINDS = ("etc1s", "uastc", "xuastc6x6", "astc8x5", "xuastc_striped", "xubc7", "hdr4x4", "hdr6x6")


def _require_stripes(tr):
    if tr._num_stripes_fn() is None:
        skip_predates(tr.backend_name, f"{tr.backend_name} transcoder backend predates bt_ktx2_get_level_num_stripes()")


# ---------------------------------------------------------------------------------------------------------------------------------------
# get_supported_formats() / is_format_supported()
# ---------------------------------------------------------------------------------------------------------------------------------------
@pytest.mark.parametrize("kind", ALL_KINDS)
def test_supported_formats(encoder, transcoder, kind):
    tr = transcoder
    with tr.open(_file(encoder, kind)) as h:
        btf = tr.get_basis_tex_format(h)
        sup = tr.get_supported_formats(h)
        exp = [t for t in range(TF.TOTAL) if t != 7 and tr.basis_is_format_supported(t, btf)]
        if tr._ktx2_file_supports_fn() is not None:
            # Per-file check (ktx2_transcoder::is_transcode_format_supported) enforces PVRTC1 power-of-2 dimensions
            # across all LDR KTX2 formats: ceil4(w)xceil4(h) for ETC1S/UASTC LDR 4x4, pixel wxh for all others.
            info = tr.get_ktx2_info(h)
            block_grid = btf in (BTF.cETC1S, BTF.cUASTC_LDR_4x4)
            ew = ((info.width + 3) & ~3) if block_grid else info.width
            eh = ((info.height + 3) & ~3) if block_grid else info.height
            pvrtc_pot = (ew > 0 and (ew & (ew - 1)) == 0) and (eh > 0 and (eh & (eh - 1)) == 0)
            if not pvrtc_pot:
                exp = [t for t in exp if t not in (TF.TF_PVRTC1_4_RGB, TF.TF_PVRTC1_4_RGBA)]
        assert sup == exp
        assert all(type(t) is TF for t in sup) and sup == sorted(sup)
        for t in range(TF.TOTAL):
            if t == 7:
                assert tr.is_format_supported(h, t) == bool(tr.basis_is_format_supported(t, btf))
            else:
                assert tr.is_format_supported(h, t) == (t in sup)
        for t in TF:
            assert tr.is_format_supported(h, t) == (t in sup)
        # the rule transcode_tfmt_handle() enforces
        for t in TF:
            if t not in sup:
                with pytest.raises(ValueError):
                    tr.transcode_tfmt_handle(h, t)
        for bad in (-1, TF.TOTAL, 2 ** 40, True, None, "TF_BC7_RGBA", 6.0):
            assert tr.is_format_supported(h, bad) is False
        hdr = tr.is_hdr(h)
        assert all(bool(tr.basis_transcoder_format_is_hdr(t)) == hdr for t in sup)


def test_supported_formats_astc_rules(encoder, transcoder):
    tr = transcoder
    with tr.open(_file(encoder, "xuastc6x6")) as h:
        astc = [t for t in tr.get_supported_formats(h) if tr.basis_transcoder_texture_format_is_astc(t)]
        assert astc == [TF.TF_ASTC_LDR_4X4_RGBA, TF.TF_ASTC_LDR_6X6_RGBA]
    with tr.open(_file(encoder, "astc8x5")) as h:
        astc = [t for t in tr.get_supported_formats(h) if tr.basis_transcoder_texture_format_is_astc(t)]
        assert astc == [TF.TF_ASTC_LDR_4X4_RGBA, TF.TF_ASTC_LDR_8X5_RGBA]
    with tr.open(_file(encoder, "hdr6x6")) as h:
        assert TF.TF_ASTC_HDR_6X6_RGBA in tr.get_supported_formats(h) and TF.TF_ASTC_HDR_4X4_RGBA not in tr.get_supported_formats(h)
    with tr.open(_file(encoder, "hdr4x4")) as h:
        assert TF.TF_ASTC_HDR_4X4_RGBA in tr.get_supported_formats(h) and TF.TF_ASTC_HDR_6X6_RGBA not in tr.get_supported_formats(h)


def test_supported_formats_handle_errors(encoder, transcoder):
    tr = transcoder
    h = tr.open(_file(encoder, "uastc"))
    h.close()
    for fn in (lambda x: tr.get_supported_formats(x), lambda x: tr.is_format_supported(x, TF.TF_RGBA32), lambda x: tr.get_ktx2_info(x),
               lambda x: tr.get_ktx2_level_info(x), lambda x: tr.get_level_num_stripes(x), lambda x: tr.get_key_value_str(x, "KTXwriter")):
        with pytest.raises(ValueError):
            fn(h)
        with pytest.raises(TypeError):
            fn(None)


# ---------------------------------------------------------------------------------------------------------------------------------------
# KTX2Info / KTX2LevelInfo
# ---------------------------------------------------------------------------------------------------------------------------------------
_NAMES = {"etc1s": "ETC1S", "uastc": "UASTC LDR 4x4", "xuastc6x6": "XUASTC LDR 6x6", "astc8x5": "ASTC LDR 8x5",
          "xuastc_striped": "XUASTC LDR 4x4", "xubc7": "XUBC7", "hdr4x4": "UASTC HDR 4x4", "hdr6x6": "ASTC HDR 6x6"}


@pytest.mark.parametrize("kind", ALL_KINDS)
def test_ktx2_info(encoder, transcoder, kind):
    tr = transcoder
    with tr.open(_file(encoder, kind)) as h:
        i = tr.get_ktx2_info(h)
        assert isinstance(i, KTX2Info)
        with pytest.raises(Exception):
            i.width = 1   # frozen
        assert i.format_name == _NAMES[kind]
        same = {"width": tr.get_width, "height": tr.get_height, "levels": tr.get_levels, "layers": tr.get_layers, "faces": tr.get_faces,
                "basis_tex_format": tr.get_basis_tex_format, "block_width": tr.get_block_width, "block_height": tr.get_block_height,
                "has_alpha": tr.has_alpha, "is_srgb": tr.is_srgb, "is_hdr": tr.is_hdr, "is_ldr": tr.is_ldr, "is_video": tr.is_video,
                "is_etc1s": tr.is_etc1s, "is_uastc_ldr_4x4": tr.is_uastc_ldr_4x4, "is_xuastc_ldr": tr.is_xuastc_ldr,
                "is_astc_ldr": tr.is_astc_ldr, "is_xubc7": tr.is_xubc7, "is_hdr_4x4": tr.is_hdr_4x4, "is_hdr_6x6": tr.is_hdr_6x6,
                "deblocking_filter_index": tr.get_deblocking_filter_index, "dfd_flags": tr.get_dfd_flags,
                "dfd_total_samples": tr.get_dfd_total_samples, "dfd_channel_id0": tr.get_dfd_channel_id0,
                "dfd_channel_id1": tr.get_dfd_channel_id1, "dfd_color_model": tr.get_dfd_color_model,
                "dfd_color_primaries": tr.get_dfd_color_primaries, "dfd_transfer_func": tr.get_dfd_transfer_func,
                "ldr_hdr_upconversion_nit_multiplier": tr.get_ldr_hdr_upconversion_nit_multiplier}
        for field, fn in same.items():
            assert getattr(i, field) == fn(h), field
        assert i.is_cubemap == (i.faces == 6)
        assert i.hdr_map_range == (tr.get_hdr_map_range(h) if i.is_hdr else None)
        if i.is_hdr:
            assert i.hdr_map_range == (1.0, 0.0)


@pytest.mark.parametrize("kind", ALL_KINDS)
def test_ktx2_level_info(encoder, transcoder, kind):
    tr = transcoder
    with tr.open(_file(encoder, kind)) as h:
        stripes = tr._num_stripes_fn() is not None
        for lv in range(tr.get_levels(h)):
            li = tr.get_ktx2_level_info(h, lv)
            assert isinstance(li, KTX2LevelInfo) and (li.level, li.layer, li.face) == (lv, 0, 0)
            assert li.orig_width == tr.get_level_orig_width(h, lv) and li.orig_height == tr.get_level_orig_height(h, lv)
            assert li.actual_width == tr.get_level_actual_width(h, lv) and li.actual_height == tr.get_level_actual_height(h, lv)
            assert li.num_blocks_x == tr.get_level_num_blocks_x(h, lv) and li.num_blocks_y == tr.get_level_num_blocks_y(h, lv)
            assert li.total_blocks == tr.get_level_total_blocks(h, lv)
            assert li.alpha_flag == tr.get_level_alpha_flag(h, lv) and li.iframe_flag == tr.get_level_iframe_flag(h, lv)
            if stripes:
                assert li.num_stripes == tr.get_level_num_stripes(h, lv) and 1 <= li.num_stripes <= 16
            else:
                assert li.num_stripes is None
        # the argument checks
        for bad in ((tr.get_levels(h), 0, 0), (0, 1, 0), (0, 0, 1), (-1, 0, 0)):
            with pytest.raises(ValueError):
                tr.get_ktx2_level_info(h, *bad)
            with pytest.raises(ValueError):
                tr.get_level_num_stripes(h, *bad)
        for bad in ((True, 0, 0), (0, None, 0), (0, 0, 1.0)):
            with pytest.raises(TypeError):
                tr.get_ktx2_level_info(h, *bad)
            with pytest.raises(TypeError):
                tr.get_level_num_stripes(h, *bad)


def test_num_stripes(encoder, transcoder):
    tr = transcoder
    _require_stripes(tr)
    for kind in ("etc1s", "uastc", "xuastc6x6", "astc8x5", "hdr4x4", "hdr6x6", "xuastc_unstriped"):
        with tr.open(_file(encoder, kind)) as h:
            assert [tr.get_level_num_stripes(h, lv) for lv in range(tr.get_levels(h))] == [1] * tr.get_levels(h), kind
    with tr.open(_file(encoder, "xuastc_striped")) as h:
        counts = [tr.get_level_num_stripes(h, lv) for lv in range(tr.get_levels(h))]
        assert counts[0] == 2 and counts[-1] == 1, counts
    with tr.open(_file(encoder, "xubc7")) as h:
        assert tr.get_level_num_stripes(h, 0) > 1
    # also on a fresh handle, before any transcode (it calls start_transcoding() itself)
    with tr.open(_file(encoder, "xuastc_striped")) as h:
        assert tr.get_ktx2_level_info(h, 0).num_stripes == 2


def _build_multi_xuastc(encoder, tex_type, num_images, size):
    # A multi-image XUASTC LDR 4x4 file (2D array or cubemap) through the low-level encoder API, each image a different hue.
    from tests.test_mips import Params, backend_of
    p = Params(encoder, backend_of(encoder))
    try:
        for i in range(num_images):
            img = make_swirl(size, size, alpha=True)
            img[..., 0] = (img[..., 0].astype(np.int32) + 40 * i) % 256
            assert p.level0(i, img)
        data = p.compress(BTF.cXUASTC_LDR_4x4, BasisFlags.KTX2_OUTPUT | BasisFlags.SRGB | BasisFlags.GEN_MIPS_CLAMP | tex_type)
        assert data is not None
        return data
    finally:
        p.close()


@pytest.mark.parametrize("kind", ("array", "cubemap"))
def test_ktx2_level_info_layers_faces(encoder, transcoder, kind):
    # Every (level, layer, face) of a 3-layer array and a cubemap: the layer and face arguments reach the library in the right order
    # (swapping them would raise or return the wrong image's values), and level 0 of each 256x256 image is striped.
    tr = transcoder
    key = (encoder.backend_name, "multi_" + kind)
    if key not in _FILES:
        _FILES[key] = (_build_multi_xuastc(encoder, BasisFlags.TEXTURE_TYPE_2D_ARRAY, 3, 256) if kind == "array" else
                       _build_multi_xuastc(encoder, BasisFlags.TEXTURE_TYPE_CUBEMAP_ARRAY, 6, 256))
    stripes = tr._num_stripes_fn() is not None
    with tr.open(_FILES[key]) as h:
        info = tr.get_ktx2_info(h)
        assert (info.layers, info.faces) == ((3, 1) if kind == "array" else (0, 6))
        assert info.is_cubemap == (kind == "cubemap") and info.format_name == "XUASTC LDR 4x4"
        for lv in range(info.levels):
            for ly in range(max(info.layers, 1)):
                for f in range(info.faces):
                    li = tr.get_ktx2_level_info(h, lv, ly, f)
                    assert (li.level, li.layer, li.face) == (lv, ly, f)
                    assert (li.orig_width, li.orig_height) == (tr.get_level_orig_width(h, lv, ly, f), tr.get_level_orig_height(h, lv, ly, f))
                    assert li.total_blocks == tr.get_level_total_blocks(h, lv, ly, f)
                    assert li.alpha_flag == tr.get_level_alpha_flag(h, lv, ly, f)
                    if stripes:
                        assert li.num_stripes == tr.get_level_num_stripes(h, lv, ly, f)
                        if lv == 0:
                            assert li.num_stripes >= 2, (ly, f, li.num_stripes)
        # one past the last layer / face is out of range
        with pytest.raises(ValueError):
            tr.get_ktx2_level_info(h, 0, max(info.layers, 1), 0)
        with pytest.raises(ValueError):
            tr.get_ktx2_level_info(h, 0, 0, info.faces)


def test_num_stripes_corrupt(encoder, transcoder):
    # Unreadable stripe data (bytes 1-12 of the striped level 0's data flipped): num_stripes is 0, no exception (the C API returns 0 without a
    # caller error), and the other levels still report their counts.
    import struct
    tr = transcoder
    _require_stripes(tr)
    good = _file(encoder, "xuastc_striped")
    off = struct.unpack_from("<Q", good, 80)[0]   # level 0's byteOffset in the KTX2 level index
    with tr.open(good) as h:
        want_last = tr.get_level_num_stripes(h, tr.get_levels(h) - 1)
        assert tr.get_level_num_stripes(h, 0) == 2
    for i in (1, 4, 12):
        d = bytearray(good)
        d[off + i] ^= 0xFF
        with tr.open(bytes(d)) as h:
            assert tr.get_level_num_stripes(h, 0) == 0, i
            assert tr.get_ktx2_level_info(h, 0).num_stripes == 0, i
            assert tr.get_level_num_stripes(h, tr.get_levels(h) - 1) == want_last


def test_num_stripes_older_backend(encoder, transcoder, monkeypatch):
    tr = transcoder
    if tr.backend_name == "NATIVE":
        monkeypatch.delattr(tr._backend, "ktx2_get_level_num_stripes", raising=False)
    else:
        monkeypatch.setattr(tr._backend, "has_ktx2_level_num_stripes", lambda: False)
        with pytest.raises(NotImplementedError):
            tr._backend.ktx2_get_level_num_stripes(1, 0, 0, 0)
    with tr.open(_file(encoder, "xuastc_striped")) as h:
        assert tr.get_ktx2_level_info(h, 0).num_stripes is None
        assert tr.get_ktx2_info(h).format_name == "XUASTC LDR 4x4"
        with pytest.raises(NotImplementedError):
            tr.get_level_num_stripes(h, 0)


def test_ktx2_info_without_key_values(encoder, transcoder, monkeypatch):
    # A backend library that predates key/value access: hdr_map_range is None, nothing raises.
    tr = transcoder

    def no_kv(name):
        raise NotImplementedError(f"test: no {name}")
    monkeypatch.setattr(tr, "_kv_fn", no_kv)
    with tr.open(_file(encoder, "hdr4x4")) as h:
        assert tr.get_ktx2_info(h).hdr_map_range is None


# ---------------------------------------------------------------------------------------------------------------------------------------
# format_info()
# ---------------------------------------------------------------------------------------------------------------------------------------
def test_format_info_all(transcoder):
    tr = transcoder
    for t in TF:
        fi = tr.format_info(t)
        assert isinstance(fi, TranscoderFormatInfo) and fi.tfmt is t and fi.name == t.name
        assert fi == tr.format_info(int(t)) == tr.format_info(t.name) == tr.format_info(t.name[3:].lower())
        assert fi.is_compressed == (not tr.basis_transcoder_format_is_uncompressed(t))
        assert fi.bytes_per_block_or_pixel == tr.basis_get_bytes_per_block_or_pixel(t)
        assert fi.is_hdr == bool(tr.basis_transcoder_format_is_hdr(t)) and fi.is_astc == bool(tr.basis_transcoder_texture_format_is_astc(t))
        assert fi.has_alpha == bool(tr.basis_transcoder_format_has_alpha(t))
        if fi.is_compressed:
            assert (fi.block_width, fi.block_height) == (tr.basis_get_block_width(t), tr.basis_get_block_height(t))
            assert fi.bytes_per_block == fi.bytes_per_block_or_pixel and fi.bytes_per_pixel is None
        else:
            assert (fi.block_width, fi.block_height) == (1, 1)
            assert fi.bytes_per_pixel == fi.bytes_per_block_or_pixel and fi.bytes_per_block is None
        # the transcoded size of a w x h image agrees
        w, h = 37, 21
        blocks = -(-w // fi.block_width) * -(-h // fi.block_height)
        if t not in (TF.TF_PVRTC1_4_RGB, TF.TF_PVRTC1_4_RGBA):
            assert tr.basis_compute_transcoded_image_size_in_bytes(t, w, h) == blocks * fi.bytes_per_block_or_pixel, t.name


def test_format_info_values(transcoder):
    # Every format pinned to its known value (independent of the basis_* helpers format_info() is built from).
    tr = transcoder
    want = {  # tfmt: (compressed, bw, bh, bytes, hdr, chans, alpha)
        TF.TF_BC2_RGBA: (True, 4, 4, 16, False, 4, True),
        TF.TF_BC3_RGBA: (True, 4, 4, 16, False, 4, True),
        TF.TF_PVRTC1_4_RGB: (True, 4, 4, 8, False, 3, False),
        TF.TF_PVRTC1_4_RGBA: (True, 4, 4, 8, False, 4, True),
        TF.TF_PVRTC2_4_RGB: (True, 4, 4, 8, False, 3, False),
        TF.TF_PVRTC2_4_RGBA: (True, 4, 4, 8, False, 4, True),
        TF.TF_ATC_RGB: (True, 4, 4, 8, False, 3, False),
        TF.TF_ATC_RGBA: (True, 4, 4, 16, False, 4, True),
        TF.TF_ETC2_RGB: (True, 4, 4, 8, False, 3, False),
        TF.TF_BGR565: (False, 1, 1, 2, False, 3, False),
        TF.TF_ASTC_HDR_4X4_RGBA: (True, 4, 4, 16, True, 4, True),
        TF.TF_ASTC_HDR_6X6_RGBA: (True, 6, 6, 16, True, 4, True),
        TF.TF_BC7_RGBA: (True, 4, 4, 16, False, 4, True),
        TF.TF_BC1_RGB: (True, 4, 4, 8, False, 3, False),
        TF.TF_BC4_R: (True, 4, 4, 8, False, 1, False),
        TF.TF_BC5_RG: (True, 4, 4, 16, False, 2, False),
        TF.TF_ETC2_EAC_R11: (True, 4, 4, 8, False, 1, False),
        TF.TF_ETC2_EAC_RG11: (True, 4, 4, 16, False, 2, False),
        TF.TF_ETC1_RGB: (True, 4, 4, 8, False, 3, False),
        TF.TF_ETC2_RGBA: (True, 4, 4, 16, False, 4, True),
        TF.TF_BC6H: (True, 4, 4, 16, True, 3, False),
        TF.TF_ASTC_LDR_6X6_RGBA: (True, 6, 6, 16, False, 4, True),
        TF.TF_ASTC_LDR_12X10_RGBA: (True, 12, 10, 16, False, 4, True),
        TF.TF_FXT1_RGB: (True, 8, 4, 16, False, 3, False),
        TF.TF_RGBA32: (False, 1, 1, 4, False, 4, True),
        TF.TF_RGB565: (False, 1, 1, 2, False, 3, False),
        TF.TF_RGBA4444: (False, 1, 1, 2, False, 4, True),
        TF.TF_RGB_HALF: (False, 1, 1, 6, True, 3, False),
        TF.TF_RGBA_HALF: (False, 1, 1, 8, True, 4, True),
        TF.TF_RGB_9E5: (False, 1, 1, 4, True, 3, False),
    }
    for (tf, bw, bh, glf) in ((TF.TF_ASTC_LDR_4X4_RGBA, 4, 4, 0), (TF.TF_ASTC_LDR_5X4_RGBA, 5, 4, 0), (TF.TF_ASTC_LDR_5X5_RGBA, 5, 5, 0),
                              (TF.TF_ASTC_LDR_6X5_RGBA, 6, 5, 0), (TF.TF_ASTC_LDR_8X5_RGBA, 8, 5, 0), (TF.TF_ASTC_LDR_8X6_RGBA, 8, 6, 0),
                              (TF.TF_ASTC_LDR_10X5_RGBA, 10, 5, 0), (TF.TF_ASTC_LDR_10X6_RGBA, 10, 6, 0), (TF.TF_ASTC_LDR_8X8_RGBA, 8, 8, 0),
                              (TF.TF_ASTC_LDR_10X8_RGBA, 10, 8, 0), (TF.TF_ASTC_LDR_10X10_RGBA, 10, 10, 0), (TF.TF_ASTC_LDR_12X12_RGBA, 12, 12, 0)):
        want.setdefault(tf, (True, bw, bh, 16, False, 4, True))
    # ASTC HDR 5x4-12x12 (the standard ASTC HDR KTX2 copy targets): HDR RGBA, like ASTC HDR 4x4/6x6
    for (tf, bw, bh) in ((TF.TF_ASTC_HDR_5X4_RGBA, 5, 4), (TF.TF_ASTC_HDR_5X5_RGBA, 5, 5), (TF.TF_ASTC_HDR_6X5_RGBA, 6, 5), (TF.TF_ASTC_HDR_8X5_RGBA, 8, 5),
                         (TF.TF_ASTC_HDR_8X6_RGBA, 8, 6), (TF.TF_ASTC_HDR_10X5_RGBA, 10, 5), (TF.TF_ASTC_HDR_10X6_RGBA, 10, 6), (TF.TF_ASTC_HDR_8X8_RGBA, 8, 8),
                         (TF.TF_ASTC_HDR_10X8_RGBA, 10, 8), (TF.TF_ASTC_HDR_10X10_RGBA, 10, 10), (TF.TF_ASTC_HDR_12X10_RGBA, 12, 10), (TF.TF_ASTC_HDR_12X12_RGBA, 12, 12)):
        want[tf] = (True, bw, bh, 16, True, 4, True)
    assert set(want) == set(TF), sorted(t.name for t in set(TF) - set(want))
    for t, (comp, bw, bh, nbytes, hdr, chans, alpha) in want.items():
        fi = tr.format_info(t)
        assert (fi.is_compressed, fi.block_width, fi.block_height, fi.bytes_per_block_or_pixel, fi.is_hdr, fi.num_channels, fi.has_alpha) == \
               (comp, bw, bh, nbytes, hdr, chans, alpha), t.name
    for bad, exc in ((7, ValueError), (TF.TOTAL, ValueError), (-1, ValueError), ("BC8", ValueError), (True, TypeError), (None, TypeError),
                     (6.0, TypeError)):
        with pytest.raises(exc):
            tr.format_info(bad)


# ---------------------------------------------------------------------------------------------------------------------------------------
# use_job_pool
# ---------------------------------------------------------------------------------------------------------------------------------------
def _record_decode_flags(tr, monkeypatch):
    seen = []
    orig = tr._ktx2_transcode_image_level

    def rec(*args):
        seen.append(args[7])   # (handle, level, layer, face, out, out_units, tfmt, decode_flags, ...)
        return orig(*args)
    monkeypatch.setattr(tr, "_ktx2_transcode_image_level", rec)
    return seen


def test_use_job_pool_flags(encoder, transcoder, monkeypatch):
    tr = transcoder
    data = _file(encoder, "xuastc_striped")
    hdr = _file(encoder, "hdr4x4")
    seen = _record_decode_flags(tr, monkeypatch)
    POOL = DF.ALLOW_JOB_POOL
    with tr.open(data) as h, tr.open(hdr) as hh:
        calls = [  # (call(use_job_pool), extra decode_flags passed)
            (lambda u: tr.transcode_tfmt_handle(h, TF.TF_BC7_RGBA, decode_flags=DF.HIGH_QUALITY, use_job_pool=u), DF.HIGH_QUALITY),
            (lambda u: tr.transcode_tfmt(data, TF.TF_RGBA32, use_job_pool=u), 0),
            (lambda u: tr.transcode_handle(h, "BC7", use_job_pool=u), 0),
            (lambda u: tr.transcode(data, "ETC1", use_job_pool=u), 0),
            (lambda u: tr.decode_rgba_handle(h, use_job_pool=u), 0),
            (lambda u: tr.decode_rgba(data, use_job_pool=u), 0),
            (lambda u: tr.decode_rgba_hdr_handle(hh, use_job_pool=u), 0),
            (lambda u: tr.decode_rgba_hdr(hdr, use_job_pool=u), 0),
        ]
        for pool in (False, True):
            if pool:
                monkeypatch.setattr(tr, "get_job_pool_threads", lambda: 3)   # as if a pool were set (WASM can't have one)
            for call, extra in calls:
                outs = {}
                for u in (None, True, False):
                    seen.clear()
                    outs[u] = call(u)
                    expect = extra | (POOL if (pool and u is not False) else 0)
                    assert seen == [expect], (u, pool)
                for o in outs.values():   # the same output with and without the flag
                    if isinstance(o, np.ndarray):
                        assert np.array_equal(o, outs[None])
                    else:
                        assert o == outs[None]
        # False also clears a caller-supplied ALLOW_JOB_POOL
        seen.clear()
        tr.transcode_tfmt_handle(h, TF.TF_BC7_RGBA, decode_flags=POOL | DF.HIGH_QUALITY, use_job_pool=False)
        assert seen == [DF.HIGH_QUALITY]
        for bad in (0, 1, "no", 0.0):
            with pytest.raises(TypeError):
                tr.transcode_tfmt_handle(h, TF.TF_BC7_RGBA, use_job_pool=bad)


def test_use_job_pool_dds_flags(transcoder, monkeypatch):
    # DDS: the same argument and flag handling for API symmetry (the library ignores ALLOW_JOB_POOL for DDS today, so the output is
    # the same either way).
    from tests import dds_build as db
    tr = transcoder
    if not tr.is_dds_supported():
        skip_predates(tr.backend_name, f"{tr.backend_name} transcoder backend predates DDS transcoding")
    img = np.asarray(make_swirl(16, 8, alpha=True))
    ldr = db.build_dds(16, 8, [db.pack_uncompressed(img, "A8B8G8R8")], layout="A8B8G8R8")
    hdr = db.build_dds(8, 8, [bytes(16 * 4)], dxgi=db.DXGI.BC6H_UF16)
    seen = []
    orig = tr._backend.dds_transcode_image_level

    def rec(*args):
        seen.append(args[7])   # (handle, level, layer, face, out, out_units, tfmt, decode_flags, ...)
        return orig(*args)
    monkeypatch.setattr(tr._backend, "dds_transcode_image_level", rec)
    POOL = DF.ALLOW_JOB_POOL
    with tr.open_dds(ldr) as h, tr.open_dds(hdr) as hh:
        calls = [
            (lambda u: tr.transcode_dds_tfmt_handle(h, TF.TF_BC7_RGBA, decode_flags=DF.HIGH_QUALITY, use_job_pool=u), DF.HIGH_QUALITY),
            (lambda u: tr.transcode_dds_tfmt(ldr, TF.TF_ETC1_RGB, use_job_pool=u), 0),
            (lambda u: tr.decode_dds_rgba_handle(h, use_job_pool=u), 0),
            (lambda u: tr.decode_dds_rgba(ldr, use_job_pool=u), 0),
            (lambda u: tr.decode_dds_rgba_hdr_handle(hh, use_job_pool=u), 0),
            (lambda u: tr.decode_dds_rgba_hdr(hdr, use_job_pool=u), 0),
        ]
        for pool in (False, True):
            if pool:
                monkeypatch.setattr(tr, "get_job_pool_threads", lambda: 3)   # as if a pool were set
            for call, extra in calls:
                outs = {}
                for u in (None, True, False):
                    seen.clear()
                    outs[u] = call(u)
                    assert seen == [extra | (POOL if (pool and u is not False) else 0)], (u, pool)
                for o in outs.values():
                    if isinstance(o, np.ndarray):
                        assert np.array_equal(o, outs[None])
                    else:
                        assert o == outs[None]
        seen.clear()
        tr.transcode_dds_tfmt_handle(h, TF.TF_BC7_RGBA, decode_flags=POOL, use_job_pool=False)
        assert seen == [0]
        with pytest.raises(TypeError):
            tr.transcode_dds_tfmt_handle(h, TF.TF_BC7_RGBA, use_job_pool="yes")


def test_use_job_pool_real_pool(encoder, transcoder):
    # With a real job pool (native backend): the same output with and without the pool for a striped level.
    tr = transcoder
    if not tr.is_job_pool_supported():
        pytest.skip(f"no job pool in this backend ({tr.backend_name})")
    data = _file(encoder, "xuastc_striped")
    assert tr.set_job_pool_threads(2)
    try:
        with tr.open(data) as h:
            for t in (TF.TF_BC7_RGBA, TF.TF_RGBA32, TF.TF_ASTC_LDR_4X4_RGBA):
                assert tr.transcode_tfmt_handle(h, t, use_job_pool=False) == tr.transcode_tfmt_handle(h, t) == \
                       tr.transcode_tfmt_handle(h, t, use_job_pool=True)
    finally:
        assert tr.set_job_pool_threads(0)


def test_use_job_pool_rt_encode(transcoder, monkeypatch):
    tr = transcoder
    if not tr.rt_encode_is_format_supported(TF.TF_BC7_RGBA):
        pytest.skip("no rt_encode() in this backend")
    seen = []
    for name, idx in (("rt_encode_image", 8), ("rt_encode_image_etc1_rgb_a", 9)):
        orig = getattr(tr._backend, name)

        def rec(*args, _orig=orig, _i=idx):
            seen.append(args[_i])
            return _orig(*args)
        monkeypatch.setattr(tr._backend, name, rec)
    img = np.asarray(make_swirl(16, 8, alpha=True))
    ref = tr.rt_encode(img, TF.TF_BC7_RGBA)
    ref2 = tr.rt_encode_etc1_rgb_a(img)
    for pool in (False, True):
        if pool:
            monkeypatch.setattr(tr, "get_job_pool_threads", lambda: 2)   # as if a pool were set
        for u in (None, True, False):
            expect = RF.ALLOW_JOB_POOL if (pool and u is not False) else 0
            seen.clear()
            assert tr.rt_encode(img, TF.TF_BC7_RGBA, use_job_pool=u) == ref
            assert tr.rt_encode_etc1_rgb_a(img, use_job_pool=u) == ref2
            assert seen == [expect, expect], (u, pool)
    seen.clear()
    tr.rt_encode(img, TF.TF_BC7_RGBA, flags=RF.ALLOW_JOB_POOL | RF.HIGH_QUALITY, use_job_pool=False)
    assert seen == [RF.HIGH_QUALITY]
    with pytest.raises(TypeError):
        tr.rt_encode(img, TF.TF_BC7_RGBA, use_job_pool=1)


# ---------------------------------------------------------------------------------------------------------------------------------------
# get_key_value_str()
# ---------------------------------------------------------------------------------------------------------------------------------------
def test_get_key_value_str(encoder, transcoder):
    tr = transcoder
    data = encoder.compress(make_swirl(16, 16), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS,
                            key_values={"MyText": "héllo wörld", "MyBytes": b"abc\0\0\0", "MyBin": b"\xff\xfe\x00",
                                        "MyEmpty": b""})
    with tr.open(data) as h:
        assert tr.get_key_value(h, "MyText") == "héllo wörld".encode("utf-8") + b"\0"   # str values get a 0 terminator
        assert tr.get_key_value_str(h, "MyText") == "héllo wörld"
        assert tr.get_key_value_str(h, "MyBytes") == "abc"          # every trailing 0 removed
        assert tr.get_key_value_str(h, "MyEmpty") == ""
        assert tr.get_key_value_str(h, "KTXwriter").startswith("Basis Universal")
        assert tr.get_key_value_str(h, "NoSuchKey") is None
        with pytest.raises(UnicodeDecodeError):
            tr.get_key_value_str(h, "MyBin")
        with pytest.raises(ValueError):                              # (UnicodeDecodeError is a ValueError)
            tr.get_key_value_str(h, "MyBin")
        with pytest.raises(TypeError):
            tr.get_key_value_str(h, b"MyText")
    with tr.open(_file(encoder, "hdr4x4")) as h:
        with pytest.raises(UnicodeDecodeError):
            tr.get_key_value_str(h, "KTXmapRange")   # binary floats (scale 1.0 = 00 00 80 3F)
