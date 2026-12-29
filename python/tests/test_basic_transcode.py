# transcode() by family string: output sizes, chosen formats, block dimensions.
from basisu_py.constants import BasisTexFormat, TranscodeDecodeFlags, TranscoderTextureFormat as TF

from tests.helpers import make_swirl, LDR_FLAGS


def test_transcode_families(encoder, transcoder):
    w, h = 72, 40  # not a multiple of the block size
    img = make_swirl(w, h, alpha=True)
    data = encoder.compress(img, format=BasisTexFormat.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS)

    bx, by = (w + 3) // 4, (h + 3) // 4
    cases = [
        ("BC7", TF.TF_BC7_RGBA, bx * by * 16, 4),
        ("BC1", TF.TF_BC1_RGB, bx * by * 8, 4),
        ("BC3", TF.TF_BC3_RGBA, bx * by * 16, 4),
        ("ETC2", TF.TF_ETC2_RGBA, bx * by * 16, 4),  # "ETC2" is ETC2 RGBA
        ("ETC2_RGBA", TF.TF_ETC2_RGBA, bx * by * 16, 4),
        ("ETC2_RGB", TF.TF_ETC2_RGB, bx * by * 8, 4),
        ("ASTC", TF.TF_ASTC_LDR_4X4_RGBA, bx * by * 16, 4),
        ("RGBA32", TF.TF_RGBA32, w * h * 4, None),
    ]
    for family, want_tfmt, want_size, want_bw in cases:
        out, tfmt, bw, bh = transcoder.transcode(data, family)
        assert tfmt == want_tfmt, family
        assert len(out) == want_size, family
        assert bw == want_bw and bh == want_bw, family


def test_etc2_rgb_invariants(encoder, transcoder, backend):
    # ETC2_RGB (opaque, 8 bytes per block) from a UASTC LDR 4x4 file with alpha: it's ETC2_RGBA's color halves (bytes 8..15 of each
    # 16-byte block); with NO_FULL_ETC2_ENCODER it's ETC1_RGB's output byte for byte. Native also: the default output (etc2f, the full
    # ETC2 RGB encoder) differs from ETC1_RGB's, so the full encoder really ran. That one is asserted for the native module only, by design;
    # the WASM modules have etc2f too, but on WASM only the two invariants are checked.
    w, h = 64, 64
    img = make_swirl(w, h, alpha=True)
    data = encoder.compress(img, format=BasisTexFormat.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS)

    rgb, tfmt, _, _ = transcoder.transcode(data, "ETC2_RGB")
    assert tfmt == TF.TF_ETC2_RGB
    rgba, tfmt, _, _ = transcoder.transcode(data, "ETC2_RGBA")
    assert tfmt == TF.TF_ETC2_RGBA
    etc1, tfmt, _, _ = transcoder.transcode(data, "ETC1")
    assert tfmt == TF.TF_ETC1_RGB
    nofull, tfmt, _, _ = transcoder.transcode(data, "ETC2_RGB", decode_flags=TranscodeDecodeFlags.NO_FULL_ETC2_ENCODER)
    assert tfmt == TF.TF_ETC2_RGB

    blocks = (w // 4) * (h // 4)
    assert len(rgb) == blocks * 8 and len(rgba) == blocks * 16 and len(etc1) == blocks * 8 and len(nofull) == blocks * 8
    color_halves = b"".join(bytes(rgba[i * 16 + 8:i * 16 + 16]) for i in range(blocks))
    assert bytes(rgb) == color_halves, "ETC2_RGB isn't ETC2_RGBA's color halves"
    assert bytes(nofull) == bytes(etc1), "ETC2_RGB with NO_FULL_ETC2_ENCODER isn't ETC1_RGB's output"
    if backend == "native":
        assert bytes(rgb) != bytes(etc1), "default ETC2_RGB equals ETC1_RGB (the full ETC2 encoder didn't run?)"
