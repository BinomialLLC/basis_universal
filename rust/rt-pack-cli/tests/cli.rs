// cli.rs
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

//! End-to-end tests of the `rt-pack` binary on images these tests generate (no test images are added to the repo).
//! The byte-for-byte comparison with `basisu_pack` is the external oracle harness's job;
//! these tests pin the tool's own rules: containers, messages, exit codes, "valid file or no file".

use std::path::{Path, PathBuf};
use std::process::{Command, Output};

fn exe() -> Command {
    Command::new(env!("CARGO_BIN_EXE_rt-pack"))
}

/// A fresh directory under the target dir (never removed by the test; the target dir is disposable).
fn out_dir(tag: &str) -> PathBuf {
    let d = Path::new(env!("CARGO_TARGET_TMPDIR")).join(format!("rtpack_{tag}_{}", std::process::id()));
    std::fs::create_dir_all(&d).unwrap();
    d
}

/// A deterministic RGBA test image.
fn rgba(w: u32, h: u32) -> image::RgbaImage {
    image::RgbaImage::from_fn(w, h, |x, y| {
        let v = x.wrapping_mul(2_654_435_761).wrapping_add(y.wrapping_mul(40_503)) >> 7;
        let b = |n: u32| n.to_le_bytes()[0];
        image::Rgba([b(x * 7 + y), b(y * 5), b(v), if (x + y) % 9 == 0 { 255 } else { b(v >> 8) }])
    })
}

fn run(dir: &Path, args: &[&str]) -> Output {
    exe().current_dir(dir).args(args).output().unwrap()
}

/// stdout without the debug build banner, after checking it: a debug build (these tests and the binary share the
/// profile) prints `DEBUG build (assertions enabled)` as its first line, a release build never prints it.
fn stdout(o: &Output) -> String {
    let s = String::from_utf8_lossy(&o.stdout).into_owned();
    let first = format!("{}\n", tex_files::DEBUG_BUILD_BANNER);
    if cfg!(debug_assertions) {
        assert!(s.starts_with(&first), "debug build: no banner first in\n{s}");
        s[first.len()..].to_string()
    } else {
        assert!(!s.contains(tex_files::DEBUG_BUILD_BANNER), "release build printed the debug banner:\n{s}");
        s
    }
}

fn stderr(o: &Output) -> String {
    String::from_utf8_lossy(&o.stderr).into_owned()
}

#[test]
fn debug_build_banner_first() {
    // Every command, including usage errors and -quiet runs: the banner (debug) or nothing (release), then the tool's own
    // first line. stdout() checks the banner.
    let d = out_dir("banner");
    rgba(8, 8).save(d.join("a.png")).unwrap();
    for args in [&[][..], &["-h"][..], &["--version"][..], &["-bogus"][..], &["a.png", "-format", "bc7", "-quiet"][..]]
    {
        let o = run(&d, args);
        assert!(stdout(&o).starts_with("rt-pack v"), "{args:?}");
    }
    assert_eq!(tex_files::DEBUG_BUILD_BANNER, "DEBUG build (assertions enabled)");
}

fn u32_at(b: &[u8], ofs: usize) -> u32 {
    u32::from_le_bytes(b[ofs..ofs + 4].try_into().unwrap())
}

/// The block data of a written file, by container.
fn blocks(path: &Path) -> Vec<u8> {
    let f = std::fs::read(path).unwrap();
    match path.extension().and_then(|e| e.to_str()) {
        Some("dds") => f[148..].to_vec(),
        Some("astc") => f[16..].to_vec(),
        _ => {
            let ofs = usize::try_from(u64::from_le_bytes(f[80..88].try_into().unwrap())).unwrap();
            f[ofs..].to_vec()
        }
    }
}

/// Every file name in `d`.
fn listing(d: &Path) -> Vec<String> {
    let mut v: Vec<String> =
        std::fs::read_dir(d).unwrap().map(|e| e.unwrap().file_name().to_string_lossy().into_owned()).collect();
    v.sort();
    v
}

#[test]
fn default_bc7_ktx2_and_banner() {
    let d = out_dir("default");
    rgba(13, 9).save(d.join("a.png")).unwrap();
    let o = run(&d, &["a.png"]);
    assert!(o.status.success(), "{}", stderr(&o));
    let s = stdout(&o);
    assert!(s.starts_with("rt-pack v"), "{s}");
    assert!(s.contains("Warning: no -format specified; defaulting to BC7"), "{s}");
    assert!(s.contains("Wrote ktx2 file \"a.ktx2\": "), "{s}");
    assert!(s.contains("format bc7 (sRGB), 13x9, 1 level(s), 1 layer(s), 1 face(s)"), "{s}");
    let f = std::fs::read(d.join("a.ktx2")).unwrap();
    assert_eq!(&f[..12], &tex_files::ktx2::KTX2_IDENTIFIER);
    assert_eq!((u32_at(&f, 12), u32_at(&f, 20), u32_at(&f, 24)), (146, 13, 9));
    assert_eq!(blocks(&d.join("a.ktx2")).len(), 4 * 3 * 16);
    assert_eq!(listing(&d), vec!["a.ktx2", "a.png"]);
}

#[test]
fn containers_and_labels() {
    let d = out_dir("containers");
    rgba(17, 6).save(d.join("b.png")).unwrap();
    let o = run(&d, &["-format", "bc7", "-linear", "-output_file", "b.dds", "b.png"]);
    assert!(o.status.success(), "{}", stderr(&o));
    let f = std::fs::read(d.join("b.dds")).unwrap();
    assert_eq!((u32_at(&f, 8), u32_at(&f, 20), u32_at(&f, 128)), (0x8_1007, 5 * 2 * 16, 98));
    let o = run(&d, &["-format", "ASTC_4x4", "-astc_rt", "-output_file", "b.astc", "b.png", "-quiet"]);
    assert!(o.status.success(), "{}", stderr(&o));
    let f = std::fs::read(d.join("b.astc")).unwrap();
    assert_eq!(&f[..16], &[0x13, 0xAB, 0xA1, 0x5C, 4, 4, 1, 17, 0, 0, 6, 0, 0, 1, 0, 0]);
    assert!(!stdout(&o).contains("Wrote"), "-quiet");
    // ASTC .ktx2: sRGB label (default) gets the -astc_rt warning, also under -quiet.
    let o = run(&d, &["-format", "astc_4x4", "-astc_rt", "-quiet", "-ktx2", "b.png"]);
    assert!(o.status.success());
    assert!(stdout(&o).contains("Warning: -astc_rt always encodes ASTC blocks for the linear ASTC decode profile"));
    assert_eq!(u32_at(&std::fs::read(d.join("b.ktx2")).unwrap(), 12), 158);
    let o = run(&d, &["-format", "astc_4x4", "-astc_rt", "-out_linear", "-output_file", "c.ktx2", "b.png"]);
    assert!(!stdout(&o).contains("Warning: -astc_rt"));
    assert_eq!(u32_at(&std::fs::read(d.join("c.ktx2")).unwrap(), 12), 157);
    // -out_srgb / -out_linear on .astc: no effect, a warning.
    let o = run(
        &d,
        &["-format", "astc_4x4", "-astc_rt", "-out_srgb", "-container", "astc", "-output_file", "d.astc", "b.png"],
    );
    assert!(stdout(&o).contains("Warning: -out_srgb/-out_linear have no effect on .astc files"));
    assert!(!stdout(&o).contains("Warning: -astc_rt"));
    // -out_srgb / -out_linear and -srgb / -linear in both orders: the out_ label wins.
    for args in [["-out_linear", "-srgb"], ["-srgb", "-out_linear"]] {
        let mut a = vec!["-format", "bc7", "-output_file", "e.dds", "b.png"];
        a.extend_from_slice(&args);
        assert!(run(&d, &a).status.success());
        assert_eq!(u32_at(&std::fs::read(d.join("e.dds")).unwrap(), 128), 98);
    }
    for args in [["-out_srgb", "-linear"], ["-linear", "-out_srgb"]] {
        let mut a = vec!["-format", "bc7", "-output_file", "e.dds", "b.png"];
        a.extend_from_slice(&args);
        assert!(run(&d, &a).status.success());
        assert_eq!(u32_at(&std::fs::read(d.join("e.dds")).unwrap(), 128), 99);
    }
}

#[test]
fn output_file_rules() {
    let d = out_dir("names");
    rgba(8, 8).save(d.join("in.png")).unwrap();
    std::fs::create_dir_all(d.join("sub")).unwrap();
    // Unknown extension: KTX2 data, a warning.
    let o = run(&d, &["-format", "bc7", "-output_file", "x.bin", "in.png"]);
    assert!(o.status.success());
    assert!(stdout(&o).contains("Warning: -output_file extension \".bin\" isn't a texture container"));
    assert_eq!(&std::fs::read(d.join("x.bin")).unwrap()[..12], &tex_files::ktx2::KTX2_IDENTIFIER);
    let o = run(&d, &["-format", "bc7", "-output_file", "noext", "in.png"]);
    assert!(stdout(&o).contains("Warning: -output_file \"noext\" has no extension; writing KTX2 data"));
    // Extension vs -container: a warning, the container wins.
    let o = run(&d, &["-format", "bc7", "-container", "dds", "-output_file", "y.ktx2", "in.png"]);
    assert!(
        stdout(&o).contains(
            "Warning: -output_file extension \".ktx2\" doesn't match -container dds; writing dds data anyway"
        )
    );
    assert_eq!(&std::fs::read(d.join("y.ktx2")).unwrap()[..4], b"DDS ");
    // .ktx / .pvr: errors, no file.
    for (args, f) in [
        (vec!["-format", "bc7", "-output_file", "z.ktx", "in.png"], "z.ktx"),
        (vec!["-format", "bc7", "-container", "pvr", "-output_file", "z.pvr", "in.png"], "z.pvr"),
    ] {
        let o = run(&d, &args);
        assert_eq!(o.status.code(), Some(1));
        assert!(stderr(&o).starts_with("ERROR: The "), "{}", stderr(&o));
        assert!(!d.join(f).exists());
    }
    // -container astc needs a .astc name.
    let o = run(&d, &["-format", "astc_4x4", "-astc_rt", "-container", "astc", "-output_file", "q.ktx2", "in.png"]);
    assert_eq!(stderr(&o), "ERROR: -output_file for the .astc container must end in .astc\n");
    // -output_path: the default name goes there; must exist; ignored (with a warning) with -output_file.
    let o = run(&d, &["-format", "bc7", "-dds", "-output_path", "sub", "in.png"]);
    assert!(o.status.success(), "{}", stderr(&o));
    assert!(d.join("sub").join("in.dds").exists());
    let o = run(&d, &["-format", "bc7", "-output_path", "missing", "in.png"]);
    assert_eq!(stderr(&o), "ERROR: -output_path \"missing\" isn't an existing directory\n");
    let o = run(&d, &["-format", "bc7", "-output_path", "sub", "-output_file", "w.ktx2", "in.png"]);
    assert!(stdout(&o).contains("Warning: -output_path \"sub\" is ignored because -output_file is given"));
    assert!(d.join("w.ktx2").exists());
    // Never over the input.
    let before = std::fs::read(d.join("in.png")).unwrap();
    let o = run(&d, &["-format", "bc7", "-output_file", "in.png", "in.png"]);
    assert_eq!(o.status.code(), Some(1));
    assert!(stderr(&o).contains("is the input file"), "{}", stderr(&o));
    assert_eq!(std::fs::read(d.join("in.png")).unwrap(), before);
    // No temporary files left anywhere.
    assert!(listing(&d).iter().all(|n| !n.contains(".tmp-")));
}

#[test]
fn errors_write_nothing() {
    let d = out_dir("errors");
    rgba(8, 8).save(d.join("in.png")).unwrap();
    let cases: &[(&[&str], &str)] = &[
        (&["-format", "astc_4x4", "in.png"], "ERROR: rt-pack only has the real-time ASTC 4x4 encoder: add -astc_rt\n"),
        (&["-astc_rt", "in.png"], "ERROR: -astc_rt (the real-time bc7f->ASTC encoder) only does -format ASTC_4x4\n"),
        (
            &["-format", "bc7", "-astc_rt_bc7f_flags", "0", "in.png"],
            "ERROR: -astc_rt (the real-time bc7f->ASTC encoder) only does -format ASTC_4x4\n",
        ),
        (
            &["-format", "astc_4x4", "-astc_rt", "-dds", "in.png"],
            "ERROR: Format astc_4x4 can't be written to DDS; use -container ktx2 or astc\n",
        ),
        (
            &["-format", "bc7", "-container", "astc", "-output_file", "o.astc", "in.png"],
            "ERROR: The .astc container holds ASTC formats only (format bc7); use -container dds or ktx2\n",
        ),
        (&["-format", "bc1", "in.png"], "ERROR: -format bc1: not supported by rt-pack (supported: BC7 ASTC_4x4)\n"),
        (&["-format", "nope", "in.png"], "ERROR: Invalid -format \"nope\". Valid: BC7 ASTC_4x4\n"),
        (
            &["-format", "bc7", "-bc7f_flags", "4", "in.png"],
            "ERROR: invalid bc7f flags (unknown bits, 3-subset without 2-subset, or non-analytical without partially analytical)\n",
        ),
        (
            &["-format", "bc7", "-astc_rt_bc7f_flags", "8000", "in.png"],
            "ERROR: invalid ASTC rt bc7f flags (unknown bits, 3-subset without 2-subset, or non-analytical without partially analytical)\n",
        ),
        (
            &["-format", "astc_4x4", "-astc_rt_bc7f_flags", "8000", "in.png"],
            "ERROR: invalid ASTC rt bc7f flags (unknown bits, 3-subset without 2-subset, or non-analytical without partially analytical)\n",
        ),
        (&["-format", "bc7"], "ERROR: No input image file(s) specified (use -file or list them on the command line)\n"),
        (
            &["-format", "bc7", "in.png", "-file", "in.png"],
            "ERROR: rt-pack takes exactly one input image (2 given): arrays, cubemaps and multiple inputs are not supported\n",
        ),
        (&["-mipmap", "in.png"], ""),
        // _resize isn't supported (rt-pack has no resampler).
        (
            &["-format", "bc7", "-ensure_divisible_by_4_resize", "in.png"],
            "ERROR: Unrecognized command line option: -ensure_divisible_by_4_resize\n",
        ),
        (&["-format", "bc7", "missing.png"], ""),
        (&["-format", "bc7", "in.gif"], ""),
    ];
    for (args, want) in cases {
        let o = run(&d, args);
        assert_eq!(o.status.code(), Some(1), "{args:?}");
        if want.is_empty() {
            assert!(stderr(&o).starts_with("ERROR: "), "{args:?}: {}", stderr(&o));
        } else {
            assert_eq!(&stderr(&o), want, "{args:?}");
        }
        assert_eq!(listing(&d), vec!["in.png"], "{args:?}");
    }
    // No arguments: usage, failure. -help / -version: success.
    let o = exe().output().unwrap();
    assert_eq!(o.status.code(), Some(1));
    assert!(stdout(&o).contains("Usage: rt-pack filename <options>"));
    let o = exe().arg("-h").output().unwrap();
    assert!(o.status.success() && stdout(&o).contains("-astc_rt (required)"));
    let o = exe().arg("--version").output().unwrap();
    assert!(o.status.success() && stdout(&o).starts_with("rt-pack v"));
}

/// Truncated and corrupt inputs of every format: an error, no output file, no panic message.
#[test]
fn truncated_and_corrupt_inputs() {
    let d = out_dir("corrupt");
    let img = image::DynamicImage::ImageRgba8(rgba(21, 11));
    let mut lenient = Vec::new();
    for (ext, fmt) in [
        ("png", image::ImageFormat::Png),
        ("qoi", image::ImageFormat::Qoi),
        ("tga", image::ImageFormat::Tga),
        ("bmp", image::ImageFormat::Bmp),
        ("jpg", image::ImageFormat::Jpeg),
        ("webp", image::ImageFormat::WebP),
    ] {
        let src =
            if fmt == image::ImageFormat::Jpeg { image::DynamicImage::ImageRgb8(img.to_rgb8()) } else { img.clone() };
        let mut bytes = Vec::new();
        src.write_to(&mut std::io::Cursor::new(&mut bytes), fmt).unwrap();
        let cuts = [0, 1, bytes.len() / 4, bytes.len() / 2, bytes.len() - 1];
        for (i, &n) in cuts.iter().enumerate() {
            let name = format!("t{i}.{ext}");
            let out = format!("out_t{i}_{ext}.dds");
            std::fs::write(d.join(&name), &bytes[..n]).unwrap();
            let o = run(&d, &["-format", "bc7", "-quiet", "-output_file", &out, &name]);
            assert!(!stderr(&o).contains("panicked"), "{name}");
            if o.status.success() {
                // Loaded: the output is a complete file for the full 21x11 image (6x3 blocks).
                assert_eq!(std::fs::read(d.join(&out)).unwrap().len(), 148 + 6 * 3 * 16, "{name}");
                lenient.push(format!("{name} ({n} of {} bytes)", bytes.len()));
            } else {
                let e = stderr(&o);
                // image's message may span lines; basisu_pack's first and last two lines frame it.
                assert!(e.starts_with(&format!("ERROR: Failed loading image \"{name}\" (")), "{name}: {e}");
                assert!(
                    e.ends_with(&format!(
                        "\nERROR: Failed reading source image: {name}\nERROR: Failed loading/preparing source images (error code 2)\n"
                    )),
                    "{name}: {e}"
                );
                assert!(!d.join(&out).exists(), "{name}");
            }
        }
        // Corrupt: the header bytes scrambled.
        let mut bad = bytes.clone();
        for b in bad.iter_mut().take(16) {
            *b ^= 0x5A;
        }
        std::fs::write(d.join(format!("c.{ext}")), &bad).unwrap();
        let o = run(&d, &["-format", "bc7", "-output_file", &format!("out_c_{ext}.dds"), &format!("c.{ext}")]);
        assert!(!stderr(&o).contains("panicked"));
        assert!(!o.status.success() || ext == "tga", "c.{ext} accepted");
    }
    // Stock image loaders: a decoder that accepts a truncated file is a known loader difference, not a failure here
    // (the accepted file must still give a complete output, checked above by the success path).
    println!("decoders that accepted truncated input: {lenient:?}");
}

/// The TGA decoder panic, and rt-pack's own messages: `basisu_pack`'s lines for a missing file and an image over
/// `image::Limits`, and the container / Zstandard wording.
#[test]
fn loader_panic_and_messages() {
    let d = out_dir("loader");
    image::GrayImage::new(9, 6).save(d.join("small.png")).unwrap();

    // image 0.25.9's TGA decoder panics on this file (32 bpp true colour with a 24-bit colour map): a clean error.
    let mut t = vec![0, 1, 2];
    t.extend_from_slice(&0x7800u16.to_le_bytes()); // colour map first index
    t.extend_from_slice(&3u16.to_le_bytes()); // colour map length
    t.push(24); // colour map entry bits
    t.extend_from_slice(&[0, 0, 0, 0, 4, 0, 0, 8, 32, 0]); // origin, width 4, height 2048, 32 bpp, descriptor
    t.extend_from_slice(&[0, 255, 0, 255, 0, 0, 0, 64, 1, 3, 4, 2, 4, 3, 2, 2]);
    std::fs::write(d.join("panic.tga"), &t).unwrap();
    let o = run(&d, &["-format", "bc7", "-output_file", "p.dds", "panic.tga"]);
    assert_eq!(o.status.code(), Some(1));
    assert!(
        stderr(&o).starts_with("ERROR: Failed loading image \"panic.tga\" (the image decoder panicked"),
        "{}",
        stderr(&o)
    );
    assert!(!stderr(&o).contains("panicked at"));
    assert!(!d.join("p.dds").exists());

    // Missing input and too large images: basisu_pack's three lines.
    let tail = |name: &str| {
        format!(
            "ERROR: Failed reading source image: {name}\nERROR: Failed loading/preparing source images (error code 2)\n"
        )
    };
    let o = run(&d, &["-format", "bc7", "nosuch.png"]);
    assert_eq!(stderr(&o), format!("ERROR: load_png: Failed reading file \"nosuch.png\"!\n{}", tail("nosuch.png")));
    let o = run(&d, &["-format", "bc7", "nosuch.tga"]);
    assert_eq!(stderr(&o), format!("ERROR: Failed reading file \"nosuch.tga\"!\n{}", tail("nosuch.tga")));
    image::GrayImage::new(16385, 4).save(d.join("huge.png")).unwrap();
    let o = run(&d, &["-format", "bc7", "huge.png"]);
    assert_eq!(
        stderr(&o),
        format!("ERROR: Failed loading image \"huge.png\" (Image size exceeds limit)\n{}", tail("huge.png"))
    );
    // Messages for unsupported containers and Zstandard.
    let o = run(&d, &["-format", "bc7", "-output_file", "x.ktx", "small.png"]);
    assert!(stderr(&o).contains("not supported by rt-pack"), "{}", stderr(&o));
    let o = run(&d, &["-format", "bc7", "-container", "pvr", "small.png"]);
    assert!(stderr(&o).contains("not supported by rt-pack"), "{}", stderr(&o));
    let o = run(&d, &["-format", "bc7", "-ktx2_zstandard_level", "5", "small.png"]);
    assert!(stderr(&o).contains("not supported: no Zstandard"), "{}", stderr(&o));
}

/// Images big enough to thread: the output doesn't depend on the thread count.
#[test]
fn threading_sizes() {
    let d = out_dir("threads");
    for (w, h) in [(1024, 1024), (4096, 64)] {
        let name = format!("big_{w}x{h}.png");
        rgba(w, h).save(d.join(&name)).unwrap();
        for fmt in [&["-format", "bc7"][..], &["-format", "astc_4x4", "-astc_rt"][..]] {
            let mut outs = Vec::new();
            for (i, t) in [&["-no_multithreading"][..], &["-max_threads", "4"][..], &[][..]].iter().enumerate() {
                let out = format!("o{i}.ktx2");
                let mut a: Vec<&str> = fmt.to_vec();
                a.extend_from_slice(t);
                a.extend_from_slice(&["-quiet", "-output_file", &out, &name]);
                assert!(run(&d, &a).status.success());
                outs.push(std::fs::read(d.join(&out)).unwrap());
            }
            assert!(outs.iter().all(|o| *o == outs[0]), "{name} {fmt:?}");
        }
    }
}

/// `-y_flip`, then `-ensure_divisible_by_4_replicate`: the header has the padded size; the blocks are those of the flipped image;
/// a padded copy (edge pixels duplicated) encodes to the same blocks.
#[test]
fn flip_and_pad() {
    let d = out_dir("pad");
    let img = rgba(61, 37);
    img.save(d.join("p.png")).unwrap();
    image::imageops::flip_vertical(&img).save(d.join("pf.png")).unwrap();
    let flipped = image::imageops::flip_vertical(&img);
    let padded = image::RgbaImage::from_fn(64, 40, |x, y| *flipped.get_pixel(x.min(60), y.min(36)));
    padded.save(d.join("pp.png")).unwrap();
    let r = |a: &[&str]| assert!(run(&d, a).status.success(), "{a:?}");
    r(&["-format", "bc7", "-y_flip", "-ensure_divisible_by_4_replicate", "-output_file", "a.ktx2", "p.png"]);
    r(&["-format", "bc7", "-output_file", "b.ktx2", "pf.png"]);
    r(&["-format", "bc7", "-output_file", "c.ktx2", "pp.png"]);
    // The old name -ensure_divisible_by_4 is an alias: the same file.
    r(&["-format", "bc7", "-y_flip", "-ensure_divisible_by_4", "-output_file", "d.ktx2", "p.png"]);
    assert_eq!(std::fs::read(d.join("d.ktx2")).unwrap(), std::fs::read(d.join("a.ktx2")).unwrap());
    let a = std::fs::read(d.join("a.ktx2")).unwrap();
    assert_eq!((u32_at(&a, 20), u32_at(&a, 24)), (64, 40));
    assert_eq!(blocks(&d.join("a.ktx2")), blocks(&d.join("b.ktx2")));
    assert_eq!(blocks(&d.join("a.ktx2")), blocks(&d.join("c.ktx2")));
    // KTXorientation only with -y_flip.
    assert!(a.windows(14).any(|w| w == b"KTXorientation"));
    assert!(!std::fs::read(d.join("b.ktx2")).unwrap().windows(14).any(|w| w == b"KTXorientation"));
}

/// `.ktx2` ASTC files with alpha (basisu's rules) have DFD channel id 3, all others 0.
fn astc_alpha_mark() {
    let d = out_dir("astc_alpha_mark");
    let mut opaque = rgba(9, 5);
    opaque.pixels_mut().for_each(|p| p[3] = 255);
    opaque.save(d.join("opaque.png")).unwrap();
    opaque.put_pixel(8, 4, image::Rgba([1, 2, 3, 254]));
    opaque.save(d.join("alpha.png")).unwrap();
    image::GrayAlphaImage::from_pixel(4, 4, image::LumaA([5, 9])).save(d.join("ga.png")).unwrap();
    image::GrayAlphaImage::from_pixel(4, 4, image::LumaA([5, 255])).save(d.join("ga255.png")).unwrap();
    image::RgbImage::from_pixel(4, 4, image::Rgb([5, 9, 7])).save(d.join("rgb.png")).unwrap();
    let astc = ["-format", "ASTC_4x4", "-astc_rt"];
    let cases: &[(&[&str], &str, u8)] = &[
        (&astc, "opaque.png", 0),
        (&astc, "alpha.png", 3),
        (&astc, "ga.png", 3),
        (&astc, "ga255.png", 0),
        (&astc, "rgb.png", 0),
        (&["-no_alpha"], "alpha.png", 0),
        (&["-no_alpha", "-force_alpha"], "alpha.png", 3),
        (&["-force_alpha"], "rgb.png", 3),
        (&["-swizzle", "rrrg"], "opaque.png", 3),
        (&["-swizzle", "rgbr", "-no_alpha"], "opaque.png", 3),
        (&["-swizzle", "aaaa"], "opaque.png", 0),
        (&["-swizzle", "bgra"], "alpha.png", 3),
        (&["-format", "BC7"], "alpha.png", 0),
    ];
    for (opts, img, want) in cases {
        let mut args: Vec<&str> = if opts.contains(&"-format") { vec![] } else { astc.to_vec() };
        args.extend_from_slice(opts);
        args.extend_from_slice(&["-output_file", "o.ktx2", img]);
        let o = run(&d, &args);
        assert!(o.status.success(), "{args:?}: {}", stderr(&o));
        assert_eq!(std::fs::read(d.join("o.ktx2")).unwrap()[104 + 31], *want, "{args:?}");
    }
}

/// `-no_alpha` acts after the swizzle, on output alpha only: off with `swizzle[3] != 3` or `-force_alpha`.
#[test]
fn no_alpha_rules() {
    astc_alpha_mark();
    let d = out_dir("noalpha");
    let img = rgba(9, 9);
    img.save(d.join("a.png")).unwrap();
    let opaque = image::RgbaImage::from_fn(9, 9, |x, y| {
        let p = img.get_pixel(x, y).0;
        image::Rgba([p[0], p[1], p[2], 255])
    });
    opaque.save(d.join("o.png")).unwrap();
    let swz = image::RgbaImage::from_fn(9, 9, |x, y| {
        let p = img.get_pixel(x, y).0;
        image::Rgba([p[3], p[3], p[3], p[0]])
    });
    swz.save(d.join("s.png")).unwrap();
    let enc = |args: &[&str], out: &str| {
        let mut a = vec!["-format", "bc7", "-quiet", "-dds", "-output_file", out];
        a.extend_from_slice(args);
        assert!(run(&d, &a).status.success(), "{a:?}");
        blocks(&d.join(out))
    };
    assert_eq!(enc(&["-no_alpha", "a.png"], "1.dds"), enc(&["o.png"], "2.dds"));
    assert_eq!(enc(&["-no_alpha", "-force_alpha", "a.png"], "3.dds"), enc(&["a.png"], "4.dds"));
    // aaar writes alpha from R: -no_alpha has no effect.
    assert_eq!(enc(&["-no_alpha", "-swizzle", "aaar", "a.png"], "5.dds"), enc(&["s.png"], "6.dds"));
}

/// A file name that is not valid Unicode: `x<invalid>y` + `suffix` (Unix: byte 0xFF; Windows: an unpaired surrogate),
/// plus the U+FFFD form a lossy conversion would give.
#[cfg(any(unix, windows))]
fn non_unicode_name(suffix: &str) -> (std::ffi::OsString, String) {
    #[cfg(unix)]
    let name = {
        use std::os::unix::ffi::OsStringExt;
        let mut b = vec![b'x', 0xFF, b'y'];
        b.extend_from_slice(suffix.as_bytes());
        std::ffi::OsString::from_vec(b)
    };
    #[cfg(windows)]
    let name = {
        use std::os::windows::ffi::OsStringExt;
        let mut w = vec![u16::from(b'x'), 0xD800, u16::from(b'y')];
        w.extend(suffix.encode_utf16());
        std::ffi::OsString::from_wide(&w)
    };
    assert!(name.to_str().is_none());
    (name, format!("x\u{FFFD}y{suffix}"))
}

/// Creates an empty file at `path` (a non-Unicode name), or returns false when the file system refuses such names:
/// macOS APFS fails with EILSEQ (errno 92 on Apple targets only; Linux EILSEQ is 84). The test then returns early
/// (passes with a note), so the test count stays the same on every OS.
#[cfg(any(unix, windows))]
fn create_non_unicode_or_skip(path: &Path) -> bool {
    match std::fs::File::create(path) {
        Ok(_) => true,
        Err(e) if cfg!(target_vendor = "apple") && e.raw_os_error() == Some(92) => {
            eprintln!("SKIPPED: this file system rejects non-UTF-8 file names ({e})");
            false
        }
        Err(e) => panic!("cannot create {}: {e}", path.display()),
    }
}

/// Review 2026-11-24 (P2): the default output name keeps an input name that is not valid Unicode exactly (it was
/// converted lossily, so the file was written under a U+FFFD name); basisu's cut at the last '.' is unchanged.
#[cfg(any(unix, windows))]
#[test]
fn default_output_name_keeps_non_unicode_input() {
    let d = out_dir("non_unicode");
    let (name, _) = non_unicode_name(".v1.png");
    if !create_non_unicode_or_skip(&d.join(&name)) {
        return;
    }
    rgba(8, 8).save(d.join(&name)).unwrap();
    let o = exe().current_dir(&d).args(["-format", "bc7", "-dds"]).arg(&name).output().unwrap();
    assert!(o.status.success(), "{}", stderr(&o));
    let (want, lossy) = non_unicode_name(".v1.dds");
    assert!(d.join(&want).is_file(), "{:?}", listing(&d));
    assert!(!d.join(lossy).exists(), "lossy name written");
}
