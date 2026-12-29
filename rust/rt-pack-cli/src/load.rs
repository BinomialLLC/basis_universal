// load.rs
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

//! Image loading via the stock `image` crate loaders, as-is. This module never parses or inspects the bytes of the
//! input file itself; it delegates directly to `image`:
//!
//! * the format comes from the file NAME's extension, like basisu's `load_image()`: `.png`, `.jpg .jpeg .jfif`,
//!   `.webp`, `.tga`, `.qoi`, plus `.bmp` (which basisu can't read), matched explicitly and passed to
//!   `ImageReader::with_format` (no content sniffing);
//! * `image::Limits`: at most 16384 x 16384 (basisu's `BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION`) and about 3 GiB of
//!   decoder allocations; `image` enforces them;
//! * a panic inside the library is caught (`catch_unwind` around the decode only) and becomes an error like any other
//!   decode failure (image 0.25.9's TGA decoder has one, see the tests): no output is written.
//!
//! Loader differences from basisu (which decodes with Wuffs) are expected: which files are accepted or rejected, and
//! some pixels (lossy JPEG / WebP, 16-bit samples, PNG colour keys, TGA variants, ...).

use std::ffi::OsStr;
use std::io::Cursor;
use std::panic::{AssertUnwindSafe, catch_unwind};
use std::sync::{Mutex, PoisonError};

use image::{ImageFormat, ImageReader, Limits};

use crate::pixels::{Raster, to_raster};

/// basisu's largest supported texture side (`basist::BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION`), as `image::Limits`.
pub const MAX_DIMENSION: u32 = 16384;

/// The decoder allocation limit (about 3 GiB: a 16384 x 16384 16-bit RGBA image is 2 GiB).
pub const MAX_ALLOC: u64 = 3 << 30;

/// The input formats, chosen by the file name's extension.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum InputFormat {
    /// `.png`.
    Png,
    /// `.jpg`, `.jpeg`, `.jfif`.
    Jpeg,
    /// `.webp`.
    WebP,
    /// `.tga`.
    Tga,
    /// `.qoi`.
    Qoi,
    /// `.bmp` (basisu can't read BMP).
    Bmp,
}

impl InputFormat {
    /// The `image` format.
    fn image_format(self) -> ImageFormat {
        match self {
            Self::Png => ImageFormat::Png,
            Self::Jpeg => ImageFormat::Jpeg,
            Self::WebP => ImageFormat::WebP,
            Self::Tga => ImageFormat::Tga,
            Self::Qoi => ImageFormat::Qoi,
            Self::Bmp => ImageFormat::Bmp,
        }
    }
}

/// basisu's `string_get_extension()` on a file NAME: the text after the last '.' ("" if the last '.' is in a directory
/// name or there is none). Both separators count on Windows, only '/' elsewhere.
#[must_use]
pub fn basisu_extension(name: &str) -> &str {
    let sep = if cfg!(windows) { name.rfind(['\\', '/']) } else { name.rfind('/') };
    match (name.rfind('.'), sep) {
        (Some(dot), Some(sep)) if dot <= sep => "",
        (Some(dot), _) => name.get(dot + 1..).unwrap_or(""),
        (None, _) => "",
    }
}

/// The format for an input file name, by extension (module docs). `None`: not an image type rt-pack reads.
#[must_use]
pub fn format_for(name: &OsStr) -> Option<InputFormat> {
    let lossy = name.to_string_lossy();
    let ext = basisu_extension(&lossy).to_ascii_lowercase();
    Some(match ext.as_str() {
        "png" => InputFormat::Png,
        "jpg" | "jpeg" | "jfif" => InputFormat::Jpeg,
        "webp" => InputFormat::WebP,
        "tga" => InputFormat::Tga,
        "qoi" => InputFormat::Qoi,
        "bmp" => InputFormat::Bmp,
        _ => return None,
    })
}

/// Serializes [`decode`]'s swap of the process-global panic hook.
static HOOK_LOCK: Mutex<()> = Mutex::new(());

/// Decodes the bytes of an image file with `image` (module docs).
///
/// # Errors
/// `image`'s error message (malformed data, over the limits, ...), or a note that the library panicked.
pub fn decode(bytes: &[u8], format: InputFormat) -> Result<Raster, String> {
    let mut reader = ImageReader::with_format(Cursor::new(bytes), format.image_format());
    let mut limits = Limits::default();
    limits.max_image_width = Some(MAX_DIMENSION);
    limits.max_image_height = Some(MAX_DIMENSION);
    limits.max_alloc = Some(MAX_ALLOC);
    reader.limits(limits);
    // Only the decode call runs under catch_unwind. The default panic hook would print the panic to stderr first; it
    // is replaced for this call only (rt-pack decodes on its main thread, before any other thread exists). The hook is
    // process-global, so the whole swap + decode + restore holds HOOK_LOCK: concurrent callers (the unit tests run in
    // parallel) would otherwise restore each other's no-op hook and lose the original (review 2026-11-24). A poisoned
    // lock is still usable (it guards no data), so this never panics.
    let result = {
        let _guard = HOOK_LOCK.lock().unwrap_or_else(PoisonError::into_inner);
        let hook = std::panic::take_hook();
        std::panic::set_hook(Box::new(|_| {}));
        let result = catch_unwind(AssertUnwindSafe(move || reader.decode()));
        std::panic::set_hook(hook);
        result
    };
    match result {
        Ok(Ok(img)) => Ok(to_raster(img)),
        Ok(Err(e)) => Err(e.to_string()),
        Err(_) => Err("the image decoder panicked".to_owned()),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn extensions_like_basisu() {
        assert_eq!(basisu_extension("a.b/c.PNG"), "PNG");
        assert_eq!(basisu_extension("a.b/c"), "");
        assert_eq!(basisu_extension("c."), "");
        assert_eq!(basisu_extension(".png"), "png");
        assert_eq!(basisu_extension("x.tar.qoi"), "qoi");
        assert_eq!(format_for(OsStr::new("x.JFIF")), Some(InputFormat::Jpeg));
        assert_eq!(format_for(OsStr::new("x.bmp")), Some(InputFormat::Bmp));
        assert_eq!(format_for(OsStr::new("x.apng")), None);
        assert_eq!(format_for(OsStr::new("x.gif")), None);
        assert_eq!(format_for(OsStr::new("x")), None);
    }

    #[test]
    fn limits_and_truncation() {
        let mut png = Vec::new();
        image::GrayImage::new(3, 2).write_to(&mut Cursor::new(&mut png), ImageFormat::Png).unwrap();
        let r = decode(&png, InputFormat::Png).unwrap();
        assert_eq!((r.width, r.height, r.num_comps, r.data.len()), (3, 2, 1, 6));
        // Every truncation either errors or loads the full image; never a panic.
        for n in 0..png.len() {
            if let Ok(r) = decode(&png[..n], InputFormat::Png) {
                assert_eq!(r.data.len(), 6);
            }
        }
        let mut big = Vec::new();
        image::GrayImage::new(MAX_DIMENSION + 1, 1).write_to(&mut Cursor::new(&mut big), ImageFormat::Png).unwrap();
        assert!(decode(&big, InputFormat::Png).is_err(), "over image::Limits");
    }

    /// image 0.25.9's TGA decoder panics on a true-colour 32 bpp file with a 24-bit colour map: caught, a clean error.
    /// The 34 bytes are built here field by field (a file found by agent E's fuzzing). A tripwire: when `image` is bumped
    /// and fixes the panic, this test fails and must be changed to expect `image`'s own error (still no panic).
    #[test]
    fn tga_decoder_panic_is_an_error() {
        let mut t = vec![
            0x00, // ID length
            0x01, // colour map type: present
            0x02, // image type: uncompressed true-colour
        ];
        t.extend_from_slice(&0x7800u16.to_le_bytes()); // colour map first entry index
        t.extend_from_slice(&3u16.to_le_bytes()); // colour map length
        t.push(24); // colour map entry size: 24 bits
        t.extend_from_slice(&[0, 0, 0, 0]); // x / y origin
        t.extend_from_slice(&4u16.to_le_bytes()); // width
        t.extend_from_slice(&0x0800u16.to_le_bytes()); // height
        t.extend_from_slice(&[32, 0]); // 32 bits per pixel, descriptor 0
        t.extend_from_slice(&[
            0x00, 0xFF, 0x00, 0xFF, 0x00, 0x00, 0x00, 0x40, 0x01, 0x03, 0x04, 0x02, 0x04, 0x03, 0x02, 0x02,
        ]);
        assert_eq!(t.len(), 34);
        let r = decode(&t, InputFormat::Tga);
        assert_eq!(r.err().as_deref(), Some("the image decoder panicked"));
    }

    /// The 34-byte TGA file of `tga_decoder_panic_is_an_error`, rebuilt for the race test.
    fn panicking_tga() -> Vec<u8> {
        let mut t = vec![0x00, 0x01, 0x02];
        t.extend_from_slice(&0x7800u16.to_le_bytes());
        t.extend_from_slice(&3u16.to_le_bytes());
        t.push(24);
        t.extend_from_slice(&[0, 0, 0, 0]);
        t.extend_from_slice(&4u16.to_le_bytes());
        t.extend_from_slice(&0x0800u16.to_le_bytes());
        t.extend_from_slice(&[32, 0]);
        t.extend_from_slice(&[
            0x00, 0xFF, 0x00, 0xFF, 0x00, 0x00, 0x00, 0x40, 0x01, 0x03, 0x04, 0x02, 0x04, 0x03, 0x02, 0x02,
        ]);
        t
    }

    /// Review 2026-11-24 (P2): `decode` swaps the process-global panic hook. Without `HOOK_LOCK`, 8 threads decoding at
    /// once restored each other's no-op hook and lost the caller's (192 of 200 rounds in the review's experiment). Each
    /// round here installs a counting hook, runs 8 concurrent decodes (half of them panic inside `image`), then checks
    /// that the counting hook is still the one installed.
    #[test]
    fn concurrent_decodes_keep_the_panic_hook() {
        use std::sync::atomic::{AtomicUsize, Ordering};
        static HITS: AtomicUsize = AtomicUsize::new(0);
        let tga = panicking_tga();
        let mut png = Vec::new();
        image::GrayImage::new(3, 2).write_to(&mut Cursor::new(&mut png), ImageFormat::Png).unwrap();
        let mut lost = 0;
        for _ in 0..100 {
            // Install the counting hook under the lock, so another test's decode cannot restore over it.
            let original = {
                let _g = HOOK_LOCK.lock().unwrap_or_else(PoisonError::into_inner);
                let original = std::panic::take_hook();
                std::panic::set_hook(Box::new(|_| {
                    HITS.fetch_add(1, Ordering::SeqCst);
                }));
                original
            };
            std::thread::scope(|s| {
                for i in 0..8 {
                    let (tga, png) = (&tga, &png);
                    s.spawn(move || {
                        if i % 2 == 0 {
                            assert!(decode(tga, InputFormat::Tga).is_err());
                        } else {
                            assert!(decode(png, InputFormat::Png).is_ok());
                        }
                    });
                }
            });
            // Probe: a panic now must reach the counting hook. Then put the original hook back.
            let _g = HOOK_LOCK.lock().unwrap_or_else(PoisonError::into_inner);
            let before = HITS.load(Ordering::SeqCst);
            let _ = catch_unwind(|| panic!("hook probe"));
            if HITS.load(Ordering::SeqCst) == before {
                lost += 1;
            }
            std::panic::set_hook(original);
        }
        assert_eq!(lost, 0, "the panic hook was lost in {lost} of 100 rounds");
    }
}
