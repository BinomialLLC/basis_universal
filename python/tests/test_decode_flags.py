# TranscodeDecodeFlags: mirrors the C API's BT_DECODE_FLAGS_* defines (basisu_wasm_api_common.h) and the transcoder's
# basist::basisu_decode_flags enum (basisu_transcoder.h), including ETC1S_HIGH_QUALITY_CHROMA_FILTERING (16384) and the renamed,
# ignored DEPRECATED_NO_ETC1S_CHROMA_FILTERING (64; the old NO_ETC1S_CHROMA_FILTERING name is gone on purpose).
import re
from basisu_py.constants import TranscodeDecodeFlags as DF

from tests.conftest import REPO, missing_env_file

# TranscodeDecodeFlags names that differ from the C names (see constants.py).
PY_TO_C = {"TRANSCODE_ALPHA_TO_OPAQUE": "TRANSCODE_ALPHA_DATA_TO_OPAQUE_FORMATS"}


def py_flags():
    return {PY_TO_C.get(k, k): v for k, v in vars(DF).items() if k.isupper()}


def test_decode_flags_mirror_c_api_header():
    common = REPO / "encoder" / "basisu_wasm_api_common.h"
    if not common.exists():
        missing_env_file("BASISU_PY_REPO_DIR", "not in a source tree (the C headers aren't there)")
    defs = {k: int(v, 0) for k, v in re.findall(r"#define\s+BT_DECODE_FLAGS_(\w+)\s+(\d+)\b", common.read_text())}
    assert defs == py_flags()


def test_decode_flags_mirror_transcoder_enum():
    hdr = REPO / "transcoder" / "basisu_transcoder.h"
    if not hdr.exists():
        missing_env_file("BASISU_PY_REPO_DIR", "not in a source tree (the C headers aren't there)")
    body = re.search(r"enum basisu_decode_flags\s*\{(.*?)\};", hdr.read_text(), re.S).group(1)
    enum = {k: int(v) for k, v in re.findall(r"^\s*(cDecodeFlag\w+)\s*=\s*(\d+)", body, re.M)}
    assert len(set(enum.values())) == len(enum), "two decode flags share a bit"
    for v in enum.values():
        assert v and (v & (v - 1)) == 0, v
    assert sorted(enum.values()) == sorted(py_flags().values())
    assert enum["cDecodeFlagsETC1SHighQualityChromaFiltering"] == DF.ETC1S_HIGH_QUALITY_CHROMA_FILTERING == 16384
    assert enum["cDecodeFlagsDeprecatedNoETC1SChromaFiltering"] == DF.DEPRECATED_NO_ETC1S_CHROMA_FILTERING == 64
    assert "cDecodeFlagsNoETC1SChromaFiltering" not in enum
    assert not hasattr(DF, "NO_ETC1S_CHROMA_FILTERING")


KODIM23 = REPO / "test_files" / "kodim23.ktx2"  # ETC1S, 768x512


def test_etc1s_chroma_flag_behavior(transcoder):
    """HIGH_QUALITY doesn't change ETC1S output; ETC1S_HIGH_QUALITY_CHROMA_FILTERING does (BC7 of kodim23.ktx2), and HIGH_QUALITY on top of it
    changes nothing. A library from before the flag split (the flag ignored, HIGH_QUALITY filtering ETC1S) is skipped as predating it."""
    from basisu_py.constants import BasisTexFormat as BTF, TranscoderTextureFormat as TF
    from tests.conftest import skip_predates
    if not KODIM23.exists():
        missing_env_file("BASISU_PY_REPO_DIR", "test_files/kodim23.ktx2 isn't there")
    tr = transcoder
    h = tr.open(KODIM23.read_bytes())
    try:
        assert tr.get_basis_tex_format(h) == BTF.cETC1S
        out = {f: tr.transcode_tfmt_handle(h, TF.TF_BC7_RGBA, decode_flags=f)
               for f in (0, DF.HIGH_QUALITY, DF.ETC1S_HIGH_QUALITY_CHROMA_FILTERING, DF.ETC1S_HIGH_QUALITY_CHROMA_FILTERING | DF.HIGH_QUALITY)}
    finally:
        tr.close(h)
    F = DF.ETC1S_HIGH_QUALITY_CHROMA_FILTERING
    if (out[F] == out[0]) and (out[DF.HIGH_QUALITY] != out[0]):
        skip_predates(tr.backend_name, f"{tr.backend_name} library predates ETC1S_HIGH_QUALITY_CHROMA_FILTERING (HIGH_QUALITY still filters ETC1S)")
    assert out[DF.HIGH_QUALITY] == out[0], "HIGH_QUALITY changed ETC1S BC7 output"
    assert out[F] != out[0], "ETC1S_HIGH_QUALITY_CHROMA_FILTERING didn't change ETC1S BC7 output"
    assert out[F | DF.HIGH_QUALITY] == out[F], "HIGH_QUALITY changed the chroma filtered ETC1S BC7 output"
