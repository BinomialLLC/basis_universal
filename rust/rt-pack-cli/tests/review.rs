// review.rs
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

//! End-to-end tests added after the code reviews: every input format loads, the format comes from the extension only,
//! channel counts and 16-bit inputs, the size limit, `-no_alpha` swizzles, write failures, empty values and a closed
//! stdout. Every image is generated here (with `image`'s encoders); none is added to the repo.

use std::io::Cursor;
use std::path::{Path, PathBuf};
use std::process::{Command, Output, Stdio};

use image::{DynamicImage, ImageFormat};

fn exe() -> Command {
    Command::new(env!("CARGO_BIN_EXE_rt-pack"))
}

/// A fresh directory under the target dir (never removed by the test; the target dir is disposable).
fn out_dir(tag: &str) -> PathBuf {
    let d = Path::new(env!("CARGO_TARGET_TMPDIR")).join(format!("rtpack_review_{tag}_{}", std::process::id()));
    std::fs::create_dir_all(&d).unwrap();
    d
}

fn run(dir: &Path, args: &[&str]) -> Output {
    exe().current_dir(dir).args(args).output().unwrap()
}

fn stdout(o: &Output) -> String {
    String::from_utf8_lossy(&o.stdout).into_owned()
}

fn stderr(o: &Output) -> String {
    String::from_utf8_lossy(&o.stderr).into_owned()
}

fn byte(n: u32) -> u8 {
    n.to_le_bytes()[0]
}

/// A deterministic RGBA test image.
fn rgba(w: u32, h: u32) -> image::RgbaImage {
    image::RgbaImage::from_fn(w, h, |x, y| {
        image::Rgba([byte(x * 37 + y), byte(y * 11 + 3), byte(x ^ y), byte(x * 5 + y * 9)])
    })
}

fn encoded(img: &DynamicImage, fmt: ImageFormat) -> Vec<u8> {
    let mut v = Vec::new();
    img.write_to(&mut Cursor::new(&mut v), fmt).unwrap();
    v
}

/// The BC7 blocks of a `.dds` file.
fn dds_blocks(path: &Path) -> Vec<u8> {
    std::fs::read(path).unwrap()[148..].to_vec()
}

/// Packs `input` to `<out>.dds` (BC7) with extra args; returns the blocks.
fn pack(d: &Path, input: &str, out: &str, extra: &[&str]) -> Vec<u8> {
    let mut a = vec!["-format", "bc7", "-quiet", "-dds", "-output_file", out];
    a.extend_from_slice(extra);
    a.push(input);
    let o = run(d, &a);
    assert!(o.status.success(), "{a:?}: {}", stderr(&o));
    dds_blocks(&d.join(out))
}

#[test]
fn every_format_loads() {
    let d = out_dir("formats");
    let img = DynamicImage::ImageRgba8(rgba(13, 7));
    let rgb = DynamicImage::ImageRgb8(img.to_rgb8());
    for (name, src, fmt) in [
        ("a.qoi", &img, ImageFormat::Qoi),
        ("a.tga", &img, ImageFormat::Tga),
        ("a.bmp", &img, ImageFormat::Bmp),
        ("a.jpg", &rgb, ImageFormat::Jpeg),
        ("a.webp", &img, ImageFormat::WebP),
        ("a.png", &img, ImageFormat::Png),
    ] {
        std::fs::write(d.join(name), encoded(src, fmt)).unwrap();
        let out = format!("{name}.dds");
        let blocks = pack(&d, name, &out, &[]);
        assert_eq!(blocks.len(), 4 * 2 * 16, "{name}");
    }
    // Lossless formats give the same blocks as the PNG.
    let png = dds_blocks(&d.join("a.png.dds"));
    for name in ["a.qoi", "a.tga", "a.bmp", "a.webp"] {
        assert_eq!(dds_blocks(&d.join(format!("{name}.dds"))), png, "{name}");
    }
}

#[test]
fn format_from_the_extension_only() {
    let d = out_dir("ext");
    let img = DynamicImage::ImageRgba8(rgba(8, 8));
    let png = encoded(&img, ImageFormat::Png);
    // A PNG named .jpg is decoded as JPEG (no sniffing): an error, no output.
    std::fs::write(d.join("png.jpg"), &png).unwrap();
    let o = run(&d, &["-format", "bc7", "-output_file", "x.dds", "png.jpg"]);
    assert_eq!(o.status.code(), Some(1));
    assert!(stderr(&o).starts_with("ERROR: Failed loading image \"png.jpg\" ("), "{}", stderr(&o));
    assert!(!d.join("x.dds").exists());
    // Upper-case extensions and .jfif.
    std::fs::write(d.join("UP.PNG"), &png).unwrap();
    let a = pack(&d, "UP.PNG", "up.dds", &[]);
    std::fs::write(d.join("lower.png"), &png).unwrap();
    assert_eq!(a, pack(&d, "lower.png", "lower.dds", &[]));
    let jpg = encoded(&DynamicImage::ImageRgb8(img.to_rgb8()), ImageFormat::Jpeg);
    std::fs::write(d.join("a.jfif"), &jpg).unwrap();
    std::fs::write(d.join("a.JPEG"), &jpg).unwrap();
    assert_eq!(pack(&d, "a.jfif", "j1.dds", &[]), pack(&d, "a.JPEG", "j2.dds", &[]));
}

#[test]
fn channel_counts_and_16_bit() {
    let d = out_dir("channels");
    let base = rgba(9, 6);
    let cases: Vec<(&str, DynamicImage)> = vec![
        ("l8.png", DynamicImage::ImageLuma8(DynamicImage::ImageRgba8(base.clone()).to_luma8())),
        ("la8.png", DynamicImage::ImageLumaA8(DynamicImage::ImageRgba8(base.clone()).to_luma_alpha8())),
        ("rgb8.png", DynamicImage::ImageRgb8(DynamicImage::ImageRgba8(base.clone()).to_rgb8())),
        ("rgba16.png", DynamicImage::ImageRgba16(DynamicImage::ImageRgba8(base.clone()).to_rgba16())),
        ("l16.png", DynamicImage::ImageLuma16(DynamicImage::ImageRgba8(base.clone()).to_luma16())),
    ];
    for (name, img) in &cases {
        std::fs::write(d.join(name), encoded(img, ImageFormat::Png)).unwrap();
        // The same pixels as RGBA8, by image's stock conversion: the blocks must match.
        let as_rgba = name.replace(".png", "_rgba.png");
        std::fs::write(d.join(&as_rgba), encoded(&DynamicImage::ImageRgba8(img.to_rgba8()), ImageFormat::Png)).unwrap();
        assert_eq!(
            pack(&d, name, &format!("{name}.dds"), &[]),
            pack(&d, &as_rgba, &format!("{as_rgba}.dds"), &[]),
            "{name}"
        );
    }
}

#[test]
fn size_limit() {
    let d = out_dir("size");
    std::fs::write(
        d.join("ok.png"),
        encoded(&DynamicImage::ImageLuma8(image::GrayImage::new(16384, 4)), ImageFormat::Png),
    )
    .unwrap();
    let blocks = pack(&d, "ok.png", "ok.dds", &[]);
    assert_eq!(blocks.len(), 4096 * 16);
    std::fs::write(
        d.join("tall.png"),
        encoded(&DynamicImage::ImageLuma8(image::GrayImage::new(4, 16385)), ImageFormat::Png),
    )
    .unwrap();
    let o = run(&d, &["-format", "bc7", "-output_file", "t.dds", "tall.png"]);
    assert_eq!(o.status.code(), Some(1));
    assert!(stderr(&o).starts_with("ERROR: Failed loading image \"tall.png\" ("), "{}", stderr(&o));
    assert!(!d.join("t.dds").exists());
}

#[test]
fn no_alpha_with_swizzles() {
    let d = out_dir("noalpha");
    let img = rgba(9, 9);
    img.save(d.join("a.png")).unwrap();
    // -swizzle rgaa writes alpha from A: -no_alpha applies after it (alpha 255), so the result is (r, g, a, 255).
    let rgaa = image::RgbaImage::from_fn(9, 9, |x, y| {
        let p = img.get_pixel(x, y).0;
        image::Rgba([p[0], p[1], p[3], 255])
    });
    rgaa.save(d.join("rgaa_ref.png")).unwrap();
    assert_eq!(pack(&d, "a.png", "1.dds", &["-no_alpha", "-swizzle", "rgaa"]), pack(&d, "rgaa_ref.png", "2.dds", &[]));
    // -separate_rg_to_color_alpha (rrrg) writes alpha from G: -no_alpha has no effect.
    let rrrg = image::RgbaImage::from_fn(9, 9, |x, y| {
        let p = img.get_pixel(x, y).0;
        image::Rgba([p[0], p[0], p[0], p[1]])
    });
    rrrg.save(d.join("rrrg_ref.png")).unwrap();
    assert_eq!(
        pack(&d, "a.png", "3.dds", &["-no_alpha", "-separate_rg_to_color_alpha"]),
        pack(&d, "rrrg_ref.png", "4.dds", &[])
    );
}

#[test]
fn write_failures_leave_nothing() {
    let d = out_dir("writefail");
    rgba(8, 8).save(d.join("in.png")).unwrap();
    // Read-only destination: an error, the file is unchanged, no temporary file.
    std::fs::write(d.join("ro.dds"), b"keep").unwrap();
    let mut perm = std::fs::metadata(d.join("ro.dds")).unwrap().permissions();
    perm.set_readonly(true);
    std::fs::set_permissions(d.join("ro.dds"), perm).unwrap();
    let o = run(&d, &["-format", "bc7", "-output_file", "ro.dds", "in.png"]);
    assert_eq!(o.status.code(), Some(1));
    assert!(stderr(&o).starts_with("ERROR: Failed writing output file \"ro.dds\""), "{}", stderr(&o));
    assert_eq!(std::fs::read(d.join("ro.dds")).unwrap(), b"keep");
    // A directory as the destination: an error, the directory is untouched.
    std::fs::create_dir_all(d.join("adir.dds")).unwrap();
    let o = run(&d, &["-format", "bc7", "-output_file", "adir.dds", "in.png"]);
    assert_eq!(o.status.code(), Some(1));
    assert!(d.join("adir.dds").is_dir());
    // A missing directory in the output path.
    let o = run(&d, &["-format", "bc7", "-output_file", "nodir/x.dds", "in.png"]);
    assert_eq!(o.status.code(), Some(1));
    let names: Vec<String> =
        std::fs::read_dir(&d).unwrap().map(|e| e.unwrap().file_name().to_string_lossy().into_owned()).collect();
    assert!(names.iter().all(|n| !n.contains(".tmp-")), "{names:?}");
}

#[test]
fn empty_values_are_not_given() {
    let d = out_dir("empty");
    rgba(8, 8).save(d.join("e.png")).unwrap();
    let o = run(&d, &["-format", "", "-output_file", "", "-output_path", "", "e.png"]);
    assert!(o.status.success(), "{}", stderr(&o));
    assert!(stdout(&o).contains("Warning: no -format specified; defaulting to BC7"));
    assert!(d.join("e.ktx2").exists(), "the default name");
}

/// A closed stdout (`rt-pack ... | head -c 5`): no panic, exit 0, the file is still written (C printf behaviour).
#[test]
fn closed_stdout() {
    let d = out_dir("pipe");
    rgba(8, 8).save(d.join("p.png")).unwrap();
    for args in [&["-format", "bc7", "-output_file", "p.dds", "p.png"][..], &["-help"][..]] {
        let mut child = exe().current_dir(&d).args(args).stdout(Stdio::piped()).stderr(Stdio::piped()).spawn().unwrap();
        drop(child.stdout.take()); // the reader goes away before (or while) the tool prints
        let o = child.wait_with_output().unwrap();
        assert!(!stderr(&o).contains("panicked"), "{args:?}: {}", stderr(&o));
        assert_eq!(o.status.code(), Some(0), "{args:?}");
    }
    assert!(d.join("p.dds").exists());
}
