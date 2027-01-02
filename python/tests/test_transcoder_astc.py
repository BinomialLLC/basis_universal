# Transcode to the ASTC format matching the file's block size (square and non-square).
import pytest

from basisu_py.constants import BasisTexFormat as BTF, BasisFlags, TranscoderTextureFormat as TF

from tests.helpers import make_swirl, LDR_FLAGS


@pytest.mark.parametrize("fmt,bw,bh,want", [
    (BTF.cXUASTC_LDR_6x6, 6, 6, TF.TF_ASTC_LDR_6X6_RGBA),
    (BTF.cXUASTC_LDR_8x6, 8, 6, TF.TF_ASTC_LDR_8X6_RGBA),
    (BTF.cXUASTC_LDR_10x5, 10, 5, TF.TF_ASTC_LDR_10X5_RGBA),
    (BTF.cASTC_LDR_8x6, 8, 6, TF.TF_ASTC_LDR_8X6_RGBA),
])
def test_transcode_astc(encoder, transcoder, fmt, bw, bh, want):
    w, h = 61, 45
    data = encoder.compress(make_swirl(w, h), format=fmt, quality=90, effort=2,
                            flags=LDR_FLAGS | BasisFlags.XUASTC_LDR_FULL_ZSTD)
    handle = transcoder.open(data)
    try:
        tfmt = transcoder.basis_get_transcoder_texture_format_from_basis_tex_format(transcoder.get_basis_tex_format(handle))
        assert tfmt == want
        assert transcoder.tfmt_name(tfmt).startswith("TF_ASTC_LDR_")
        assert (transcoder.basis_get_block_width(tfmt), transcoder.basis_get_block_height(tfmt)) == (bw, bh)
        blocks = transcoder.transcode_tfmt_handle(handle, tfmt)
        assert len(blocks) == ((w + bw - 1) // bw) * ((h + bh - 1) // bh) * 16
        assert transcoder.get_level_num_blocks_x(handle, 0) == (w + bw - 1) // bw
        assert transcoder.get_level_num_blocks_y(handle, 0) == (h + bh - 1) // bh
    finally:
        transcoder.close(handle)
