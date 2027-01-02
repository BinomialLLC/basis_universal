# ktx2_viewer: a developer viewer for .KTX2 and .DDS files

`ktx2_viewer.py` opens one `.ktx2` (any Basis Universal format: ETC1S, UASTC LDR/HDR, XUASTC LDR, ASTC LDR/HDR, XUBC7) or `.dds`
file, transcodes it with `basisu_py` to a GPU texture format, uploads every mip level and displays it. It's a simple, key-driven
test/development tool, not an end-user application.

- **Formats:** you step through every transcode target that both the file and the current GPU/driver support: BC1/3/4/5/6H/7,
  ETC1, ETC2 RGB/RGBA, EAC R11/RG11, ASTC LDR and HDR (all 14 block sizes each; HDR 5x4-12x12 only from standard ASTC HDR KTX2
  files of that size), PVRTC1/2, ATC, FXT1, and the uncompressed
  RGBA8, RGB565, BGR565 (desktop GL only), RGBA4444, RGB9E5 and RGB/RGBA half float. Each switch re-transcodes and re-uploads.
  Targets the file supports but the GPU doesn't are listed in the overlay, as are any whose upload failed.
- **Metadata overlay:** format, size, levels, layers, faces, sRGB/alpha/HDR flags, the DFD color model/primaries/transfer
  function, the deblocking filter ID, the HDR map range and the key/value pairs (KTX2, from `Transcoder.get_ktx2_info()` and
  `get_key_value_str()`); the DDS format, the closest transcoder format and whether it's a passthrough (DDS). Also the GL context
  and renderer, the current GPU format with its block size and bytes per block (or pixel) from `Transcoder.format_info()`, its
  transcode time and size, the current level's stripe count (KTX2), and the current view settings.
- **Contexts:** a desktop OpenGL 3.3 core context (Windows, macOS, x64 Linux), else OpenGL ES 3.0+ (ARM Linux boards such as the
  Raspberry Pi 5, whose desktop GL stops at 3.1). `--gl` / `--gles` force one. The shaders compile as GLSL 3.30, GLSL ES 3.00
  or GLSL 1.40.

## Running it

When run from inside a repo checkout, `ktx2_viewer.py` loads the in-tree `python/basisu_py/` package (using native `.so`/`.pyd` modules you built into `python/basisu_py/`, or falling back to the bundled WASM modules via `wasmtime`). To use an installed local wheel built with `python/build_wheel.py`, run a copy of the script outside the repo. On Windows, use `py` (matching your Python 3.11+ interpreter) in place of `python`.

```
pip install glfw PyOpenGL numpy Pillow
python ktx2_viewer.py file.ktx2
python ktx2_viewer.py file.dds --format ETC2_RGBA
python ktx2_viewer.py file.ktx2 --threads 0
python ktx2_viewer.py file.ktx2 --text-scale 2
python ktx2_viewer.py file.ktx2 --format BC5_RG --transcode-channels 0 1
```

The overlay text is drawn pixel scaled (nearest filtering), by default automatically: 1x for framebuffers below about 1300 rows,
2x up to about 2000 (e.g. 2560x1440), 3x above that (e.g. 3840x2160), using min(height, width * 9/16); and at least the display's
content scale rounded (a Retina Mac, or Windows at 150-250%, gets 2x even in a small window). It updates as the window is resized or
moved to another display. `U` / Shift+U cycles auto, 1x, 2x, 3x and 4x; `--text-scale 1|2|3|4` sets it at startup. The overlay line
"text auto (2x)" shows the current choice. On Windows and X11 the window is created in the display's scaled units (`--size 1024x768`
at 200% scaling opens a 2048x1536 pixel window, shrunk to fit the screen if needed); headless renders are always exactly `--size`,
and their auto text scale ignores the display.

`--threads N` sets the transcoder job pool's extra worker threads (default: the CPU count - 1; 0 = single threaded). Each level's
transcode is split across them where the transcoder supports it (XUASTC LDR and XUBC7: striped levels decode their stripes in
parallel - the overlay shows each level's stripe count - and XUASTC's deblocking and final encode run in bands; levels of 64 blocks
or less always stay single threaded; ASTC LDR, UASTC LDR 4x4, the
ETC1S chroma filter (ETC1S_HIGH_QUALITY_CHROMA_FILTERING, toggled with `R`) and UASTC HDR 4x4 / ASTC HDR 4x4-12x12 to BC6H, RGB9E5 and half float for large levels); the levels are
still transcoded one after another. The overlay shows the thread count next to the transcode time (transcoding only, not the GL
uploads), and `J` toggles threaded transcoding off and on and re-transcodes, to compare the times: the pool stays set, each KTX2
transcode just passes `use_job_pool=False` while it's off. Native backend only (the WASM backend is single threaded), and DDS
transcodes don't use the pool. The overlay's level line shows the current level's stripe count (KTX2; level 0's in auto mip
mode, `Transcoder.get_ktx2_level_info().num_stripes`): XUASTC LDR and XUBC7 levels split into 2 or more stripes are the ones
whose transcode the pool can split; every other format shows 1.

`basisu_py` is found by searching upward from the script (the in-tree `python/basisu_py`), else an installed `basisu` wheel is
used. Without a native module for your platform and Python version it uses the WASM backend, which needs `pip install wasmtime`.

On Debian based Linux distros (e.g. Raspberry Pi OS) the system Python is "externally managed": use a virtual environment, e.g.
`python3 -m venv --system-site-packages venv` (reusing the distro's PyOpenGL, numpy and Pillow) and `venv/bin/pip install glfw`.
glfw also needs the `libglfw3` system package on some distros.

## Linux window systems, and unusual GPUs

By default it just works on Windows, macOS and ordinary Linux desktops:

- **X11 sessions:** glfw's native GLX context, PyOpenGL's GLX platform.
- **Wayland sessions** (the default on current Ubuntu, Fedora and Raspberry Pi OS desktops): glfw's usual XWayland window, with its contexts
  created through EGL. PyOpenGL >= 3.1.7 uses its EGL platform on Wayland by itself, and the two must agree (otherwise: "Attempt to retrieve
  context when no valid context"). A software renderer (llvmpipe and the like) is then skipped if another context type is left to try.

For unusual machines (Linux only):

- `--glfw-platform wayland` opens a native Wayland window instead of an XWayland one. Some drivers (e.g. PowerVR on RISC-V boards) only
  accelerate native Wayland; through XWayland they fall back to software. It needs a glfw with Wayland support: pip's glfw bundles one on
  x86_64/aarch64; elsewhere install it (Debian/Ubuntu: `libglfw3-wayland`, which replaces the X11-only `libglfw3`).
- `--context-api egl|native` forces how the context is created (PyOpenGL is matched to it), e.g. `--context-api egl --gles` for a GLES-only
  GPU on an X11 session.
- `--gl` / `--gles` restrict the context type.

Example, a GLES-only PowerVR GPU on a Wayland desktop (Orange Pi RV2, Ubuntu 24.04 RISC-V): with Ubuntu's X11-only `libglfw3` the window
comes through XWayland and renders in software; after `sudo apt install libglfw3-wayland` it runs with no options on the PowerVR (the
default Wayland path skips the software desktop GL context and uses GLES). With an X11-only glfw, `--gles --glfw-platform wayland` can't
help: the options only choose between what the installed glfw supports. glfw 3.3's native Wayland windows have no title bar on compositors
without server-side decorations (glfw 3.4 adds libdecor); move them with the desktop's Super/Alt + drag.

## Headless mode

```
python ktx2_viewer.py file.ktx2 --headless out_dir [--size 1024x768]
```

renders every usable format (level 0, fitted, with the overlay) to `out_dir/<format>.png` and exits with 0 only if every format
uploaded and rendered. It uses the interactive defaults, so ETC1S chroma filtering is on. It uses the GPU without a window or display: an EGL surfaceless context on Linux (also over SSH), a CGL
context on macOS (also over SSH: it allows "offline" renderers, which is how the GPU appears without a display session), and a
hidden glfw window on Windows. The overlay's renderer line shows which GPU was used (a software renderer shows up as e.g.
`llvmpipe`; on Linux, using the GPU without a display session needs membership of the `render` group).

## OpenGL errors and debug messages

- Every error is shown in red at the top of the overlay (even with the info overlay hidden) and printed on stderr as an `ERROR:`
  line, and the viewer then exits with code 1 (headless or windowed). This covers failed texture uploads, GL errors left over from
  earlier GL calls, driver debug messages of type error or of high severity, failed transcodes, and unexpected exceptions (also
  with a traceback on stderr; the viewer keeps running).
- When the driver supports debug output (GL 4.3, GLES 3.2 or `KHR_debug`), the viewer always installs a debug message callback.
  Its other messages (performance warnings, notifications) are printed to stdout as `OpenGL debug:` lines. If the callback can't
  be installed (no debug output support, e.g. macOS, or no entry point), the viewer prints a `WARNING:` and shows it in yellow on the
  overlay. This isn't fatal: GL errors are still checked.
- `--gl-debug` asks for an OpenGL debug context, which usually makes the driver report more. The startup summary says whether
  debug messages are on, and whether the context is a debug context. macOS has neither.

## Keys

Shift reverses the stepping keys.

| Key | Action |
|---|---|
| F / Shift+F | next / previous GPU format |
| M / Shift+M | next / previous mip level (leaves "auto" trilinear mode); A returns to auto |
| L / Shift+L | next / previous array layer |
| C / Shift+C | next / previous cubemap face |
| V / Shift+V | view: RGBA over a checkerboard, RGB, R, G, B, A |
| N | nearest / linear filtering |
| H | toggle the HIGH_QUALITY decode flag (ETC1S ignores it: its chroma filter has its own flag, see `R`) |
| R | toggle the ETC1S_HIGH_QUALITY_CHROMA_FILTERING decode flag: ETC1S's adaptive chroma filter (re-encodes the filtered blocks; ETC1S only). On by default, like KTX2 Studio's "ETC1S high quality chroma filtering" box; the overlay's decode flags line shows it. With a `basisu_py` too old to have the flag, R only reports that the flag is unavailable and the overlay says n/a |
| O | toggle the BC7_EXACT_OPAQUE_ALPHA decode flag: BC7 from UASTC/XUASTC/ASTC LDR (and re-encoded DDS/KTX2 BC sources) decodes alpha 255 exactly on opaque blocks (automatically disables XUASTC LDR's fast direct BC7 paths); XUBC7 sets it at encode time |
| [ / ] (Shift reverses) | cycle the 1st / 2nd source channel of the one/two channel targets (BC4, BC5, EAC R11, EAC RG11): -1 = auto (the default), R, G, B, A (0-3), the transcoder's `channel0` / `channel1` parameters; unused by the other targets |
| J | toggle threaded transcoding off/on (KTX2: each transcode's `use_job_pool`; the pool itself stays set) and re-transcode, to compare the transcode times |
| D | transcoder CPU deblocking: default, off (NO_DEBLOCK_FILTERING), forced (FORCE_DEBLOCK_FILTERING) |
| E / Shift+E | HDR exposure up / down one stop |
| T | HDR tone mapping: Reinhard / clamp |
| Mouse wheel, Z / X | zoom in / out (the wheel zooms about the cursor) |
| 0 / 1 | fit to window / one level 0 texel per pixel |
| Arrows, left drag | pan |
| Space | reset the view: pan and zoom back to fit, centered |
| S | save a screenshot (`ktx2_viewer_<n>.png` in the current directory) |
| I | toggle the info overlay |
| ? or F1 | toggle the key help |
| U / Shift+U | overlay text size: auto, 1x, 2x, 3x, 4x |
| Esc, Q | quit |

## Notes

- Texels are shown as stored: no sRGB decode, and the default framebuffer isn't sRGB, so sRGB content displays as intended. HDR
  formats are linear: they're multiplied by the exposure, tone mapped (Reinhard or clamped) and sRGB encoded in the shader.
- One channel formats (BC4, EAC R11) show as gray; two channel ones (BC5, EAC RG11) as red/green. For a file without those
  channels the source channels are auto (-1, chosen by the transcoder), as `transcode_tfmt_handle()` documents;
  `[` / `]` (or `--transcode-channels C0 C1` at startup) pick them explicitly (`channel0` / `channel1`). Source channels (0-3 = R,G,B,A) for BC4/EAC R11 (channel0) and BC5/EAC RG11 (both). -1 = auto (the default): BC4/R11 R; BC5/RG11 R,G, or R,A if a .ktx2/.basis written by basisu has alpha. The transcoder ignores them for HDR sources (the overlay
  says so) and for same-format copies (a BC4/BC5 .dds or standard BC .ktx2 shown as its own format: not re-encoded); ETC1S reads
  0-2 from the color slice and 3 from the alpha slice. Only ETC1S fails on a missing channel (channel 3 without alpha slices); other
  opaque sources read alpha as 255, and a DDS/standard BC source's missing channels read as constants.
- ETC1 is uploaded as ETC2 RGB8 when the context has ETC2 (ETC1 is a subset of it).
- A forced mip level samples just that level; the quad keeps the level 0 size.
- The format list is what the GL driver exposes, which can be less than the hardware supports. macOS: Apple's OpenGL (4.1, on
  Metal) exposes only S3TC (BC1/BC3) and core RGTC (BC4/BC5) on Apple silicon, although the GPU itself supports ASTC, ETC2 and
  BC6H/BC7 (only Metal exposes them). NVIDIA's desktop GL doesn't expose ASTC. Mesa's V3D driver (Raspberry Pi 5) exposes ETC2/EAC,
  ASTC LDR, BC1-3 and RGTC, but not BPTC.
- See also `../shader_deblocking/`, the GPU deblocking shader sample.
