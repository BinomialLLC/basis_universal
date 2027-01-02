// pack.rs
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

//! Logical -> physical ASTC block packing: the reference packer `pack_astc_block` (suboptimal CEM
//! encodings, pack flags, partial stats), the separately implemented streamlined packer `pack_astc_block_xuastc_ldr`
//! (its own Debug-asserted contract, SPEC A.8.5) and the void-extent packers.

use super::bise::{astc_acc128_insert, astc_set_bits, encode_bise_acc128, range_bits_and_group};
use super::unpack::{derive_endpoint_ise_range, grid_weight_counts};
use super::{
    AstcBlock, AstcError, FIRST_VALID_ENDPOINT_ISE_RANGE, LAST_VALID_ENDPOINT_ISE_RANGE, LAST_VALID_WEIGHT_ISE_RANGE,
    LogAstcBlock, MAX_ENDPOINT_VALS, MAX_GRID_WEIGHTS, MAX_PARTITIONS, NUM_PARTITION_PATTERNS, PackFlags, PackStats,
    StreamlinedCheck, VALIDATE_EARLY_OUT_AT_ENDPOINT_ISE_CHECKS, VALIDATE_SKIP_FINAL_ENDPOINT_WEIGHT_PACKING,
    assert_no_caller_error, encode_bise_quiet, get_config_bits, get_ise_levels, get_ise_sequence_bits,
    get_num_cem_values, rev_qword,
};

/// The shared layout of both void-extent packers: block mode `0x1FC`, bit 9 = `hdr`, reserved bits and all four
/// extents set to ones, the colour as four little-endian `u16`s in bytes 8..16.
fn pack_void_extent(hdr: bool, c: [u16; 4]) -> AstcBlock {
    let mut vals = [0xFF; 16];
    vals[0] = 0b1111_1100;
    if !hdr {
        vals[1] = 0b1111_1101;
    }
    for (d, v) in vals.chunks_exact_mut(2).skip(4).zip(c) {
        d.copy_from_slice(&v.to_le_bytes());
    }
    AstcBlock { vals }
}

/// Packs an LDR void-extent (solid colour) block; pass `v | (v << 8)` for 8-bit components. No validation.
/// `stats.header_bits += 16 + 64` (verbatim C++; the HDR packer adds `8 + 64`). The C++ output
/// parameter becomes the return value (infallible).
///
/// C++: `astc_helpers::pack_void_extent_ldr` (`basisu_astc_helpers.h`, declared at 286)
#[must_use]
pub fn pack_void_extent_ldr(r: u16, g: u16, b: u16, a: u16, stats: Option<&mut PackStats>) -> AstcBlock {
    if let Some(s) = stats {
        s.header_bits = s.header_bits.wrapping_add(16 + 64);
    }
    pack_void_extent(false, [r, g, b, a])
}

/// Packs an HDR void-extent block of half floats (no NaN/Inf check: they are packed as given).
/// `stats.header_bits += 8 + 64` (verbatim C++).
///
/// C++: `astc_helpers::pack_void_extent_hdr` (`basisu_astc_helpers.h`, declared at 289)
#[must_use]
pub fn pack_void_extent_hdr(rh: u16, gh: u16, bh: u16, ah: u16, stats: Option<&mut PackStats>) -> AstcBlock {
    if let Some(s) = stats {
        s.header_bits = s.header_bits.wrapping_add(8 + 64);
    }
    pack_void_extent(true, [rh, gh, bh, ah])
}

/// True if every value of `vals` is below the level count of ISE range `range` (internal).
fn values_in_range(vals: &[u8], range: u32) -> bool {
    get_ise_levels(range).is_some_and(|l| vals.iter().all(|&v| u32::from(v) < l))
}

/// Packs a logical block into a physical ASTC block (SPEC A.8.1, A.5.3). Does not validate the grid against a block
/// size (the C++ has no block-size parameter; TODO `basisu_astc_helpers.h`). The C++ `pExpected_endpoint_range` output becomes
/// [`AstcError::EndpointRangeMismatch`]`{ expected }`; argument order: `(log, pack_flags, stats)`.
///
/// `stats` accumulates exactly like the C++ `pStats`, including the partial updates made before a later failure
/// even on error. With `pack_flags`, success can return a partially written block: after the check for
/// [`VALIDATE_EARLY_OUT_AT_ENDPOINT_ISE_CHECKS`] (header / CEM / CCS bits only), after the stats update for
/// [`VALIDATE_SKIP_FINAL_ENDPOINT_WEIGHT_PACKING`] (no endpoint / weight bits).
///
/// # Errors
/// First the two caller errors C++ only Debug-asserts (C++ release ignores them):
/// P0b [`AstcError::SinglePlaneCcs`] for a single-plane block with a non-zero colour component selector (C++ release
/// drops the selector), P0a [`AstcError::ConflictingSolidFlags`] for a block with both solid flags (C++ release
/// packs the LDR void extent). Then P1-P20 of SPEC A.8.2 in C++ order, then (Rust only, Q4) [`AstcError::ValueOutOfRange`] if an endpoint or weight
/// symbol is not below its range's level count (C++: Debug assert in `encode_bise`, release corrupts the block).
///
/// # Panics
/// Debug builds only: `debug_assert!` on the conditions C++ Debug-asserts: [`AstcError::SinglePlaneCcs`] (P0b), [`AstcError::InvalidCcs`] (P5), [`AstcError::ConflictingSolidFlags`] (P0a), [`AstcError::ErrorFlagSet`] (P1), [`AstcError::ValueOutOfRange`] (P21), which can only come from the calling programmer (mirrors C++ `BASISU_ASSERT_CALLER_ERROR`). Release builds return the error. Data-driven callers use the non-asserting `pack_astc_block_quiet`.
///
/// C++: `astc_helpers::pack_astc_block` (`basisu_astc_helpers.h`, declared at 271)
pub fn pack_astc_block(
    log_block: &LogAstcBlock,
    pack_flags: PackFlags,
    stats: Option<&mut PackStats>,
) -> Result<AstcBlock, AstcError> {
    let r = pack_astc_block_quiet(log_block, pack_flags, stats);
    assert_no_caller_error(&r, "pack_astc_block", |e| {
        matches!(
            e,
            AstcError::InvalidCcs
                | AstcError::SinglePlaneCcs
                | AstcError::ConflictingSolidFlags
                | AstcError::ErrorFlagSet
                | AstcError::ValueOutOfRange
        )
    });
    r
}

/// Non-asserting variant of [`pack_astc_block`] (identical results, never `debug_assert!`s on its inputs), for paths fed by
/// file / stream data and for the cross-checks.
///
/// # Errors
/// As [`pack_astc_block`].
///
/// C++: `astc_helpers::pack_astc_block` (`basisu_astc_helpers.h`, declared at 271)
pub(crate) fn pack_astc_block_quiet(
    log_block: &LogAstcBlock,
    pack_flags: PackFlags,
    stats: Option<&mut PackStats>,
) -> Result<AstcBlock, AstcError> {
    let mut stats = stats;
    let mut phys = [0u8; 16];
    // P0b, P0a: the C++ Debug asserts at basisu_astc_helpers.h, in their order (release ignores both).
    if !log_block.dual_plane && log_block.color_component_selector != 0 {
        return Err(AstcError::SinglePlaneCcs);
    }
    if log_block.solid_color_flag_ldr && log_block.solid_color_flag_hdr {
        return Err(AstcError::ConflictingSolidFlags);
    }
    if log_block.error_flag {
        return Err(AstcError::ErrorFlagSet);
    }
    if log_block.solid_color_flag_ldr {
        let [r, g, b, a] = log_block.solid_color;
        return Ok(pack_void_extent_ldr(r, g, b, a, stats));
    } else if log_block.solid_color_flag_hdr {
        let [r, g, b, a] = log_block.solid_color;
        return Ok(pack_void_extent_hdr(r, g, b, a, stats));
    }
    let num_partitions = u32::from(log_block.num_partitions);
    if !(1..=MAX_PARTITIONS).contains(&num_partitions) {
        return Err(AstcError::InvalidPartitionCount);
    }
    // Max usable weight range is 11
    if u32::from(log_block.weight_ise_range) > LAST_VALID_WEIGHT_ISE_RANGE {
        return Err(AstcError::InvalidWeightRange);
    }
    // 23.24 Illegal Encodings: [0,5] is the minimum ISE encoding for endpoints
    if !(FIRST_VALID_ENDPOINT_ISE_RANGE..=LAST_VALID_ENDPOINT_ISE_RANGE)
        .contains(&u32::from(log_block.endpoint_ise_range))
    {
        return Err(AstcError::InvalidEndpointRange);
    }
    if log_block.color_component_selector > 3 {
        return Err(AstcError::InvalidCcs);
    }
    let config_bits = get_config_bits(log_block)?;
    let mut bit_pos = 0u32;
    // config_bits fits 11 bits for weight ranges <= 11 (checked above).
    astc_set_bits(&mut phys, &mut bit_pos, config_bits & 0x7FF, 11);
    if let Some(s) = stats.as_deref_mut() {
        s.header_bits = s.header_bits.wrapping_add(11);
    }
    let (total_grid_weights, total_weight_bits) = grid_weight_counts(log_block);
    // 18.24 Illegal Encodings
    if total_grid_weights == 0 || total_grid_weights > MAX_GRID_WEIGHTS || !(24..=96).contains(&total_weight_bits) {
        return Err(AstcError::InvalidWeightCount);
    }
    let total_weight_bits = total_weight_bits.unsigned_abs(); // 24..=96
    let mut total_extra_bits = 0u32;
    astc_set_bits(&mut phys, &mut bit_pos, num_partitions - 1, 2);
    if let Some(s) = stats.as_deref_mut() {
        s.header_bits = s.header_bits.wrapping_add(2);
    }
    let cems = log_block.color_endpoint_modes.get(..num_partitions as usize).unwrap_or(&[]);
    if num_partitions > 1 {
        if u32::from(log_block.partition_id) >= NUM_PARTITION_PATTERNS {
            return Err(AstcError::InvalidPartitionId);
        }
        astc_set_bits(&mut phys, &mut bit_pos, u32::from(log_block.partition_id), 10);
        if let Some(s) = stats.as_deref_mut() {
            s.header_bits = s.header_bits.wrapping_add(10);
        }
        let highest_cem = cems.iter().map(|&c| u32::from(c)).max().unwrap_or(0);
        let lowest_cem = cems.iter().map(|&c| u32::from(c)).min().unwrap_or(u32::MAX);
        if highest_cem > 15 {
            return Err(AstcError::InvalidCem);
        }
        // Ensure the CEM range is contiguous
        if (highest_cem >> 2) > 1 + (lowest_cem >> 2) {
            return Err(AstcError::CemClassSpan);
        }
        // See tables 79/80
        let mut encoded_cem = u32::from(log_block.color_endpoint_modes[0]) << 2;
        // The suboptimal flag forces the multi-partition CEM form even if the CEMs are all equal, which can lower the
        // endpoint BISE range (fewer remaining bits).
        if lowest_cem != highest_cem || log_block.uses_suboptimal_cem_encoding {
            encoded_cem = 3.min(1 + (lowest_cem >> 2));
            // See the tables at 23.11 Color Endpoint Mode
            for (j, &cem) in (0u32..).zip(cems) {
                let m = i32::from(cem & 3);
                let c = i32::from(cem >> 2) - (i32::try_from(encoded_cem & 3).unwrap_or(0) - 1);
                if (c & 1) != c {
                    return Err(AstcError::CemClassSpan);
                }
                // c is 0 or 1 and m is 0..=3 here.
                encoded_cem |= (c.unsigned_abs() << (2 + j)) | (m.unsigned_abs() << (2 + num_partitions + 2 * j));
            }
            total_extra_bits = 3 * num_partitions - 4;
            if total_weight_bits + total_extra_bits > 128 {
                return Err(AstcError::NotEnoughBits);
            }
            let mut cem_bit_pos = 128 - total_weight_bits - total_extra_bits;
            astc_set_bits(&mut phys, &mut cem_bit_pos, encoded_cem >> 6, total_extra_bits);
            if let Some(s) = stats.as_deref_mut() {
                s.header_bits = s.header_bits.wrapping_add(total_extra_bits);
            }
        }
        astc_set_bits(&mut phys, &mut bit_pos, encoded_cem & 0x3f, 6);
        if let Some(s) = stats.as_deref_mut() {
            s.header_bits = s.header_bits.wrapping_add(6);
        }
    } else {
        if log_block.uses_suboptimal_cem_encoding {
            // No multi-partition CEM form exists for one partition.
            return Err(AstcError::SuboptimalSinglePartition);
        }
        if log_block.partition_id != 0 {
            return Err(AstcError::InvalidPartitionId);
        }
        if log_block.color_endpoint_modes[0] > 15 {
            return Err(AstcError::InvalidCem);
        }
        astc_set_bits(&mut phys, &mut bit_pos, u32::from(log_block.color_endpoint_modes[0]), 4);
        if let Some(s) = stats.as_deref_mut() {
            s.header_bits = s.header_bits.wrapping_add(4);
        }
    }
    if log_block.dual_plane {
        if num_partitions > 3 {
            return Err(AstcError::DualPlaneFourPartitions);
        }
        total_extra_bits += 2;
        let mut ccs_bit_pos = 128 - total_weight_bits - total_extra_bits;
        astc_set_bits(&mut phys, &mut ccs_bit_pos, u32::from(log_block.color_component_selector), 2);
        if let Some(s) = stats.as_deref_mut() {
            s.header_bits = s.header_bits.wrapping_add(2);
        }
    }
    let total_config_bits = bit_pos + total_extra_bits;
    let num_remaining_bits = 128 - i64::from(total_config_bits) - i64::from(total_weight_bits);
    if num_remaining_bits < 0 {
        return Err(AstcError::NotEnoughBits);
    }
    let total_cem_vals: u32 = cems.iter().map(|&c| 2 + 2 * u32::from(c >> 2)).sum();
    if total_cem_vals > MAX_ENDPOINT_VALS {
        return Err(AstcError::TooManyEndpointValues);
    }
    if pack_flags & VALIDATE_EARLY_OUT_AT_ENDPOINT_ISE_CHECKS != 0 {
        return Ok(AstcBlock { vals: phys });
    }
    let endpoint_ise_range =
        derive_endpoint_ise_range(total_cem_vals, i32::try_from(num_remaining_bits).unwrap_or(i32::MAX));
    // 23.24 Illegal Encodings: [0,5] is the minimum ISE encoding for endpoints
    let er = u32::try_from(endpoint_ise_range).unwrap_or(0);
    if er < FIRST_VALID_ENDPOINT_ISE_RANGE {
        return Err(AstcError::EndpointRangeTooLow);
    }
    // Ensure the caller used the right endpoint ISE range.
    if u32::from(log_block.endpoint_ise_range) != er {
        return Err(AstcError::EndpointRangeMismatch { expected: u8::try_from(er).unwrap_or(0) });
    }
    let ept_bits = get_ise_sequence_bits(i32::try_from(total_cem_vals).unwrap_or(0), endpoint_ise_range).unwrap_or(0);
    if let Some(s) = stats {
        s.endpoint_bits = s.endpoint_bits.wrapping_add(ept_bits.unsigned_abs());
        s.weight_bits = s.weight_bits.wrapping_add(total_weight_bits);
    }
    if pack_flags & VALIDATE_SKIP_FINAL_ENDPOINT_WEIGHT_PACKING != 0 {
        return Ok(AstcBlock { vals: phys });
    }
    let endpoints = log_block.endpoints.get(..total_cem_vals as usize).ok_or(AstcError::TooManyEndpointValues)?;
    let weights = log_block.weights.get(..total_grid_weights as usize).ok_or(AstcError::InvalidWeightCount)?;
    let wr = u32::from(log_block.weight_ise_range);
    if !values_in_range(endpoints, er) || !values_in_range(weights, wr) {
        return Err(AstcError::ValueOutOfRange);
    }
    let er_i = i32::try_from(er).unwrap_or(0);
    let wr_i = i32::try_from(wr).unwrap_or(0);
    // Pack the endpoints forwards
    encode_bise_quiet(&mut phys, endpoints, bit_pos, er_i, None)?;
    // Pack the weights backwards: OR in the 128-bit bit reversal of their stream
    let mut weight_data = [0u8; 16];
    encode_bise_quiet(&mut weight_data, weights, 0, wr_i, None)?;
    // PORTING NOTE: native u128 bit reversal = C++ `uint128::get_reversed_bits` (basisu_astc_helpers.h). Not on the decode path.
    let rev = u128::from_le_bytes(weight_data).reverse_bits().to_le_bytes();
    for (d, r) in phys.iter_mut().zip(rev) {
        *d |= r;
    }
    Ok(AstcBlock { vals: phys })
}

/// The body of [`pack_astc_block_xuastc_ldr`]: a streamlined packer for the logical blocks the XUASTC LDR decoders
/// produce, implemented separately from [`pack_astc_block`]: the header is built in a 128-bit
/// accumulator, the endpoint range comes from the block (no search), the fast BISE encoder is used.
///
/// The C++ validates nothing in release (Debug asserts only; invalid input is UB). Rust validates exactly that
/// Debug-asserted contract, in C++ order (NOT the stricter `is_block_xuastc_ldr`), each failure returning
/// [`AstcError::StreamlinedContract`] with its check number. A `get_config_bits` failure is
/// [`AstcError::UnencodableBlockMode`] (C++: zeroed block, false).
///
/// # Errors
/// As described above.
///
/// C++ file `static`: exposed for verification (the cross-checks) only, hidden from the docs.
///
/// C++: `astc_helpers::pack_astc_block_xuastc_ldr_internal` (file `static`, `basisu_astc_helpers.h`)
#[doc(hidden)]
pub fn pack_astc_block_xuastc_ldr_internal(log_block: &LogAstcBlock) -> Result<AstcBlock, AstcError> {
    use StreamlinedCheck as K;
    let fail = |k: StreamlinedCheck| Err(AstcError::StreamlinedContract(k));
    // Check 1 (basisu_astc_helpers.h)
    if log_block.error_flag || log_block.solid_color_flag_hdr || log_block.uses_suboptimal_cem_encoding {
        return fail(K::Flags);
    }
    if log_block.solid_color_flag_ldr {
        let [r, g, b, a] = log_block.solid_color;
        return Ok(pack_void_extent_ldr(r, g, b, a, None));
    }
    let num_parts = u32::from(log_block.num_partitions);
    let cem = log_block.color_endpoint_modes[0];
    // Check 2 (basisu_astc_helpers.h)
    if !(1..=MAX_PARTITIONS).contains(&num_parts)
        || cem > 15
        || log_block.color_endpoint_modes.iter().take(num_parts as usize).any(|&c| c != cem)
    {
        return fail(K::PartitionsOrCems);
    }
    // Check 3 (basisu_astc_helpers.h)
    let wr = u32::from(log_block.weight_ise_range);
    let er = u32::from(log_block.endpoint_ise_range);
    if wr > LAST_VALID_WEIGHT_ISE_RANGE
        || !(FIRST_VALID_ENDPOINT_ISE_RANGE..=LAST_VALID_ENDPOINT_ISE_RANGE).contains(&er)
    {
        return fail(K::IseRanges);
    }
    // Check 4 (basisu_astc_helpers.h)
    let ccs = log_block.color_component_selector;
    if if log_block.dual_plane { ccs > 3 || num_parts > 3 } else { ccs != 0 } {
        return fail(K::DualPlane);
    }
    // Check 5 (basisu_astc_helpers.h)
    let (total_grid_weights, total_weight_bits) = grid_weight_counts(log_block);
    let total_cem_vals = num_parts * get_num_cem_values(u32::from(cem));
    if total_grid_weights == 0 || total_grid_weights > MAX_GRID_WEIGHTS || total_cem_vals > MAX_ENDPOINT_VALS {
        return fail(K::Counts);
    }
    // Check 6 (basisu_astc_helpers.h): the weight bits, and the endpoint range must be the largest one that fits.
    if !(24..=96).contains(&total_weight_bits) {
        return fail(K::EndpointRangeNotDerived);
    }
    let num_remaining_bits =
        128 - if num_parts > 1 { 29 } else { 17 } - if log_block.dual_plane { 2 } else { 0 } - total_weight_bits;
    if derive_endpoint_ise_range(total_cem_vals, num_remaining_bits) != i32::try_from(er).unwrap_or(-1) {
        return fail(K::EndpointRangeNotDerived);
    }
    // Check 7 (basisu_astc_helpers.h via the encoders)
    let endpoints = log_block.endpoints.get(..total_cem_vals as usize).unwrap_or(&[]);
    let weights = log_block.weights.get(..total_grid_weights as usize).unwrap_or(&[]);
    if !values_in_range(endpoints, er) || !values_in_range(weights, wr) {
        return fail(K::ValueOutOfRange);
    }

    // Block mode (11 bits): weight grid dimensions, weight ISE range, dual plane
    let config_bits = get_config_bits(log_block)?;
    // Check 8 (basisu_astc_helpers.h): the partition id (C++ Debug asserts; release would OR an unmasked id).
    let pid = u32::from(log_block.partition_id);
    if if num_parts > 1 { pid >= NUM_PARTITION_PATTERNS } else { pid != 0 } {
        return fail(K::PartitionId);
    }
    // Then the partition count - 1 (2 bits)
    // PORTING NOTE: the 128-bit block is two u64 halves (lo / hi). JS: four u32 limbs or BigInt (not hot).
    let mut lo = u64::from(config_bits) | (u64::from(num_parts - 1) << 11);
    let mut hi = 0u64;
    let bit_pos = if num_parts > 1 {
        // Partition seed (10 bits), then the 6-bit CEM field: all partitions use the same CEM, so selector 00 then the CEM.
        lo |= (u64::from(pid) << 13) | (u64::from(cem) << 25);
        29
    } else {
        // CEM (4 bits)
        lo |= u64::from(cem) << 13;
        17
    };
    let total_weight_bits = total_weight_bits.unsigned_abs();
    if log_block.dual_plane {
        // Colour component selector (2 bits), just below the weights
        astc_acc128_insert(&mut lo, &mut hi, 128 - total_weight_bits - 2, u64::from(ccs & 3));
    }
    // Pack the endpoints forwards, after the header (values checked; positions <= 128)
    let (en, eg) = range_bits_and_group(er).ok_or(AstcError::InvalidIseRange)?;
    encode_bise_acc128(&mut lo, &mut hi, endpoints, bit_pos, en, eg, None);
    // Pack the weights backwards: bit k of the weight stream goes to block bit 127 - k
    let (wn, wg) = range_bits_and_group(wr).ok_or(AstcError::InvalidIseRange)?;
    let (mut weight_lo, mut weight_hi) = (0u64, 0u64);
    encode_bise_acc128(&mut weight_lo, &mut weight_hi, weights, 0, wn, wg, None);
    lo |= rev_qword(weight_hi);
    hi |= rev_qword(weight_lo);
    // Store as little-endian words (bit k of the block is bit k & 7 of byte k >> 3)
    let mut vals = [0u8; 16];
    vals[..8].copy_from_slice(&lo.to_le_bytes());
    vals[8..].copy_from_slice(&hi.to_le_bytes());
    Ok(AstcBlock { vals })
}

/// The streamlined packer for XUASTC LDR logical blocks (identical output to [`pack_astc_block`] on them). The C++
/// Debug build also runs `pack_astc_block` and asserts identical status and bytes; Rust ports that cross-check as unit
/// tests and the xcheck gates (approved Q24).
///
/// # Errors
/// As [`pack_astc_block_xuastc_ldr_internal`].
///
/// # Panics
/// Debug builds only: `debug_assert!` on [`AstcError::StreamlinedContract`] (its contract is C++ Debug asserts, so a
/// violation is a caller contract error). Release builds return the error.
/// Data-driven callers use the non-asserting [`pack_astc_block_xuastc_ldr_internal`].
///
/// C++: `astc_helpers::pack_astc_block_xuastc_ldr` (`basisu_astc_helpers.h`, declared at 276)
pub fn pack_astc_block_xuastc_ldr(log_block: &LogAstcBlock) -> Result<AstcBlock, AstcError> {
    let r = pack_astc_block_xuastc_ldr_internal(log_block);
    assert_no_caller_error(&r, "pack_astc_block_xuastc_ldr", |e| matches!(e, AstcError::StreamlinedContract(_)));
    r
}

#[cfg(test)]
#[allow(clippy::cast_possible_truncation)]
mod tests {
    use super::*;

    use crate::astc_helpers::test_util::Rng;
    use crate::astc_helpers::{
        G_ASTC_BLOCK_SIZES, PackStats, VALIDATE_EARLY_OUT_AT_ENDPOINT_ISE_CHECKS,
        VALIDATE_SKIP_FINAL_ENDPOINT_WEIGHT_PACKING, unpack_block_quiet,
    };

    fn rnd_block(r: &mut Rng) -> [u8; 16] {
        core::array::from_fn(|_| u8::try_from(r.below(256)).unwrap())
    }

    /// Random physical blocks: whatever unpacks re-packs, and unpack(pack(unpack(x))) == unpack(x) (SPEC A.7.4).
    #[test]
    fn random_physical_round_trip() {
        let mut r = Rng::new(11);
        let (mut accepted, mut exact) = (0, 0);
        for i in 0..200_000u32 {
            let [bw, bh] = G_ASTC_BLOCK_SIZES[(i % 14) as usize];
            let b = rnd_block(&mut r);
            let Ok(l) = unpack_block_quiet(&b, u32::from(bw), u32::from(bh), true) else { continue };
            accepted += 1;
            let p = pack_astc_block_quiet(&l, 0, None).unwrap();
            exact += u32::from(p.vals == b);
            let l2 = unpack_block_quiet(&p.vals, u32::from(bw), u32::from(bh), true).unwrap();
            assert_eq!(l2, l, "block {b:02x?}");
            // The streamlined packer agrees with the reference wherever its contract holds.
            if let Ok(q) = pack_astc_block_xuastc_ldr_internal(&l) {
                assert_eq!(q, p, "streamlined vs reference {b:02x?}");
            }
        }
        assert!(accepted > 20_000 && exact > 1_000, "{accepted} {exact}");
    }

    /// Random valid logical blocks: pack -> unpack is the identity; the suboptimal flag is honoured.
    #[test]
    fn random_logical_round_trip_and_suboptimal() {
        let mut r = Rng::new(5);
        let (mut ok, mut subopt) = (0, 0);
        for _ in 0..100_000 {
            let [bw, bh] = G_ASTC_BLOCK_SIZES[r.below(14) as usize];
            let mut l = LogAstcBlock {
                grid_width: u8::try_from(2 + r.below(u32::from(bw) - 1)).unwrap(),
                grid_height: u8::try_from(2 + r.below(u32::from(bh) - 1)).unwrap(),
                dual_plane: r.below(4) == 0,
                weight_ise_range: u8::try_from(r.below(12)).unwrap(),
                num_partitions: u8::try_from(1 + r.below(4)).unwrap(),
                endpoint_ise_range: 20,
                ..LogAstcBlock::default()
            };
            if l.dual_plane {
                l.color_component_selector = u8::try_from(r.below(4)).unwrap();
            }
            let base = r.below(4);
            for j in 0..usize::from(l.num_partitions) {
                l.color_endpoint_modes[j] = u8::try_from((base + r.below(2)).min(3) * 4 + r.below(4)).unwrap();
            }
            if l.num_partitions > 1 {
                l.partition_id = u16::try_from(r.below(1024)).unwrap();
                if r.below(4) == 0 {
                    l.uses_suboptimal_cem_encoding = true;
                    let c0 = l.color_endpoint_modes[0];
                    for c in l.color_endpoint_modes.iter_mut().take(usize::from(l.num_partitions)) {
                        *c = c0;
                    }
                }
            }
            match pack_astc_block_quiet(&l, 0, None) {
                Err(AstcError::EndpointRangeMismatch { expected }) => l.endpoint_ise_range = expected,
                Ok(_) => {}
                Err(_) => continue,
            }
            let el = get_ise_levels(u32::from(l.endpoint_ise_range)).unwrap();
            let wl = get_ise_levels(u32::from(l.weight_ise_range)).unwrap();
            for e in &mut l.endpoints {
                *e = u8::try_from(r.below(el)).unwrap();
            }
            for w in &mut l.weights {
                *w = u8::try_from(r.below(wl)).unwrap();
            }
            let (tcv, nw) = (
                l.color_endpoint_modes
                    .iter()
                    .take(usize::from(l.num_partitions))
                    .map(|&c| 2 + 2 * usize::from(c >> 2))
                    .sum::<usize>(),
                grid_weight_counts(&l).0 as usize,
            );
            l.endpoints[tcv..].fill(0);
            l.weights[nw..].fill(0);
            let mut st = PackStats::new();
            let p = pack_astc_block_quiet(&l, 0, Some(&mut st)).unwrap();
            assert!(st.header_bits >= 17 && st.weight_bits >= 24);
            let back = unpack_block_quiet(&p.vals, u32::from(bw), u32::from(bh), true).unwrap();
            assert_eq!(back, l);
            ok += 1;
            subopt += u32::from(l.uses_suboptimal_cem_encoding);
            match pack_astc_block_xuastc_ldr_internal(&l) {
                Ok(q) => assert_eq!(q, p),
                Err(e) => assert!(
                    matches!(e, AstcError::StreamlinedContract(_))
                        && (l.uses_suboptimal_cem_encoding
                            || l.color_endpoint_modes
                                .iter()
                                .take(usize::from(l.num_partitions))
                                .any(|&c| c != l.color_endpoint_modes[0])),
                    "{e:?} {l:?}"
                ),
            }
        }
        assert!(ok > 10_000 && subopt > 500, "{ok} {subopt}");
    }

    #[test]
    fn pack_error_order_flags_and_stats() {
        let mut l = LogAstcBlock {
            grid_width: 4,
            grid_height: 4,
            weight_ise_range: 5,
            num_partitions: 1,
            endpoint_ise_range: 20,
            color_endpoint_modes: [8, 0, 0, 0],
            ..LogAstcBlock::default()
        };
        l.endpoint_ise_range = 4; // never the derived range here
        let mut st = PackStats::new();
        let Err(AstcError::EndpointRangeMismatch { expected }) = pack_astc_block_quiet(&l, 0, Some(&mut st)) else {
            panic!("expected a range mismatch")
        };
        // Header stats were accumulated before the failure: 11 + 2 + 4.
        assert_eq!((st.header_bits, st.endpoint_bits, st.weight_bits), (17, 0, 0));
        l.endpoint_ise_range = expected;
        assert!(pack_astc_block_quiet(&l, VALIDATE_EARLY_OUT_AT_ENDPOINT_ISE_CHECKS, None).is_ok());
        assert!(pack_astc_block_quiet(&l, VALIDATE_SKIP_FINAL_ENDPOINT_WEIGHT_PACKING, None).is_ok());
        l.weights[0] = 8; // >= levels(5) = 8
        assert_eq!(pack_astc_block_quiet(&l, 0, None), Err(AstcError::ValueOutOfRange));
        assert_eq!(
            pack_astc_block_xuastc_ldr_internal(&l),
            Err(AstcError::StreamlinedContract(StreamlinedCheck::ValueOutOfRange))
        );
        l.weights[0] = 0;
        let mut e = l;
        e.error_flag = true;
        assert_eq!(pack_astc_block_quiet(&e, 0, None), Err(AstcError::ErrorFlagSet));
        let mut e = l;
        e.uses_suboptimal_cem_encoding = true;
        assert_eq!(pack_astc_block_quiet(&e, 0, None), Err(AstcError::SuboptimalSinglePartition));
        let mut e = l;
        e.num_partitions = 2;
        e.color_endpoint_modes = [0, 12, 0, 0];
        assert_eq!(pack_astc_block_quiet(&e, 0, None), Err(AstcError::CemClassSpan));
        let mut e = l;
        e.grid_width = 13;
        assert_eq!(pack_astc_block_quiet(&e, 0, None), Err(AstcError::UnencodableBlockMode));
        // Both solid flags: a caller error (C++ release would pack the LDR void extent).
        let mut s = l;
        s.solid_color_flag_ldr = true;
        s.solid_color_flag_hdr = true;
        s.solid_color = [1, 2, 3, 4];
        assert_eq!(pack_astc_block_quiet(&s, 0, None), Err(AstcError::ConflictingSolidFlags));
        assert!(pack_astc_block_xuastc_ldr_internal(&s).is_err());
        s.solid_color_flag_hdr = false;
        assert_eq!(pack_astc_block_quiet(&s, 0, None).unwrap(), pack_void_extent_ldr(1, 2, 3, 4, None));
        // Single plane with a non-zero CCS: a caller error (C++ release drops the selector), checked first.
        let mut c = l;
        c.dual_plane = false;
        c.color_component_selector = 2;
        assert_eq!(pack_astc_block_quiet(&c, 0, None), Err(AstcError::SinglePlaneCcs));
        c.solid_color_flag_ldr = true;
        c.solid_color_flag_hdr = true;
        assert_eq!(pack_astc_block_quiet(&c, 0, None), Err(AstcError::SinglePlaneCcs));
        assert_eq!(unpack_block_quiet(&[0; 16], 3, 3, true), Err(AstcError::InvalidBlockSize));
        assert_eq!(rev_qword(1), 1 << 63);
    }

    /// A 2-partition CEM 8 test block with its derived endpoint range.
    fn two_partition_block() -> LogAstcBlock {
        let mut l = LogAstcBlock {
            grid_width: 4,
            grid_height: 4,
            weight_ise_range: 5,
            num_partitions: 2,
            endpoint_ise_range: 20,
            color_endpoint_modes: [8, 8, 0, 0],
            partition_id: 5,
            ..LogAstcBlock::default()
        };
        let Err(AstcError::EndpointRangeMismatch { expected }) = pack_astc_block_quiet(&l, 0, None) else {
            panic!("expected a range mismatch")
        };
        l.endpoint_ise_range = expected;
        l
    }

    #[test]
    fn streamlined_partition_id_check_8() {
        let l = two_partition_block();
        assert_eq!(pack_astc_block_xuastc_ldr_internal(&l), pack_astc_block_quiet(&l, 0, None));
        assert!(pack_astc_block_xuastc_ldr_internal(&l).is_ok());
        for pid in [1024u16, 0xFFFF] {
            let mut m = l;
            m.partition_id = pid;
            assert_eq!(pack_astc_block_quiet(&m, 0, None), Err(AstcError::InvalidPartitionId));
            assert_eq!(
                pack_astc_block_xuastc_ldr_internal(&m),
                Err(AstcError::StreamlinedContract(StreamlinedCheck::PartitionId))
            );
        }
        let mut o = LogAstcBlock {
            grid_width: 4,
            grid_height: 4,
            weight_ise_range: 5,
            num_partitions: 1,
            endpoint_ise_range: 20,
            color_endpoint_modes: [8, 0, 0, 0],
            ..LogAstcBlock::default()
        };
        if let Err(AstcError::EndpointRangeMismatch { expected }) = pack_astc_block_quiet(&o, 0, None) {
            o.endpoint_ise_range = expected;
        }
        assert!(pack_astc_block_xuastc_ldr_internal(&o).is_ok());
        o.partition_id = 77;
        assert_eq!(pack_astc_block_quiet(&o, 0, None), Err(AstcError::InvalidPartitionId));
        assert_eq!(
            pack_astc_block_xuastc_ldr_internal(&o),
            Err(AstcError::StreamlinedContract(StreamlinedCheck::PartitionId))
        );
    }

    /// Caller parameter errors `debug_assert!` in Debug builds and
    /// returns exactly its `_quiet` variant's error in Release builds. One test body for both builds (equal test counts).
    #[allow(clippy::needless_pass_by_value)] // consumed only in Release
    fn check_caller_error<T: PartialEq + core::fmt::Debug>(
        public: impl FnOnce() -> Result<T, AstcError>,
        quiet: Result<T, AstcError>,
    ) {
        assert!(quiet.is_err());
        let r = std::panic::catch_unwind(std::panic::AssertUnwindSafe(public));
        if cfg!(debug_assertions) {
            assert!(r.is_err(), "expected the caller-error debug_assert");
        } else {
            assert_eq!(r.expect("no panic in Release"), quiet);
        }
    }

    #[test]
    fn public_entry_points_assert_on_caller_errors() {
        use crate::astc_helpers::{
            create_quant_tables, create_quant_tables_quiet, decode_bise, decode_bise_quiet, encode_bise,
            encode_bise_fast, encode_bise_fast_quiet, encode_bise_quiet, unpack_block,
        };
        let mut l = two_partition_block();
        l.partition_id = 0xFFFF;
        check_caller_error(|| pack_astc_block_xuastc_ldr(&l), pack_astc_block_xuastc_ldr_internal(&l));
        let mut s = LogAstcBlock { solid_color_flag_ldr: true, solid_color_flag_hdr: true, ..LogAstcBlock::default() };
        check_caller_error(|| pack_astc_block(&s, 0, None), pack_astc_block_quiet(&s, 0, None));
        s.solid_color_flag_hdr = false;
        s.color_component_selector = 3;
        check_caller_error(|| pack_astc_block(&s, 0, None), pack_astc_block_quiet(&s, 0, None));
        check_caller_error(|| unpack_block(&[0; 16], 3, 3, true), unpack_block_quiet(&[0; 16], 3, 3, true));
        let (mut a, mut b) = ([0u8; 16], [0u8; 16]);
        check_caller_error(|| encode_bise(&mut a, &[0], 0, 21, None), encode_bise_quiet(&mut b, &[0], 0, 21, None));
        check_caller_error(
            || encode_bise_fast(&mut a, &[9], 0, 2, None),
            encode_bise_fast_quiet(&mut b, &[9], 0, 2, None),
        );
        let (mut va, mut vb) = ([0u8; 4], [0u8; 4]);
        check_caller_error(|| decode_bise(21, &mut va, &a, 0), decode_bise_quiet(21, &mut vb, &b, 0));
        check_caller_error(
            || create_quant_tables(None, None, None, None, 3, false),
            create_quant_tables_quiet(None, None, None, None, 3, false),
        );
    }

    /// Data errors never assert: a reserved block mode from the block bytes is an `Err` in every build.
    #[test]
    fn unpack_data_errors_do_not_assert() {
        assert_eq!(crate::astc_helpers::unpack_block(&[0; 16], 4, 4, true), Err(AstcError::ReservedBlockMode));
        let l = two_partition_block();
        // Not a caller error of pack_astc_block: a plain `Err`.
        let mut m = l;
        m.endpoint_ise_range = 4;
        assert!(matches!(pack_astc_block(&m, 0, None), Err(AstcError::EndpointRangeMismatch { .. })));
    }

    #[test]
    fn void_extent_bytes_and_stats() {
        let mut s = PackStats::new();
        let b = pack_void_extent_ldr(0x0102, 0x0304, 0x0506, 0x0708, Some(&mut s));
        assert_eq!(b.vals, [0xFC, 0xFD, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 2, 1, 4, 3, 6, 5, 8, 7]);
        let b = pack_void_extent_hdr(0x3C00, 0, 0xFFFF, 1, Some(&mut s));
        assert_eq!(b.vals, [0xFC, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0x3C, 0, 0, 0xFF, 0xFF, 1, 0]);
        assert_eq!(s.header_bits, 80 + 72);
        s.header_bits = u32::MAX;
        let _ = pack_void_extent_hdr(0, 0, 0, 0, Some(&mut s));
        assert_eq!(s.header_bits, 71);
    }
}
