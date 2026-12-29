// mod.rs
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

//! XUASTC LDR decoding. The C++ code is authoritative; every item names its original.
//!
//! Submodules so far:
//! * [`arith`]: the range decoder and its adaptive models (`basist::arith`);
//! * [`bits`]: the two plain bit readers (`bitwise_decoder`, `simplified_bitwise_decoder`);
//! * [`dct`]: DCT weight-grid reconstruction (`grid_weight_dct`), with the C++ reference's f32 IDCT basis constants
//!   (`dct_basis`);
//! * [`deblock`]: the CPU deblocking filter on RGBA8 images (serial, banded, threaded) and the deblocking policy;
//! * [`prime`]: XUASTC LDR model priming (prior set 0) and its golden-hash self-check;
//! * [`zstd`]: Zstd side sections: `ruzstd`'s standard decoder with an output cap (track 7);
//! * [`level`], [`block_dec`], `endpoints`, `trial_modes`, [`error`]: the XUASTC LDR stream decoder, symbols to
//!   logical ASTC blocks, for every syntax (0-5), serial or stripe-parallel (track 8);
//! * [`prepared`]: [`PreparedLevel`], the level stream API: validate a level, then decode it into one caller sink per
//!   stripe or into logical blocks (used by [`crate::decoder`]).
//!
//! The image-level API is [`crate::Decoder`]; [`PreparedLevel`] is the one level-stream entry point below it (C++:
//! `astc_ldr_t::xuastc_ldr_decompress_image` with its block callback).

pub mod arith;
pub mod bits;
pub mod block_dec;
pub mod dct;
mod dct_basis;
pub mod deblock;
pub(crate) mod endpoints;
pub mod error;
pub mod level;
mod part_seeds;
pub mod prepared;
pub mod prime;
pub(crate) mod trial_modes;
pub mod zstd;

pub use block_dec::{BlockCoding, BlockMeta, BlockSink, LevelHeader};
pub use error::XuastcError;
pub use level::{DEFAULT_MAX_BLOCKS, DecodedLevel, ExpectedLayout, LevelInfo};
pub use prepared::{PreparedLevel, StripeRows};
