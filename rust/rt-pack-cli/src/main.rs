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

//! rt-pack: one image to one BC7 or ASTC LDR 4x4 texture file (.ktx2, .dds, .astc) with the real-time encoders
//! (`rt-encode`), using `basisu_pack`'s options.
//!
//! The flow follows `basisu_pack_tool.cpp` `pack()`: the same checks in the same order, the same messages (with
//! "rt-pack" where they name the tool), the same defaults, output naming and exit codes (0 success, 1 failure).
//! Output rules (repository policy): normal output and warnings go to stdout (warnings also under `-quiet`), errors go
//! to stderr with basisu's "ERROR: " prefix. "We write a valid file or we do not write a file": the image is loaded and
//! encoded in memory, then written to a temporary file next to the output and renamed (`tex_files::outfile`).
#![forbid(unsafe_code)]

/// `println!` that never panics: one locked `writeln!` to stdout, write errors ignored (a closed pipe, `| head`), like C's
/// printf in `basisu_pack`. Every line of normal output and every warning goes through it.
macro_rules! outln {
    ($($a:tt)*) => {{
        use std::io::Write as _;
        let _ = writeln!(std::io::stdout().lock(), $($a)*);
    }};
}

/// The stderr counterpart of [`outln!`], for errors.
macro_rules! errln {
    ($($a:tt)*) => {{
        use std::io::Write as _;
        let _ = writeln!(std::io::stderr().lock(), $($a)*);
    }};
}

mod help;
mod load;
mod options;
mod pixels;

use std::ffi::{OsStr, OsString};
use std::path::Path;
use std::process::ExitCode;

use options::{Container, Options, Parsed, SrgbHint};
use rt_encode::bc7f_flags;
use rt_encode::{Format, Params};
use tex_files::ktx2::Ktx2BlockFormat;

/// The tool version (the workspace version).
const VERSION: &str = env!("CARGO_PKG_VERSION");

/// Every `-format` name `basisu_pack` accepts (`g_dds_format_info` tokens and its aliases), for "not supported"
/// versus "invalid".
const PACK_FORMATS: &[&str] = &[
    "bc1",
    "bc2",
    "bc3",
    "bc4",
    "bc5",
    "bc7",
    "a8r8g8b8",
    "a8b8g8r8",
    "r8",
    "r8g8",
    "r5g6b5",
    "a1r5g5b5",
    "a4r4g4b4",
    "bc6h",
    "astc_4x4",
    "astc_5x4",
    "astc_5x5",
    "astc_6x5",
    "astc_6x6",
    "astc_8x5",
    "astc_8x6",
    "astc_8x8",
    "astc_10x5",
    "astc_10x6",
    "astc_10x8",
    "astc_10x10",
    "astc_12x10",
    "astc_12x12",
    "etc1",
    "etc2_rgb",
    "etc2_rgba",
    "eac_r11",
    "eac_rg11",
    "astc_hdr_4x4",
    "astc_hdr_6x6",
    "rgba16f",
    "rgb16f",
    "rgba32f",
    "rgb32f",
    "rgb9e5",
    "pvrtc1_rgb",
    "pvrtc1_rgba",
    "rgba8",
    "bgra8",
    "rg8",
];

/// `basisu_pack`'s format token for messages (`get_dds_output_format_string()`).
fn format_name(f: Format) -> &'static str {
    match f {
        Format::AstcLdr4x4Rgba => "astc_4x4",
        _ => "bc7",
    }
}

/// Prints a warning (stdout, always: also under `-quiet`).
fn warn(msg: &str) {
    outln!("Warning: {msg}");
}

fn main() -> ExitCode {
    // Debug builds print "DEBUG build (assertions enabled)" first, for every command (also under -quiet); write errors
    // ignored, as outln!.
    let _ = tex_files::write_debug_build_banner(&mut std::io::stdout().lock(), cfg!(debug_assertions));
    outln!("rt-pack v{VERSION} (Basis Universal real-time BC7 / ASTC LDR 4x4 encoders, Rust)");
    outln!("Copyright (C) 2019-2026 Binomial LLC, All rights reserved");
    let args: Vec<OsString> = std::env::args_os().skip(1).collect();
    if args.is_empty() {
        print_usage();
        return ExitCode::FAILURE;
    }
    let o = match options::parse(&args) {
        Ok(Parsed::Run(o)) => o,
        Ok(Parsed::Help) => {
            print_usage();
            return ExitCode::SUCCESS;
        }
        Ok(Parsed::Version) => return ExitCode::SUCCESS,
        Err(e) => {
            errln!("ERROR: {e}");
            return ExitCode::FAILURE;
        }
    };
    match pack(&o) {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            errln!("ERROR: {e}");
            ExitCode::FAILURE
        }
    }
}

fn print_usage() {
    outln!("{}", help::USAGE);
    outln!("{}", help::HELP.trim_end_matches('\n'));
}

/// The `-format` token to a format (`pack()`'s format block).
fn resolve_format(o: &Options) -> Result<Format, String> {
    let Some(tok) = o.format_token.as_deref() else {
        warn("no -format specified; defaulting to BC7");
        return Ok(Format::Bc7Rgba);
    };
    if tok.eq_ignore_ascii_case("bc7") {
        Ok(Format::Bc7Rgba)
    } else if tok.eq_ignore_ascii_case("astc_4x4") {
        Ok(Format::AstcLdr4x4Rgba)
    } else if PACK_FORMATS.iter().any(|f| f.eq_ignore_ascii_case(tok)) {
        Err(format!("-format {tok}: not supported by rt-pack (supported: BC7 ASTC_4x4)"))
    } else {
        Err(format!("Invalid -format \"{tok}\". Valid: BC7 ASTC_4x4"))
    }
}

/// The container: `-container`, else the `-output_file` extension, else KTX2, with `basisu_pack`'s warnings.
fn resolve_container(o: &Options) -> Container {
    let out_ext = o.output_file.as_ref().map(|f| load::basisu_extension(&f.to_string_lossy()).to_owned());
    match (o.container, out_ext) {
        (None, None) => Container::Ktx2,
        (None, Some(ext)) => {
            if ext.is_empty() {
                warn(&format!(
                    "-output_file \"{}\" has no extension; writing KTX2 data (use -container to pick another)",
                    o.output_file.as_deref().unwrap_or_default().to_string_lossy()
                ));
                Container::Ktx2
            } else if let Some(c) = Container::parse(&ext) {
                c
            } else {
                warn(&format!(
                    "-output_file extension \".{ext}\" isn't a texture container (.ktx2 .ktx .dds .astc); writing KTX2 data (use -container to pick another)"
                ));
                Container::Ktx2
            }
        }
        (Some(c), ext) => {
            let other = ext.as_deref().filter(|e| !e.is_empty()).and_then(Container::parse);
            if other.is_some_and(|e| e != c) {
                warn(&format!(
                    "-output_file extension \".{}\" doesn't match -container {1}; writing {1} data anyway",
                    ext.as_deref().unwrap_or_default(),
                    c.name()
                ));
            }
            c
        }
    }
}

/// The output file name: `-output_file`, else `<input base>.<container ext>` in `-output_path` or the current
/// directory (`pack()`'s output file block, `string_combine_path()`).
fn output_name(o: &Options, input: &OsStr, container: Container) -> Result<OsString, String> {
    if let Some(f) = &o.output_file {
        if let Some(p) = &o.output_path {
            warn(&format!(
                "-output_path \"{}\" is ignored because -output_file is given; writing \"{}\" (put the directory in the -output_file path instead)",
                p.to_string_lossy(),
                f.to_string_lossy()
            ));
        }
        if container == Container::Astc && !load::basisu_extension(&f.to_string_lossy()).eq_ignore_ascii_case("astc") {
            return Err("-output_file for the .astc container must end in .astc".to_owned());
        }
        return Ok(f.clone());
    }
    // string_get_filename() + string_remove_extension(): the file name, cut at its last '.'.
    // Built on OsStr, so a name that is not valid Unicode is kept exactly (no U+FFFD).
    let mut file = before_last_dot(Path::new(input).file_name().unwrap_or_default());
    file.push(".");
    file.push(container.name());
    let Some(dir) = &o.output_path else {
        return Ok(file);
    };
    match std::fs::metadata(dir) {
        Ok(m) if m.is_dir() => {}
        Ok(_) => return Err(format!("-output_path \"{}\" isn't an existing directory", dir.to_string_lossy())),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => {
            return Err(format!("-output_path \"{}\" isn't an existing directory", dir.to_string_lossy()));
        }
        Err(e) => return Err(format!("-output_path \"{}\": {e}", dir.to_string_lossy())),
    }
    let mut out = dir.clone();
    let d = dir.to_string_lossy();
    let is_sep = |c: char| c == '/' || (cfg!(windows) && c == '\\');
    if !d.is_empty() && !d.ends_with(is_sep) {
        out.push(std::path::MAIN_SEPARATOR_STR);
    }
    out.push(file);
    Ok(out)
}

/// basisu's `string_remove_extension()` on a file name: everything before its last '.' (all of it if there is none;
/// "" for ".png"), on the raw `OsStr` so non-UTF-8 (Unix) and unpaired-surrogate (Windows) names survive unchanged.
fn before_last_dot(name: &OsStr) -> OsString {
    if let Some(n) = name.to_str() {
        return OsString::from(n.rfind('.').map_or(n, |d| n.get(..d).unwrap_or("")));
    }
    #[cfg(unix)]
    {
        use std::os::unix::ffi::OsStrExt;
        let b = name.as_bytes();
        let cut = b.iter().rposition(|&c| c == b'.').map_or(b, |d| b.get(..d).unwrap_or(&[]));
        OsStr::from_bytes(cut).to_os_string()
    }
    #[cfg(windows)]
    {
        use std::os::windows::ffi::{OsStrExt, OsStringExt};
        let w: Vec<u16> = name.encode_wide().collect();
        let cut = w.iter().rposition(|&c| c == u16::from(b'.')).map_or(&w[..], |d| w.get(..d).unwrap_or(&[]));
        OsString::from_wide(cut)
    }
    #[cfg(not(any(unix, windows)))]
    {
        let n = name.to_string_lossy();
        OsString::from(n.rfind('.').map_or(&*n, |d| n.get(..d).unwrap_or("")))
    }
}

/// The bc7f flags for BC7 (`build_dds()`'s bc7 context: the level, else the explicit flags; exact opaque alpha is
/// `ORed` in by rt-encode from `Params::bc7_exact_opaque_alpha`, as in the C++).
fn bc7_flags(o: &Options) -> u32 {
    o.bc7f_flags.unwrap_or(match o.bc7f_level {
        0 => bc7f_flags::C_PACK_BC7_FLAG_DEFAULT,
        2 => bc7f_flags::C_PACK_BC7_FLAG_DEFAULT_NON_ANALYTICAL,
        _ => bc7f_flags::C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL,
    })
}

/// The thread count (`basisu_pack`: all hardware threads, capped by `-max_threads`; 1 without multithreading).
fn threads(o: &Options) -> usize {
    if !o.multithreading {
        return 1;
    }
    let hw = std::thread::available_parallelism().map_or(1, std::num::NonZero::get);
    hw.min(o.max_threads as usize).max(1)
}

/// `-debug`: the settings used and which option set each one.
fn dump_settings(o: &Options, fmt: Format, container: Container, output: &OsStr, srgb: bool, nthreads: usize) {
    let swz: String =
        o.swizzle.iter().map(|&s| char::from(b"rgba".get(usize::from(s & 3)).copied().unwrap_or(b'?'))).collect();
    outln!("rt-pack: resolved parameters [source]");
    outln!(
        " Input: \"{}\" [{}]",
        o.inputs.first().map(|i| i.to_string_lossy()).unwrap_or_default(),
        o.source_of("inputs")
    );
    outln!(" Output:");
    let fmt_src = if o.format_token.is_some() { o.source_of("format") } else { "default, with warning" };
    outln!("  format: {} [{fmt_src}]", format_name(fmt));
    outln!("  container: {} [{}]", container.name(), o.source_of("container"));
    outln!("  output file: \"{}\" [{}]", output.to_string_lossy(), o.source_of("output_file"));
    outln!(
        "  output path: \"{}\" [{}]",
        o.output_path.as_deref().unwrap_or_default().to_string_lossy(),
        o.source_of("output_path")
    );
    let hint = match o.srgb_hint {
        SrgbHint::Srgb => "sRGB (-out_srgb)",
        SrgbHint::Linear => "UNORM/linear (-out_linear)",
        SrgbHint::FollowSource => "follow the source data setting",
    };
    let resolved = if container == Container::Astc {
        "none (.astc has no label)"
    } else if srgb {
        "sRGB"
    } else {
        "UNORM"
    };
    outln!("  header sRGB hint: {hint} [{}]; resolves to: {resolved}", o.source_of("srgb_hint"));
    outln!("  ktx2: uncompressed, no Zstandard [{}]", o.source_of("ktx2_zstd"));
    outln!(" Source prep:");
    outln!("  y_flip: {} [{}]", o.y_flip, o.source_of("y_flip"));
    outln!("  swizzle: {swz} [{}]", o.source_of("swizzle"));
    outln!(
        "  ensure_divisible_by_4_replicate: {} [{}]",
        o.ensure_divisible_by_4_replicate,
        o.source_of("ensure_divisible_by_4_replicate")
    );
    outln!(
        "  check_for_alpha: {} [{}], force_alpha: {} [{}]",
        !o.no_alpha,
        o.source_of("check_for_alpha"),
        o.force_alpha,
        o.source_of("force_alpha")
    );
    outln!("  source data sRGB: {} [{}]", o.srgb_source, o.source_of("srgb"));
    outln!(" Encoders:");
    let flags_src = o.bc7f_flags.map_or_else(|| "from the level".to_owned(), |f| format!("0x{f:X}"));
    outln!(
        "  bc7f level: {} [{}], bc7f flags: {flags_src} [{}] (used: 0x{:X}), exact opaque alpha: {} [{}]",
        o.bc7f_level,
        o.source_of("bc7f_level"),
        o.source_of("bc7f_flags"),
        bc7_flags(o),
        o.bc7_exact_opaque_alpha,
        o.source_of("bc7_exact_opaque_alpha")
    );
    outln!(
        "  astc encoder: {} [{}], astc_rt bc7f flags: 0x{:X} [{}] (0 = the encoder's default set)",
        if o.astc_rt { "real-time bc7f->ASTC 4x4 (-astc_rt)" } else { "not selected" },
        o.source_of("astc_rt"),
        o.astc_rt_bc7f_flags,
        o.source_of("astc_rt_bc7f_flags")
    );
    outln!(" Misc:");
    outln!(
        "  threads: {nthreads} (multithreading: {} [{}], max_threads: {} [{}])",
        o.multithreading,
        o.source_of("multithreading"),
        o.max_threads,
        o.source_of("max_threads")
    );
    outln!(
        "  status output: {} [{}], debug: {} [{}]",
        o.status_output,
        o.source_of("status_output"),
        o.debug,
        o.source_of("debug")
    );
}

/// True if `output` names the same existing file as `input` (`check_output_not_input()`; fails open).
///
/// On Unix the device and inode numbers are compared too, so a hard link to the input is caught. Windows: std has no
/// stable file ID, so a hard link to the input under another name is not detected there (a known limitation).
fn same_file(output: &OsStr, input: &OsStr) -> bool {
    if let (Ok(a), Ok(b)) = (std::fs::canonicalize(output), std::fs::canonicalize(input)) {
        if a == b {
            return true;
        }
    }
    #[cfg(unix)]
    {
        use std::os::unix::fs::MetadataExt;
        if let (Ok(a), Ok(b)) = (std::fs::metadata(output), std::fs::metadata(input)) {
            return a.dev() == b.dev() && a.ino() == b.ino();
        }
    }
    false
}

/// The message for an invalid flag set (`validate_dds_export_params()`).
const FLAGS_RULES: &str = "(unknown bits, 3-subset without 2-subset, or non-analytical without partially analytical)";

/// The whole run (`basisu_pack_tool.cpp` `pack()`).
fn pack(o: &Options) -> Result<(), String> {
    let input = match o.inputs.as_slice() {
        [] => return Err("No input image file(s) specified (use -file or list them on the command line)".to_owned()),
        [one] => one,
        many => {
            return Err(format!(
                "rt-pack takes exactly one input image ({} given): arrays, cubemaps and multiple inputs are not supported",
                many.len()
            ));
        }
    };

    // ---- Output format, then both flag sets, validated whatever the format (validate_dds_export_params()).
    let fmt = resolve_format(o)?;
    if o.bc7f_flags.is_some_and(|f| !bc7f_flags::is_valid(f)) {
        return Err(format!("invalid bc7f flags {FLAGS_RULES}"));
    }
    if !bc7f_flags::is_valid(o.astc_rt_bc7f_flags) {
        return Err(format!("invalid ASTC rt bc7f flags {FLAGS_RULES}"));
    }

    // ---- Container and format pairs.
    let container = resolve_container(o);
    if matches!(container, Container::Ktx | Container::Pvr) {
        return Err(format!(
            "The {} container is not supported by rt-pack; use -container ktx2, dds or astc",
            container.name()
        ));
    }
    let is_astc = fmt == Format::AstcLdr4x4Rgba;
    if o.astc_rt && !is_astc {
        return Err("-astc_rt (the real-time bc7f->ASTC encoder) only does -format ASTC_4x4".to_owned());
    }
    if is_astc && !o.astc_rt {
        return Err("rt-pack only has the real-time ASTC 4x4 encoder: add -astc_rt".to_owned());
    }
    if container == Container::Dds && is_astc {
        return Err(format!("Format {} can't be written to DDS; use -container ktx2 or astc", format_name(fmt)));
    }
    if container == Container::Astc && !is_astc {
        return Err(format!(
            "The .astc container holds ASTC formats only (format {}); use -container dds or ktx2",
            format_name(fmt)
        ));
    }

    // ---- The header label, and basisu_pack's ASTC label warnings (always printed here, also under -quiet).
    let srgb = match o.srgb_hint {
        SrgbHint::FollowSource => o.srgb_source,
        SrgbHint::Srgb => true,
        SrgbHint::Linear => false,
    };
    if is_astc {
        if container == Container::Astc {
            if o.srgb_hint != SrgbHint::FollowSource {
                warn("-out_srgb/-out_linear have no effect on .astc files (the format has no sRGB field)");
            }
        } else if srgb {
            warn(
                "-astc_rt always encodes ASTC blocks for the linear ASTC decode profile; this sRGB file will be decoded with the sRGB profile (a slight difference)",
            );
        }
    }

    let nthreads = threads(o);

    // ---- Output file name, checked up front.
    let output = output_name(o, input, container)?;
    if same_file(&output, input) {
        return Err(format!(
            "Output file \"{}\" is the input file \"{}\": not overwriting an input (choose another output name)",
            output.to_string_lossy(),
            input.to_string_lossy()
        ));
    }

    if o.debug {
        dump_settings(o, fmt, container, &output, srgb, nthreads);
    }

    // ---- Load. The messages are basis_compressor's three lines (the loader's, "Failed reading source image",
    // "Failed loading/preparing source images (error code 2)"), each printed with "ERROR: ".
    let in_name = input.to_string_lossy();
    let load_failed = |first: String| {
        format!(
            "{first}\nERROR: Failed reading source image: {in_name}\nERROR: Failed loading/preparing source images (error code 2)"
        )
    };
    let Some(image_format) = load::format_for(input) else {
        return Err(load_failed(format!(
            "Failed loading image \"{in_name}\": unsupported file type (rt-pack reads .png .jpg .jpeg .jfif .tga .qoi .webp .bmp)"
        )));
    };
    // The file's size from its metadata (not its contents): at most load::MAX_ALLOC, like the decoder's allocations.
    if let Ok(m) = std::fs::metadata(input) {
        if m.len() > load::MAX_ALLOC {
            return Err(load_failed(format!(
                "Failed loading image \"{in_name}\" (the file is {} bytes, over rt-pack's {} byte input limit)",
                m.len(),
                load::MAX_ALLOC
            )));
        }
    }
    let bytes = std::fs::read(input).map_err(|_| {
        // basisu: load_png() names itself; the Wuffs file loader of the other formats doesn't.
        let who = if image_format == load::InputFormat::Png { "load_png: " } else { "" };
        load_failed(format!("{who}Failed reading file \"{in_name}\"!"))
    })?;
    let mut raster = load::decode(&bytes, image_format)
        .map_err(|m| load_failed(format!("Failed loading image \"{in_name}\" ({m})")))?;
    drop(bytes);

    // ---- Prep (basis_compressor::read_source_images(): swizzle, alpha, y flip; all per pixel or per row, so the
    // order doesn't change the result). -ensure_divisible_by_4_replicate's padding is the encoder's clamped edge fetch.
    if o.y_flip {
        raster.flip_y();
    }
    let mut params = Params::default()
        .with_threads(nthreads)
        .with_bc7f_flags(bc7_flags(o))
        .with_bc7_exact_opaque_alpha(o.bc7_exact_opaque_alpha)
        .with_astc_bc7f_flags(o.astc_rt_bc7f_flags);
    // -no_alpha: alpha is kept with -force_alpha or a swizzle that writes alpha from
    // another channel, else it is 255 after the swizzle; then the tool applies the swizzle itself (as basisu_pack
    // packs the prepared RGBA image).
    let no_alpha = o.no_alpha && !o.force_alpha && o.swizzle[3] == 3;
    if no_alpha {
        // In place: the raster becomes RGBA (one buffer), the swizzle is already applied.
        raster.make_rgba_swizzled_opaque(o.swizzle).map_err(|e| format!("Failed preparing the image: {e}"))?;
    } else {
        params = params.with_swizzle(o.swizzle);
    }
    // basis_compressor's m_any_source_image_has_alpha (the order of its tests; only .ktx2 ASTC files record it).
    let has_alpha = o.force_alpha || o.swizzle[3] != 3 || (!o.no_alpha && raster.has_alpha());
    let (src, num_comps) = (raster.data.as_slice(), raster.num_comps);

    // ---- Encode in memory.
    let (w, h) = (raster.width, raster.height);
    let size = rt_encode::output_size_in_bytes(fmt, w, h, 0).map_err(|e| format!("encode failed: {e}"))?;
    let mut blocks = vec![0u8; size];
    rt_encode::encode_image(src, w, h, num_comps, 0, &mut blocks, fmt, &params, 0)
        .map_err(|e| format!("encode failed: {e}"))?;
    let (tw, th) = if o.ensure_divisible_by_4_replicate { rt_encode::padded_dimensions(w, h) } else { (w, h) };

    // ---- Container bytes.
    let file = match container {
        Container::Dds => tex_files::dds::pack_dds_file(tw, th, srgb, &blocks).map_err(|e| e.to_string()),
        Container::Astc => {
            tex_files::astc_file::AstcFile::new(4, 4, tw, th, blocks).map(|a| a.to_bytes()).map_err(|e| e.to_string())
        }
        _ => {
            let kf = if is_astc { Ktx2BlockFormat::Astc4x4 } else { Ktx2BlockFormat::Bc7 };
            tex_files::ktx2::ktx2_file(kf, tw, th, srgb, has_alpha, o.y_flip, &format!("rt-pack v{VERSION}"), &blocks)
                .map_err(|e| e.to_string())
        }
    }
    .map_err(|e| format!("Failed building the {} file: {e}", container.name()))?;

    // ---- Write (atomically: a temporary file, then a rename).
    let out_name = output.to_string_lossy();
    tex_files::outfile::write_atomic(Path::new(&output), &file)
        .map_err(|e| format!("Failed writing output file \"{out_name}\" ({e})"))?;
    if o.status_output {
        if container == Container::Astc {
            outln!(
                "Wrote 1 .astc file(s) (format {}, {tw}x{th}, 1 level(s), 1 layer(s), 1 face(s)):\n  \"{out_name}\"",
                format_name(fmt)
            );
        } else {
            outln!(
                "Wrote {} file \"{out_name}\": {} bytes, format {} {}, {tw}x{th}, 1 level(s), 1 layer(s), 1 face(s)",
                container.name(),
                file.len(),
                format_name(fmt),
                if srgb { "(sRGB)" } else { "(UNORM)" }
            );
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    /// basisu's `string_remove_extension()` rule, kept exactly for UTF-8 names (review 2026-11-24).
    #[test]
    fn before_last_dot_like_basisu() {
        for (name, base) in [("in.png", "in"), (".png", ""), ("a.", "a"), ("x.tar.qoi", "x.tar"), ("noext", "noext")] {
            assert_eq!(before_last_dot(OsStr::new(name)), OsStr::new(base), "{name}");
        }
    }

    #[cfg(unix)]
    #[test]
    fn before_last_dot_non_utf8() {
        use std::os::unix::ffi::OsStrExt;
        let n = OsStr::from_bytes(b"a\xFF.b\xFE.png");
        assert_eq!(before_last_dot(n).as_bytes(), b"a\xFF.b\xFE");
        assert_eq!(before_last_dot(OsStr::from_bytes(b"\xFF")).as_bytes(), b"\xFF");
    }

    #[cfg(windows)]
    #[test]
    fn before_last_dot_unpaired_surrogate() {
        use std::os::windows::ffi::{OsStrExt, OsStringExt};
        let dot = u16::from(b'.');
        let n = OsString::from_wide(&[0x61, 0xD800, dot, 0xDC00, dot, 0x70]);
        assert_eq!(before_last_dot(&n).encode_wide().collect::<Vec<_>>(), [0x61, 0xD800, dot, 0xDC00]);
        let n = OsString::from_wide(&[0xDFFF]);
        assert_eq!(before_last_dot(&n).encode_wide().collect::<Vec<_>>(), [0xDFFF]);
    }
}
