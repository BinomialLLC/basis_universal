// main.rs
// Copyright (C) 2019-2026 Binomial LLC. All Rights Reserved.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//    http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

//! `xuastc-dec`: command line tool for the `xuastc_dec` library: inspect, validate and decode XUASTC LDR `.ktx2` files.
//!
//! ```text
//! xuastc-dec info FILE.ktx2                       container, DFD / key-value essentials, per-image XUASTC facts
//! xuastc-dec validate FILE.ktx2 [--threads N] [--quiet]   decode every image (ASTC and RGBA8); exit 0 iff all decode
//! xuastc-dec unpack FILE.ktx2 [--out-dir DIR] [--prefix] [--deblock default|on|off] [--threads N] [--quiet]
//!                  [--no-astc] [--no-dds] [--dds-mip-chain] [--high-quality]   (alias: decode)
//! ```
//!
//! `unpack` writes, for every image (level l, layer y, face f), `DIR/L<l>_Y<y>_F<f>.astc` (the native ASTC blocks, a
//! standard 16-byte `.astc` header with the level's width / height), `DIR/L<l>_Y<y>_F<f>.png` (RGBA8, deblocked per
//! `--deblock`, default: the file's `DeblockFilterID`) and `DIR/L<l>_Y<y>_F<f>.dds` (BC7: the RGBA8 image encoded by the
//! `bc7f` real-time BC7 encoder, `xuastc_dec::Decoder::decode_bc7`). With `--dds-mip-chain` the BC7 output is instead,
//! per layer / face, `DIR/Y<y>_F<f>_mips.dds` (the whole mip chain), per cubemap layer `DIR/Y<y>_cube.dds`, and for
//! arrays `DIR/array.dds`, laid out like `basisu -unpack`'s BC7 `.dds` files (the `dds` module). `--no-astc` /
//! `--no-dds` skip those files (with `--no-dds`, `--dds-mip-chain` and `--high-quality` have no effect: a warning each);
//! `--high-quality` selects the BC7 encoder's slower, higher quality mode (the C++ `cDecodeFlagsHighQuality`).
//!
//! "We write a valid file or we do not write a file": `unpack` first decodes every image and builds every output file
//! in memory (so its peak memory is the sum of all outputs), and writes only if all of them succeeded; any decode error
//! writes nothing (not even the output directory). Each file is written atomically (`outfile`: a `<name>.tmp-<pid>`
//! file in the same directory, renamed onto the final name), so no partial file ever appears under an output name. If
//! a write fails after earlier files of the run were written (e.g. a full disk), the error (exit 2) lists the files that
//! were written; each of those is complete.
//!
//! `--threads N` has the library's meaning (`DecodeParams::threads`): 1 = serial, N > 1 = threaded (stripes and
//! deblocking and BC7 encode bands), 0 = all logical CPUs. The CLI's default is 0; the output does not depend on it.
//!
//! Paths are kept as `OsString`s, so non-UTF-8 file names work where the OS allows them.
//!
//! Output rules (repository policy): normal output and warnings go to stdout, errors to stderr.
//! Exit codes: 0 success, 1 the file was rejected or an image failed to decode, 2 usage or I/O error.
//!
//! Everything here goes through the library's public API (`xuastc_dec::Decoder`, `DecodeParams`,
//! `AstcImage::try_to_astc_file`, `DecodeError::kind`): the CLI adds argument parsing, file I/O, the PNG writer and the
//! messages, nothing a library user could not do.
#![forbid(unsafe_code)]

use std::ffi::{OsStr, OsString};
use std::fmt::Write as _;
use std::io::Write;
use std::path::{Path, PathBuf};
use std::process::ExitCode;

use xuastc_dec::ktx2::{Ktx2, Ktx2Error, channel_id_name, color_primaries_name};
use xuastc_dec::{Deblocking, DecodeError, DecodeParams, Decoder, ErrorKind};

// The .dds writer and the atomic file output live in the shared `tex-files` crate (with the .astc reader / writer).
use tex_files::{dds, outfile};
#[cfg_attr(not(test), allow(dead_code, reason = "RGB output and adler32 are used by tests only"))]
mod png;

use png::{PngColor, encode_png};

/// The CLI package version.
const CLI_VERSION: &str = env!("CARGO_PKG_VERSION");

/// The kinds of command failure; each has its exit code.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum FailKind {
    /// A command-line mistake: exit 2, plus the "run --help" hint.
    Usage,
    /// A file system / I/O problem (input not found, a directory, an output write failed): exit 2, no hint (the
    /// command line itself was fine).
    Io,
    /// The file was rejected or an image failed to decode (any [`DecodeError`], whatever its [`ErrorKind`]): exit 1.
    Rejected,
    /// The reader of our stdout went away (broken pipe, e.g. `xuastc-dec info f.ktx2 | head`): stop quietly, exit 0.
    BrokenPipe,
}

impl FailKind {
    fn exit_code(self) -> u8 {
        match self {
            Self::Usage | Self::Io => 2,
            Self::Rejected => 1,
            Self::BrokenPipe => 0,
        }
    }
}

/// A command failure: its kind and message (printed to stderr, except for a broken pipe).
struct Failure {
    kind: FailKind,
    msg: String,
}

/// A stdout write error: a broken pipe ends the command quietly (exit 0); anything else is an I/O error (exit 2).
fn write_failure(e: &std::io::Error) -> Failure {
    if e.kind() == std::io::ErrorKind::BrokenPipe {
        Failure { kind: FailKind::BrokenPipe, msg: String::new() }
    } else {
        io_error(format!("cannot write to stdout: {e}"))
    }
}

/// `writeln!` to the command's output; a write error returns its [`Failure`] (never a panic, unlike `println!`).
macro_rules! outln {
    ($w:expr) => {
        writeln!($w).map_err(|e| write_failure(&e))?
    };
    ($w:expr, $($a:tt)*) => {
        writeln!($w, $($a)*).map_err(|e| write_failure(&e))?
    };
}

/// `write!` counterpart of [`outln!`].
macro_rules! out {
    ($w:expr, $($a:tt)*) => {
        write!($w, $($a)*).map_err(|e| write_failure(&e))?
    };
}

/// Prints the usage text to stdout.
fn print_help(w: &mut dyn Write) -> Result<(), Failure> {
    outln!(w, "xuastc-dec {CLI_VERSION} - Rust decoder for XUASTC LDR .ktx2 files (Basis Universal)");
    // build.bat / build.sh set XUASTC_DEC_BUILD_DATE (UTC); a plain `cargo build` doesn't, and then no date is shown.
    if let Some(date) = option_env!("XUASTC_DEC_BUILD_DATE") {
        outln!(w, "Built {date} (UTC)");
    }
    outln!(w);
    outln!(w, "Usage:");
    outln!(w, "  xuastc-dec info FILE.ktx2");
    outln!(w, "  xuastc-dec validate FILE.ktx2 [--threads N] [--quiet]");
    outln!(
        w,
        "  xuastc-dec unpack FILE.ktx2 [--out-dir DIR] [--prefix] [--deblock default|on|off] [--threads N] [--quiet]"
    );
    outln!(w, "                    [--no-astc] [--no-dds] [--dds-mip-chain] [--high-quality]");
    outln!(w, "  xuastc-dec --help | --version");
    outln!(w);
    outln!(w, "Commands:");
    outln!(w, "  info      print the container, DFD / key-value essentials and every image's XUASTC stream facts");
    outln!(w, "  validate  decode every image to ASTC blocks and RGBA8; exit 0 iff all decode");
    outln!(w, "  unpack    write DIR/L<level>_Y<layer>_F<face>.astc (native ASTC blocks), .png (RGBA8) and .dds (BC7)");
    outln!(w, "            per image, listing every file written (\"decode\" is accepted as an alias). Every image is");
    outln!(w, "            decoded in memory first: a decode error writes no file at all; each file is written");
    outln!(w, "            atomically (a temporary file renamed onto its name), never left partial");
    outln!(w);
    outln!(w, "Options:");
    outln!(w, "  --out-dir DIR      output directory for unpack (created if missing; default: the current directory)");
    outln!(
        w,
        "  --prefix           unpack: start each output name with the input file's name (FILE_L0_Y0_F0.png, ...)"
    );
    outln!(w, "  --deblock MODE     RGBA8 / BC7 deblocking: default (the file's DeblockFilterID), on, off");
    outln!(w, "  --no-astc          unpack: don't write the .astc files");
    outln!(w, "  --no-dds           unpack: don't write the BC7 .dds files");
    outln!(
        w,
        "  --dds-mip-chain    unpack: one BC7 .dds per layer / face with all mip levels (Y<layer>_F<face>_mips.dds,"
    );
    outln!(w, "                     plus Y<layer>_cube.dds / array.dds), instead of one .dds per level");
    outln!(w, "  --high-quality     unpack: BC7 encoder's higher quality (slower) mode");
    outln!(w, "  --threads N        1 = serial, N > 1 = threaded, 0 = all CPUs (default); same output either way");
    outln!(w, "  -q, --quiet        validate / unpack: no informational output (warnings and errors are still shown)");
    outln!(w, "  -h, --help         print this help");
    outln!(w, "  -V, --version      print the tool and library versions");
    outln!(w);
    outln!(w, "Exit codes: 0 success, 1 file rejected / decode failed, 2 usage or I/O error.");
    Ok(())
}

/// Prints the tool and library versions to stdout.
fn print_version(w: &mut dyn Write) -> Result<(), Failure> {
    outln!(w, "xuastc-dec {CLI_VERSION} (library xuastc_dec {})", xuastc_dec::VERSION);
    Ok(())
}

/// A command-line mistake ([`FailKind::Usage`]).
fn usage(msg: impl Into<String>) -> Failure {
    Failure { kind: FailKind::Usage, msg: msg.into() }
}

/// A file system / I/O problem ([`FailKind::Io`]).
fn io_error(msg: impl Into<String>) -> Failure {
    Failure { kind: FailKind::Io, msg: msg.into() }
}

/// The file was rejected or an image failed to decode ([`FailKind::Rejected`]).
fn fail(msg: impl Into<String>) -> Failure {
    Failure { kind: FailKind::Rejected, msg: msg.into() }
}

/// Parsed command line options (independent switches, hence the bools).
#[allow(clippy::struct_excessive_bools)]
struct Opts {
    input: PathBuf,
    out_dir: Option<PathBuf>,
    deblocking: Deblocking,
    threads: u32,
    /// unpack: start output file names with the input file's stem.
    prefix: bool,
    /// --quiet / -q (validate, unpack): suppress informational output; warnings and errors are still printed.
    quiet: bool,
    /// unpack --no-astc: skip the .astc files.
    no_astc: bool,
    /// unpack --no-dds: skip the BC7 .dds files.
    no_dds: bool,
    /// unpack --high-quality: the BC7 encoder's higher quality mode (C++ cDecodeFlagsHighQuality).
    high_quality: bool,
    /// unpack --dds-mip-chain: one BC7 .dds with every mip level per layer / face (plus cubemap / array files) instead of
    /// one .dds per level.
    dds_mip_chain: bool,
}

/// The UTF-8 text of an option value (values other than paths must be UTF-8).
fn utf8<'v>(v: &'v OsStr, name: &str) -> Result<&'v str, Failure> {
    v.to_str().ok_or_else(|| usage(format!("{name}: value is not valid UTF-8")))
}

fn parse_opts(args: &[OsString], allow_threads: bool, allow_decode_opts: bool) -> Result<Opts, Failure> {
    let mut input = None;
    let mut o = Opts {
        input: PathBuf::new(),
        out_dir: None,
        deblocking: Deblocking::FileDefault,
        threads: 0,
        prefix: false,
        quiet: false,
        no_astc: false,
        no_dds: false,
        high_quality: false,
        dds_mip_chain: false,
    };
    let mut it = args.iter();
    while let Some(a) = it.next() {
        let mut val = |name: &str| it.next().cloned().ok_or_else(|| usage(format!("{name} needs a value")));
        match a.to_str() {
            Some("--threads") if allow_threads => {
                let v = val("--threads")?;
                let v = utf8(&v, "--threads")?;
                o.threads = v.parse().map_err(|_| usage(format!("--threads: not a number: {v}")))?;
            }
            Some("--out-dir") if allow_decode_opts => o.out_dir = Some(PathBuf::from(val("--out-dir")?)),
            Some("--prefix") if allow_decode_opts => o.prefix = true,
            Some("--no-astc") if allow_decode_opts => o.no_astc = true,
            Some("--no-dds") if allow_decode_opts => o.no_dds = true,
            Some("--high-quality") if allow_decode_opts => o.high_quality = true,
            Some("--dds-mip-chain") if allow_decode_opts => o.dds_mip_chain = true,
            Some("--quiet" | "-q") if allow_threads => o.quiet = true,
            Some("--deblock") if allow_decode_opts => {
                let v = val("--deblock")?;
                o.deblocking = match utf8(&v, "--deblock")? {
                    "default" => Deblocking::FileDefault,
                    "on" => Deblocking::ForceOn,
                    "off" => Deblocking::ForceOff,
                    v => return Err(usage(format!("--deblock: expected default, on or off, got {v}"))),
                };
            }
            Some(s) if s.starts_with('-') => return Err(usage(format!("unknown option {s}"))),
            _ => {
                if input.is_some() {
                    return Err(usage(format!("unexpected argument {}", a.to_string_lossy())));
                }
                input = Some(PathBuf::from(a));
            }
        }
    }
    o.input = input.ok_or_else(|| usage("missing input .ktx2 file"))?;
    Ok(o)
}

fn read_input(p: &Path) -> Result<Vec<u8>, Failure> {
    if p.is_dir() {
        return Err(io_error(format!("{} is a directory, not a .ktx2 file", p.display())));
    }
    std::fs::read(p).map_err(|e| match e.kind() {
        std::io::ErrorKind::NotFound => io_error(format!("{}: file not found", p.display())),
        _ => io_error(format!("cannot read {}: {e}", p.display())),
    })
}

/// The name of a KTX2 DFD colour model that basisu writes (`basisu_transcoder.h`, `KTX2_KDF_DF_MODEL_*`), for messages.
fn dfd_model_name(model: u8) -> Option<&'static str> {
    match model {
        162 => Some("ASTC"),
        163 => Some("ETC1S"),
        166 => Some("UASTC LDR 4x4"),
        167 => Some("UASTC HDR 4x4"),
        168 => Some("UASTC HDR 6x6 intermediate"),
        170 => Some("XUBC7"),
        _ => None,
    }
}

/// `FILE: <reason>` for a file the decoder rejected, naming the actual format when it is another KTX2 format.
fn rejected(input: &Path, e: &DecodeError) -> Failure {
    let msg = match e {
        DecodeError::Ktx2(Ktx2Error::NotXuastcLdr { color_model }) => match dfd_model_name(*color_model) {
            Some(name) => format!(
                "{}: this .ktx2 file is {name}, not XUASTC LDR; use basisu_unpack (or basisu -unpack) for it",
                input.display()
            ),
            None => format!(
                "{}: not an XUASTC LDR .ktx2 file (DFD colour model {color_model}); use basisu_unpack for other formats",
                input.display()
            ),
        },
        // Another KTX2 layout this decoder does not read (a vkFormat, a supercompression scheme, not 2D).
        e if e.kind() == ErrorKind::Unsupported => {
            format!("{}: {e}; use basisu_unpack for formats other than XUASTC LDR", input.display())
        }
        _ => format!("{}: {e}", input.display()),
    };
    fail(msg)
}

fn yes_no(b: bool) -> &'static str {
    if b { "yes" } else { "no" }
}

/// Key/value value as printable text (trailing NULs dropped) or `hex:...`, like the harness's `info.json`.
fn kv_text(v: &[u8]) -> String {
    let mut end = v.len();
    while end > 0 && v.get(end - 1) == Some(&0) {
        end -= 1;
    }
    let v = v.get(..end).unwrap_or(&[]);
    if v.iter().all(|&c| (0x20..=0x7E).contains(&c)) {
        v.iter().map(|&c| char::from(c)).collect()
    } else {
        let mut s = String::from("hex:");
        for c in v {
            let _ = write!(s, "{c:02x}");
        }
        s
    }
}

#[allow(clippy::many_single_char_names)] // (l, y, f) image indices, as in the library
fn cmd_info(o: &Opts, w: &mut dyn Write) -> Result<(), Failure> {
    let data = read_input(&o.input)?;
    let dec = Decoder::new(&data).map_err(|e| rejected(&o.input, &e))?;
    let k: &Ktx2<'_> = dec.ktx2();
    let h = k.header();
    outln!(w, "File: {} ({} bytes)", o.input.display(), data.len());
    outln!(w, "Format: XUASTC LDR {}x{}", k.block_width(), k.block_height());
    outln!(
        w,
        "Dimensions: {} x {}, levels {}, layers {}, faces {}",
        k.width(),
        k.height(),
        k.levels(),
        k.layers(),
        k.faces()
    );
    outln!(
        w,
        "vkFormat: {}, typeSize: {}, supercompressionScheme: {}",
        h.vk_format,
        h.type_size,
        h.supercompression_scheme
    );
    outln!(w, "Image table: {:?}, {} images", k.image_table_kind(), k.image_count());
    outln!(
        w,
        "DFD: color model {}, primaries {} ({}), transfer {} ({}), flags {}, samples {}, channel0 {} ({})",
        k.dfd_color_model(),
        k.dfd_color_primaries(),
        color_primaries_name(k.dfd_color_primaries()),
        k.dfd_transfer_func(),
        if k.is_srgb() { "sRGB" } else { "linear" },
        k.dfd_flags(),
        k.dfd_total_samples(),
        k.dfd_channel_id0(),
        channel_id_name(k.dfd_channel_id0()),
    );
    outln!(w, "Has alpha (DFD): {}, video: {}", yes_no(k.has_alpha()), yes_no(k.is_video()));
    if let Some(a) = k.anim_data() {
        outln!(w, "KTXanimData: duration {}, timescale {}, loop count {}", a.duration, a.timescale, a.loop_count);
    }
    outln!(
        w,
        "DeblockFilterID index: {} (RGBA8 default: {})",
        k.deblocking_filter_index(),
        if dec.will_deblock(Deblocking::FileDefault) { "deblocked" } else { "not deblocked" }
    );
    outln!(w, "Key/value pairs: {}", k.key_values().len());
    for kv in k.key_values() {
        outln!(w, "  {}: {}", kv_text(kv.key), kv_text(kv.value));
    }
    for warn in k.warnings() {
        outln!(w, "Warning: {warn}");
    }
    let mut bad = 0u32;
    for (l, y, f) in dec.image_ids() {
        let img = k.image(l, y, f).map_err(|e| fail(e.to_string()))?;
        out!(
            w,
            "Image L{l} Y{y} F{f}: {}x{}, {}x{} blocks, offset {}, {} bytes",
            img.width,
            img.height,
            img.blocks_x,
            img.blocks_y,
            img.file_offset,
            img.data.len()
        );
        match dec.inspect(l, y, f) {
            Ok(i) => {
                let hd = &i.header;
                outln!(
                    w,
                    ", syntax {}, stripes {}, primed {}, {} decode profile, alpha {}, DCT {}",
                    i.syntax,
                    i.num_stripes,
                    yes_no(i.primed_models()),
                    if hd.srgb_decode_profile { "sRGB" } else { "linear" },
                    yes_no(hd.has_alpha),
                    if hd.use_dct { format!("q {}", hd.dct_q) } else { "off".to_owned() }
                );
                if let Ok(ws) = k.check_stream_header(img.index, hd.srgb_decode_profile, hd.has_alpha) {
                    for warn in ws {
                        outln!(w, "  Warning: {warn}");
                    }
                }
            }
            Err(e) => {
                bad += 1;
                outln!(w, ", INVALID: {e}");
            }
        }
    }
    if bad > 0 {
        return Err(fail(format!("{bad} image(s) have invalid XUASTC streams")));
    }
    Ok(())
}

fn params(o: &Opts) -> DecodeParams {
    DecodeParams::new().with_deblocking(o.deblocking).with_threads(o.threads).with_bc7_high_quality(o.high_quality)
}

/// The container's warnings: always printed (stdout, repository rule), also under --quiet.
fn print_warnings(o: &Opts, dec: &Decoder, w: &mut dyn Write) -> Result<(), Failure> {
    for warn in dec.ktx2().warnings() {
        outln!(w, "{}: Warning: {warn}", o.input.display());
    }
    Ok(())
}

/// Options that have no effect with the others given: always printed (stdout, repository rule), also under --quiet.
fn print_option_warnings(o: &Opts, w: &mut dyn Write) -> Result<(), Failure> {
    if o.no_dds {
        for (set, name) in [(o.dds_mip_chain, "--dds-mip-chain"), (o.high_quality, "--high-quality")] {
            if set {
                outln!(w, "Warning: {name} has no effect with --no-dds");
            }
        }
    }
    Ok(())
}

fn cmd_validate(o: &Opts, w: &mut dyn Write) -> Result<(), Failure> {
    let data = read_input(&o.input)?;
    let dec = Decoder::new(&data).map_err(|e| rejected(&o.input, &e))?;
    print_warnings(o, &dec, w)?;
    let p = params(o);
    let mut n = 0u32;
    for (l, y, f) in dec.image_ids() {
        dec.decode_astc(l, y, f, &p).map_err(|e| fail(format!("{}: {e}", o.input.display())))?;
        dec.decode_rgba8(l, y, f, &p).map_err(|e| fail(format!("{}: {e}", o.input.display())))?;
        n += 1;
    }
    if !o.quiet {
        outln!(w, "{}: OK ({n} image{})", o.input.display(), if n == 1 { "" } else { "s" });
    }
    Ok(())
}

/// The path of output `name.ext` in `out`, with the `--prefix` stem.
/// Built on `OsStr`, so a stem that is not valid Unicode (Unix bytes, Windows unpaired surrogates) is kept exactly.
fn out_path(out: &Path, stem: Option<&OsStr>, name: &str, ext: &str) -> PathBuf {
    let mut file = OsString::new();
    if let Some(s) = stem {
        file.push(s);
        file.push("_");
    }
    file.push(format!("{name}.{ext}"));
    out.join(file)
}

/// A written file's name as listed: without --out-dir the bare file name (not `.\L0_Y0_F0.png`).
fn shown(o: &Opts, p: &Path) -> String {
    if o.out_dir.is_some() {
        p.display().to_string()
    } else {
        p.file_name().map_or_else(|| p.display().to_string(), |s| s.to_string_lossy().into_owned())
    }
}

/// One output file of `unpack`, complete in memory; written only after every image decoded.
struct Pending {
    path: PathBuf,
    bytes: Vec<u8>,
    /// The listing's description, e.g. `64x64 RGBA8`.
    what: String,
}

/// A BC7 `.dds` output; `data` is `None` if the images were inconsistent (never for a decoded KTX2 file).
fn dds_pending(
    o: &Opts,
    path: PathBuf,
    data: Result<Vec<u8>, tex_files::WriteError>,
    what: String,
) -> Result<Pending, Failure> {
    let bytes = data.map_err(|e| fail(format!("{}: {}: {e}", o.input.display(), path.display())))?;
    Ok(Pending { path, bytes, what })
}

/// Appends one output to `files`, fallibly: a hostile file whose images share one slice can declare about 393K images
/// per level, so this list can be refused by the allocator (review 2026-11-24); that is a clean error, not an abort.
fn push_file(o: &Opts, files: &mut Vec<Pending>, p: Pending) -> Result<(), Failure> {
    files.try_reserve(1).map_err(|_| fail(format!("{}: out of memory", o.input.display())))?;
    files.push(p);
    Ok(())
}

/// Writes every pending file atomically (`outfile`), in order, listing each one. A write error after earlier files
/// were written says which ones (each of them is complete); they are not removed.
fn write_all(o: &Opts, files: Vec<Pending>, w: &mut dyn Write) -> Result<(), Failure> {
    let mut written: Vec<String> = Vec::new();
    // Reserved before anything is written, so running out of memory here writes no file.
    written
        .try_reserve_exact(files.len())
        .map_err(|_| fail(format!("{}: out of memory; no files were written", o.input.display())))?;
    for f in files {
        if let Err(e) = outfile::write_atomic(&f.path, &f.bytes) {
            let done = if written.is_empty() {
                "no files were written".to_owned()
            } else {
                format!("{} complete file(s) were written before it: {}", written.len(), written.join(", "))
            };
            return Err(io_error(format!("cannot write {}: {e}; {done}", f.path.display())));
        }
        // Every file written, so the user can see exactly what was produced (stdout, per the repository's output rules).
        if !o.quiet {
            outln!(w, "  wrote {}  ({})", shown(o, &f.path), f.what);
        }
        written.push(shown(o, &f.path));
    }
    Ok(())
}

#[allow(clippy::many_single_char_names, clippy::too_many_lines)] // (l, y, f) image indices, as in the library
fn cmd_decode(o: &Opts, w: &mut dyn Write) -> Result<(), Failure> {
    // No --out-dir: write into the current directory (like basisu -unpack).
    let cwd = PathBuf::from(".");
    let out = o.out_dir.as_ref().unwrap_or(&cwd);
    let data = read_input(&o.input)?;
    let dec = Decoder::new(&data).map_err(|e| rejected(&o.input, &e))?;
    let p = params(o);
    let dec_err = |e: DecodeError| fail(format!("{}: {e}", o.input.display()));
    // --prefix: "<input stem>_L<l>_Y<y>_F<f>", so several inputs can share one output directory.
    let stem = o.prefix.then(|| o.input.file_stem().map_or_else(|| OsString::from("out"), OsStr::to_os_string));
    print_warnings(o, &dec, w)?;
    print_option_warnings(o, w)?;
    let mut n = 0u32;
    if !o.quiet {
        outln!(w, "{}: unpacking to {}", o.input.display(), out.display());
    }
    let k = dec.ktx2();
    let (levels, layers, faces) = (k.levels(), k.layers().max(1), k.faces());
    // DXGI BC7 sRGB iff the DFD transfer function is sRGB (basisu -unpack's actual_ktx2_srgb_transfer_func).
    let srgb = k.is_srgb();
    // Every output file, complete in memory first: nothing is written unless every image decodes (no partial output).
    let mut files: Vec<Pending> = Vec::new();
    let oom = || fail(format!("{}: out of memory", o.input.display()));
    let mip_chain = !o.no_dds && o.dds_mip_chain;
    // BC7 blocks per (layer, face): its levels top to bottom (width, height, blocks), for the mip-chain / cube / array files.
    // Only --dds-mip-chain uses it; allocated fallibly (a 65535-layer cubemap needs about 9.4 MB here).
    let mut bc7: Vec<Vec<(u32, u32, Vec<u8>)>> = Vec::new();
    if mip_chain {
        let slots = (layers * faces) as usize;
        bc7.try_reserve_exact(slots).map_err(|_| oom())?;
        bc7.resize_with(slots, Vec::new);
    }
    for (l, y, f) in dec.image_ids() {
        let name = format!("L{l}_Y{y}_F{f}");
        if !o.no_astc {
            let a = dec.decode_astc(l, y, f, &p).map_err(dec_err)?;
            let what = format!("{}x{}, ASTC {}x{} blocks", a.width, a.height, a.block_width, a.block_height);
            let bytes = a.try_to_astc_file().map_err(dec_err)?;
            push_file(o, &mut files, Pending { path: out_path(out, stem.as_deref(), &name, "astc"), bytes, what })?;
        }
        let r = dec.decode_rgba8(l, y, f, &p).map_err(dec_err)?;
        let png_path = out_path(out, stem.as_deref(), &name, "png");
        let bytes = encode_png(r.width, r.height, PngColor::Rgba8, &r.pixels)
            .map_err(|e| fail(format!("{}: cannot encode {}: {e}", o.input.display(), png_path.display())))?;
        push_file(o, &mut files, Pending { path: png_path, bytes, what: format!("{}x{} RGBA8", r.width, r.height) })?;
        drop(r);
        if !o.no_dds {
            let b = dec.decode_bc7(l, y, f, &p).map_err(dec_err)?;
            if mip_chain {
                let slot = bc7
                    .get_mut((y * faces + f) as usize)
                    .ok_or_else(|| fail(format!("{}: image index out of range (L{l} Y{y} F{f})", o.input.display())))?;
                slot.try_reserve(1).map_err(|_| oom())?;
                slot.push((b.width, b.height, b.blocks));
            } else {
                let path = out_path(out, stem.as_deref(), &name, "dds");
                let what = format!("{}x{} BC7, {} blocks", b.width, b.height, b.blocks.len() / 16);
                let data = dds::dds_file(&[vec![(b.width, b.height, &b.blocks[..])]], false, srgb);
                push_file(o, &mut files, dds_pending(o, path, data, what)?)?;
            }
        }
        n += 1;
    }
    if mip_chain {
        let elem = |i: u32| -> dds::DdsElement<'_> {
            bc7.get(i as usize).map(|v| v.iter().map(|(w, h, b)| (*w, *h, &b[..])).collect()).unwrap_or_default()
        };
        let levels_s = format!("{levels} level{}", if levels == 1 { "" } else { "s" });
        // The whole mip chain of every layer / face (basisu -unpack's "_layer_NNNN" / "_face_F_layer_NNNN" .dds files).
        for y in 0..layers {
            for f in 0..faces {
                let path = out_path(out, stem.as_deref(), &format!("Y{y}_F{f}_mips"), "dds");
                let data = dds::dds_file(&[elem(y * faces + f)], false, srgb);
                push_file(o, &mut files, dds_pending(o, path, data, format!("BC7, {levels_s}"))?)?;
            }
        }
        let cube = faces == 6;
        // Each cubemap layer (basisu -unpack's "_transcoded_cubemap_<fmt>_layer_N.dds").
        if cube {
            for y in 0..layers {
                let mut e = Vec::new();
                e.try_reserve_exact(6).map_err(|_| oom())?;
                e.extend((0..6).map(|f| elem(y * 6 + f)));
                let path = out_path(out, stem.as_deref(), &format!("Y{y}_cube"), "dds");
                push_file(
                    o,
                    &mut files,
                    dds_pending(o, path, dds::dds_file(&e, true, srgb), format!("BC7 cubemap, {levels_s}"))?,
                )?;
            }
        }
        // A texture array (basisu -unpack's "_transcoded_array_<fmt>.dds"): every layer (x 6 faces for cubemap arrays).
        if layers > 1 {
            let mut e = Vec::new();
            e.try_reserve_exact((layers * faces) as usize).map_err(|_| oom())?;
            e.extend((0..layers * faces).map(elem));
            let path = out_path(out, stem.as_deref(), "array", "dds");
            let what = format!("BC7 {}array, {layers} layers, {levels_s}", if cube { "cubemap " } else { "" });
            push_file(o, &mut files, dds_pending(o, path, dds::dds_file(&e, cube, srgb), what)?)?;
        }
    }
    drop(bc7);
    // Everything decoded: only now create the output directory and write the files.
    std::fs::create_dir_all(out).map_err(|e| {
        io_error(format!("cannot create output directory {}: {e}; no files were written", out.display()))
    })?;
    let count = files.len();
    write_all(o, files, w)?;
    if !o.quiet {
        outln!(
            w,
            "{}: wrote {n} image{} ({count} files) to {}",
            o.input.display(),
            if n == 1 { "" } else { "s" },
            out.display()
        );
    }
    Ok(())
}

fn run(args: &[OsString], w: &mut dyn Write) -> Result<(), Failure> {
    let Some((c, rest)) = args.split_first() else {
        print_help(w)?;
        return Ok(());
    };
    match c.to_str() {
        Some("-h" | "--help") if rest.is_empty() => {
            print_help(w)?;
            Ok(())
        }
        Some("-V" | "--version") if rest.is_empty() => {
            print_version(w)?;
            Ok(())
        }
        Some("info") => cmd_info(&parse_opts(rest, false, false)?, w),
        Some("validate") => cmd_validate(&parse_opts(rest, true, false)?, w),
        // "unpack" matches basisu's terminology (basisu -unpack, basisu_unpack); "decode" is kept as an alias.
        Some("unpack" | "decode") => cmd_decode(&parse_opts(rest, true, true)?, w),
        _ => {
            let all: Vec<String> = args.iter().map(|a| a.to_string_lossy().into_owned()).collect();
            Err(usage(format!("unrecognized arguments: {}", all.join(" "))))
        }
    }
}

fn main() -> ExitCode {
    // args_os: non-UTF-8 arguments (e.g. file names on Linux) are kept as they are.
    let args: Vec<OsString> = std::env::args_os().skip(1).collect();
    // All normal output goes through one locked, buffered stdout written with `writeln!`, so a closed pipe is an
    // error value (handled quietly), never the panic `println!` raises.
    let stdout = std::io::stdout();
    let mut w = std::io::BufWriter::new(stdout.lock());
    // Debug builds print "DEBUG build (assertions enabled)" first, for every command (also under --quiet),
    // flushed at once so it stays first even if a debug-build panic writes to stderr before the final flush.
    let r = tex_files::write_debug_build_banner(&mut w, cfg!(debug_assertions))
        .and_then(|()| w.flush())
        .map_err(|e| write_failure(&e))
        .and_then(|()| run(&args, &mut w))
        .and_then(|()| w.flush().map_err(|e| write_failure(&e)));
    match r {
        Ok(()) => ExitCode::SUCCESS,
        Err(f) if f.kind == FailKind::BrokenPipe => ExitCode::from(f.kind.exit_code()),
        Err(f) => {
            // Flush what was printed before the error (ignoring a broken pipe), then report on stderr.
            let _ = w.flush();
            // stderr through a locked writeln! with the error ignored: a closed stderr never panics (eprintln! would).
            let mut e = std::io::stderr().lock();
            let _ = writeln!(e, "xuastc-dec: error: {}", f.msg);
            if f.kind == FailKind::Usage {
                let _ = writeln!(e, "xuastc-dec: run 'xuastc-dec --help' for usage");
            }
            ExitCode::from(f.kind.exit_code())
        }
    }
}
