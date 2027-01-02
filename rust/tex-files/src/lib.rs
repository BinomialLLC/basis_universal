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

//! GPU texture file writers shared by the `xuastc-dec` and `rt-pack` tools: `.astc`, `.dds` (BC7; the `basisu -unpack` and
//! the `basisu_pack` header flavours) and uncompressed `.ktx2`, plus atomic file output.
//!
//! * [`astc_file`]: the `.astc` reader and writer (16-byte header, raw blocks), moved from `xuastc-dec-cli`;
//! * [`dds`]: BC7 `.dds` headers and files, in the `basisu -unpack` flavour (`xuastc-dec unpack`) and the `basisu_pack`
//!   flavour (`rt-pack`); the unpack flavour moved from `xuastc-dec-cli`;
//! * [`ktx2`]: an uncompressed `.ktx2` writer for one BC7 or ASTC LDR 4x4 level, as `basisu_pack -ktx2_no_zstandard`;
//! * [`WriteError`]: why a `.dds` / `.ktx2` writer refused its arguments;
//! * [`outfile`]: atomic output files ("we write a valid file or we do not write a file"), moved from `xuastc-dec-cli`.
//!
//! No dependencies. Nothing here panics on bad input.
#![forbid(unsafe_code)]
#![deny(clippy::panic, clippy::todo, clippy::unimplemented)]
#![warn(clippy::unwrap_used, clippy::expect_used, clippy::indexing_slicing)]

pub mod astc_file;
pub mod dds;
pub mod ktx2;
pub mod outfile;

/// The first line the tools (`xuastc-dec`, `rt-pack`) print when built with debug assertions, so a debug binary is never
/// mistaken for a release one. Same text as the C++ tools' banner (`encoder/basisu_debug_build.h`).
pub const DEBUG_BUILD_BANNER: &str = "DEBUG build (assertions enabled)";

/// Writes [`DEBUG_BUILD_BANNER`] and a newline to `w` if `debug_assertions` is true, else nothing. Each tool's `main` calls
/// it first, before any other output, with `cfg!(debug_assertions)` (evaluated in the binary, not in this library). It is
/// neither a warning nor a status line: `--quiet` does not hide it.
///
/// # Errors
///
/// The error of the write to `w`.
pub fn write_debug_build_banner(w: &mut impl std::io::Write, debug_assertions: bool) -> std::io::Result<()> {
    if debug_assertions { writeln!(w, "{DEBUG_BUILD_BANNER}") } else { Ok(()) }
}

/// Why a container writer ([`dds`], [`ktx2`]) could not build a file from its arguments.
#[non_exhaustive]
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum WriteError {
    /// The width or height is 0.
    ZeroDimension {
        /// Width.
        width: u32,
        /// Height.
        height: u32,
    },
    /// The block data doesn't have the size the dimensions need.
    BlockDataLength {
        /// The bytes needed.
        expected: u64,
        /// The bytes given.
        actual: u64,
    },
    /// A size or offset doesn't fit the container's header fields.
    TooLarge,
    /// The `KTXwriter` string contains a NUL byte.
    WriterContainsNul,
    /// The images of a `.dds` file are inconsistent (what is wrong).
    Inconsistent(&'static str),
    /// The output buffer could not be allocated.
    OutOfMemory,
}

impl core::fmt::Display for WriteError {
    fn fmt(&self, f: &mut core::fmt::Formatter<'_>) -> core::fmt::Result {
        match self {
            Self::ZeroDimension { width, height } => write!(f, "invalid image size {width}x{height}"),
            Self::BlockDataLength { expected, actual } => {
                write!(f, "block data is {actual} bytes, the image needs {expected}")
            }
            Self::TooLarge => f.write_str("the image is too large for the container's header fields"),
            Self::WriterContainsNul => f.write_str("the KTXwriter string contains a NUL byte"),
            Self::Inconsistent(what) => write!(f, "inconsistent images: {what}"),
            Self::OutOfMemory => f.write_str("out of memory"),
        }
    }
}

impl std::error::Error for WriteError {}

/// The block data size of `width` x `height` texels in 4x4 blocks of 16 bytes, checked against `actual`.
pub(crate) fn check_blocks(width: u32, height: u32, actual: usize) -> Result<(), WriteError> {
    if width == 0 || height == 0 {
        return Err(WriteError::ZeroDimension { width, height });
    }
    let expected = u64::from(width.div_ceil(4))
        .checked_mul(u64::from(height.div_ceil(4)))
        .and_then(|n| n.checked_mul(16))
        .ok_or(WriteError::TooLarge)?;
    let actual = actual as u64;
    if expected == actual { Ok(()) } else { Err(WriteError::BlockDataLength { expected, actual }) }
}
