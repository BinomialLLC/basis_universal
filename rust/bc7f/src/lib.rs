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

//! `bc7f`: a safe-Rust port of Basis Universal's real-time analytical BC7 encoder (C++ namespace `bc7f`) and its
//! BC7 decoder (C++ namespace `bc7u`), bit-exact with `transcoder/basisu_transcoder.cpp`.
//!
//! ```
//! use bc7f::bc7f::{C_PACK_BC7_FLAG_DEFAULT, fast_pack_bc7_auto_rgba};
//! use bc7f::bc7u::unpack_bc7;
//!
//! let pixels: [[u8; 4]; 16] = [[255, 128, 0, 255]; 16]; // one 4x4 block, RGBA8, raster order
//! let mut block = [0u8; 16];
//! fast_pack_bc7_auto_rgba(&mut block, &pixels, C_PACK_BC7_FLAG_DEFAULT);
//! let mut out = [[0u8; 4]; 16];
//! assert!(unpack_bc7(&block, &mut out));
//! assert_eq!(out, pixels); // solid blocks are lossless (mode 5)
//! ```
//!
//! Modules: [`bc7f`] (the encoder, C++ `bc7f`; flags `C_PACK_BC7_FLAG_*`), [`bc7u`] (the decoder and the logical
//! block layer, C++ `bc7u`), [`tables`] (the BC7 tables). A straight port of the C++ scalar path: same functions,
//! control flow, math and operation order. No `unsafe`, no dependencies.
//!
//! # Panics
//!
//! The top-level API does not panic on any input in release builds: the encoder entry points
//! (`fast_pack_bc7_auto_rgba`, `fast_pack_bc7_auto_rgb` and the four `fast_pack_bc7_*_analytical` encoders) accept
//! every pixel value and flag combination, and [`bc7u::unpack_bc7`] accepts any 16 bytes. The same holds for the
//! BC7 -> ASTC transcode and `fast_pack_astc`, which live in the `xuastc-dec` crate (`xuastc_dec::bc7f_astc`).
//!
//! The lower-level public helpers in [`bc7u`] and [`bc7f`] (public for cross-checking, one per C++ function) keep the
//! C++ caller contracts: debug builds check them with `debug_assert!`, and out-of-contract arguments may panic. For
//! example `bc7u::quant_endpoint_pbit` requires `iscalep >= 1`.
#![forbid(unsafe_code)]
// Library-only restriction lints (the xuastc-dec set minus `clippy::indexing_slicing`: the straight port indexes
// fixed-size tables and arrays with C++-derived indices, about 2100 sites). Unit tests may use these (clippy.toml).
#![deny(clippy::panic, clippy::todo, clippy::unimplemented)]
#![warn(clippy::unwrap_used, clippy::expect_used)]

pub mod bc7f;
pub mod bc7u;
pub mod tables;

pub use tables::{Bc7Block, ColorRgba};
