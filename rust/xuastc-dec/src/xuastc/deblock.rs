// deblock.rs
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

//! The XUASTC LDR / ASTC LDR CPU deblocking filter on RGBA8 images, its threaded (banded) form, and the policy that
//! decides whether a transcode deblocks.
//!
//! Port of `transcoder/basisu_transcoder.cpp`:
//! * the filter: `deblock_block_region_interior`, `xuastc_deblock_filter` (the live one; the
//!   "adaptive" variant is `#if 0` and NOT ported);
//! * banding / threading: `xuastc_deblock_filter_band_task`, `xuastc_deblock_filter_banded`,
//!   `xuastc_deblock_filter_parallel`;
//! * policy: `xuastc_astc_ldr_deblock_policy`, `xuastc_astc_ldr_is_astc_passthrough`,
//!   `basis_will_deblock`, `ktx2_resolve_deblock_flags` (`resolve_deblock_flags_from_key`, shared by the C++ `.basis`
//!   and KTX2 paths), `ktx2_transcoder::will_deblock`.
//!
//! # The filter (exact arithmetic, all integer)
//!
//! The image is cut into filter tiles of `fbw` x `fbh` pixels (the ASTC block size) starting at (0, 0); the last tile
//! column / row may be partial (the C++ clips its writes with `set_clipped`). The filter is a pure map from the source
//! to a new image: every output pixel depends only on source pixels (reads use `get_clamped`, i.e. coordinates
//! clamped to the image, so the image border replicates its edge pixels). Per channel (R, G, B and A alike), for an
//! output pixel at tile-relative position (ox, oy):
//! * tile corner (ox in {0, fbw-1} and oy in {0, fbh-1}): the 5-tap cross `(L + 2C + R + U + D + 3) / 6`;
//! * top / bottom tile row (other ox): the vertical 3-tap `(U + C + D + 1) / 3`;
//! * left / right tile column (other oy): the horizontal 3-tap `(L + C + R + 1) / 3`;
//! * tile interior: a copy of the source pixel.
//!
//! In a partial tile only the positions that exist are written, so e.g. the last image column of a partial tile
//! column is "interior" (copied) unless it is the tile's first column.
//!
//! PORTING NOTE (invariant): deblock the padded block-grid image, then crop (next paragraph); never deblock the
//! cropped image.
//!
//! **Decoders must deblock the PADDED block-grid image, then crop.** The transcoder decodes every block into an image of
//! `(bw * num_blocks_x) x (bh * num_blocks_y)` pixels (whole blocks, `basisu_transcoder.cpp`), deblocks that whole
//! image, and only then copies out the top-left KTX2 width x height region. Deblocking an already cropped image gives
//! different pixels whenever a crop edge is the first column / row of a tile (width % bw == 1 or height % bh == 1: that
//! pixel's 3-tap reads the clamped neighbour instead of the padded block's pixel).
//! Use [`DeblockGeometry::from_block_grid`] on the decode path; [`DeblockGeometry::new`] is the generic filter on any
//! image size (as the C++ filter function itself accepts).
//!
//! **The corner tap is written with floats in the C++** (`(int)((float)sum * (1.0f / 6.0f) + 0.5f)`, then
//! `min(255, ..)`; "computed at float precision to more closely match the GPU shader", `basisu_transcoder.cpp`). For every possible
//! sum (0..=1530) that equals the integer `(sum + 3) / 6` in any evaluation mode (unfused f32 multiply then add, FMA,
//! or exact real arithmetic), so this port uses the integer form; the unit test
//! `corner_tap_matches_cpp_float_formula` checks all 1531 sums against the unfused and the fused f32 formulas.
//!
//! # Threading
//!
//! Every tile writes only its own rectangle, so tile rows can be split into bands filtered independently, in any order
//! and on any thread, with byte-identical output ([`xuastc_deblock_filter_banded_into`]). The band size the C++ picks
//! for a job pool of N threads is [`deblock_block_rows_per_band`]; [`xuastc_deblock_filter_parallel_into`] uses it.
//! Threads come from [`std::thread::scope`]; if the OS refuses a thread, the calling thread does the remaining bands
//! (same output).
//!
//! PORTING NOTE: threading is optional; serial filtering is the reference and gives the same bytes.
//!
//! # API
//!
//! One function per C++ filter function, each writing into a caller-provided destination like the C++ (which writes
//! into its `target_img`): [`xuastc_deblock_filter_into`] (serial), [`xuastc_deblock_filter_band_task`] (one band),
//! [`xuastc_deblock_filter_banded_into`] (explicit band size) and [`xuastc_deblock_filter_parallel_into`] (the C++
//! job-pool band rule). The destination is `width * height * 4` bytes ([`DeblockGeometry::image_bytes`]).
//!
//! Nothing here panics on any input: bad parameters are [`DeblockError`]s; nothing here allocates the image (the caller
//! owns the destination).

use crate::ErrorKind;
use std::fmt;
use std::sync::Mutex;

/// Decode flags (a C++ `basist::basisu_decode_flags` bit set; only the two deblocking bits matter here).
pub type DecodeFlags = u32;

/// Disable CPU deblocking (wins over [`DECODE_FLAGS_FORCE_DEBLOCK_FILTERING`]).
///
/// C++: `basist::cDecodeFlagsNoDeblockFiltering` (`basisu_transcoder.h`).
pub const DECODE_FLAGS_NO_DEBLOCK_FILTERING: DecodeFlags = 128;

/// Always deblock (every block size).
///
/// C++: `basist::cDecodeFlagsForceDeblockFiltering` (`basisu_transcoder.h`).
pub const DECODE_FLAGS_FORCE_DEBLOCK_FILTERING: DecodeFlags = 512;

/// Without a container (the C++ low-level transcoder, which has no `DeblockFilterID` key; C++ .basis and KTX2 files
/// follow their key) and without a deblocking flag, block sizes with at least this many texels (10x8 and larger) deblock.
///
/// C++: `basist::BASISU_DEBLOCKING_BLOCK_SIZE_THRESHOLD` (`basisu_transcoder.h`).
pub const BASISU_DEBLOCKING_BLOCK_SIZE_THRESHOLD: u32 = 80;

/// Minimum filter tiles per band when the parallel filter splits the image (default build value; the C++ macro can be
/// overridden at build time, the harness uses the default).
///
/// C++: `BASISU_XUASTC_LDR_MIN_DEBLOCK_BLOCKS_PER_BAND` (`basisu_transcoder.h`).
pub const BASISU_XUASTC_LDR_MIN_DEBLOCK_BLOCKS_PER_BAND: u32 = 256;

/// Minimum filter tile rows per band of the parallel filter.
///
/// C++: the local `XUASTC_DEBLOCK_MIN_BLOCK_ROWS_PER_BAND` of `xuastc_deblock_filter_parallel` (`basisu_transcoder.cpp`).
pub const XUASTC_DEBLOCK_MIN_BLOCK_ROWS_PER_BAND: u32 = 2;

/// Most threads the banded / parallel filters use (helper threads + the calling thread). Not a C++ constant as such:
/// the C++ band rule caps its thread count at 1024 (`min(total_threads, 1024)`, `basisu_transcoder.cpp`); the port caps the threads it
/// spawns the same way.
pub const MAX_DEBLOCK_THREADS: u32 = 1024;

/// Smallest filter tile width / height. C++: `BASIST_ASSERT(fbw >= 3)` / `(fbh >= 3)` in
/// `deblock_block_region_interior` (`basisu_transcoder.cpp`); the transcoder only ever passes ASTC block sizes (4..=12).
pub const MIN_FILTER_BLOCK_DIM: u32 = 3;

/// Largest filter tile width / height accepted by this port (not a C++ constant). The C++ computes the tile counts as
/// `(width + fbw - 1) / fbw` in 32 bits, which wraps for absurd tile sizes near 2^32; capping the tile size keeps the
/// port's results identical to the C++ for every accepted input.
pub const MAX_FILTER_BLOCK_DIM: u32 = 65535;

/// Largest image width / height accepted (not a C++ constant): the C++ addresses pixels with `int` coordinates
/// (`vector2D::get_clamped(int, int)`), so it is only defined up to `i32::MAX`.
pub const MAX_IMAGE_DIM: u32 = i32::MAX as u32;

/// An invalid deblocking request.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[non_exhaustive]
pub enum DeblockError {
    /// The filter tile size is outside [`MIN_FILTER_BLOCK_DIM`]..=[`MAX_FILTER_BLOCK_DIM`] (C++: Debug assert).
    InvalidFilterBlockSize {
        /// Requested tile width.
        fbw: u32,
        /// Requested tile height.
        fbh: u32,
    },
    /// The image is larger than [`MAX_IMAGE_DIM`] in a dimension, or its RGBA8 size does not fit in `usize`.
    ImageTooLarge {
        /// Image width.
        width: u32,
        /// Image height.
        height: u32,
    },
    /// The source slice is not `width * height * 4` bytes.
    SrcLength {
        /// Required length.
        expected: usize,
        /// Actual length.
        actual: usize,
    },
    /// The destination slice (whole image or band) has the wrong length.
    DstLength {
        /// Required length.
        expected: usize,
        /// Actual length.
        actual: usize,
    },
    /// A band's tile row range is empty or outside the image ([`xuastc_deblock_filter_band_task`]).
    InvalidBand {
        /// First tile row.
        by_begin: u32,
        /// One past the last tile row.
        by_end: u32,
        /// Tile rows in the image.
        num_blocks_y: u32,
    },
}

impl fmt::Display for DeblockError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match *self {
            Self::InvalidFilterBlockSize { fbw, fbh } => write!(
                f,
                "invalid deblocking filter block size {fbw}x{fbh} (each dimension must be {MIN_FILTER_BLOCK_DIM}..={MAX_FILTER_BLOCK_DIM})"
            ),
            Self::ImageTooLarge { width, height } => write!(f, "image {width}x{height} is too large to deblock"),
            Self::SrcLength { expected, actual } => {
                write!(f, "deblock source is {actual} bytes, expected {expected} (width * height * 4)")
            }
            Self::DstLength { expected, actual } => {
                write!(f, "deblock destination is {actual} bytes, expected {expected}")
            }
            Self::InvalidBand { by_begin, by_end, num_blocks_y } => {
                write!(f, "invalid deblock band: tile rows {by_begin}..{by_end} of {num_blocks_y}")
            }
        }
    }
}

impl std::error::Error for DeblockError {}

impl DeblockError {
    /// The error's category: [`ErrorKind::LimitExceeded`] for [`DeblockError::ImageTooLarge`], else
    /// [`ErrorKind::InvalidArgument`] (wrong geometry or buffer sizes: the caller's mistake; the image decoder never
    /// passes them).
    #[must_use]
    pub fn kind(&self) -> ErrorKind {
        match self {
            Self::ImageTooLarge { .. } => ErrorKind::LimitExceeded,
            Self::InvalidFilterBlockSize { .. }
            | Self::SrcLength { .. }
            | Self::DstLength { .. }
            | Self::InvalidBand { .. } => ErrorKind::InvalidArgument,
        }
    }
}

/// A validated filter request: image size, filter tile size and the derived tile counts.
///
/// Not a C++ type: it bundles the `fbw`, `fbh` and `src_img` dimensions every C++ filter function takes, validated
/// once. `width` or `height` may be 0 (an empty image: nothing to filter).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct DeblockGeometry {
    width: u32,
    height: u32,
    fbw: u32,
    fbh: u32,
    num_blocks_x: u32,
    num_blocks_y: u32,
    /// `width * 4` (bytes per row).
    row_bytes: usize,
    /// `width * height * 4`.
    image_bytes: usize,
}

impl DeblockGeometry {
    /// Validates an RGBA8 image of `width` x `height` pixels filtered with `fbw` x `fbh` tiles (the ASTC block size).
    ///
    /// This is the generic filter request (any image size, partial tiles allowed). A decoder deblocking a decoded
    /// level must NOT pass the KTX2 (cropped) width and height here: use [`Self::from_block_grid`] with the padded
    /// block grid and crop after filtering (module docs, `basisu_transcoder.cpp`).
    ///
    /// # Errors
    /// [`DeblockError::InvalidFilterBlockSize`] for a tile dimension outside
    /// [`MIN_FILTER_BLOCK_DIM`]..=[`MAX_FILTER_BLOCK_DIM`]; [`DeblockError::ImageTooLarge`] for a dimension above
    /// [`MAX_IMAGE_DIM`] or a byte size that does not fit in `usize`.
    pub fn new(width: u32, height: u32, fbw: u32, fbh: u32) -> Result<Self, DeblockError> {
        let dims_ok = |d: u32| (MIN_FILTER_BLOCK_DIM..=MAX_FILTER_BLOCK_DIM).contains(&d);
        if !dims_ok(fbw) || !dims_ok(fbh) {
            return Err(DeblockError::InvalidFilterBlockSize { fbw, fbh });
        }
        let too_large = DeblockError::ImageTooLarge { width, height };
        if width > MAX_IMAGE_DIM || height > MAX_IMAGE_DIM {
            return Err(too_large);
        }
        let w = usize::try_from(width).map_err(|_| too_large)?;
        let h = usize::try_from(height).map_err(|_| too_large)?;
        let row_bytes = w.checked_mul(4).ok_or(too_large)?;
        let image_bytes = row_bytes.checked_mul(h).ok_or(too_large)?;
        // C++: (width + fbw - 1) / fbw (basisu_transcoder.cpp); no wrap here because width <= i32::MAX and fbw <= 65535.
        Ok(Self {
            width,
            height,
            fbw,
            fbh,
            num_blocks_x: width.div_ceil(fbw),
            num_blocks_y: height.div_ceil(fbh),
            row_bytes,
            image_bytes,
        })
    }

    /// The request for a decoded level: the padded block-grid image of `num_blocks_x` x `num_blocks_y` blocks of
    /// `block_width` x `block_height` pixels, i.e. `(block_width * num_blocks_x) x (block_height * num_blocks_y)`, which
    /// is exactly what the C++ decode path allocates and deblocks (`temp_image`, `basisu_transcoder.cpp`) before cropping
    /// to the KTX2 dimensions. Every tile is then whole.
    ///
    /// # Errors
    /// As [`Self::new`]; [`DeblockError::ImageTooLarge`] also when a padded dimension overflows u32 (the reported
    /// width / height then saturate at `u32::MAX`).
    pub fn from_block_grid(
        num_blocks_x: u32,
        num_blocks_y: u32,
        block_width: u32,
        block_height: u32,
    ) -> Result<Self, DeblockError> {
        let w = num_blocks_x.checked_mul(block_width);
        let h = num_blocks_y.checked_mul(block_height);
        match (w, h) {
            (Some(w), Some(h)) => Self::new(w, h, block_width, block_height),
            _ => Err(DeblockError::ImageTooLarge { width: w.unwrap_or(u32::MAX), height: h.unwrap_or(u32::MAX) }),
        }
    }

    /// Image width in pixels.
    #[must_use]
    pub fn width(&self) -> u32 {
        self.width
    }

    /// Image height in pixels.
    #[must_use]
    pub fn height(&self) -> u32 {
        self.height
    }

    /// Filter tile width (`fbw`).
    #[must_use]
    pub fn fbw(&self) -> u32 {
        self.fbw
    }

    /// Filter tile height (`fbh`).
    #[must_use]
    pub fn fbh(&self) -> u32 {
        self.fbh
    }

    /// Filter tiles per row: `ceil(width / fbw)` (C++ `num_blocks_x`, `basisu_transcoder.cpp`).
    #[must_use]
    pub fn num_blocks_x(&self) -> u32 {
        self.num_blocks_x
    }

    /// Filter tile rows: `ceil(height / fbh)` (C++ `num_blocks_y`, `basisu_transcoder.cpp`).
    #[must_use]
    pub fn num_blocks_y(&self) -> u32 {
        self.num_blocks_y
    }

    /// Bytes of the whole RGBA8 image (`width * height * 4`).
    #[must_use]
    pub fn image_bytes(&self) -> usize {
        self.image_bytes
    }

    /// Pixel rows `[y0, y1)` covered by the tile rows `[by_begin, by_end)`, clipped to the image.
    fn band_pixel_rows(&self, by_begin: u32, by_end: u32) -> (u32, u32) {
        let clip = |by: u32| u32::try_from(u64::from(by) * u64::from(self.fbh)).unwrap_or(u32::MAX).min(self.height);
        (clip(by_begin), clip(by_end))
    }

    /// Bytes of the pixel rows `[y0, y1)` (`y0 <= y1 <= height`, so this cannot overflow: it is <= `image_bytes`).
    fn rows_bytes(&self, y0: u32, y1: u32) -> usize {
        usize::try_from(y1.saturating_sub(y0)).map_or(0, |n| n.saturating_mul(self.row_bytes))
    }
}

/// The corner 5-tap result for one channel: `(sum + 3) / 6` with `sum = L + 2C + R + U + D` (0..=1530).
///
/// C++: the `BASISU_CORNER` macro of `deblock_block_region_interior` (`basisu_transcoder.cpp`), which computes
/// `minimum<int>(255, fast_roundf_pos_int((float)sum * (1.0f / 6.0f)))` (`fast_roundf_pos_int(x)` = `(int)(x + 0.5f)`,
/// `basisu_transcoder.cpp`). Identical for every sum 0..=1530 (exhaustive unit test); the `min(255)` never triggers
/// (`(1530 + 3) / 6 = 255`) but is kept like the C++.
#[inline]
fn corner_tap(sum: u32) -> u8 {
    // (sum + 3) / 6 <= 255 for sum <= 1530; the min makes the narrowing obviously lossless.
    u8::try_from(((sum + 3) / 6).min(255)).unwrap_or(u8::MAX)
}

/// The edge 3-tap result for one channel: `(a + b + c + 1) / 3` (C++: `basisu_transcoder.cpp`).
#[inline]
fn edge_tap(a: u8, b: u8, c: u8) -> u8 {
    let s = u32::from(a) + u32::from(b) + u32::from(c) + 1;
    // <= (765 + 1) / 3 = 255.
    u8::try_from(s / 3).unwrap_or(u8::MAX)
}

/// One RGBA8 pixel.
type Px = [u8; 4];

/// Read access to the source image with clamped coordinates (C++ `vector2D::get_clamped`, `basisu_containers.h`).
struct Src<'a> {
    pixels: &'a [u8],
    width: usize,
    height: usize,
}

impl Src<'_> {
    /// The pixel at `(x, y)`; the caller passes in-image coordinates (`x < width`, `y < height`).
    #[inline]
    fn at(&self, x: usize, y: usize) -> Px {
        debug_assert!(x < self.width && y < self.height);
        let i = (y * self.width + x) * 4;
        // In range by construction (x < width, y < height, len = width * height * 4); never fails.
        self.pixels.get(i..i + 4).and_then(|s| <Px>::try_from(s).ok()).unwrap_or_default()
    }

    /// Left neighbour of an in-image `x`, clamped (`get_clamped(x - 1, ..)`).
    #[inline]
    fn left(x: usize) -> usize {
        x.saturating_sub(1)
    }

    /// Right neighbour of an in-image `x`, clamped (`get_clamped(x + 1, ..)`).
    #[inline]
    fn right(&self, x: usize) -> usize {
        (x + 1).min(self.width - 1)
    }

    /// Lower neighbour of an in-image `y`, clamped (`get_clamped(.., y + 1)`).
    #[inline]
    fn down(&self, y: usize) -> usize {
        (y + 1).min(self.height - 1)
    }
}

/// Write access to a band of the destination image: pixel rows `[y0, y0 + rows)` of a `width`-pixel image (C++
/// `dst_tile.set_clipped`; out-of-image writes are skipped by the callers, so every write here is in the band).
struct Dst<'a> {
    pixels: &'a mut [u8],
    width: usize,
    y0: usize,
}

impl Dst<'_> {
    #[inline]
    fn put(&mut self, x: usize, y: usize, p: Px) {
        debug_assert!(y >= self.y0);
        let i = ((y - self.y0) * self.width + x) * 4;
        if let Some(d) = self.pixels.get_mut(i..i + 4) {
            d.copy_from_slice(&p);
        } else {
            debug_assert!(false, "deblock write outside its band");
        }
    }

    /// The destination bytes of pixels `[x0, x1)` of row `y`.
    #[inline]
    fn row_mut(&mut self, x0: usize, x1: usize, y: usize) -> Option<&mut [u8]> {
        let base = (y.checked_sub(self.y0)?) * self.width;
        self.pixels.get_mut((base + x0) * 4..(base + x1) * 4)
    }
}

/// Filters one tile with its top-left pixel at (`bx`, `by`) (pixel coordinates, inside the image) from `src` into
/// `dst`, writing only the tile pixels that lie inside the image.
///
/// C++: `deblock_block_region_interior` (`basisu_transcoder.cpp`), always called with `dst_x = bx`, `dst_y = by`. The C++ also
/// computes the corner / edge values of positions outside the image and then drops them in `set_clipped`; this port
/// skips them (they are pure functions of `src`, so the written pixels are identical). Same order as the C++: 4
/// corners, top and bottom rows, left and right columns, interior copy (the order does not matter: every tile pixel is
/// written exactly once and only `src` is read).
fn deblock_block_region_interior(fbw: usize, fbh: usize, src: &Src<'_>, bx: usize, by: usize, dst: &mut Dst<'_>) {
    debug_assert!(bx < src.width && by < src.height && fbw >= 3 && fbh >= 3);
    let (w, h) = (src.width, src.height);
    let x_left = bx;
    let x_right = bx + fbw - 1;
    let y_top = by;
    let y_bottom = by + fbh - 1;

    // --- Four corners (basisu_transcoder.cpp): the 5-tap cross, integer form of the C++ float expression (corner_tap).
    let corner = |dst: &mut Dst<'_>, sx: usize, sy: usize| {
        if sx >= w || sy >= h {
            return; // set_clipped drops it
        }
        let h_l = src.at(Src::left(sx), sy);
        let h_c = src.at(sx, sy);
        let h_r = src.at(src.right(sx), sy);
        let v_u = src.at(sx, sy.saturating_sub(1));
        let v_d = src.at(sx, src.down(sy));
        let mut out = [0u8; 4];
        for (c, o) in out.iter_mut().enumerate() {
            let at = |p: &Px| u32::from(p.get(c).copied().unwrap_or(0));
            *o = corner_tap(at(&h_l) + 2 * at(&h_c) + at(&h_r) + at(&v_u) + at(&v_d));
        }
        dst.put(sx, sy, out);
    };
    corner(dst, x_left, y_top);
    corner(dst, x_right, y_top);
    corner(dst, x_left, y_bottom);
    corner(dst, x_right, y_bottom);

    let tap3 = |a: &Px, b: &Px, c: &Px| -> Px {
        let mut out = [0u8; 4];
        for (i, o) in out.iter_mut().enumerate() {
            let g = |p: &Px| p.get(i).copied().unwrap_or(0);
            *o = edge_tap(g(a), g(b), g(c));
        }
        out
    };

    // --- Top and bottom rows, columns strictly between the corners (basisu_transcoder.cpp): vertical 3-tap (U, C, D).
    // C++: for (sy = y_top; sy <= y_bottom; sy += fbh - 1), i.e. exactly y_top and y_bottom.
    let x_end = x_right.min(w); // columns x_left + 1 .. x_end (exclusive) exist
    for sy in [y_top, y_bottom] {
        if sy >= h {
            continue;
        }
        let (uy, dy) = (sy.saturating_sub(1), src.down(sy));
        for sx in (x_left + 1)..x_end {
            let out = tap3(&src.at(sx, uy), &src.at(sx, sy), &src.at(sx, dy));
            dst.put(sx, sy, out);
        }
    }

    // --- Left and right columns, rows strictly between the corners (basisu_transcoder.cpp): horizontal 3-tap (L, C, R).
    let y_end = y_bottom.min(h); // rows y_top + 1 .. y_end (exclusive) exist
    for sx in [x_left, x_right] {
        if sx >= w {
            continue;
        }
        let (lx, rx) = (Src::left(sx), src.right(sx));
        for sy in (y_top + 1)..y_end {
            let out = tap3(&src.at(lx, sy), &src.at(sx, sy), &src.at(rx, sy));
            dst.put(sx, sy, out);
        }
    }

    // --- Interior: a copy of the source (basisu_transcoder.cpp; the C++ fast memcpy path and its clipped slow path write the
    // same in-image pixels).
    if x_end > x_left + 1 {
        for sy in (y_top + 1)..y_end {
            let s0 = (sy * w + x_left + 1) * 4;
            let s1 = (sy * w + x_end) * 4;
            if let (Some(s), Some(d)) = (src.pixels.get(s0..s1), dst.row_mut(x_left + 1, x_end, sy)) {
                d.copy_from_slice(s);
            } else {
                debug_assert!(false, "deblock interior copy out of range");
            }
        }
    }
}

/// Filters the tile rows `[by_begin, by_end)` of a validated request into `dst_band` (exactly those tile rows' pixel
/// rows, clipped to the image). Infallible: the callers have validated everything.
///
/// C++: the loop of `xuastc_deblock_filter_band_task` (`basisu_transcoder.cpp`) / `xuastc_deblock_filter` .
fn filter_band(g: &DeblockGeometry, src: &[u8], by_begin: u32, by_end: u32, dst_band: &mut [u8]) {
    if g.width == 0 || g.height == 0 {
        return;
    }
    let (y0, _) = g.band_pixel_rows(by_begin, by_end);
    // Lossless: all values are <= i32::MAX (checked in DeblockGeometry::new) or <= 65535.
    let as_usize = |v: u32| usize::try_from(v).unwrap_or(usize::MAX);
    let (fbw, fbh) = (as_usize(g.fbw), as_usize(g.fbh));
    let src = Src { pixels: src, width: as_usize(g.width), height: as_usize(g.height) };
    let mut dst = Dst { pixels: dst_band, width: src.width, y0: as_usize(y0) };
    for by in by_begin..by_end {
        let py = as_usize(by) * fbh; // < height: by < num_blocks_y
        for bx in 0..g.num_blocks_x {
            let px = as_usize(bx) * fbw; // < width
            deblock_block_region_interior(fbw, fbh, &src, px, py, &mut dst);
        }
    }
}

fn check_src(g: &DeblockGeometry, src: &[u8]) -> Result<(), DeblockError> {
    if src.len() == g.image_bytes {
        Ok(())
    } else {
        Err(DeblockError::SrcLength { expected: g.image_bytes, actual: src.len() })
    }
}

fn check_dst(g: &DeblockGeometry, dst: &[u8]) -> Result<(), DeblockError> {
    if dst.len() == g.image_bytes {
        Ok(())
    } else {
        Err(DeblockError::DstLength { expected: g.image_bytes, actual: dst.len() })
    }
}

/// Deblocks the RGBA8 image `src` into `dst` (both `width * height * 4` bytes, row-major, R G B A), serially.
///
/// C++: `xuastc_deblock_filter` (`basisu_transcoder.cpp`). The C++ filters into a new image and swaps it into `target_img`, so its
/// in-place call (`src_img == target_img`) behaves like this out-of-place form.
///
/// # Errors
/// [`DeblockError::SrcLength`] / [`DeblockError::DstLength`] for wrongly sized slices.
pub fn xuastc_deblock_filter_into(g: &DeblockGeometry, src: &[u8], dst: &mut [u8]) -> Result<(), DeblockError> {
    check_src(g, src)?;
    check_dst(g, dst)?;
    filter_band(g, src, 0, g.num_blocks_y, dst);
    Ok(())
}

/// Filters one band, the tile rows `[by_begin, by_end)`, of the image `src` into `dst_band`, which holds exactly the
/// pixel rows of those tile rows clipped to the image (`min(by_end * fbh, height) - by_begin * fbh` rows of
/// `width * 4` bytes). Bands that together cover every tile row once give the [`xuastc_deblock_filter_into`] image.
///
/// C++: `xuastc_deblock_filter_band_task` (`basisu_transcoder.cpp`), with the band given as a tile row range instead of a band index.
///
/// # Errors
/// [`DeblockError::SrcLength`]; [`DeblockError::InvalidBand`] if `by_begin >= by_end` or `by_end > num_blocks_y`;
/// [`DeblockError::DstLength`] if `dst_band` is not the band's size.
pub fn xuastc_deblock_filter_band_task(
    g: &DeblockGeometry,
    src: &[u8],
    by_begin: u32,
    by_end: u32,
    dst_band: &mut [u8],
) -> Result<(), DeblockError> {
    check_src(g, src)?;
    if by_begin >= by_end || by_end > g.num_blocks_y {
        return Err(DeblockError::InvalidBand { by_begin, by_end, num_blocks_y: g.num_blocks_y });
    }
    let (y0, y1) = g.band_pixel_rows(by_begin, by_end);
    let expected = g.rows_bytes(y0, y1);
    if dst_band.len() != expected {
        return Err(DeblockError::DstLength { expected, actual: dst_band.len() });
    }
    filter_band(g, src, by_begin, by_end, dst_band);
    Ok(())
}

/// Deblocks `src` into `dst` in bands of `block_rows_per_band` tile rows (the last band may have fewer), running the
/// bands on up to `num_threads` threads (the calling thread included; `num_threads <= 1` runs them in order on the
/// calling thread; capped at [`MAX_DEBLOCK_THREADS`], like the C++ band rule's `min(total_threads, 1024)`).
/// Byte-identical to [`xuastc_deblock_filter_into`] for every band size and thread count.
///
/// C++: `xuastc_deblock_filter_banded` (`basisu_transcoder.cpp`) + `astc_ldr_t::run_tasks` ; the job pool becomes
/// [`std::thread::scope`]. `block_rows_per_band == 0` is treated as 1, like the C++ release build (Debug: assert).
///
/// # Errors
/// [`DeblockError::SrcLength`] / [`DeblockError::DstLength`].
pub fn xuastc_deblock_filter_banded_into(
    g: &DeblockGeometry,
    src: &[u8],
    dst: &mut [u8],
    num_threads: u32,
    block_rows_per_band: u32,
) -> Result<(), DeblockError> {
    check_src(g, src)?;
    check_dst(g, dst)?;
    if g.image_bytes == 0 {
        return Ok(());
    }
    let rows_per_band = block_rows_per_band.max(1); // C++: basisu::maximum<uint32_t>(block_rows_per_band, 1)
    let num_bands = g.num_blocks_y.div_ceil(rows_per_band);
    // Pixel rows per band, clipped to the image (so the product cannot overflow); chunks_mut then yields exactly the
    // bands' clipped row ranges, in band order. band_bytes > 0: width, height and fbh are all >= 1 here.
    let (_, band_rows) = g.band_pixel_rows(0, rows_per_band);
    let band_bytes = g.rows_bytes(0, band_rows).max(1);
    let band_range = |band: u32| {
        let by_begin = band.saturating_mul(rows_per_band);
        (by_begin, by_begin.saturating_add(rows_per_band).min(g.num_blocks_y))
    };
    let bands = dst.chunks_mut(band_bytes).zip(0..num_bands);

    if num_threads <= 1 || num_bands <= 1 {
        // C++ run_tasks: no pool or one thread -> the tasks run inline, in order.
        for (chunk, band) in bands {
            let (b0, b1) = band_range(band);
            filter_band(g, src, b0, b1, chunk);
        }
        return Ok(());
    }

    // Workers take the next band from a shared iterator (disjoint &mut chunks: no unsafe, no data races).
    let work = Mutex::new(bands);
    let worker = || {
        loop {
            // A poisoned lock cannot happen (nothing panics while holding it); recover the guard anyway.
            let next = match work.lock() {
                Ok(mut it) => it.next(),
                Err(poisoned) => poisoned.into_inner().next(),
            };
            let Some((chunk, band)) = next else { break };
            let (b0, b1) = band_range(band);
            filter_band(g, src, b0, b1, chunk);
        }
    };
    // num_threads >= 2 and num_bands >= 2 here, so helpers >= 1.
    let helpers = num_threads.min(MAX_DEBLOCK_THREADS).min(num_bands) - 1;
    std::thread::scope(|s| {
        for _ in 0..helpers {
            // If the OS refuses a thread, the threads started so far and the calling thread finish the bands.
            if std::thread::Builder::new().spawn_scoped(s, worker).is_err() {
                break;
            }
        }
        worker();
    });
    Ok(())
}

/// The band size (tile rows per band) the C++ parallel filter uses with a job pool of `total_threads` threads, or
/// `None` when it runs the serial filter instead (`total_threads <= 1`, or a single band).
///
/// C++: the band computation of `xuastc_deblock_filter_parallel` (`basisu_transcoder.cpp`): about 4 bands per thread
/// (`min(total_threads, 1024) * 4` target bands), each at least [`BASISU_XUASTC_LDR_MIN_DEBLOCK_BLOCKS_PER_BAND`] tiles
/// (converted to rows in 64 bits, clamped to the image's rows) and at least
/// [`XUASTC_DEBLOCK_MIN_BLOCK_ROWS_PER_BAND`] rows.
#[must_use]
pub fn deblock_block_rows_per_band(g: &DeblockGeometry, total_threads: u32) -> Option<u32> {
    if total_threads <= 1 {
        return None;
    }
    let num_blocks_x = g.num_blocks_x;
    let num_blocks_y = g.num_blocks_y;
    let target_num_bands = total_threads.min(1024) * 4;
    let min_block_rows = (u64::from(BASISU_XUASTC_LDR_MIN_DEBLOCK_BLOCKS_PER_BAND) + u64::from(num_blocks_x) - 1)
        / u64::from(num_blocks_x.max(1));
    let clamped_min_rows = u32::try_from(min_block_rows.min(u64::from(num_blocks_y))).unwrap_or(num_blocks_y);
    // C++: (num_blocks_y + target_num_bands - 1) / target_num_bands in u32; num_blocks_y <= i32::MAX, target <= 4096,
    // so the sum cannot wrap.
    let block_rows_per_band =
        num_blocks_y.div_ceil(target_num_bands).max(clamped_min_rows).max(XUASTC_DEBLOCK_MIN_BLOCK_ROWS_PER_BAND);
    if block_rows_per_band >= num_blocks_y { None } else { Some(block_rows_per_band) }
}

/// Deblocks `src` into `dst` like the C++ job-pool path with `total_threads` threads: banded with
/// [`deblock_block_rows_per_band`], or serial when that says so. Byte-identical to [`xuastc_deblock_filter_into`].
///
/// C++: `xuastc_deblock_filter_parallel` (`basisu_transcoder.cpp`); `total_threads` is the pool's `get_total_threads()` (0 or 1 = no
/// pool).
///
/// # Errors
/// [`DeblockError::SrcLength`] / [`DeblockError::DstLength`].
pub fn xuastc_deblock_filter_parallel_into(
    g: &DeblockGeometry,
    src: &[u8],
    dst: &mut [u8],
    total_threads: u32,
) -> Result<(), DeblockError> {
    match deblock_block_rows_per_band(g, total_threads) {
        None => xuastc_deblock_filter_into(g, src, dst),
        Some(rows) => xuastc_deblock_filter_banded_into(g, src, dst, total_threads, rows),
    }
}

// ------------------------------------------------------------------------------------------------------------------
// Policy
// ------------------------------------------------------------------------------------------------------------------

/// Does the low-level transcoder (.basis files, or KTX2 after [`ktx2_resolve_deblock_flags`]) deblock a source with
/// `src_block_width` x `src_block_height` blocks? [`DECODE_FLAGS_NO_DEBLOCK_FILTERING`] wins, then
/// [`DECODE_FLAGS_FORCE_DEBLOCK_FILTERING`], else blocks of at least [`BASISU_DEBLOCKING_BLOCK_SIZE_THRESHOLD`] texels
/// (10x8 and larger) deblock. ASTC passthroughs ignore this ([`xuastc_astc_ldr_is_astc_passthrough`]).
///
/// C++: `xuastc_astc_ldr_deblock_policy` (`basisu_transcoder.cpp`).
#[must_use]
pub fn xuastc_astc_ldr_deblock_policy(src_block_width: u32, src_block_height: u32, decode_flags: DecodeFlags) -> bool {
    if decode_flags & DECODE_FLAGS_NO_DEBLOCK_FILTERING != 0 {
        return false;
    }
    // C++ multiplies in u32; ASTC block sizes are <= 12x12, wrapping_mul keeps the C++ result for any input.
    (decode_flags & DECODE_FLAGS_FORCE_DEBLOCK_FILTERING != 0)
        || src_block_width.wrapping_mul(src_block_height) >= BASISU_DEBLOCKING_BLOCK_SIZE_THRESHOLD
}

/// For an ASTC LDR target: is the transcode a passthrough of the source's blocks (never deblocked) rather than a
/// decode and 4x4 re-encode? Every ASTC target is a passthrough except ASTC LDR 4x4 from `NxN` (N > 4) sources, and
/// ASTC LDR 4x4 from 4x4 sources when deblocking.
///
/// C++: `xuastc_astc_ldr_is_astc_passthrough` (`basisu_transcoder.cpp`).
#[must_use]
pub fn xuastc_astc_ldr_is_astc_passthrough(
    dst_is_astc: bool,
    dst_is_astc_4x4: bool,
    src_block_width: u32,
    src_block_height: u32,
    deblock_filtering: bool,
) -> bool {
    let astc_4x4_reencode = dst_is_astc_4x4 && ((src_block_width != 4) || (src_block_height != 4) || deblock_filtering);
    dst_is_astc && !astc_4x4_reencode
}

/// The output kind of a transcode, as far as the deblocking decision is concerned (C++: the `transcoder_texture_format`
/// argument, of which only "is ASTC" and "is `cTFASTC_LDR_4x4_RGBA`" matter).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum DeblockTarget {
    /// Any non-ASTC target: uncompressed RGBA8 (`cTFRGBA32`, the xuastc-dec RGBA8 output), BC7, ETC, ...
    NonAstc,
    /// ASTC LDR 4x4 (`cTFASTC_LDR_4x4_RGBA`): the native passthrough of a 4x4 source, a 4x4 re-encode of a larger one.
    AstcLdr4x4,
    /// Any other ASTC LDR target (`cTFASTC_LDR_5x4_RGBA` .. `12x12`); only the source's own block size is supported,
    /// a passthrough (the xuastc-dec ASTC output for sources larger than 4x4).
    AstcLdrOther,
}

impl DeblockTarget {
    /// C++ `basis_is_transcoder_texture_format_astc(fmt)`, `fmt == cTFASTC_LDR_4x4_RGBA`.
    fn astc_flags(self) -> (bool, bool) {
        match self {
            Self::NonAstc => (false, false),
            Self::AstcLdr4x4 => (true, true),
            Self::AstcLdrOther => (true, false),
        }
    }
}

/// Will a transcode of an XUASTC LDR / ASTC LDR source with `src_block_width` x `src_block_height` blocks to `target`
/// deblock, under the low-level policy (.basis files, or KTX2 flags already resolved)?
///
/// C++: `basis_will_deblock` (`basisu_transcoder.cpp`) after its format checks (`basis_is_format_supported`, source is XUASTC LDR /
/// ASTC LDR), which the caller is responsible for here.
#[must_use]
pub fn basis_will_deblock(
    target: DeblockTarget,
    src_block_width: u32,
    src_block_height: u32,
    decode_flags: DecodeFlags,
) -> bool {
    let deblock_filtering = xuastc_astc_ldr_deblock_policy(src_block_width, src_block_height, decode_flags);
    let (dst_is_astc, dst_is_astc_4x4) = target.astc_flags();
    if xuastc_astc_ldr_is_astc_passthrough(
        dst_is_astc,
        dst_is_astc_4x4,
        src_block_width,
        src_block_height,
        deblock_filtering,
    ) {
        return false;
    }
    deblock_filtering
}

/// KTX2: turns the file's deblocking filter index into a deblocking flag when the caller passed neither
/// [`DECODE_FLAGS_FORCE_DEBLOCK_FILTERING`] nor [`DECODE_FLAGS_NO_DEBLOCK_FILTERING`] (a caller flag always wins).
/// Index >= 1 adds Force, except for a 4x4 source's native ASTC LDR 4x4 output (a passthrough, which only the
/// caller's Force flag turns into a deblocked re-encode); otherwise No is added. So a KTX2 file without the key, or
/// with any other value, is never deblocked by default, even at 12x12.
///
/// `deblocking_filter_index` is the C++ `ktx2_transcoder::get_deblocking_filter_index()`: 1 iff the first
/// `DeblockFilterID` value starts with `'1'` followed by NUL or the end of the value (`basisu_transcoder.cpp`), else 0; the KTX2
/// module computes it. `dst_is_astc_ldr_4x4` replaces the C++ `fmt == cTFASTC_LDR_4x4_RGBA` test.
///
/// C++: `ktx2_resolve_deblock_flags` (`basisu_transcoder.cpp`).
#[must_use]
pub fn ktx2_resolve_deblock_flags(
    decode_flags: DecodeFlags,
    deblocking_filter_index: u32,
    src_block_width: u32,
    src_block_height: u32,
    dst_is_astc_ldr_4x4: bool,
) -> DecodeFlags {
    if decode_flags & (DECODE_FLAGS_FORCE_DEBLOCK_FILTERING | DECODE_FLAGS_NO_DEBLOCK_FILTERING) != 0 {
        return decode_flags;
    }
    let native_4x4_astc = (src_block_width == 4) && (src_block_height == 4) && dst_is_astc_ldr_4x4;
    decode_flags
        | if (deblocking_filter_index >= 1) && !native_4x4_astc {
            DECODE_FLAGS_FORCE_DEBLOCK_FILTERING
        } else {
            DECODE_FLAGS_NO_DEBLOCK_FILTERING
        }
}

/// Will a KTX2 XUASTC LDR / ASTC LDR transcode to `target` deblock? The file's deblocking filter index decides unless
/// the caller passed a deblocking flag ([`ktx2_resolve_deblock_flags`]), then [`basis_will_deblock`].
///
/// For xuastc-dec's two outputs: RGBA8 ([`DeblockTarget::NonAstc`]) deblocks iff a flag forces it or, without flags,
/// the index is 1; the native ASTC blocks ([`DeblockTarget::AstcLdrOther`], or [`DeblockTarget::AstcLdr4x4`] for a 4x4
/// source) are never deblocked, except a 4x4 source with the caller's Force flag (C++: a deblocked 4x4 re-encode).
///
/// C++: `ktx2_transcoder::will_deblock` (`basisu_transcoder.cpp`) for an XUASTC LDR / ASTC LDR file.
#[must_use]
pub fn ktx2_will_deblock(
    target: DeblockTarget,
    src_block_width: u32,
    src_block_height: u32,
    decode_flags: DecodeFlags,
    deblocking_filter_index: u32,
) -> bool {
    let flags = ktx2_resolve_deblock_flags(
        decode_flags,
        deblocking_filter_index,
        src_block_width,
        src_block_height,
        target == DeblockTarget::AstcLdr4x4,
    );
    basis_will_deblock(target, src_block_width, src_block_height, flags)
}

#[cfg(test)]
#[path = "deblock_tests.rs"]
mod tests;
