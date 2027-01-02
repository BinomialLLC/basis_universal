# The package version follows the library's: basisu_py.__version__ "3.00" <-> BASISU_LIB_VERSION 300, on every backend.
import basisu_py


def _lib_version_string(v):
    return f"{v // 100}.{v % 100:02d}"


def test_package_version_matches_encoder_library(encoder):
    v = encoder.get_version()
    assert isinstance(v, int) and v >= 260
    assert basisu_py.__version__ == _lib_version_string(v), (basisu_py.__version__, v)


def test_package_version_matches_transcoder_library(transcoder):
    assert basisu_py.__version__ == _lib_version_string(transcoder.get_version())
