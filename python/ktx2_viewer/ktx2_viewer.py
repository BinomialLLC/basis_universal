#!/usr/bin/env python3
"""
ktx2_viewer.py - a simple key-driven developer viewer for .KTX2 and .DDS files.
Copyright (C) 2026 Binomial LLC. LICENSE: Apache 2.0

Opens one .ktx2 (any Basis Universal format) or .dds file, transcodes it with basisu_py to a GPU texture format, uploads all of
its mip levels and shows it. Step through every transcode target that both this file and the GPU/driver support, and through the
mip levels, array layers and cubemap faces. An overlay shows the file's metadata and the current GPU format.

Works with a desktop OpenGL 3.3 core context (Windows, macOS, x64 Linux) or an OpenGL ES 3.0+ context (ARM Linux boards such as
the Raspberry Pi 5, whose desktop GL stops at 3.1). See README.md.

Usage:
    python ktx2_viewer.py file.ktx2|file.dds [--gl | --gles] [--format NAME] [--threads N]
        --threads N: the transcoder job pool's extra worker threads (default: the CPU count - 1; 0 = single threaded). Each
        level's transcode is split across them where the transcoder supports it (e.g. XUASTC LDR, XUBC7, large ASTC/UASTC/HDR
        levels); levels are still transcoded one after another. Native backend only; DDS transcodes don't use the pool.
    python ktx2_viewer.py file.ktx2|file.dds --headless OUT_DIR [--size WxH]
        Headless: render every supported format (level 0, fitted) to OUT_DIR/<format>.png and exit. Uses an EGL surfaceless
        context on Linux (no display needed), and a hidden window elsewhere.

Keys (Shift reverses the stepping keys):
    F / Shift+F     next / previous GPU format
    M / Shift+M     next / previous mip level (the first step leaves "auto" trilinear mode; A returns to it)
    A               auto mip selection (trilinear)
    L / Shift+L     next / previous array layer
    C / Shift+C     next / previous cubemap face
    V / Shift+V     view: RGBA over a checkerboard, RGB, R, G, B, A
    N               nearest / linear filtering
    H               toggle the HIGH_QUALITY decode flag (not used by ETC1S, see R)
    R               toggle the ETC1S_HIGH_QUALITY_CHROMA_FILTERING decode flag (ETC1S only; on by default, like KTX2 Studio)
    O               toggle the BC7_EXACT_OPAQUE_ALPHA decode flag (BC7 from UASTC/XUASTC/ASTC LDR and re-encoded DDS/KTX2 BC:
                    opaque blocks decode alpha 255 exactly; automatically disables XUASTC LDR's fast direct BC7 paths)
    [ / ]           cycle the 1st / 2nd source channel of the one/two channel targets (BC4, BC5, EAC R11, EAC RG11):
                    -1 = auto (the default), R (0), G (1), B (2), A (3) - the transcoder's channel0 / channel1 parameters
                    (start values: --transcode-channels C0 C1)
    J               toggle threaded transcoding on/off (KTX2: each transcode's use_job_pool; the pool stays set) and
                    re-transcode, to compare the transcode times
    D               transcoder CPU deblocking: default -> off (NO_DEBLOCK_FILTERING) -> forced (FORCE_DEBLOCK_FILTERING)
    E / Shift+E     HDR exposure up / down (one stop)
    T               HDR tone mapping: Reinhard / clamp
    Mouse wheel, Z / X   zoom in / out          0   fit to window     1   one texel per pixel (level 0)
    Arrows, left drag    pan                    Space   reset pan and zoom (fit, centered)
    S               save a screenshot (ktx2_viewer_<n>.png in the current directory)
    I               toggle the info overlay      ? or F1   toggle the key help
    U / Shift+U     overlay text size: auto, 1x, 2x, 3x, 4x (auto: from the window size and display scale)
    Esc, Q          quit
"""

import argparse
import ctypes
import math
import os
import sys
import time

# -----------------------------------------------------------------------------
# Command line (parsed before importing PyOpenGL: --headless on Linux selects PyOpenGL's EGL platform, which must be set first)
# -----------------------------------------------------------------------------
def parse_args():
    p = argparse.ArgumentParser(description="Simple .KTX2/.DDS developer viewer (Basis Universal)")
    p.add_argument("file", help=".ktx2 or .dds file")
    g = p.add_mutually_exclusive_group()
    g.add_argument("--gl", action="store_true", help="only try a desktop OpenGL 3.3 core context")
    g.add_argument("--gles", action="store_true", help="only try an OpenGL ES 3.0+ context")
    p.add_argument("--format", default=None, help="start with this format (e.g. BC7_RGBA, ASTC_LDR_4X4_RGBA, TF_ETC2_RGBA)")
    p.add_argument("--headless", metavar="OUT_DIR", default=None,
                   help="render every supported format to OUT_DIR/<format>.png and exit")
    p.add_argument("--size", default="1024x768", help="window / headless image size, WxH (default 1024x768)")
    p.add_argument("--glfw-platform", choices=("auto", "x11", "wayland"), default="auto",
                   help="Linux window system for glfw (default auto: glfw's default, an XWayland window on Wayland sessions). wayland: a native "
                        "Wayland window, for drivers that only accelerate native Wayland (e.g. PowerVR); needs a glfw with Wayland support")
    p.add_argument("--context-api", choices=("auto", "native", "egl"), default="auto",
                   help="Linux: how the window's GL context is created (default auto: EGL on Wayland sessions, glfw's native GLX on X11); "
                        "PyOpenGL is matched to it")
    p.add_argument("--text-scale", choices=("auto", "1", "2", "3", "4"), default="auto",
                   help="overlay text pixel scale (default auto: 1x, 2x or 3x from the framebuffer size and the display's content "
                        "scale; U cycles it at run time)")
    p.add_argument("--threads", type=int, default=None,
                   help="job pool extra worker threads for threaded transcoding within a level (default: CPU count - 1; 0 = off)")
    p.add_argument("--transcode-channels", nargs=2, type=int, default=(-1, -1), metavar=("C0", "C1"),
                   help="Source channels (0-3 = R,G,B,A) for BC4/EAC R11 (channel0) and BC5/EAC RG11 (both). -1 = auto (the default): BC4/R11 R; BC5/RG11 R,G, or R,A if a .ktx2/.basis written by basisu has alpha. The start values of the [ / ] keys.")
    p.add_argument("--gl-debug", action="store_true",
                   help="request an OpenGL debug context (more driver messages from the debug message callback; not on macOS)")
    args = p.parse_args()
    if any(c < -1 or c > 3 for c in args.transcode_channels):
        p.error(f"--transcode-channels: expected two integers in [-1,3], got {args.transcode_channels[0]} {args.transcode_channels[1]}")
    return args

ARGS = parse_args() if __name__ == "__main__" else None

IS_LINUX = sys.platform.startswith("linux")
USE_EGL_HEADLESS = bool(ARGS and ARGS.headless and IS_LINUX)
# The window's context API and PyOpenGL's platform must agree, or PyOpenGL can't see the context ("Attempt to retrieve context when no valid
# context"). PyOpenGL >= 3.1.7 picks its EGL platform by itself on Wayland sessions (WAYLAND_DISPLAY set), where glfw's default window is an
# XWayland one with a GLX context. So (Linux only; Windows and macOS are unchanged):
#   - Wayland session (the default on current Ubuntu, Fedora, Raspberry Pi OS desktops): glfw creates its contexts through EGL, PyOpenGL
#     uses EGL.
#   - X11 session: unchanged, glfw's native GLX and PyOpenGL's default (GLX).
#   - headless: EGL (no window).
# --context-api native|egl and --glfw-platform x11|wayland override this for unusual machines; setting PYOPENGL_PLATFORM yourself wins.
IS_WAYLAND = IS_LINUX and bool(os.environ.get("WAYLAND_DISPLAY"))
_ctx_api = (ARGS.context_api if ARGS else "auto")
_glfw_platform = (ARGS.glfw_platform if ARGS else "auto")
if USE_EGL_HEADLESS:
    USE_EGL_CONTEXTS = True
elif _ctx_api != "auto":
    USE_EGL_CONTEXTS = IS_LINUX and (_ctx_api == "egl")
else:
    USE_EGL_CONTEXTS = IS_LINUX and (IS_WAYLAND or _glfw_platform == "wayland")
if IS_LINUX and not os.environ.get("PYOPENGL_PLATFORM"):
    if USE_EGL_CONTEXTS:
        os.environ["PYOPENGL_PLATFORM"] = "egl"
    elif _ctx_api == "native" or IS_WAYLAND:
        os.environ["PYOPENGL_PLATFORM"] = "glx"   # GLX contexts (XWayland) on a Wayland session: stop PyOpenGL from guessing EGL
# --glfw-platform: pyGLFW's bundled library comes in x11 and wayland builds (PYGLFW_LIBRARY_VARIANT); with a system glfw it's whatever that
# library was built for (Debian/Ubuntu: libglfw3 = X11, libglfw3-wayland = Wayland), plus glfw 3.4's platform hint in main().
if IS_LINUX and _glfw_platform != "auto" and not os.environ.get("PYGLFW_LIBRARY_VARIANT"):
    os.environ["PYGLFW_LIBRARY_VARIANT"] = _glfw_platform

import numpy as np
from PIL import Image, ImageDraw, ImageFont

from OpenGL import GL as gl
from OpenGL.error import GLError
from OpenGL.raw.GL.VERSION.GL_1_0 import glTexImage2D as raw_glTexImage2D
from OpenGL.raw.GL.VERSION.GL_1_3 import glCompressedTexImage2D as raw_glCompressedTexImage2D
from OpenGL.raw.GL.VERSION.GL_1_0 import glReadPixels as raw_glReadPixels

# -----------------------------------------------------------------------------
# OpenGL errors: every GL error (glGetError, PyOpenGL's GLError, a debug callback message of type ERROR or HIGH severity) is printed to
# stdout and counted; the viewer exits with code 1 if any occurred. All debug callback messages are printed to stdout.
# -----------------------------------------------------------------------------
GL_ERROR_COUNT = 0          # distinct OpenGL errors (an error the debug callback and a GL check both see counts once)
ERROR_LOG = []              # distinct error messages (one line each), in first-seen order; the overlay shows the latest ones in red
ERROR_COUNTS = {}           # message -> times seen (an error every frame is printed once and counted, not printed every frame)
ERROR_LOG_MAX = 200         # distinct messages kept; later new ones are counted in ERROR_DROPPED
ERROR_DROPPED = 0
_CB_UNCLAIMED = 0           # GL errors the debug callback reported that no glGetError / GLError check has matched yet

def error_total():
    return sum(ERROR_COUNTS.values()) + ERROR_DROPPED

def report_error(msg):
    """An error: printed to stderr (once per distinct message) and shown in red on the overlay; the viewer then exits with code 1.
    Returns True if the message is new. Messages are collapsed to one line (exception and driver texts can be multi-line)."""
    global ERROR_DROPPED
    msg = " ".join(str(msg).split())
    if msg in ERROR_COUNTS:
        ERROR_COUNTS[msg] += 1
        return False
    if len(ERROR_LOG) >= ERROR_LOG_MAX:
        if ERROR_DROPPED == 0:
            print(f"ERROR: more than {ERROR_LOG_MAX} distinct errors; further ones are only counted", file=sys.stderr, flush=True)
        ERROR_DROPPED += 1
        return False
    ERROR_LOG.append(msg)
    ERROR_COUNTS[msg] = 1
    print(f"ERROR: {msg}", file=sys.stderr, flush=True)
    return True

def _claim_callback_error():
    """True if the debug callback already reported a GL error that this glGetError / GLError check is now seeing."""
    global _CB_UNCLAIMED
    if _CB_UNCLAIMED > 0:
        _CB_UNCLAIMED -= 1
        return True
    return False

def report_gl_error(msg, from_callback=False):
    """A GL error. From a glGetError / GLError check, the same error the debug callback just reported is still logged (it adds
    context, e.g. the format and level) but not counted again."""
    global GL_ERROR_COUNT, _CB_UNCLAIMED
    new = report_error(f"OpenGL: {msg}")
    if from_callback:
        _CB_UNCLAIMED += 1
        GL_ERROR_COUNT += 1
    elif not _claim_callback_error() and new:
        GL_ERROR_COUNT += 1

def report_exception(where):
    """An unexpected Python exception: report it (with the traceback on stderr, once per distinct message) and keep running.
    A PyOpenGL GLError the debug callback already reported isn't reported again."""
    global GL_ERROR_COUNT
    import traceback
    exc = sys.exc_info()[1]
    if isinstance(exc, GLError) and _claim_callback_error():
        return
    if report_error(f"{where}: {type(exc).__name__}: {exc}"):
        if isinstance(exc, GLError):   # e.g. macOS (no debug callback): still an OpenGL error in the summary's count
            GL_ERROR_COUNT += 1
        traceback.print_exc(file=sys.stderr)
        sys.stderr.flush()

def guarded(where):
    """Decorator for glfw callbacks: an exception is reported (red overlay + stderr) instead of escaping into glfw."""
    def wrap(fn):
        def inner(*a):
            try:
                return fn(*a)
            except Exception:   # noqa: BLE001 - reported, the viewer keeps running
                report_exception(where)
        return inner
    return wrap

_DEBUG_SOURCES = {0x8246: "API", 0x8247: "window system", 0x8248: "shader compiler", 0x8249: "third party", 0x824A: "application",
                  0x824B: "other"}
_DEBUG_TYPES = {0x824C: "error", 0x824D: "deprecated", 0x824E: "undefined behavior", 0x824F: "portability", 0x8250: "performance",
                0x8251: "other", 0x8268: "marker", 0x8269: "push group", 0x826A: "pop group"}
_DEBUG_SEVERITIES = {0x9146: "high", 0x9147: "medium", 0x9148: "low", 0x826B: "notification"}

def _gl_debug_callback(source, msg_type, msg_id, severity, length, message, user_param):
    try:   # never raise into the driver: ctypes would swallow the exception and the message would be lost
        if isinstance(message, bytes):   # PyOpenGL declares the message as c_char_p: bytes (None for a NULL pointer)
            raw = message[:length] if length > 0 else message
        else:
            raw = ctypes.string_at(message, length) if (message and length > 0) else (ctypes.string_at(message) if message else b"")
        text = " ".join(raw.decode(errors="replace").split())
        desc = (f"[{_DEBUG_SOURCES.get(source, hex(source))}, {_DEBUG_TYPES.get(msg_type, hex(msg_type))}, "
                f"{_DEBUG_SEVERITIES.get(severity, hex(severity))}, id {msg_id}] {text}")
        if msg_type == 0x824C or severity == 0x9146:   # GL_DEBUG_TYPE_ERROR or GL_DEBUG_SEVERITY_HIGH
            report_gl_error(desc, from_callback=True)
        else:
            enc = sys.stdout.encoding or "utf-8"   # e.g. cp1252 when redirected on Windows: replace what it can't encode
            print(f"OpenGL debug: {desc}".encode(enc, "replace").decode(enc), flush=True)
    except Exception:   # noqa: BLE001
        pass

_GL_DEBUG_PROC = None   # keeps the ctypes callback alive

def install_gl_debug_callback(gl_version, is_gles, exts):
    """Hook up the GL debug message callback (GL 4.3+, GLES 3.2+ or KHR_debug). Returns a status line."""
    global _GL_DEBUG_PROC
    if not ((not is_gles and gl_version >= (4, 3)) or (is_gles and gl_version >= (3, 2)) or ("KHR_debug" in exts)):
        return ("WARNING: OpenGL debug messages unavailable: the driver lacks debug output (needs GL 4.3, GLES 3.2 or KHR_debug). "
                "Not fatal: GL errors are still checked")
    try:
        _GL_DEBUG_PROC = gl.GLDEBUGPROC(_gl_debug_callback)
        gl.glEnable(gl.GL_DEBUG_OUTPUT)
        gl.glEnable(gl.GL_DEBUG_OUTPUT_SYNCHRONOUS)   # report on the thread and call that caused it
        if is_gles and gl_version < (3, 2):
            # GLES 3.1 and older: KHR_debug's entry point is glDebugMessageCallbackKHR. Looked up directly: PyOpenGL 3.1.6 (e.g. Debian
            # 12's, Raspberry Pi OS) can't parse a GLES version string when it checks an extension function ("invalid literal for int()").
            from OpenGL import platform as gl_platform
            addr = gl_platform.PLATFORM.getExtensionProcedure(b"glDebugMessageCallbackKHR")
            if not addr:
                raise RuntimeError("no glDebugMessageCallbackKHR")
            proto = ctypes.WINFUNCTYPE if os.name == "nt" else ctypes.CFUNCTYPE
            proto(None, gl.GLDEBUGPROC, ctypes.c_void_p)(addr)(_GL_DEBUG_PROC, None)
        else:
            gl.glDebugMessageCallback(_GL_DEBUG_PROC, None)
    except Exception as e:   # noqa: BLE001 - e.g. a driver without the entry point
        return f"WARNING: OpenGL debug messages unavailable: couldn't install the callback ({e}). Not fatal: GL errors are still checked"
    if is_gles and gl_version < (3, 2):   # GL_CONTEXT_FLAGS is GL 3.0 / GLES 3.2: querying it would itself be a GL error here
        return "OpenGL debug messages: on (KHR_debug)"
    try:
        debug_ctx = bool(int(gl.glGetIntegerv(gl.GL_CONTEXT_FLAGS)) & gl.GL_CONTEXT_FLAG_DEBUG_BIT)
    except GLError:
        debug_ctx = False
    return f"OpenGL debug messages: on ({'debug context' if debug_ctx else 'not a debug context: use --gl-debug for more messages'})"

USE_CGL_HEADLESS = bool(ARGS and ARGS.headless and sys.platform == "darwin")
if not (USE_EGL_HEADLESS or USE_CGL_HEADLESS):
    import glfw

# -----------------------------------------------------------------------------
# basisu_py: searched upward from this file (python/ktx2_viewer/ -> python/), so the in-tree package is found; an installed
# basisu wheel is used if there's no in-tree copy.
# -----------------------------------------------------------------------------
def _add_basisu_to_path():
    d = os.path.dirname(os.path.abspath(__file__))
    while True:
        for cand in (d, os.path.join(d, "python")):
            if os.path.isdir(os.path.join(cand, "basisu_py")):
                if cand not in sys.path:
                    sys.path.insert(0, cand)
                return cand
        parent = os.path.dirname(d)
        if parent == d:
            return None
        d = parent

_add_basisu_to_path()
from basisu_py import Transcoder
from basisu_py.constants import TranscoderTextureFormat as TF, TranscodeDecodeFlags as DF

# ETC1S chroma filtering (R key). 0 = this basisu_py predates the flag: R then only reports that it's unavailable.
ETC1S_CHROMA_FLAG = getattr(DF, "ETC1S_HIGH_QUALITY_CHROMA_FILTERING", 0)

# -----------------------------------------------------------------------------
# GPU formats: every transcode target, its GL upload parameters and the GL feature that makes it usable
# -----------------------------------------------------------------------------
GL_HALF_FLOAT = 0x140B
GL_RGB9_E5 = 0x8C3D
GL_UNSIGNED_INT_5_9_9_9_REV = 0x8C3E
GL_RGB565 = 0x8D62
GL_UNSIGNED_SHORT_5_6_5 = 0x8363
GL_UNSIGNED_SHORT_5_6_5_REV = 0x8364
GL_UNSIGNED_SHORT_4_4_4_4 = 0x8033
GL_RGB16F = 0x881B
GL_RGBA16F = 0x881A

ASTC_LDR = [  # (tfmt, GL_COMPRESSED_RGBA_ASTC_<w>x<h>_KHR)
    (TF.TF_ASTC_LDR_4X4_RGBA, 0x93B0), (TF.TF_ASTC_LDR_5X4_RGBA, 0x93B1), (TF.TF_ASTC_LDR_5X5_RGBA, 0x93B2),
    (TF.TF_ASTC_LDR_6X5_RGBA, 0x93B3), (TF.TF_ASTC_LDR_6X6_RGBA, 0x93B4), (TF.TF_ASTC_LDR_8X5_RGBA, 0x93B5),
    (TF.TF_ASTC_LDR_8X6_RGBA, 0x93B6), (TF.TF_ASTC_LDR_8X8_RGBA, 0x93B7), (TF.TF_ASTC_LDR_10X5_RGBA, 0x93B8),
    (TF.TF_ASTC_LDR_10X6_RGBA, 0x93B9), (TF.TF_ASTC_LDR_10X8_RGBA, 0x93BA), (TF.TF_ASTC_LDR_10X10_RGBA, 0x93BB),
    (TF.TF_ASTC_LDR_12X10_RGBA, 0x93BC), (TF.TF_ASTC_LDR_12X12_RGBA, 0x93BD),
]

ASTC_HDR = [  # (tfmt, GL_COMPRESSED_RGBA_ASTC_<w>x<h>_KHR): the same GL formats as LDR, uploaded under the ASTC HDR profile
    (TF.TF_ASTC_HDR_4X4_RGBA, 0x93B0), (TF.TF_ASTC_HDR_5X4_RGBA, 0x93B1), (TF.TF_ASTC_HDR_5X5_RGBA, 0x93B2),
    (TF.TF_ASTC_HDR_6X5_RGBA, 0x93B3), (TF.TF_ASTC_HDR_6X6_RGBA, 0x93B4), (TF.TF_ASTC_HDR_8X5_RGBA, 0x93B5),
    (TF.TF_ASTC_HDR_8X6_RGBA, 0x93B6), (TF.TF_ASTC_HDR_8X8_RGBA, 0x93B7), (TF.TF_ASTC_HDR_10X5_RGBA, 0x93B8),
    (TF.TF_ASTC_HDR_10X6_RGBA, 0x93B9), (TF.TF_ASTC_HDR_10X8_RGBA, 0x93BA), (TF.TF_ASTC_HDR_10X10_RGBA, 0x93BB),
    (TF.TF_ASTC_HDR_12X10_RGBA, 0x93BC), (TF.TF_ASTC_HDR_12X12_RGBA, 0x93BD),
]

class GpuFormat:
    """One transcode target. compressed: gl_ifmt is the compressed internal format. Uncompressed: gl_ifmt/gl_fmt/gl_type for
    glTexImage2D (desktop_ifmt overrides gl_ifmt on desktop GL). feature: a key of detect_features(). The target's properties
    (Transcoder.format_info(): block size, bytes per block or pixel, channel count, HDR) are filled in by set_info()."""
    def __init__(self, tfmt, feature, gl_ifmt, gl_fmt=None, gl_type=None, desktop_ifmt=None, note=""):
        self.tfmt, self.feature, self.gl_ifmt = tfmt, feature, gl_ifmt
        self.gl_fmt, self.gl_type, self.desktop_ifmt, self.note = gl_fmt, gl_type, desktop_ifmt, note
        self.info = None

    def set_info(self, tr):
        self.info = tr.format_info(self.tfmt)

    @property
    def compressed(self):
        return self.info.is_compressed

    @property
    def chans(self):
        """1 = show as gray, 2 = R,G (normal maps), else RGB(A)."""
        return self.info.num_channels

    @property
    def hdr(self):
        """The texels are linear HDR values."""
        return self.info.is_hdr

    def layout(self):
        """e.g. "4x4 blocks, 16 bytes each" or "8 bytes per pixel"."""
        i = self.info
        if i.is_compressed:
            return f"{i.block_width}x{i.block_height} blocks, {i.bytes_per_block} bytes each"
        return f"{i.bytes_per_pixel} bytes per pixel"

GPU_FORMATS = [
    GpuFormat(TF.TF_BC7_RGBA, "bptc", 0x8E8C),
    GpuFormat(TF.TF_BC1_RGB, "s3tc_dxt1", 0x83F0),
    GpuFormat(TF.TF_BC3_RGBA, "s3tc", 0x83F3),
    GpuFormat(TF.TF_BC4_R, "rgtc", 0x8DBB),
    GpuFormat(TF.TF_BC5_RG, "rgtc", 0x8DBD),
    GpuFormat(TF.TF_BC6H, "bptc", 0x8E8F),
    GpuFormat(TF.TF_ETC1_RGB, "etc1", 0x8D64, note="uploaded as ETC2 RGB8 when ETC2 is available"),
    GpuFormat(TF.TF_ETC2_RGB, "etc2", 0x9274),
    GpuFormat(TF.TF_ETC2_RGBA, "etc2", 0x9278),
    GpuFormat(TF.TF_ETC2_EAC_R11, "etc2", 0x9270),
    GpuFormat(TF.TF_ETC2_EAC_RG11, "etc2", 0x9272),
] + [GpuFormat(tf, "astc_ldr", glf) for (tf, glf) in ASTC_LDR] + [GpuFormat(tf, "astc_hdr", glf) for (tf, glf) in ASTC_HDR] + [
    GpuFormat(TF.TF_PVRTC1_4_RGB, "pvrtc1", 0x8C00),
    GpuFormat(TF.TF_PVRTC1_4_RGBA, "pvrtc1", 0x8C02),
    GpuFormat(TF.TF_PVRTC2_4_RGB, "pvrtc2", 0x9138),
    GpuFormat(TF.TF_PVRTC2_4_RGBA, "pvrtc2", 0x9138),
    GpuFormat(TF.TF_ATC_RGB, "atc", 0x8C92),
    GpuFormat(TF.TF_ATC_RGBA, "atc", 0x87EE),
    GpuFormat(TF.TF_FXT1_RGB, "fxt1", 0x86B0),
    GpuFormat(TF.TF_RGBA32, "always", gl.GL_RGBA8, gl.GL_RGBA, gl.GL_UNSIGNED_BYTE),
    GpuFormat(TF.TF_RGB565, "always", GL_RGB565, gl.GL_RGB, GL_UNSIGNED_SHORT_5_6_5, desktop_ifmt=gl.GL_RGB8),
    GpuFormat(TF.TF_BGR565, "desktop", gl.GL_RGB8, gl.GL_RGB, GL_UNSIGNED_SHORT_5_6_5_REV),
    GpuFormat(TF.TF_RGBA4444, "always", gl.GL_RGBA4, gl.GL_RGBA, GL_UNSIGNED_SHORT_4_4_4_4),
    GpuFormat(TF.TF_RGB_9E5, "always", GL_RGB9_E5, gl.GL_RGB, GL_UNSIGNED_INT_5_9_9_9_REV),
    GpuFormat(TF.TF_RGBA_HALF, "always", GL_RGBA16F, gl.GL_RGBA, GL_HALF_FLOAT),
    GpuFormat(TF.TF_RGB_HALF, "always", GL_RGB16F, gl.GL_RGB, GL_HALF_FLOAT),
]

def tf_name(tfmt):
    try:
        return TF(tfmt).name[3:]
    except ValueError:
        return f"tfmt {tfmt}"

def detect_features(is_gles, version, exts):
    """Which GpuFormat.feature keys this context supports. exts: extension names without the GL_ prefix."""
    def has(*names):
        return any(n in exts for n in names)
    desktop = not is_gles
    etc2 = (is_gles and version >= (3, 0)) or has("ARB_ES3_compatibility", "OES_compressed_ETC2_RGBA8_texture") or \
           (desktop and version >= (4, 3))
    return {
        "always": True,
        "desktop": desktop,
        "s3tc": has("EXT_texture_compression_s3tc", "ANGLE_texture_compression_dxt5"),
        "s3tc_dxt1": has("EXT_texture_compression_s3tc", "EXT_texture_compression_dxt1"),
        "rgtc": (desktop and version >= (3, 0)) or has("ARB_texture_compression_rgtc", "EXT_texture_compression_rgtc"),
        "bptc": (desktop and version >= (4, 2)) or has("ARB_texture_compression_bptc", "EXT_texture_compression_bptc"),
        "etc2": etc2,
        "etc1": etc2 or has("OES_compressed_ETC1_RGB8_texture"),
        "astc_ldr": has("KHR_texture_compression_astc_ldr", "OES_texture_compression_astc"),
        "astc_hdr": has("KHR_texture_compression_astc_hdr", "OES_texture_compression_astc"),
        "pvrtc1": has("IMG_texture_compression_pvrtc"),
        "pvrtc2": has("IMG_texture_compression_pvrtc2"),
        "atc": has("AMD_compressed_ATC_texture", "ATI_texture_compression_atitc"),
        "fxt1": has("3DFX_texture_compression_FXT1"),
    }

# -----------------------------------------------------------------------------
# Source files: one interface over a KTX2 or DDS handle
# -----------------------------------------------------------------------------
def _short_text(txt, limit=48):
    return txt if len(txt) <= limit else txt[:limit] + "..."

class Source:
    def __init__(self, tr, path):
        self.tr, self.path = tr, path
        data = open(path, "rb").read()
        self.is_dds = data[:4] == b"DDS "
        self._level_info = {}   # KTX2: (level, layer, face) -> KTX2LevelInfo
        if self.is_dds:
            self.h = tr.open_dds(data)
            self.dds = tr.get_dds_info(self.h)
            self.width, self.height, self.levels = self.dds.width, self.dds.height, self.dds.levels
            self.layers, self.faces, self.hdr = self.dds.layers, self.dds.faces, self.dds.is_hdr
            self.supported = set(tr.get_dds_supported_formats(self.h))
        else:
            self.h = tr.open(data)
            self.ktx2 = tr.get_ktx2_info(self.h)
            self.width, self.height, self.levels = self.ktx2.width, self.ktx2.height, self.ktx2.levels
            self.layers, self.faces, self.hdr = self.ktx2.layers, self.ktx2.faces, self.ktx2.is_hdr
            self.supported = set(tr.get_supported_formats(self.h))
            tr.start_transcoding(self.h)
        self.file_size = len(data)

    def format_name(self):
        return f"DDS {self.dds.dds_format_name}" if self.is_dds else self.ktx2.format_name

    def key_value_text(self, name):
        """A key's value for the overlay: its text (get_key_value_str()) if it's printable UTF-8, else its size."""
        try:
            txt = self.tr.get_key_value_str(self.h, name)
        except UnicodeDecodeError:
            txt = None
        if (txt is not None) and txt.isprintable():
            return _short_text(txt)
        v = self.tr.get_key_value(self.h, name)   # (None only for a key name that isn't valid UTF-8)
        return "<?>" if v is None else f"<{len(v)} bytes>"

    def info_lines(self):
        tr, h = self.tr, self.h
        arr = f"layers {self.layers}" if self.layers else "not an array"
        lines = [f"{os.path.basename(self.path)}  ({self.file_size:,} bytes)  {self.format_name()}",
                 f"{self.width}x{self.height}, {self.levels} level(s), {arr}, {self.faces} face(s)"]
        if self.is_dds:
            d = self.dds
            lines.append(f"alpha {d.has_alpha}  sRGB hint {d.is_srgb}  HDR {d.is_hdr}  closest tfmt {tf_name(d.tfmt)}"
                         f"{' (passthrough)' if d.tfmt_is_passthrough else ''}")
        else:
            k = self.ktx2
            lines.append(f"basis tex format {k.basis_tex_format}  alpha {k.has_alpha}  sRGB {k.is_srgb}  "
                         f"HDR {k.is_hdr}  video {k.is_video}  deblock filter id {k.deblocking_filter_index}")
            lines.append(f"DFD: color model {k.dfd_color_model}  primaries {k.dfd_color_primaries}  "
                         f"transfer {k.dfd_transfer_func}  flags {k.dfd_flags}  samples {k.dfd_total_samples}")
            if k.hdr_map_range is not None:
                lines.append(f"HDR map range: scale {k.hdr_map_range[0]:g} offset {k.hdr_map_range[1]:g}")
            names = tr.get_key_names(h)
            if names:
                lines.append("keys: " + "  ".join(f"{n}={self.key_value_text(n)}" for n in names))
        return lines

    def level_info(self, level, layer, face):
        """KTX2: the image's KTX2LevelInfo (cached)."""
        key = (level, layer, face)
        if key not in self._level_info:
            self._level_info[key] = self.tr.get_ktx2_level_info(self.h, level, layer, face)
        return self._level_info[key]

    def level_dims(self, level, layer, face):
        if self.is_dds:
            li = self.tr.get_dds_level_info(self.h, level, layer, face)
            return li.width, li.height
        li = self.level_info(level, layer, face)
        return li.orig_width, li.orig_height

    def level_stripes(self, level, layer, face):
        """KTX2: the image's stripe count (1 = not striped; None for DDS, or a backend that predates the query)."""
        return None if self.is_dds else self.level_info(level, layer, face).num_stripes

    def channels_ignored(self):
        """True if the transcoder ignores channel0/channel1 for this file (HDR sources; ETC1S honours them since basisu v3.0)."""
        return self.hdr

    def transcode(self, tfmt, level, layer, face, flags, channel0=-1, channel1=-1, use_job_pool=None):
        """channel0/channel1: Source channels (0-3 = R,G,B,A) for BC4/EAC R11 (channel0) and BC5/EAC RG11 (both). -1 = auto (the default): BC4/R11 R; BC5/RG11 R,G, or R,A if a .ktx2/.basis written by basisu has alpha.
        The transcoder ignores them for the other targets. use_job_pool: KTX2 only (DDS transcodes never use the pool)."""
        if self.is_dds:
            return self.tr.transcode_dds_tfmt_handle(self.h, tfmt, level=level, layer=layer, face=face, decode_flags=flags,
                                                     channel0=channel0, channel1=channel1)
        return self.tr.transcode_tfmt_handle(self.h, tfmt, level=level, layer=layer, face=face, decode_flags=flags,
                                             channel0=channel0, channel1=channel1, use_job_pool=use_job_pool)

# -----------------------------------------------------------------------------
# Shaders: no layout qualifiers (attribute locations are bound before linking), so the same text compiles as GLSL 3.30 core,
# GLSL ES 3.00 and GLSL 1.40
# -----------------------------------------------------------------------------
VS = """
in vec2 aPos;
in vec2 aUV;
out vec2 vUV;
uniform vec4 uRect;   // NDC x0, y0, x1, y1
void main() {
    vUV = aUV;
    gl_Position = vec4(mix(uRect.xy, uRect.zw, aPos), 0.0, 1.0);
}
"""

FS_IMAGE = """
in vec2 vUV;
out vec4 oColor;
uniform sampler2D uTex;
uniform float uLod;        // < 0: auto (trilinear)
uniform int uView;         // 0 RGBA over checker, 1 RGB, 2 R, 3 G, 4 B, 5 A
uniform int uChans;        // 1 gray, 2 RG, else RGBA
uniform int uHdr;
uniform float uExposure;
uniform int uToneMap;      // 1 Reinhard, 0 clamp
float lin2srgb(float x) { x = clamp(x, 0.0, 1.0); return x <= 0.0031308 ? x * 12.92 : 1.055 * pow(x, 1.0 / 2.4) - 0.055; }
void main() {
    vec4 c = (uLod < 0.0) ? texture(uTex, vUV) : textureLod(uTex, vUV, uLod);
    if (uChans == 1) c = vec4(c.rrr, 1.0);
    else if (uChans == 2) c = vec4(c.rg, 0.0, 1.0);
    if (uHdr != 0) {
        vec3 v = max(c.rgb, vec3(0.0)) * uExposure;
        if (uToneMap != 0) v = v / (vec3(1.0) + v);
        c.rgb = vec3(lin2srgb(v.r), lin2srgb(v.g), lin2srgb(v.b));
    }
    if (uView == 1) c = vec4(c.rgb, 1.0);
    else if (uView == 2) c = vec4(c.rrr, 1.0);
    else if (uView == 3) c = vec4(c.ggg, 1.0);
    else if (uView == 4) c = vec4(c.bbb, 1.0);
    else if (uView == 5) c = vec4(c.aaa, 1.0);
    else {
        vec2 q = floor(gl_FragCoord.xy / 16.0);
        float chk = mod(q.x + q.y, 2.0) < 1.0 ? 0.62 : 0.38;
        c = vec4(mix(vec3(chk), c.rgb, c.a), 1.0);
    }
    oColor = c;
}
"""

FS_OVERLAY = """
in vec2 vUV;
out vec4 oColor;
uniform sampler2D uTex;
void main() { oColor = texture(uTex, vUV); }
"""

CHANNEL_NAMES = {-1: "auto", 0: "R", 1: "G", 2: "B", 3: "A"}
VIEW_NAMES = ["RGBA over checker", "RGB", "R", "G", "B", "A"]
DEBLOCK_MODES = [("default", 0), ("off", DF.NO_DEBLOCK_FILTERING), ("forced", DF.FORCE_DEBLOCK_FILTERING)]

HELP_TEXT = [
    "F/Shift+F format   M/Shift+M mip (A auto)   L layer   C face   V view   N nearest/linear",
    "H HIGH_QUALITY   R ETC1S chroma filtering   O BC7 exact opaque alpha   D CPU deblock mode   [ / ] channel0 / channel1 (BC4/BC5/EAC)",
    "J threaded transcoding on/off",
    "E/Shift+E exposure   T tone map   S screenshot",
    "wheel or Z/X zoom   0 fit   1 one texel per pixel   arrows/drag pan   Space reset view   I info   ? help   Esc/Q quit",
    "U/Shift+U text size (auto, 1x-4x)",
]

# -----------------------------------------------------------------------------
# Headless EGL context (Linux): surfaceless, no window or display needed
# -----------------------------------------------------------------------------
def create_egl_headless_context(prefer):
    egl = ctypes.CDLL("libEGL.so.1")
    egl.eglGetProcAddress.restype = ctypes.c_void_p
    egl.eglGetProcAddress.argtypes = [ctypes.c_char_p]
    gpd = ctypes.CFUNCTYPE(ctypes.c_void_p, ctypes.c_uint, ctypes.c_void_p, ctypes.c_void_p)(
        egl.eglGetProcAddress(b"eglGetPlatformDisplayEXT"))
    dpy = gpd(0x31DD, None, None)  # EGL_PLATFORM_SURFACELESS_MESA
    egl.eglInitialize.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p]
    if not dpy or not egl.eglInitialize(dpy, None, None):
        raise RuntimeError("EGL surfaceless display unavailable")
    egl.eglCreateContext.restype = ctypes.c_void_p
    egl.eglCreateContext.argtypes = [ctypes.c_void_p] * 4
    egl.eglMakeCurrent.argtypes = [ctypes.c_void_p] * 4
    tries = []
    if prefer != "gl":
        tries.append(("GLES", 0x30A0, [0x3098, 3, 0x30FB, 0, 0x3038]))                    # ES 3.0+
    if prefer != "gles":
        tries.append(("GL", 0x30A2, [0x3098, 3, 0x30FB, 3, 0x30FD, 1, 0x3038]))           # GL 3.3 core
        tries.append(("GL", 0x30A2, [0x3098, 3, 0x30FB, 1, 0x3038]))                      # GL 3.1
    for api, api_enum, attrs in tries:
        egl.eglBindAPI(api_enum)
        # --gl-debug: EGL_CONTEXT_OPENGL_DEBUG = EGL_TRUE (EGL 1.5) first, then the same context without it
        for at in ([attrs[:-1] + [0x31B0, 1, 0x3038], attrs] if ARGS.gl_debug else [attrs]):
            a = (ctypes.c_int * len(at))(*at)
            ctx = egl.eglCreateContext(dpy, None, None, a)
            if ctx and egl.eglMakeCurrent(dpy, None, None, ctx):
                return egl, dpy, ctx
    raise RuntimeError("could not create an EGL GL/GLES context")

# -----------------------------------------------------------------------------
# Headless CGL context (macOS): no window or window server session needed (glfw blocks over SSH without one)
# -----------------------------------------------------------------------------
def create_cgl_headless_context():
    cgl = ctypes.CDLL("/System/Library/Frameworks/OpenGL.framework/OpenGL")
    # AllowOfflineRenderers: without a display session (e.g. over SSH) the GPU only shows up as an "offline" renderer.
    kCGLPFAAccelerated, kCGLPFAAllowOfflineRenderers, kCGLPFAOpenGLProfile, kCGLOGLPVersion_3_2_Core = 73, 96, 99, 0x3200
    attrs = (ctypes.c_int * 5)(kCGLPFAOpenGLProfile, kCGLOGLPVersion_3_2_Core, kCGLPFAAccelerated, kCGLPFAAllowOfflineRenderers, 0)
    pix, npix, ctx = ctypes.c_void_p(), ctypes.c_int(), ctypes.c_void_p()
    if cgl.CGLChoosePixelFormat(attrs, ctypes.byref(pix), ctypes.byref(npix)) != 0 or not pix.value:
        raise RuntimeError("CGLChoosePixelFormat failed (no accelerated GL 3.2+ core renderer)")
    if cgl.CGLCreateContext(pix, None, ctypes.byref(ctx)) != 0 or cgl.CGLSetCurrentContext(ctx) != 0:
        raise RuntimeError("CGLCreateContext / CGLSetCurrentContext failed")
    return cgl, ctx

# -----------------------------------------------------------------------------
# The viewer
# -----------------------------------------------------------------------------
class Viewer:
    def __init__(self, src, win_w, win_h, headless):
        self.src, self.win_w, self.win_h, self.headless = src, win_w, win_h, headless
        self.fb_w, self.fb_h = win_w, win_h
        self.level = -1          # -1 = auto
        self.layer = 0
        self.face = 0
        self.view = 0
        self.linear = True
        self.hq = False
        self.etc1s_chroma = bool(ETC1S_CHROMA_FLAG)   # ETC1S_HIGH_QUALITY_CHROMA_FILTERING (R key), on by default like KTX2 Studio
        self.exact_alpha = False  # BC7_EXACT_OPAQUE_ALPHA (O key)
        self.deblock_mode = 0
        self.exposure = 1.0
        self.tonemap = True
        self.show_info = True
        self.show_help = False
        self.zoom = None         # None = fit; else screen pixels per level 0 texel
        self.pan = [0.0, 0.0]    # screen pixels
        self.tex = None
        self.tex_levels = 0
        self.status = ""
        self.last_transcode_ms = 0.0
        self.last_bytes = 0
        self.overlay_tex = None
        self.overlay_size = (0, 0)
        self.overlay_dirty = True
        self.shot_index = 0
        self.dragging = None
        self.pool_threads = 0    # the transcoder job pool's extra worker threads (0 = no pool: single threaded)
        self.use_pool = True     # J: pass use_job_pool=False to the KTX2 transcodes (the pool itself stays set)
        self.channel0 = -1       # Source channels (0-3 = R,G,B,A) for BC4/EAC R11 (channel0) and BC5/EAC RG11 (both). -1 = auto (the default): BC4/R11 R; BC5/RG11 R,G, or R,A if a .ktx2/.basis written by basisu has alpha.
        self.channel1 = -1
        self.tr = None
        self.text_scale_setting = 0   # overlay text pixel scale: 0 = auto (text_scale()), else 1-4 (U, --text-scale)
        self.content_scale = 1.0      # the window's display content scale (glfw), e.g. 2 on a Retina Mac, 1.5 at 150% on Windows

    # --- GL setup ---
    def init_gl(self):
        ver = gl.glGetString(gl.GL_VERSION).decode()
        self.gl_version_str = ver
        self.gl_renderer = gl.glGetString(gl.GL_RENDERER).decode()
        self.is_gles = "OpenGL ES" in ver
        nums = ver.split("OpenGL ES")[-1].strip().split()[0] if self.is_gles else ver.split()[0]
        try:
            self.gl_version = tuple(int(x) for x in nums.split(".")[:2])
        except ValueError:
            self.gl_version = (3, 0)
        exts = set()
        n = gl.glGetIntegerv(gl.GL_NUM_EXTENSIONS)
        for i in range(int(n)):
            e = gl.glGetStringi(gl.GL_EXTENSIONS, i).decode()
            exts.add(e[3:] if e.startswith("GL_") else e)
        self.exts = exts
        self.gl_debug_status = install_gl_debug_callback(self.gl_version, self.is_gles, exts)
        self.features = detect_features(self.is_gles, self.gl_version, exts)
        if self.is_gles:
            hdr = "#version 300 es\nprecision highp float;\nprecision highp int;\n"
        elif self.gl_version >= (3, 3):
            hdr = "#version 330 core\n"
        else:
            hdr = "#version 140\n"
        self.prog_image = self.build_program(hdr + VS, hdr + FS_IMAGE)
        self.prog_overlay = self.build_program(hdr + VS, hdr + FS_OVERLAY)
        verts = np.array([0, 0, 0, 1,  1, 0, 1, 1,  1, 1, 1, 0,  0, 1, 0, 0], dtype=np.float32)  # pos.xy, uv (v down)
        self.vao = gl.glGenVertexArrays(1)
        gl.glBindVertexArray(self.vao)
        vbo = gl.glGenBuffers(1)
        gl.glBindBuffer(gl.GL_ARRAY_BUFFER, vbo)
        gl.glBufferData(gl.GL_ARRAY_BUFFER, verts.nbytes, verts, gl.GL_STATIC_DRAW)
        gl.glVertexAttribPointer(0, 2, gl.GL_FLOAT, gl.GL_FALSE, 16, ctypes.c_void_p(0))
        gl.glEnableVertexAttribArray(0)
        gl.glVertexAttribPointer(1, 2, gl.GL_FLOAT, gl.GL_FALSE, 16, ctypes.c_void_p(8))
        gl.glEnableVertexAttribArray(1)
        gl.glBindVertexArray(0)

        # The formats to step through: transcodable from this file, and accepted by this GL context.
        for f in GPU_FORMATS:
            f.set_info(self.src.tr)
        self.formats = [f for f in GPU_FORMATS if f.tfmt in self.src.supported and self.features.get(f.feature, False)]
        self.unusable = [f for f in GPU_FORMATS if f.tfmt in self.src.supported and not self.features.get(f.feature, False)]
        self.failed = {}   # tfmt -> error text, for formats whose upload failed
        self.fmt_index = 0

    def build_program(self, vs_src, fs_src):
        def compile_one(src, kind):
            s = gl.glCreateShader(kind)
            gl.glShaderSource(s, src)
            gl.glCompileShader(s)
            if gl.glGetShaderiv(s, gl.GL_COMPILE_STATUS) != gl.GL_TRUE:
                log = gl.glGetShaderInfoLog(s)
                raise RuntimeError(f"shader compile failed:\n{log.decode() if isinstance(log, bytes) else log}")
            return s
        vs, fs = compile_one(vs_src, gl.GL_VERTEX_SHADER), compile_one(fs_src, gl.GL_FRAGMENT_SHADER)
        p = gl.glCreateProgram()
        gl.glAttachShader(p, vs)
        gl.glAttachShader(p, fs)
        gl.glBindAttribLocation(p, 0, "aPos")
        gl.glBindAttribLocation(p, 1, "aUV")
        gl.glLinkProgram(p)
        if gl.glGetProgramiv(p, gl.GL_LINK_STATUS) != gl.GL_TRUE:
            log = gl.glGetProgramInfoLog(p)
            raise RuntimeError(f"program link failed:\n{log.decode() if isinstance(log, bytes) else log}")
        gl.glDeleteShader(vs)
        gl.glDeleteShader(fs)
        return p

    # --- texture ---
    def cur_format(self):
        return self.formats[self.fmt_index] if self.formats else None

    def decode_flags(self):
        f = DEBLOCK_MODES[self.deblock_mode][1]
        if self.hq:
            f |= DF.HIGH_QUALITY
        if self.etc1s_chroma:
            f |= ETC1S_CHROMA_FLAG
        if self.exact_alpha:
            f |= DF.BC7_EXACT_OPAQUE_ALPHA
        return f

    def load_texture(self):
        """Transcode every mip level of the current layer/face to the current format and upload it."""
        if self.tex is not None:
            gl.glDeleteTextures([self.tex])
            self.tex = None
        self.tex_levels = 0
        self.overlay_dirty = True
        fmt = self.cur_format()
        if fmt is None:
            self.status = "no format is supported by both this file and this GPU/driver"
            return
        gl_ifmt = fmt.gl_ifmt
        if fmt.tfmt == TF.TF_ETC1_RGB and self.features["etc2"]:
            gl_ifmt = 0x9274    # ETC1 is a subset of ETC2 RGB8
        if not fmt.compressed and not self.is_gles and fmt.desktop_ifmt is not None:
            gl_ifmt = fmt.desktop_ifmt
        tex = gl.glGenTextures(1)
        gl.glBindTexture(gl.GL_TEXTURE_2D, tex)
        gl.glPixelStorei(gl.GL_UNPACK_ALIGNMENT, 1)
        for _ in range(16):   # errors left by earlier GL calls (PyOpenGL normally raises at the call): report them, don't discard them
            e = gl.glGetError()
            if e == gl.GL_NO_ERROR:
                break
            report_gl_error(f"GL error 0x{e:04X} left over from an earlier GL call (found before uploading {tf_name(fmt.tfmt)})")
        flags = self.decode_flags()
        transcode_s = 0.0
        total = 0
        err_text = None
        gl_err_reported = False   # an upload error was already printed by report_gl_error()
        for lvl in range(self.src.levels):
            w, h = self.src.level_dims(lvl, self.layer, self.face)
            try:
                t0 = time.perf_counter()
                data = self.src.transcode(fmt.tfmt, lvl, self.layer, self.face, flags, self.channel0, self.channel1,
                                          use_job_pool=self.use_pool)
                transcode_s += time.perf_counter() - t0
            except Exception as e:   # noqa: BLE001 - shown to the user, e.g. PVRTC1 at a non-power of 2 size
                err_text = f"transcode of level {lvl} failed: {e}"
                break
            total += len(data)
            buf = ctypes.create_string_buffer(bytes(data), len(data))
            try:
                if fmt.compressed:
                    raw_glCompressedTexImage2D(gl.GL_TEXTURE_2D, lvl, gl_ifmt, w, h, 0, len(data), buf)
                else:
                    raw_glTexImage2D(gl.GL_TEXTURE_2D, lvl, gl_ifmt, w, h, 0, fmt.gl_fmt, fmt.gl_type, buf)
                e = gl.glGetError()
            except GLError as ge:   # PyOpenGL's error checking (on by default) raises instead of leaving the error for glGetError()
                e = ge.err or gl.GL_INVALID_OPERATION
            if e != gl.GL_NO_ERROR:
                err_text = f"GL error 0x{e:04X} uploading level {lvl} ({w}x{h}, {len(data)} bytes, internal format 0x{gl_ifmt:04X})"
                report_gl_error(f"{tf_name(fmt.tfmt)}: {err_text}")
                gl_err_reported = True
                break
            self.tex_levels = lvl + 1
        self.last_transcode_ms = transcode_s * 1000.0   # transcoding only, not the GL uploads
        self.last_bytes = total
        if self.tex_levels == 0:
            gl.glDeleteTextures([tex])
            self.failed[fmt.tfmt] = err_text or "no levels"
            self.status = ""
            if not gl_err_reported:
                report_error(f"{tf_name(fmt.tfmt)}: {err_text or 'no levels'}")
            return
        gl.glTexParameteri(gl.GL_TEXTURE_2D, gl.GL_TEXTURE_BASE_LEVEL, 0)
        gl.glTexParameteri(gl.GL_TEXTURE_2D, gl.GL_TEXTURE_MAX_LEVEL, self.tex_levels - 1)
        gl.glTexParameteri(gl.GL_TEXTURE_2D, gl.GL_TEXTURE_WRAP_S, gl.GL_CLAMP_TO_EDGE)
        gl.glTexParameteri(gl.GL_TEXTURE_2D, gl.GL_TEXTURE_WRAP_T, gl.GL_CLAMP_TO_EDGE)
        self.tex = tex
        self.apply_filter()
        self.status = (f"only {self.tex_levels} of {self.src.levels} levels loaded" if err_text else "")
        if err_text and not gl_err_reported:
            report_error(f"{tf_name(fmt.tfmt)}: only {self.tex_levels} of {self.src.levels} levels: {err_text}")

    def apply_filter(self):
        if self.tex is None:
            return
        gl.glBindTexture(gl.GL_TEXTURE_2D, self.tex)
        if self.linear:
            gl.glTexParameteri(gl.GL_TEXTURE_2D, gl.GL_TEXTURE_MIN_FILTER, gl.GL_LINEAR_MIPMAP_LINEAR)
            gl.glTexParameteri(gl.GL_TEXTURE_2D, gl.GL_TEXTURE_MAG_FILTER, gl.GL_LINEAR)
        else:
            gl.glTexParameteri(gl.GL_TEXTURE_2D, gl.GL_TEXTURE_MIN_FILTER, gl.GL_NEAREST_MIPMAP_NEAREST)
            gl.glTexParameteri(gl.GL_TEXTURE_2D, gl.GL_TEXTURE_MAG_FILTER, gl.GL_NEAREST)

    # --- overlay ---
    def threads_text(self):
        if self.src.is_dds:
            return "single threaded (DDS)"
        if not self.pool_threads:
            return "single threaded"
        if not self.use_pool:
            return f"single threaded: job pool of {self.pool_threads} extra thread(s) not used (J)"
        return f"job pool {self.pool_threads} extra thread(s)"

    def error_lines(self):
        """The red error block: the error count and the latest messages (also on stderr)."""
        if not ERROR_LOG:
            return []
        out = [f"ERROR: {error_total()} error(s), {len(ERROR_LOG)} distinct, so far (listed on stderr); the viewer will exit with code 1"]
        for m in ERROR_LOG[-3:]:
            n = ERROR_COUNTS.get(m, 1)
            out.append("  " + m + (f"  (x{n})" if n > 1 else ""))
        return out

    def overlay_lines(self):
        lines = []
        if self.show_info:
            lines += self.src.info_lines()
            api = "GLES" if self.is_gles else "GL"
            lines.append(f"{api} {self.gl_version[0]}.{self.gl_version[1]}: {self.gl_renderer}")
            fmt = self.cur_format()
            if fmt is not None:
                n = len(self.formats)
                lines.append(f"GPU format [{self.fmt_index + 1}/{n}]: {tf_name(fmt.tfmt)}  "
                             f"(GL 0x{fmt.gl_ifmt:04X}, {fmt.layout()}{', HDR' if fmt.hdr else ''})  transcode {self.last_transcode_ms:.1f} ms "
                             f"({self.threads_text()}), {self.last_bytes:,} bytes, {self.tex_levels} level(s)")
            shown = max(self.level, 0)   # auto: the stripe count of level 0
            lvl = "auto (trilinear)" if self.level < 0 else f"{self.level} ({'x'.join(map(str, self.src.level_dims(self.level, self.layer, self.face)))})"
            stripes = self.src.level_stripes(shown, self.layer, self.face) if shown < self.src.levels else None
            stripe_part = "" if stripes is None else f"  stripes {stripes}{' (level 0)' if self.level < 0 else ''}"
            zoom = "fit" if self.zoom is None else f"{self.zoom:.3g}x"
            text = f"auto ({self.text_scale()}x)" if not self.text_scale_setting else f"{self.text_scale_setting}x"
            lines.append(f"level {lvl}{stripe_part}  layer {self.layer}  face {self.face}  view {VIEW_NAMES[self.view]}  "
                         f"{'linear' if self.linear else 'nearest'}  zoom {zoom}  text {text}")
            hdr_part = f"  exposure {self.exposure:g}  tone map {'Reinhard' if self.tonemap else 'clamp'}" if (fmt and fmt.hdr) else ""
            if not (fmt and fmt.chans in (1, 2)):
                chan_note = " (unused by this format)"
            elif self.src.channels_ignored():
                chan_note = " (ignored for HDR sources)"
            else:
                chan_note = ""
            chan_part = f"  channel0 {CHANNEL_NAMES[self.channel0]}  channel1 {CHANNEL_NAMES[self.channel1]}{chan_note}"
            chroma = "n/a (basisu_py too old)" if not ETC1S_CHROMA_FLAG else ("on" if self.etc1s_chroma else "off")
            lines.append(f"decode flags: HIGH_QUALITY {'on' if self.hq else 'off'}  ETC1S chroma filtering {chroma}  BC7 exact opaque alpha {'on' if self.exact_alpha else 'off'}  CPU deblock {DEBLOCK_MODES[self.deblock_mode][0]}"
                         f"{chan_part}{hdr_part}")
            if self.unusable:
                lines.append("transcodable but not on this GPU: " + " ".join(tf_name(f.tfmt) for f in self.unusable))
            if self.failed:
                lines.append("failed: " + " ".join(tf_name(t) for t in self.failed))
            if self.gl_debug_status.startswith("WARNING"):
                lines.append("! " + self.gl_debug_status)
            if self.status:
                lines.append("! " + self.status)
        if self.show_help:
            lines += HELP_TEXT
        elif self.show_info:
            lines.append("? for keys")
        return lines

    def text_scale(self):
        """The overlay's integer pixel scale. Auto: 1x below ~1300 framebuffer rows, 2x up to ~2000 (e.g. 2560x1440), else 3x (e.g.
        3840x2160), using min(height, width * 9/16) so a very wide or very tall window doesn't overscale; and at least the display's
        content scale rounded (a Retina Mac or a 150-200% Windows display gets 2x even in a small window)."""
        if self.text_scale_setting:
            return self.text_scale_setting
        eff = min(self.fb_h, self.fb_w * 9 / 16)
        s = 1 if eff < 1300 else (2 if eff < 2000 else 3)
        return max(s, min(3, int(self.content_scale + 0.5)))

    def update_overlay(self):
        self.overlay_dirty = False
        err = self.error_lines()
        self.overlay_err_state = (len(ERROR_LOG), error_total())
        self.overlay_err_time = time.perf_counter()
        lines = self.overlay_lines()
        if not (lines or err):
            self.overlay_size = (0, 0)
            return
        # The text is rendered at 1x and drawn pixel scaled (nearest filtering) by text_scale(), so it wraps at fb_w / scale.
        sc = self.text_scale()
        avail_w = max(64, self.fb_w // sc)
        font = load_font(15)
        line_h = 18
        dummy = ImageDraw.Draw(Image.new("RGBA", (1, 1)))
        red, yellow, white = (255, 80, 80, 255), (255, 255, 160, 255), (255, 255, 255, 255)
        colored = [(l, red) for l in wrap_lines(err, font, dummy, avail_w - 12)]   # errors first, so they can't be missed
        for l in lines:
            c = yellow if l.startswith("!") else white
            colored += [(w, c) for w in wrap_lines([l], font, dummy, avail_w - 12)]
        width = max(int(dummy.textlength(l, font=font)) for l, _ in colored) + 12
        width = min(width, avail_w)
        img = Image.new("RGBA", (width, line_h * len(colored) + 8), (0, 0, 0, 170))
        d = ImageDraw.Draw(img)
        for i, (l, c) in enumerate(colored):
            d.text((6, 4 + i * line_h), l, font=font, fill=c)
        data = img.tobytes()
        if self.overlay_tex is None:
            self.overlay_tex = gl.glGenTextures(1)
        gl.glBindTexture(gl.GL_TEXTURE_2D, self.overlay_tex)
        gl.glPixelStorei(gl.GL_UNPACK_ALIGNMENT, 1)
        buf = ctypes.create_string_buffer(data, len(data))
        raw_glTexImage2D(gl.GL_TEXTURE_2D, 0, gl.GL_RGBA8, img.width, img.height, 0, gl.GL_RGBA, gl.GL_UNSIGNED_BYTE, buf)
        gl.glTexParameteri(gl.GL_TEXTURE_2D, gl.GL_TEXTURE_MIN_FILTER, gl.GL_NEAREST)
        gl.glTexParameteri(gl.GL_TEXTURE_2D, gl.GL_TEXTURE_MAG_FILTER, gl.GL_NEAREST)
        gl.glTexParameteri(gl.GL_TEXTURE_2D, gl.GL_TEXTURE_MAX_LEVEL, 0)
        self.overlay_size = (img.width * sc, img.height * sc)

    # --- drawing ---
    def image_scale(self):
        """Screen pixels per level 0 texel."""
        if self.zoom is not None:
            return self.zoom
        return min(self.fb_w / self.src.width, self.fb_h / self.src.height) * 0.95

    def draw(self):
        shown = getattr(self, "overlay_err_state", (0, 0))
        if len(ERROR_LOG) != shown[0] or (error_total() != shown[1] and time.perf_counter() - getattr(self, "overlay_err_time", 0.0) > 0.5):
            self.overlay_dirty = True
        gl.glViewport(0, 0, self.fb_w, self.fb_h)
        gl.glClearColor(0.18, 0.18, 0.2, 1.0)
        gl.glClear(gl.GL_COLOR_BUFFER_BIT)
        gl.glBindVertexArray(self.vao)
        try:
            self.draw_image()
        finally:   # the overlay (with any red error block) is drawn even if the image pass raised
            self.draw_overlay()
        gl.glBindVertexArray(0)

    def draw_image(self):
        fmt = self.cur_format()
        if self.tex is not None and fmt is not None:
            s = self.image_scale()
            w, h = self.src.width * s, self.src.height * s
            cx, cy = self.fb_w / 2 + self.pan[0], self.fb_h / 2 + self.pan[1]
            x0, x1 = (cx - w / 2) / self.fb_w * 2 - 1, (cx + w / 2) / self.fb_w * 2 - 1
            y1, y0 = 1 - (cy - h / 2) / self.fb_h * 2, 1 - (cy + h / 2) / self.fb_h * 2
            p = self.prog_image
            gl.glUseProgram(p)
            gl.glActiveTexture(gl.GL_TEXTURE0)
            gl.glBindTexture(gl.GL_TEXTURE_2D, self.tex)
            gl.glUniform1i(gl.glGetUniformLocation(p, "uTex"), 0)
            gl.glUniform4f(gl.glGetUniformLocation(p, "uRect"), x0, y0, x1, y1)
            lod = -1.0 if self.level < 0 else float(min(self.level, self.tex_levels - 1))
            gl.glUniform1f(gl.glGetUniformLocation(p, "uLod"), lod)
            gl.glUniform1i(gl.glGetUniformLocation(p, "uView"), self.view)
            gl.glUniform1i(gl.glGetUniformLocation(p, "uChans"), fmt.chans)
            gl.glUniform1i(gl.glGetUniformLocation(p, "uHdr"), 1 if fmt.hdr else 0)
            gl.glUniform1f(gl.glGetUniformLocation(p, "uExposure"), self.exposure)
            gl.glUniform1i(gl.glGetUniformLocation(p, "uToneMap"), 1 if self.tonemap else 0)
            gl.glDrawArrays(gl.GL_TRIANGLE_FAN, 0, 4)

    def draw_overlay(self):
        if self.overlay_dirty:
            self.update_overlay()
        if self.overlay_size[0]:
            ow, oh = self.overlay_size
            gl.glEnable(gl.GL_BLEND)
            gl.glBlendFunc(gl.GL_SRC_ALPHA, gl.GL_ONE_MINUS_SRC_ALPHA)
            p = self.prog_overlay
            gl.glUseProgram(p)
            gl.glActiveTexture(gl.GL_TEXTURE0)
            gl.glBindTexture(gl.GL_TEXTURE_2D, self.overlay_tex)
            gl.glUniform1i(gl.glGetUniformLocation(p, "uTex"), 0)
            gl.glUniform4f(gl.glGetUniformLocation(p, "uRect"), -1.0, 1.0 - 2.0 * oh / self.fb_h, -1.0 + 2.0 * ow / self.fb_w, 1.0)
            gl.glDrawArrays(gl.GL_TRIANGLE_FAN, 0, 4)
            gl.glDisable(gl.GL_BLEND)

    def read_pixels(self):
        gl.glPixelStorei(gl.GL_PACK_ALIGNMENT, 1)
        # The raw entry point: PyOpenGL's glReadPixels wrapper first sets GL_PACK_SWAP_BYTES / GL_PACK_LSB_FIRST, which GLES doesn't have
        # (GL_INVALID_ENUM, reported by the debug callback as an error).
        buf = ctypes.create_string_buffer(self.fb_w * self.fb_h * 4)
        raw_glReadPixels(0, 0, self.fb_w, self.fb_h, gl.GL_RGBA, gl.GL_UNSIGNED_BYTE, buf)
        img = Image.frombytes("RGBA", (self.fb_w, self.fb_h), buf.raw)
        return img.transpose(Image.FLIP_TOP_BOTTOM).convert("RGB")

    def safe_load_texture(self, where):
        """load_texture(), with an unexpected exception reported (red overlay + stderr) and the format marked as failed, so the
        closing summary names it. The viewer keeps running: other formats can still be chosen."""
        try:
            self.load_texture()
        except Exception:   # noqa: BLE001
            fmt = self.cur_format()
            name = tf_name(fmt.tfmt) if fmt is not None else "no format"
            report_exception(f"{where} ({name})")
            if fmt is not None:
                self.failed.setdefault(fmt.tfmt, ERROR_LOG[-1] if ERROR_LOG else "exception (see stderr)")

    # --- input ---
    def step_format(self, d):
        if not self.formats:
            return
        self.fmt_index = (self.fmt_index + d) % len(self.formats)
        self.safe_load_texture("loading a format")

    def on_key(self, key, shift):
        d = -1 if shift else 1
        reload = False
        if key == "F":
            self.step_format(d)
        elif key == "M":
            n = max(self.tex_levels, 1)
            self.level = (0 if d > 0 else n - 1) if self.level < 0 else (self.level + d) % n
        elif key == "A":
            self.level = -1
        elif key == "L":
            if self.src.layers > 1:
                self.layer = (self.layer + d) % self.src.layers
                reload = True
        elif key == "C":
            if self.src.faces > 1:
                self.face = (self.face + d) % self.src.faces
                reload = True
        elif key == "V":
            self.view = (self.view + d) % len(VIEW_NAMES)
        elif key == "N":
            self.linear = not self.linear
            self.apply_filter()
        elif key == "H":
            self.hq = not self.hq
            reload = True
        elif key == "R":
            if ETC1S_CHROMA_FLAG:
                self.etc1s_chroma = not self.etc1s_chroma
                reload = True
            else:
                self.status = "ETC1S chroma filtering: this basisu_py has no ETC1S_HIGH_QUALITY_CHROMA_FILTERING flag"
        elif key == "O":
            self.exact_alpha = not self.exact_alpha
            reload = True
        elif key in ("[", "]"):
            attr = "channel0" if key == "[" else "channel1"
            setattr(self, attr, ((getattr(self, attr) + 1 + d) % 5) - 1)   # cycles -1, 0, 1, 2, 3
            fmt = self.cur_format()
            reload = bool(fmt and fmt.chans in (1, 2))
        elif key == "J":
            if self.pool_threads > 0:
                # The pool stays set: each KTX2 transcode just passes use_job_pool=False while it's toggled off.
                self.use_pool = not self.use_pool
                print(f"Threaded transcoding: job pool of {self.pool_threads} extra thread(s) {'used' if self.use_pool else 'not used'}")
                reload = not self.src.is_dds
            else:
                self.status = "no job pool available (WASM backend, or --threads 0)"
        elif key == "D":
            self.deblock_mode = (self.deblock_mode + 1) % len(DEBLOCK_MODES)
            reload = True
        elif key == "E":
            self.exposure = self.exposure / 2 if shift else self.exposure * 2
        elif key == "T":
            self.tonemap = not self.tonemap
        elif key == "Z":
            self.set_zoom(self.image_scale() * 1.25)
        elif key == "X":
            self.set_zoom(self.image_scale() / 1.25)
        elif key in ("0", "SPACE"):
            self.zoom, self.pan = None, [0.0, 0.0]
        elif key == "1":
            self.zoom, self.pan = 1.0, [0.0, 0.0]
        elif key == "U":
            self.text_scale_setting = (self.text_scale_setting + d) % 5   # auto, 1x, 2x, 3x, 4x
        elif key == "I":
            self.show_info = not self.show_info
        elif key == "?":
            self.show_help = not self.show_help
        elif key == "S":
            self.shot_index += 1
            name = f"ktx2_viewer_{self.shot_index}.png"
            self.draw()
            self.read_pixels().save(name)
            print(f"Saved {name}")
        elif key in ("LEFT", "RIGHT", "UP", "DOWN"):
            step = 64.0
            self.pan[0] += {"LEFT": step, "RIGHT": -step}.get(key, 0.0)
            self.pan[1] += {"UP": step, "DOWN": -step}.get(key, 0.0)
        if reload:
            self.safe_load_texture("reloading the format")
        self.overlay_dirty = True

    def set_zoom(self, z):
        self.zoom = max(1.0 / 64, min(z, 256.0))

# -----------------------------------------------------------------------------
# Fonts
# -----------------------------------------------------------------------------
def wrap_lines(lines, font, draw, max_w):
    """Word-wrap each line to max_w pixels; continuation lines are indented."""
    out = []
    for line in (part for l in lines for part in str(l).split("\n")):   # textlength() can't measure multi-line text
        cur = ""
        for word in line.split(" "):
            trial = word if not cur else cur + " " + word
            if cur and draw.textlength(trial, font=font) > max_w:
                out.append(cur)
                cur = "    " + word
            else:
                cur = trial
        out.append(cur)
    return out

_FONT_CACHE = {}
def load_font(size):
    if size in _FONT_CACHE:
        return _FONT_CACHE[size]
    for name in ("DejaVuSansMono.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf", "consola.ttf", "Menlo.ttc",
                 "/System/Library/Fonts/Menlo.ttc", "/System/Library/Fonts/Monaco.ttf", "cour.ttf"):
        try:
            f = ImageFont.truetype(name, size)
            _FONT_CACHE[size] = f
            return f
        except OSError:
            continue
    f = ImageFont.load_default()
    _FONT_CACHE[size] = f
    return f

# -----------------------------------------------------------------------------
# Main
# -----------------------------------------------------------------------------
def pick_start_format(v, name):
    if not name:
        return
    try:
        want = TF.from_name(name)
    except ValueError:
        want = None
    for i, f in enumerate(v.formats):
        if f.tfmt == want:
            v.fmt_index = i
            return
    print(f"WARNING: --format {name}: not available here (choices: {' '.join(tf_name(f.tfmt) for f in v.formats)})")

def print_summary(v):
    print("\n".join(v.src.info_lines()))
    print(f"Context: {v.gl_version_str} | {v.gl_renderer}")
    print(v.gl_debug_status)
    print("Usable formats (file + GPU): " + (" ".join(tf_name(f.tfmt) for f in v.formats) or "none"))
    if v.unusable:
        print("Transcodable but not on this GPU/driver: " + " ".join(tf_name(f.tfmt) for f in v.unusable))

def print_closing_summary(v):
    """If anything went wrong: say so plainly on stderr, name the formats that failed, and return 1 (the exit code); else 0."""
    if not (ERROR_LOG or v.failed):
        return 0
    failed = [tf_name(t) for t in v.failed]
    gl_part = f", {GL_ERROR_COUNT} of them OpenGL errors" if GL_ERROR_COUNT else ""
    print(f"ERROR: exiting with code 1: {error_total()} error(s) ({len(ERROR_LOG)} distinct{gl_part}), listed above.", file=sys.stderr)
    if failed:
        print(f"ERROR: {len(failed)} format(s) failed to load: {', '.join(failed)}", file=sys.stderr)
    else:
        print("ERROR: every format that was shown loaded; the errors came from elsewhere (see the messages above).", file=sys.stderr)
    sys.stderr.flush()
    return 1

def run_headless(v, out_dir):
    """Render every usable format to out_dir/<name>.png through an offscreen framebuffer."""
    os.makedirs(out_dir, exist_ok=True)
    fbo = gl.glGenFramebuffers(1)
    rb = gl.glGenRenderbuffers(1)
    gl.glBindRenderbuffer(gl.GL_RENDERBUFFER, rb)
    gl.glRenderbufferStorage(gl.GL_RENDERBUFFER, gl.GL_RGBA8, v.fb_w, v.fb_h)
    gl.glBindFramebuffer(gl.GL_FRAMEBUFFER, fbo)
    gl.glFramebufferRenderbuffer(gl.GL_FRAMEBUFFER, gl.GL_COLOR_ATTACHMENT0, gl.GL_RENDERBUFFER, rb)
    if gl.glCheckFramebufferStatus(gl.GL_FRAMEBUFFER) != gl.GL_FRAMEBUFFER_COMPLETE:
        raise RuntimeError("offscreen framebuffer incomplete")
    ok = 0
    for i in range(len(v.formats)):
        v.fmt_index = i
        name = tf_name(v.formats[i].tfmt)
        path = os.path.join(out_dir, f"{name}.png")
        try:
            v.load_texture()
            v.overlay_dirty = True
            v.draw()
            gl.glFinish()
            v.read_pixels().save(path)
        except Exception:   # noqa: BLE001 - reported; the other formats are still rendered
            report_exception(f"headless render of {name}")
            v.failed.setdefault(v.formats[i].tfmt, ERROR_LOG[-1] if ERROR_LOG else "exception (see stderr)")
        res = "FAILED: " + v.failed[v.formats[i].tfmt] if v.formats[i].tfmt in v.failed else \
              f"ok, {v.tex_levels} level(s), {v.last_bytes:,} bytes, {v.last_transcode_ms:.1f} ms" + (f" ({v.status})" if v.status else "")
        if v.formats[i].tfmt not in v.failed:
            ok += 1
        print(f"  {name:24s} {res} -> {path}")
    print(f"Headless: {ok} of {len(v.formats)} format(s) uploaded and rendered.")
    return print_closing_summary(v)

def main():
    args = ARGS
    try:
        win_w, win_h = (int(x) for x in args.size.lower().split("x"))
    except ValueError:
        print(f"ERROR: --size must be WxH, got {args.size}", file=sys.stderr, flush=True)
        return 2
    tr = Transcoder()
    print(f"basisu_py transcoder: backend {tr.backend_name}, version {tr.get_version()}")
    threads = args.threads if args.threads is not None else max((os.cpu_count() or 1) - 1, 0)
    threads = max(0, min(threads, 255))
    if threads > 0:
        if tr.is_job_pool_supported() and tr.set_job_pool_threads(threads):
            print(f"Job pool: {tr.get_job_pool_threads()} extra worker thread(s) (threaded transcoding within each level)")
        else:
            print("Job pool unavailable (e.g. the WASM backend): transcoding single threaded")
    try:
        src = Source(tr, args.file)
    except Exception as e:   # noqa: BLE001
        print(f"ERROR: can't open {args.file}: {e}", file=sys.stderr, flush=True)
        return 1
    prefer = "gl" if args.gl else ("gles" if args.gles else None)
    v = Viewer(src, win_w, win_h, bool(args.headless))
    v.tr = tr
    v.channel0, v.channel1 = args.transcode_channels
    v.pool_threads = tr.get_job_pool_threads()
    v.text_scale_setting = 0 if args.text_scale == "auto" else int(args.text_scale)

    if args.gl_debug and sys.platform == "darwin":
        print("NOTE: --gl-debug: macOS OpenGL has no debug contexts or debug messages; GL errors are still checked")
    if USE_EGL_HEADLESS or USE_CGL_HEADLESS:
        if USE_EGL_HEADLESS:
            create_egl_headless_context(prefer)
        else:
            create_cgl_headless_context()
        v.init_gl()
        print_summary(v)
        pick_start_format(v, args.format)
        return run_headless(v, args.headless)

    if IS_LINUX and args.glfw_platform != "auto" and hasattr(glfw, "PLATFORM") and hasattr(glfw, "platform_supported"):
        want = glfw.PLATFORM_WAYLAND if args.glfw_platform == "wayland" else glfw.PLATFORM_X11
        try:   # glfw 3.4+: request the platform (3.3 libraries are built for one platform only)
            if glfw.platform_supported(want):
                glfw.init_hint(glfw.PLATFORM, want)
            else:
                print(f"WARNING: this glfw library doesn't support --glfw-platform {args.glfw_platform}")
        except Exception:   # noqa: BLE001 - an older library without the 3.4 functions
            pass
    if not glfw.init():
        print("ERROR: glfw.init() failed (no display?). On Linux, --headless works without one.", file=sys.stderr, flush=True)
        return 1
    tries = []
    if prefer != "gles":
        gl_hints = [(glfw.CLIENT_API, glfw.OPENGL_API), (glfw.CONTEXT_VERSION_MAJOR, 3), (glfw.CONTEXT_VERSION_MINOR, 3),
                    (glfw.OPENGL_PROFILE, glfw.OPENGL_CORE_PROFILE), (glfw.OPENGL_FORWARD_COMPAT, glfw.TRUE)]
        if USE_EGL_CONTEXTS:
            gl_hints.append((glfw.CONTEXT_CREATION_API, glfw.EGL_CONTEXT_API))   # matches PyOpenGL's EGL platform (see the top of the file)
        tries.append(("OpenGL 3.3 core", gl_hints))
    if prefer != "gl" and sys.platform != "darwin":
        tries.append(("OpenGL ES 3.0", [(glfw.CLIENT_API, glfw.OPENGL_ES_API), (glfw.CONTEXT_CREATION_API, glfw.EGL_CONTEXT_API),
                      (glfw.CONTEXT_VERSION_MAJOR, 3), (glfw.CONTEXT_VERSION_MINOR, 0)]))
    if args.gl_debug:   # each context type: with the debug hint first, then without it (some drivers refuse debug contexts)
        tries = [t for label, hints in tries for t in ((label + " (debug)", hints + [(glfw.OPENGL_DEBUG_CONTEXT, glfw.TRUE)]), (label, hints))]
    win = None
    for i, (label, hints) in enumerate(tries):
        glfw.default_window_hints()
        for k, val in hints:
            glfw.window_hint(k, val)
        if args.headless:
            glfw.window_hint(glfw.VISIBLE, glfw.FALSE)
        else:
            # Windows / X11: size the window in the display's scaled units (--size 1024x768 at 200% scaling = 2048x1536 pixels), so it
            # isn't tiny on a high-DPI display. (macOS and Wayland already work in scaled units.) Headless renders stay exactly --size.
            try:
                glfw.window_hint(glfw.SCALE_TO_MONITOR, glfw.TRUE)
            except Exception:
                pass
        win = glfw.create_window(win_w, win_h, f"ktx2_viewer - {os.path.basename(args.file)}", None, None)
        if not win:
            print(f"Couldn't create a {label} context, trying the next one")
            continue
        glfw.make_context_current(win)
        renderer = (gl.glGetString(gl.GL_RENDERER) or b"").decode(errors="replace")
        # A software rasterizer (e.g. Mesa's llvmpipe for desktop GL on a GLES-only GPU such as PowerVR): with EGL contexts, try the next
        # context type, which may reach the real GPU; keep it only if nothing else works. (Not with GLX: the GLES fallback is always an EGL
        # context, which PyOpenGL's GLX platform can't see.)
        if USE_EGL_CONTEXTS and any(k in renderer.lower() for k in ("llvmpipe", "softpipe", "swrast", "swiftshader")) and (i + 1 < len(tries)):
            print(f"The {label} context is a software renderer ({renderer}), trying the next one")
            glfw.destroy_window(win)
            win = None
            continue
        print(f"Created a {label} context ({renderer})")
        break
    if not win:
        print("ERROR: no usable OpenGL / OpenGL ES context", file=sys.stderr, flush=True)
        if IS_LINUX:
            print("       Linux: try --context-api egl or native, --glfw-platform x11 or wayland, --gles", file=sys.stderr, flush=True)
        glfw.terminate()
        return 1
    glfw.make_context_current(win)
    glfw.swap_interval(1)
    v.init_gl()
    if not args.headless:
        # The scaled window may not fit a small display (e.g. 1366x768 at 125%): shrink it, keeping the aspect ratio.
        try:
            _, _, aw, ah = glfw.get_monitor_workarea(glfw.get_primary_monitor())
            ww, wh = glfw.get_window_size(win)
            k = min(1.0, (aw * 0.95) / max(ww, 1), (ah * 0.9) / max(wh, 1))
            if k < 1.0:
                glfw.set_window_size(win, max(int(ww * k), 64), max(int(wh * k), 64))
                glfw.poll_events()
        except Exception:
            pass
    v.fb_w, v.fb_h = glfw.get_framebuffer_size(win)
    if not args.headless:   # headless renders depend only on --size (and --text-scale), not on the display
        try:
            v.content_scale = max(glfw.get_window_content_scale(win))
        except Exception:
            v.content_scale = 1.0
    print_summary(v)
    pick_start_format(v, args.format)

    if args.headless:
        rc = run_headless(v, args.headless)
        glfw.terminate()
        return rc

    v.safe_load_texture("loading the first format")

    @guarded("key handler")
    def key_cb(window, key, scancode, action, mods):
        if action not in (glfw.PRESS, glfw.REPEAT):
            return
        if key in (glfw.KEY_ESCAPE, glfw.KEY_Q):
            glfw.set_window_should_close(window, True)
            return
        shift = bool(mods & glfw.MOD_SHIFT)
        names = {glfw.KEY_LEFT: "LEFT", glfw.KEY_RIGHT: "RIGHT", glfw.KEY_UP: "UP", glfw.KEY_DOWN: "DOWN", glfw.KEY_F1: "?",
                 glfw.KEY_SLASH: "?", glfw.KEY_0: "0", glfw.KEY_1: "1", glfw.KEY_SPACE: "SPACE",
                 glfw.KEY_LEFT_BRACKET: "[", glfw.KEY_RIGHT_BRACKET: "]"}
        if key in names:
            v.on_key(names[key], shift)
        elif glfw.KEY_A <= key <= glfw.KEY_Z:
            v.on_key(chr(key), shift)

    def pixel_scale(window):
        # framebuffer pixels per window (cursor) unit: 1 normally, 2 on a Retina Mac or a HiDPI Wayland output
        ww, wh = glfw.get_window_size(window)
        return (v.fb_w / ww if ww > 0 else 1.0), (v.fb_h / wh if wh > 0 else 1.0)

    @guarded("scroll handler")
    def scroll_cb(window, dx, dy):
        if dy == 0:
            return
        mx, my = glfw.get_cursor_pos(window)
        sx, sy = pixel_scale(window)
        mx, my = mx * sx, my * sy
        old = v.image_scale()
        v.set_zoom(old * (1.25 if dy > 0 else 1 / 1.25))
        k = v.zoom / old   # keep the texel under the cursor in place
        cx, cy = v.fb_w / 2 + v.pan[0], v.fb_h / 2 + v.pan[1]
        v.pan[0] += (mx - cx) * (1 - k)
        v.pan[1] += (my - cy) * (1 - k)
        v.overlay_dirty = True

    @guarded("mouse button handler")
    def button_cb(window, button, action, mods):
        if button == glfw.MOUSE_BUTTON_LEFT:
            v.dragging = glfw.get_cursor_pos(window) if action == glfw.PRESS else None

    @guarded("mouse move handler")
    def cursor_cb(window, x, y):
        if v.dragging is not None:
            sx, sy = pixel_scale(window)
            v.pan[0] += (x - v.dragging[0]) * sx
            v.pan[1] += (y - v.dragging[1]) * sy
            v.dragging = (x, y)

    @guarded("resize handler")
    def size_cb(window, w, h):
        v.fb_w, v.fb_h = max(w, 1), max(h, 1)
        v.overlay_dirty = True

    @guarded("display scale handler")
    def content_scale_cb(window, xs, ys):   # e.g. the window moved to a display with another scale
        v.content_scale = max(xs, ys)
        v.overlay_dirty = True

    glfw.set_key_callback(win, key_cb)
    glfw.set_scroll_callback(win, scroll_cb)
    glfw.set_mouse_button_callback(win, button_cb)
    glfw.set_cursor_pos_callback(win, cursor_cb)
    glfw.set_framebuffer_size_callback(win, size_cb)
    try:
        glfw.set_window_content_scale_callback(win, content_scale_cb)
    except Exception:
        pass
    while not glfw.window_should_close(win):
        try:
            v.draw()
        except Exception:   # noqa: BLE001 - reported once (red overlay + stderr), the window stays up
            report_exception("drawing")
        glfw.swap_buffers(win)
        glfw.wait_events_timeout(0.1)
    glfw.terminate()
    return print_closing_summary(v)

if __name__ == "__main__":
    sys.exit(main())
