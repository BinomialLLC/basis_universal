// decoder.rs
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

//! The XUASTC LDR `.ktx2` image decoder: open a file, enumerate its images (level, layer, face), and decode one to
//! physical ASTC blocks or to RGBA8 pixels.
//!
//! This is the port of what `basist::ktx2_transcoder::transcode_image_level` (`basisu_transcoder.cpp`) does for an XUASTC LDR file
//! with two targets:
//! * **ASTC** (`cTFASTC_LDR_<W>x<H>_RGBA`, the source's own block size): the native passthrough. Every block is packed
//!   with the streamlined XUASTC LDR packer (`basist::astc_pack_block_xuastc_ldr()`). The
//!   passthrough is never deblocked (`xuastc_astc_ldr_is_astc_passthrough`, `basisu_transcoder.cpp`). The one C++ case that is not a
//!   passthrough, a 4x4 source with `cDecodeFlagsForceDeblockFiltering` (a deblocked re-encode by an ASTC 4x4 encoder),
//!   is out of scope, so [`Decoder::decode_astc`] takes no deblocking option.
//! * **RGBA8** (`cTFRGBA32`): every block decoded with `astc_helpers::decode_block` in the decode profile the level's
//!   stream header names (sRGB8 or LDR8; `basisu_transcoder.cpp`, the KTX2 DFD is not consulted), written into an image of the padded
//!   block grid, deblocked when the policy says so, and cropped to the level's width x height (`basisu_transcoder.cpp`, then
//!   the `cRGBA32` case of `transcode_4x4_block`, `basisu_transcoder.cpp`). Deblocking follows the file's `DeblockFilterID` by default,
//!   or is forced on / off ([`Deblocking`], the C++ `cDecodeFlagsForceDeblockFiltering` /
//!   `cDecodeFlagsNoDeblockFiltering` decode flags; `basisu_transcoder.cpp` `ktx2_resolve_deblock_flags`).
//!
//! The C++ release build decodes texels with `decode_block_xuastc_ldr`, a faster decoder for XUASTC LDR logical blocks;
//! its Debug build asserts that it equals `decode_block` texel for texel (`basisu_transcoder.cpp`), so `decode_block` (the port in
//! [`crate::astc_helpers`]) gives the same pixels.
//! PORTING NOTE: port `decode_block` for RGBA8. The C++ release fast path (`decode_block_xuastc_ldr`) is optional
//! and must equal it texel for texel.
//!
//! Without deblocking the blocks are written straight into the cropped output; with it the padded image is needed
//! (deblock the padded grid, then crop: [`crate::xuastc::deblock`] module docs) plus the filter's output buffer.
//! The output grows by block rows as blocks are decoded (capped geometric growth), so a hostile header cannot make the
//! decoder reserve memory it never fills. Peak memory is about the output image, twice the padded image when
//! deblocking, and up to twice the output for a multi-stripe level while the stripes' row bands are joined, plus the
//! level's decompressed Zstd side sections (bounded per level by `num_blocks x 1024` bytes for full Zstd, `x 576` for
//! hybrid, like the C++: far below that for valid files, but a hostile file can claim it) and `ruzstd`'s window buffer
//! (at most 128 MiB per frame); every allocation is fallible ([`DecodeError::OutOfMemory`]). The pixel budget
//! ([`DecodeParams::max_pixels`]) is checked before anything is opened.
//!
//! Threading ([`DecodeParams::threads`]: 1 = serial, the default; N > 1; 0 = all CPUs): the stripes of a striped level
//! are decoded on up to N scoped threads, each writing its own row band (C++: `cDecodeFlagsAllowJobPool`), and the
//! deblocking filter runs in bands on up to N threads. The output is identical to a serial decode; for a rejected
//! level with several bad stripes the reported error may differ (`PreparedLevel::decode_with_sinks`).
//!
//! Errors: never a panic on file data. Caller errors (an image index out of range) `debug_assert!` and return an
//! error, like the rest of the crate.

use crate::ErrorKind;
use crate::astc_helpers::{
    AstcError, DECODE_MODE_LDR8, DECODE_MODE_SRGB8, DecodeMode, LogAstcBlock, MAX_BLOCK_DIM, PixelsMut,
    decode_block_quiet, pack_astc_block_xuastc_ldr_internal,
};
use crate::ktx2::{Image, Ktx2, Ktx2Error};
use crate::xuastc::deblock::{
    DECODE_FLAGS_FORCE_DEBLOCK_FILTERING, DECODE_FLAGS_NO_DEBLOCK_FILTERING, DeblockError, DeblockGeometry,
    DeblockTarget, DecodeFlags, ktx2_will_deblock, xuastc_deblock_filter_into, xuastc_deblock_filter_parallel_into,
};
use crate::xuastc::{BlockMeta, BlockSink, ExpectedLayout, LevelInfo, PreparedLevel, StripeRows, XuastcError};
use core::fmt;

#[path = "decoder_bc7.rs"]
mod bc7;
pub use bc7::Bc7Image;

/// How the RGBA8 output is deblocked.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum Deblocking {
    /// The file decides: deblock iff its `DeblockFilterID` key gives filter index 1 ([`Ktx2::deblocking_filter_index`]).
    /// C++: decode flags without either deblocking flag.
    #[default]
    FileDefault,
    /// Always deblock. C++: `cDecodeFlagsForceDeblockFiltering`.
    ForceOn,
    /// Never deblock. C++: `cDecodeFlagsNoDeblockFiltering`.
    ForceOff,
}

impl Deblocking {
    /// The C++ decode flags this choice corresponds to.
    #[must_use]
    pub fn decode_flags(self) -> DecodeFlags {
        match self {
            Self::FileDefault => 0,
            Self::ForceOn => DECODE_FLAGS_FORCE_DEBLOCK_FILTERING,
            Self::ForceOff => DECODE_FLAGS_NO_DEBLOCK_FILTERING,
        }
    }
}

/// Default pixel budget ([`DecodeParams::max_pixels`] = `None`): 16384 x 16384 = 2^28 image pixels (width x height,
/// not padded), the largest level a KTX2 file the C++ accepts can have (`BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION`), so
/// the default rejects no file the C++ decodes, at any block size.
pub const DEFAULT_MAX_PIXELS: u64 = 16384 * 16384;

/// Decode parameters. Build with [`DecodeParams::new`] (or `Default`) and the `with_*` methods.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[non_exhaustive]
pub struct DecodeParams {
    /// RGBA8 deblocking (ignored by the ASTC output, which is never deblocked). Default: [`Deblocking::FileDefault`].
    pub deblocking: Deblocking,
    /// Threads, the same meaning as the CLI's `--threads`: 1 = decode on the calling thread (the default, like the C++
    /// without a job pool); N > 1 = decode the stripes of a striped level on up to N threads (at most one per stripe,
    /// the calling thread included), deblock in bands on up to N threads, and encode the BC7 output
    /// ([`Decoder::decode_bc7`]) in bands of block rows on up to N threads (the calling thread included; if the OS
    /// refuses a thread the others do its share); 0 = all logical CPUs (`std::thread::available_parallelism`). For
    /// deblocking and BC7 encoding, N above [`crate::xuastc::deblock::MAX_DEBLOCK_THREADS`] (1024) acts as 1024. The
    /// output does not depend on it.
    pub threads: u32,
    /// Budget: the most image pixels (width x height) an image may have, checked before the stream is opened or
    /// anything is allocated ([`DecodeError::TooLarge`]); `None` = [`DEFAULT_MAX_PIXELS`]. It bounds the output
    /// (4 bytes per pixel), not all working memory:
    /// * deblocking works on the padded block grid (decoded grid + filtered grid, 8 bytes per padded pixel), so for thin
    ///   or small images working memory can be several times `max_pixels * 4` bytes (about 12x for a 16384 x 1 level
    ///   with 12x12 blocks: 16392 x 12 padded pixels);
    /// * a multi-stripe level peaks at about twice its output while the stripes' row bands are joined;
    /// * a hybrid or full-Zstd level's decompressed Zstd side sections are held at once, bounded per level by
    ///   `num_blocks x 1024` bytes (full Zstd) or `x 576` (hybrid), like the C++ (valid files stay far below it), plus
    ///   `ruzstd`'s window buffer (at most 128 MiB per frame).
    ///
    /// On 32-bit targets the largest images can exceed the address space: e.g. the i686 build returns
    /// [`DecodeError::OutOfMemory`] (an error, no panic; CLI exit code 1) for a 16384 x 16384 12x12 level with
    /// deblocking.
    pub max_pixels: Option<u64>,
    /// BC7 output ([`Decoder::decode_bc7`]) only: the C++ `cDecodeFlagsHighQuality`, i.e. the `bc7f` partially
    /// analytical encoder (`cPackBC7FlagDefaultPartiallyAnalytical`; slower, usually higher quality) instead of the
    /// default `cPackBC7FlagDefault`. Default: off, like the C++.
    pub bc7_high_quality: bool,
    /// BC7 output only: the C++ `cDecodeFlagsBC7ExactOpaqueAlpha` (`cPackBC7FlagExactOpaqueAlpha`): every opaque 4x4
    /// block decodes with alpha 255 exactly (without it, mode 6 blocks of opaque input may decode alpha 254). Default:
    /// off, like the C++.
    pub bc7_exact_opaque_alpha: bool,
}

impl Default for DecodeParams {
    fn default() -> Self {
        Self {
            deblocking: Deblocking::FileDefault,
            threads: 1,
            max_pixels: None,
            bc7_high_quality: false,
            bc7_exact_opaque_alpha: false,
        }
    }
}

impl DecodeParams {
    /// The defaults: file-default deblocking, serial, the default pixel budget.
    #[must_use]
    pub fn new() -> Self {
        Self::default()
    }

    /// Sets [`Self::deblocking`].
    #[must_use]
    pub fn with_deblocking(mut self, deblocking: Deblocking) -> Self {
        self.deblocking = deblocking;
        self
    }

    /// Sets [`Self::threads`].
    #[must_use]
    pub fn with_threads(mut self, threads: u32) -> Self {
        self.threads = threads;
        self
    }

    /// Sets [`Self::max_pixels`].
    #[must_use]
    pub fn with_max_pixels(mut self, max_pixels: Option<u64>) -> Self {
        self.max_pixels = max_pixels;
        self
    }

    /// Sets [`Self::bc7_high_quality`].
    #[must_use]
    pub fn with_bc7_high_quality(mut self, on: bool) -> Self {
        self.bc7_high_quality = on;
        self
    }

    /// Sets [`Self::bc7_exact_opaque_alpha`].
    #[must_use]
    pub fn with_bc7_exact_opaque_alpha(mut self, on: bool) -> Self {
        self.bc7_exact_opaque_alpha = on;
        self
    }

    /// The effective pixel budget.
    #[must_use]
    pub fn pixel_budget(&self) -> u64 {
        self.max_pixels.unwrap_or(DEFAULT_MAX_PIXELS)
    }

    /// The effective thread count (0 resolved to the logical CPU count, at least 1).
    #[must_use]
    pub fn effective_threads(&self) -> u32 {
        if self.threads == 0 {
            std::thread::available_parallelism().map_or(1, |n| u32::try_from(n.get()).unwrap_or(u32::MAX))
        } else {
            self.threads
        }
    }
}

/// Why an image could not be decoded.
#[derive(Debug, Clone, PartialEq)]
#[non_exhaustive]
pub enum DecodeError {
    /// The container was rejected.
    Ktx2(Ktx2Error),
    /// Caller error: the image index is out of range (`debug_assert!` in Debug builds).
    IndexOutOfRange {
        /// Mip level.
        level: u32,
        /// Array layer.
        layer: u32,
        /// Cube face.
        face: u32,
    },
    /// The image's XUASTC LDR stream was rejected (or does not match the container's block size / counts).
    Stream {
        /// Mip level.
        level: u32,
        /// Array layer.
        layer: u32,
        /// Cube face.
        face: u32,
        /// The stream decoder's error.
        err: XuastcError,
    },
    /// A decoded logical block could not be decoded to texels (C++ `decode_block_xuastc_ldr` asserts instead).
    BlockDecode {
        /// Mip level.
        level: u32,
        /// Array layer.
        layer: u32,
        /// Cube face.
        face: u32,
        /// Block column.
        bx: u32,
        /// Block row.
        by: u32,
        /// The texel decoder's error.
        err: AstcError,
    },
    /// A decoded logical block could not be packed to a physical ASTC block.
    BlockPack {
        /// Mip level.
        level: u32,
        /// Array layer.
        layer: u32,
        /// Cube face.
        face: u32,
        /// Block column.
        bx: u32,
        /// Block row.
        by: u32,
        /// The packer's error.
        err: AstcError,
    },
    /// The deblocking filter refused the image (cannot happen for valid block sizes; reported for completeness).
    Deblock(DeblockError),
    /// The image exceeds the caller's pixel budget ([`DecodeParams::max_pixels`]); nothing was allocated or decoded.
    TooLarge {
        /// Image pixels (width x height).
        pixels: u64,
        /// The budget.
        max_pixels: u64,
    },
    /// An output buffer could not be allocated.
    OutOfMemory,
    /// An internal invariant failed (a bug; never expected).
    Internal(&'static str),
}

impl fmt::Display for DecodeError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::Ktx2(e) => write!(f, "{e}"),
            Self::IndexOutOfRange { level, layer, face } => {
                write!(f, "image (level {level}, layer {layer}, face {face}) out of range")
            }
            Self::Stream { level, layer, face, err } => write!(f, "level {level} layer {layer} face {face}: {err}"),
            Self::BlockDecode { level, layer, face, bx, by, err } => {
                write!(f, "level {level} layer {layer} face {face}: block ({bx}, {by}) texel decode failed: {err}")
            }
            Self::BlockPack { level, layer, face, bx, by, err } => {
                write!(f, "level {level} layer {layer} face {face}: block ({bx}, {by}) ASTC pack failed: {err}")
            }
            Self::Deblock(e) => write!(f, "deblocking: {e}"),
            Self::TooLarge { pixels, max_pixels } => {
                write!(f, "image of {pixels} pixels exceeds the budget of {max_pixels}")
            }
            Self::OutOfMemory => write!(f, "out of memory"),
            Self::Internal(s) => write!(f, "internal error: {s}"),
        }
    }
}

impl std::error::Error for DecodeError {}

impl DecodeError {
    /// The error's category ([`ErrorKind`]), e.g. to tell "not an XUASTC LDR file" ([`ErrorKind::Unsupported`]) from a
    /// corrupt one ([`ErrorKind::InvalidContainer`], [`ErrorKind::CorruptData`]) or a budget ([`ErrorKind::LimitExceeded`]).
    /// Wrapped errors give their own kind; a block that cannot be decoded or packed is [`ErrorKind::CorruptData`].
    #[must_use]
    pub fn kind(&self) -> ErrorKind {
        match self {
            Self::Ktx2(e) => e.kind(),
            Self::IndexOutOfRange { .. } => ErrorKind::InvalidArgument,
            Self::Stream { err, .. } => err.kind(),
            Self::BlockDecode { .. } | Self::BlockPack { .. } => ErrorKind::CorruptData,
            Self::Deblock(e) => e.kind(),
            Self::TooLarge { .. } => ErrorKind::LimitExceeded,
            Self::OutOfMemory => ErrorKind::OutOfMemory,
            Self::Internal(_) => ErrorKind::Internal,
        }
    }
}

impl From<Ktx2Error> for DecodeError {
    fn from(e: Ktx2Error) -> Self {
        Self::Ktx2(e)
    }
}

/// An image decoded to physical ASTC blocks.
#[derive(Debug, Clone, PartialEq)]
#[non_exhaustive]
pub struct AstcImage {
    /// Image width in texels (the level's KTX2 width).
    pub width: u32,
    /// Image height in texels.
    pub height: u32,
    /// Block width.
    pub block_width: u32,
    /// Block height.
    pub block_height: u32,
    /// Blocks per row.
    pub num_blocks_x: u32,
    /// Block rows.
    pub num_blocks_y: u32,
    /// `num_blocks_x * num_blocks_y` 16-byte physical blocks, raster order (the `.astc` file payload).
    pub blocks: Vec<u8>,
    /// The level stream's facts and header.
    pub level_info: LevelInfo,
}

impl AstcImage {
    /// The image as an `.astc` file (the ARM / astcenc container): the 16-byte header (magic `13 AB A1 5C`, block
    /// width, height and depth 1, then the image width, height and depth 1 as 24-bit little-endian values) followed by
    /// [`Self::blocks`]. This is what `xuastc-dec unpack` writes.
    #[must_use]
    pub fn to_astc_file(&self) -> Vec<u8> {
        let mut f = Vec::with_capacity(16 + self.blocks.len());
        self.write_astc_file(&mut f);
        f
    }

    /// [`Self::to_astc_file`] with a fallible allocation (the same bytes): what `xuastc-dec unpack` uses, since it holds
    /// every output file in memory before writing.
    ///
    /// # Errors
    /// [`DecodeError::OutOfMemory`] if the file's buffer cannot be allocated.
    pub fn try_to_astc_file(&self) -> Result<Vec<u8>, DecodeError> {
        let mut f = Vec::new();
        f.try_reserve_exact(self.blocks.len().checked_add(16).ok_or(DecodeError::OutOfMemory)?)
            .map_err(|_| DecodeError::OutOfMemory)?;
        self.write_astc_file(&mut f);
        Ok(f)
    }

    /// Appends the 16-byte `.astc` header and the blocks to `f` (room already reserved by the caller).
    fn write_astc_file(&self, f: &mut Vec<u8>) {
        f.extend_from_slice(&[0x13, 0xAB, 0xA1, 0x5C]);
        // Block dimensions <= 12 and KTX2 image dimensions <= 16384 always fit their 8- and 24-bit fields.
        #[allow(clippy::cast_possible_truncation)]
        f.extend_from_slice(&[self.block_width as u8, self.block_height as u8, 1]);
        for d in [self.width, self.height, 1] {
            f.extend_from_slice(&d.to_le_bytes()[..3]);
        }
        f.extend_from_slice(&self.blocks);
    }
}

/// An image decoded to RGBA8.
#[derive(Debug, Clone, PartialEq)]
#[non_exhaustive]
pub struct Rgba8Image {
    /// Width in pixels (the level's KTX2 width).
    pub width: u32,
    /// Height in pixels.
    pub height: u32,
    /// `width * height * 4` bytes, R G B A, rows top to bottom, no padding.
    pub pixels: Vec<u8>,
    /// The deblocking filter was applied.
    pub deblocked: bool,
    /// The level stream's facts and header (its `srgb_decode_profile` chose the decode profile).
    pub level_info: LevelInfo,
}

/// An XUASTC LDR `.ktx2` file opened for decoding (it borrows the file bytes).
#[derive(Debug, Clone)]
pub struct Decoder<'a> {
    ktx2: Ktx2<'a>,
}

/// Reserves a zeroed byte buffer, failing cleanly on overflow or allocation failure.
fn alloc_bytes(n: u64) -> Result<Vec<u8>, DecodeError> {
    let n = usize::try_from(n).map_err(|_| DecodeError::OutOfMemory)?;
    let mut v = Vec::new();
    v.try_reserve_exact(n).map_err(|_| DecodeError::OutOfMemory)?;
    v.resize(n, 0);
    Ok(v)
}

/// Appends `n` zero bytes to `v` with capped geometric growth ([`crate::grow::reserve_grow`]: `step` = a block row,
/// `cap` = the band's final size), fallibly (`XuastcError` for the sinks).
fn grow_zeroed(v: &mut Vec<u8>, n: usize, step: usize, cap: usize) -> Result<(), XuastcError> {
    crate::grow::reserve_grow(v, n, step, cap).map_err(|_| XuastcError::OutOfMemory)?;
    v.resize(v.len() + n, 0);
    Ok(())
}

/// Concatenates the stripes' bands (one stripe: no copy) and checks the total length. With several stripes the peak is
/// about twice the output (the first band grows to the total while the other bands still exist).
fn concat_bands(bands: Vec<Vec<u8>>, total: u64) -> Result<Vec<u8>, DecodeError> {
    let total_len = usize::try_from(total).map_err(|_| DecodeError::OutOfMemory)?;
    let mut it = bands.into_iter();
    let mut out = it.next().unwrap_or_default();
    // One reservation for the whole image (at most one reallocation of the first band).
    out.try_reserve_exact(total_len.saturating_sub(out.len())).map_err(|_| DecodeError::OutOfMemory)?;
    for mut b in it {
        out.append(&mut b);
    }
    if out.len() as u64 != total {
        return Err(DecodeError::Internal("stripes did not cover the image"));
    }
    Ok(out)
}

/// Sentinel returned by the sinks below: the real error is stored in the sink.
const SINK_FAILED: XuastcError = XuastcError::Internal("decoder sink failed (error stored in the sink)");

/// Appends one stripe's physical blocks (they arrive in raster order, so the band grows with the decoded data).
struct AstcSink {
    out: Vec<u8>,
    /// The band's final size in bytes (growth cap).
    cap: usize,
    first_row: u32,
    nbx: u32,
    err: Option<(u32, u32, AstcError)>,
}

impl BlockSink for AstcSink {
    fn put(&mut self, bx: u32, by: u32, blk: &LogAstcBlock, _meta: BlockMeta) -> Result<(), XuastcError> {
        let phys = match pack_astc_block_xuastc_ldr_internal(blk) {
            Ok(p) => p,
            Err(e) => {
                self.err = Some((bx, by, e));
                return Err(SINK_FAILED);
            }
        };
        let row = by.checked_sub(self.first_row).ok_or(XuastcError::Internal("astc sink row"))?;
        let i = (u64::from(row) * u64::from(self.nbx) + u64::from(bx)) * 16;
        if i != self.out.len() as u64 {
            return Err(XuastcError::Internal("astc sink order"));
        }
        crate::grow::reserve_grow(&mut self.out, 16, self.nbx as usize * 16, self.cap)
            .map_err(|_| XuastcError::OutOfMemory)?;
        self.out.extend_from_slice(&phys.vals);
        Ok(())
    }
}

/// Decodes blocks to texels into one stripe's pixel rows (from `y0`) of a `canvas_w` x `canvas_h` RGBA8 canvas (the
/// padded grid or the cropped image; writes outside the canvas are clipped). The band grows by one block row of pixels
/// at each row's first block, so memory follows the decoded data.
struct RgbaSink {
    out: Vec<u8>,
    /// The band's final size in bytes (growth cap).
    cap: usize,
    y0: u32,
    canvas_w: u32,
    canvas_h: u32,
    bw: u32,
    bh: u32,
    mode: DecodeMode,
    err: Option<(u32, u32, AstcError)>,
}

/// Bytes of the largest block's texels (12x12 RGBA8).
const MAX_BLOCK_BYTES: usize = (MAX_BLOCK_DIM * MAX_BLOCK_DIM * 4) as usize;

impl BlockSink for RgbaSink {
    fn put(&mut self, bx: u32, by: u32, blk: &LogAstcBlock, _meta: BlockMeta) -> Result<(), XuastcError> {
        let mut px = [0u8; MAX_BLOCK_BYTES];
        if let Err(e) = decode_block_quiet(blk, PixelsMut::Rgba8(&mut px), self.bw, self.bh, self.mode) {
            self.err = Some((bx, by, e));
            return Err(SINK_FAILED);
        }
        let internal = XuastcError::Internal("rgba sink index");
        let y_top = u64::from(by) * u64::from(self.bh);
        let row_bytes = u64::from(self.canvas_w) * 4;
        if bx == 0 {
            // A new block row (raster order): the band must end exactly at its top; add its (clipped) pixel rows.
            let top = y_top.checked_sub(u64::from(self.y0)).ok_or_else(|| internal.clone())? * row_bytes;
            if top != self.out.len() as u64 || y_top >= u64::from(self.canvas_h) {
                return Err(XuastcError::Internal("rgba sink order"));
            }
            let rows = (u64::from(self.canvas_h) - y_top).min(u64::from(self.bh));
            let n = usize::try_from(rows * row_bytes).map_err(|_| XuastcError::OutOfMemory)?;
            let step = usize::try_from(u64::from(self.bh) * row_bytes).map_err(|_| XuastcError::OutOfMemory)?;
            grow_zeroed(&mut self.out, n, step, self.cap)?;
        }
        let x0 = u64::from(bx) * u64::from(self.bw);
        if x0 >= u64::from(self.canvas_w) {
            return Ok(());
        }
        // x0 < canvas_w, so it fits u32 and the clipped width is 1..=bw.
        let cols = (u64::from(self.canvas_w) - x0).min(u64::from(self.bw));
        let row_len = usize::try_from(cols * 4).map_err(|_| internal.clone())?;
        let src_pitch = self.bw as usize * 4;
        for r in 0..u64::from(self.bh) {
            let y = y_top + r;
            if y >= u64::from(self.canvas_h) {
                break;
            }
            let band_row = y.checked_sub(u64::from(self.y0)).ok_or_else(|| internal.clone())?;
            let d = (band_row * u64::from(self.canvas_w) + x0) * 4;
            let d = usize::try_from(d).map_err(|_| internal.clone())?;
            #[allow(clippy::cast_possible_truncation)] // r < bh <= 12
            let s = r as usize * src_pitch;
            let src = px.get(s..s + row_len).ok_or_else(|| internal.clone())?;
            self.out.get_mut(d..d + row_len).ok_or_else(|| internal.clone())?.copy_from_slice(src);
        }
        Ok(())
    }
}

impl<'a> Decoder<'a> {
    /// Opens `data` with the default container rules (C++ parity; warnings collected in [`Ktx2::warnings`]).
    ///
    /// # Errors
    /// [`DecodeError::Ktx2`] if the container is rejected.
    pub fn new(data: &'a [u8]) -> Result<Self, DecodeError> {
        Ok(Self { ktx2: Ktx2::parse(data)? })
    }

    /// Wraps an already parsed container.
    #[must_use]
    pub fn from_ktx2(ktx2: Ktx2<'a>) -> Self {
        Self { ktx2 }
    }

    /// The container (dimensions, levels / layers / faces, DFD and key/value essentials, image table).
    #[must_use]
    pub fn ktx2(&self) -> &Ktx2<'a> {
        &self.ktx2
    }

    /// Every image as (level, layer, face), level-major (level 0 first; within a level by layer, then face), like the
    /// C++ image index order.
    pub fn image_ids(&self) -> impl Iterator<Item = (u32, u32, u32)> + '_ {
        let (levels, layers, faces) = (self.ktx2.levels(), self.ktx2.layers().max(1), self.ktx2.faces());
        (0..levels).flat_map(move |l| (0..layers).flat_map(move |y| (0..faces).map(move |f| (l, y, f))))
    }

    /// Does the RGBA8 output deblock with `deblocking`? C++: `ktx2_transcoder::will_deblock(cTFRGBA32, flags)`.
    #[must_use]
    pub fn will_deblock(&self, deblocking: Deblocking) -> bool {
        ktx2_will_deblock(
            DeblockTarget::NonAstc,
            self.ktx2.block_width(),
            self.ktx2.block_height(),
            deblocking.decode_flags(),
            self.ktx2.deblocking_filter_index(),
        )
    }

    /// The image (level, layer, face) of the container (caller error if out of range: `debug_assert!` + `Err`).
    fn image(&self, level: u32, layer: u32, face: u32) -> Result<Image<'a>, DecodeError> {
        self.ktx2.image(level, layer, face).map_err(|e| match e {
            Ktx2Error::IndexOutOfRange { .. } => {
                debug_assert!(false, "Decoder: image ({level}, {layer}, {face}) out of range");
                DecodeError::IndexOutOfRange { level, layer, face }
            }
            e => DecodeError::Ktx2(e),
        })
    }

    /// Validates the image's stream (container, stripes, headers, Zstd side streams; no block decoded) against the
    /// container.
    fn prepare(img: &Image<'a>, max_pixels: u64) -> Result<PreparedLevel<'a>, DecodeError> {
        check_pixel_budget(img.width, img.height, max_pixels)?;
        let blocks = u64::from(img.blocks_x) * u64::from(img.blocks_y);
        let expect = ExpectedLayout {
            block_width: img.block_width,
            block_height: img.block_height,
            num_blocks_x: img.blocks_x,
            num_blocks_y: img.blocks_y,
        };
        PreparedLevel::new(img.data, Some(&expect), Some(blocks.max(1))).map_err(|err| DecodeError::Stream {
            level: img.level,
            layer: img.layer,
            face: img.face,
            err,
        })
    }

    /// Validates the stream of image (level, layer, face) and returns its facts (syntax, stripes, priming flag, level
    /// header), without decoding blocks.
    ///
    /// It does decompress the level's Zstd side streams (bounded by the per-level Zstd budget) to validate them, so it
    /// is not an O(1) header peek. A low-level diagnostic / tooling call (`xuastc-dec info`), not needed to open, query
    /// or transcode a file: normal use is [`Decoder::new`], then [`Self::ktx2`] (e.g. [`Ktx2::image`]) and
    /// [`Self::image_ids`] for the metadata (no Zstd), then the `decode_*` calls (one Zstd pass per output).
    ///
    /// # Errors
    /// [`DecodeError::IndexOutOfRange`] (caller error), [`DecodeError::Stream`].
    pub fn inspect(&self, level: u32, layer: u32, face: u32) -> Result<LevelInfo, DecodeError> {
        let img = self.image(level, layer, face)?;
        Ok(*Self::prepare(&img, u64::MAX)?.info())
    }

    /// Runs the stripes into `sinks` and turns a stored sink error into its [`DecodeError`].
    fn run<S: BlockSink + Send>(
        img: &Image<'a>,
        prep: &PreparedLevel<'a>,
        threads: u32,
        sinks: &mut [S],
        sink_err: impl Fn(&S) -> Option<(u32, u32, AstcError)>,
        pack: bool,
    ) -> Result<(), DecodeError> {
        let (level, layer, face) = (img.level, img.layer, img.face);
        match prep.decode_with_sinks(threads, sinks) {
            Ok(()) => Ok(()),
            Err(e) if e == SINK_FAILED => {
                let (bx, by, err) = sinks.iter().find_map(sink_err).ok_or(DecodeError::Stream {
                    level,
                    layer,
                    face,
                    err: XuastcError::Internal("lost sink error"),
                })?;
                Err(if pack {
                    DecodeError::BlockPack { level, layer, face, bx, by, err }
                } else {
                    DecodeError::BlockDecode { level, layer, face, bx, by, err }
                })
            }
            Err(err) => Err(DecodeError::Stream { level, layer, face, err }),
        }
    }

    /// Decodes image (level, layer, face) to physical ASTC blocks of the source block size (the C++ native ASTC
    /// passthrough; never deblocked, so `params.deblocking` is ignored; `params.threads` and `params.max_pixels` apply).
    ///
    /// # Errors
    /// [`DecodeError::IndexOutOfRange`] (caller error), [`DecodeError::TooLarge`], [`DecodeError::Stream`],
    /// [`DecodeError::BlockPack`], [`DecodeError::OutOfMemory`].
    pub fn decode_astc(
        &self,
        level: u32,
        layer: u32,
        face: u32,
        params: &DecodeParams,
    ) -> Result<AstcImage, DecodeError> {
        let img = self.image(level, layer, face)?;
        let prep = Self::prepare(&img, params.pixel_budget())?;
        let nbx = img.blocks_x;
        let mut sinks: Vec<AstcSink> = prep
            .stripe_rows()
            .iter()
            .map(|r| AstcSink {
                out: Vec::new(),
                cap: (r.end_row - r.first_row) as usize * nbx as usize * 16,
                first_row: r.first_row,
                nbx,
                err: None,
            })
            .collect();
        Self::run(&img, &prep, params.effective_threads(), &mut sinks, |s| s.err, true)?;
        let total = u64::from(nbx) * u64::from(img.blocks_y) * 16;
        let blocks = concat_bands(sinks.into_iter().map(|s| s.out).collect(), total)?;
        Ok(AstcImage {
            width: img.width,
            height: img.height,
            block_width: img.block_width,
            block_height: img.block_height,
            num_blocks_x: nbx,
            num_blocks_y: img.blocks_y,
            blocks,
            level_info: *prep.info(),
        })
    }

    /// Decodes image (level, layer, face) to RGBA8 (`width * height * 4` bytes), deblocked per `params.deblocking`.
    ///
    /// # Errors
    /// [`DecodeError::IndexOutOfRange`] (caller error), [`DecodeError::TooLarge`], [`DecodeError::Stream`],
    /// [`DecodeError::BlockDecode`], [`DecodeError::Deblock`], [`DecodeError::OutOfMemory`].
    pub fn decode_rgba8(
        &self,
        level: u32,
        layer: u32,
        face: u32,
        params: &DecodeParams,
    ) -> Result<Rgba8Image, DecodeError> {
        let img = self.image(level, layer, face)?;
        let prep = Self::prepare(&img, params.pixel_budget())?;
        let info = *prep.info();
        let deblock = self.will_deblock(params.deblocking);
        let (bw, bh) = (img.block_width, img.block_height);
        // Without deblocking, write the cropped image directly; with it, the padded block grid (deblock, then crop).
        let (cw, ch) = if deblock {
            let w = img.blocks_x.checked_mul(bw).ok_or(DecodeError::OutOfMemory)?;
            let h = img.blocks_y.checked_mul(bh).ok_or(DecodeError::OutOfMemory)?;
            (w, h)
        } else {
            (img.width, img.height)
        };
        let mode = if info.header.srgb_decode_profile { DECODE_MODE_SRGB8 } else { DECODE_MODE_LDR8 };
        let mut sinks: Vec<RgbaSink> = prep
            .stripe_rows()
            .iter()
            .map(|&StripeRows { first_row, end_row }| {
                let y0 = (u64::from(first_row) * u64::from(bh)).min(u64::from(ch));
                let y1 = (u64::from(end_row) * u64::from(bh)).min(u64::from(ch));
                let cap = usize::try_from((y1 - y0) * u64::from(cw) * 4).unwrap_or(usize::MAX);
                #[allow(clippy::cast_possible_truncation)] // y0 <= ch
                RgbaSink { out: Vec::new(), cap, y0: y0 as u32, canvas_w: cw, canvas_h: ch, bw, bh, mode, err: None }
            })
            .collect();
        Self::run(&img, &prep, params.effective_threads(), &mut sinks, |s| s.err, false)?;
        let canvas = concat_bands(sinks.into_iter().map(|s| s.out).collect(), u64::from(cw) * u64::from(ch) * 4)?;
        if !deblock {
            return Ok(Rgba8Image {
                width: img.width,
                height: img.height,
                pixels: canvas,
                deblocked: false,
                level_info: info,
            });
        }
        // Deblock the padded grid with the stream's block size (equal to the container's, checked), then crop.
        let mut out = deblock_padded(&img, &info, &canvas, params.effective_threads())?;
        drop(canvas);
        crop_in_place(&mut out, cw, img.width, img.height)?;
        Ok(Rgba8Image { width: img.width, height: img.height, pixels: out, deblocked: true, level_info: info })
    }
}

/// Deblocks the padded block-grid RGBA8 image `canvas` of `img` (the stream's block size, equal to the container's,
/// checked) into a new buffer of the same size, serially or in bands on `threads` threads (identical output).
fn deblock_padded(img: &Image<'_>, info: &LevelInfo, canvas: &[u8], threads: u32) -> Result<Vec<u8>, DecodeError> {
    let g =
        DeblockGeometry::from_block_grid(img.blocks_x, img.blocks_y, info.header.block_width, info.header.block_height)
            .map_err(DecodeError::Deblock)?;
    let mut out = alloc_bytes(canvas.len() as u64)?;
    if threads > 1 {
        xuastc_deblock_filter_parallel_into(&g, canvas, &mut out, threads)
    } else {
        xuastc_deblock_filter_into(&g, canvas, &mut out)
    }
    .map_err(DecodeError::Deblock)?;
    Ok(out)
}

/// The pixel budget check ([`DecodeParams::max_pixels`]): on the image pixels (width x height), not the padded grid.
fn check_pixel_budget(width: u32, height: u32, max_pixels: u64) -> Result<(), DecodeError> {
    let pixels = u64::from(width) * u64::from(height);
    if pixels > max_pixels {
        return Err(DecodeError::TooLarge { pixels, max_pixels });
    }
    Ok(())
}

/// Crops a `pitch`-pixel-wide RGBA8 image (at least `h` rows) to its top-left `w` x `h` pixels, in place.
fn crop_in_place(buf: &mut Vec<u8>, pitch: u32, w: u32, h: u32) -> Result<(), DecodeError> {
    let (pitch, w, h) = (pitch as usize * 4, w as usize * 4, h as usize);
    if w > pitch || buf.len() < pitch.checked_mul(h).ok_or(DecodeError::OutOfMemory)? {
        return Err(DecodeError::Internal("crop: buffer smaller than the padded image"));
    }
    if w != pitch {
        // Row y moves from y * pitch to y * w <= y * pitch: front to back never overwrites a row not yet moved.
        for y in 1..h {
            buf.copy_within(y * pitch..y * pitch + w, y * w);
        }
    }
    buf.truncate(w * h);
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::{DEFAULT_MAX_PIXELS, DecodeError, DecodeParams, check_pixel_budget};
    use crate::astc_helpers::G_ASTC_BLOCK_SIZES;
    use crate::xuastc::level::DEFAULT_MAX_BLOCKS;

    /// The largest level a KTX2 file the C++ accepts can have (16384 x 16384) passes both default budgets at every
    /// block size (its padded grid can be larger, e.g. 16392 x 16392 at 12x12, but the budget is on image pixels).
    #[test]
    fn default_budgets_accept_the_largest_valid_level_at_every_block_size() {
        for &[bw, bh] in &G_ASTC_BLOCK_SIZES {
            let (bw, bh) = (u32::from(bw), u32::from(bh));
            assert!(check_pixel_budget(16384, 16384, DecodeParams::default().pixel_budget()).is_ok());
            let blocks = u64::from(16384u32.div_ceil(bw)) * u64::from(16384u32.div_ceil(bh));
            assert!(blocks <= DEFAULT_MAX_BLOCKS, "{bw}x{bh}: {blocks}");
        }
        assert_eq!(
            check_pixel_budget(16385, 16384, DEFAULT_MAX_PIXELS),
            Err(DecodeError::TooLarge { pixels: 16385 * 16384, max_pixels: DEFAULT_MAX_PIXELS })
        );
    }

    #[test]
    fn params_defaults_and_threads() {
        let p = DecodeParams::new();
        assert_eq!((p.threads, p.effective_threads(), p.max_pixels), (1, 1, None));
        assert!(p.with_threads(0).effective_threads() >= 1);
        assert_eq!(p.with_threads(7).effective_threads(), 7);
        assert_eq!(p.with_max_pixels(Some(5)).pixel_budget(), 5);
    }
}
