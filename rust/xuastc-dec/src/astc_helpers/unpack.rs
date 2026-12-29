// unpack.rs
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

//! Physical -> logical ASTC block unpacking: `unpack_block` and the void-extent decoder.

use super::bise::read_le_dword;
use super::{
    AstcError, FIRST_VALID_ENDPOINT_ISE_RANGE, HalfFloat, LogAstcBlock, MAX_ENDPOINT_VALS, MAX_GRID_WEIGHTS, Uint128,
    assert_no_caller_error, decode_bise_u128_quiet, decode_config, get_ise_sequence_bits, get_num_cem_values,
    is_valid_block_size,
};

/// True if the half float is an infinity or a NaN (exponent bits 14..10 all set).
///
/// C++: `astc_helpers::is_half_inf_or_nan` (file `static`, `basisu_astc_helpers.h`)
#[must_use]
pub fn is_half_inf_or_nan(v: HalfFloat) -> bool {
    (v >> 10) & 0x1F == 31
}

/// Decodes a void-extent block (block mode `0x1FC` in bits 8..0): checks the reserved bits 11..10 and the four 13-bit
/// extent coordinates, sets the LDR or HDR solid flag (bit 9) and the raw 16-bit colour, then (HDR and
/// `reject_void_extent_nan_infs`) rejects Inf / NaN components. The extent coordinates are discarded. As in C++,
/// `log_blk` keeps what was written before a failure: the NaN/Inf check runs AFTER the flag and colour are stored.
///
/// # Errors
/// [`AstcError::VoidExtentReservedBits`] (bits 11..10 not `11`), [`AstcError::VoidExtentBadCoords`] (not all
/// coordinates `0x1FFF` and `min_s >= max_s` or `min_t >= max_t`), [`AstcError::VoidExtentNanInf`]. C++ returns false.
///
/// C++ file `static`: exposed for verification (the cross-checks) only, hidden from the docs.
///
/// C++: `astc_helpers::decode_void_extent` (file `static`, `basisu_astc_helpers.h`)
#[doc(hidden)]
#[allow(clippy::cast_possible_truncation)] // 16-bit fields read as u32, C++ (uint16_t) casts
pub fn decode_void_extent(
    bits: &Uint128,
    log_blk: &mut LogAstcBlock,
    reject_void_extent_nan_infs: bool,
) -> Result<(), AstcError> {
    // 18.23 Void-Extent Blocks: "Bits 10 and 11 are reserved and must be 1."
    if bits.get_bits(10, 2) != 0b11 {
        return Err(AstcError::VoidExtentReservedBits);
    }
    let mut bit_ofs = 12;
    let min_s = bits.next_bits(&mut bit_ofs, 13);
    let max_s = bits.next_bits(&mut bit_ofs, 13);
    let min_t = bits.next_bits(&mut bit_ofs, 13);
    let max_t = bits.next_bits(&mut bit_ofs, 13);
    debug_assert_eq!(bit_ofs, 64);
    let all_extents_all_ones = min_s == 0x1FFF && max_s == 0x1FFF && min_t == 0x1FFF && max_t == 0x1FFF;
    if !all_extents_all_ones && (min_s >= max_s || min_t >= max_t) {
        return Err(AstcError::VoidExtentBadCoords);
    }
    if bits.get_bits(9, 1) != 0 {
        log_blk.solid_color_flag_hdr = true;
    } else {
        log_blk.solid_color_flag_ldr = true;
    }
    for (c, ofs) in log_blk.solid_color.iter_mut().zip([64u32, 80, 96, 112]) {
        *c = bits.get_bits(ofs, 16) as u16;
    }
    // C++ tests the FLAG, which may also have been set by the caller before this call.
    if reject_void_extent_nan_infs
        && log_blk.solid_color_flag_hdr
        && log_blk.solid_color.iter().any(|&c| is_half_inf_or_nan(c))
    {
        return Err(AstcError::VoidExtentNanInf);
    }
    Ok(())
}

/// The largest endpoint ISE range `k` in 20, 19, ..., 1 whose sequence of `total_cem_vals` values fits in
/// `num_remaining_bits` (-1 if none). Shared by the decoder and the reference packer (the C++ repeats the loop in
/// both, `basisu_astc_helpers.h`).
pub(crate) fn derive_endpoint_ise_range(total_cem_vals: u32, num_remaining_bits: i32) -> i32 {
    let tcv = i32::try_from(total_cem_vals).unwrap_or(i32::MAX);
    for k in (1..=20).rev() {
        if get_ise_sequence_bits(tcv, k).is_some_and(|b| b <= num_remaining_bits) {
            return k;
        }
    }
    -1
}

/// The weight count and weight bits of a logical block's grid (`(dual ? 2 : 1) * W * H`, SPEC A.3.3). Values from
/// `u8` fields: the product is at most 2 * 255 * 255 and cannot overflow.
pub(crate) fn grid_weight_counts(log_blk: &LogAstcBlock) -> (u32, i32) {
    let total = if log_blk.dual_plane { 2 } else { 1 } * u32::from(log_blk.grid_width) * u32::from(log_blk.grid_height);
    let bits = get_ise_sequence_bits(i32::try_from(total).unwrap_or(i32::MAX), i32::from(log_blk.weight_ise_range))
        .unwrap_or(-1);
    (total, bits)
}

/// Decodes a 16-byte physical ASTC block into a logical block (SPEC A.7.2). `blk_width` / `blk_height` (one of the 14
/// sizes) only validate the weight grid. On success the returned block has `error_flag == false`; unused endpoint and
/// weight entries are 0.
///
/// # Errors
/// Every rejection of SPEC A.7.3, first failing check in C++ order: `InvalidBlockSize` (U0; C++ Debug assert only:
/// Rust-stricter), `ReservedBlockMode` and the void-extent errors (U1-U7), `GridExceedsBlock` (U8),
/// `InvalidWeightCount` (U9), `DualPlaneFourPartitions` (U10), `NotEnoughBits` (U11-U13), `TooManyEndpointValues`
/// (U14), `EndpointRangeTooLow` (U15). C++ returns false and leaves a partially filled block with `m_error_flag` set;
/// Rust returns only the error.
///
/// # Panics
/// Debug builds only: `debug_assert!` on [`AstcError::InvalidBlockSize`] (the block bytes themselves are data: their rejections never assert), which can only come from the calling programmer (mirrors C++ `BASISU_ASSERT_CALLER_ERROR`). Release builds return the error. Data-driven callers use the non-asserting `unpack_block_quiet`.
///
/// C++: `astc_helpers::unpack_block` (`basisu_astc_helpers.h`, declared at 567; `reject_void_extent_nan_infs`
/// defaults to true in C++, explicit here per R11)
pub fn unpack_block(
    astc_block: &[u8; 16],
    blk_width: u32,
    blk_height: u32,
    reject_void_extent_nan_infs: bool,
) -> Result<LogAstcBlock, AstcError> {
    let r = unpack_block_quiet(astc_block, blk_width, blk_height, reject_void_extent_nan_infs);
    assert_no_caller_error(&r, "unpack_block", |e| *e == AstcError::InvalidBlockSize);
    r
}

/// Non-asserting variant of [`unpack_block`] (identical results, never `debug_assert!`s on its inputs), for paths fed by
/// file / stream data and for the cross-checks.
///
/// # Errors
/// As [`unpack_block`].
///
/// C++: `astc_helpers::unpack_block` (`basisu_astc_helpers.h`, declared at 567; `reject_void_extent_nan_infs`
/// defaults to true in C++, explicit here per R11)
pub(crate) fn unpack_block_quiet(
    astc_block: &[u8; 16],
    blk_width: u32,
    blk_height: u32,
    reject_void_extent_nan_infs: bool,
) -> Result<LogAstcBlock, AstcError> {
    if !is_valid_block_size(blk_width, blk_height) {
        return Err(AstcError::InvalidBlockSize);
    }
    let mut log_blk = LogAstcBlock { error_flag: true, ..LogAstcBlock::default() };
    let dword = |i: usize| {
        astc_block
            .get(i * 4..i * 4 + 4)
            .and_then(|s| <[u8; 4]>::try_from(s).ok())
            .map_or(0, |b| u64::from(read_le_dword(b)))
    };
    let bits = Uint128::new(dword(0) | (dword(1) << 32), dword(2) | (dword(3) << 32));
    let rev_bits = bits.get_reversed_bits();

    decode_config(&bits, &mut log_blk, reject_void_extent_nan_infs)?;
    if log_blk.solid_color_flag_hdr || log_blk.solid_color_flag_ldr {
        // Void extent
        log_blk.error_flag = false;
        return Ok(log_blk);
    }

    // Check grid dimensions
    if u32::from(log_blk.grid_width) > blk_width || u32::from(log_blk.grid_height) > blk_height {
        return Err(AstcError::GridExceedsBlock);
    }
    let (total_grid_weights, total_weight_bits) = grid_weight_counts(&log_blk);
    // 18.24 Illegal Encodings
    if total_grid_weights == 0 || total_grid_weights > MAX_GRID_WEIGHTS || !(24..=96).contains(&total_weight_bits) {
        return Err(AstcError::InvalidWeightCount);
    }
    let total_weight_bits = total_weight_bits.unsigned_abs(); // 24..=96
    let end_of_weight_bit_ofs = 128 - total_weight_bits;
    let mut total_extra_bits = 0u32;

    // Right before the weight bits there may be extra CEM bits, then the 2 CCS bits if dual plane.
    // bits 12..11 + 1 is 1..=4: the u8 conversion is exact.
    log_blk.num_partitions = u8::try_from(bits.get_bits(11, 2) + 1).unwrap_or(1);
    let num_partitions = u32::from(log_blk.num_partitions);
    let np = num_partitions as usize;
    if num_partitions == 1 {
        log_blk.color_endpoint_modes[0] = u8::try_from(bits.get_bits(13, 4)).unwrap_or(0); // read the CEM bits
    } else {
        // 2 or more partitions
        if log_blk.dual_plane && num_partitions == 4 {
            return Err(AstcError::DualPlaneFourPartitions);
        }
        log_blk.partition_id = u16::try_from(bits.get_bits(13, 10)).unwrap_or(0);
        let mut cem_bits = bits.get_bits(23, 6);
        #[allow(clippy::verbose_bit_mask)] // the C++ test (cem_bits & 3) == 0
        if cem_bits & 3 == 0 {
            // All CEMs the same
            let cem = u8::try_from(cem_bits >> 2).unwrap_or(0);
            for c in log_blk.color_endpoint_modes.iter_mut().take(np) {
                *c = cem;
            }
        } else {
            // CEMs different, but within up to 2 adjacent classes
            let first_cem_index = ((cem_bits & 3) - 1) * 4;
            total_extra_bits = 3 * num_partitions - 4;
            if total_weight_bits + total_extra_bits > 128 {
                return Err(AstcError::NotEnoughBits);
            }
            let mut cem_bit_pos = end_of_weight_bit_ofs - total_extra_bits;
            let mut c = [0u32; 4];
            let mut m = [0u32; 4];
            cem_bits >>= 2;
            for ci in c.iter_mut().take(np) {
                *ci = cem_bits & 1;
                cem_bits >>= 1;
            }
            match num_partitions {
                2 => {
                    m[0] = cem_bits & 3;
                    m[1] = bits.next_bits(&mut cem_bit_pos, 2);
                }
                3 => {
                    m[0] = cem_bits & 1;
                    m[0] |= bits.next_bits(&mut cem_bit_pos, 1) << 1;
                    m[1] = bits.next_bits(&mut cem_bit_pos, 2);
                    m[2] = bits.next_bits(&mut cem_bit_pos, 2);
                }
                _ => {
                    for mi in &mut m {
                        *mi = bits.next_bits(&mut cem_bit_pos, 2);
                    }
                }
            }
            debug_assert_eq!(cem_bit_pos, end_of_weight_bit_ofs);
            for ((cem, &ci), &mi) in log_blk.color_endpoint_modes.iter_mut().zip(&c).zip(&m).take(np) {
                // first_cem_index <= 8, ci <= 1, mi <= 3: at most 15.
                *cem = u8::try_from(first_cem_index + ci * 4 + mi).unwrap_or(0);
            }
            // All equal: the block used a suboptimal CEM encoding, which can force a lower endpoint BISE range.
            let first = log_blk.color_endpoint_modes[0];
            log_blk.uses_suboptimal_cem_encoding =
                log_blk.color_endpoint_modes.iter().take(np).all(|&cem| cem == first);
        }
    }

    // Now we have all the CEM indices.
    if log_blk.dual_plane {
        // Read the CCS bits, beneath any CEM bits
        total_extra_bits += 2;
        if total_extra_bits > end_of_weight_bit_ofs {
            return Err(AstcError::NotEnoughBits);
        }
        let ccs_bit_pos = end_of_weight_bit_ofs - total_extra_bits;
        log_blk.color_component_selector = u8::try_from(bits.get_bits(ccs_bit_pos, 2)).unwrap_or(0);
    }

    // config + num_parts, then the CEM bits (1 partition) or part_id + CEM bits
    let config_bit_pos: u32 = if num_partitions == 1 { 11 + 2 + 4 } else { 11 + 2 + 10 + 6 };
    // config + num_parts + total_extra_bits (CEM extra + CCS); all values <= 128.
    let total_config_bits = config_bit_pos + total_extra_bits;
    let num_remaining_bits = 128 - i64::from(total_config_bits) - i64::from(total_weight_bits);
    if num_remaining_bits < 0 {
        return Err(AstcError::NotEnoughBits);
    }
    let total_cem_vals: u32 =
        log_blk.color_endpoint_modes.iter().take(np).map(|&cem| get_num_cem_values(u32::from(cem))).sum();
    if total_cem_vals > MAX_ENDPOINT_VALS {
        return Err(AstcError::TooManyEndpointValues);
    }
    // Infer the endpoint ISE range from the number of values and the remaining bits.
    let endpoint_ise_range =
        derive_endpoint_ise_range(total_cem_vals, i32::try_from(num_remaining_bits).unwrap_or(i32::MAX));
    // 23.24 Illegal Encodings: [0,5] is the minimum ISE encoding for endpoints
    let er = u32::try_from(endpoint_ise_range).unwrap_or(0);
    if er < FIRST_VALID_ENDPOINT_ISE_RANGE {
        return Err(AstcError::EndpointRangeTooLow);
    }
    log_blk.endpoint_ise_range = u8::try_from(er).unwrap_or(0);

    // Decode the endpoints forwards in the block, the grid weights backwards (from the bit-reversed block).
    let ep = log_blk.endpoints.get_mut(..total_cem_vals as usize).ok_or(AstcError::TooManyEndpointValues)?;
    decode_bise_u128_quiet(er, ep, &bits, config_bit_pos)?;
    let wr = u32::from(log_blk.weight_ise_range);
    let w = log_blk.weights.get_mut(..total_grid_weights as usize).ok_or(AstcError::InvalidWeightCount)?;
    decode_bise_u128_quiet(wr, w, &rev_bits, 0)?;

    log_blk.error_flag = false;
    Ok(log_blk)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::astc_helpers::{pack_void_extent_hdr, pack_void_extent_ldr};

    fn bits_of(b: &crate::astc_helpers::AstcBlock) -> Uint128 {
        Uint128::from_u128(u128::from_le_bytes(b.vals))
    }

    #[test]
    fn void_extent_round_trip_and_errors() {
        let ldr = pack_void_extent_ldr(0x1234, 0xFFFF, 0, 0x8001, None);
        let mut b = LogAstcBlock::default();
        decode_void_extent(&bits_of(&ldr), &mut b, true).unwrap();
        assert!(b.solid_color_flag_ldr && !b.solid_color_flag_hdr);
        assert_eq!(b.solid_color, [0x1234, 0xFFFF, 0, 0x8001]);
        // HDR with a NaN: rejected after the flag and colour were written (C++ order), accepted when not rejecting.
        let hdr = pack_void_extent_hdr(0x3C00, 0x7C01, 0, 0, None);
        let mut b = LogAstcBlock::default();
        assert_eq!(decode_void_extent(&bits_of(&hdr), &mut b, true), Err(AstcError::VoidExtentNanInf));
        assert!(b.solid_color_flag_hdr && b.solid_color[1] == 0x7C01);
        let mut b = LogAstcBlock::default();
        assert_eq!(decode_void_extent(&bits_of(&hdr), &mut b, false), Ok(()));
        // Reserved bits and coordinates.
        let v = bits_of(&ldr).to_u128();
        let mut b = LogAstcBlock::default();
        assert_eq!(
            decode_void_extent(&Uint128::from_u128(v & !(1 << 10)), &mut b, true),
            Err(AstcError::VoidExtentReservedBits)
        );
        let coords = |min_s: u128, max_s: u128, min_t: u128, max_t: u128| {
            let c = min_s | (max_s << 13) | (min_t << 26) | (max_t << 39);
            Uint128::from_u128((v & !(((1u128 << 52) - 1) << 12)) | (c << 12))
        };
        let mut b = LogAstcBlock::default();
        assert_eq!(decode_void_extent(&coords(5, 5, 0, 1), &mut b, true), Err(AstcError::VoidExtentBadCoords));
        assert_eq!(decode_void_extent(&coords(0, 1, 0, 1), &mut b, true), Ok(()));
        assert!(is_half_inf_or_nan(0xFC00) && is_half_inf_or_nan(0x7FFF) && !is_half_inf_or_nan(0x7BFF));
    }
}
