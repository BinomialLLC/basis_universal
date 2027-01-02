# ASTC LDR 4x4 (TF_ASTC_LDR_4X4_RGBA) is ALWAYS supported from XUASTC LDR and plain ASTC LDR files, every block size (like BC7: a universal
# target; from NxN files it's a real-time 4x4 re-encode, CPU deblocked when the deblocking policy says so). Also the will_deblock() queries.
# Backends built before this feature (no will_deblock export) are skipped: rebuild the prebuilt modules.
import pytest

from basisu_py.constants import BasisTexFormat as BTF, BasisFlags, TranscoderTextureFormat as TF, TranscodeDecodeFlags as DF

from tests.conftest import skip_predates
from tests.helpers import make_swirl, LDR_FLAGS


def _require_feature(transcoder):
    try:
        transcoder.basis_will_deblock(TF.TF_ASTC_LDR_4X4_RGBA, BTF.cXUASTC_LDR_12x12, 0)
    except NotImplementedError as e:
        skip_predates(transcoder.backend_name, f"backend predates ASTC LDR 4x4 always / will_deblock: {e}")


@pytest.mark.parametrize("fmt,bw,bh", [
    (BTF.cXUASTC_LDR_4x4, 4, 4),
    (BTF.cXUASTC_LDR_6x6, 6, 6),
    (BTF.cXUASTC_LDR_12x12, 12, 12),
    (BTF.cASTC_LDR_4x4, 4, 4),
    (BTF.cASTC_LDR_8x6, 8, 6),
    (BTF.cASTC_LDR_10x10, 10, 10),
])
def test_astc4x4_always(encoder, transcoder, fmt, bw, bh):
    _require_feature(transcoder)
    w, h = 61, 45
    assert transcoder.basis_is_format_supported(TF.TF_ASTC_LDR_4X4_RGBA, fmt)
    data = encoder.compress(make_swirl(w, h), format=fmt, quality=90, effort=2, flags=LDR_FLAGS | BasisFlags.XUASTC_LDR_FULL_ZSTD)
    handle = transcoder.open(data)
    try:
        native = (bw == 4) and (bh == 4)
        key = transcoder.get_deblocking_filter_index(handle) != 0
        for flags, deblock in [(0, key and not native), (DF.FORCE_DEBLOCK_FILTERING, True), (DF.NO_DEBLOCK_FILTERING, False)]:
            assert transcoder.will_deblock(handle, TF.TF_ASTC_LDR_4X4_RGBA, flags) == deblock
            blocks = transcoder.transcode_tfmt_handle(handle, TF.TF_ASTC_LDR_4X4_RGBA, decode_flags=flags)
            assert len(blocks) == ((w + 3) // 4) * ((h + 3) // 4) * 16
        # The native ASTC NxN target is never deblocked.
        native_tf = transcoder.basis_get_transcoder_texture_format_from_basis_tex_format(fmt)
        assert not transcoder.will_deblock(handle, native_tf, DF.FORCE_DEBLOCK_FILTERING) or native
        # The container-less low-level policy (no file, so no DeblockFilterID key): 10x8 and larger deblock by default.
        assert transcoder.basis_will_deblock(TF.TF_ASTC_LDR_4X4_RGBA, fmt, 0) == (bw * bh >= 80)
        assert transcoder.basis_will_deblock(TF.TF_ASTC_LDR_4X4_RGBA, fmt, DF.FORCE_DEBLOCK_FILTERING)
        assert not transcoder.basis_will_deblock(TF.TF_ASTC_LDR_4X4_RGBA, fmt, DF.NO_DEBLOCK_FILTERING)
    finally:
        transcoder.close(handle)
