// bc7u/mod.rs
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

//! The BC7 decoder: C++ namespace `bc7u` of `transcoder/basisu_transcoder.cpp` (TC).
//!
//! * This file: the direct physical block -> pixels decoder (`basisu_transcoder.cpp`).
//! * [`log_blk`]: the logical block layer (`log_bc7_block`, `basisu_transcoder_internal.h` and `basisu_transcoder.cpp`).
//!
//! Every function accepts any 16 input bytes without panicking and gives exactly the C++ result for every input
//! (physical blocks are untrusted data). All bit offsets derived from a block stay in range because every BC7 mode's
//! fields sum to exactly 128 bits.
//!
//! PORTING NOTE (overloads): the C++ overloads `bc7_dequant(val, pbit, bits)` / `bc7_dequant(val, bits)` are
//! [`bc7_dequant_pbit`] / [`bc7_dequant`]. The three C++ `unpack_bc7` overloads are [`unpack_bc7`] (physical ->
//! pixels), [`log_blk::unpack_bc7_log`] (physical -> logical) and [`log_blk::unpack_bc7_log_to_pixels`] (logical ->
//! pixels).

// The C++ is all `uint32_t` / `(uint8_t)` casts on values proven in range (BC7 fields of <= 8 bits); the loops mirror
// the C++ index loops (several arrays indexed by the same counter) so the C++ stays greppable.
#![allow(
    clippy::cast_possible_truncation,
    clippy::cast_lossless,
    clippy::cast_possible_wrap,
    clippy::needless_range_loop
)]

pub mod log_blk;

pub use log_blk::*;

use crate::tables::{
    Bc7Block, ColorRgba, G_BC7_PARTITION2, G_BC7_PARTITION3, G_BC7_TABLE_ANCHOR_INDEX_SECOND_SUBSET,
    G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_1, G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_2, G_BC7_WEIGHTS2, G_BC7_WEIGHTS3,
    G_BC7_WEIGHTS4,
};

/// `v << s` with the C++ result for every in-domain shift; 0 instead of C++ UB for `s >= 32`.
#[inline]
pub(crate) fn shl32(v: u32, s: u32) -> u32 {
    v.checked_shl(s).unwrap_or(0)
}

/// `v >> s` with the C++ result for every in-domain shift; 0 instead of C++ UB for `s >= 32`.
#[inline]
pub(crate) fn shr32(v: u32, s: u32) -> u32 {
    v.checked_shr(s).unwrap_or(0)
}

/// C++ `bc7u::bc7_dequant(val, pbit, val_bits)` (`basisu_transcoder.cpp`): `val_bits`-bit endpoint + p-bit -> 8 bits.
///
/// PORTING NOTE: outside the asserted domain (`val_bits` 4-8) the C++ shift `val <<= (8 - total_bits)` can be UB;
/// the shifts here are checked (no panic) and only reached by invalid caller-made logical blocks.
#[inline]
#[must_use]
pub fn bc7_dequant_pbit(val: u32, pbit: u32, val_bits: u32) -> u32 {
    debug_assert!(val < shl32(1, val_bits));
    debug_assert!(pbit < 2);
    debug_assert!((4..=8).contains(&val_bits));
    let total_bits = val_bits.wrapping_add(1);
    let mut val = (val << 1) | pbit;
    val = shl32(val, 8u32.wrapping_sub(total_bits));
    val |= shr32(val, total_bits);
    val
}

/// C++ `bc7u::bc7_dequant(val, val_bits)` (`basisu_transcoder.cpp`): `val_bits`-bit endpoint -> 8 bits (MSB replication).
#[inline]
#[must_use]
pub fn bc7_dequant(val: u32, val_bits: u32) -> u32 {
    debug_assert!(val < shl32(1, val_bits));
    debug_assert!((4..=8).contains(&val_bits));
    let mut val = shl32(val, 8u32.wrapping_sub(val_bits));
    val |= shr32(val, val_bits);
    val
}

/// The shared body of `bc7_interp2/3/4`: `(l * (64 - w) + h * w + 32) >> 6` with `w = table[idx]`.
///
/// PORTING NOTE: an index past the table is C++ UB (an out-of-bounds read, asserted); here it reads weight 0. Only
/// reachable from invalid caller-made logical blocks.
#[inline]
fn interp_tab(tab: &[u32], l: u32, h: u32, w: u32) -> u32 {
    debug_assert!((w as usize) < tab.len());
    let wt = tab.get(w as usize).copied().unwrap_or(0);
    (l.wrapping_mul(64 - wt).wrapping_add(h.wrapping_mul(wt)).wrapping_add(32)) >> 6
}

/// C++ `bc7u::bc7_interp2` (`basisu_transcoder.cpp`).
#[inline]
#[must_use]
pub fn bc7_interp2(l: u32, h: u32, w: u32) -> u32 {
    interp_tab(&G_BC7_WEIGHTS2, l, h, w)
}

/// C++ `bc7u::bc7_interp3` (`basisu_transcoder.cpp`).
#[inline]
#[must_use]
pub fn bc7_interp3(l: u32, h: u32, w: u32) -> u32 {
    interp_tab(&G_BC7_WEIGHTS3, l, h, w)
}

/// C++ `bc7u::bc7_interp4` (`basisu_transcoder.cpp`).
#[inline]
#[must_use]
pub fn bc7_interp4(l: u32, h: u32, w: u32) -> u32 {
    interp_tab(&G_BC7_WEIGHTS4, l, h, w)
}

/// C++ `bc7u::bc7_interp` (`basisu_transcoder.cpp`): interpolate with a 2, 3 or 4-bit weight; any other bit count gives 0.
#[inline]
#[must_use]
pub fn bc7_interp(l: u32, h: u32, w: u32, bits: u32) -> u32 {
    debug_assert!(l <= 255 && h <= 255);
    match bits {
        2 => bc7_interp2(l, h, w),
        3 => bc7_interp3(l, h, w),
        4 => bc7_interp4(l, h, w),
        _ => 0,
    }
}

/// C++ `bc7u::read_bits32` (`basisu_transcoder.cpp`): reads `codesize` (<= 32) bits LSB-first at `bit_offset`, advancing it.
///
/// PORTING NOTE: a byte past the 16-byte block reads as 0 (C++: out-of-bounds read). Unreachable: every mode's
/// fields total exactly 128 bits.
#[inline]
pub fn read_bits32(buf: &Bc7Block, bit_offset: &mut u32, codesize: u32) -> u32 {
    debug_assert!(codesize <= 32);
    let mut bits = 0u32;
    let mut total_bits = 0u32;
    while total_bits < codesize {
        let byte_bit_offset = *bit_offset & 7;
        let bits_to_read = (codesize - total_bits).min(8 - byte_bit_offset);
        let mut byte_bits = u32::from(buf.get((*bit_offset >> 3) as usize).copied().unwrap_or(0)) >> byte_bit_offset;
        byte_bits &= (1u32 << bits_to_read) - 1;
        bits |= shl32(byte_bits, total_bits);
        total_bits += bits_to_read;
        *bit_offset += bits_to_read;
    }
    bits
}

/// C++ `bc7u::unpack_bc7_mode0_2` (`basisu_transcoder.cpp`): modes 0 and 2 (3 subsets). Returns false (pixels untouched) if the
/// mode bits don't match `mode`.
///
/// Uninitialised C++ values (none reach the output):
/// * `endpoints[e][3]` is never read from the bitstream, and the dequant loop replaces it with 255 without reading
///   it (`(c == 3) ? 255 : ...`; the ternary only evaluates the taken branch). Here it starts at 0.
/// * `pbits[]` is never written in mode 2 (`PBITS == 0`) and only read under `PBITS ? ... : ...`.
/// * `block_colors[s][i]` is only written for `i < WEIGHT_VALS`; every weight read has at most `WEIGHT_BITS` bits.
pub fn unpack_bc7_mode0_2(mode: u32, block: &Bc7Block, pixels: &mut [ColorRgba; 16]) -> bool {
    const ENDPOINTS: usize = 6;
    const COMPS: usize = 3;

    if mode != 0 && mode != 2 {
        // C++: a caller error (only called by unpack_bc7() with mode 0 or 2).
        debug_assert!(false, "unpack_bc7_mode0_2: bad mode {mode}");
        return false;
    }

    let weight_bits: u32 = if mode == 0 { 3 } else { 2 };
    let endpoint_bits: u32 = if mode == 0 { 4 } else { 5 };
    let pbits_count: usize = if mode == 0 { 6 } else { 0 };
    let weight_vals: u32 = 1 << weight_bits;

    let mut bit_offset = 0u32;

    if read_bits32(block, &mut bit_offset, mode + 1) != (1u32 << mode) {
        return false;
    }

    // < 16 (mode 0) or < 64 (mode 2): in range of the 64-entry tables.
    let part = read_bits32(block, &mut bit_offset, if mode == 0 { 4 } else { 6 }) as usize;

    let mut endpoints: [ColorRgba; ENDPOINTS] = [[0; 4]; ENDPOINTS];
    for c in 0..COMPS {
        for e in 0..ENDPOINTS {
            endpoints[e][c] = read_bits32(block, &mut bit_offset, endpoint_bits) as u8;
        }
    }

    let mut pbits = [0u32; 6];
    for p in 0..pbits_count {
        pbits[p] = read_bits32(block, &mut bit_offset, 1);
    }

    let anchor1 = u32::from(G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_1[part]);
    let anchor2 = u32::from(G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_2[part]);
    let mut weights = [0u32; 16];
    for i in 0..16u32 {
        let nbits = if i == 0 || i == anchor1 || i == anchor2 { weight_bits - 1 } else { weight_bits };
        weights[i as usize] = read_bits32(block, &mut bit_offset, nbits);
    }

    debug_assert_eq!(bit_offset, 128);

    for e in 0..ENDPOINTS {
        for c in 0..4 {
            endpoints[e][c] = if c == 3 {
                255
            } else if pbits_count != 0 {
                bc7_dequant_pbit(u32::from(endpoints[e][c]), pbits[e], endpoint_bits) as u8
            } else {
                bc7_dequant(u32::from(endpoints[e][c]), endpoint_bits) as u8
            };
        }
    }

    let mut block_colors: [[ColorRgba; 8]; 3] = [[[0; 4]; 8]; 3];
    for s in 0..3 {
        for i in 0..weight_vals {
            for c in 0..3 {
                block_colors[s][i as usize][c] =
                    bc7_interp(u32::from(endpoints[s * 2][c]), u32::from(endpoints[s * 2 + 1][c]), i, weight_bits)
                        as u8;
            }
            block_colors[s][i as usize][3] = 255;
        }
    }

    for i in 0..16 {
        pixels[i] = block_colors[G_BC7_PARTITION3[part * 16 + i] as usize][weights[i] as usize];
    }

    true
}

/// C++ `bc7u::unpack_bc7_mode1_3_7` (`basisu_transcoder.cpp`): modes 1, 3 and 7 (2 subsets). Returns false (pixels untouched) if
/// the mode bits don't match `mode`.
///
/// Uninitialised C++ values (none reach the output): in modes 1 and 3 (`COMPS == 3`) `endpoints[e][3]` is never read
/// from the bitstream and the dequant loop replaces it with 255 without reading it (`c == 3` is the 255 branch; in
/// mode 7 the test is `c == 4`, never true, and all 4 components were read). `block_colors[s][i][3]` is set to 255
/// (`COMPS == 3`) or self-assigned after the `c < COMPS` loop wrote it (mode 7).
pub fn unpack_bc7_mode1_3_7(mode: u32, block: &Bc7Block, pixels: &mut [ColorRgba; 16]) -> bool {
    const ENDPOINTS: usize = 4;

    if mode != 1 && mode != 3 && mode != 7 {
        debug_assert!(false, "unpack_bc7_mode1_3_7: bad mode {mode}");
        return false;
    }

    let comps: usize = if mode == 7 { 4 } else { 3 };
    let weight_bits: u32 = if mode == 1 { 3 } else { 2 };
    let endpoint_bits: u32 = if mode == 7 {
        5
    } else if mode == 1 {
        6
    } else {
        7
    };
    let pbits_count: usize = if mode == 1 { 2 } else { 4 };
    let shared_pbits = mode == 1;
    let weight_vals: u32 = 1 << weight_bits;

    let mut bit_offset = 0u32;

    if read_bits32(block, &mut bit_offset, mode + 1) != (1u32 << mode) {
        return false;
    }

    let part = read_bits32(block, &mut bit_offset, 6) as usize; // < 64

    let mut endpoints: [ColorRgba; ENDPOINTS] = [[0; 4]; ENDPOINTS];
    for c in 0..comps {
        for e in 0..ENDPOINTS {
            endpoints[e][c] = read_bits32(block, &mut bit_offset, endpoint_bits) as u8;
        }
    }

    let mut pbits = [0u32; 4];
    for p in 0..pbits_count {
        pbits[p] = read_bits32(block, &mut bit_offset, 1);
    }

    let anchor = u32::from(G_BC7_TABLE_ANCHOR_INDEX_SECOND_SUBSET[part]);
    let mut weights = [0u32; 16];
    for i in 0..16u32 {
        let nbits = if i == 0 || i == anchor { weight_bits - 1 } else { weight_bits };
        weights[i as usize] = read_bits32(block, &mut bit_offset, nbits);
    }

    debug_assert_eq!(bit_offset, 128);

    let alpha_c = if mode == 7 { 4 } else { 3 };
    for e in 0..ENDPOINTS {
        for c in 0..4 {
            endpoints[e][c] = if c == alpha_c {
                255
            } else {
                bc7_dequant_pbit(
                    u32::from(endpoints[e][c]),
                    pbits[if shared_pbits { e >> 1 } else { e }],
                    endpoint_bits,
                ) as u8
            };
        }
    }

    let mut block_colors: [[ColorRgba; 8]; 2] = [[[0; 4]; 8]; 2];
    for s in 0..2 {
        for i in 0..weight_vals {
            for c in 0..comps {
                block_colors[s][i as usize][c] =
                    bc7_interp(u32::from(endpoints[s * 2][c]), u32::from(endpoints[s * 2 + 1][c]), i, weight_bits)
                        as u8;
            }
            if comps == 3 {
                block_colors[s][i as usize][3] = 255;
            }
        }
    }

    for i in 0..16 {
        pixels[i] = block_colors[G_BC7_PARTITION2[part * 16 + i] as usize][weights[i] as usize];
    }

    true
}

/// C++ `bc7u::unpack_bc7_mode4_5` (`basisu_transcoder.cpp`): modes 4 and 5 (dual plane, component rotation). Returns false (pixels
/// untouched) if the mode bits don't match `mode`.
///
/// Uninitialised C++ values (none reach the output): `block_colors[i]` has RGB written for
/// `i < (1 << weight_bits[0])` and alpha for `i < (1 << weight_bits[1])`. The pixel copy
/// `pPixels[i] = block_colors[weights[i]]` may copy a never-written alpha (when `weights[i] >= 1 << weight_bits[1]`),
/// but the next statement overwrites `.a` from `block_colors[a_weights[i]]`, which was written. The RGB read is
/// always written: `weights[]` has `weight_bits[0]` bits and `a_weights[]` has `weight_bits[1]` bits for both index
/// modes. All 8 endpoint components are read from the bitstream.
pub fn unpack_bc7_mode4_5(mode: u32, block: &Bc7Block, pixels: &mut [ColorRgba; 16]) -> bool {
    const ENDPOINTS: usize = 2;
    const COMPS: usize = 4;
    const WEIGHT_BITS: u32 = 2;

    if mode != 4 && mode != 5 {
        debug_assert!(false, "unpack_bc7_mode4_5: bad mode {mode}");
        return false;
    }

    let a_weight_bits: u32 = if mode == 4 { 3 } else { 2 };
    let endpoint_bits: u32 = if mode == 4 { 5 } else { 7 };
    let a_endpoint_bits: u32 = if mode == 4 { 6 } else { 8 };

    let mut bit_offset = 0u32;

    if read_bits32(block, &mut bit_offset, mode + 1) != (1u32 << mode) {
        return false;
    }

    let comp_rot = read_bits32(block, &mut bit_offset, 2) as usize; // 0-3
    let index_mode = if mode == 4 { read_bits32(block, &mut bit_offset, 1) as usize } else { 0 }; // 0-1

    let mut endpoints: [ColorRgba; ENDPOINTS] = [[0; 4]; ENDPOINTS];
    for c in 0..COMPS {
        for e in 0..ENDPOINTS {
            endpoints[e][c] =
                read_bits32(block, &mut bit_offset, if c == 3 { a_endpoint_bits } else { endpoint_bits }) as u8;
        }
    }

    let weight_bits: [u32; 2] = [
        if index_mode != 0 { a_weight_bits } else { WEIGHT_BITS },
        if index_mode != 0 { WEIGHT_BITS } else { a_weight_bits },
    ];

    let mut weights = [0u32; 16];
    let mut a_weights = [0u32; 16];

    for i in 0..16 {
        let v = read_bits32(block, &mut bit_offset, weight_bits[index_mode] - u32::from(i == 0));
        if index_mode != 0 {
            a_weights[i] = v;
        } else {
            weights[i] = v;
        }
    }

    for i in 0..16 {
        let v = read_bits32(block, &mut bit_offset, weight_bits[1 - index_mode] - u32::from(i == 0));
        if index_mode != 0 {
            weights[i] = v;
        } else {
            a_weights[i] = v;
        }
    }

    debug_assert_eq!(bit_offset, 128);

    for e in 0..ENDPOINTS {
        for c in 0..4 {
            endpoints[e][c] =
                bc7_dequant(u32::from(endpoints[e][c]), if c == 3 { a_endpoint_bits } else { endpoint_bits }) as u8;
        }
    }

    let mut block_colors: [ColorRgba; 8] = [[0; 4]; 8];
    for i in 0..(1u32 << weight_bits[0]) {
        for c in 0..3 {
            block_colors[i as usize][c] =
                bc7_interp(u32::from(endpoints[0][c]), u32::from(endpoints[1][c]), i, weight_bits[0]) as u8;
        }
    }

    for i in 0..(1u32 << weight_bits[1]) {
        block_colors[i as usize][3] =
            bc7_interp(u32::from(endpoints[0][3]), u32::from(endpoints[1][3]), i, weight_bits[1]) as u8;
    }

    for i in 0..16 {
        let mut px = block_colors[weights[i] as usize];
        px[3] = block_colors[a_weights[i] as usize][3];
        if comp_rot >= 1 {
            px.swap(3, comp_rot - 1);
        }
        pixels[i] = px;
    }

    true
}

// Mode 6 field layout: bit offset and width of each field of the 128-bit little-endian block (bit 0 = LSB of byte 0).
// C++ `struct bc7_mode_6` (basisu_transcoder.cpp) declares these as uint64_t bitfields in two 64-bit units (`m_lo`, and `m_hi`
// inside a union); MSVC / gcc / clang allocate bitfields LSB-first on little-endian targets, giving exactly these
// offsets (m_lo: 9 x 7 + 1 = 64 bits; m_hi: 1 + 3 + 15 x 4 = 64 bits). This also matches the BC7 spec's mode 6 layout
// (mode 7 bits, R0 R1 G0 G1 B0 B1 A0 A1 7 bits each, P0, P1, then 16 indices of 4 bits with the anchor's MSB
// implicit). PORTING NOTE (owner): no union, no bitfield emulation: explicit shifts / masks on one u128.
/// Mode 6: the 7-bit mode field (bits 0-6); must equal `1 << 6`.
pub const M6_MODE_OFS: u32 = 0;
/// Mode 6: R0 (bits 7-13).
pub const M6_R0_OFS: u32 = 7;
/// Mode 6: R1 (bits 14-20).
pub const M6_R1_OFS: u32 = 14;
/// Mode 6: G0 (bits 21-27).
pub const M6_G0_OFS: u32 = 21;
/// Mode 6: G1 (bits 28-34).
pub const M6_G1_OFS: u32 = 28;
/// Mode 6: B0 (bits 35-41).
pub const M6_B0_OFS: u32 = 35;
/// Mode 6: B1 (bits 42-48).
pub const M6_B1_OFS: u32 = 42;
/// Mode 6: A0 (bits 49-55).
pub const M6_A0_OFS: u32 = 49;
/// Mode 6: A1 (bits 56-62).
pub const M6_A1_OFS: u32 = 56;
/// Mode 6: P0, the low endpoint's p-bit (bit 63, the top bit of C++ `m_lo`).
pub const M6_P0_OFS: u32 = 63;
/// Mode 6: P1, the high endpoint's p-bit (bit 64, the bottom bit of C++ `m_hi`).
pub const M6_P1_OFS: u32 = 64;
/// Mode 6: the endpoint fields' width (C++ `m_r0 : 7` etc.).
pub const M6_ENDPOINT_BITS: u32 = 7;
/// Mode 6: the weight index field of texel `i` (raster order, `i = x + 4 * y`). C++ fields in declaration order
/// `m_s00` (3 bits, the anchor), `m_s10`, `m_s20`, `m_s30`, `m_s01`, ..., `m_s33` (4 bits each), where `m_sXY` is
/// texel (x, y) and `pPixels[i]` takes the i-th field: texel 0 at bit 65, texel i >= 1 at bit `64 + 4 * i`.
pub const M6_INDEX_OFS: [u32; 16] = [65, 68, 72, 76, 80, 84, 88, 92, 96, 100, 104, 108, 112, 116, 120, 124];
/// Mode 6: the width of the weight index field of texel `i` (3 for the anchor texel 0, else 4).
pub const M6_INDEX_BITS: [u32; 16] = [3, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4];

/// Extracts the `bits`-wide field at bit `ofs` (`ofs + bits <= 128`, `bits <= 32`) of the 128-bit block value
/// (`u128::from_le_bytes(block)`): the mode 6 field reader (also used by `xuastc_dec::bc7f_astc`, C++
/// `bc7f::fast_pack_astc`'s `bc7u::bc7_mode_6` reads).
#[inline]
#[must_use]
pub const fn m6_field(v: u128, ofs: u32, bits: u32) -> u32 {
    ((v >> ofs) & ((1u128 << bits) - 1)) as u32
}

/// C++ `bc7u::unpack_bc7_mode6` (`basisu_transcoder.cpp`): mode 6 (1 subset, RGBA 7.1 endpoints, 4-bit weights). Returns false
/// (pixels untouched) unless the 7-bit mode field equals `1 << 6` (C++ `block.m_lo.m_mode != (1 << 6)`).
pub fn unpack_bc7_mode6(block: &Bc7Block, pixels: &mut [ColorRgba; 16]) -> bool {
    let v = u128::from_le_bytes(*block);

    if m6_field(v, M6_MODE_OFS, 7) != (1 << 6) {
        return false;
    }

    let p0 = m6_field(v, M6_P0_OFS, 1);
    let p1 = m6_field(v, M6_P1_OFS, 1);
    let e = |ofs: u32, p: u32| (m6_field(v, ofs, M6_ENDPOINT_BITS) << 1) | p;
    let r0 = e(M6_R0_OFS, p0);
    let g0 = e(M6_G0_OFS, p0);
    let b0 = e(M6_B0_OFS, p0);
    let a0 = e(M6_A0_OFS, p0);
    let r1 = e(M6_R1_OFS, p1);
    let g1 = e(M6_G1_OFS, p1);
    let b1 = e(M6_B1_OFS, p1);
    let a1 = e(M6_A1_OFS, p1);

    let mut vals: [ColorRgba; 16] = [[0; 4]; 16];
    for i in 0..16 {
        let w = G_BC7_WEIGHTS4[i];
        let iw = 64 - w;
        // C++ set_noclamp_rgba(): (uint8_t) casts; every value is <= 255 here.
        vals[i] = [
            ((r0 * iw + r1 * w + 32) >> 6) as u8,
            ((g0 * iw + g1 * w + 32) >> 6) as u8,
            ((b0 * iw + b1 * w + 32) >> 6) as u8,
            ((a0 * iw + a1 * w + 32) >> 6) as u8,
        ];
    }

    for i in 0..16 {
        pixels[i] = vals[m6_field(v, M6_INDEX_OFS[i], M6_INDEX_BITS[i]) as usize]; // < 16
    }

    true
}

/// C++ `bc7u::determine_bc7_mode` (`basisu_transcoder.cpp`): the BC7 mode (index of the lowest set bit of byte 0), or -1 if byte 0
/// is 0 (an invalid block).
#[must_use]
pub fn determine_bc7_mode(block: &Bc7Block) -> i32 {
    let b = block[0];
    if b == 0 {
        return -1;
    }
    b.trailing_zeros() as i32
}

/// C++ `bc7u::determine_bc7_mode_4_index_mode` (`basisu_transcoder.cpp`): mode 4's index selector bit, or -1 if not mode 4.
#[must_use]
pub fn determine_bc7_mode_4_index_mode(block: &Bc7Block) -> i32 {
    let first_byte = u32::from(block[0]);
    if (first_byte & 31) != 0b10000 {
        return -1;
    }
    (first_byte >> 7) as i32
}

/// C++ `bc7u::determine_bc7_mode_4_or_5_rotation` (`basisu_transcoder.cpp`): mode 4/5's component rotation, or -1 if neither.
#[must_use]
pub fn determine_bc7_mode_4_or_5_rotation(block: &Bc7Block) -> i32 {
    let first_byte = u32::from(block[0]);
    if (first_byte & 31) == 0b10000 {
        return ((first_byte >> 5) & 3) as i32;
    }
    if (first_byte & 63) == 0b10_0000 {
        return (first_byte >> 6) as i32;
    }
    -1
}

/// C++ `bc7u::unpack_bc7(const void* pBlock, color_rgba* pPixels)` (`basisu_transcoder.cpp`): decodes any 16-byte BC7 block to
/// 4x4 RGBA8 pixels (raster order). Returns false (pixels untouched) for an invalid block (byte 0 == 0).
pub fn unpack_bc7(block: &Bc7Block, pixels: &mut [ColorRgba; 16]) -> bool {
    let first_byte = u32::from(block[0]);

    for mode in 0..=7u32 {
        if first_byte & (1 << mode) != 0 {
            return match mode {
                0 | 2 => unpack_bc7_mode0_2(mode, block, pixels),
                1 | 3 | 7 => unpack_bc7_mode1_3_7(mode, block, pixels),
                4 | 5 => unpack_bc7_mode4_5(mode, block, pixels),
                _ => unpack_bc7_mode6(block, pixels),
            };
        }
    }

    false
}

#[cfg(test)]
mod tests;
