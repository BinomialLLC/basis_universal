// pixels.rs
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

//! The decoded image as the 8-bit `num_comps` raster `rt_encode::encode_image()` takes, using `image`'s stock
//! conversions only (using the stock Rust image loaders as-is; differences from basisu's loader are
//! expected and not our problem):
//!
//! * gray, gray+alpha, RGB, RGBA (8- or 16-bit): 1 / 2 / 3 / 4 components, through `into_luma8()`,
//!   `into_luma_alpha8()`, `into_rgb8()`, `into_rgba8()` (`rt-encode` expands them to RGBA: g,g,g,255; g,g,g,a;
//!   r,g,b,255);
//! * any other colour type: `into_rgba8()`.
//!
//! No colour management (`image` applies none here, and basisu ignores ICC profiles too).

use image::{ColorType, DynamicImage};

/// An 8-bit raster: `width * height * num_comps` bytes, tight rows, top row first.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Raster {
    /// Width in pixels.
    pub width: u32,
    /// Height in pixels.
    pub height: u32,
    /// 1 (gray), 2 (gray, alpha), 3 (RGB) or 4 (RGBA).
    pub num_comps: u32,
    /// The pixels.
    pub data: Vec<u8>,
}

impl Raster {
    /// Bytes per row; `None` if it doesn't fit `usize` (32-bit targets).
    #[must_use]
    pub fn row_bytes(&self) -> Option<usize> {
        usize::try_from(self.width).ok()?.checked_mul(usize::try_from(self.num_comps).ok()?)
    }

    /// Whether any pixel's alpha is below 255 (basisu's `image::has_alpha()`; gray and RGB images have none).
    #[must_use]
    pub fn has_alpha(&self) -> bool {
        match self.num_comps {
            2 => self.data.chunks_exact(2).any(|p| p.last() != Some(&255)),
            4 => self.data.chunks_exact(4).any(|p| p.last() != Some(&255)),
            _ => false,
        }
    }

    /// Flips the image vertically in place (`-y_flip`; basisu's `image::flip_y()`): rows are swapped pairwise, no copy
    /// of the image.
    pub fn flip_y(&mut self) {
        let Some(row) = self.row_bytes().filter(|&r| r > 0) else {
            return;
        };
        let rows = self.data.len() / row;
        for i in 0..rows / 2 {
            let j = rows - 1 - i;
            // i < j: the top row is in the first half of the split, the bottom row starts the second.
            let (top, bottom) = self.data.split_at_mut(j * row);
            if let (Some(a), Some(b)) = (top.get_mut(i * row..(i + 1) * row), bottom.get_mut(..row)) {
                a.swap_with_slice(b);
            }
        }
    }

    /// Turns the raster into RGBA in place with `swizzle` applied and alpha forced to 255 (`-no_alpha` in effect:
    /// `basisu_pack` swizzles first, then sets alpha). The buffer grows to 4 bytes per pixel and is
    /// expanded from the end, so only one image buffer is alive. The RGBA expansion is `rt-encode`'s (gray g,g,g,255;
    /// gray+alpha g,g,g,a; RGB r,g,b,255).
    ///
    /// # Errors
    /// The RGBA size doesn't fit `usize` (32-bit targets), or the allocation fails.
    pub fn make_rgba_swizzled_opaque(&mut self, swizzle: [u8; 4]) -> Result<(), String> {
        let n = usize::try_from(self.num_comps).unwrap_or(0).clamp(1, 4);
        let pixels = self.data.len() / n;
        let total = pixels.checked_mul(4).ok_or("the image is too large for this platform")?;
        self.data.try_reserve_exact(total.saturating_sub(self.data.len())).map_err(|e| e.to_string())?;
        self.data.resize(total, 0);
        // Back to front: pixel p's source (at p * n) is never overwritten before it is read, as p * 4 >= p * n.
        for p in (0..pixels).rev() {
            let src = self.data.get(p * n..p * n + n).map_or([0, 0, 0, 255], expand);
            if let Some(dst) = self.data.get_mut(p * 4..p * 4 + 4) {
                for (d, &s) in dst.iter_mut().zip(&swizzle[..3]) {
                    *d = src.get(usize::from(s)).copied().unwrap_or(0);
                }
                if let Some(a) = dst.get_mut(3) {
                    *a = 255;
                }
            }
        }
        self.num_comps = 4;
        Ok(())
    }
}

/// One pixel of 1-4 components to RGBA (gray g,g,g,255; gray+alpha g,g,g,a; RGB r,g,b,255; RGBA as is).
fn expand(px: &[u8]) -> [u8; 4] {
    match *px {
        [g] => [g, g, g, 255],
        [g, a] => [g, g, g, a],
        [r, g, b] => [r, g, b, 255],
        [r, g, b, a, ..] => [r, g, b, a],
        [] => [0, 0, 0, 255],
    }
}

/// Converts a decoded image to a [`Raster`] with `image`'s stock conversions (module docs).
#[must_use]
pub fn to_raster(img: DynamicImage) -> Raster {
    let (width, height) = (img.width(), img.height());
    let (num_comps, data) = match img.color() {
        ColorType::L8 | ColorType::L16 => (1, img.into_luma8().into_raw()),
        ColorType::La8 | ColorType::La16 => (2, img.into_luma_alpha8().into_raw()),
        ColorType::Rgb8 | ColorType::Rgb16 => (3, img.into_rgb8().into_raw()),
        _ => (4, img.into_rgba8().into_raw()),
    };
    Raster { width, height, num_comps, data }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn conversions() {
        let la = image::ImageBuffer::<image::LumaA<u8>, _>::from_raw(1, 1, vec![7, 9]).unwrap();
        let r = to_raster(DynamicImage::ImageLumaA8(la));
        assert_eq!((r.num_comps, &r.data[..]), (2, &[7u8, 9][..]));
        let mut a = r.clone();
        a.make_rgba_swizzled_opaque([0, 1, 2, 3]).unwrap();
        assert_eq!((a.num_comps, a.data), (4, vec![7, 7, 7, 255]));
        let mut b = r.clone();
        b.make_rgba_swizzled_opaque([3, 3, 3, 0]).unwrap();
        assert_eq!(b.data, vec![9, 9, 9, 255]);
        // RGB, several pixels, a swizzle that reads every channel: the in-place expansion from the back.
        let mut c = Raster { width: 3, height: 1, num_comps: 3, data: vec![1, 2, 3, 4, 5, 6, 7, 8, 9] };
        c.make_rgba_swizzled_opaque([2, 1, 0, 3]).unwrap();
        assert_eq!(c.data, vec![3, 2, 1, 255, 6, 5, 4, 255, 9, 8, 7, 255]);
        // 16-bit and float images: image's own conversion.
        let g16 = image::ImageBuffer::<image::Luma<u16>, _>::from_raw(1, 1, vec![0x1280]).unwrap();
        let want = DynamicImage::ImageLuma16(g16.clone()).into_luma8().into_raw();
        assert_eq!(to_raster(DynamicImage::ImageLuma16(g16)).data, want);
        let r = to_raster(DynamicImage::ImageRgb32F(image::Rgb32FImage::new(2, 1)));
        assert_eq!((r.num_comps, r.data.len()), (4, 8));
    }

    #[test]
    fn flip() {
        let mut r = Raster { width: 2, height: 3, num_comps: 1, data: vec![1, 2, 3, 4, 5, 6] };
        r.flip_y();
        assert_eq!(r.data, vec![5, 6, 3, 4, 1, 2]);
        let mut r = Raster { width: 1, height: 4, num_comps: 2, data: vec![1, 1, 2, 2, 3, 3, 4, 4] };
        r.flip_y();
        assert_eq!(r.data, vec![4, 4, 3, 3, 2, 2, 1, 1]);
        let mut r = Raster { width: 3, height: 1, num_comps: 1, data: vec![1, 2, 3] };
        r.flip_y();
        assert_eq!(r.data, vec![1, 2, 3]);
    }
}
