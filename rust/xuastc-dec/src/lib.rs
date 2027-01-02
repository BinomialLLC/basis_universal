// lib.rs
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

//! `xuastc_dec`: an independent, safe-Rust decoder for XUASTC LDR `.ktx2` files (Basis Universal).
//!
//! Goal: decode XUASTC LDR textures (all profiles, serial or threaded) to ASTC LDR blocks or to uncompressed RGBA8
//! (deblocked per the file's deblocking ID), bit-exact with the C++ Basis Universal transcoder. The C++ code is the
//! authority.
//!
//! Status: the whole decode pipeline works ([`Decoder`]: open a `.ktx2`, enumerate images, decode to ASTC blocks or
//! RGBA8, serial or threaded).
//!
//! ```no_run
//! use xuastc_dec::{DecodeParams, Decoder, ErrorKind};
//!
//! # fn main() -> Result<(), Box<dyn std::error::Error>> {
//! let data = std::fs::read("in.ktx2")?;
//! let dec = match Decoder::new(&data) {
//!     Ok(dec) => dec,
//!     Err(e) if e.kind() == ErrorKind::Unsupported => return Err(format!("not XUASTC LDR: {e}").into()),
//!     Err(e) => return Err(e.into()),
//! };
//! let params = DecodeParams::new().with_threads(0); // all CPUs; the output never depends on it
//! for (level, layer, face) in dec.image_ids() {
//!     let astc = dec.decode_astc(level, layer, face, &params)?; // physical ASTC blocks (the native passthrough)
//!     std::fs::write(format!("L{level}_Y{layer}_F{face}.astc"), astc.to_astc_file())?;
//!     let rgba = dec.decode_rgba8(level, layer, face, &params)?; // width * height * 4 bytes, deblocked per the file
//!     assert_eq!(rgba.pixels.len(), rgba.width as usize * rgba.height as usize * 4);
//! }
//! # Ok(())
//! # }
//! ```
//!
//! API: [`Decoder`], [`DecodeParams`], [`Deblocking`], [`AstcImage`], [`Rgba8Image`], [`DecodeError`] and
//! [`ErrorKind`] (re-exported here) are the decoding API. Every error type has a `kind()` returning an [`ErrorKind`]
//! (a few stable categories) next to its detailed variants. The modules below it are low-level ports that mirror the
//! C++ (names, one function per C++ function) and may change before 1.0: [`ktx2::Ktx2`] (the container),
//! [`xuastc::PreparedLevel`] (one level stream: validate, then decode to sinks or logical blocks),
//! [`astc_helpers`] (ASTC block pack / unpack / decode).
//!
//! Modules:
//! * [`decoder`]: the image decoder ([`Decoder`], [`DecodeParams`], [`Deblocking`]);
//! * [`astc_helpers`]: the port of `transcoder/basisu_astc_helpers.h` (pack, unpack, `decode_block`, tables, BISE, ...);
//! * [`bc7f_astc`]: real-time ASTC LDR 4x4 encoding ([`bc7f_astc::fast_pack_astc`]: 4x4 RGBA8 pixels -> ASTC) and BC7 ->
//!   ASTC LDR 4x4 transcoding ([`bc7f_astc::fast_pack_astc_from_bc7`]), the C++ `bc7f::fast_pack_astc` family;
//! * [`ktx2`]: the KTX2 container parser for XUASTC LDR files;
//! * [`xuastc`]: XUASTC LDR decoding: range coder and models, DCT, Zstd sections, the level
//!   stream decoder (symbols to logical ASTC blocks), the deblocking filter and policy.
//!
//! Rules every module follows:
//! * no `unsafe` (forbidden below);
//! * never panic on input: every value from a file, a physical block or a caller-built logical block is validated and
//!   failures are returned as errors; invariants that hold by construction use `debug_assert!` only;
//! * the library never prints and never exits.
//! * `.get(i)...unwrap_or(default)` on an index proven in range is defensive only (meant to be unreachable).
//!   PORTING NOTE: translate it as checked indexing (Python/JS: also check `i >= 0`), not as a silent default.
#![forbid(unsafe_code)]
// Library-only restriction lints. Unit tests may use these (clippy.toml allow-*-in-tests).
#![warn(clippy::unwrap_used, clippy::expect_used, clippy::indexing_slicing)]
#![deny(clippy::panic, clippy::todo, clippy::unimplemented)]

pub mod astc_helpers;
pub mod bc7f_astc;
pub mod decoder;
mod error_kind;
mod grow;
pub mod ktx2;
pub mod xuastc;

pub use decoder::{
    AstcImage, Bc7Image, DEFAULT_MAX_PIXELS, Deblocking, DecodeError, DecodeParams, Decoder, Rgba8Image,
};
pub use error_kind::ErrorKind;

/// The library version (the `xuastc-dec` package version).
pub const VERSION: &str = env!("CARGO_PKG_VERSION");

#[cfg(test)]
mod tests {
    use super::VERSION;

    #[test]
    fn version_is_semver_like() {
        let parts: Vec<&str> = VERSION.split('.').collect();
        assert_eq!(parts.len(), 3, "{VERSION}");
        assert!(parts.iter().all(|p| !p.is_empty() && p.bytes().all(|b| b.is_ascii_digit())), "{VERSION}");
    }
}
