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

//! A straight Rust clone of Basis Universal's real-time raster encode API (`basisu_rt_encode_image()` /
//! `rt_encode_params`, C++ `transcoder/basisu_transcoder.h` and `transcoder/basisu_rt_encode.inl`), limited to BC7 RGBA and
//! ASTC LDR 4x4 RGBA. Byte-exact with the C++ for every valid input, and the same caller errors (in the same order) for
//! every invalid one.
//!
//! ```
//! use rt_encode::{Format, Params, encode_image, output_size_in_bytes};
//!
//! // A 6x5 RGB image (tight rows): 2x2 blocks of 16 bytes.
//! let (w, h) = (6u32, 5u32);
//! let src: Vec<u8> = (0..w * h * 3).map(|i| (i * 7) as u8).collect();
//! let mut dst = vec![0u8; output_size_in_bytes(Format::Bc7Rgba, w, h, 0)?];
//! encode_image(&src, w, h, 3, 0, &mut dst, Format::Bc7Rgba, &Params::default(), 0)?;
//! assert_eq!(dst.len(), 2 * 2 * 16);
//! # Ok::<(), rt_encode::Error>(())
//! ```
//!
//! # Pipeline
//!
//! Per texel, exactly as the C++: `num_comps` 1-4 -> RGBA (gray: g,g,g,255; gray+alpha: g,g,g,a; RGB: r,g,b,255; RGBA as
//! is), then the swizzle (`out[i] = rgba[swizzle[i]]`, with `4` = constant 0, `5` = constant 255, and
//! [`SWIZZLE_DEFAULT`] (`0xFF`) = channel `i`), then the encoder. Partial edge blocks replicate the last column /
//! row (a clamped fetch, no copy), byte-identical to padding the image by replication first (see [`padded_dimensions`]).
//! The output is `ceil(width/4)` x `ceil(height/4)` blocks in raster order, block rows `dst_row_pitch_in_blocks` blocks
//! apart (0 = tight). Only the output blocks are written: the bytes between block rows and after the last block are
//! untouched.
//!
//! * BC7: `bc7f::bc7f::fast_pack_bc7_auto_rgb` when output A structurally comes from the constant 255 (C++
//!   `m_alpha_const255`: resolved `swizzle[3] == 5`, or `num_comps` 1 or 3 and resolved `swizzle[3] == 3`; not a scan
//!   of the data), else
//!   `fast_pack_bc7_auto_rgba`, with `bc7f_flags` (plus `C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA` if
//!   [`Params::bc7_exact_opaque_alpha`]). Both give the same bytes for opaque blocks.
//! * ASTC LDR 4x4: `xuastc_dec::bc7f_astc::fast_pack_astc` with `astc_bc7f_flags`. Like all of Basis Universal's ASTC
//!   LDR output, it assumes sRGB decoding is off.
//!
//! The encoders minimize the error of the 8-bit values as given: the bytes are the same for sRGB and linear data, the
//! application picks the GPU format (e.g. BC7 `UNORM` or `UNORM_SRGB`). Mipmaps: encode each level with its own call.
//!
//! # Initialization
//!
//! The C++ requires `basisu_transcoder_init()` first (else a caller error). Here there is nothing to call: every table
//! the encoders use is built lazily and thread-safely on first use (`std::sync::OnceLock`, idempotent). Once validation
//! has passed, [`encode_image`] calls `bc7f::bc7f::init()`, which builds only bc7f's `init_tables()` before any thread
//! starts. The other tables (bc7f's `optimal_endpoints()`, the `bc7f_astc` endpoint / ISE tables, `astc_helpers`'
//! `TEXEL_PARTITIONS`) stay lazy and may first be built inside a band thread: `OnceLock` makes that safe (one thread
//! builds, the others wait), and the bytes are the same either way.
//!
//! # Threading
//!
//! [`Params::threads`] is the one API difference from the C++ (a count instead of opting into the global job pool). The
//! split is the C++ `block_rows_per_band()` (KEEP IN SYNC): whole block rows, about 4 bands per thread
//! (`min(threads, 1024) * 4` target bands), at least [`MIN_BLOCKS_PER_BAND`] blocks per band (the last band may be
//! smaller), only if the image has at least [`MIN_THREADED_BLOCKS`] blocks and splits into at least 2 bands; else serial on the calling thread. Threads are
//! scoped (`std::thread::scope`) and started per call: a spawn costs tens of microseconds per thread, small next to a
//! 1024+ block image, but a caller encoding many small threaded images pays it each time. If the OS refuses a thread,
//! the threads already running and the calling thread finish the bands. The output never depends on the thread count.
//!
//! # Errors
//!
//! Every caller error is an [`Error`], checked before the first write (the output is untouched on error), in the C++
//! check order. Nothing here panics on any input.
#![forbid(unsafe_code)]
// Library-only restriction lints (same policy as xuastc-dec). Unit tests may use these (clippy.toml).
#![warn(clippy::unwrap_used, clippy::expect_used, clippy::indexing_slicing)]
#![deny(clippy::panic, clippy::todo, clippy::unimplemented)]

use bc7f::ColorRgba;
use bc7f::bc7f::{
    C_PACK_BC7_FLAG_DEFAULT, C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL, C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA,
    bc7f_flags_valid,
};
use std::sync::Mutex;

// The known bc7f flag bits are the ones through EXACT_OPAQUE_ALPHA (bc7f_flags_valid()). KEEP IN SYNC: the C++
// static_assert in basisu_rt_encode.inl (rt_enc::bc7f_flags_valid()).
const _: () = assert!(
    bc7f::bc7f::C_PACK_BC7_FLAG_DISABLE_RGB_DUAL_PLANE == 8192 && C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA == 16384,
    "bc7f flags changed: update bc7f_flags_valid()"
);

/// Per-entry default sentinel for [`Params::swizzle`] (C++ `basist::cRTSwizzleDefault = 0xFF`): resolves to each
/// channel's own index (`0, 1, 2, 3`) for the formats supported here.
pub const SWIZZLE_DEFAULT: u8 = 0xFF;

/// [`Params::swizzle`] constant-0 channel value (`4`).
pub const SWIZZLE_ZERO: u8 = 4;

/// [`Params::swizzle`] constant-255 channel value (`5`).
pub const SWIZZLE_ONE: u8 = 5;

/// Images with fewer than this many blocks are always encoded serially (C++
/// `BASISU_RT_ENCODE_MIN_THREADED_BLOCKS`, `basisu_transcoder.h`, default 1024).
pub const MIN_THREADED_BLOCKS: u32 = 1024;

/// The minimum blocks per band of a threaded encode (C++ `BASISU_RT_ENCODE_MIN_BLOCKS_PER_BAND`, `basisu_transcoder.h`,
/// default 64).
pub const MIN_BLOCKS_PER_BAND: u32 = 64;

/// The most threads one encode uses (the C++ band rule's `min(total_threads, 1024)` cap).
pub const MAX_THREADS: u32 = 1024;

pub mod bc7f_flags {
    //! The bc7f flag values [`Params::bc7f_flags`](crate::Params::bc7f_flags) and
    //! [`Params::astc_bc7f_flags`](crate::Params::astc_bc7f_flags) take: every `C_PACK_BC7_FLAG_*` constant of
    //! `bc7f::bc7f` (C++ `bc7f::cPackBC7Flag*`), re-exported so users of this crate need no direct `bc7f` dependency.
    //!
    //! The presets: [`C_PACK_BC7_FLAG_DEFAULT`] (the [`Params`](crate::Params) default),
    //! [`C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL`] ([`Params::set_high_quality`](crate::Params::set_high_quality))
    //! and [`C_PACK_BC7_FLAG_DEFAULT_NON_ANALYTICAL`] (`basisu_pack`'s `-bc7f_level` 0, 1, 2), plus the faster presets
    //! and the single bits. [`is_valid`] is the validity rule [`encode_image`](crate::encode_image) applies.

    pub use bc7f::bc7f::{
        C_PACK_BC7_FLAG_ASTC_COMPATIBLE, C_PACK_BC7_FLAG_DEFAULT, C_PACK_BC7_FLAG_DEFAULT_FAST,
        C_PACK_BC7_FLAG_DEFAULT_FASTER, C_PACK_BC7_FLAG_DEFAULT_FASTEST, C_PACK_BC7_FLAG_DEFAULT_NON_ANALYTICAL,
        C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL, C_PACK_BC7_FLAG_DISABLE_RGB_DUAL_PLANE,
        C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA, C_PACK_BC7_FLAG_NON_ANALYTICAL_RGB, C_PACK_BC7_FLAG_NON_ANALYTICAL_RGBA,
        C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB, C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA, C_PACK_BC7_FLAG_PBIT_OPT,
        C_PACK_BC7_FLAG_PBIT_OPT_MODE6, C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB, C_PACK_BC7_FLAG_USE_2_SUBSETS_RGBA,
        C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB, C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGB, C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGBA,
        C_PACK_BC7_FLAG_USE_TRIVIAL_MODE6,
    };

    /// True if `flags` is a valid [`Params::bc7f_flags`](crate::Params::bc7f_flags) /
    /// [`Params::astc_bc7f_flags`](crate::Params::astc_bc7f_flags) value (else [`encode_image`](crate::encode_image)
    /// returns [`Error::Bc7fFlags`](crate::Error::Bc7fFlags) / [`Error::AstcBc7fFlags`](crate::Error::AstcBc7fFlags)):
    /// only the bits through `C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA`, `USE_3_SUBSETS_RGB` needs `USE_2_SUBSETS_RGB`,
    /// `NON_ANALYTICAL_RGB(A)` needs `PARTIALLY_ANALYTICAL_RGB(A)`. C++ `rt_enc::bc7f_flags_valid()`.
    #[must_use]
    pub fn is_valid(flags: u32) -> bool {
        crate::bc7f_flags_valid(flags)
    }
}

/// The output texture formats (C++ `transcoder_texture_format` values supported by the real-time encoders here).
#[non_exhaustive]
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum Format {
    /// BC7 RGBA (C++ `cTFBC7_RGBA`): bc7f.
    Bc7Rgba,
    /// ASTC LDR 4x4 RGBA (C++ `cTFASTC_LDR_4x4_RGBA`): `xuastc_dec::bc7f_astc::fast_pack_astc` (C++
    /// `bc7f::fast_pack_astc`).
    AstcLdr4x4Rgba,
}

/// Encoder settings (C++ `rt_encode_params`, the fields that apply to [`Format`]'s values).
///
/// `#[non_exhaustive]` (more C++ fields may follow with more formats): outside this crate, build it with
/// [`Params::default()`] and the `with_*` methods (or assign the public fields of a default value).
///
/// ```
/// let p = rt_encode::Params::default().with_swizzle([0, 1, 2, 1]).with_high_quality(true).with_threads(0);
/// assert_eq!(p.bc7f_flags, rt_encode::bc7f_flags::C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL);
/// ```
#[derive(Clone, Debug, PartialEq, Eq)]
#[non_exhaustive]
pub struct Params {
    /// Output channel `i` = RGBA-expanded input channel `swizzle[i]`, each `0..=3` (R/G/B/A), `4` ([`SWIZZLE_ZERO`]:
    /// constant 0), `5` ([`SWIZZLE_ONE`]: constant 255), or [`SWIZZLE_DEFAULT`] (`0xFF`, resolves to channel `i` for the
    /// formats here). Any other value (`6..=0xFE`): [`Error::Swizzle`]. Default `[SWIZZLE_DEFAULT; 4]`.
    pub swizzle: [u8; 4],
    /// BC7: bc7f flags (`bc7f::bc7f::C_PACK_BC7_FLAG_*`). Default `C_PACK_BC7_FLAG_DEFAULT`. Only known bits;
    /// `USE_3_SUBSETS_RGB` needs `USE_2_SUBSETS_RGB`, `NON_ANALYTICAL_RGB(A)` needs `PARTIALLY_ANALYTICAL_RGB(A)` (else
    /// [`Error::Bc7fFlags`]). 0 is valid: no optional mode, p-bit optimization or trivial path, so solid blocks (all 16
    /// pixels identical) are mode 5 and every other block is mode 6 (opaque ones with p-bits 1: alpha 255). Validated for
    /// every format, like the C++.
    pub bc7f_flags: u32,
    /// ASTC LDR 4x4: the bc7f flags `fast_pack_astc` uses (it always adds `C_PACK_BC7_FLAG_ASTC_COMPATIBLE`), the same
    /// rules as [`Params::bc7f_flags`] ([`Error::AstcBc7fFlags`]). Default `C_PACK_BC7_FLAG_DEFAULT` (which 0 also selects).
    /// Validated for every format, like the C++.
    pub astc_bc7f_flags: u32,
    /// BC7: every fully opaque block (all 16 alphas 255) decodes alpha 255 exactly (ORs
    /// `C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA` into [`Params::bc7f_flags`] after validation). Default false.
    pub bc7_exact_opaque_alpha: bool,
    /// Threads: 1 = serial on the calling thread (default, like the C++ `m_allow_job_pool = false`), N = up to N (at most
    /// [`MAX_THREADS`] are used, so `usize::MAX` is fine), 0 = all logical CPUs (`std::thread::available_parallelism`).
    /// `usize` (whereas `xuastc_dec::DecodeParams::threads` is `u32`). The output never depends on
    /// it.
    pub threads: usize,
}

impl Default for Params {
    /// C++ `rt_encode_params::clear()` for the fields here.
    fn default() -> Self {
        Self {
            swizzle: [SWIZZLE_DEFAULT; 4],
            bc7f_flags: C_PACK_BC7_FLAG_DEFAULT,
            astc_bc7f_flags: C_PACK_BC7_FLAG_DEFAULT,
            bc7_exact_opaque_alpha: false,
            threads: 1,
        }
    }
}

impl Params {
    /// Sets [`Self::swizzle`].
    #[must_use]
    pub fn with_swizzle(mut self, swizzle: [u8; 4]) -> Self {
        self.swizzle = swizzle;
        self
    }

    /// Sets [`Self::bc7f_flags`].
    #[must_use]
    pub fn with_bc7f_flags(mut self, flags: u32) -> Self {
        self.bc7f_flags = flags;
        self
    }

    /// Sets [`Self::astc_bc7f_flags`].
    #[must_use]
    pub fn with_astc_bc7f_flags(mut self, flags: u32) -> Self {
        self.astc_bc7f_flags = flags;
        self
    }

    /// Sets [`Self::bc7_exact_opaque_alpha`].
    #[must_use]
    pub fn with_bc7_exact_opaque_alpha(mut self, on: bool) -> Self {
        self.bc7_exact_opaque_alpha = on;
        self
    }

    /// Sets [`Self::threads`].
    #[must_use]
    pub fn with_threads(mut self, threads: usize) -> Self {
        self.threads = threads;
        self
    }

    /// [`Self::set_high_quality`], builder style.
    #[must_use]
    pub fn with_high_quality(mut self, hq: bool) -> Self {
        self.set_high_quality(hq);
        self
    }

    /// C++ `rt_encode_params::set_high_quality()` for the fields here: `hq` sets [`Params::bc7f_flags`] to
    /// `C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL`, `!hq` to `C_PACK_BC7_FLAG_DEFAULT`. Everything else (the swizzle,
    /// [`Params::astc_bc7f_flags`], [`Params::bc7_exact_opaque_alpha`], [`Params::threads`]) is unchanged.
    pub fn set_high_quality(&mut self, hq: bool) {
        self.bc7f_flags = if hq { C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL } else { C_PACK_BC7_FLAG_DEFAULT };
    }
}

/// Caller errors (C++: `basisu_rt_encode_image()` returns false). Checked before the first write: on error the output is
/// untouched. When several apply, the first in the C++ check order wins: the variants are listed in that order.
#[non_exhaustive]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Error {
    /// The format isn't supported (for future [`Format`] values; both current formats are supported).
    Unsupported,
    /// `width` or `height` is 0.
    ZeroSize,
    /// `num_comps` isn't 1-4.
    NumComps,
    /// A [`Params::swizzle`] value is not in `0..=5` or [`SWIZZLE_DEFAULT`] (`0xFF`).
    Swizzle,
    /// [`Params::bc7f_flags`] is invalid.
    Bc7fFlags,
    /// [`Params::astc_bc7f_flags`] is invalid.
    AstcBc7fFlags,
    /// A nonzero `src_row_pitch_in_bytes` is smaller than `width * num_comps`.
    SrcPitch,
    /// The source image's size, `(height - 1) * pitch + width * num_comps` bytes, doesn't fit in `usize`.
    SrcSizeOverflow,
    /// The source slice is shorter than `(height - 1) * pitch + width * num_comps` bytes. Rust only: the C++ takes a
    /// pointer and trusts the caller.
    SrcTooSmall,
    /// A nonzero `dst_row_pitch_in_blocks` is smaller than `ceil(width / 4)`.
    DstPitch,
    /// The output size in blocks, `(ceil(height/4) - 1) * pitch + ceil(width/4)`, doesn't fit in 32 bits.
    DstBlocksOverflow,
    /// The output size in bytes doesn't fit in `usize`.
    DstSizeOverflow,
    /// `dst` is too small: `dst.len() / 16` (whole blocks) is below the output size in blocks.
    DstTooSmall,
}

impl core::fmt::Display for Error {
    fn fmt(&self, f: &mut core::fmt::Formatter<'_>) -> core::fmt::Result {
        // The C++ basisu_rt_encode_image() messages, where it has one.
        f.write_str(match self {
            Self::Unsupported => "fmt isn't supported (see is_format_supported())",
            Self::ZeroSize => "width or height is 0",
            Self::NumComps => "num_comps must be 1-4",
            Self::Swizzle => "swizzle values must be 0-5 or SWIZZLE_DEFAULT (0xFF)",
            Self::Bc7fFlags => "bc7f_flags is invalid",
            Self::AstcBc7fFlags => "astc_bc7f_flags is invalid",
            Self::SrcPitch => "src_row_pitch_in_bytes is smaller than width * num_comps",
            Self::SrcSizeOverflow => "the source image's size doesn't fit in usize",
            Self::SrcTooSmall => "the source slice is smaller than the source image",
            Self::DstPitch => "dst_row_pitch_in_blocks is smaller than ceil(width / 4)",
            Self::DstBlocksOverflow => "the output size in blocks doesn't fit in 32 bits",
            Self::DstSizeOverflow => "the output size in bytes doesn't fit in usize",
            Self::DstTooSmall => "dst is too small",
        })
    }
}

impl std::error::Error for Error {}

/// True if [`encode_image`] supports `fmt` (C++ `basisu_rt_encode_is_format_supported()`): true for every current
/// [`Format`] value.
#[must_use]
pub fn is_format_supported(fmt: Format) -> bool {
    match fmt {
        Format::Bc7Rgba | Format::AstcLdr4x4Rgba => true,
    }
}

/// Bytes per output block (C++ `basis_get_bytes_per_block_or_pixel()`): 16 for both formats.
#[must_use]
pub fn bytes_per_block(fmt: Format) -> usize {
    match fmt {
        Format::Bc7Rgba | Format::AstcLdr4x4Rgba => 16,
    }
}

/// The width and height aligned up to multiples of 4 (basisu's and rt-pack's `-ensure_divisible_by_4_replicate`).
/// Overflow-safe: a side above
/// `u32::MAX - 3` (which has no multiple of 4 at or above it in `u32`) is returned unchanged.
///
/// Encoding the padded image gives the same block bytes as encoding the original, if the padding replicates the last
/// column / row (and the corner), as basisu's `crop_dup_borders()` does (`encoder/basisu_enc.h`): that is exactly the
/// clamped fetch [`encode_image`] does for partial edge blocks. So this padding changes only the stated size, never the
/// blocks.
#[must_use]
pub fn padded_dimensions(width: u32, height: u32) -> (u32, u32) {
    (width.checked_next_multiple_of(4).unwrap_or(width), height.checked_next_multiple_of(4).unwrap_or(height))
}

/// The output size in bytes for `width` x `height` with `dst_row_pitch_in_blocks` (0 = tight): `((ceil(height/4) - 1) *
/// pitch + ceil(width/4)) * 16` (the pitch matters only with 2+ block rows). This is the `dst` length [`encode_image`]
/// needs.
///
/// # Errors
/// The caller errors of [`encode_image`] that depend only on these arguments, in its order: [`Error::Unsupported`],
/// [`Error::ZeroSize`], [`Error::DstPitch`], [`Error::DstBlocksOverflow`], [`Error::DstSizeOverflow`].
pub fn output_size_in_bytes(
    fmt: Format,
    width: u32,
    height: u32,
    dst_row_pitch_in_blocks: u32,
) -> Result<usize, Error> {
    if !is_format_supported(fmt) {
        return Err(Error::Unsupported);
    }
    if width == 0 || height == 0 {
        return Err(Error::ZeroSize);
    }
    Ok(dst_layout(width, height, dst_row_pitch_in_blocks, bytes_per_block(fmt))?.total_bytes)
}

/// Encodes a `width` x `height` raster image (`num_comps` 1-4 bytes per texel, R,G,B,A order; 1 = gray, 2 = gray, alpha;
/// rows `src_row_pitch_in_bytes` apart, 0 = `width * num_comps`) to `fmt` blocks in raster order, block rows
/// `dst_row_pitch_in_blocks` blocks apart (0 = tight). See the crate docs for the pipeline.
///
/// `src` must hold at least `(height - 1) * pitch + width * num_comps` bytes; `dst` at least
/// [`output_size_in_bytes`] bytes (its length need not be a multiple of 16: like the C++ block count, only whole blocks
/// count). Only the output blocks are written. The source and the output can't overlap (Rust borrows).
///
/// C++: `basisu_rt_encode_image()`; `dst` replaces `pDst_blocks` + `dst_buf_size_in_blocks`.
///
/// # Errors
/// Every C++ caller error, checked before the first write (`dst` is untouched on error), in the C++ order (the order of
/// [`Error`]'s variants): [`Error::Unsupported`], [`Error::ZeroSize`], [`Error::NumComps`], [`Error::Swizzle`],
/// [`Error::Bc7fFlags`], [`Error::AstcBc7fFlags`], [`Error::SrcPitch`], [`Error::SrcSizeOverflow`],
/// [`Error::SrcTooSmall`] (Rust only), [`Error::DstPitch`], [`Error::DstBlocksOverflow`], [`Error::DstSizeOverflow`],
/// [`Error::DstTooSmall`].
#[allow(clippy::too_many_arguments)]
pub fn encode_image(
    src: &[u8],
    width: u32,
    height: u32,
    num_comps: u32,
    src_row_pitch_in_bytes: u32,
    dst: &mut [u8],
    fmt: Format,
    params: &Params,
    dst_row_pitch_in_blocks: u32,
) -> Result<(), Error> {
    // C++ basisu_rt_encode_image(): the format, then validate() (no null pointers here), then the buffer size.
    if !is_format_supported(fmt) {
        return Err(Error::Unsupported);
    }
    let j = validate(src, width, height, num_comps, src_row_pitch_in_bytes, fmt, params, dst_row_pitch_in_blocks)?;
    if j.needed_blocks > (dst.len() / j.bytes_per_block) as u64 {
        return Err(Error::DstTooSmall);
    }
    let Some(span) = dst.get_mut(..j.span_bytes) else {
        // Unreachable: span_bytes = needed_blocks * bytes_per_block <= dst.len().
        debug_assert!(false, "rt_encode: span_bytes > dst.len()");
        return Err(Error::DstTooSmall);
    };

    // C++: basisu_transcoder_init() (required there); here the lazy tables are forced before any thread starts.
    bc7f::bc7f::init();

    run(&j, span, params.threads);
    Ok(())
}

// ---------------------------------------------------------------------------------------------------------------------
// Validation (C++ rt_enc::validate(); flag validation delegates to bc7f::bc7f::bc7f_flags_valid()).

/// The output layout (the output half of the C++ `validate()`).
struct DstLayout {
    num_blocks_x: u32,
    num_blocks_y: u32,
    /// Bytes between block rows (a single block row never uses the pitch, so a huge one can't overflow).
    row_pitch_bytes: usize,
    /// `(nby - 1) * pitch + nbx`, at most `u32::MAX`.
    total_blocks: u64,
    /// `total_blocks * bytes_per_block`: from the first output byte to the end of the last block.
    total_bytes: usize,
}

/// The output checks of the C++ `validate()` (width and height are nonzero).
fn dst_layout(
    width: u32,
    height: u32,
    dst_row_pitch_in_blocks: u32,
    bytes_per_block: usize,
) -> Result<DstLayout, Error> {
    let nbx = width.div_ceil(4);
    let nby = height.div_ceil(4);
    let dst_pitch = if dst_row_pitch_in_blocks != 0 { u64::from(dst_row_pitch_in_blocks) } else { u64::from(nbx) };
    if dst_pitch < u64::from(nbx) {
        return Err(Error::DstPitch);
    }
    // < 2^63: no overflow.
    let total_blocks = u64::from(nby - 1) * dst_pitch + u64::from(nbx);
    if total_blocks > 0xFFFF_FFFF {
        return Err(Error::DstBlocksOverflow);
    }
    let bpb = bytes_per_block as u64;
    let total_bytes = usize::try_from(total_blocks * bpb).map_err(|_| Error::DstSizeOverflow)?;
    // With 2+ block rows, dst_pitch * bpb <= total_bytes fits usize.
    let row_pitch = if nby > 1 { dst_pitch } else { u64::from(nbx) };
    let row_pitch_bytes = usize::try_from(row_pitch * bpb).map_err(|_| Error::DstSizeOverflow)?;
    Ok(DstLayout { num_blocks_x: nbx, num_blocks_y: nby, row_pitch_bytes, total_blocks, total_bytes })
}

/// C++ `rt_encode_resolve_swizzle()` for the formats supported here (neither BC5 nor EAC RG11): each
/// [`SWIZZLE_DEFAULT`] entry resolves to its own channel index (`0..=3`), every other entry is copied unchanged.
fn resolve_swizzle(swizzle: [u8; 4]) -> [u8; 4] {
    [
        if swizzle[0] == SWIZZLE_DEFAULT { 0 } else { swizzle[0] },
        if swizzle[1] == SWIZZLE_DEFAULT { 1 } else { swizzle[1] },
        if swizzle[2] == SWIZZLE_DEFAULT { 2 } else { swizzle[2] },
        if swizzle[3] == SWIZZLE_DEFAULT { 3 } else { swizzle[3] },
    ]
}

/// The source raster, and the fused expansion + swizzle (C++ `rt_enc::src_desc`): output channel `i` of a texel at `p`
/// is `(p[ofs[i]] & and[i]) | or[i]`, where `and`/`or` are 0xFF/0 for a source byte, 0/0xFF for a constant 255 (alpha
/// of a 1 or 3 component image, or swizzle value 5) and 0/0 for a constant 0 (swizzle value 4).
struct SrcDesc<'a> {
    pixels: &'a [u8],
    width: u32,
    height: u32,
    num_comps: usize,
    pitch: usize,
    ofs: [usize; 4],
    and: [u8; 4],
    or: [u8; 4],
}

impl<'a> SrcDesc<'a> {
    /// C++ `rt_enc::init_src_desc()`; `swizzle` is validated and resolved (each 0-5), `num_comps` is 1-4.
    fn new(pixels: &'a [u8], width: u32, height: u32, num_comps: u32, pitch: usize, swizzle: [u8; 4]) -> Self {
        let mut ofs = [0usize; 4];
        let mut and = [0u8; 4];
        let mut or = [0u8; 4];
        for (i, &s) in swizzle.iter().enumerate() {
            debug_assert!(s <= 5);
            if let (Some(ofs_i), Some(and_i), Some(or_i)) = (ofs.get_mut(i), and.get_mut(i), or.get_mut(i)) {
                if s >= 4 {
                    *ofs_i = 0;
                    *and_i = 0;
                    *or_i = if s == 5 { 0xFF } else { 0 };
                    continue;
                }
                let c = usize::from(s);
                let o: Option<usize> = match num_comps {
                    1 => (c < 3).then_some(0),      // gray: g,g,g,255
                    2 => Some(usize::from(c >= 3)), // gray, alpha: g,g,g,a
                    3 => (c < 3).then_some(c),      // RGB: r,g,b,255
                    _ => Some(c),                   // RGBA
                };
                *ofs_i = o.unwrap_or(0);
                *and_i = if o.is_some() { 0xFF } else { 0 };
                *or_i = if o.is_some() { 0 } else { 0xFF };
            }
        }
        Self { pixels, width, height, num_comps: num_comps as usize, pitch, ofs, and, or }
    }

    /// C++ `rt_enc::fetch_block()`: gathers 4x4 block (bx, by) into `px[y * 4 + x]`, expanded and swizzled; texels past
    /// the right / bottom edge replicate the last column / row.
    fn fetch_block(&self, bx: u32, by: u32, px: &mut [ColorRgba; 16]) {
        let x0 = bx.saturating_mul(4);
        let y0 = by.saturating_mul(4);
        let nc = self.num_comps;
        let mut xofs = [0usize; 4];
        for (x, o) in (0u32..).zip(xofs.iter_mut()) {
            *o = x0.saturating_add(x).min(self.width - 1) as usize * nc;
        }
        for (y, out_row) in (0u32..).zip(px.chunks_exact_mut(4)) {
            let sy = y0.saturating_add(y).min(self.height - 1) as usize;
            // In range (validated: (height - 1) * pitch + width * num_comps <= pixels.len()); the fallbacks are defensive.
            let row = self.pixels.get(sy * self.pitch..).unwrap_or(&[]);
            for (&xo, c) in xofs.iter().zip(out_row.iter_mut()) {
                let p = row.get(xo..xo + nc).unwrap_or(&[]);
                for (((ch, &o), &a), &r) in c.iter_mut().zip(&self.ofs).zip(&self.and).zip(&self.or) {
                    *ch = (p.get(o).copied().unwrap_or(0) & a) | r;
                }
            }
        }
    }
}

/// The validated, immutable description of one encode (C++ `rt_enc::job`), shared read-only by every band.
struct Job<'a> {
    src: SrcDesc<'a>,
    fmt: Format,
    bytes_per_block: usize,
    num_blocks_x: u32,
    num_blocks_y: u32,
    row_pitch_bytes: usize,
    needed_blocks: u64,
    span_bytes: usize,
    bc7f_flags: u32,
    astc_bc7f_flags: u32,
    /// Output A is always 255 (C++ `m_alpha_const255 = (m_src.m_or[3] == 0xFF)`): BC7 skips the per block alpha scan.
    alpha_const255: bool,
}

/// C++ `rt_enc::validate()`, plus the Rust-only source length check (right after the source size check).
#[allow(clippy::too_many_arguments)]
fn validate<'a>(
    src: &'a [u8],
    width: u32,
    height: u32,
    num_comps: u32,
    src_row_pitch_in_bytes: u32,
    fmt: Format,
    params: &Params,
    dst_row_pitch_in_blocks: u32,
) -> Result<Job<'a>, Error> {
    if width == 0 || height == 0 {
        return Err(Error::ZeroSize);
    }
    if !(1..=4).contains(&num_comps) {
        return Err(Error::NumComps);
    }
    if params.swizzle.iter().any(|&s| s > 5 && s != SWIZZLE_DEFAULT) {
        return Err(Error::Swizzle);
    }
    // (The C++ checks m_bc1_flags here; there is no BC1 in this crate.)
    if !bc7f_flags_valid(params.bc7f_flags) {
        return Err(Error::Bc7fFlags);
    }
    if !bc7f_flags_valid(params.astc_bc7f_flags) {
        return Err(Error::AstcBc7fFlags);
    }

    // Source: rows of width * num_comps bytes, pitch bytes apart.
    let row_bytes = u64::from(width) * u64::from(num_comps);
    let src_pitch = if src_row_pitch_in_bytes != 0 { u64::from(src_row_pitch_in_bytes) } else { row_bytes };
    if src_pitch < row_bytes {
        return Err(Error::SrcPitch);
    }
    let size_max = usize::MAX as u64;
    if row_bytes > size_max || u64::from(height - 1) > (size_max - row_bytes) / src_pitch {
        return Err(Error::SrcSizeOverflow);
    }
    // Fits usize (so u64) by the check above.
    let src_needed = u64::from(height - 1) * src_pitch + row_bytes;
    if src_needed > src.len() as u64 {
        return Err(Error::SrcTooSmall);
    }

    let bytes_per_block = bytes_per_block(fmt);
    let d = dst_layout(width, height, dst_row_pitch_in_blocks, bytes_per_block)?;

    // src_pitch <= src_needed <= usize::MAX with 2+ rows; with one row it is never multiplied by a nonzero row.
    let pitch = usize::try_from(src_pitch).unwrap_or(usize::MAX);
    let swizzle = resolve_swizzle(params.swizzle);
    let src = SrcDesc::new(src, width, height, num_comps, pitch, swizzle);
    let alpha_const255 = src.or[3] == 0xFF;
    Ok(Job {
        src,
        fmt,
        bytes_per_block,
        num_blocks_x: d.num_blocks_x,
        num_blocks_y: d.num_blocks_y,
        row_pitch_bytes: d.row_pitch_bytes,
        needed_blocks: d.total_blocks,
        span_bytes: d.total_bytes,
        bc7f_flags: params.bc7f_flags
            | if params.bc7_exact_opaque_alpha { C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA } else { 0 },
        astc_bc7f_flags: params.astc_bc7f_flags,
        alpha_const255,
    })
}

// ---------------------------------------------------------------------------------------------------------------------
// Encoding.

/// C++ `rt_enc::encode_block()`: one block, the same encoder calls.
fn encode_block(j: &Job<'_>, px: &[ColorRgba; 16], out: &mut [u8; 16]) {
    match j.fmt {
        Format::Bc7Rgba => {
            if j.alpha_const255 {
                bc7f::bc7f::fast_pack_bc7_auto_rgb(out, px, j.bc7f_flags);
            } else {
                bc7f::bc7f::fast_pack_bc7_auto_rgba(out, px, j.bc7f_flags);
            }
        }
        Format::AstcLdr4x4Rgba => {
            // Returns false only on an internal failure (it has then written a zero block), as in the C++: not a reason
            // to fail the call.
            let _ = xuastc_dec::bc7f_astc::fast_pack_astc(out, px, j.astc_bc7f_flags);
        }
    }
}

/// C++ `rt_enc::encode_rows()`: block rows `[by_begin, by_end)` into `out`, which starts at block row `by_begin`'s first
/// byte and ends at or after block row `by_end - 1`'s last block.
fn encode_rows(j: &Job<'_>, by_begin: u32, by_end: u32, out: &mut [u8]) {
    let mut px = [[0u8; 4]; 16];
    let row_bytes = j.num_blocks_x as usize * j.bytes_per_block;
    for (by, row) in (by_begin..by_end).zip(out.chunks_mut(j.row_pitch_bytes.max(1))) {
        let Some(row) = row.get_mut(..row_bytes) else {
            debug_assert!(false, "rt_encode: block row past the output span");
            return;
        };
        for (bx, blk) in (0u32..).zip(row.chunks_exact_mut(16)) {
            j.src.fetch_block(bx, by, &mut px);
            if let Ok(blk) = <&mut [u8; 16]>::try_from(blk) {
                encode_block(j, &px, blk);
            }
        }
    }
}

/// The block rows per band for `total_threads` threads, or `None` to encode serially (C++ `rt_enc::block_rows_per_band()`,
/// KEEP IN SYNC; `total_threads <= 1` stands for the C++ "threading not allowed / no job pool / a 1-thread pool").
fn block_rows_per_band(num_blocks_x: u32, num_blocks_y: u32, total_threads: u32) -> Option<u32> {
    if u64::from(num_blocks_x) * u64::from(num_blocks_y) < u64::from(MIN_THREADED_BLOCKS) {
        return None;
    }
    if total_threads <= 1 {
        return None;
    }
    let target_num_bands = total_threads.min(MAX_THREADS) * 4;
    let min_block_rows =
        (u64::from(MIN_BLOCKS_PER_BAND) + u64::from(num_blocks_x) - 1) / u64::from(num_blocks_x.max(1));
    // min(min_block_rows, num_blocks_y) fits u32.
    let min_rows = u32::try_from(min_block_rows.min(u64::from(num_blocks_y))).unwrap_or(num_blocks_y);
    let rows = num_blocks_y.div_ceil(target_num_bands).max(min_rows).max(1);
    (rows < num_blocks_y).then_some(rows)
}

/// The thread count [`Params::threads`] stands for (0 = all logical CPUs).
fn effective_threads(threads: usize) -> u32 {
    let n = if threads == 0 { std::thread::available_parallelism().map_or(1, std::num::NonZero::get) } else { threads };
    u32::try_from(n).unwrap_or(u32::MAX)
}

/// C++ `rt_enc::run()`: serially on the calling thread, or in parallel bands; byte-identical either way. `span` is the
/// output from the first byte to the end of the last block.
fn run(j: &Job<'_>, span: &mut [u8], threads: usize) {
    let total_threads = effective_threads(threads);
    let Some(rows_per_band) = block_rows_per_band(j.num_blocks_x, j.num_blocks_y, total_threads) else {
        encode_rows(j, 0, j.num_blocks_y, span);
        return;
    };
    let num_bands = j.num_blocks_y.div_ceil(rows_per_band); // >= 2
    // rows_per_band < num_blocks_y, so this is below span_bytes.
    let band_bytes = (rows_per_band as usize).saturating_mul(j.row_pitch_bytes).max(1);
    let band_range = |band: u32| {
        let b0 = band.saturating_mul(rows_per_band);
        (b0, b0.saturating_add(rows_per_band).min(j.num_blocks_y))
    };

    // Workers take the next band from a shared iterator (disjoint &mut chunks: no unsafe, no data races).
    let work = Mutex::new(span.chunks_mut(band_bytes).zip(0..num_bands));
    let worker = || {
        loop {
            // A poisoned lock can't happen (nothing panics while holding it); recover the guard anyway.
            let next = match work.lock() {
                Ok(mut it) => it.next(),
                Err(poisoned) => poisoned.into_inner().next(),
            };
            let Some((chunk, band)) = next else { break };
            let (b0, b1) = band_range(band);
            encode_rows(j, b0, b1, chunk);
        }
    };
    // total_threads >= 2 and num_bands >= 2 here, so helpers >= 1.
    let helpers = total_threads.min(MAX_THREADS).min(num_bands) - 1;
    std::thread::scope(|s| {
        for _ in 0..helpers {
            // If the OS refuses a thread, the threads started so far and the calling thread finish the bands.
            if std::thread::Builder::new().spawn_scoped(s, worker).is_err() {
                break;
            }
        }
        worker();
    });
}

#[cfg(test)]
mod tests;
