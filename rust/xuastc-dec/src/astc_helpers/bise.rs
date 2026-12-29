// bise.rs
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

//! BISE (bounded integer sequence encoding; SPEC A.2): the reference encoder `encode_bise`, the separately implemented
//! 128-bit accumulator encoder `encode_bise_fast` (two independent implementations, so cross-checking them
//! means something), and the decoder `decode_bise` / `decode_bise_u128`.
//!
//! Bit convention: bit `k` of a 16-byte block is bit `k & 7` of byte `k >> 3` (C++ on little-endian hosts; the C++
//! `uint32_t*` destination is a `[u8; 16]` here).
//!
//! Contract checks: C++ only Debug-asserts that every value is below the range's level
//! count, that the range is valid and (in `encode_bise_fast`) that the last written bit is <= 160. Release C++ on
//! violations: an invalid range reads `g_ise_range_table` out of bounds (UB); a value >= levels of a trit / quint range
//! reads the trit / quint encode table out of bounds (UB), while for a bits-only range it is well defined but wrong
//! (the value's extra high bits are OR-combined into the following bit positions, corrupting the next fields); a write past
//! bit 160 overruns the 20-byte temp buffer of `encode_bise` (UB). Rust checks all of these before writing anything
//! and returns an error (the "Rust-stricter" class of the cross-checks). Bits at positions 128..160 are discarded,
//! as in C++.

use super::tables::{G_ASTC_QUINT_ENCODE, G_ASTC_TRIT_ENCODE, G_ISE_RANGE_TABLE, S_QUINT_DECODE, S_TRIT_DECODE};
use super::uint128::Uint128;
use super::{AstcError, assert_no_caller_error, get_ise_levels};

/// Per-value trit multipliers. Function-local `static` in C++ (rule R10).
///
/// C++: `s_muls` in `astc_helpers::astc_encode_trits` (`basisu_astc_helpers.h`)
const ASTC_ENCODE_TRITS_MULS: [u32; 5] = [1, 3, 9, 27, 81];

/// Per-value quint multipliers. Function-local `static` in C++ (rule R10).
///
/// C++: `s_muls` in `astc_helpers::astc_encode_quints` (`basisu_astc_helpers.h`)
const ASTC_ENCODE_QUINTS_MULS: [u32; 3] = [1, 5, 25];

/// Trit-code bits stored after each of the 5 values of a trit group. Function-local `static` in C++ (rule R10).
///
/// C++: `s_t_bits` in `astc_helpers::decode_trit_block` (`basisu_astc_helpers.h`)
const DECODE_TRIT_BLOCK_T_BITS: [u32; 5] = [2, 2, 1, 2, 1];

/// Quint-code bits stored after each of the 3 values of a quint group. Function-local `static` in C++ (rule R10).
///
/// C++: `s_t_bits` in `astc_helpers::decode_quint_block` (`basisu_astc_helpers.h`)
const DECODE_QUINT_BLOCK_T_BITS: [u32; 3] = [3, 2, 2];

/// The encoders write into this many bytes; positions 128..160 are discarded (C++ `uint32_t temp[5]`).
const ENCODE_TEMP_BYTES: usize = 20;

/// `(bits, trits, quints)` of a valid range.
fn range_row(range: u32) -> Option<(u32, bool, bool)> {
    let r = G_ISE_RANGE_TABLE.get(usize::try_from(range).ok()?)?;
    Some((u32::try_from(r[0]).ok()?, r[1] != 0, r[2] != 0))
}

/// Validates the shared encoder contract and returns `(bits per value, group size 5 / 3 / 1)`.
fn check_encode_contract(src_vals: &[u8], bit_pos: u32, range: i32) -> Result<(u32, usize), AstcError> {
    let range = u32::try_from(range).map_err(|_| AstcError::InvalidIseRange)?;
    let (n, trits, quints) = range_row(range).ok_or(AstcError::InvalidIseRange)?;
    let levels = get_ise_levels(range).ok_or(AstcError::InvalidIseRange)?;
    if src_vals.iter().any(|&v| u32::from(v) >= levels) {
        return Err(AstcError::ValueOutOfRange);
    }
    let group_size: usize = if trits {
        5
    } else if quints {
        3
    } else {
        1
    };
    // Bits written: whole groups for trits/quints (a partial last group is written in full), num_vals * n otherwise.
    let count = u64::try_from(src_vals.len()).map_err(|_| AstcError::BufferTooSmall)?;
    let gs = u64::try_from(group_size).map_err(|_| AstcError::BufferTooSmall)?;
    let group_bits = match group_size {
        5 => 5 * u64::from(n) + 8,
        3 => 3 * u64::from(n) + 7,
        _ => u64::from(n),
    };
    let total_bits = count.div_ceil(gs) * group_bits;
    if total_bits > 0 && u64::from(bit_pos) + total_bits > 160 {
        return Err(AstcError::BufferTooSmall);
    }
    Ok((n, group_size))
}

/// ORs a 1..=9-bit `code` into `dst` at `*bit_offset` and advances it (a `codesize` of 0 writes nothing).
///
/// C++: `astc_helpers::astc_set_bits_1_to_9` (`basisu_astc_helpers.h`)
fn astc_set_bits_1_to_9(dst: &mut [u8], bit_offset: &mut u32, code: u32, codesize: u32) {
    debug_assert!(codesize <= 9);
    if codesize != 0 {
        let byte_bit_offset = *bit_offset & 7;
        let val = code << byte_bit_offset;
        let index = (*bit_offset >> 3) as usize;
        // In range by the caller's contract check (last bit < 160); a miss is skipped, never a panic.
        debug_assert!(index < dst.len());
        if let Some(b) = dst.get_mut(index) {
            *b |= val.to_le_bytes()[0];
        }
        if codesize > 8 - byte_bit_offset {
            if let Some(b) = dst.get_mut(index + 1) {
                *b |= val.to_le_bytes()[1];
            }
        }
        *bit_offset += codesize;
    }
}

/// Bits `low..=high` of `bits` (`high - low + 1` must be 1..=31).
///
/// C++: `astc_helpers::astc_extract_bits` (`basisu_astc_helpers.h`)
fn astc_extract_bits(bits: u32, low: u32, high: u32) -> u32 {
    (bits >> low) & ((1u32 << (high - low + 1)) - 1)
}

/// ORs the low `total_bits` (<= 31) bits of `value` into `output` at `*bit_pos`, byte by byte (endian safe).
///
/// C++: `astc_helpers::astc_set_bits` (`basisu_astc_helpers.h`)
pub(crate) fn astc_set_bits(output: &mut [u8], bit_pos: &mut u32, value: u32, total_bits: u32) {
    debug_assert!(total_bits <= 31 && value < (1u32 << total_bits));
    let (mut value, mut total_bits) = (value, total_bits);
    while total_bits != 0 {
        let bits_to_write = total_bits.min(8 - (*bit_pos & 7));
        debug_assert!(((*bit_pos >> 3) as usize) < output.len());
        if let Some(b) = output.get_mut((*bit_pos >> 3) as usize) {
            // C++: static_cast<uint8_t>(value << (bit_pos & 7)); high bits shifted out are dropped.
            *b |= (value << (*bit_pos & 7)).to_le_bytes()[0];
        }
        *bit_pos += bits_to_write;
        total_bits -= bits_to_write;
        value >>= bits_to_write;
    }
}

/// Encodes one group of 3 values (quint ranges) with `n` bits each: `3n + 7` bits.
///
/// C++: `astc_helpers::astc_encode_quints` (`basisu_astc_helpers.h`)
fn astc_encode_quints(output: &mut [u8], values: [u8; 3], bit_pos: &mut u32, n: u32, stats: Option<&mut u32>) {
    let mut quints = 0u32;
    let mut bits = [0u32; 3];
    let bit_mask = (1u32 << n) - 1;
    for (i, &v) in values.iter().enumerate() {
        let t = u32::from(v) >> n;
        quints += t * ASTC_ENCODE_QUINTS_MULS.get(i).copied().unwrap_or(0);
        if let Some(b) = bits.get_mut(i) {
            *b = u32::from(v) & bit_mask;
        }
    }
    debug_assert!(quints < 125);
    let t = u32::from(G_ASTC_QUINT_ENCODE.get(quints as usize).copied().unwrap_or(0));
    let [b0, b1, b2] = bits;
    astc_set_bits(
        output,
        bit_pos,
        b0 | (astc_extract_bits(t, 0, 2) << n)
            | (b1 << (3 + n))
            | (astc_extract_bits(t, 3, 4) << (3 + n * 2))
            | (b2 << (5 + n * 2))
            | (astc_extract_bits(t, 5, 6) << (5 + n * 3)),
        7 + n * 3,
    );
    if let Some(s) = stats {
        *s = s.wrapping_add(n * 3 + 7);
    }
}

/// Encodes one group of 5 values (trit ranges) with `n` bits each: `5n + 8` bits, written as two parts.
///
/// C++: `astc_helpers::astc_encode_trits` (`basisu_astc_helpers.h`)
fn astc_encode_trits(output: &mut [u8], values: [u8; 5], bit_pos: &mut u32, n: u32, stats: Option<&mut u32>) {
    let mut trits = 0u32;
    let mut bits = [0u32; 5];
    let bit_mask = (1u32 << n) - 1;
    for (i, &v) in values.iter().enumerate() {
        let t = u32::from(v) >> n;
        trits += t * ASTC_ENCODE_TRITS_MULS.get(i).copied().unwrap_or(0);
        if let Some(b) = bits.get_mut(i) {
            *b = u32::from(v) & bit_mask;
        }
    }
    debug_assert!(trits < 243);
    let t = u32::from(G_ASTC_TRIT_ENCODE.get(trits as usize).copied().unwrap_or(0));
    let [b0, b1, b2, b3, b4] = bits;
    astc_set_bits(output, bit_pos, b0 | (astc_extract_bits(t, 0, 1) << n) | (b1 << (2 + n)), n * 2 + 2);
    astc_set_bits(
        output,
        bit_pos,
        astc_extract_bits(t, 2, 3)
            | (b2 << 2)
            | (astc_extract_bits(t, 4, 4) << (2 + n))
            | (b3 << (3 + n))
            | (astc_extract_bits(t, 5, 6) << (3 + n * 2))
            | (b4 << (5 + n * 2))
            | (astc_extract_bits(t, 7, 7) << (5 + n * 3)),
        n * 3 + 6,
    );
    if let Some(s) = stats {
        *s = s.wrapping_add(n * 5 + 8);
    }
}

/// Packs `src_vals` (ISE symbols of range `range`) with BISE and ORs them into `dst` starting at bit `bit_pos`. The
/// reference encoder: groups are written field by field through a zeroed 20-byte temp buffer (bits 128..160 are
/// discarded), a partial last trit/quint group is padded with zero values and written whole. `*stats` (if given) is
/// increased by the bits written (whole groups), wrapping like the C++ `uint32_t`.
///
/// # Errors
/// [`AstcError::InvalidIseRange`] for a range outside 0..=20; [`AstcError::ValueOutOfRange`] when a value is not
/// below the range's level count; [`AstcError::BufferTooSmall`] when the written bits would end past bit 160. C++
/// only Debug-asserts these (release: UB, except a too-large value of a bits-only range, whose extra bits C++ OR-combines into
/// the following positions; module docs); nothing is written (and `stats` is unchanged) on error.
///
/// # Panics
/// Debug builds only: `debug_assert!` on every error of this function, which can only come from the calling programmer (mirrors C++ `BASISU_ASSERT_CALLER_ERROR`). Release builds return the error. Data-driven callers use the non-asserting `encode_bise_quiet`.
///
/// C++: `astc_helpers::encode_bise` (`basisu_astc_helpers.h`, declared at 249)
pub fn encode_bise(
    dst: &mut [u8; 16],
    src_vals: &[u8],
    bit_pos: u32,
    range: i32,
    stats: Option<&mut u32>,
) -> Result<(), AstcError> {
    let r = encode_bise_quiet(dst, src_vals, bit_pos, range, stats);
    assert_no_caller_error(&r, "encode_bise", |_| true);
    r
}

/// Non-asserting variant of [`encode_bise`] (identical results, never `debug_assert!`s on its inputs), for paths fed by
/// file / stream data and for the cross-checks.
///
/// # Errors
/// As [`encode_bise`].
///
/// C++: `astc_helpers::encode_bise` (`basisu_astc_helpers.h`, declared at 249)
pub(crate) fn encode_bise_quiet(
    dst: &mut [u8; 16],
    src_vals: &[u8],
    bit_pos: u32,
    range: i32,
    stats: Option<&mut u32>,
) -> Result<(), AstcError> {
    let (num_bits, group_size) = check_encode_contract(src_vals, bit_pos, range)?;
    let mut temp = [0u8; ENCODE_TEMP_BYTES];
    let mut bit_pos = bit_pos;
    let mut stats = stats;
    if group_size > 1 {
        // Range has trits or quints: pack each group of 5 or 3 values (always whole groups).
        for chunk in src_vals.chunks(group_size) {
            let mut vals = [0u8; 5];
            for (d, &s) in vals.iter_mut().zip(chunk) {
                *d = s;
            }
            if group_size == 5 {
                astc_encode_trits(&mut temp, vals, &mut bit_pos, num_bits, stats.as_deref_mut());
            } else {
                let [v0, v1, v2, _, _] = vals;
                astc_encode_quints(&mut temp, [v0, v1, v2], &mut bit_pos, num_bits, stats.as_deref_mut());
            }
        }
    } else {
        for &v in src_vals {
            astc_set_bits_1_to_9(&mut temp, &mut bit_pos, u32::from(v), num_bits);
        }
        if let Some(s) = stats {
            // C++: *pStats += num_vals * num_bits (int product, unsigned wrap).
            *s = s.wrapping_add(u32::try_from(src_vals.len()).unwrap_or(u32::MAX).wrapping_mul(num_bits));
        }
    }
    // C++ ORs temp[0..3] (the first 16 bytes) into pDst[0..3].
    for (d, t) in dst.iter_mut().zip(temp) {
        *d |= t;
    }
    Ok(())
}

/// Reverses the 32 bits of `bits` (the C++ swap-and-mask sequence; equal to `u32::reverse_bits`).
///
/// C++: `astc_helpers::rev_dword` (`basisu_astc_helpers.h`)
#[must_use]
pub fn rev_dword(bits: u32) -> u32 {
    // PORTING NOTE: no rotate in Python/JS: `((bits << 16) | (bits >>> 16)) >>> 0` (JS); Python: mask to u32.
    let mut v = bits.rotate_left(16); // (bits << 16) | (bits >> 16)
    v = ((v & 0x00ff_00ff) << 8) | ((v & 0xff00_ff00) >> 8);
    v = ((v & 0x0f0f_0f0f) << 4) | ((v & 0xf0f0_f0f0) >> 4);
    v = ((v & 0x3333_3333) << 2) | ((v & 0xcccc_cccc) >> 2);
    v = ((v & 0x5555_5555) << 1) | ((v & 0xaaaa_aaaa) >> 1);
    v
}

/// Reverses the 64 bits of `bits`: `rev_dword` of the low word into the high word and vice versa.
///
/// C++ file `static`: exposed for verification only, hidden from the docs (like the other file statics).
///
/// C++: `astc_helpers::rev_qword` (file `static`, `basisu_astc_helpers.h`)
#[doc(hidden)]
#[must_use]
pub fn rev_qword(bits: u64) -> u64 {
    #[allow(clippy::cast_possible_truncation)] // word extraction, as the C++ casts
    let (lo, hi) = (bits as u32, (bits >> 32) as u32);
    (u64::from(rev_dword(lo)) << 32) | u64::from(rev_dword(hi))
}

/// `(bits per value, group size)` of a valid ISE range, for the packers (internal).
pub(crate) fn range_bits_and_group(range: u32) -> Option<(u32, usize)> {
    let (n, t, q) = range_row(range)?;
    Some((
        n,
        if t {
            5
        } else if q {
            3
        } else {
            1
        },
    ))
}

/// ORs `v` (< 2^40) into the 128-bit accumulator `(lo, hi)` at `bit_pos`; bits at positions >= 128 are discarded.
///
/// C++: `astc_helpers::astc_acc128_insert` (`basisu_astc_helpers.h`)
pub(crate) fn astc_acc128_insert(lo: &mut u64, hi: &mut u64, bit_pos: u32, v: u64) {
    debug_assert!(v < (1u64 << 40));
    if bit_pos < 64 {
        *lo |= v << bit_pos;
        *hi |= (v >> 1) >> (63 - bit_pos); // the bits that straddle into hi; never shifts by 64 or more
    } else if bit_pos < 128 {
        *hi |= v << (bit_pos - 64);
    }
}

/// The `5n + 8`-bit encoding of a group of 5 values as one integer (bit-identical to `astc_encode_trits`).
///
/// C++: `astc_helpers::astc_encode_trit_group` (`basisu_astc_helpers.h`)
fn astc_encode_trit_group(vals: [u8; 5], n: u32) -> u64 {
    let bit_mask = (1u32 << n) - 1;
    let [v0, v1, v2, v3, v4] = vals.map(u32::from);
    let trits = (v0 >> n) + (v1 >> n) * 3 + (v2 >> n) * 9 + (v3 >> n) * 27 + (v4 >> n) * 81;
    debug_assert!(trits < 243);
    let t = u32::from(G_ASTC_TRIT_ENCODE.get(trits as usize).copied().unwrap_or(0));
    let part0 = (v0 & bit_mask) | ((t & 3) << n) | ((v1 & bit_mask) << (2 + n));
    let part1 = ((t >> 2) & 3)
        | ((v2 & bit_mask) << 2)
        | (((t >> 4) & 1) << (2 + n))
        | ((v3 & bit_mask) << (3 + n))
        | (((t >> 5) & 3) << (3 + n * 2))
        | ((v4 & bit_mask) << (5 + n * 2))
        | ((t >> 7) << (5 + n * 3));
    u64::from(part0) | (u64::from(part1) << (n * 2 + 2))
}

/// The `3n + 7`-bit encoding of a group of 3 values as one integer (bit-identical to `astc_encode_quints`).
///
/// C++: `astc_helpers::astc_encode_quint_group` (`basisu_astc_helpers.h`)
fn astc_encode_quint_group(vals: [u8; 3], n: u32) -> u32 {
    let bit_mask = (1u32 << n) - 1;
    let [v0, v1, v2] = vals.map(u32::from);
    let quints = (v0 >> n) + (v1 >> n) * 5 + (v2 >> n) * 25;
    debug_assert!(quints < 125);
    let t = u32::from(G_ASTC_QUINT_ENCODE.get(quints as usize).copied().unwrap_or(0));
    (v0 & bit_mask)
        | ((t & 7) << n)
        | ((v1 & bit_mask) << (3 + n))
        | (((t >> 3) & 3) << (3 + n * 2))
        | ((v2 & bit_mask) << (5 + n * 2))
        | ((t >> 5) << (5 + n * 3))
}

/// ORs the BISE encoding of `src_vals` into `(lo, hi)` starting at `bit_pos` (same contract and `stats` semantics as
/// `encode_bise`; values and bounds already validated by the caller).
///
/// C++: `astc_helpers::encode_bise_acc128` (`basisu_astc_helpers.h`)
#[allow(clippy::many_single_char_names)] // l, h, n, ... mirror the C++
pub(crate) fn encode_bise_acc128(
    lo: &mut u64,
    hi: &mut u64,
    src_vals: &[u8],
    bit_pos: u32,
    n: u32,
    group_size: usize,
    stats: Option<&mut u32>,
) {
    // Accumulate in locals, as the C++ does.
    let (mut l, mut h) = (*lo, *hi);
    let mut bit_pos = bit_pos;
    let num_vals = src_vals.len();
    let stat_bits;
    if group_size == 5 || group_size == 3 {
        let group_bits = if group_size == 5 { n * 5 + 8 } else { n * 3 + 7 };
        let num_full_groups = num_vals / group_size;
        let num_left = num_vals % group_size;
        for g in src_vals.chunks_exact(group_size) {
            let v = if let Ok(g5) = <&[u8; 5]>::try_from(g) {
                astc_encode_trit_group(*g5, n)
            } else if let Ok(g3) = <&[u8; 3]>::try_from(g) {
                u64::from(astc_encode_quint_group(*g3, n))
            } else {
                0
            };
            astc_acc128_insert(&mut l, &mut h, bit_pos, v);
            bit_pos = bit_pos.wrapping_add(group_bits);
        }
        if num_left != 0 {
            // Partial last group: written as a full group, missing values are 0 (like encode_bise()).
            let mut temp_vals = [0u8; 5];
            for (d, &s) in temp_vals.iter_mut().zip(src_vals.get(num_full_groups * group_size..).unwrap_or(&[])) {
                *d = s;
            }
            let v = if group_size == 5 {
                astc_encode_trit_group(temp_vals, n)
            } else {
                let [a, b, c, _, _] = temp_vals;
                u64::from(astc_encode_quint_group([a, b, c], n))
            };
            astc_acc128_insert(&mut l, &mut h, bit_pos, v);
        }
        let groups = u32::try_from(num_full_groups + usize::from(num_left != 0)).unwrap_or(u32::MAX);
        stat_bits = groups.wrapping_mul(group_bits);
    } else {
        // Bits only (n <= 8; n >= 1 for every bits-only range).
        stat_bits = u32::try_from(num_vals).unwrap_or(u32::MAX).wrapping_mul(n);
        let mut i = 0;
        // Values entirely within lo.
        while i < num_vals && bit_pos + n <= 64 {
            if let Some(&v) = src_vals.get(i) {
                l |= u64::from(v) << bit_pos;
            }
            bit_pos += n;
            i += 1;
        }
        // The rest (the first may straddle lo/hi; bits at 128 or beyond are discarded).
        while i < num_vals && bit_pos < 128 {
            if let Some(&v) = src_vals.get(i) {
                astc_acc128_insert(&mut l, &mut h, bit_pos, u64::from(v));
            }
            bit_pos += n;
            i += 1;
        }
    }
    if let Some(s) = stats {
        *s = s.wrapping_add(stat_bits);
    }
    *lo = l;
    *hi = h;
}

/// True on little-endian hosts (C++ probes the byte order at run time).
///
/// C++: `astc_helpers::astc_is_little_endian64` (`basisu_astc_helpers.h`)
const fn astc_is_little_endian64() -> bool {
    cfg!(target_endian = "little")
}

/// Endian-neutral little-endian 64-bit load (C++ uses `memcpy` on little-endian hosts, byte assembly otherwise;
/// both give this value).
///
/// C++: `astc_helpers::astc_read_le64` (`basisu_astc_helpers.h`)
fn astc_read_le64(bytes: [u8; 8]) -> u64 {
    // Both C++ branches (memcpy on little-endian hosts, byte assembly otherwise) give the little-endian value.
    let _ = astc_is_little_endian64();
    u64::from_le_bytes(bytes)
}

/// Endian-neutral little-endian 64-bit store.
///
/// C++: `astc_helpers::astc_write_le64` (`basisu_astc_helpers.h`)
fn astc_write_le64(bytes: &mut [u8; 8], v: u64) {
    *bytes = v.to_le_bytes();
}

/// ORs the 128-bit accumulator into 16 bytes (byte k = bits 8k..8k+7).
///
/// C++: `astc_helpers::astc_acc128_or_bytes` (`basisu_astc_helpers.h`)
fn astc_acc128_or_bytes(dst: &mut [u8; 16], lo: u64, hi: u64) {
    let (a, b) = dst.split_at_mut(8);
    if let (Ok(a), Ok(b)) = (<&mut [u8; 8]>::try_from(a), <&mut [u8; 8]>::try_from(b)) {
        let va = astc_read_le64(*a) | lo;
        astc_write_le64(a, va);
        let vb = astc_read_le64(*b) | hi;
        astc_write_le64(b, vb);
    }
}

/// Fast BISE packer with output identical to [`encode_bise`], implemented separately: each trit group,
/// quint group or bits-only value is formed as one integer and `OR`ed into a 128-bit accumulator. The C++ Debug build
/// re-runs `encode_bise` and asserts equal words; Rust ports that cross-check as unit tests.
///
/// # Errors
/// As [`encode_bise`] (the same contract; C++ only Debug-asserts it).
///
/// # Panics
/// Debug builds only: `debug_assert!` on every error of this function, which can only come from the calling programmer (mirrors C++ `BASISU_ASSERT_CALLER_ERROR`). Release builds return the error. Data-driven callers use the non-asserting `encode_bise_fast_quiet`.
///
/// C++: `astc_helpers::encode_bise_fast` (`basisu_astc_helpers.h`, declared at 252)
pub fn encode_bise_fast(
    dst: &mut [u8; 16],
    src_vals: &[u8],
    bit_pos: u32,
    range: i32,
    stats: Option<&mut u32>,
) -> Result<(), AstcError> {
    let r = encode_bise_fast_quiet(dst, src_vals, bit_pos, range, stats);
    assert_no_caller_error(&r, "encode_bise_fast", |_| true);
    r
}

/// Non-asserting variant of [`encode_bise_fast`] (identical results, never `debug_assert!`s on its inputs), for paths fed by
/// file / stream data and for the cross-checks.
///
/// # Errors
/// As [`encode_bise_fast`].
///
/// C++: `astc_helpers::encode_bise_fast` (`basisu_astc_helpers.h`, declared at 252)
pub(crate) fn encode_bise_fast_quiet(
    dst: &mut [u8; 16],
    src_vals: &[u8],
    bit_pos: u32,
    range: i32,
    stats: Option<&mut u32>,
) -> Result<(), AstcError> {
    let (n, group_size) = check_encode_contract(src_vals, bit_pos, range)?;
    let (mut lo, mut hi) = (0u64, 0u64);
    encode_bise_acc128(&mut lo, &mut hi, src_vals, bit_pos, n, group_size, stats);
    astc_acc128_or_bytes(dst, lo, hi);
    Ok(())
}

/// Little-endian 32-bit load (C++ assembles the bytes with `int` shifts; see the report on `pBytes[3] << 24U`).
///
/// C++: `astc_helpers::read_le_dword` (`basisu_astc_helpers.h`)
pub(crate) fn read_le_dword(bytes: [u8; 4]) -> u32 {
    u32::from_le_bytes(bytes)
}

/// Decodes one trit group of `vals.len()` (1..=5) values: for each value its `bits_per_val` low bits, then its trit
/// code bits (2, 2, 1, 2, 1); missing code bits of a partial group are 0.
///
/// C++: `astc_helpers::decode_trit_block` (`basisu_astc_helpers.h`)
fn decode_trit_block(vals: &mut [u8], bits: &Uint128, bit_ofs: &mut u32, bits_per_val: u32) {
    debug_assert!((1..=5).contains(&vals.len()));
    let mut m = [0u32; 5];
    let mut t = 0u32;
    let mut t_ofs = 0u32;
    for (mc, &tb) in m.iter_mut().zip(&DECODE_TRIT_BLOCK_T_BITS).take(vals.len()) {
        if bits_per_val != 0 {
            *mc = bits.next_bits(bit_ofs, bits_per_val);
        }
        t |= bits.next_bits(bit_ofs, tb) << t_ofs;
        t_ofs += tb;
    }
    // t < 256: at most 8 code bits were read.
    let p_trits = S_TRIT_DECODE.get(t as usize).copied().unwrap_or([0; 5]);
    for ((v, &p), &mc) in vals.iter_mut().zip(&p_trits).zip(&m) {
        // (trit << bits) | low bits <= 191 for every trit range; C++ casts to uint8_t.
        *v = ((u32::from(p) << bits_per_val) | mc).to_le_bytes()[0];
    }
}

/// Decodes one quint group of `vals.len()` (1..=3) values (code bits 3, 2, 2 after each value).
///
/// C++: `astc_helpers::decode_quint_block` (`basisu_astc_helpers.h`)
fn decode_quint_block(vals: &mut [u8], bits: &Uint128, bit_ofs: &mut u32, bits_per_val: u32) {
    debug_assert!((1..=3).contains(&vals.len()));
    let mut m = [0u32; 3];
    let mut t = 0u32;
    let mut t_ofs = 0u32;
    for (mc, &tb) in m.iter_mut().zip(&DECODE_QUINT_BLOCK_T_BITS).take(vals.len()) {
        if bits_per_val != 0 {
            *mc = bits.next_bits(bit_ofs, bits_per_val);
        }
        t |= bits.next_bits(bit_ofs, tb) << t_ofs;
        t_ofs += tb;
    }
    let p_quints = S_QUINT_DECODE.get(t as usize).copied().unwrap_or([0; 3]);
    for ((v, &p), &mc) in vals.iter_mut().zip(&p_quints).zip(&m) {
        *v = ((u32::from(p) << bits_per_val) | mc).to_le_bytes()[0];
    }
}

/// Decodes `vals.len()` ISE symbols of range `ise_range` from the 128-bit value `bits`, starting at bit `bit_ofs`.
/// Reads past bit 127 behave exactly like C++ release (`Uint128::get_bits64`: zero bits; offsets >= 2^31 read the
/// unshifted low bits; the offset wraps as a `u32`). An empty `vals` decodes nothing (C++: Debug assert, release
/// no-op).
///
/// # Errors
/// [`AstcError::InvalidIseRange`] for a range outside 0..=20 (C++: Debug assert, release UB).
///
/// # Panics
/// Debug builds only: `debug_assert!` on every error of this function, which can only come from the calling programmer (mirrors C++ `BASISU_ASSERT_CALLER_ERROR`). Release builds return the error. Data-driven callers use the non-asserting `decode_bise_u128_quiet`.
///
/// C++: `astc_helpers::decode_bise` (`uint128` overload, file `static`; `basisu_astc_helpers.h`). Rule R9 name.
pub fn decode_bise_u128(ise_range: u32, vals: &mut [u8], bits: &Uint128, bit_ofs: u32) -> Result<(), AstcError> {
    let r = decode_bise_u128_quiet(ise_range, vals, bits, bit_ofs);
    assert_no_caller_error(&r, "decode_bise_u128", |_| true);
    r
}

/// Non-asserting variant of [`decode_bise_u128`] (identical results, never `debug_assert!`s on its inputs), for paths fed by
/// file / stream data and for the cross-checks.
///
/// # Errors
/// As [`decode_bise_u128`].
///
/// C++: `astc_helpers::decode_bise` (`uint128` overload, file `static`; `basisu_astc_helpers.h`). Rule R9 name.
pub(crate) fn decode_bise_u128_quiet(
    ise_range: u32,
    vals: &mut [u8],
    bits: &Uint128,
    bit_ofs: u32,
) -> Result<(), AstcError> {
    let (bits_per_val, trits, quints) = range_row(ise_range).ok_or(AstcError::InvalidIseRange)?;
    let mut bit_ofs = bit_ofs;
    if trits {
        // Trits + bits: 5 values per group, 8 code bits per group (the C++ comment says 7).
        for chunk in vals.chunks_mut(5) {
            decode_trit_block(chunk, bits, &mut bit_ofs, bits_per_val);
        }
    } else if quints {
        // Quints + bits: 3 values per group, 7 code bits per group (the C++ comment says 8).
        for chunk in vals.chunks_mut(3) {
            decode_quint_block(chunk, bits, &mut bit_ofs, bits_per_val);
        }
    } else {
        debug_assert!(bits_per_val != 0);
        for v in vals.iter_mut() {
            // bits_per_val <= 8.
            *v = bits.next_bits(&mut bit_ofs, bits_per_val).to_le_bytes()[0];
        }
    }
    Ok(())
}

/// Decodes `vals.len()` ISE symbols of range `ise_range` from a 16-byte block (read as four little-endian words),
/// starting at bit `bit_ofs`. Same semantics as [`decode_bise_u128`].
///
/// # Errors
/// [`AstcError::InvalidIseRange`] for a range outside 0..=20.
///
/// # Panics
/// Debug builds only: `debug_assert!` on every error of this function, which can only come from the calling programmer (mirrors C++ `BASISU_ASSERT_CALLER_ERROR`). Release builds return the error. Data-driven callers use the non-asserting `decode_bise_quiet`.
///
/// C++: `astc_helpers::decode_bise` (byte overload; `basisu_astc_helpers.h`, declared at 563)
pub fn decode_bise(ise_range: u32, vals: &mut [u8], bits128: &[u8; 16], bit_ofs: u32) -> Result<(), AstcError> {
    let r = decode_bise_quiet(ise_range, vals, bits128, bit_ofs);
    assert_no_caller_error(&r, "decode_bise", |_| true);
    r
}

/// Non-asserting variant of [`decode_bise`] (identical results, never `debug_assert!`s on its inputs), for paths fed by
/// file / stream data and for the cross-checks.
///
/// # Errors
/// As [`decode_bise`].
///
/// C++: `astc_helpers::decode_bise` (byte overload; `basisu_astc_helpers.h`, declared at 563)
pub(crate) fn decode_bise_quiet(
    ise_range: u32,
    vals: &mut [u8],
    bits128: &[u8; 16],
    bit_ofs: u32,
) -> Result<(), AstcError> {
    let w = |i: usize| -> u64 {
        bits128
            .get(i * 4..i * 4 + 4)
            .and_then(|s| <&[u8; 4]>::try_from(s).ok())
            .map_or(0, |b| u64::from(read_le_dword(*b)))
    };
    let bits = Uint128::new(w(0) | (w(1) << 32), w(2) | (w(3) << 32));
    decode_bise_u128_quiet(ise_range, vals, &bits, bit_ofs)
}

#[cfg(test)]
#[allow(clippy::cast_possible_truncation)]
mod tests {
    use super::*;
    use crate::astc_helpers::{TOTAL_ISE_RANGES, get_ise_sequence_bits, test_util::Rng};

    fn levels(r: u32) -> u32 {
        get_ise_levels(r).unwrap()
    }

    /// Exactly 13 of the 256 trit codes and 3 of the 128 quint codes are non-canonical
    /// (their decoded digits re-encode to a different code), and every canonical code re-encodes to itself.
    #[test]
    fn non_canonical_bise_code_counts() {
        let trit_noncanon = (0..256usize)
            .filter(|&c| {
                let d = S_TRIT_DECODE[c];
                let idx: usize = d.iter().zip([1usize, 3, 9, 27, 81]).map(|(&v, m)| usize::from(v) * m).sum();
                usize::from(G_ASTC_TRIT_ENCODE[idx]) != c
            })
            .count();
        let quint_noncanon = (0..128usize)
            .filter(|&c| {
                let d = S_QUINT_DECODE[c];
                let idx: usize = d.iter().zip([1usize, 5, 25]).map(|(&v, m)| usize::from(v) * m).sum();
                usize::from(G_ASTC_QUINT_ENCODE[idx]) != c
            })
            .count();
        assert_eq!((trit_noncanon, quint_noncanon), (256 - 243, 128 - 125));
        assert_eq!((trit_noncanon, quint_noncanon), (13, 3));
    }

    fn group_size(r: u32) -> usize {
        let (_, t, q) = range_row(r).unwrap();
        if t {
            5
        } else if q {
            3
        } else {
            1
        }
    }

    /// Both encoders agree (C++ Debug cross-check, SPEC A.17 Q24) and the decoder inverts them, for every range,
    /// value count 0..=64, random values and start positions, including bits that land in 128..160.
    #[test]
    fn encoders_agree_and_round_trip() {
        let mut rng = Rng::new(1);
        for r in 0..TOTAL_ISE_RANGES {
            let ri = i32::try_from(r).unwrap();
            for count in 0..=64usize {
                let seq = u32::try_from(get_ise_sequence_bits(i32::try_from(count).unwrap(), ri).unwrap()).unwrap();
                let gs = group_size(r);
                let (n, _, _) = range_row(r).unwrap();
                let written = u32::try_from(count.div_ceil(gs)).unwrap()
                    * match gs {
                        5 => 5 * n + 8,
                        3 => 3 * n + 7,
                        _ => n,
                    };
                assert!(written >= seq);
                if written > 160 {
                    continue;
                }
                for _ in 0..8 {
                    let vals: Vec<u8> = (0..count).map(|_| u8::try_from(rng.below(levels(r))).unwrap()).collect();
                    let pos = rng.below(161 - written);
                    let init: [u8; 16] = core::array::from_fn(|_| u8::try_from(rng.below(256)).unwrap());
                    let (mut a, mut b) = (init, init);
                    let (mut sa, mut sb) = (5u32, 5u32);
                    encode_bise_quiet(&mut a, &vals, pos, ri, Some(&mut sa)).unwrap();
                    encode_bise_fast_quiet(&mut b, &vals, pos, ri, Some(&mut sb)).unwrap();
                    assert_eq!((a, sa), (b, sb), "range {r} count {count} pos {pos}");
                    assert_eq!(sa, 5 + written);
                    let mut z = [0u8; 16];
                    encode_bise_quiet(&mut z, &vals, pos, ri, None).unwrap();
                    if count > 0 && pos + seq <= 128 {
                        let mut out = vec![0u8; count];
                        decode_bise_quiet(r, &mut out, &z, pos).unwrap();
                        assert_eq!(out, vals, "range {r} count {count} pos {pos}");
                    }
                    // Bits outside [pos, pos + written) are untouched (and the ORed-in bits are a superset).
                    for k in 0..128u32 {
                        if k < pos || k >= pos + written {
                            assert_eq!((z[(k >> 3) as usize] >> (k & 7)) & 1, 0, "range {r} bit {k}");
                        }
                    }
                    for (x, (&i, &zz)) in a.iter().zip(init.iter().zip(&z)) {
                        assert_eq!(*x, i | zz);
                    }
                }
            }
        }
    }

    /// Every trit / quint code decodes to its table tuple (non-canonical codes included) and every canonical tuple
    /// encodes to its table code.
    #[test]
    fn every_group_code() {
        for r in 0..TOTAL_ISE_RANGES {
            let (n, t, q) = range_row(r).unwrap();
            if !t && !q {
                continue;
            }
            let (gs, ncodes, tb): (usize, u32, &[u32]) =
                if t { (5, 256, &DECODE_TRIT_BLOCK_T_BITS) } else { (3, 128, &DECODE_QUINT_BLOCK_T_BITS) };
            for code in 0..ncodes {
                // Lay out m_i = i (masked) and the code bits by hand.
                let mut bits = 0u128;
                let mut pos = 3u32;
                let mut cofs = 0;
                for (i, &b) in tb.iter().enumerate().take(gs) {
                    let m = u128::try_from(i).unwrap() & ((1u128 << n) - 1);
                    bits |= m << pos;
                    pos += n;
                    bits |= u128::from((code >> cofs) & ((1 << b) - 1)) << pos;
                    pos += b;
                    cofs += b;
                }
                let mut out = vec![0u8; gs];
                decode_bise_u128_quiet(r, &mut out, &Uint128::from_u128(bits), 3).unwrap();
                let tuple: Vec<u8> =
                    if t { S_TRIT_DECODE[code as usize].to_vec() } else { S_QUINT_DECODE[code as usize].to_vec() };
                for (i, (&o, &tv)) in out.iter().zip(&tuple).enumerate() {
                    let m = u8::try_from(i).unwrap() & u8::try_from((1u32 << n) - 1).unwrap();
                    assert_eq!(o, (tv << n) | m, "range {r} code {code} value {i}");
                }
            }
        }
    }

    #[test]
    fn contract_errors() {
        let mut d = [0u8; 16];
        for r in [-1, 21, 1000, i32::MIN] {
            assert_eq!(encode_bise_quiet(&mut d, &[0], 0, r, None), Err(AstcError::InvalidIseRange));
            assert_eq!(encode_bise_fast_quiet(&mut d, &[0], 0, r, None), Err(AstcError::InvalidIseRange));
        }
        for r in 0..TOTAL_ISE_RANGES {
            let ri = i32::try_from(r).unwrap();
            let l = levels(r);
            if l <= 255 {
                let bad = [0, u8::try_from(l).unwrap()];
                let mut s = 7;
                assert_eq!(encode_bise_quiet(&mut d, &bad, 0, ri, Some(&mut s)), Err(AstcError::ValueOutOfRange));
                assert_eq!(encode_bise_fast_quiet(&mut d, &bad, 0, ri, Some(&mut s)), Err(AstcError::ValueOutOfRange));
                assert_eq!(s, 7);
            }
            assert_eq!(encode_bise_quiet(&mut d, &[0], 161, ri, None), Err(AstcError::BufferTooSmall));
            assert_eq!(encode_bise_fast_quiet(&mut d, &[0], u32::MAX, ri, None), Err(AstcError::BufferTooSmall));
            // No values: nothing written, any position.
            assert_eq!(encode_bise_quiet(&mut d, &[], u32::MAX, ri, None), Ok(()));
            assert_eq!(encode_bise_fast_quiet(&mut d, &[], u32::MAX, ri, None), Ok(()));
        }
        assert_eq!(d, [0; 16]);
        let mut v = [0u8; 4];
        assert_eq!(decode_bise_quiet(21, &mut v, &[0xFF; 16], 0), Err(AstcError::InvalidIseRange));
        assert_eq!(decode_bise_quiet(20, &mut [], &[0xFF; 16], 0), Ok(()));
    }

    /// Reads past bit 127: zero-fill; offsets >= 2^31 read unshifted bits; offsets wrap (C++ release semantics).
    #[test]
    fn decode_overrun_semantics() {
        let block: [u8; 16] = core::array::from_fn(|i| u8::try_from((i * 17 + 3) & 0xFF).unwrap());
        let mut v = [0u8; 2];
        decode_bise_quiet(20, &mut v, &block, 120).unwrap();
        assert_eq!(v, [block[15], 0]);
        decode_bise_quiet(20, &mut v, &block, 0x8000_0000).unwrap();
        assert_eq!(v, [block[0], block[0]]);
        decode_bise_quiet(20, &mut v, &block, u32::MAX - 7).unwrap();
        assert_eq!(v, [block[0], block[0]]);
        decode_bise_quiet(20, &mut v, &block, 1000).unwrap();
        assert_eq!(v, [0, 0]);
    }

    #[test]
    fn rev_dword_is_reverse_bits() {
        let mut rng = Rng::new(9);
        for _ in 0..10_000 {
            let x = rng.next_u32();
            assert_eq!(rev_dword(x), x.reverse_bits());
        }
    }
}
