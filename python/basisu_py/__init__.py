"""
basisu_py
=========
Python bindings for the Basis Universal encoder and transcoder, with
automatic fallback between native C++ extensions and WASM modules.

Main entry points:
    - Transcoder  : basisu_py.transcoder.Transcoder
    - Encoder     : basisu_py.codec.Encoder
    - constants   : basisu_py.constants
"""

# The package version follows the library's (BASISU_LIB_VERSION 300 = "3.00"; tests/test_version.py checks they match). The
# Python API itself is alpha: it may still change.
__version__ = "3.00"

from .errors import BasisuError, BasisuTranscodeError
from .codec import Encoder, BasisuEncodeError
from .transcoder import Transcoder, KTX2Handle, DDSHandle, DDSInfo, DDSLevelInfo, KTX2Info, KTX2LevelInfo, TranscoderFormatInfo
from .constants import (
    BasisTexFormat,
    BasisQuality,
    BasisEffort,
    BasisFlags,
    BasisCompError,
    BasisStat,
    BasisOption,
    BasisMipFilter,
    TranscoderCaps,
    TranscoderTextureFormat,
    TranscodeDecodeFlags,
    RTEncodeFlags,
    RTEncodeBC7F,
    DDSFormat,
)

# What the package publicly exposes
__all__ = [
    "__version__",
    "Encoder",
    "BasisuError",
    "BasisuEncodeError",
    "BasisuTranscodeError",
    "Transcoder",
    "KTX2Handle",
    "DDSHandle",
    "DDSInfo",
    "DDSLevelInfo",
    "KTX2Info",
    "KTX2LevelInfo",
    "TranscoderFormatInfo",
    "BasisTexFormat",
    "BasisQuality",
    "BasisEffort",
    "BasisFlags",
    "BasisCompError",
    "BasisStat",
    "BasisOption",
    "BasisMipFilter",
    "TranscoderCaps",
    "TranscoderTextureFormat",
    "TranscodeDecodeFlags",
    "RTEncodeFlags",
    "RTEncodeBC7F",
    "DDSFormat",
]
