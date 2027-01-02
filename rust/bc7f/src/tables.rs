// tables.rs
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

//! The BC7 tables shared by the encoder ([`crate`], C++ `bc7f`) and the decoder ([`crate::bc7u`]).
//!
//! Static tables are the C++ static data (`basisu_transcoder.cpp`, namespace `basist`), generated from
//! the C++ source by `scripts/gen_bc7_tables.py` (in the `bc7f_port` work dir; CRC-32s pinned by the tests below).
//! The two solid-color endpoint tables are computed on first use with the C++ init algorithm
//! (`basisu_transcoder_init()`, `basisu_transcoder.cpp`), like the C++ (which computes them at start-up).

// The table builders mirror the C++ `int` / `uint8_t` / `uint16_t` casts (all values in range).
#![allow(clippy::cast_possible_truncation, clippy::cast_possible_wrap, clippy::cast_sign_loss)]

use std::sync::OnceLock;

/// An 8-bit RGBA color, `[r, g, b, a]` (C++ `basist::color_rgba` / `color32`, 4 bytes).
pub type ColorRgba = [u8; 4];

/// A 16-byte physical BC7 block (C++ `basist::bc7_block`).
pub type Bc7Block = [u8; 16];

// The generated tables (scripts/gen_bc7_tables.py).
/// C++ `g_bc7_weights2` (`basisu_transcoder.cpp`).
pub const G_BC7_WEIGHTS2: [u32; 4] = [0, 21, 43, 64];
/// C++ `g_bc7_weights3`.
pub const G_BC7_WEIGHTS3: [u32; 8] = [0, 9, 18, 27, 37, 46, 55, 64];
/// C++ `g_bc7_weights4`.
pub const G_BC7_WEIGHTS4: [u32; 16] = [0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64];
/// C++ `g_bc7_partition2` (`basisu_transcoder.cpp`): 64 patterns x 16 texels, subset index per texel.
pub const G_BC7_PARTITION2: [u8; 1024] = [
    0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 1, 1, 0, 1,
    1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1,
    0, 0, 1, 1, 0, 0, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 1, 1, 0, 1, 1, 1, 1, 1, 1, 1, 0, 0,
    0, 0, 0, 0, 0, 1, 0, 0, 1, 1, 0, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1,
    1, 1, 0, 0, 0, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 1, 1,
    1, 0, 1, 1, 1, 1, 0, 1, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 1, 1, 0,
    0, 1, 1, 1, 0, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0,
    0, 0, 1, 1, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 1, 0, 0, 0, 1, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1,
    0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 1, 0, 0, 0, 1,
    1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 0, 1, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 1, 1, 1,
    1, 1, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 1, 1, 1, 0, 0, 0, 1, 1, 0, 0, 0, 1, 1,
    1, 0, 0, 0, 1, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 1, 0, 0, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 0, 0, 0,
    1, 1, 1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 0, 1, 0, 1, 1, 0, 1, 0, 0, 0, 1, 1, 0, 0, 1, 1, 1, 1,
    0, 0, 1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 1, 0, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0,
    0, 1, 1, 0, 1, 0, 0, 1, 0, 1, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 1, 1, 0, 0,
    1, 1, 1, 1, 0, 0, 1, 1, 1, 0, 0, 0, 0, 1, 0, 0, 1, 1, 1, 1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 1, 0, 0, 1, 0, 0, 1, 0, 0,
    1, 1, 0, 0, 0, 0, 1, 1, 1, 0, 1, 1, 1, 1, 0, 1, 1, 1, 0, 0, 0, 1, 1, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, 1, 1, 0, 0, 0,
    1, 1, 1, 1, 0, 0, 1, 1, 0, 0, 0, 0, 1, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 1, 0,
    0, 1, 1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 1, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 1, 1, 0, 0, 1, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 1, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 1, 1, 0, 0, 1, 0, 0, 0, 1, 1, 0,
    1, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 1, 1, 0, 1, 1, 0, 0, 1, 0, 0, 1, 0, 1, 1, 0, 0, 0, 1, 1, 1, 0,
    0, 1, 1, 1, 0, 0, 0, 0, 1, 1, 1, 0, 0, 1, 1, 1, 0, 0, 0, 1, 1, 0, 0, 1, 1, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 0, 0, 1,
    0, 1, 1, 0, 0, 0, 1, 1, 0, 0, 1, 1, 1, 0, 0, 1, 0, 1, 1, 1, 1, 1, 1, 0, 1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 1, 0,
    0, 0, 1, 1, 1, 0, 0, 1, 1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 1, 1, 1, 1,
    0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 1, 1, 0, 1, 1, 1,
];
/// C++ `g_bc7_partition3` (`basisu_transcoder.cpp`).
pub const G_BC7_PARTITION3: [u8; 1024] = [
    0, 0, 1, 1, 0, 0, 1, 1, 0, 2, 2, 1, 2, 2, 2, 2, 0, 0, 0, 1, 0, 0, 1, 1, 2, 2, 1, 1, 2, 2, 2, 1, 0, 0, 0, 0, 2, 0,
    0, 1, 2, 2, 1, 1, 2, 2, 1, 1, 0, 2, 2, 2, 0, 0, 2, 2, 0, 0, 1, 1, 0, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 2, 2,
    1, 1, 2, 2, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 2, 2, 0, 0, 2, 2, 0, 0, 2, 2, 0, 0, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0,
    1, 1, 0, 0, 1, 1, 2, 2, 1, 1, 2, 2, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 0, 0, 0, 0, 1, 1, 1, 1,
    1, 1, 1, 1, 2, 2, 2, 2, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 0, 0, 1, 2, 0, 0, 1, 2, 0, 0, 1, 2, 0, 0,
    1, 2, 0, 1, 1, 2, 0, 1, 1, 2, 0, 1, 1, 2, 0, 1, 1, 2, 0, 1, 2, 2, 0, 1, 2, 2, 0, 1, 2, 2, 0, 1, 2, 2, 0, 0, 1, 1,
    0, 1, 1, 2, 1, 1, 2, 2, 1, 2, 2, 2, 0, 0, 1, 1, 2, 0, 0, 1, 2, 2, 0, 0, 2, 2, 2, 0, 0, 0, 0, 1, 0, 0, 1, 1, 0, 1,
    1, 2, 1, 1, 2, 2, 0, 1, 1, 1, 0, 0, 1, 1, 2, 0, 0, 1, 2, 2, 0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 1, 1, 2, 2, 1, 1, 2, 2,
    0, 0, 2, 2, 0, 0, 2, 2, 0, 0, 2, 2, 1, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 2, 2, 2, 0, 2, 2, 2, 0, 0, 0, 1, 0, 0,
    0, 1, 2, 2, 2, 1, 2, 2, 2, 1, 0, 0, 0, 0, 0, 0, 1, 1, 0, 1, 2, 2, 0, 1, 2, 2, 0, 0, 0, 0, 1, 1, 0, 0, 2, 2, 1, 0,
    2, 2, 1, 0, 0, 1, 2, 2, 0, 1, 2, 2, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 1, 2, 0, 0, 1, 2, 1, 1, 2, 2, 2, 2, 2, 2, 0, 1,
    1, 0, 1, 2, 2, 1, 1, 2, 2, 1, 0, 1, 1, 0, 0, 0, 0, 0, 0, 1, 1, 0, 1, 2, 2, 1, 1, 2, 2, 1, 0, 0, 2, 2, 1, 1, 0, 2,
    1, 1, 0, 2, 0, 0, 2, 2, 0, 1, 1, 0, 0, 1, 1, 0, 2, 0, 0, 2, 2, 2, 2, 2, 0, 0, 1, 1, 0, 1, 2, 2, 0, 1, 2, 2, 0, 0,
    1, 1, 0, 0, 0, 0, 2, 0, 0, 0, 2, 2, 1, 1, 2, 2, 2, 1, 0, 0, 0, 0, 0, 0, 0, 2, 1, 1, 2, 2, 1, 2, 2, 2, 0, 2, 2, 2,
    0, 0, 2, 2, 0, 0, 1, 2, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 2, 0, 0, 2, 2, 0, 2, 2, 2, 0, 1, 2, 0, 0, 1, 2, 0, 0, 1,
    2, 0, 0, 1, 2, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 0, 0, 0, 0, 0, 1, 2, 0, 1, 2, 0, 1, 2, 0, 1, 2, 0, 1, 2, 0,
    0, 1, 2, 0, 2, 0, 1, 2, 1, 2, 0, 1, 0, 1, 2, 0, 0, 0, 1, 1, 2, 2, 0, 0, 1, 1, 2, 2, 0, 0, 1, 1, 0, 0, 1, 1, 1, 1,
    2, 2, 2, 2, 0, 0, 0, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0, 1, 2, 2, 2, 2, 2, 2, 2, 2, 0, 0, 0, 0, 0, 0, 0, 0, 2, 1, 2, 1,
    2, 1, 2, 1, 0, 0, 2, 2, 1, 1, 2, 2, 0, 0, 2, 2, 1, 1, 2, 2, 0, 0, 2, 2, 0, 0, 1, 1, 0, 0, 2, 2, 0, 0, 1, 1, 0, 2,
    2, 0, 1, 2, 2, 1, 0, 2, 2, 0, 1, 2, 2, 1, 0, 1, 0, 1, 2, 2, 2, 2, 2, 2, 2, 2, 0, 1, 0, 1, 0, 0, 0, 0, 2, 1, 2, 1,
    2, 1, 2, 1, 2, 1, 2, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 2, 2, 2, 2, 0, 2, 2, 2, 0, 1, 1, 1, 0, 2, 2, 2, 0, 1,
    1, 1, 0, 0, 0, 2, 1, 1, 1, 2, 0, 0, 0, 2, 1, 1, 1, 2, 0, 0, 0, 0, 2, 1, 1, 2, 2, 1, 1, 2, 2, 1, 1, 2, 0, 2, 2, 2,
    0, 1, 1, 1, 0, 1, 1, 1, 0, 2, 2, 2, 0, 0, 0, 2, 1, 1, 1, 2, 1, 1, 1, 2, 0, 0, 0, 2, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1,
    1, 0, 2, 2, 2, 2, 0, 0, 0, 0, 0, 0, 0, 0, 2, 1, 1, 2, 2, 1, 1, 2, 0, 1, 1, 0, 0, 1, 1, 0, 2, 2, 2, 2, 2, 2, 2, 2,
    0, 0, 2, 2, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 2, 2, 0, 0, 2, 2, 1, 1, 2, 2, 1, 1, 2, 2, 0, 0, 2, 2, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 2, 1, 1, 2, 0, 0, 0, 2, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0, 1, 0, 2, 2, 2, 1, 2, 2, 2, 0, 2, 2, 2,
    1, 2, 2, 2, 0, 1, 0, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 0, 1, 1, 1, 2, 0, 1, 1, 2, 2, 0, 1, 2, 2, 2, 0,
];
/// C++ `g_bc7_table_anchor_index_second_subset` (`basisu_transcoder.cpp`).
pub const G_BC7_TABLE_ANCHOR_INDEX_SECOND_SUBSET: [u8; 64] = [
    15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 2, 8, 2, 2, 8, 8, 15, 2, 8, 2, 2, 8, 8, 2, 2,
    15, 15, 6, 8, 2, 8, 15, 15, 2, 8, 2, 2, 2, 15, 15, 6, 6, 2, 6, 8, 15, 15, 2, 2, 15, 15, 15, 15, 15, 2, 2, 15,
];
/// C++ `g_bc7_table_anchor_index_third_subset_1` (`basisu_transcoder.cpp`).
pub const G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_1: [u8; 64] = [
    3, 3, 15, 15, 8, 3, 15, 15, 8, 8, 6, 6, 6, 5, 3, 3, 3, 3, 8, 15, 3, 3, 6, 10, 5, 8, 8, 6, 8, 5, 15, 15, 8, 15, 3,
    5, 6, 10, 8, 15, 15, 3, 15, 5, 15, 15, 15, 15, 3, 15, 5, 5, 5, 8, 5, 10, 5, 10, 8, 13, 15, 12, 3, 3,
];
/// C++ `g_bc7_table_anchor_index_third_subset_2` (`basisu_transcoder.cpp`).
pub const G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_2: [u8; 64] = [
    15, 8, 8, 3, 15, 15, 3, 8, 15, 15, 15, 15, 15, 15, 15, 8, 15, 8, 15, 3, 15, 8, 15, 8, 3, 15, 6, 10, 15, 15, 10, 8,
    15, 3, 15, 10, 10, 8, 9, 10, 6, 15, 8, 15, 3, 6, 6, 8, 15, 3, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 3, 15, 15, 8,
];

/// C++ `basist::TOTAL_ASTC_BC7_COMMON_PARTITIONS2` (`basisu_transcoder_uastc.h`).
pub const TOTAL_ASTC_BC7_COMMON_PARTITIONS2: u32 = 30;
/// C++ `basist::TOTAL_ASTC_BC7_COMMON_PARTITIONS3`.
pub const TOTAL_ASTC_BC7_COMMON_PARTITIONS3: u32 = 11;

/// C++ `basist::astc_bc7_common_partition2_desc` (`basisu_transcoder_uastc.h`): a BC7 2-subset pattern that equals
/// an ASTC LDR 4x4 2-subset partition (possibly with the two subsets swapped).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct AstcBc7CommonPartition2Desc {
    /// The BC7 2-subset pattern index (0..63).
    pub m_bc7: u8,
    /// The ASTC partition seed (10 bits).
    pub m_astc: u16,
    /// The ASTC subsets are the BC7 subsets swapped.
    pub m_invert: bool,
}

/// C++ `basist::astc_bc7_common_partition3_desc` (`basisu_transcoder_uastc.h`): a BC7 3-subset pattern that equals
/// an ASTC LDR 4x4 3-subset partition up to a subset permutation.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct AstcBc7CommonPartition3Desc {
    /// The BC7 3-subset pattern index (0..63).
    pub m_bc7: u8,
    /// The ASTC partition seed (10 bits).
    pub m_astc: u16,
    /// Row of [`G_ASTC_TO_BC7_PARTITION_INDEX_PERM_TABLES`] mapping each ASTC subset to its BC7 subset.
    pub m_astc_to_bc7_perm: u8,
}

// The four tables below are generated by `scripts/gen_astc_bc7_tables.py` (bc7f_port work dir) from the C++ source
// (CRC-32s pinned by the tests below); never edit them by hand.

/// C++ `basist::g_astc_bc7_common_partitions2` (`basisu_transcoder.cpp`): the BC7 2-subset patterns in common with ASTC LDR 4x4.
pub const G_ASTC_BC7_COMMON_PARTITIONS2: [AstcBc7CommonPartition2Desc; 30] = [
    AstcBc7CommonPartition2Desc { m_bc7: 0, m_astc: 28, m_invert: false },
    AstcBc7CommonPartition2Desc { m_bc7: 1, m_astc: 20, m_invert: false },
    AstcBc7CommonPartition2Desc { m_bc7: 2, m_astc: 16, m_invert: true },
    AstcBc7CommonPartition2Desc { m_bc7: 3, m_astc: 29, m_invert: false },
    AstcBc7CommonPartition2Desc { m_bc7: 4, m_astc: 91, m_invert: true },
    AstcBc7CommonPartition2Desc { m_bc7: 5, m_astc: 9, m_invert: false },
    AstcBc7CommonPartition2Desc { m_bc7: 6, m_astc: 107, m_invert: true },
    AstcBc7CommonPartition2Desc { m_bc7: 7, m_astc: 72, m_invert: true },
    AstcBc7CommonPartition2Desc { m_bc7: 8, m_astc: 149, m_invert: false },
    AstcBc7CommonPartition2Desc { m_bc7: 9, m_astc: 204, m_invert: true },
    AstcBc7CommonPartition2Desc { m_bc7: 10, m_astc: 50, m_invert: false },
    AstcBc7CommonPartition2Desc { m_bc7: 11, m_astc: 114, m_invert: true },
    AstcBc7CommonPartition2Desc { m_bc7: 12, m_astc: 496, m_invert: true },
    AstcBc7CommonPartition2Desc { m_bc7: 13, m_astc: 17, m_invert: true },
    AstcBc7CommonPartition2Desc { m_bc7: 14, m_astc: 78, m_invert: false },
    AstcBc7CommonPartition2Desc { m_bc7: 15, m_astc: 39, m_invert: true },
    AstcBc7CommonPartition2Desc { m_bc7: 17, m_astc: 252, m_invert: true },
    AstcBc7CommonPartition2Desc { m_bc7: 18, m_astc: 828, m_invert: true },
    AstcBc7CommonPartition2Desc { m_bc7: 19, m_astc: 43, m_invert: false },
    AstcBc7CommonPartition2Desc { m_bc7: 20, m_astc: 156, m_invert: false },
    AstcBc7CommonPartition2Desc { m_bc7: 21, m_astc: 116, m_invert: false },
    AstcBc7CommonPartition2Desc { m_bc7: 22, m_astc: 210, m_invert: true },
    AstcBc7CommonPartition2Desc { m_bc7: 23, m_astc: 476, m_invert: true },
    AstcBc7CommonPartition2Desc { m_bc7: 24, m_astc: 273, m_invert: false },
    AstcBc7CommonPartition2Desc { m_bc7: 25, m_astc: 684, m_invert: true },
    AstcBc7CommonPartition2Desc { m_bc7: 26, m_astc: 359, m_invert: false },
    AstcBc7CommonPartition2Desc { m_bc7: 29, m_astc: 246, m_invert: true },
    AstcBc7CommonPartition2Desc { m_bc7: 32, m_astc: 195, m_invert: true },
    AstcBc7CommonPartition2Desc { m_bc7: 33, m_astc: 694, m_invert: true },
    AstcBc7CommonPartition2Desc { m_bc7: 52, m_astc: 524, m_invert: true },
];

/// C++ `basist::g_astc_bc7_common_partitions3` (`basisu_transcoder.cpp`): the BC7 3-subset patterns in common with ASTC LDR 4x4.
pub const G_ASTC_BC7_COMMON_PARTITIONS3: [AstcBc7CommonPartition3Desc; 11] = [
    AstcBc7CommonPartition3Desc { m_bc7: 4, m_astc: 260, m_astc_to_bc7_perm: 0 },
    AstcBc7CommonPartition3Desc { m_bc7: 8, m_astc: 74, m_astc_to_bc7_perm: 5 },
    AstcBc7CommonPartition3Desc { m_bc7: 9, m_astc: 32, m_astc_to_bc7_perm: 5 },
    AstcBc7CommonPartition3Desc { m_bc7: 10, m_astc: 156, m_astc_to_bc7_perm: 2 },
    AstcBc7CommonPartition3Desc { m_bc7: 11, m_astc: 183, m_astc_to_bc7_perm: 2 },
    AstcBc7CommonPartition3Desc { m_bc7: 12, m_astc: 15, m_astc_to_bc7_perm: 0 },
    AstcBc7CommonPartition3Desc { m_bc7: 13, m_astc: 745, m_astc_to_bc7_perm: 4 },
    AstcBc7CommonPartition3Desc { m_bc7: 20, m_astc: 0, m_astc_to_bc7_perm: 1 },
    AstcBc7CommonPartition3Desc { m_bc7: 35, m_astc: 335, m_astc_to_bc7_perm: 1 },
    AstcBc7CommonPartition3Desc { m_bc7: 36, m_astc: 902, m_astc_to_bc7_perm: 5 },
    AstcBc7CommonPartition3Desc { m_bc7: 57, m_astc: 254, m_astc_to_bc7_perm: 0 },
];

/// C++ `basist::g_astc_to_bc7_partition_index_perm_tables` (`basisu_transcoder.cpp`): `[perm][astc_subset]` -> BC7 subset.
pub const G_ASTC_TO_BC7_PARTITION_INDEX_PERM_TABLES: [[u8; 3]; 6] =
    [[0, 1, 2], [1, 2, 0], [2, 0, 1], [2, 1, 0], [0, 2, 1], [1, 0, 2]];

/// The `m_bc7` column of [`G_ASTC_BC7_COMMON_PARTITIONS2`] (derived at compile time: one copy of the table).
/// PORTING NOTE: bc7f's pattern searches read only `m_bc7` (`g_astc_bc7_common_partitions2[i].m_bc7` ->
/// `G_ASTC_BC7_COMMON_PARTITIONS2_BC7[i]`).
pub const G_ASTC_BC7_COMMON_PARTITIONS2_BC7: [u8; 30] = {
    let mut a = [0u8; 30];
    let mut i = 0;
    while i < 30 {
        a[i] = G_ASTC_BC7_COMMON_PARTITIONS2[i].m_bc7;
        i += 1;
    }
    a
};

/// The `m_bc7` column of [`G_ASTC_BC7_COMMON_PARTITIONS3`] (derived at compile time, see
/// [`G_ASTC_BC7_COMMON_PARTITIONS2_BC7`]).
pub const G_ASTC_BC7_COMMON_PARTITIONS3_BC7: [u8; 11] = {
    let mut a = [0u8; 11];
    let mut i = 0;
    while i < 11 {
        a[i] = G_ASTC_BC7_COMMON_PARTITIONS3[i].m_bc7;
        i += 1;
    }
    a
};

/// C++ `BC7ENC_MODE_6_OPTIMAL_INDEX` (`basisu_transcoder_uastc.h`).
pub const BC7ENC_MODE_6_OPTIMAL_INDEX: usize = 5;
/// C++ `BC7ENC_MODE_5_OPTIMAL_INDEX` (`basisu_transcoder_uastc.h`).
pub const BC7ENC_MODE_5_OPTIMAL_INDEX: usize = 1;

/// C++ `basist::endpoint_err` (`basisu_transcoder_uastc.h`): the best 7-bit endpoint pair for a solid value.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct EndpointErr {
    /// Squared error.
    pub m_error: u16,
    /// Low endpoint (7 bits).
    pub m_lo: u8,
    /// High endpoint (7 bits).
    pub m_hi: u8,
}

/// The solid-color tables: C++ `g_bc7_mode_6_optimal_endpoints[256][2]` and `g_bc7_mode_5_optimal_endpoints[256]`.
pub struct OptimalEndpoints {
    /// `[c][pbit]`: mode 6 (7 bits + p-bit), weight index [`BC7ENC_MODE_6_OPTIMAL_INDEX`].
    pub mode6: [[EndpointErr; 2]; 256],
    /// `[c]`: mode 5 (7 bits, MSB replicated), weight index [`BC7ENC_MODE_5_OPTIMAL_INDEX`].
    pub mode5: [EndpointErr; 256],
}

/// Resolves a 256-entry `first_rank` table (storing the lexicographically smallest `(l << 7) | h` reaching each
/// interpolated 8-bit value `k`) into exact nearest-reachable `EndpointErr` entries with identical tie-breaking to
/// the original `c -> l -> h` brute-force search (C++ `uastc_init()` `resolve_bc7_optimal_7bit`, commit `1546d3e6`).
fn resolve_bc7_optimal_7bit(first_rank: &[u16; 256], mut write_dst: impl FnMut(usize, EndpointErr)) {
    for c in 0..256usize {
        let mut best_rank = first_rank[c];
        let mut d = 0usize;
        if best_rank == u16::MAX {
            for dist in 1..256usize {
                let mut r = u16::MAX;
                if let Some(lo) = c.checked_sub(dist) {
                    r = first_rank[lo];
                }
                if c + dist <= 255 {
                    r = r.min(first_rank[c + dist]);
                }
                if r != u16::MAX {
                    best_rank = r;
                    d = dist;
                    break;
                }
            }
        }
        debug_assert!(best_rank != u16::MAX);
        write_dst(
            c,
            EndpointErr { m_error: (d * d) as u16, m_lo: (best_rank >> 7) as u8, m_hi: (best_rank & 127) as u8 },
        );
    }
}

/// The solid-color endpoint tables, computed once via exact loop inversion (C++ `uastc_init()`, commit `1546d3e6`).
#[must_use]
pub fn optimal_endpoints() -> &'static OptimalEndpoints {
    static T: OnceLock<OptimalEndpoints> = OnceLock::new();
    T.get_or_init(|| {
        let mut t =
            OptimalEndpoints { mode6: [[EndpointErr::default(); 2]; 256], mode5: [EndpointErr::default(); 256] };
        // BC7 777.1 (mode 6) — exact loop inversion (16,384 iters per p-bit instead of 4.19M)
        {
            let w6 = G_BC7_WEIGHTS4[BC7ENC_MODE_6_OPTIMAL_INDEX];
            let iw6 = 64 - w6;
            for lp in 0..2u32 {
                let mut first_rank = [u16::MAX; 256];
                for l in 0..128u32 {
                    let low = (l << 1) | lp;
                    let low_term = low * iw6 + 32;
                    for h in 0..128u32 {
                        let high = (h << 1) | lp;
                        let k = ((low_term + high * w6) >> 6) as usize;
                        debug_assert!(k < 256);
                        if first_rank[k] == u16::MAX {
                            first_rank[k] = ((l << 7) | h) as u16;
                        }
                    }
                }
                resolve_bc7_optimal_7bit(&first_rank, |c, e| t.mode6[c][lp as usize] = e);
            }
        }
        // BC7 777 (mode 5) — exact loop inversion (16,384 iters instead of 4.19M)
        {
            let w5 = G_BC7_WEIGHTS2[BC7ENC_MODE_5_OPTIMAL_INDEX];
            let iw5 = 64 - w5;
            let mut first_rank = [u16::MAX; 256];
            for l in 0..128u32 {
                let low = (l << 1) | (l >> 6);
                let low_term = low * iw5 + 32;
                for h in 0..128u32 {
                    let high = (h << 1) | (h >> 6);
                    let k = ((low_term + high * w5) >> 6) as usize;
                    debug_assert!(k < 256);
                    if first_rank[k] == u16::MAX {
                        first_rank[k] = ((l << 7) | h) as u16;
                    }
                }
            }
            resolve_bc7_optimal_7bit(&first_rank, |c, e| t.mode5[c] = e);
        }
        t
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn crc32(bytes: impl IntoIterator<Item = u8>) -> u32 {
        let mut crc = 0xFFFF_FFFFu32;
        for b in bytes {
            crc ^= u32::from(b);
            for _ in 0..8 {
                crc = if crc & 1 != 0 { (crc >> 1) ^ 0xEDB8_8320 } else { crc >> 1 };
            }
        }
        !crc
    }

    /// The CRC-32s printed by `scripts/gen_bc7_tables.py` from the C++ source.
    #[test]
    fn static_table_crcs() {
        assert_eq!(crc32(G_BC7_WEIGHTS2.iter().map(|&v| v as u8)), 0x3B05_027E);
        assert_eq!(crc32(G_BC7_WEIGHTS3.iter().map(|&v| v as u8)), 0xEA70_4AFB);
        assert_eq!(crc32(G_BC7_WEIGHTS4.iter().map(|&v| v as u8)), 0x6C7E_4848);
        assert_eq!(crc32(G_BC7_PARTITION2), 0x498F_E02D);
        assert_eq!(crc32(G_BC7_PARTITION3), 0x8925_9050);
        assert_eq!(crc32(G_BC7_TABLE_ANCHOR_INDEX_SECOND_SUBSET), 0x032E_11E3);
        assert_eq!(crc32(G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_1), 0xCE98_8953);
        assert_eq!(crc32(G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_2), 0x94C4_E7EE);
    }

    /// The ASTC / BC7 common partition tables: CRC-32s printed by `scripts/gen_astc_bc7_tables.py`, and the derived
    /// `m_bc7` columns (the values bc7f used before the full tables were added).
    #[test]
    fn astc_bc7_common_partition_tables() {
        let p2 = G_ASTC_BC7_COMMON_PARTITIONS2.iter().flat_map(|e| {
            let a = e.m_astc.to_le_bytes();
            [e.m_bc7, a[0], a[1], u8::from(e.m_invert)]
        });
        assert_eq!(crc32(p2), 0xAC9C_0C86);
        let p3 = G_ASTC_BC7_COMMON_PARTITIONS3.iter().flat_map(|e| {
            let a = e.m_astc.to_le_bytes();
            [e.m_bc7, a[0], a[1], e.m_astc_to_bc7_perm]
        });
        assert_eq!(crc32(p3), 0x618C_1778);
        assert_eq!(crc32(G_ASTC_TO_BC7_PARTITION_INDEX_PERM_TABLES.iter().flatten().copied()), 0xF39D_DC8F);
        assert_eq!(
            G_ASTC_BC7_COMMON_PARTITIONS2_BC7,
            [
                0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 29, 32,
                33, 52
            ]
        );
        assert_eq!(G_ASTC_BC7_COMMON_PARTITIONS3_BC7, [4, 8, 9, 10, 11, 12, 13, 20, 35, 36, 57]);
        assert_eq!(G_ASTC_BC7_COMMON_PARTITIONS2.len(), TOTAL_ASTC_BC7_COMMON_PARTITIONS2 as usize);
        assert_eq!(G_ASTC_BC7_COMMON_PARTITIONS3.len(), TOTAL_ASTC_BC7_COMMON_PARTITIONS3 as usize);
        // Every permutation row is a permutation of 0..3.
        for row in G_ASTC_TO_BC7_PARTITION_INDEX_PERM_TABLES {
            let mut s = row;
            s.sort_unstable();
            assert_eq!(s, [0, 1, 2]);
        }
    }

    /// Mode 5's table is lossless (every 8-bit value reachable), as `pack_mode5_solid` relies on.
    #[test]
    fn mode5_optimal_is_lossless() {
        assert!(optimal_endpoints().mode5.iter().all(|e| e.m_error == 0));
    }

    /// Loop-inverted `optimal_endpoints()` matches both the original brute-force double loop (0 differing entries)
    /// and the C++ `uastc_init()` FNV-1a-64 regression pins (`1546d3e6`).
    #[test]
    fn optimal_endpoints_matches_bruteforce_and_cpp_hashes() {
        let opt = optimal_endpoints();
        let fnv_entry = |mut h: u64, e: EndpointErr| -> u64 {
            for b in [e.m_error as u8, (e.m_error >> 8) as u8, e.m_lo, e.m_hi] {
                h = (h ^ u64::from(b)).wrapping_mul(1_099_511_628_211);
            }
            h
        };
        let mut h6 = 14_695_981_039_346_656_037u64;
        for c in 0..256i32 {
            for lp in 0..2u32 {
                let mut best = EndpointErr { m_error: u16::MAX, m_lo: 0, m_hi: 0 };
                let w = G_BC7_WEIGHTS4[BC7ENC_MODE_6_OPTIMAL_INDEX];
                for l in 0..128u32 {
                    let low = (l << 1) | lp;
                    for h in 0..128u32 {
                        let high = (h << 1) | lp;
                        let k = ((low * (64 - w) + high * w + 32) >> 6) as i32;
                        let err = (k - c) * (k - c);
                        if err < i32::from(best.m_error) {
                            best = EndpointErr { m_error: err as u16, m_lo: l as u8, m_hi: h as u8 };
                        }
                    }
                }
                let got = opt.mode6[c as usize][lp as usize];
                assert_eq!((got.m_error, got.m_lo, got.m_hi), (best.m_error, best.m_lo, best.m_hi));
                h6 = fnv_entry(h6, got);
            }
        }
        assert_eq!(h6, 0xc772_fd6b_6f06_cec7);

        let mut h5 = 14_695_981_039_346_656_037u64;
        let w5 = G_BC7_WEIGHTS2[BC7ENC_MODE_5_OPTIMAL_INDEX];
        for c in 0..256i32 {
            let mut best = EndpointErr { m_error: u16::MAX, m_lo: 0, m_hi: 0 };
            for l in 0..128u32 {
                let low = (l << 1) | (l >> 6);
                for h in 0..128u32 {
                    let high = (h << 1) | (h >> 6);
                    let k = ((low * (64 - w5) + high * w5 + 32) >> 6) as i32;
                    let err = (k - c) * (k - c);
                    if err < i32::from(best.m_error) {
                        best = EndpointErr { m_error: err as u16, m_lo: l as u8, m_hi: h as u8 };
                    }
                }
            }
            let got = opt.mode5[c as usize];
            assert_eq!((got.m_error, got.m_lo, got.m_hi), (best.m_error, best.m_lo, best.m_hi));
            h5 = fnv_entry(h5, got);
        }
        assert_eq!(h5, 0x13a3_6a66_f998_dfc9);
    }
}
