// block_mode.rs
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

//! ASTC block modes: decoding the 11-bit block mode (`decode_config`, `S_DEC_ROWS`),
//! encoding it (`get_config_bits`) and the block-size helpers.

use super::tables::G_ASTC_BLOCK_SIZES;
use super::unpack::decode_void_extent;
use super::{
    AstcError, BISE_10_LEVELS, BLOCK_SIZE_4X4, BLOCK_SIZE_5X4, BLOCK_SIZE_5X5, BLOCK_SIZE_6X5, BLOCK_SIZE_6X6,
    BLOCK_SIZE_8X5, BLOCK_SIZE_8X6, BLOCK_SIZE_8X8, BLOCK_SIZE_10X5, BLOCK_SIZE_10X6, BLOCK_SIZE_10X8,
    BLOCK_SIZE_10X10, BLOCK_SIZE_12X10, BLOCK_SIZE_12X12, BlockSizeIndex, LogAstcBlock, Uint128,
};

/// True if `0 <= value < 2^num_bits`. C++ Debug-asserts `1 <= num_bits < 31` (its call sites pass 1 or 2; other
/// widths are UB shifts in C++). Rust is total: a negative width gives `false`, a width >= 31 means "any
/// non-negative value".
///
/// C++: `astc_helpers::is_packable` (`basisu_astc_helpers.h`)
fn is_packable(value: i32, num_bits: i32) -> bool {
    match u32::try_from(num_bits) {
        Err(_) => false,
        Ok(n) if n >= 31 => value >= 0,
        Ok(n) => value >= 0 && value < (1i32 << n),
    }
}

/// Encodes the grid size, dual-plane flag and weight range of `log_block` as the 11-bit block mode (ASTC Tables
/// 81-82), trying the rows in the C++ order; the first that fits wins (the encoding is canonical: SPEC A.3.2).
/// `weight_ise_range` values above 11 are not rejected (as in C++): rows using `p << 2` then spill into higher bits,
/// bit-identically to C++.
///
/// # Errors
/// [`AstcError::UnencodableBlockMode`] when no row fits (C++ returns false with `config_bits = 0`).
///
/// C++ file `static`: exposed for verification (the cross-checks) only, hidden from the docs.
///
/// C++: `astc_helpers::get_config_bits` (file `static`, `basisu_astc_helpers.h`)
#[doc(hidden)]
#[allow(clippy::many_single_char_names)] // W, H, P, p as in the C++ and ASTC Table 82
pub fn get_config_bits(log_block: &LogAstcBlock) -> Result<u32, AstcError> {
    let w = i32::from(log_block.grid_width);
    let h = i32::from(log_block.grid_height);
    let r = u32::from(log_block.weight_ise_range);
    let big_p = u32::from(r >= 6); // high precision
    let dp_p = (u32::from(log_block.dual_plane) << 1) | big_p;
    // p from the weight range, then its bits rearranged to p0 p2 p1.
    let mut p = 2 + r - if big_p != 0 { 6 } else { 0 };
    p = (p >> 1) + ((p & 1) << 2);
    // All shifted grid terms below are proven non-negative and small by their is_packable / equality tests.
    let u = |v: i32| u32::try_from(v).unwrap_or(0);

    // W+4 H+2
    if is_packable(w - 4, 2) && is_packable(h - 2, 2) {
        return Ok((dp_p << 9) | (u(w - 4) << 7) | (u(h - 2) << 5) | ((p & 4) << 2) | (p & 3));
    }
    // W+8 H+2
    if is_packable(w - 8, 2) && is_packable(h - 2, 2) {
        return Ok((dp_p << 9) | (u(w - 8) << 7) | (u(h - 2) << 5) | ((p & 4) << 2) | 0b100 | (p & 3));
    }
    // W+2 H+8
    if is_packable(w - 2, 2) && is_packable(h - 8, 2) {
        return Ok((dp_p << 9) | (u(h - 8) << 7) | (u(w - 2) << 5) | ((p & 4) << 2) | 0b1000 | (p & 3));
    }
    // W+2 H+6
    if is_packable(w - 2, 2) && is_packable(h - 6, 1) {
        return Ok((dp_p << 9) | (u(h - 6) << 7) | (u(w - 2) << 5) | ((p & 4) << 2) | 0b1100 | (p & 3));
    }
    // W+2 H+2 (C++ shifts W itself: W = 2 / 3 sets bit 8 and m7 = W - 2)
    if is_packable(w - 2, 1) && is_packable(h - 2, 2) {
        return Ok((dp_p << 9) | (u(w) << 7) | (u(h - 2) << 5) | ((p & 4) << 2) | 0b1100 | (p & 3));
    }
    // 12 H+2
    if w == 12 && is_packable(h - 2, 2) {
        return Ok((dp_p << 9) | (u(h - 2) << 5) | (p << 2));
    }
    // W+2 12
    if h == 12 && is_packable(w - 2, 2) {
        return Ok((dp_p << 9) | (1 << 7) | (u(w - 2) << 5) | (p << 2));
    }
    // 6 10
    if w == 6 && h == 10 {
        return Ok((dp_p << 9) | (3 << 7) | (p << 2));
    }
    // 10 6
    if w == 10 && h == 6 {
        return Ok((dp_p << 9) | (0b1101 << 5) | (p << 2));
    }
    // W+6 H+6 (no dual plane or high precision)
    if dp_p == 0 && is_packable(w - 6, 2) && is_packable(h - 6, 2) {
        return Ok((u(h - 6) << 9) | 0x100 | (u(w - 6) << 5) | (p << 2));
    }
    // Unsupported weight-grid dimensions or configuration.
    Err(AstcError::UnencodableBlockMode)
}

/// One row of the block-mode decode table (ASTC Table 82): bit offsets and sizes of the fields, biases, and the bit
/// positions of `p0 p1 p2`. Field names lower-cased per SPEC A.17 Q16 (C++ `Dp_ofs` -> `dp_ofs`).
///
/// C++ file `static`: exposed for verification (the cross-checks) only, hidden from the docs.
///
/// C++: `astc_helpers::astc_dec_row` (`basisu_astc_helpers.h`)
#[doc(hidden)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct AstcDecRow {
    /// Dual-plane bit (-1: none). C++: `Dp_ofs`.
    pub dp_ofs: i8,
    /// High-precision bit (-1: none). C++: `P_ofs`.
    pub p_ofs: i8,
    /// Grid-width field offset. C++: `W_ofs`.
    pub w_ofs: i8,
    /// Grid-width field size (0: none). C++: `W_size`.
    pub w_size: i8,
    /// Grid-height field offset. C++: `H_ofs`.
    pub h_ofs: i8,
    /// Grid-height field size (0: none). C++: `H_size`.
    pub h_size: i8,
    /// Added to the width field. C++: `W_bias`.
    pub w_bias: i8,
    /// Added to the height field. C++: `H_bias`.
    pub h_bias: i8,
    /// Bit position of `p0`. C++: `p0_ofs`.
    pub p0_ofs: i8,
    /// Bit position of `p1`. C++: `p1_ofs`.
    pub p1_ofs: i8,
    /// Bit position of `p2`. C++: `p2_ofs`.
    pub p2_ofs: i8,
}

/// Shorthand for the table below.
const fn row(v: [i8; 11]) -> AstcDecRow {
    AstcDecRow {
        dp_ofs: v[0],
        p_ofs: v[1],
        w_ofs: v[2],
        w_size: v[3],
        h_ofs: v[4],
        h_size: v[5],
        w_bias: v[6],
        h_bias: v[7],
        p0_ofs: v[8],
        p1_ofs: v[9],
        p2_ofs: v[10],
    }
}

/// The 10 block-mode decode rows (CRC-32 0x48AD5487 as 110 bytes). C++ file `static` (rule R10 keeps `S_`).
///
/// C++ file `static`: exposed for verification (the cross-checks) only, hidden from the docs.
///
/// C++: `astc_helpers::s_dec_rows` (`basisu_astc_helpers.h`)
#[doc(hidden)]
#[rustfmt::skip]
pub const S_DEC_ROWS: [AstcDecRow; 10] = [
    // Dp_ofs, P_ofs, W_ofs, W_size, H_ofs, H_size, W_bias, H_bias, p0_ofs, p1_ofs, p2_ofs
    row([10, 9, 7, 2, 5, 2, 4, 2, 4, 0, 1]),   // 4 2
    row([10, 9, 7, 2, 5, 2, 8, 2, 4, 0, 1]),   // 8 2
    row([10, 9, 5, 2, 7, 2, 2, 8, 4, 0, 1]),   // 2 8
    row([10, 9, 5, 2, 7, 1, 2, 6, 4, 0, 1]),   // 2 6
    row([10, 9, 7, 1, 5, 2, 2, 2, 4, 0, 1]),   // 2 2
    row([10, 9, 0, 0, 5, 2, 12, 2, 4, 2, 3]),  // 12 2
    row([10, 9, 5, 2, 0, 0, 2, 12, 4, 2, 3]),  // 2 12
    row([10, 9, 0, 0, 0, 0, 6, 10, 4, 2, 3]),  // 6 10
    row([10, 9, 0, 0, 0, 0, 10, 6, 4, 2, 3]),  // 10 6
    row([-1, -1, 5, 2, 9, 2, 6, 6, 4, 2, 3]),  // 6 6
];

/// `get_bits(ofs, len)` with a table offset (never negative where used).
fn bits_at(bits: &Uint128, ofs: i8, len: i8) -> u32 {
    bits.get_bits(u32::try_from(ofs).unwrap_or(0), u32::try_from(len).unwrap_or(0))
}

/// Decodes the block mode (bits 10..0) of `bits` into `log_blk` (grid, dual plane, weight range), or a void-extent
/// block (`decode_void_extent`). Like C++, `log_blk` is only written, never cleared, and keeps the fields written
/// before a failure (the void-extent path sets the solid flag and colour before its NaN/Inf check).
///
/// # Errors
/// [`AstcError::ReservedBlockMode`] for the reserved encodings (SPEC A.3.1 steps 1, 2, 4, 5); the void-extent errors
/// of [`decode_void_extent`]. C++ returns false.
///
/// C++ file `static`: exposed for verification (the cross-checks) only, hidden from the docs.
///
/// C++: `astc_helpers::decode_config` (file `static`, `basisu_astc_helpers.h`)
#[doc(hidden)]
pub fn decode_config(
    bits: &Uint128,
    log_blk: &mut LogAstcBlock,
    reject_void_extent_nan_infs: bool,
) -> Result<(), AstcError> {
    // Reserved
    if bits.get_bits(0, 4) == 0 {
        return Err(AstcError::ReservedBlockMode);
    }
    // Reserved
    if bits.get_bits(0, 2) == 0 && bits.get_bits(6, 3) == 0b111 && bits.get_bits(2, 4) != 0b1111 {
        return Err(AstcError::ReservedBlockMode);
    }
    // Void extent
    if bits.get_bits(0, 9) == 0b1_1111_1100 {
        return decode_void_extent(bits, log_blk, reject_void_extent_nan_infs);
    }
    // Check rows (the C++ if-chain, in order).
    let x0_2 = bits.get_bits(0, 2);
    let x2_2 = bits.get_bits(2, 2);
    let x5_4 = bits.get_bits(5, 4);
    let x8_1 = bits.get_bits(8, 1);
    let x7_2 = bits.get_bits(7, 2);
    let row_index = if x0_2 == 0 {
        if x7_2 == 0b00 {
            Some(5)
        } else if x7_2 == 0b01 {
            Some(6)
        } else if x5_4 == 0b1100 {
            Some(7)
        } else if x5_4 == 0b1101 {
            Some(8)
        } else if x7_2 == 0b10 {
            Some(9)
        } else {
            None
        }
    } else if x2_2 == 0b00 {
        Some(0)
    } else if x2_2 == 0b01 {
        Some(1)
    } else if x2_2 == 0b10 {
        Some(2)
    } else if x8_1 == 0 {
        Some(3)
    } else {
        Some(4)
    };
    let r = row_index.and_then(|i| S_DEC_ROWS.get(i)).ok_or(AstcError::ReservedBlockMode)?;

    let mut big_p = false;
    let mut dp = false;
    let mut w = u32::try_from(r.w_bias).unwrap_or(0);
    let mut h = u32::try_from(r.h_bias).unwrap_or(0);
    if r.p_ofs >= 0 {
        big_p = bits_at(bits, r.p_ofs, 1) != 0;
    }
    if r.dp_ofs >= 0 {
        dp = bits_at(bits, r.dp_ofs, 1) != 0;
    }
    if r.w_size != 0 {
        w += bits_at(bits, r.w_ofs, r.w_size);
    }
    if r.h_size != 0 {
        h += bits_at(bits, r.h_ofs, r.h_size);
    }
    debug_assert!((2..=12).contains(&w) && (2..=12).contains(&h)); // by the table
    let p0 = bits_at(bits, r.p0_ofs, 1);
    let p1 = bits_at(bits, r.p1_ofs, 1);
    let p2 = bits_at(bits, r.p2_ofs, 1);
    let p = p0 | (p1 << 1) | (p2 << 2);
    if p < 2 {
        return Err(AstcError::ReservedBlockMode);
    }
    // w, h <= 12 and the weight range <= 11 (p <= 7, P <= 1): the u8 conversions are exact.
    log_blk.grid_width = u8::try_from(w).unwrap_or(u8::MAX);
    log_blk.grid_height = u8::try_from(h).unwrap_or(u8::MAX);
    log_blk.weight_ise_range = u8::try_from((p - 2) + u32::from(big_p) * BISE_10_LEVELS).unwrap_or(u8::MAX);
    log_blk.dual_plane = dp;
    Ok(())
}

/// True for the 14 valid ASTC 2D block sizes.
///
/// C++: `astc_helpers::is_valid_block_size` (`basisu_astc_helpers.h`)
#[must_use]
pub fn is_valid_block_size(w: u32, h: u32) -> bool {
    G_ASTC_BLOCK_SIZES.iter().any(|&[bw, bh]| w == u32::from(bw) && h == u32::from(bh))
}

/// The [`BlockSizeIndex`] of a valid block size, found by texel count exactly like the C++. An invalid size returns
/// [`BLOCK_SIZE_4X4`] (C++ release after its Debug assert); sizes with a valid texel count but other dimensions (e.g.
/// 2x8) return that count's index, as in C++.
///
/// C++: `astc_helpers::get_block_size_index` (`basisu_astc_helpers.h`)
#[must_use]
#[allow(clippy::match_same_arms)] // the C++ test order; the fallback is the C++ release value
pub fn get_block_size_index(w: u32, h: u32) -> BlockSizeIndex {
    match w.wrapping_mul(h) {
        36 => BLOCK_SIZE_6X6,
        16 => BLOCK_SIZE_4X4,
        25 => BLOCK_SIZE_5X5,
        20 => BLOCK_SIZE_5X4,
        30 => BLOCK_SIZE_6X5,
        64 => BLOCK_SIZE_8X8,
        60 => BLOCK_SIZE_10X6,
        50 => BLOCK_SIZE_10X5,
        48 => BLOCK_SIZE_8X6,
        40 => BLOCK_SIZE_8X5,
        80 => BLOCK_SIZE_10X8,
        100 => BLOCK_SIZE_10X10,
        120 => BLOCK_SIZE_12X10,
        144 => BLOCK_SIZE_12X12,
        _ => BLOCK_SIZE_4X4,
    }
}

/// The standard ASTC bit rate of a valid block size (the C++ rounded literals, verbatim `f32`),
/// 0.0 for an invalid size.
///
/// C++: `astc_helpers::get_bitrate_from_block_size` (`basisu_astc_helpers.h`)
#[must_use]
pub fn get_bitrate_from_block_size(w: u32, h: u32) -> f32 {
    match (w, h) {
        (4, 4) => 8.0,
        (5, 4) => 6.4,
        (5, 5) => 5.12,
        (6, 5) => 4.27,
        (6, 6) => 3.56,
        (8, 5) => 3.20,
        (8, 6) => 2.67,
        (10, 5) => 2.56,
        (10, 6) => 2.13,
        (8, 8) => 2.00,
        (10, 8) => 1.60,
        (10, 10) => 1.28,
        (12, 10) => 1.07,
        (12, 12) => 0.89,
        _ => 0.0,
    }
}

/// `(width, height)` of block size `index`; `None` for `index >= 14` (C++: Debug assert, out-of-bounds read; rule
/// R8; the two out parameters become a tuple, rule R6).
///
/// C++: `astc_helpers::get_astc_block_size_by_index` (`basisu_astc_helpers.h`)
#[must_use]
pub fn get_astc_block_size_by_index(index: u32) -> Option<(u32, u32)> {
    let [w, h] = *G_ASTC_BLOCK_SIZES.get(usize::try_from(index).ok()?)?;
    Some((u32::from(w), u32::from(h)))
}

/// The index of `(width, height)` in [`G_ASTC_BLOCK_SIZES`]; `None` if it is not a valid size (C++ -1: an ordinary
/// "not found", rule R6).
///
/// C++: `astc_helpers::find_astc_block_size_index` (`basisu_astc_helpers.h`)
#[must_use]
pub fn find_astc_block_size_index(width: u32, height: u32) -> Option<u32> {
    let i = G_ASTC_BLOCK_SIZES.iter().position(|&[w, h]| width == u32::from(w) && height == u32::from(h))?;
    u32::try_from(i).ok()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::astc_helpers::test_util::crc32;

    fn decode(m: u32) -> Option<(u8, u8, bool, u8)> {
        let mut b = LogAstcBlock::default();
        decode_config(&Uint128::from_u64(u64::from(m)), &mut b, true).ok()?;
        if b.is_solid() {
            return None;
        }
        Some((b.grid_width, b.grid_height, b.dual_plane, b.weight_ise_range))
    }

    #[test]
    fn s_dec_rows_crc() {
        let bytes: Vec<u8> = S_DEC_ROWS
            .iter()
            .flat_map(|r| {
                [
                    r.dp_ofs, r.p_ofs, r.w_ofs, r.w_size, r.h_ofs, r.h_size, r.w_bias, r.h_bias, r.p0_ofs, r.p1_ofs,
                    r.p2_ofs,
                ]
            })
            .map(|v| v.to_le_bytes()[0])
            .collect();
        assert_eq!(crc32(&bytes), 0x48AD_5487);
    }

    /// SPEC A.3.2: 1872 valid / 4 void extent / 172 reserved, the table CRC, canonical one-to-one encoding.
    #[test]
    fn all_2048_block_modes() {
        let (mut valid, mut void, mut tab) = (0, 0, Vec::new());
        for m in 0..2048u32 {
            if m & 0x1FF == 0x1FC {
                void += 1;
            }
            match decode(m) {
                Some((w, h, dp, r)) => {
                    valid += 1;
                    tab.extend([w, h, u8::from(dp), r]);
                    let mut b = LogAstcBlock { grid_width: w, grid_height: h, dual_plane: dp, ..Default::default() };
                    b.weight_ise_range = r;
                    assert_eq!(get_config_bits(&b), Ok(m), "mode {m:#x}");
                }
                None => tab.extend([0xFF; 4]),
            }
        }
        assert_eq!((valid, void), (1872, 4));
        assert_eq!(crc32(&tab), 0x41C4_993B);
        let mut accepted = 0;
        for w in 0..=15u8 {
            for h in 0..=15u8 {
                for dp in [false, true] {
                    for r in 0..12u8 {
                        let b = LogAstcBlock {
                            grid_width: w,
                            grid_height: h,
                            dual_plane: dp,
                            weight_ise_range: r,
                            ..Default::default()
                        };
                        if let Ok(m) = get_config_bits(&b) {
                            accepted += 1;
                            assert_eq!(decode(m), Some((w, h, dp, r)));
                        }
                    }
                }
            }
        }
        assert_eq!(accepted, 1872);
    }

    #[test]
    fn block_size_helpers() {
        for (i, &[w, h]) in G_ASTC_BLOCK_SIZES.iter().enumerate() {
            let (w, h) = (u32::from(w), u32::from(h));
            let i = u32::try_from(i).unwrap();
            assert!(is_valid_block_size(w, h));
            assert_eq!(get_block_size_index(w, h), i);
            assert_eq!(find_astc_block_size_index(w, h), Some(i));
            assert_eq!(get_astc_block_size_by_index(i), Some((w, h)));
            assert!(get_bitrate_from_block_size(w, h) > 0.0);
        }
        assert!(!is_valid_block_size(4, 5));
        assert_eq!(get_block_size_index(3, 3), BLOCK_SIZE_4X4);
        assert_eq!(get_block_size_index(u32::MAX, u32::MAX), BLOCK_SIZE_4X4);
        assert_eq!(find_astc_block_size_index(4, 5), None);
        assert_eq!(get_astc_block_size_by_index(14), None);
        assert_eq!(get_bitrate_from_block_size(4, 5).to_bits(), 0);
        assert!(!is_packable(-1, 2) && is_packable(3, 2) && !is_packable(4, 2) && !is_packable(0, -1));
    }
}
