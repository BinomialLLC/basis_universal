// options.rs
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

//! The command line: `basisu_pack`'s options (`basisu_pack_tool.cpp` `g_pack_opts`), cut down to what rt-pack supports.
//! Names are matched like `basisu_pack`'s `opt_match()`: case-insensitive, and
//! `--name` also matches `-name`. Values, ranges and error messages are `basisu_pack`'s (`parse_opt_int()`,
//! `parse_opt_uint32()`).

use std::collections::BTreeMap;
use std::ffi::OsString;

/// The output containers `basisu_pack` knows (`g_container_names`); rt-pack writes three of them.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Container {
    /// `.dds`.
    Dds,
    /// `.ktx` (KTX1): not supported by rt-pack.
    Ktx,
    /// `.ktx2` (the default).
    Ktx2,
    /// `.astc`.
    Astc,
    /// `.pvr`: reserved in `basisu_pack` too.
    Pvr,
}

impl Container {
    /// `basisu_pack`'s container name.
    #[must_use]
    pub fn name(self) -> &'static str {
        match self {
            Self::Dds => "dds",
            Self::Ktx => "ktx",
            Self::Ktx2 => "ktx2",
            Self::Astc => "astc",
            Self::Pvr => "pvr",
        }
    }

    /// `parse_container()`: an optional leading dot, any case.
    #[must_use]
    pub fn parse(s: &str) -> Option<Self> {
        let s = s.strip_prefix('.').unwrap_or(s);
        [Self::Dds, Self::Ktx, Self::Ktx2, Self::Astc, Self::Pvr].into_iter().find(|c| c.name().eq_ignore_ascii_case(s))
    }
}

/// The header label hint (`-out_srgb` / `-out_linear`; C++ `dds_srgb_hint`).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum SrgbHint {
    /// Follow the source data setting (`-srgb` / `-linear`).
    FollowSource,
    /// `-out_linear`.
    Linear,
    /// `-out_srgb`.
    Srgb,
}

/// The parsed command line (`basisu_pack`'s `pack_options`, the supported fields).
#[derive(Clone, Debug)]
#[allow(clippy::struct_excessive_bools, reason = "one field per basisu_pack switch, as its pack_options")]
pub struct Options {
    /// Source images (positional and `-file`), in order.
    pub inputs: Vec<OsString>,
    /// `-output_file`.
    pub output_file: Option<OsString>,
    /// `-output_path`.
    pub output_path: Option<OsString>,
    /// `-format` / `-dds_format` as given (empty: not given).
    pub format_token: Option<String>,
    /// `-container`, `-ktx2`, `-dds`.
    pub container: Option<Container>,
    /// `-srgb` / `-photo` (true, the default) or `-linear` / `-normal_map` / `-texture` (false).
    pub srgb_source: bool,
    /// `-out_srgb` / `-out_linear`.
    pub srgb_hint: SrgbHint,
    /// `-y_flip`.
    pub y_flip: bool,
    /// `-ensure_divisible_by_4_replicate` (alias: the old name `-ensure_divisible_by_4`).
    pub ensure_divisible_by_4_replicate: bool,
    /// `-swizzle` / `-separate_rg_to_color_alpha`.
    pub swizzle: [u8; 4],
    /// `-no_alpha` (C++ `m_check_for_alpha = false`).
    pub no_alpha: bool,
    /// `-force_alpha`.
    pub force_alpha: bool,
    /// `-bc7f_level` (0-2; default 1).
    pub bc7f_level: u32,
    /// `-bc7f_flags` (overrides the level).
    pub bc7f_flags: Option<u32>,
    /// `-bc7_exact_opaque_alpha`.
    pub bc7_exact_opaque_alpha: bool,
    /// `-astc_rt` (or implied by `-astc_rt_bc7f_flags`).
    pub astc_rt: bool,
    /// `-astc_rt_bc7f_flags` (default 0 = `fast_pack_astc`'s default set, as `basisu_pack`).
    pub astc_rt_bc7f_flags: u32,
    /// false with `-no_multithreading`.
    pub multithreading: bool,
    /// `-max_threads` (1-1024; default 1024 as `basisu_pack`).
    pub max_threads: u32,
    /// false with `-quiet` / `-no_status_output`.
    pub status_output: bool,
    /// `-debug`.
    pub debug: bool,
    /// Parameter key -> the option that last set it (the `-debug` dump; "default" if absent).
    pub sources: BTreeMap<&'static str, String>,
}

impl Default for Options {
    fn default() -> Self {
        Self {
            inputs: Vec::new(),
            output_file: None,
            output_path: None,
            format_token: None,
            container: None,
            srgb_source: true,
            srgb_hint: SrgbHint::FollowSource,
            y_flip: false,
            ensure_divisible_by_4_replicate: false,
            swizzle: [0, 1, 2, 3],
            no_alpha: false,
            force_alpha: false,
            bc7f_level: 1,
            bc7f_flags: None,
            bc7_exact_opaque_alpha: false,
            astc_rt: false,
            astc_rt_bc7f_flags: 0,
            multithreading: true,
            max_threads: 1024,
            status_output: true,
            debug: false,
            sources: BTreeMap::new(),
        }
    }
}

impl Options {
    /// The option that last set `key`, or "default".
    #[must_use]
    pub fn source_of(&self, key: &str) -> &str {
        self.sources.get(key).map_or("default", String::as_str)
    }
}

/// What parsing asks the caller to do next.
#[derive(Debug)]
pub enum Parsed {
    /// Run with these options.
    Run(Box<Options>),
    /// `-help` / `-h` / `-?`: print the usage, then exit successfully.
    Help,
    /// `-version`: exit successfully now (the banner is already printed).
    Version,
}

/// The options rt-pack supports, as listed in "not supported" messages.
pub const SUPPORTED_SUMMARY: &str = "-file -format -output_file -output_path -container -ktx2 -dds -ktx2_no_zstandard \
-srgb -photo -linear -normal_map -out_srgb -out_linear -y_flip -ensure_divisible_by_4_replicate -swizzle \
-separate_rg_to_color_alpha -no_alpha -force_alpha -bc7f -bc7f_level -bc7f_flags -bc7_exact_opaque_alpha -astc_rt \
-astc_rt_bc7f_flags -max_threads -no_multithreading -quiet -debug -help -version";

/// Every other option `basisu_pack` has (`g_pack_opts`, names and aliases): rejected as "not supported by rt-pack".
const UNSUPPORTED_PACK_OPTIONS: &[&str] = &[
    "-alpha_file",
    "-multifile_printf",
    "-multifile_first",
    "-multifile_num",
    "-ktx",
    "-dev_ktx1_legacy_writer",
    "-ktx2_zstandard_level",
    "-tex_type",
    "-cubemap",
    "-tex_array",
    "-texarray",
    "-resample",
    "-resample_factor",
    "-renorm",
    "-ts",
    "-tl",
    "-hdr_ldr_no_srgb_to_linear",
    "-hdr_ldr_upconversion_no_srgb_to_linear",
    "-hdr_ldr_upconversion_black_bias",
    "-hdr_ldr_upconversion_nit_multiplier",
    "-mipmap",
    "-mip_scale",
    "-mip_filter",
    "-mip_renorm",
    "-mip_clamp",
    "-mip_fast",
    "-mip_slow",
    "-mip_smallest",
    "-mip_srgb",
    "-mip_linear",
    "-verbose",
    "-stats",
    "-image_stats",
    "-unpack_png",
    "-no_stats",
    "-quality",
    "-effort",
    "-bc1_quality",
    "-bc7e_scalar",
    "-bc7e",
    "-dds_bc7e_scalar",
    "-dds_bc7e",
    "-bc7e_scalar_level",
    "-dds_bc7e_scalar_level",
    "-xuastc_use_auto_comp",
    "-xuastc_ldr_use_auto_comp",
    "-xuastc_use_basisu",
    "-xuastc_ldr_use_basisu",
    "-xuastc_use_astcf",
    "-xuastc_ldr_use_astcf",
    "-xuastc_merge_astcf",
    "-xuastc_ldr_merge_astcf",
    "-xuastc_blurring",
    "-xuastc_ldr_blurring",
    "-xuastc_no_blurring",
    "-xuastc_ldr_no_blurring",
    "-xuastc_no_deblocking",
    "-xuastc_ldr_no_deblocking",
    "-xuastc_deblocking_largest",
    "-xuastc_ldr_deblocking_largest",
    "-xuastc_deblocking_all",
    "-xuastc_ldr_deblocking_all",
    "-xuastc_deblocking_scd_no_filtering",
    "-xuastc_ldr_deblocking_scd_no_filtering",
    "-xuastc_deblocking_no_scd_filtering_largest",
    "-xuastc_ldr_deblocking_no_scd_filtering_largest",
    "-xuastc_deblocking_no_scd_filtering_all",
    "-xuastc_ldr_deblocking_no_scd_filtering_all",
    "-xuastc_deblocking_num_passes",
    "-xuastc_ldr_deblocking_num_passes",
    "-xuastc_sharpen",
    "-xuastc_ldr_sharpen",
    "-xuastc_no_sharpen",
    "-xuastc_ldr_no_sharpen",
    "-weights",
    "-xuastc_weights",
    "-xuastc_ldr_weights",
    "-xuastc_heavy_subset_usage",
    "-xuastc_ldr_heavy_subset_usage",
    "-xuastc_no_heavy_subset_usage",
    "-xuastc_ldr_no_heavy_subset_usage",
    "-xuastc_no_self_validate",
    "-xuastc_ldr_no_self_validate",
    "-xs",
    "-xsu",
    "-xp",
    "-xpu",
    "-xuastc_debug_block",
    "-etc2_hq",
    "-eac_hq",
    "-etc2_no_full",
    "-etc_fast",
    "-uastc_level",
    "-hdr_uber_mode",
    "-hdr_ultra_quant",
    "-hdr_favor_astc",
    "-lambda",
    "-hdr_6x6_level",
    "-hdr_6x6_jnd",
    "-hdr_6x6_extra_pats",
    "-hdr_6x6_brute_force_pats",
    "-hdr_6x6_comp_levels",
    "-hdr_6x6_no_gaussian",
    "-hdr_6x6_gaussian1",
    "-hdr_6x6_gaussian2",
    "-rec_2020",
    "-astc_hdr_4x4_encoder",
    "-astc_hdr_rt_ls_passes",
    "-astc_hdr_rt_log_bias",
    "-astc_hdr_rt_weights",
    "-astc_hdr_rt_no_refine",
    "-astc_hdr_rt_full_submode",
    "-bc6h_diff_modes",
    "-bc6h_2subset_pats",
    "-bc6h_no_hq_ls",
    "-bc6h_brute_force_w4",
];

/// basisu's own supercompression / mode options (`g_rejected_exact`, `g_rejected_prefixes`), rejected by `basisu_pack`
/// with a specific message.
const REJECTED_EXACT: &[&str] = &[
    "-etc1s",
    "-xubc7",
    "-q",
    "-comp_level",
    "-max_endpoints",
    "-max_selectors",
    "-no_selector_rdo",
    "-no_endpoint_rdo",
    "-basis",
    "-unpack",
    "-info",
    "-validate",
    "-compare",
    "-compare_hdr",
    "-rt_encode",
    "-xy",
    "-xyd",
    "-individual",
    "-parallel",
    "-userdata0",
    "-userdata1",
    "-framerate",
];
const REJECTED_PREFIXES: &[&str] = &[
    "-uastc",
    "-ldr_",
    "-astc_ldr_",
    "-xuastc",
    "-hdr",
    "-lrdo",
    "-ktx2_animdata",
    "-export_",
    "-xs",
    "-xd",
    "-etc1s_",
];

/// `opt_match()`: case-insensitive, and `--name` matches `-name`.
#[must_use]
pub fn opt_match(arg: &str, name: &str) -> bool {
    arg.eq_ignore_ascii_case(name)
        || (arg.starts_with("--") && arg.get(1..).is_some_and(|a| a.eq_ignore_ascii_case(name)))
}

/// `is_rejected_basisu_option()`.
fn is_rejected_basisu_option(arg: &str) -> bool {
    let name = if arg.starts_with("--") { arg.get(1..).unwrap_or(arg) } else { arg };
    REJECTED_EXACT.iter().any(|r| name.eq_ignore_ascii_case(r))
        || REJECTED_PREFIXES.iter().any(|p| name.get(..p.len()).is_some_and(|h| h.eq_ignore_ascii_case(p)))
}

/// `parse_opt_int()` for the ranges rt-pack uses.
fn parse_int(opt: &str, s: &str, lo: i64, hi: i64) -> Result<i64, String> {
    parse_magnitude(s, 10)
        .and_then(|(neg, mag)| {
            let v = i64::try_from(mag).ok()?;
            Some(if neg { -v } else { v })
        })
        .filter(|v| (lo..=hi).contains(v))
        .ok_or_else(|| format!("{opt}: expected an integer in [{lo},{hi}], got \"{s}\""))
}

/// `parse_opt_uint32(..., 0, UINT32_MAX, ..., 16)`.
fn parse_hex_u32(opt: &str, s: &str) -> Result<u32, String> {
    parse_magnitude(s, 16)
        .filter(|&(neg, _)| !neg)
        .and_then(|(_, m)| u32::try_from(m).ok())
        .ok_or_else(|| format!("{opt}: expected a hex value, got \"{s}\""))
}

/// `numparse_magnitude()`: `[ws*] [+|-] digit+` (base 10, or 16 with an optional 0x / 0X), nothing else, no overflow.
fn parse_magnitude(s: &str, base: u32) -> Option<(bool, u64)> {
    let mut p = s.trim_start_matches([' ', '\t', '\n', '\u{b}', '\u{c}', '\r']);
    let mut neg = false;
    if let Some(rest) = p.strip_prefix('+') {
        p = rest;
    } else if let Some(rest) = p.strip_prefix('-') {
        p = rest;
        neg = true;
    }
    if base == 16 {
        p = p.strip_prefix("0x").or_else(|| p.strip_prefix("0X")).unwrap_or(p);
    }
    if p.is_empty() {
        return None;
    }
    let mut mag: u64 = 0;
    for c in p.chars() {
        let d = c.to_digit(base)?;
        mag = mag.checked_mul(u64::from(base))?.checked_add(u64::from(d))?;
    }
    Some((neg, mag))
}

/// How many values follow a supported option (`m_num_args`).
fn num_args(canonical: &str) -> usize {
    match canonical {
        "-file"
        | "-format"
        | "-container"
        | "-output_file"
        | "-output_path"
        | "-swizzle"
        | "-bc7f_level"
        | "-bc7f_flags"
        | "-astc_rt_bc7f_flags"
        | "-max_threads" => 1,
        _ => 0,
    }
}

/// The supported options: canonical name, aliases.
const SUPPORTED: &[(&str, &[&str])] = &[
    ("-file", &[]),
    ("-format", &["-dds_format"]),
    ("-container", &[]),
    ("-dds", &[]),
    ("-ktx2", &[]),
    ("-output_file", &["-out_file"]),
    ("-output_path", &["-out_path"]),
    ("-out_srgb", &[]),
    ("-out_linear", &[]),
    ("-ktx2_no_zstandard", &[]),
    ("-y_flip", &[]),
    ("-swizzle", &[]),
    ("-separate_rg_to_color_alpha", &["-seperate_rg_to_color_alpha"]),
    ("-ensure_divisible_by_4_replicate", &["-ensure_divisible_by_4"]),
    ("-no_alpha", &[]),
    ("-force_alpha", &[]),
    ("-srgb", &[]),
    ("-photo", &[]),
    ("-linear", &[]),
    ("-normal_map", &["-texture"]),
    ("-no_multithreading", &["-no_threading", "-no_threads"]),
    ("-max_threads", &[]),
    ("-no_status_output", &["-quiet"]),
    ("-debug", &[]),
    ("-bc7f", &["-dds_bc7f"]),
    ("-bc7f_level", &["-dds_bc7f_level"]),
    ("-bc7f_flags", &[]),
    ("-bc7_exact_opaque_alpha", &[]),
    ("-astc_rt", &[]),
    ("-astc_rt_bc7f_flags", &[]),
];

/// Applies one supported option other than the file name options (`canonical` name) with its value (if it takes one);
/// returns the parameter keys it set.
fn apply(o: &mut Options, canonical: &str, opt: &str, value: &str) -> Result<&'static [&'static str], String> {
    Ok(match canonical {
        "-format" => {
            // An empty value is "not given", as basisu_pack's empty std::string (default BC7, with the warning).
            o.format_token = (!value.is_empty()).then(|| value.to_owned());
            &["format"]
        }
        "-container" => {
            o.container = Some(
                Container::parse(value)
                    .ok_or_else(|| format!("{opt}: unknown container \"{value}\" (valid: dds ktx ktx2 astc pvr)"))?,
            );
            &["container"]
        }
        "-dds" => {
            o.container = Some(Container::Dds);
            &["container"]
        }
        "-ktx2" => {
            o.container = Some(Container::Ktx2);
            &["container"]
        }
        "-out_srgb" => {
            o.srgb_hint = SrgbHint::Srgb;
            &["srgb_hint"]
        }
        "-out_linear" => {
            o.srgb_hint = SrgbHint::Linear;
            &["srgb_hint"]
        }
        "-ktx2_no_zstandard" => &["ktx2_zstd"],
        "-y_flip" => {
            o.y_flip = true;
            &["y_flip"]
        }
        "-swizzle" => {
            let s = value.as_bytes();
            if s.len() != 4 {
                return Err(format!("{opt} requires exactly 4 characters (each one of [rgba] or [0123])"));
            }
            for (dst, &c) in o.swizzle.iter_mut().zip(s) {
                *dst = match c.to_ascii_lowercase() {
                    b'r' | b'0' => 0,
                    b'g' | b'1' => 1,
                    b'b' | b'2' => 2,
                    b'a' | b'3' => 3,
                    _ => return Err(format!("{opt} characters must be one of [rgba] or [0123]")),
                };
            }
            &["swizzle"]
        }
        "-separate_rg_to_color_alpha" => {
            o.swizzle = [0, 0, 0, 1];
            &["swizzle"]
        }
        "-ensure_divisible_by_4_replicate" => {
            o.ensure_divisible_by_4_replicate = true;
            &["ensure_divisible_by_4_replicate"]
        }
        "-no_alpha" => {
            o.no_alpha = true;
            &["check_for_alpha"]
        }
        "-force_alpha" => {
            o.force_alpha = true;
            &["force_alpha"]
        }
        "-srgb" | "-photo" => {
            o.srgb_source = true;
            &["srgb"]
        }
        "-linear" | "-normal_map" => {
            o.srgb_source = false;
            &["srgb"]
        }
        "-no_multithreading" => {
            o.multithreading = false;
            &["multithreading"]
        }
        "-max_threads" => {
            // 1..=1024: the conversion never fails.
            o.max_threads = u32::try_from(parse_int(opt, value, 1, 1024)?).unwrap_or(1);
            &["max_threads"]
        }
        "-no_status_output" => {
            o.status_output = false;
            &["status_output"]
        }
        "-debug" => {
            o.debug = true;
            &["debug"]
        }
        "-bc7f" => &["bc7_encoder"],
        "-bc7f_level" => {
            o.bc7f_level = u32::try_from(parse_int(opt, value, 0, 2)?).unwrap_or(1);
            &["bc7_encoder", "bc7f_level"]
        }
        "-bc7f_flags" => {
            o.bc7f_flags = Some(parse_hex_u32(opt, value)?);
            &["bc7_encoder", "bc7f_flags"]
        }
        "-bc7_exact_opaque_alpha" => {
            o.bc7_exact_opaque_alpha = true;
            &["bc7_exact_opaque_alpha"]
        }
        "-astc_rt" => {
            o.astc_rt = true;
            &["astc_rt"]
        }
        "-astc_rt_bc7f_flags" => {
            o.astc_rt_bc7f_flags = parse_hex_u32(opt, value)?;
            o.astc_rt = true;
            &["astc_rt", "astc_rt_bc7f_flags"]
        }
        _ => return Err(format!("internal error: unhandled option {opt}")),
    })
}

/// Parses the arguments after the program name (`parse_command_line()`). `Err` is the message for stderr (without the
/// "ERROR: " prefix).
///
/// # Errors
/// An unknown, unsupported or malformed option, or a missing value.
pub fn parse(args: &[OsString]) -> Result<Parsed, String> {
    let mut o = Options::default();
    let mut i = 0;
    while let Some(arg_os) = args.get(i) {
        let arg_lossy = arg_os.to_string_lossy();
        let arg: &str = &arg_lossy;
        if opt_match(arg, "-help") || opt_match(arg, "-h") || arg == "-?" {
            return Ok(Parsed::Help);
        }
        if opt_match(arg, "-version") {
            return Ok(Parsed::Version);
        }
        if !arg.starts_with('-') {
            if arg.starts_with('@') {
                return Err(format!("{arg}: @listfile input lists are not supported by rt-pack (one input image)"));
            }
            // Positional source file (kept as the OS string: non-UTF-8 names work).
            o.inputs.push(arg_os.clone());
            o.sources.insert("inputs", "positional".to_owned());
            i += 1;
            continue;
        }
        let Some((canonical, _)) =
            SUPPORTED.iter().find(|(name, aliases)| opt_match(arg, name) || aliases.iter().any(|a| opt_match(arg, a)))
        else {
            if UNSUPPORTED_PACK_OPTIONS.iter().any(|n| opt_match(arg, n)) {
                return Err(if opt_match(arg, "-ktx2_zstandard_level") {
                    format!("{arg}: not supported: no Zstandard (rt-pack writes uncompressed .ktx2 files only)")
                } else {
                    format!("{arg}: not supported by rt-pack (supported: {SUPPORTED_SUMMARY})")
                });
            }
            if is_rejected_basisu_option(arg) {
                return Err(format!(
                    "\"{arg}\" is a basisu supercompression or mode option; rt-pack writes standard GPU formats (use -format)"
                ));
            }
            return Err(format!("Unrecognized command line option: {arg}"));
        };
        let n = num_args(canonical);
        if args.len() - (i + 1) < n {
            return Err(format!("Expected {n} value(s) to follow {arg}!"));
        }
        if canonical == &"-file" || canonical == &"-output_file" || canonical == &"-output_path" {
            // File names stay OS strings (non-UTF-8 names work). An empty -output_file / -output_path is "not given",
            // as in basisu_pack.
            let v = args.get(i + 1).cloned().unwrap_or_default();
            let given = (!v.is_empty()).then(|| v.clone());
            match *canonical {
                "-file" => {
                    if v.to_string_lossy().starts_with('@') {
                        return Err(format!(
                            "{}: @listfile input lists are not supported by rt-pack (one input image)",
                            v.to_string_lossy()
                        ));
                    }
                    o.inputs.push(v);
                }
                "-output_file" => o.output_file = given,
                _ => o.output_path = given,
            }
            let key = match *canonical {
                "-file" => "inputs",
                "-output_file" => "output_file",
                _ => "output_path",
            };
            o.sources.insert(key, arg.to_owned());
        } else {
            let value =
                args.get(i + 1).filter(|_| n == 1).map(|v| v.to_string_lossy().into_owned()).unwrap_or_default();
            for key in apply(&mut o, canonical, arg, &value)? {
                o.sources.insert(key, arg.to_owned());
            }
        }
        i += 1 + n;
    }
    Ok(Parsed::Run(Box::new(o)))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn p(args: &[&str]) -> Result<Parsed, String> {
        parse(&args.iter().map(OsString::from).collect::<Vec<_>>())
    }

    fn run(args: &[&str]) -> Options {
        match p(args).unwrap() {
            Parsed::Run(o) => *o,
            other => panic!("{other:?}"),
        }
    }

    #[test]
    fn names_aliases_and_case() {
        let o = run(&[
            "a.png",
            "--DDS_FORMAT",
            "astc_4x4",
            "-OUT_FILE",
            "x.astc",
            "-Quiet",
            "-texture",
            "-dds_bc7f_level",
            "2",
        ]);
        assert_eq!(o.format_token.as_deref(), Some("astc_4x4"));
        assert_eq!(o.output_file, Some(OsString::from("x.astc")));
        assert!(!o.status_output && !o.srgb_source);
        assert_eq!(o.bc7f_level, 2);
        assert_eq!(o.inputs, vec![OsString::from("a.png")]);
        let o = run(&["-container", ".DDS", "-file", "b.png", "-swizzle", "RgB3", "-out_path", "d"]);
        assert_eq!((o.container, o.swizzle), (Some(Container::Dds), [0, 1, 2, 3]));
        assert_eq!(o.output_path, Some(OsString::from("d")));
        assert_eq!(run(&["-separate_rg_to_color_alpha"]).swizzle, [0, 0, 0, 1]);
        assert_eq!(run(&["-swizzle", "aaar"]).swizzle, [3, 3, 3, 0]);
        let o = run(&["-astc_rt_bc7f_flags", "0x1ff"]);
        assert!(o.astc_rt && o.astc_rt_bc7f_flags == 0x1FF);
        assert!(matches!(p(&["x", "-HELP"]), Ok(Parsed::Help)));
        assert!(matches!(p(&["-?"]), Ok(Parsed::Help)));
        // Empty values are "not given", as in basisu_pack.
        let o = run(&["a.png", "-format", "", "-output_file", "", "-output_path", ""]);
        assert_eq!((o.format_token, o.output_file, o.output_path), (None, None, None));
        assert!(matches!(p(&["--version"]), Ok(Parsed::Version)));
    }

    #[test]
    fn errors_as_basisu_pack() {
        let e = |a: &[&str]| p(a).unwrap_err();
        assert_eq!(e(&["-max_threads", "0"]), "-max_threads: expected an integer in [1,1024], got \"0\"");
        assert_eq!(e(&["-bc7f_level", "3"]), "-bc7f_level: expected an integer in [0,2], got \"3\"");
        assert_eq!(e(&["-bc7f_flags", "zz"]), "-bc7f_flags: expected a hex value, got \"zz\"");
        assert_eq!(e(&["-bc7f_flags", "-1"]), "-bc7f_flags: expected a hex value, got \"-1\"");
        assert_eq!(e(&["-bc7f_flags", "100000000"]), "-bc7f_flags: expected a hex value, got \"100000000\"");
        assert_eq!(e(&["-swizzle", "rgb"]), "-swizzle requires exactly 4 characters (each one of [rgba] or [0123])");
        assert_eq!(e(&["-swizzle", "rgbx"]), "-swizzle characters must be one of [rgba] or [0123]");
        assert_eq!(e(&["-container", "zip"]), "-container: unknown container \"zip\" (valid: dds ktx ktx2 astc pvr)");
        assert_eq!(e(&["-format"]), "Expected 1 value(s) to follow -format!");
        assert_eq!(e(&["-bogus"]), "Unrecognized command line option: -bogus");
        // -ensure_divisible_by_4_replicate, as in basisu/basisu_pack; the old name stays an alias (owner 2026-11-26);
        // _resize isn't supported (no resampler).
        assert!(!run(&[]).ensure_divisible_by_4_replicate);
        assert!(run(&["-ensure_divisible_by_4_replicate"]).ensure_divisible_by_4_replicate);
        assert!(run(&["-ensure_divisible_by_4"]).ensure_divisible_by_4_replicate);
        assert!(run(&["--ENSURE_DIVISIBLE_BY_4"]).ensure_divisible_by_4_replicate);
        assert_eq!(
            e(&["-ensure_divisible_by_4_resize"]),
            "Unrecognized command line option: -ensure_divisible_by_4_resize"
        );
        assert!(e(&["-mipmap"]).starts_with("-mipmap: not supported by rt-pack (supported: -file"));
        assert!(e(&["-TS"]).starts_with("-TS: not supported by rt-pack"));
        assert!(e(&["-ktx"]).starts_with("-ktx: not supported by rt-pack"));
        assert!(e(&["-ktx2_zstandard_level", "3"]).starts_with("-ktx2_zstandard_level: not supported: no Zstandard"));
        assert!(e(&["-uastc_rdo_l", "1"]).contains("basisu supercompression or mode option"));
        assert!(e(&["-etc1s"]).contains("basisu supercompression or mode option"));
        assert!(e(&["@list.txt"]).contains("@listfile"));
        assert!(e(&["-file", "@list.txt"]).contains("@listfile"));
    }

    #[test]
    fn numbers_strict() {
        assert_eq!(parse_int("-x", " +12", 0, 99), Ok(12));
        assert!(parse_int("-x", "12 ", 0, 99).is_err());
        assert!(parse_int("-x", "", 0, 99).is_err());
        assert!(parse_int("-x", "0x10", 0, 99).is_err());
        assert_eq!(parse_hex_u32("-x", "0XfF"), Ok(255));
        assert_eq!(parse_hex_u32("-x", "ffffffff"), Ok(u32::MAX));
        assert!(parse_hex_u32("-x", "0x").is_err());
    }
}
