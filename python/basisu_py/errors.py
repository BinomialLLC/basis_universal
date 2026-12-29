# basisu_py's exception classes. All are RuntimeErrors, so code that catches RuntimeError keeps working.


class BasisuError(RuntimeError):
    """Base class of the errors basisu_py raises for a failed library call or allocation."""


class BasisuTranscodeError(BasisuError):
    """A Transcoder operation failed (opening a KTX2 file, starting a transcode, transcoding a level, real-time encoding)."""
