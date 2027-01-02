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

//! Tables of `astc_helpers`: block sizes, the ISE range table,
//! BISE level counts, the trit/quint encode and decode tables, and the dequant / quant / rank tables
//! ([`DequantTables`], [`G_DEQUANT_TABLES`]) with the slow helpers they are built from.
//!
//! Strategy: literal C++ tables are transcribed as `const`; the dequant tables are
//! built at compile time by `const fn`s from the same dequantization functions the runtime API exposes, and a unit
//! test proves them equal to a faithful port of `create_quant_tables` and to the SPEC CRC-32s. No global mutable state.

use std::borrow::Cow;

use super::{
    AstcError, FIRST_VALID_ENDPOINT_ISE_RANGE, FIRST_VALID_WEIGHT_ISE_RANGE, LAST_VALID_ENDPOINT_ISE_RANGE,
    LAST_VALID_WEIGHT_ISE_RANGE, MAX_WEIGHT_INTERPOLANT_VALUE, NUM_ASTC_BLOCK_SIZES, TOTAL_ENDPOINT_ISE_RANGES,
    TOTAL_ISE_RANGES, TOTAL_WEIGHT_ISE_RANGES, assert_no_caller_error, get_ise_levels,
};

/// The 14 ASTC block sizes `(width, height)`, ordered like `BlockSizeIndex` (by texel count). CRC-32 0x3836996C.
///
/// C++: `astc_helpers::g_astc_block_sizes` (`basisu_astc_helpers.h`, declared at 36)
#[rustfmt::skip]
pub const G_ASTC_BLOCK_SIZES: [[u8; 2]; NUM_ASTC_BLOCK_SIZES as usize] = [
    [4, 4],
    [5, 4],
    [5, 5],
    [6, 5],
    [6, 6],
    [8, 5],
    [8, 6],
    [10, 5],
    [10, 6],
    [8, 8],
    [10, 8],
    [10, 10],
    [12, 10],
    [12, 12],
];

/// The ISE range table: `[bits (0..=8), trits (0/1), quints (0/1)]` per range `0..=20`. CRC-32 0x23A59725.
///
/// C++: `astc_helpers::g_ise_range_table` (`basisu_astc_helpers.h`, declared at 126)
#[rustfmt::skip]
pub const G_ISE_RANGE_TABLE: [[i8; 3]; TOTAL_ISE_RANGES as usize] = [
    [1, 0, 0], // 0..1    range 0
    [0, 1, 0], // 0..2    range 1
    [2, 0, 0], // 0..3    range 2
    [0, 0, 1], // 0..4    range 3
    [1, 1, 0], // 0..5    range 4, min endpoint range
    [3, 0, 0], // 0..7    range 5
    [1, 0, 1], // 0..9    range 6
    [2, 1, 0], // 0..11   range 7
    [4, 0, 0], // 0..15   range 8
    [2, 0, 1], // 0..19   range 9
    [3, 1, 0], // 0..23   range 10
    [5, 0, 0], // 0..31   range 11, max weight range
    [3, 0, 1], // 0..39   range 12
    [4, 1, 0], // 0..47   range 13
    [6, 0, 0], // 0..63   range 14
    [4, 0, 1], // 0..79   range 15
    [5, 1, 0], // 0..95   range 16
    [7, 0, 0], // 0..127  range 17
    [5, 0, 1], // 0..159  range 18
    [6, 1, 0], // 0..191  range 19
    [8, 0, 0], // 0..255  range 20
];

/// Number of levels per ISE range. CRC-32 0x38A7C66C (u16 little endian).
///
/// C++: `astc_helpers::g_bise_levels` (`basisu_astc_helpers.h`, declared at 89)
pub const G_BISE_LEVELS: [u16; TOTAL_ISE_RANGES as usize] =
    [2, 3, 4, 5, 6, 8, 10, 12, 16, 20, 24, 32, 40, 48, 64, 80, 96, 128, 160, 192, 256];

/// Quint tuple index `q0 + 5 q1 + 25 q2` -> canonical 7-bit quint code (entry 124 is 7; the C++ comment notes 31
/// decodes the same). C++ file `static`; public here so the cross-checks can compare it. CRC-32 0xA1C29B4B.
///
/// C++: `astc_helpers::g_astc_quint_encode` (`basisu_astc_helpers.h`)
#[rustfmt::skip]
pub const G_ASTC_QUINT_ENCODE: [u8; 125] = [
    0, 1, 2, 3, 4, 8, 9, 10, 11, 12, 16, 17, 18, 19, 20, 24, 25, 26, 27, 28,
    5, 13, 21, 29, 6, 32, 33, 34, 35, 36, 40, 41, 42, 43, 44, 48, 49, 50, 51, 52,
    56, 57, 58, 59, 60, 37, 45, 53, 61, 14, 64, 65, 66, 67, 68, 72, 73, 74, 75, 76,
    80, 81, 82, 83, 84, 88, 89, 90, 91, 92, 69, 77, 85, 93, 22, 96, 97, 98, 99, 100,
    104, 105, 106, 107, 108, 112, 113, 114, 115, 116, 120, 121, 122, 123, 124, 101, 109, 117, 125, 30,
    102, 103, 70, 71, 38, 110, 111, 78, 79, 46, 118, 119, 86, 87, 54, 126, 127, 94, 95, 62,
    39, 47, 55, 63, 7,
];

/// Trit tuple index `t0 + 3 t1 + 9 t2 + 27 t3 + 81 t4` -> canonical 8-bit trit code. C++ file `static`; public here
/// for the cross-checks. CRC-32 0xEAF2C942.
///
/// C++: `astc_helpers::g_astc_trit_encode` (`basisu_astc_helpers.h`)
#[rustfmt::skip]
pub const G_ASTC_TRIT_ENCODE: [u8; 243] = [
    0, 1, 2, 4, 5, 6, 8, 9, 10, 16, 17, 18, 20, 21, 22, 24, 25, 26, 3, 7,
    11, 19, 23, 27, 12, 13, 14, 32, 33, 34, 36, 37, 38, 40, 41, 42, 48, 49, 50, 52,
    53, 54, 56, 57, 58, 35, 39, 43, 51, 55, 59, 44, 45, 46, 64, 65, 66, 68, 69, 70,
    72, 73, 74, 80, 81, 82, 84, 85, 86, 88, 89, 90, 67, 71, 75, 83, 87, 91, 76, 77,
    78, 128, 129, 130, 132, 133, 134, 136, 137, 138, 144, 145, 146, 148, 149, 150, 152, 153, 154, 131,
    135, 139, 147, 151, 155, 140, 141, 142, 160, 161, 162, 164, 165, 166, 168, 169, 170, 176, 177, 178,
    180, 181, 182, 184, 185, 186, 163, 167, 171, 179, 183, 187, 172, 173, 174, 192, 193, 194, 196, 197,
    198, 200, 201, 202, 208, 209, 210, 212, 213, 214, 216, 217, 218, 195, 199, 203, 211, 215, 219, 204,
    205, 206, 96, 97, 98, 100, 101, 102, 104, 105, 106, 112, 113, 114, 116, 117, 118, 120, 121, 122,
    99, 103, 107, 115, 119, 123, 108, 109, 110, 224, 225, 226, 228, 229, 230, 232, 233, 234, 240, 241,
    242, 244, 245, 246, 248, 249, 250, 227, 231, 235, 243, 247, 251, 236, 237, 238, 28, 29, 30, 60,
    61, 62, 92, 93, 94, 156, 157, 158, 188, 189, 190, 220, 221, 222, 31, 63, 95, 159, 191, 223,
    124, 125, 126,
];

/// 8-bit trit code -> the five trits `(t0..t4)` (the Khronos decode procedure evaluated for every input; 13 codes are
/// non-canonical duplicates). C++ file `static` (rule R10 keeps the `S_` name). CRC-32 0x8D5079DA.
///
/// C++: `astc_helpers::s_trit_decode` (`basisu_astc_helpers.h`)
#[rustfmt::skip]
pub const S_TRIT_DECODE: [[u8; 5]; 256] = [
    [0, 0, 0, 0, 0], [1, 0, 0, 0, 0], [2, 0, 0, 0, 0], [0, 0, 2, 0, 0], [0, 1, 0, 0, 0], [1, 1, 0, 0, 0], [2, 1, 0, 0, 0], [1, 0, 2, 0, 0],
    [0, 2, 0, 0, 0], [1, 2, 0, 0, 0], [2, 2, 0, 0, 0], [2, 0, 2, 0, 0], [0, 2, 2, 0, 0], [1, 2, 2, 0, 0], [2, 2, 2, 0, 0], [2, 0, 2, 0, 0],
    [0, 0, 1, 0, 0], [1, 0, 1, 0, 0], [2, 0, 1, 0, 0], [0, 1, 2, 0, 0], [0, 1, 1, 0, 0], [1, 1, 1, 0, 0], [2, 1, 1, 0, 0], [1, 1, 2, 0, 0],
    [0, 2, 1, 0, 0], [1, 2, 1, 0, 0], [2, 2, 1, 0, 0], [2, 1, 2, 0, 0], [0, 0, 0, 2, 2], [1, 0, 0, 2, 2], [2, 0, 0, 2, 2], [0, 0, 2, 2, 2],
    [0, 0, 0, 1, 0], [1, 0, 0, 1, 0], [2, 0, 0, 1, 0], [0, 0, 2, 1, 0], [0, 1, 0, 1, 0], [1, 1, 0, 1, 0], [2, 1, 0, 1, 0], [1, 0, 2, 1, 0],
    [0, 2, 0, 1, 0], [1, 2, 0, 1, 0], [2, 2, 0, 1, 0], [2, 0, 2, 1, 0], [0, 2, 2, 1, 0], [1, 2, 2, 1, 0], [2, 2, 2, 1, 0], [2, 0, 2, 1, 0],
    [0, 0, 1, 1, 0], [1, 0, 1, 1, 0], [2, 0, 1, 1, 0], [0, 1, 2, 1, 0], [0, 1, 1, 1, 0], [1, 1, 1, 1, 0], [2, 1, 1, 1, 0], [1, 1, 2, 1, 0],
    [0, 2, 1, 1, 0], [1, 2, 1, 1, 0], [2, 2, 1, 1, 0], [2, 1, 2, 1, 0], [0, 1, 0, 2, 2], [1, 1, 0, 2, 2], [2, 1, 0, 2, 2], [1, 0, 2, 2, 2],
    [0, 0, 0, 2, 0], [1, 0, 0, 2, 0], [2, 0, 0, 2, 0], [0, 0, 2, 2, 0], [0, 1, 0, 2, 0], [1, 1, 0, 2, 0], [2, 1, 0, 2, 0], [1, 0, 2, 2, 0],
    [0, 2, 0, 2, 0], [1, 2, 0, 2, 0], [2, 2, 0, 2, 0], [2, 0, 2, 2, 0], [0, 2, 2, 2, 0], [1, 2, 2, 2, 0], [2, 2, 2, 2, 0], [2, 0, 2, 2, 0],
    [0, 0, 1, 2, 0], [1, 0, 1, 2, 0], [2, 0, 1, 2, 0], [0, 1, 2, 2, 0], [0, 1, 1, 2, 0], [1, 1, 1, 2, 0], [2, 1, 1, 2, 0], [1, 1, 2, 2, 0],
    [0, 2, 1, 2, 0], [1, 2, 1, 2, 0], [2, 2, 1, 2, 0], [2, 1, 2, 2, 0], [0, 2, 0, 2, 2], [1, 2, 0, 2, 2], [2, 2, 0, 2, 2], [2, 0, 2, 2, 2],
    [0, 0, 0, 0, 2], [1, 0, 0, 0, 2], [2, 0, 0, 0, 2], [0, 0, 2, 0, 2], [0, 1, 0, 0, 2], [1, 1, 0, 0, 2], [2, 1, 0, 0, 2], [1, 0, 2, 0, 2],
    [0, 2, 0, 0, 2], [1, 2, 0, 0, 2], [2, 2, 0, 0, 2], [2, 0, 2, 0, 2], [0, 2, 2, 0, 2], [1, 2, 2, 0, 2], [2, 2, 2, 0, 2], [2, 0, 2, 0, 2],
    [0, 0, 1, 0, 2], [1, 0, 1, 0, 2], [2, 0, 1, 0, 2], [0, 1, 2, 0, 2], [0, 1, 1, 0, 2], [1, 1, 1, 0, 2], [2, 1, 1, 0, 2], [1, 1, 2, 0, 2],
    [0, 2, 1, 0, 2], [1, 2, 1, 0, 2], [2, 2, 1, 0, 2], [2, 1, 2, 0, 2], [0, 2, 2, 2, 2], [1, 2, 2, 2, 2], [2, 2, 2, 2, 2], [2, 0, 2, 2, 2],
    [0, 0, 0, 0, 1], [1, 0, 0, 0, 1], [2, 0, 0, 0, 1], [0, 0, 2, 0, 1], [0, 1, 0, 0, 1], [1, 1, 0, 0, 1], [2, 1, 0, 0, 1], [1, 0, 2, 0, 1],
    [0, 2, 0, 0, 1], [1, 2, 0, 0, 1], [2, 2, 0, 0, 1], [2, 0, 2, 0, 1], [0, 2, 2, 0, 1], [1, 2, 2, 0, 1], [2, 2, 2, 0, 1], [2, 0, 2, 0, 1],
    [0, 0, 1, 0, 1], [1, 0, 1, 0, 1], [2, 0, 1, 0, 1], [0, 1, 2, 0, 1], [0, 1, 1, 0, 1], [1, 1, 1, 0, 1], [2, 1, 1, 0, 1], [1, 1, 2, 0, 1],
    [0, 2, 1, 0, 1], [1, 2, 1, 0, 1], [2, 2, 1, 0, 1], [2, 1, 2, 0, 1], [0, 0, 1, 2, 2], [1, 0, 1, 2, 2], [2, 0, 1, 2, 2], [0, 1, 2, 2, 2],
    [0, 0, 0, 1, 1], [1, 0, 0, 1, 1], [2, 0, 0, 1, 1], [0, 0, 2, 1, 1], [0, 1, 0, 1, 1], [1, 1, 0, 1, 1], [2, 1, 0, 1, 1], [1, 0, 2, 1, 1],
    [0, 2, 0, 1, 1], [1, 2, 0, 1, 1], [2, 2, 0, 1, 1], [2, 0, 2, 1, 1], [0, 2, 2, 1, 1], [1, 2, 2, 1, 1], [2, 2, 2, 1, 1], [2, 0, 2, 1, 1],
    [0, 0, 1, 1, 1], [1, 0, 1, 1, 1], [2, 0, 1, 1, 1], [0, 1, 2, 1, 1], [0, 1, 1, 1, 1], [1, 1, 1, 1, 1], [2, 1, 1, 1, 1], [1, 1, 2, 1, 1],
    [0, 2, 1, 1, 1], [1, 2, 1, 1, 1], [2, 2, 1, 1, 1], [2, 1, 2, 1, 1], [0, 1, 1, 2, 2], [1, 1, 1, 2, 2], [2, 1, 1, 2, 2], [1, 1, 2, 2, 2],
    [0, 0, 0, 2, 1], [1, 0, 0, 2, 1], [2, 0, 0, 2, 1], [0, 0, 2, 2, 1], [0, 1, 0, 2, 1], [1, 1, 0, 2, 1], [2, 1, 0, 2, 1], [1, 0, 2, 2, 1],
    [0, 2, 0, 2, 1], [1, 2, 0, 2, 1], [2, 2, 0, 2, 1], [2, 0, 2, 2, 1], [0, 2, 2, 2, 1], [1, 2, 2, 2, 1], [2, 2, 2, 2, 1], [2, 0, 2, 2, 1],
    [0, 0, 1, 2, 1], [1, 0, 1, 2, 1], [2, 0, 1, 2, 1], [0, 1, 2, 2, 1], [0, 1, 1, 2, 1], [1, 1, 1, 2, 1], [2, 1, 1, 2, 1], [1, 1, 2, 2, 1],
    [0, 2, 1, 2, 1], [1, 2, 1, 2, 1], [2, 2, 1, 2, 1], [2, 1, 2, 2, 1], [0, 2, 1, 2, 2], [1, 2, 1, 2, 2], [2, 2, 1, 2, 2], [2, 1, 2, 2, 2],
    [0, 0, 0, 1, 2], [1, 0, 0, 1, 2], [2, 0, 0, 1, 2], [0, 0, 2, 1, 2], [0, 1, 0, 1, 2], [1, 1, 0, 1, 2], [2, 1, 0, 1, 2], [1, 0, 2, 1, 2],
    [0, 2, 0, 1, 2], [1, 2, 0, 1, 2], [2, 2, 0, 1, 2], [2, 0, 2, 1, 2], [0, 2, 2, 1, 2], [1, 2, 2, 1, 2], [2, 2, 2, 1, 2], [2, 0, 2, 1, 2],
    [0, 0, 1, 1, 2], [1, 0, 1, 1, 2], [2, 0, 1, 1, 2], [0, 1, 2, 1, 2], [0, 1, 1, 1, 2], [1, 1, 1, 1, 2], [2, 1, 1, 1, 2], [1, 1, 2, 1, 2],
    [0, 2, 1, 1, 2], [1, 2, 1, 1, 2], [2, 2, 1, 1, 2], [2, 1, 2, 1, 2], [0, 2, 2, 2, 2], [1, 2, 2, 2, 2], [2, 2, 2, 2, 2], [2, 1, 2, 2, 2],
];

/// 7-bit quint code -> the three quints `(q0, q1, q2)` (3 codes are non-canonical duplicates). C++ file `static`.
/// CRC-32 0x13956C35.
///
/// C++: `astc_helpers::s_quint_decode` (`basisu_astc_helpers.h`)
#[rustfmt::skip]
pub const S_QUINT_DECODE: [[u8; 3]; 128] = [
    [0, 0, 0], [1, 0, 0], [2, 0, 0], [3, 0, 0], [4, 0, 0], [0, 4, 0], [4, 4, 0], [4, 4, 4],
    [0, 1, 0], [1, 1, 0], [2, 1, 0], [3, 1, 0], [4, 1, 0], [1, 4, 0], [4, 4, 1], [4, 4, 4],
    [0, 2, 0], [1, 2, 0], [2, 2, 0], [3, 2, 0], [4, 2, 0], [2, 4, 0], [4, 4, 2], [4, 4, 4],
    [0, 3, 0], [1, 3, 0], [2, 3, 0], [3, 3, 0], [4, 3, 0], [3, 4, 0], [4, 4, 3], [4, 4, 4],
    [0, 0, 1], [1, 0, 1], [2, 0, 1], [3, 0, 1], [4, 0, 1], [0, 4, 1], [4, 0, 4], [0, 4, 4],
    [0, 1, 1], [1, 1, 1], [2, 1, 1], [3, 1, 1], [4, 1, 1], [1, 4, 1], [4, 1, 4], [1, 4, 4],
    [0, 2, 1], [1, 2, 1], [2, 2, 1], [3, 2, 1], [4, 2, 1], [2, 4, 1], [4, 2, 4], [2, 4, 4],
    [0, 3, 1], [1, 3, 1], [2, 3, 1], [3, 3, 1], [4, 3, 1], [3, 4, 1], [4, 3, 4], [3, 4, 4],
    [0, 0, 2], [1, 0, 2], [2, 0, 2], [3, 0, 2], [4, 0, 2], [0, 4, 2], [2, 0, 4], [3, 0, 4],
    [0, 1, 2], [1, 1, 2], [2, 1, 2], [3, 1, 2], [4, 1, 2], [1, 4, 2], [2, 1, 4], [3, 1, 4],
    [0, 2, 2], [1, 2, 2], [2, 2, 2], [3, 2, 2], [4, 2, 2], [2, 4, 2], [2, 2, 4], [3, 2, 4],
    [0, 3, 2], [1, 3, 2], [2, 3, 2], [3, 3, 2], [4, 3, 2], [3, 4, 2], [2, 3, 4], [3, 3, 4],
    [0, 0, 3], [1, 0, 3], [2, 0, 3], [3, 0, 3], [4, 0, 3], [0, 4, 3], [0, 0, 4], [1, 0, 4],
    [0, 1, 3], [1, 1, 3], [2, 1, 3], [3, 1, 3], [4, 1, 3], [1, 4, 3], [0, 1, 4], [1, 1, 4],
    [0, 2, 3], [1, 2, 3], [2, 2, 3], [3, 2, 3], [4, 2, 3], [2, 4, 3], [0, 2, 4], [1, 2, 4],
    [0, 3, 3], [1, 3, 3], [2, 3, 3], [3, 3, 3], [4, 3, 3], [3, 4, 3], [0, 3, 4], [1, 3, 4],
];

/// `C` values of the endpoint unquantization (Table 103), indexed by `range_index` 0..=10. Function-local `static`
/// in C++ (rule R10).
///
/// C++: `C_vals` in `astc_helpers::dequant_bise_endpoint` (`basisu_astc_helpers.h`)
const DEQUANT_BISE_ENDPOINT_C_VALS: [u8; 11] = [204, 113, 93, 54, 44, 26, 22, 13, 11, 6, 5];

/// Weight dequantization of ISE range 1 (3 levels). Function-local in C++ (rule R10).
///
/// C++: `s_tab_0_2` in `astc_helpers::dequant_bise_weight` (`basisu_astc_helpers.h`)
const DEQUANT_BISE_WEIGHT_TAB_0_2: [u8; 3] = [0, 32, 63];

/// Weight dequantization of ISE range 3 (5 levels). Function-local in C++ (rule R10).
///
/// C++: `s_tab_0_4` in `astc_helpers::dequant_bise_weight` (`basisu_astc_helpers.h`)
const DEQUANT_BISE_WEIGHT_TAB_0_4: [u8; 5] = [0, 16, 32, 47, 63];

/// `C` values of the weight unquantization, indexed by `range_index - 2`. Function-local in C++ (rule R10).
///
/// C++: `C_table` in `astc_helpers::dequant_bise_weight` (`basisu_astc_helpers.h`)
const DEQUANT_BISE_WEIGHT_C_TABLE: [u32; 5] = [50, 28, 23, 13, 11];

/// `(bits, trits, quints)` of an ISE range as `u32`s, `None` outside `0..=20`. Internal helper (no C++ item).
#[allow(clippy::cast_sign_loss)] // table entries are 0..=8
const fn ise_range_row(ise_range: u32) -> Option<(u32, u32, u32)> {
    if ise_range >= TOTAL_ISE_RANGES {
        return None;
    }
    #[allow(clippy::indexing_slicing)] // ise_range < 21 (checked above)
    let row = G_ISE_RANGE_TABLE[ise_range as usize];
    Some((row[0] as u32, row[1] as u32, row[2] as u32))
}

/// Replicates the `num_src_bits`-bit pattern `src` MSB-first into `num_dst_bits` bits: ORs `src << shift` (or
/// `src >> -shift`) for `shift = nd - ns, nd - 2 ns, ...` while `shift > -ns`. C++ Debug-asserts `ns <= nd` and that
/// `src` fits; with `ns == 0` the C++ loops forever (only called with constants >= 1). Rust: `None` when `ns < 1` or a
/// shift would be >= 32 (C++ UB) (SPEC A.16 review additions, rule R8); otherwise the C++ result bit for bit.
///
/// C++: `astc_helpers::bit_replication_scale` (`basisu_astc_helpers.h`)
#[allow(clippy::cast_sign_loss, clippy::cast_possible_truncation)] // shifts are range-checked before each cast
const fn bit_replication_scale(src: u32, num_src_bits: i32, num_dst_bits: i32) -> Option<u32> {
    if num_src_bits < 1 {
        return None;
    }
    let ns = num_src_bits as i64;
    let mut dst = 0u32;
    let mut shift = num_dst_bits as i64 - ns;
    while shift > -ns {
        if shift >= 32 || shift <= -32 {
            return None;
        }
        dst |= if shift >= 0 { src << (shift as u32) } else { src >> ((-shift) as u32) };
        shift -= ns;
    }
    Some(dst)
}

/// Dequantizes ISE symbol `val` of endpoint ISE range `ise_range` (4..=20) to 0..=255 (the ASTC endpoint
/// unquantization; SPEC A.2.6). `None` for a range outside 4..=20 (C++: Debug assert, release returns 0) or
/// `val >= levels` (C++: Debug assert; rule R8). The C++ doc comment "ISE ranges 4-11" is stale: all 4..=20 work.
///
/// C++: `astc_helpers::dequant_bise_endpoint` (`basisu_astc_helpers.h`, declared at 294)
#[must_use]
#[allow(clippy::cast_sign_loss, clippy::cast_possible_wrap, clippy::many_single_char_names)] // range_index is 0..=10; a..f mirror the C++
pub const fn dequant_bise_endpoint(val: u32, ise_range: u32) -> Option<u32> {
    if ise_range < FIRST_VALID_ENDPOINT_ISE_RANGE || ise_range > LAST_VALID_ENDPOINT_ISE_RANGE {
        return None;
    }
    let Some(levels) = get_ise_levels(ise_range) else { return None };
    if val >= levels {
        return None;
    }
    match ise_range {
        5 => bit_replication_scale(val, 3, 8),
        8 => bit_replication_scale(val, 4, 8),
        11 => bit_replication_scale(val, 5, 8),
        14 => bit_replication_scale(val, 6, 8),
        17 => bit_replication_scale(val, 7, 8),
        20 => Some(val),
        _ => {
            // Ranges 4, 6, 7, 9, 10, 12, 13, 15, 16, 18, 19 (trits or quints).
            let Some((num_bits, _num_trits, num_quints)) = ise_range_row(ise_range) else { return None };
            // Table 103 row index (basisu_astc_helpers.h).
            let range_index = (num_bits * 2 + if num_quints != 0 { 1 } else { 0 }) as i32 - 2;
            if range_index < 0 || range_index > 10 {
                return None; // unreachable for ranges 4..=20 (C++ Debug assert basisu_astc_helpers.h)
            }
            let bits = val & ((1u32 << num_bits) - 1);
            let tval = val >> num_bits;
            let a = bits & 1;
            let b = (bits >> 1) & 1;
            let c = (bits >> 2) & 1;
            let d = (bits >> 3) & 1;
            let e = (bits >> 4) & 1;
            let f = (bits >> 5) & 1;
            let big_a = if a != 0 { 511 } else { 0 };
            let big_b = match range_index {
                2 => (b << 1) | (b << 2) | (b << 4) | (b << 8),
                3 => (b << 2) | (b << 3) | (b << 8),
                4 => b | (c << 1) | (b << 2) | (c << 3) | (b << 7) | (c << 8),
                5 => c | (b << 1) | (c << 2) | (b << 7) | (c << 8),
                6 => b | (c << 1) | (d << 2) | (b << 6) | (c << 7) | (d << 8),
                7 => c | (d << 1) | (b << 6) | (c << 7) | (d << 8),
                8 => d | (e << 1) | (b << 5) | (c << 6) | (d << 7) | (e << 8),
                9 => e | (b << 5) | (c << 6) | (d << 7) | (e << 8),
                10 => f | (b << 4) | (c << 5) | (d << 6) | (e << 7) | (f << 8),
                _ => 0,
            };
            #[allow(clippy::indexing_slicing)] // range_index is 0..=10 (checked above)
            let big_c = DEQUANT_BISE_ENDPOINT_C_VALS[range_index as usize] as u32;
            let mut u = tval * big_c + big_b;
            u ^= big_a;
            u = (big_a & 0x80) | (u >> 2);
            Some(u)
        }
    }
}

/// Dequantizes ISE symbol `val` of weight ISE range `ise_range` (0..=11) to 0..=64 (the ASTC weight unquantization
/// including the final `if u > 32 { u += 1 }`; SPEC A.2.6). `None` for a range above 11 (C++: Debug assert, release
/// returns 0 or 1) or `val >= levels` (C++: Debug assert, out-of-bounds table read for ranges 1 and 3; rule R8). The
/// C++ doc comment "ISE ranges 0-10" is stale: 0..=11 work.
///
/// C++: `astc_helpers::dequant_bise_weight` (`basisu_astc_helpers.h`, declared at 297)
#[must_use]
#[allow(clippy::many_single_char_names)] // a, b, c mirror the C++
pub const fn dequant_bise_weight(val: u32, ise_range: u32) -> Option<u32> {
    if ise_range > LAST_VALID_WEIGHT_ISE_RANGE {
        return None;
    }
    let Some(levels) = get_ise_levels(ise_range) else { return None };
    if val >= levels {
        return None;
    }
    // val < levels (checked above) keeps every table index in range.
    #[allow(clippy::indexing_slicing)]
    let u = match ise_range {
        0 => {
            if val != 0 {
                63
            } else {
                0
            }
        }
        1 => DEQUANT_BISE_WEIGHT_TAB_0_2[val as usize] as u32,
        2 => match bit_replication_scale(val, 2, 6) {
            Some(v) => v,
            None => return None,
        },
        3 => DEQUANT_BISE_WEIGHT_TAB_0_4[val as usize] as u32,
        5 => match bit_replication_scale(val, 3, 6) {
            Some(v) => v,
            None => return None,
        },
        8 => match bit_replication_scale(val, 4, 6) {
            Some(v) => v,
            None => return None,
        },
        11 => match bit_replication_scale(val, 5, 6) {
            Some(v) => v,
            None => return None,
        },
        _ => {
            // Ranges 4, 6, 7, 9, 10 (trits or quints).
            let Some((num_bits, _num_trits, num_quints)) = ise_range_row(ise_range) else { return None };
            // Table 103 row index (basisu_astc_helpers.h): 2..=6 here.
            let range_index = num_bits * 2 + if num_quints != 0 { 1 } else { 0 };
            if range_index < 2 || range_index > 6 {
                return None; // unreachable for ranges 4, 6, 7, 9, 10
            }
            let bits = val & ((1u32 << num_bits) - 1);
            let big_d = val >> num_bits;
            let a = bits & 1;
            let b = (bits >> 1) & 1;
            let c = (bits >> 2) & 1;
            let big_a = if a == 0 { 0 } else { 0x7F };
            let big_b = if range_index == 4 {
                (b << 6) | (b << 2) | b
            } else if range_index == 5 {
                (b << 6) | (b << 1)
            } else if range_index == 6 {
                (c << 6) | (b << 5) | (c << 1) | b
            } else {
                0
            };
            let big_c = DEQUANT_BISE_WEIGHT_C_TABLE[(range_index - 2) as usize];
            let mut u = big_d * big_c + big_b;
            u ^= big_a;
            (big_a & 0x20) | (u >> 2)
        }
    };
    Some(if u > 32 { u + 1 } else { u })
}

/// Scans ISE symbols `0..levels` in ISE order and returns the first one whose dequantized value is strictly closest
/// to `v` (stopping at error 0; ties go to the lower symbol). The error is computed in `i64`, so it never overflows
/// (C++ `int` subtraction + `labs` is UB only for `v` within 255 of `INT_MIN`).
const fn find_nearest(v: i32, ise_range: u32, weight: bool) -> Option<u32> {
    let Some(total_levels) = get_ise_levels(ise_range) else { return None };
    let mut best_e = i64::MAX;
    let mut best_index = 0u32;
    let mut i = 0u32;
    while i < total_levels {
        let qv = if weight { dequant_bise_weight(i, ise_range) } else { dequant_bise_endpoint(i, ise_range) };
        let Some(qv) = qv else { return None };
        let e = (v as i64 - qv as i64).abs();
        if e < best_e {
            best_e = e;
            best_index = i;
            if best_e == 0 {
                break;
            }
        }
        i += 1;
    }
    Some(best_index)
}

/// The ISE symbol of endpoint range `ise_range` (4..=20) nearest to the 0..=255 value `v` (first strict minimum in
/// ISE order, early out at error 0). Any `v` is accepted, as in release C++. `None` for an invalid range (C++: Debug
/// assert, release UB; rule R8).
///
/// C++: `astc_helpers::find_nearest_bise_endpoint` (`basisu_astc_helpers.h`, declared at 299)
#[must_use]
pub const fn find_nearest_bise_endpoint(v: i32, ise_range: u32) -> Option<u32> {
    if ise_range < FIRST_VALID_ENDPOINT_ISE_RANGE || ise_range > LAST_VALID_ENDPOINT_ISE_RANGE {
        return None;
    }
    find_nearest(v, ise_range, false)
}

/// The ISE symbol of weight range `ise_range` (0..=11) nearest to the 0..=64 value `v` (first strict minimum in ISE
/// order, early out at error 0). C++ Debug-asserts `v <= 64` but release is well defined for any `v`, so Rust accepts
/// any `v` too. `None` for an invalid range (C++: Debug assert, release UB; rule R8).
///
/// C++: `astc_helpers::find_nearest_bise_weight` (`basisu_astc_helpers.h`, declared at 300)
#[must_use]
pub const fn find_nearest_bise_weight(v: i32, ise_range: u32) -> Option<u32> {
    if ise_range > LAST_VALID_WEIGHT_ISE_RANGE {
        return None;
    }
    find_nearest(v, ise_range, true)
}

/// Fills any of the four quantization tables of ISE range `ise_range` (C++ pointers that may be null -> `Option`
/// slices): `val_to_ise[v]` (v in `0..=64` for weights, `0..=255` for endpoints) = nearest symbol;
/// `ise_to_val[nearest(v)] = dequant(nearest(v))` (entries that are nobody's nearest symbol are left untouched,
/// exactly like C++; in practice every symbol is someone's nearest); ranks: identity for bits-only ranges, else the
/// symbols sorted by `(dequant << 16) | symbol` (keys are distinct, so the order equals C++ `std::sort`'s).
///
/// # Errors
/// [`AstcError::InvalidIseRange`] when `ise_range` is not a valid weight (0..=11) / endpoint (4..=20) range for
/// `weight_flag` (C++: Debug assert, release UB); [`AstcError::BufferTooSmall`] when a given slice is shorter than
/// 65 / 256 (`val_to_ise`) or the level count (the others). Nothing is written on error.
///
/// # Panics
/// Debug builds only: `debug_assert!` on every error of this function, which can only come from the calling programmer (mirrors C++ `BASISU_ASSERT_CALLER_ERROR`). Release builds return the error. Data-driven callers use the non-asserting `create_quant_tables_quiet`.
///
/// C++: `astc_helpers::create_quant_tables` (`basisu_astc_helpers.h`, declared at 302)
pub fn create_quant_tables(
    val_to_ise: Option<&mut [u8]>,
    ise_to_val: Option<&mut [u8]>,
    ise_to_rank: Option<&mut [u8]>,
    rank_to_ise: Option<&mut [u8]>,
    ise_range: u32,
    weight_flag: bool,
) -> Result<(), AstcError> {
    let r = create_quant_tables_quiet(val_to_ise, ise_to_val, ise_to_rank, rank_to_ise, ise_range, weight_flag);
    assert_no_caller_error(&r, "create_quant_tables", |_| true);
    r
}

/// Non-asserting variant of [`create_quant_tables`] (identical results, never `debug_assert!`s on its inputs), for paths fed by
/// file / stream data and for the cross-checks.
///
/// # Errors
/// As [`create_quant_tables`].
///
/// C++: `astc_helpers::create_quant_tables` (`basisu_astc_helpers.h`, declared at 302)
pub(crate) fn create_quant_tables_quiet(
    val_to_ise: Option<&mut [u8]>,
    ise_to_val: Option<&mut [u8]>,
    ise_to_rank: Option<&mut [u8]>,
    rank_to_ise: Option<&mut [u8]>,
    ise_range: u32,
    weight_flag: bool,
) -> Result<(), AstcError> {
    let valid = if weight_flag {
        ise_range <= LAST_VALID_WEIGHT_ISE_RANGE
    } else {
        (FIRST_VALID_ENDPOINT_ISE_RANGE..=LAST_VALID_ENDPOINT_ISE_RANGE).contains(&ise_range)
    };
    let (Some(num_levels), true) = (get_ise_levels(ise_range), valid) else {
        return Err(AstcError::InvalidIseRange);
    };
    let num_levels = num_levels as usize;
    let num_dequant_vals = if weight_flag { MAX_WEIGHT_INTERPOLANT_VALUE as usize + 1 } else { 256 };
    let short = |s: &Option<&mut [u8]>, n: usize| s.as_ref().is_some_and(|s| s.len() < n);
    if short(&val_to_ise, num_dequant_vals)
        || short(&ise_to_val, num_levels)
        || short(&ise_to_rank, num_levels)
        || short(&rank_to_ise, num_levels)
    {
        return Err(AstcError::BufferTooSmall);
    }
    let deq =
        |i: u32| if weight_flag { dequant_bise_weight(i, ise_range) } else { dequant_bise_endpoint(i, ise_range) };
    let (mut val_to_ise, mut ise_to_val) = (val_to_ise, ise_to_val);

    for i in 0..num_dequant_vals {
        // i <= 255 and the range is valid: both helpers return Some.
        let v = i32::try_from(i).map_err(|_| AstcError::InvalidIseRange)?;
        let bise_index =
            if weight_flag { find_nearest_bise_weight(v, ise_range) } else { find_nearest_bise_endpoint(v, ise_range) }
                .ok_or(AstcError::InvalidIseRange)?;
        if let Some(t) = val_to_ise.as_deref_mut().and_then(|t| t.get_mut(i)) {
            *t = u8::try_from(bise_index).map_err(|_| AstcError::ValueOutOfRange)?;
        }
        if let Some(t) = ise_to_val.as_deref_mut() {
            let dv = deq(bise_index).ok_or(AstcError::ValueOutOfRange)?;
            if let Some(slot) = t.get_mut(bise_index as usize) {
                // dequantized values are <= 255 (endpoints) / <= 64 (weights); C++ casts to uint8_t.
                *slot = u8::try_from(dv).map_err(|_| AstcError::ValueOutOfRange)?;
            }
        }
    }

    if ise_to_rank.is_none() && rank_to_ise.is_none() {
        return Ok(());
    }
    let (mut ise_to_rank, mut rank_to_ise) = (ise_to_rank, rank_to_ise);
    let (_, trits, quints) = ise_range_row(ise_range).ok_or(AstcError::InvalidIseRange)?;
    let mut order = [0u32; 256];
    if trits == 0 && quints == 0 {
        // Only bits: identity.
        for (i, o) in order.iter_mut().enumerate().take(num_levels) {
            *o = u32::try_from(i).map_err(|_| AstcError::InvalidIseRange)?;
        }
    } else {
        // Keys (dequantized << 16) | symbol, sorted ascending (distinct keys: same order as C++ std::sort).
        for (i, o) in order.iter_mut().enumerate().take(num_levels) {
            let i = u32::try_from(i).map_err(|_| AstcError::InvalidIseRange)?;
            *o = (deq(i).ok_or(AstcError::ValueOutOfRange)? << 16) | i;
        }
        order.get_mut(..num_levels).ok_or(AstcError::BufferTooSmall)?.sort_unstable();
    }
    for (rank, key) in order.iter().enumerate().take(num_levels) {
        let ise_val = key & 0xFF; // C++: (uint8_t)vals[rank]
        if let Some(t) = ise_to_rank.as_deref_mut().and_then(|t| t.get_mut(ise_val as usize)) {
            *t = u8::try_from(rank).map_err(|_| AstcError::ValueOutOfRange)?;
        }
        if let Some(t) = rank_to_ise.as_deref_mut().and_then(|t| t.get_mut(rank)) {
            *t = u8::try_from(ise_val).map_err(|_| AstcError::ValueOutOfRange)?;
        }
    }
    Ok(())
}

/// The four quantization tables of one ISE range.
///
/// C++ uses `basisu::vector<uint8_t>` members. Rust uses `Cow<'static, [u8]>`: the global tables borrow compile-time
/// arrays (no allocation, no global mutable state), and a table that is resized ([`DequantTable::init`]) or written
/// through `to_mut()` owns its bytes, exactly like the C++ vectors. Field names are lower-cased (C++ `m_ISE_to_val` -> `ise_to_val`).
///
/// C++: `astc_helpers::dequant_table` (`basisu_astc_helpers.h`)
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct DequantTable {
    /// Value (0..=64 or 0..=255) -> nearest ISE symbol; 65 or 256 entries. C++: `m_val_to_ise` (`basisu_astc_helpers.h`).
    pub val_to_ise: Cow<'static, [u8]>,
    /// ISE symbol -> dequantized value; `levels` entries. C++: `m_ISE_to_val` (`basisu_astc_helpers.h`).
    pub ise_to_val: Cow<'static, [u8]>,
    /// ISE symbol -> rank (position in value order); `levels` entries. C++: `m_ISE_to_rank` (`basisu_astc_helpers.h`).
    pub ise_to_rank: Cow<'static, [u8]>,
    /// Rank -> ISE symbol (inverse of `ise_to_rank`); `levels` entries. C++: `m_rank_to_ISE` (`basisu_astc_helpers.h`).
    pub rank_to_ise: Cow<'static, [u8]>,
}

/// Resizes like `std::vector::resize`: existing entries are kept, new entries are zero. A no-op (no copy) when the
/// length already matches.
fn resize_cow(v: &mut Cow<'static, [u8]>, n: usize) {
    if v.len() != n {
        v.to_mut().resize(n, 0);
    }
}

impl DequantTable {
    /// An empty table (C++: default-constructed vectors).
    pub const EMPTY: Self = Self {
        val_to_ise: Cow::Borrowed(&[]),
        ise_to_val: Cow::Borrowed(&[]),
        ise_to_rank: Cow::Borrowed(&[]),
        rank_to_ise: Cow::Borrowed(&[]),
    };

    /// Resizes the four vectors, as C++ `resize`: `val_to_ise` to 65 (weights) or 256 entries, the others to
    /// `num_levels`; existing entries are KEPT, new ones are zero (so re-initializing a filled table with its own sizes
    /// changes nothing). Filling them is `create_quant_tables`' job, as in C++.
    ///
    /// C++: `astc_helpers::dequant_table::init` (`basisu_astc_helpers.h`)
    pub fn init(&mut self, weight_flag: bool, num_levels: u32) {
        let v = if weight_flag { MAX_WEIGHT_INTERPOLANT_VALUE as usize + 1 } else { 256 };
        // u32 -> usize is lossless on every supported (>= 32-bit) target.
        let n = usize::try_from(num_levels).unwrap_or(usize::MAX);
        resize_cow(&mut self.val_to_ise, v);
        resize_cow(&mut self.ise_to_val, n);
        resize_cow(&mut self.ise_to_rank, n);
        resize_cow(&mut self.rank_to_ise, n);
    }

    /// The dequantized value of the symbol at `rank`: `ise_to_val[rank_to_ise[rank]]`. `None` when `rank` (or the
    /// stored symbol) is out of range (C++: out-of-bounds read; rule R8).
    ///
    /// C++: `astc_helpers::dequant_table::get_rank_to_val` (`basisu_astc_helpers.h`)
    #[must_use]
    pub fn get_rank_to_val(&self, rank: u32) -> Option<u32> {
        let ise = *self.rank_to_ise.get(usize::try_from(rank).ok()?)?;
        self.ise_to_val.get(usize::from(ise)).map(|&v| u32::from(v))
    }

    /// The rank of the symbol nearest to `val`: `ise_to_rank[val_to_ise[val]]`. `None` when out of range (C++:
    /// out-of-bounds read; rule R8).
    ///
    /// C++: `astc_helpers::dequant_table::get_val_to_rank` (`basisu_astc_helpers.h`)
    #[must_use]
    pub fn get_val_to_rank(&self, val: u32) -> Option<u32> {
        let ise = *self.val_to_ise.get(usize::try_from(val).ok()?)?;
        self.ise_to_rank.get(usize::from(ise)).map(|&v| u32::from(v))
    }
}

impl Default for DequantTable {
    fn default() -> Self {
        Self::EMPTY
    }
}

/// The dequant tables of every weight range (0..=11) and endpoint range (4..=20).
///
/// C++: `astc_helpers::dequant_tables` (`basisu_astc_helpers.h`)
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct DequantTables {
    /// Weight ranges 0..=11 (index = range - 0). C++: `m_weights` (`basisu_astc_helpers.h`).
    pub weights: [DequantTable; TOTAL_WEIGHT_ISE_RANGES as usize],
    /// Endpoint ranges 4..=20 (index = range - 4). C++: `m_endpoints` (`basisu_astc_helpers.h`).
    pub endpoints: [DequantTable; TOTAL_ENDPOINT_ISE_RANGES as usize],
    /// True once the tables are filled. C++: `m_initialized_flag` (`basisu_astc_helpers.h`, default false).
    pub initialized_flag: bool,
}

impl Default for DequantTables {
    /// Empty tables, not initialized (as a default-constructed C++ object).
    fn default() -> Self {
        Self {
            weights: [DequantTable::EMPTY; TOTAL_WEIGHT_ISE_RANGES as usize],
            endpoints: [DequantTable::EMPTY; TOTAL_ENDPOINT_ISE_RANGES as usize],
            initialized_flag: false,
        }
    }
}

impl DequantTables {
    /// The table of weight ISE range `range` (0..=11); `None` outside (C++: Debug assert, release UB; rule R8).
    ///
    /// C++: `astc_helpers::dequant_tables::get_weight_tab` (const) (`basisu_astc_helpers.h`)
    #[must_use]
    pub fn get_weight_tab(&self, range: u32) -> Option<&DequantTable> {
        self.weights.get(usize::try_from(range.checked_sub(FIRST_VALID_WEIGHT_ISE_RANGE)?).ok()?)
    }

    /// Mutable overload of [`DequantTables::get_weight_tab`] (rule R9).
    ///
    /// C++: `astc_helpers::dequant_tables::get_weight_tab` (`basisu_astc_helpers.h`)
    #[must_use]
    pub fn get_weight_tab_mut(&mut self, range: u32) -> Option<&mut DequantTable> {
        self.weights.get_mut(usize::try_from(range.checked_sub(FIRST_VALID_WEIGHT_ISE_RANGE)?).ok()?)
    }

    /// The table of endpoint ISE range `range` (4..=20); `None` outside (C++: Debug assert, release UB; rule R8).
    ///
    /// C++: `astc_helpers::dequant_tables::get_endpoint_tab` (const) (`basisu_astc_helpers.h`)
    #[must_use]
    pub fn get_endpoint_tab(&self, range: u32) -> Option<&DequantTable> {
        self.endpoints.get(usize::try_from(range.checked_sub(FIRST_VALID_ENDPOINT_ISE_RANGE)?).ok()?)
    }

    /// Mutable overload of [`DequantTables::get_endpoint_tab`] (rule R9).
    ///
    /// C++: `astc_helpers::dequant_tables::get_endpoint_tab` (`basisu_astc_helpers.h`)
    #[must_use]
    pub fn get_endpoint_tab_mut(&mut self, range: u32) -> Option<&mut DequantTable> {
        self.endpoints.get_mut(usize::try_from(range.checked_sub(FIRST_VALID_ENDPOINT_ISE_RANGE)?).ok()?)
    }

    /// Fills all 29 tables once (no-op when already initialized). C++ runs `create_quant_tables` per range; Rust
    /// copies the compile-time [`G_DEQUANT_TABLES`], which a unit test proves equal to that.
    ///
    /// C++: `astc_helpers::dequant_tables::init` (`basisu_astc_helpers.h`)
    pub fn init(&mut self) {
        if self.initialized_flag {
            return;
        }
        *self = G_DEQUANT_TABLES.clone();
    }
}

/// Fixed-size storage of one range's tables, built at compile time (internal; no C++ item).
#[derive(Clone, Copy)]
struct QuantArrays {
    val_to_ise: [u8; 256],
    ise_to_val: [u8; 256],
    ise_to_rank: [u8; 256],
    rank_to_ise: [u8; 256],
    num_vals: usize,
    num_levels: usize,
}

/// Compile-time equivalent of `create_quant_tables` for one range (same results; proven by a unit test).
#[allow(
    clippy::indexing_slicing,
    clippy::cast_possible_truncation,
    clippy::cast_possible_wrap,
    clippy::many_single_char_names
)] // indices < 256; values <= 255
const fn build_quant_arrays(ise_range: u32, weight_flag: bool) -> QuantArrays {
    let mut a = QuantArrays {
        val_to_ise: [0; 256],
        ise_to_val: [0; 256],
        ise_to_rank: [0; 256],
        rank_to_ise: [0; 256],
        num_vals: if weight_flag { MAX_WEIGHT_INTERPOLANT_VALUE as usize + 1 } else { 256 },
        num_levels: 0,
    };
    let num_levels = match get_ise_levels(ise_range) {
        Some(n) => n as usize,
        None => 0,
    };
    a.num_levels = num_levels;
    // Dequantized value per symbol (<= 255).
    let mut i = 0;
    while i < num_levels {
        let d = if weight_flag {
            dequant_bise_weight(i as u32, ise_range)
        } else {
            dequant_bise_endpoint(i as u32, ise_range)
        };
        a.ise_to_val[i] = match d {
            Some(v) => v as u8,
            None => 0,
        };
        i += 1;
    }
    // Nearest symbol per value: first strict minimum in symbol order, early out at 0 (as find_nearest_bise_*).
    let mut v = 0;
    while v < a.num_vals {
        let mut best_e = i64::MAX;
        let mut best = 0usize;
        let mut s = 0;
        while s < num_levels {
            let e = (v as i64 - a.ise_to_val[s] as i64).abs();
            if e < best_e {
                best_e = e;
                best = s;
                if e == 0 {
                    break;
                }
            }
            s += 1;
        }
        a.val_to_ise[v] = best as u8;
        v += 1;
    }
    // Ranks: sort symbols by (value, symbol) with an insertion sort (keys distinct).
    let mut keys = [0u32; 256];
    let mut k = 0;
    while k < num_levels {
        keys[k] = ((a.ise_to_val[k] as u32) << 16) | k as u32;
        let mut j = k;
        while j > 0 && keys[j - 1] > keys[j] {
            keys.swap(j - 1, j);
            j -= 1;
        }
        k += 1;
    }
    let mut rank = 0;
    while rank < num_levels {
        let ise = (keys[rank] & 0xFF) as usize;
        a.ise_to_rank[ise] = rank as u8;
        a.rank_to_ise[rank] = ise as u8;
        rank += 1;
    }
    a
}

/// All weight ranges' arrays.
#[allow(clippy::large_stack_arrays)] // compile-time only
const fn build_weight_arrays() -> [QuantArrays; TOTAL_WEIGHT_ISE_RANGES as usize] {
    let mut out = [build_quant_arrays(0, true); TOTAL_WEIGHT_ISE_RANGES as usize];
    let mut i = 1;
    while i < out.len() {
        #[allow(clippy::indexing_slicing, clippy::cast_possible_truncation)] // i < 12
        {
            out[i] = build_quant_arrays(FIRST_VALID_WEIGHT_ISE_RANGE + i as u32, true);
        }
        i += 1;
    }
    out
}

/// All endpoint ranges' arrays.
#[allow(clippy::large_stack_arrays)] // compile-time only
const fn build_endpoint_arrays() -> [QuantArrays; TOTAL_ENDPOINT_ISE_RANGES as usize] {
    let mut out = [build_quant_arrays(FIRST_VALID_ENDPOINT_ISE_RANGE, false); TOTAL_ENDPOINT_ISE_RANGES as usize];
    let mut i = 1;
    while i < out.len() {
        #[allow(clippy::indexing_slicing, clippy::cast_possible_truncation)] // i < 17
        {
            out[i] = build_quant_arrays(FIRST_VALID_ENDPOINT_ISE_RANGE + i as u32, false);
        }
        i += 1;
    }
    out
}

/// Compile-time weight tables (storage behind [`G_DEQUANT_TABLES`]).
static WEIGHT_QUANT_ARRAYS: [QuantArrays; TOTAL_WEIGHT_ISE_RANGES as usize] = build_weight_arrays();
/// Compile-time endpoint tables (storage behind [`G_DEQUANT_TABLES`]).
static ENDPOINT_QUANT_ARRAYS: [QuantArrays; TOTAL_ENDPOINT_ISE_RANGES as usize] = build_endpoint_arrays();

/// The `'static` view of one range's arrays.
const fn table_from(a: &'static QuantArrays) -> DequantTable {
    DequantTable {
        val_to_ise: Cow::Borrowed(a.val_to_ise.split_at(a.num_vals).0),
        ise_to_val: Cow::Borrowed(a.ise_to_val.split_at(a.num_levels).0),
        ise_to_rank: Cow::Borrowed(a.ise_to_rank.split_at(a.num_levels).0),
        rank_to_ise: Cow::Borrowed(a.rank_to_ise.split_at(a.num_levels).0),
    }
}

/// Builds the table views of all ranges. (Written out element by element: `Cow` has drop glue, so array elements
/// cannot be assigned in a `const fn`.)
#[allow(clippy::indexing_slicing)] // constant indices < 12 / < 17
const fn make_dequant_tables(
    w: &'static [QuantArrays; TOTAL_WEIGHT_ISE_RANGES as usize],
    e: &'static [QuantArrays; TOTAL_ENDPOINT_ISE_RANGES as usize],
) -> DequantTables {
    DequantTables {
        weights: [
            table_from(&w[0]),
            table_from(&w[1]),
            table_from(&w[2]),
            table_from(&w[3]),
            table_from(&w[4]),
            table_from(&w[5]),
            table_from(&w[6]),
            table_from(&w[7]),
            table_from(&w[8]),
            table_from(&w[9]),
            table_from(&w[10]),
            table_from(&w[11]),
        ],
        endpoints: [
            table_from(&e[0]),
            table_from(&e[1]),
            table_from(&e[2]),
            table_from(&e[3]),
            table_from(&e[4]),
            table_from(&e[5]),
            table_from(&e[6]),
            table_from(&e[7]),
            table_from(&e[8]),
            table_from(&e[9]),
            table_from(&e[10]),
            table_from(&e[11]),
            table_from(&e[12]),
            table_from(&e[13]),
            table_from(&e[14]),
            table_from(&e[15]),
            table_from(&e[16]),
        ],
        initialized_flag: true,
    }
}

/// The global dequant tables, already initialized (built at compile time; C++ builds them in `init_tables()`).
///
/// C++: `astc_helpers::g_dequant_tables` (`basisu_astc_helpers.h`, declared at 421)
pub static G_DEQUANT_TABLES: DequantTables = make_dequant_tables(&WEIGHT_QUANT_ARRAYS, &ENDPOINT_QUANT_ARRAYS);

/// C++ initializes `g_dequant_tables` and the texel-partition LUT here. Rust builds every table at compile time, so
/// this only calls the (equally empty) `precompute_texel_partitions`, kept for API parity (SPEC A.14).
///
/// C++: `astc_helpers::init_tables` (`basisu_astc_helpers.h`, declared at 422)
pub fn init_tables() {
    super::partition::precompute_texel_partitions();
}

#[cfg(test)]
#[allow(
    clippy::cast_possible_truncation,
    clippy::cast_possible_wrap,
    clippy::many_single_char_names,
    clippy::needless_range_loop
)]
mod tests {
    use super::*;
    use crate::astc_helpers::test_util::crc32;

    fn dequant(r: u32, w: bool) -> &'static DequantTable {
        if w { G_DEQUANT_TABLES.get_weight_tab(r).unwrap() } else { G_DEQUANT_TABLES.get_endpoint_tab(r).unwrap() }
    }

    fn serialize(t: &DequantTable) -> Vec<u8> {
        [&*t.val_to_ise, &*t.ise_to_val, &*t.ise_to_rank, &*t.rank_to_ise].concat()
    }

    #[test]
    fn literal_table_crcs() {
        assert_eq!(crc32(G_ASTC_BLOCK_SIZES.as_flattened()), 0x3836_996C);
        let ise: Vec<u8> = G_ISE_RANGE_TABLE.as_flattened().iter().map(|&v| v.to_le_bytes()[0]).collect();
        assert_eq!(crc32(&ise), 0x23A5_9725);
        let lv: Vec<u8> = G_BISE_LEVELS.iter().flat_map(|v| v.to_le_bytes()).collect();
        assert_eq!(crc32(&lv), 0x38A7_C66C);
        assert_eq!(crc32(&G_ASTC_QUINT_ENCODE), 0xA1C2_9B4B);
        assert_eq!(crc32(&G_ASTC_TRIT_ENCODE), 0xEAF2_C942);
        assert_eq!(crc32(S_TRIT_DECODE.as_flattened()), 0x8D50_79DA);
        assert_eq!(crc32(S_QUINT_DECODE.as_flattened()), 0x1395_6C35);
    }

    #[test]
    fn ise_range_table_pattern() {
        for r in 0..21usize {
            let [b, t, q] = G_ISE_RANGE_TABLE[r];
            assert_eq!(t, i8::from(r % 3 == 1), "trits {r}");
            assert_eq!(q, i8::from(r % 3 == 0 && r != 0), "quints {r}");
            assert!((0..=8).contains(&b));
        }
    }

    /// Encode/decode tables are mutual inverses on canonical codes; 13 trit and 3 quint codes are non-canonical.
    #[test]
    fn trit_quint_tables_inverse_and_noncanonical_counts() {
        for (idx, &code) in G_ASTC_TRIT_ENCODE.iter().enumerate() {
            let t = S_TRIT_DECODE[usize::from(code)];
            let back = usize::from(t[0])
                + 3 * usize::from(t[1])
                + 9 * usize::from(t[2])
                + 27 * usize::from(t[3])
                + 81 * usize::from(t[4]);
            assert_eq!(back, idx);
        }
        for (idx, &code) in G_ASTC_QUINT_ENCODE.iter().enumerate() {
            let q = S_QUINT_DECODE[usize::from(code)];
            assert_eq!(usize::from(q[0]) + 5 * usize::from(q[1]) + 25 * usize::from(q[2]), idx);
        }
        let trit_nc = (0..256usize)
            .filter(|&c| {
                let t = S_TRIT_DECODE[c];
                let i = t.iter().rev().fold(0usize, |a, &d| a * 3 + usize::from(d));
                usize::from(G_ASTC_TRIT_ENCODE[i]) != c
            })
            .count();
        let quint_nc = (0..128usize)
            .filter(|&c| {
                let q = S_QUINT_DECODE[c];
                let i = q.iter().rev().fold(0usize, |a, &d| a * 5 + usize::from(d));
                usize::from(G_ASTC_QUINT_ENCODE[i]) != c
            })
            .count();
        assert_eq!((trit_nc, quint_nc), (13, 3));
    }

    /// The Khronos ASTC decode procedures (SPEC A.2.3), evaluated for every input, equal the transcribed tables.
    #[test]
    fn decode_tables_match_spec_procedures() {
        let bit = |v: u32, i: u32| (v >> i) & 1;
        let bits = |v: u32, hi: u32, lo: u32| (v >> lo) & ((1 << (hi - lo + 1)) - 1);
        for t in 0..256u32 {
            let (c, t4, t3);
            if bits(t, 4, 2) == 7 {
                c = (bits(t, 7, 5) << 2) | bits(t, 1, 0);
                t4 = 2;
                t3 = 2;
            } else {
                c = bits(t, 4, 0);
                if bits(t, 6, 5) == 3 {
                    t4 = 2;
                    t3 = bit(t, 7);
                } else {
                    t4 = bit(t, 7);
                    t3 = bits(t, 6, 5);
                }
            }
            let (t2, t1, t0);
            if bits(c, 1, 0) == 3 {
                t2 = 2;
                t1 = bit(c, 4);
                t0 = (bit(c, 3) << 1) | (bit(c, 2) & !bit(c, 3) & 1);
            } else if bits(c, 3, 2) == 3 {
                t2 = 2;
                t1 = 2;
                t0 = bits(c, 1, 0);
            } else {
                t2 = bit(c, 4);
                t1 = bits(c, 3, 2);
                t0 = (bit(c, 1) << 1) | (bit(c, 0) & !bit(c, 1) & 1);
            }
            let want = [t0, t1, t2, t3, t4].map(|x| u8::try_from(x).unwrap());
            assert_eq!(S_TRIT_DECODE[t as usize], want, "T {t}");
        }
        for q in 0..128u32 {
            let (q0, q1, q2);
            if bits(q, 2, 1) == 3 && bits(q, 6, 5) == 0 {
                q2 = (bit(q, 0) << 2) | ((bit(q, 4) & !bit(q, 0) & 1) << 1) | (bit(q, 3) & !bit(q, 0) & 1);
                q1 = 4;
                q0 = 4;
            } else {
                let c;
                if bits(q, 2, 1) == 3 {
                    q2 = 4;
                    c = (bits(q, 4, 3) << 3) | ((!bit(q, 6) & 1) << 2) | ((!bit(q, 5) & 1) << 1) | bit(q, 0);
                } else {
                    q2 = bits(q, 6, 5);
                    c = bits(q, 4, 0);
                }
                if bits(c, 2, 0) == 5 {
                    q1 = 4;
                    q0 = bits(c, 4, 3);
                } else {
                    q1 = bits(c, 4, 3);
                    q0 = bits(c, 2, 0);
                }
            }
            let want = [q0, q1, q2].map(|x| u8::try_from(x).unwrap());
            assert_eq!(S_QUINT_DECODE[q as usize], want, "Q {q}");
        }
    }

    #[test]
    fn dequant_table_crcs() {
        const WEIGHT: [u32; 12] = [
            0xFC9D_C013,
            0x8790_BC11,
            0x1DC9_284D,
            0x0425_6E1B,
            0x4C10_C03F,
            0xDCB5_D560,
            0x374F_365E,
            0x4BF8_2841,
            0x0113_8635,
            0xFB32_7EF3,
            0x0825_07DA,
            0xE39C_4B7A,
        ];
        const ENDPOINT: [u32; 17] = [
            0xFA55_8E71,
            0x389B_F1D7,
            0x410F_0D36,
            0x9BB9_771B,
            0x01C8_D9F8,
            0x81E2_441C,
            0xA5D1_DB5F,
            0x2475_74C4,
            0xE7DB_0A99,
            0xB145_B428,
            0x2490_89A1,
            0xB78C_5D7F,
            0x1998_6473,
            0x885F_6EB3,
            0x1812_31A8,
            0x55B8_28F3,
            0xB70B_4C26,
        ];
        let mut all_w = Vec::new();
        for (r, want) in (0..12).zip(WEIGHT) {
            let s = serialize(dequant(r, true));
            assert_eq!(crc32(&s), want, "weight range {r}");
            all_w.extend(s);
        }
        let mut all_e = Vec::new();
        for (r, want) in (4..21).zip(ENDPOINT) {
            let s = serialize(dequant(r, false));
            assert_eq!(crc32(&s), want, "endpoint range {r}");
            all_e.extend(s);
        }
        assert_eq!(crc32(&all_w), 0xACA7_7249);
        assert_eq!(crc32(&all_e), 0x370F_375F);
        // SPEC 4.2.2 verified weight lists (two samples).
        assert_eq!(&*dequant(4, true).ise_to_val, &[0, 64, 12, 52, 25, 39]);
        assert_eq!(&*dequant(7, true).ise_to_val, &[0, 64, 17, 47, 5, 59, 23, 41, 11, 53, 28, 36]);
    }

    /// The compile-time tables equal a faithful run of `create_quant_tables` (all four outputs, every range).
    #[test]
    fn const_tables_equal_create_quant_tables() {
        for (w, ranges) in [(true, 0..12u32), (false, 4..21u32)] {
            for r in ranges {
                let levels = get_ise_levels(r).unwrap() as usize;
                let nv = if w { 65 } else { 256 };
                let (mut a, mut b, mut c, mut d) =
                    (vec![0xA5; nv], vec![0xA5; levels], vec![0xA5; levels], vec![0xA5; levels]);
                create_quant_tables_quiet(Some(&mut a), Some(&mut b), Some(&mut c), Some(&mut d), r, w).unwrap();
                let t = dequant(r, w);
                assert_eq!(
                    (&a[..], &b[..], &c[..], &d[..]),
                    (&*t.val_to_ise, &*t.ise_to_val, &*t.ise_to_rank, &*t.rank_to_ise)
                );
                // Every symbol is some value's nearest (so no 0xA5 survived), values distinct.
                for i in 0..levels {
                    let dq = if w { dequant_bise_weight(i as u32, r) } else { dequant_bise_endpoint(i as u32, r) };
                    assert_eq!(dq, Some(u32::from(b[i])));
                    assert_eq!(t.get_rank_to_val(u32::from(c[i])), Some(u32::from(b[i])));
                }
                // Ranks are in ascending value order.
                for k in 1..levels {
                    assert!(t.get_rank_to_val(k as u32).unwrap() > t.get_rank_to_val(k as u32 - 1).unwrap());
                }
                // Optional outputs: each alone gives the same result.
                let mut a2 = vec![0; nv];
                create_quant_tables_quiet(Some(&mut a2), None, None, None, r, w).unwrap();
                assert_eq!(a2, a);
                let mut d2 = vec![0; levels];
                create_quant_tables_quiet(None, None, None, Some(&mut d2), r, w).unwrap();
                assert_eq!(d2, d);
                create_quant_tables_quiet(None, None, None, None, r, w).unwrap();
            }
        }
    }

    #[test]
    fn nearest_matches_brute_force() {
        for r in 4..21u32 {
            let t = dequant(r, false);
            for v in -300..600i32 {
                let n = find_nearest_bise_endpoint(v, r).unwrap();
                let best = t.ise_to_val.iter().map(|&q| (i64::from(v) - i64::from(q)).abs()).min().unwrap();
                let first = t.ise_to_val.iter().position(|&q| (i64::from(v) - i64::from(q)).abs() == best).unwrap();
                assert_eq!(n as usize, first, "endpoint r {r} v {v}");
            }
            assert_eq!(find_nearest_bise_endpoint(i32::MIN, r), Some(0));
            assert!(find_nearest_bise_endpoint(i32::MAX, r).is_some());
        }
        for r in 0..12u32 {
            for v in -100..200i32 {
                assert!(find_nearest_bise_weight(v, r).is_some());
            }
        }
    }

    #[test]
    fn out_of_contract_inputs_are_rejected() {
        for r in [0, 1, 2, 3, 21, 255, u32::MAX] {
            assert_eq!(dequant_bise_endpoint(0, r), None, "{r}");
            assert_eq!(find_nearest_bise_endpoint(0, r), None);
            assert_eq!(create_quant_tables_quiet(None, None, None, None, r, false), Err(AstcError::InvalidIseRange));
            assert!(G_DEQUANT_TABLES.get_endpoint_tab(r).is_none());
        }
        for r in [12, 20, 21, u32::MAX] {
            assert_eq!(dequant_bise_weight(0, r), None);
            assert_eq!(find_nearest_bise_weight(0, r), None);
            assert_eq!(create_quant_tables_quiet(None, None, None, None, r, true), Err(AstcError::InvalidIseRange));
            assert!(G_DEQUANT_TABLES.get_weight_tab(r).is_none());
        }
        for r in 0..21u32 {
            let levels = get_ise_levels(r).unwrap();
            if r <= 11 {
                assert_eq!(dequant_bise_weight(levels, r), None);
            }
            if r >= 4 {
                assert_eq!(dequant_bise_endpoint(levels, r), None);
            }
        }
        let mut short = [0u8; 64];
        assert_eq!(
            create_quant_tables_quiet(Some(&mut short), None, None, None, 0, true),
            Err(AstcError::BufferTooSmall)
        );
        let mut short = [0u8; 5];
        assert_eq!(
            create_quant_tables_quiet(None, None, Some(&mut short), None, 4, false),
            Err(AstcError::BufferTooSmall)
        );
        let t = dequant(4, false);
        assert_eq!(t.get_rank_to_val(6), None);
        assert_eq!(t.get_val_to_rank(256), None);
        assert_eq!(t.get_val_to_rank(u32::MAX), None);
        assert_eq!(bit_replication_scale(1, 0, 8), None);
        assert_eq!(bit_replication_scale(1, 1, 40), None);
        assert_eq!(bit_replication_scale(5, 3, 8), Some(0b1011_0110));
    }

    #[test]
    fn dequant_tables_struct_api() {
        let mut t = DequantTables::default();
        assert!(!t.initialized_flag && t.get_weight_tab(0).unwrap().ise_to_val.is_empty());
        t.init();
        assert_eq!(t, G_DEQUANT_TABLES);
        // C++ dequant_table::init = vector::resize: same sizes keep the contents (and stay borrowed: no copy).
        t.get_weight_tab_mut(3).unwrap().init(true, 5);
        assert_eq!(t, G_DEQUANT_TABLES);
        assert!(matches!(t.get_weight_tab(3).unwrap().ise_to_val, Cow::Borrowed(_)));
        // Growing keeps the prefix and zero-extends; shrinking truncates.
        let tab = t.get_endpoint_tab_mut(4).unwrap();
        tab.init(false, 8);
        assert_eq!(&*tab.ise_to_val, &[0, 255, 51, 204, 102, 153, 0, 0]);
        tab.init(true, 2);
        assert_eq!((tab.val_to_ise.len(), &*tab.ise_to_val), (65, &[0u8, 255][..]));
        let mut fresh = DequantTable::default();
        fresh.init(false, 6);
        assert_eq!((fresh.val_to_ise.len(), &*fresh.rank_to_ise), (256, &[0u8; 6][..]));
        assert!(t.get_endpoint_tab_mut(3).is_none());
        t.init(); // already initialized: no-op, keeps the modified table
        assert_ne!(t, G_DEQUANT_TABLES);
        init_tables();
    }
}
