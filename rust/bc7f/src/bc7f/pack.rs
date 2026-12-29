// bc7f/pack.rs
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

//! The C++ `bc7f` (encoder namespace) helpers the decoder's logical block layer ([`crate::bc7u::log_blk`]) needs:
//! the physical block packers `encode_mode0_rgb_block` .. `encode_mode7_rgba_block` and `pack_mode5_solid`
//! (`basisu_transcoder.cpp`), the float p-bit searches `determine_unique_pbits` / `determine_shared_pbits`
//! and `fast_roundf_int` (`basisu_transcoder.cpp`). One copy: the encoder port calls these, it does not re-port them.
//!
//! The packers mirror the C++ integer widths exactly: a term the C++ shifts as `uint32_t` (bits shifted out are lost)
//! is shifted as `u32` here, a `uint64_t(x) << n` term as `u64`. Like the C++, they swap a subset's endpoints (and
//! p-bits) and invert its weights when the anchor weight's MSB is set, so any logical weight set packs losslessly in
//! pixel space. The C++ takes the endpoint arrays by pointer and swaps them in place; so do these (`&mut`).
//!
//! PORTING NOTE: a partition id >= 64 is C++ UB (an out-of-bounds table read); here the table index is masked to
//! 0-63 (no panic; the id itself is still packed as the C++ does). Only reachable from caller errors.

// The C++ is all `uint32_t` / `(uint8_t)` / `(int)` casts; the loops mirror the C++ index loops.
#![allow(
    clippy::cast_possible_truncation,
    clippy::cast_lossless,
    clippy::cast_possible_wrap,
    clippy::cast_sign_loss,
    clippy::cast_precision_loss,
    clippy::needless_range_loop,
    clippy::too_many_arguments,
    clippy::many_single_char_names
)]

use crate::tables::{
    Bc7Block, ColorRgba, G_BC7_PARTITION2, G_BC7_PARTITION3, G_BC7_TABLE_ANCHOR_INDEX_SECOND_SUBSET,
    G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_1, G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_2, optimal_endpoints,
};

/// C++ `bc7f::fast_roundf_int` (`basisu_transcoder.cpp`): round half away from zero via truncation.
///
/// PORTING NOTE: `as i32` saturates (NaN -> 0) where the C++ `(int)` cast is UB; equal for every in-range value.
#[inline]
#[must_use]
pub fn fast_roundf_int(x: f32) -> i32 {
    if x >= 0.0 { (x + 0.5) as i32 } else { (x - 0.5) as i32 }
}

/// C++ `basist::clampi` (`basisu_transcoder.cpp`).
#[inline]
fn clampi(value: i32, low: i32, high: i32) -> i32 {
    if value < low {
        low
    } else if value > high {
        high
    } else {
        value
    }
}

/// `(uint8_t)(x << (8 - total_bits))` then `x |= x >> total_bits`, in the C++'s int arithmetic.
#[inline]
fn scale_up(x: u8, total_bits: u32) -> u8 {
    let v = u32::from(x).checked_shl(8u32.wrapping_sub(total_bits)).unwrap_or(0) as u8;
    let v32 = u32::from(v);
    (v32 | v32.checked_shr(total_bits).unwrap_or(0)) as u8
}

/// The p-bit lattice quantizer shared by the two float searches (`basisu_transcoder.cpp`):
/// `(uint8_t)clampi((int)((x * scalep - p) * (1.0f / 2.0f) + .5f) * 2 + p, p, iscalep - 1 + p)`.
#[inline]
fn quant_pbit_f(x: f32, scalep: f32, p: i32, iscalep: i32) -> u8 {
    let k = ((x * scalep - p as f32) * 0.5 + 0.5) as i32;
    clampi(k.wrapping_mul(2).wrapping_add(p), p, iscalep - 1 + p) as u8
}

/// C++ `bc7f::determine_unique_pbits` (`basisu_transcoder.cpp`): the best unique p-bit per endpoint for `xl` / `xh` in [0, 1].
/// Writes all 4 components of `best_min_color` / `best_max_color` (the error only counts `total_comps`).
pub fn determine_unique_pbits(
    total_comps: u32,
    comp_bits: u32,
    xl: &[f32; 4],
    xh: &[f32; 4],
    best_min_color: &mut ColorRgba,
    best_max_color: &mut ColorRgba,
    best_pbits: &mut [u32; 2],
) {
    debug_assert!(total_comps <= 4);
    debug_assert!((1..=7).contains(&comp_bits));
    for c in 0..(total_comps.min(4) as usize) {
        debug_assert!((0.0..=1.0).contains(&xl[c]) && (0.0..=1.0).contains(&xh[c]));
    }

    let total_bits = comp_bits.wrapping_add(1);
    let iscalep = (1i32.checked_shl(total_bits).unwrap_or(0)).wrapping_sub(1);
    let scalep = iscalep as f32;

    let mut best_err0 = 1e+9f32;
    let mut best_err1 = 1e+9f32;

    for p in 0..2i32 {
        let mut x_min_color: ColorRgba = [0; 4];
        let mut x_max_color: ColorRgba = [0; 4];

        for c in 0..4 {
            x_min_color[c] = quant_pbit_f(xl[c], scalep, p, iscalep);
            x_max_color[c] = quant_pbit_f(xh[c], scalep, p, iscalep);
        }

        let mut scaled_low: ColorRgba = [0; 4];
        let mut scaled_high: ColorRgba = [0; 4];
        for i in 0..4 {
            scaled_low[i] = scale_up(x_min_color[i], total_bits);
            scaled_high[i] = scale_up(x_max_color[i], total_bits);
        }

        let mut err0 = 0.0f32;
        let mut err1 = 0.0f32;
        for i in 0..(total_comps.min(4) as usize) {
            let d0 = f32::from(scaled_low[i]) - xl[i] * 255.0;
            let d1 = f32::from(scaled_high[i]) - xh[i] * 255.0;
            err0 += d0 * d0;
            err1 += d1 * d1;
        }

        if err0 < best_err0 {
            best_err0 = err0;
            best_pbits[0] = p as u32;
            for j in 0..4 {
                best_min_color[j] = x_min_color[j] >> 1;
            }
        }

        if err1 < best_err1 {
            best_err1 = err1;
            best_pbits[1] = p as u32;
            for j in 0..4 {
                best_max_color[j] = x_max_color[j] >> 1;
            }
        }
    }
}

/// C++ `bc7f::determine_shared_pbits` (`basisu_transcoder.cpp`): the best shared p-bit for `xl` / `xh` in [0, 1].
/// Writes all 4 components of `best_min_color` / `best_max_color` and both `best_pbits` (equal).
pub fn determine_shared_pbits(
    total_comps: u32,
    comp_bits: u32,
    xl: &[f32; 4],
    xh: &[f32; 4],
    best_min_color: &mut ColorRgba,
    best_max_color: &mut ColorRgba,
    best_pbits: &mut [u32; 2],
) {
    debug_assert!(total_comps <= 4);
    for c in 0..(total_comps.min(4) as usize) {
        debug_assert!((0.0..=1.0).contains(&xl[c]) && (0.0..=1.0).contains(&xh[c]));
    }

    let total_bits = comp_bits.wrapping_add(1);
    debug_assert!((4..=8).contains(&total_bits));

    let iscalep = (1i32.checked_shl(total_bits).unwrap_or(0)).wrapping_sub(1);
    let scalep = iscalep as f32;

    let mut best_err = 1e+9f32;

    for p in 0..2i32 {
        let mut x_min_color: ColorRgba = [0; 4];
        let mut x_max_color: ColorRgba = [0; 4];
        for c in 0..4 {
            x_min_color[c] = quant_pbit_f(xl[c], scalep, p, iscalep);
            x_max_color[c] = quant_pbit_f(xh[c], scalep, p, iscalep);
        }

        let mut scaled_low: ColorRgba = [0; 4];
        let mut scaled_high: ColorRgba = [0; 4];
        for i in 0..4 {
            scaled_low[i] = scale_up(x_min_color[i], total_bits);
            scaled_high[i] = scale_up(x_max_color[i], total_bits);
        }

        let mut err = 0.0f32;
        for i in 0..(total_comps.min(4) as usize) {
            // C++: err += squaref(sL * (1/255) - xl) + squaref(sH * (1/255) - xh); the sum is formed first.
            let d0 = f32::from(scaled_low[i]) * (1.0f32 / 255.0) - xl[i];
            let d1 = f32::from(scaled_high[i]) * (1.0f32 / 255.0) - xh[i];
            err += d0 * d0 + d1 * d1;
        }

        if err < best_err {
            best_err = err;
            best_pbits[0] = p as u32;
            best_pbits[1] = p as u32;
            for j in 0..4 {
                best_min_color[j] = x_min_color[j] >> 1;
                best_max_color[j] = x_max_color[j] >> 1;
            }
        }
    }
}

/// Writes `v`'s low `n` bytes to `block[at..at + n]` (the C++ `pBlock[k] = (uint8_t)(x >> (8 * j))` runs).
#[inline]
fn put_bytes(block: &mut Bc7Block, at: usize, v: u64, n: usize) {
    for j in 0..n {
        block[at + j] = (v >> (8 * j)) as u8;
    }
}

/// `u64::from`, short for the C++ `uint64_t(x)` widenings.
#[inline]
fn w64(v: u32) -> u64 {
    u64::from(v)
}

/// C++ `bc7f::encode_mode0_rgb_block` (`basisu_transcoder.cpp`): mode 0 (3 subsets, 4-bit part id, 4-bit RGB endpoints, 6 unique
/// p-bits, 3-bit weights).
pub fn encode_mode0_rgb_block(
    block: &mut Bc7Block,
    part_id: u32,
    lr: &mut [u32; 3],
    lg: &mut [u32; 3],
    lb: &mut [u32; 3],
    hr: &mut [u32; 3],
    hg: &mut [u32; 3],
    hb: &mut [u32; 3],
    p: &mut [u32; 6],
    weights: &[u8; 16],
) {
    debug_assert!(part_id < 16);
    debug_assert!((lr[0] | lr[1] | lr[2] | lg[0] | lg[1] | lg[2] | lb[0] | lb[1] | lb[2]) <= 15);
    debug_assert!((hr[0] | hr[1] | hr[2] | hg[0] | hg[1] | hg[2] | hb[0] | hb[1] | hb[2]) <= 15);
    debug_assert!((p[0] | p[1] | p[2] | p[3] | p[4] | p[5]) <= 1);

    let part = (part_id & 63) as usize;
    let part_map = &G_BC7_PARTITION3[part * 16..part * 16 + 16];
    let anchor_index0 = G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_1[part] as usize;
    let anchor_index1 = G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_2[part] as usize;

    let mut weight_inv = [0u32; 3];

    for (s, anchor) in [(0usize, 0usize), (1, anchor_index0), (2, anchor_index1)] {
        if weights[anchor] & 4 != 0 {
            std::mem::swap(&mut lr[s], &mut hr[s]);
            std::mem::swap(&mut lg[s], &mut hg[s]);
            std::mem::swap(&mut lb[s], &mut hb[s]);
            p.swap(s * 2, s * 2 + 1);
            weight_inv[s] = 7;
        }
    }

    let low = 1u64
        | w64(part_id << 1)
        | w64(lr[0] << 5)
        | w64(hr[0] << 9)
        | w64(lr[1] << 13)
        | w64(hr[1] << 17)
        | w64(lr[2] << 21)
        | w64(hr[2] << 25)
        | (w64(lg[0]) << 29)
        | (w64(hg[0]) << 33)
        | (w64(lg[1]) << 37)
        | (w64(hg[1]) << 41)
        | (w64(lg[2]) << 45)
        | (w64(hg[2]) << 49)
        | (w64(lb[0]) << 53)
        | (w64(hb[0]) << 57)
        | (w64(lb[1]) << 61);

    put_bytes(block, 0, low, 8);

    let mut high = w64((lb[1] >> 3)
        | (hb[1] << 1)
        | (lb[2] << 5)
        | (hb[2] << 9)
        | (p[0] << 13)
        | (p[1] << 14)
        | (p[2] << 15)
        | (p[3] << 16)
        | (p[4] << 17)
        | (p[5] << 18));

    let mut ofs = 19u32;
    for i in 0..16 {
        let subset_index = part_map[i] as usize;
        let w = w64(u32::from(weights[i]) ^ weight_inv[subset_index]);
        let is_anchor = i == 0 || i == anchor_index0 || i == anchor_index1;
        debug_assert!(w <= 7);
        debug_assert!(!is_anchor || (w & 4) == 0);
        high |= w << ofs;
        ofs += 3 - u32::from(is_anchor);
    }
    debug_assert_eq!(ofs, 64);

    put_bytes(block, 8, high, 8);
}

/// C++ `bc7f::encode_mode1_rgb_block` (`basisu_transcoder.cpp`): mode 1 (2 subsets, 6-bit RGB endpoints, 2 shared p-bits, 3-bit
/// weights).
pub fn encode_mode1_rgb_block(
    block: &mut Bc7Block,
    part_id: u32,
    lr: &mut [u32; 2],
    lg: &mut [u32; 2],
    lb: &mut [u32; 2],
    hr: &mut [u32; 2],
    hg: &mut [u32; 2],
    hb: &mut [u32; 2],
    p0: u32,
    p1: u32,
    weights: &[u8; 16],
) {
    debug_assert!(part_id < 64);
    debug_assert!((lr[0] | lr[1] | lg[0] | lg[1] | lb[0] | lb[1]) <= 63);
    debug_assert!((hr[0] | hr[1] | hg[0] | hg[1] | hb[0] | hb[1]) <= 63);
    debug_assert!((p0 | p1) <= 1);

    let part = (part_id & 63) as usize;
    let part_map = &G_BC7_PARTITION2[part * 16..part * 16 + 16];
    let anchor_index = G_BC7_TABLE_ANCHOR_INDEX_SECOND_SUBSET[part] as usize;

    let mut weight_inv = [0u32; 2];
    for (s, anchor) in [(0usize, 0usize), (1, anchor_index)] {
        if weights[anchor] & 4 != 0 {
            std::mem::swap(&mut lr[s], &mut hr[s]);
            std::mem::swap(&mut lg[s], &mut hg[s]);
            std::mem::swap(&mut lb[s], &mut hb[s]);
            weight_inv[s] = 7;
        }
    }

    block[0] = (0b10 | (part_id << 2)) as u8;

    let mut x = w64(lr[0] | (hr[0] << 6));
    x |= w64((lr[1] << 12) | (hr[1] << 18));
    x |= w64(lg[0] << 24) | (w64(hg[0]) << 30);
    x |= (w64(lg[1]) << 36) | (w64(hg[1]) << 42);
    x |= (w64(lb[0]) << 48) | (w64(hb[0]) << 54);
    x |= w64(lb[1]) << 60;

    // 11 * 6 = 66 bits total, write the first 64
    put_bytes(block, 1, x, 8);

    block[9] = ((lb[1] >> 4) | (hb[1] << 2)) as u8;

    let mut y = w64(p0 | (p1 << 1));
    let mut ofs = 2u32;
    for i in 0..16 {
        let subset_index = part_map[i] as usize;
        let w = w64(u32::from(weights[i]) ^ weight_inv[subset_index]);
        let is_anchor = i == 0 || i == anchor_index;
        debug_assert!(w <= 7);
        debug_assert!(!is_anchor || (w & 4) == 0);
        y |= w << ofs;
        ofs += 3 - u32::from(is_anchor);
    }
    debug_assert_eq!(ofs, 48);

    put_bytes(block, 10, y, 6);
}

/// C++ `bc7f::encode_mode2_rgb_block` (`basisu_transcoder.cpp`): mode 2 (3 subsets, 6-bit part id, 5-bit RGB endpoints, no p-bits,
/// 2-bit weights).
pub fn encode_mode2_rgb_block(
    block: &mut Bc7Block,
    part_id: u32,
    lr: &mut [u32; 3],
    lg: &mut [u32; 3],
    lb: &mut [u32; 3],
    hr: &mut [u32; 3],
    hg: &mut [u32; 3],
    hb: &mut [u32; 3],
    weights: &[u8; 16],
) {
    debug_assert!(part_id < 64);
    debug_assert!((lr[0] | lr[1] | lr[2] | lg[0] | lg[1] | lg[2] | lb[0] | lb[1] | lb[2]) <= 31);
    debug_assert!((hr[0] | hr[1] | hr[2] | hg[0] | hg[1] | hg[2] | hb[0] | hb[1] | hb[2]) <= 31);

    let part = (part_id & 63) as usize;
    let part_map = &G_BC7_PARTITION3[part * 16..part * 16 + 16];
    let anchor_index0 = G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_1[part] as usize;
    let anchor_index1 = G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_2[part] as usize;

    let mut weight_inv = [0u32; 3];
    for (s, anchor) in [(0usize, 0usize), (1, anchor_index0), (2, anchor_index1)] {
        if weights[anchor] & 2 != 0 {
            std::mem::swap(&mut lr[s], &mut hr[s]);
            std::mem::swap(&mut lg[s], &mut hg[s]);
            std::mem::swap(&mut lb[s], &mut hb[s]);
            weight_inv[s] = 3;
        }
    }

    let mut v = w64(0b100 | (part_id << 3));
    v |= w64((lr[0] << 9) | (hr[0] << 14));
    v |= w64((lr[1] << 19) | (hr[1] << 24));
    v |= (w64(lr[2]) << 29) | (w64(hr[2]) << 34);
    v |= (w64(lg[0]) << 39) | (w64(hg[0]) << 44);
    v |= (w64(lg[1]) << 49) | (w64(hg[1]) << 54);
    v |= w64(lg[2]) << 59;

    put_bytes(block, 0, v, 8);

    let mut v1 = w64(hg[2]);
    v1 |= w64((lb[0] << 5) | (hb[0] << 10));
    v1 |= w64((lb[1] << 15) | (hb[1] << 20));
    v1 |= w64(lb[2] << 25) | (w64(hb[2]) << 30);

    put_bytes(block, 8, v1, 4);

    v1 >>= 32;

    // 3 bits left over
    let mut ofs = 3u32;
    for i in 0..16 {
        let subset_index = part_map[i] as usize;
        let w = w64(u32::from(weights[i]) ^ weight_inv[subset_index]);
        let is_anchor = i == 0 || i == anchor_index0 || i == anchor_index1;
        debug_assert!(w <= 3);
        debug_assert!(!is_anchor || (w & 2) == 0);
        v1 |= w << ofs;
        ofs += 2 - u32::from(is_anchor);
    }
    debug_assert_eq!(ofs, 32);

    put_bytes(block, 12, v1, 4);
}

/// C++ `bc7f::encode_mode3_rgb_block` (`basisu_transcoder.cpp`): mode 3 (2 subsets, 7-bit RGB endpoints, 4 unique p-bits, 2-bit
/// weights).
pub fn encode_mode3_rgb_block(
    block: &mut Bc7Block,
    part_id: u32,
    lr: &mut [u32; 2],
    lg: &mut [u32; 2],
    lb: &mut [u32; 2],
    hr: &mut [u32; 2],
    hg: &mut [u32; 2],
    hb: &mut [u32; 2],
    p: &mut [u32; 4],
    weights: &[u8; 16],
) {
    debug_assert!(part_id < 64);
    debug_assert!((lr[0] | lr[1] | lg[0] | lg[1] | lb[0] | lb[1]) <= 127);
    debug_assert!((hr[0] | hr[1] | hg[0] | hg[1] | hb[0] | hb[1]) <= 127);
    debug_assert!((p[0] | p[1] | p[2] | p[3]) <= 1);

    let part = (part_id & 63) as usize;
    let part_map = &G_BC7_PARTITION2[part * 16..part * 16 + 16];
    let anchor_index = G_BC7_TABLE_ANCHOR_INDEX_SECOND_SUBSET[part] as usize;

    let mut weight_inv = [0u32; 2];
    for (s, anchor) in [(0usize, 0usize), (1, anchor_index)] {
        if weights[anchor] & 2 != 0 {
            std::mem::swap(&mut lr[s], &mut hr[s]);
            std::mem::swap(&mut lg[s], &mut hg[s]);
            std::mem::swap(&mut lb[s], &mut hb[s]);
            p.swap(s * 2, s * 2 + 1);
            weight_inv[s] = 3;
        }
    }

    let x = w64(0b1000 | (part_id << 4) | (lr[0] << 10) | (hr[0] << 17) | (lr[1] << 24))
        | (w64(hr[1]) << 31)
        | (w64(lg[0]) << 38)
        | (w64(hg[0]) << 45)
        | (w64(lg[1]) << 52)
        | (w64(hg[1]) << 59);

    put_bytes(block, 0, x, 8);

    // 2 bits of hg[1] remaining to pack
    let mut y = w64((hg[1] >> 5) | (lb[0] << 2) | (hb[0] << 9) | (lb[1] << 16) | (hb[1] << 23))
        | (w64(p[0]) << 30)
        | (w64(p[1]) << 31)
        | (w64(p[2]) << 32)
        | (w64(p[3]) << 33);

    // now 34 total bits
    let mut ofs = 34u32;
    for i in 0..16 {
        let subset_index = part_map[i] as usize;
        let w = w64(u32::from(weights[i]) ^ weight_inv[subset_index]);
        let is_anchor = i == 0 || i == anchor_index;
        debug_assert!(w <= 3);
        debug_assert!(!is_anchor || (w & 2) == 0);
        y |= w << ofs;
        ofs += 2 - u32::from(is_anchor);
    }
    debug_assert_eq!(ofs, 64);

    put_bytes(block, 8, y, 8);
}

/// C++ `bc7f::encode_mode4_rgba_block` (`basisu_transcoder.cpp`): mode 4 (5-bit RGB / 6-bit A endpoints, a 2-bit and a 3-bit
/// weight plane). `weights0` = RGB weights, `weights1` = alpha weights; `index_flag` 1 means RGB uses the 3-bit
/// indices. `rot_index` 0 = no rotation.
pub fn encode_mode4_rgba_block(
    block: &mut Bc7Block,
    mut lr: u32,
    mut lg: u32,
    mut lb: u32,
    mut la: u32,
    mut hr: u32,
    mut hg: u32,
    mut hb: u32,
    mut ha: u32,
    weights0: &[u8; 16],
    weights1: &[u8; 16],
    rot_index: u32,
    index_flag: u32,
) {
    debug_assert!((lr | lg | lb | hr | hg | hb) <= 31);
    debug_assert!((la | ha) <= 63);
    debug_assert!(rot_index <= 3);
    debug_assert!(index_flag <= 1);

    let mut weights_inv = [0u32; 2];

    let p2_bit_weights = if index_flag != 0 { weights1 } else { weights0 };
    let p3_bit_weights = if index_flag != 0 { weights0 } else { weights1 };

    // 3-bits
    if p3_bit_weights[0] & 4 != 0 {
        weights_inv[0] = 7;
        if index_flag != 0 {
            std::mem::swap(&mut lr, &mut hr);
            std::mem::swap(&mut lg, &mut hg);
            std::mem::swap(&mut lb, &mut hb);
        } else {
            std::mem::swap(&mut la, &mut ha);
        }
    }

    // 2-bits
    if p2_bit_weights[0] & 2 != 0 {
        weights_inv[1] = 3;
        if index_flag != 0 {
            std::mem::swap(&mut la, &mut ha);
        } else {
            std::mem::swap(&mut lr, &mut hr);
            std::mem::swap(&mut lg, &mut hg);
            std::mem::swap(&mut lb, &mut hb);
        }
    }

    block[0] = (0b10000 | (rot_index << 5) | (index_flag << 7)) as u8;

    // 6 * 5 + 6 * 2 = 42 bits
    let mut x = w64(lr | (hr << 5));
    x |= w64((lg << 10) | (hg << 15));
    x |= w64((lb << 20) | (hb << 25));
    x |= (w64(la) << 30) | (w64(ha) << 36);

    put_bytes(block, 1, x, 5);

    // 2 leftover bits
    x >>= 40;
    let mut ofs0 = 2u32;

    // the 2-bit indices
    for i in 0..16 {
        debug_assert!(p2_bit_weights[i] <= 3);
        let w = w64(u32::from(p2_bit_weights[i]) ^ weights_inv[1]);
        debug_assert!(i != 0 || (w & 2) == 0);
        x |= w << ofs0;
        ofs0 += 2 - u32::from(i == 0);
    }

    // x = 31 + 2 = 33 bits
    put_bytes(block, 6, x, 4);

    x >>= 32;

    // x = 1 bits
    let mut ofs1 = 1u32;

    // the 3-bit indices
    for i in 0..16 {
        debug_assert!(p3_bit_weights[i] <= 7);
        let w = w64(u32::from(p3_bit_weights[i]) ^ weights_inv[0]);
        debug_assert!(i != 0 || (w & 4) == 0);
        x |= w << ofs1;
        ofs1 += 3 - u32::from(i == 0);
    }

    debug_assert_eq!(ofs1, 48);

    // x = 48 bits
    put_bytes(block, 10, x, 6);
}

/// C++ `bc7f::pack_mode5_solid` (`basisu_transcoder.cpp`): a mode 5 block that decodes to the solid color `c` (lossless in RGBA).
pub fn pack_mode5_solid(block: &mut Bc7Block, c: &ColorRgba) {
    block[0] = 0b0010_0000;

    let t = &optimal_endpoints().mode5;
    let lr = u32::from(t[c[0] as usize].m_lo);
    let hr = u32::from(t[c[0] as usize].m_hi);
    let lg = u32::from(t[c[1] as usize].m_lo);
    let hg = u32::from(t[c[1] as usize].m_hi);
    let lb = u32::from(t[c[2] as usize].m_lo);
    let hb = u32::from(t[c[2] as usize].m_hi);

    // 8 endpoints are 8-bits, nothing fancy needed
    let a = u32::from(c[3]);

    // 58 total bits
    let mut x = w64(lr | (hr << 7));
    x |= w64((lg << 14) | (hg << 21));
    x |= (w64(lb) << 28) | (w64(hb) << 35);
    x |= (w64(a) << 42) | (w64(a) << 50);

    // write 56 bits, leaving 2 left over
    put_bytes(block, 1, x, 7);

    x >>= 56;
    debug_assert!(x <= 3);

    // C++ `#elif 1` branch: the fixed tail (all color weights 1, alpha weights 0).
    block[8..16].copy_from_slice(&[0xac, 0xaa, 0xaa, 0xaa, 0, 0, 0, 0]);
    block[8] |= x as u8;
}

/// C++ `bc7f::encode_mode5_rgba_block` (`basisu_transcoder.cpp`): mode 5 (7-bit RGB / 8-bit A endpoints, two 2-bit weight planes).
/// `rot_index` 0 = no rotation (the C++ default argument).
pub fn encode_mode5_rgba_block(
    block: &mut Bc7Block,
    mut lr: u32,
    mut lg: u32,
    mut lb: u32,
    mut la: u32,
    mut hr: u32,
    mut hg: u32,
    mut hb: u32,
    mut ha: u32,
    color_weights: &[u8; 16],
    alpha_weights: &[u8; 16],
    rot_index: u32,
) {
    debug_assert!((lr | lg | lb | hr | hg | hb) <= 127);
    debug_assert!((la | ha) <= 255);
    debug_assert!(rot_index <= 3);

    let mut color_inv = 0u32;
    let mut alpha_inv = 0u32;

    if color_weights[0] & 2 != 0 {
        std::mem::swap(&mut lr, &mut hr);
        std::mem::swap(&mut lg, &mut hg);
        std::mem::swap(&mut lb, &mut hb);
        color_inv = 3;
    }

    if alpha_weights[0] & 2 != 0 {
        std::mem::swap(&mut la, &mut ha);
        alpha_inv = 3;
    }

    let low = (1u64 << 5)
        | w64(rot_index << 6)
        | w64(lr << 8)
        | w64(hr << 15)
        | w64(lg << 22)
        | (w64(hg) << 29)
        | (w64(lb) << 36)
        | (w64(hb) << 43)
        | (w64(la) << 50)
        | (w64(ha) << 58);

    put_bytes(block, 0, low, 8);

    let mut high = w64((ha >> 6) & 3);

    let mut ofs = 2u32;
    for i in 0..16 {
        let w = w64(u32::from(color_weights[i]) ^ color_inv);
        debug_assert!(w <= 3);
        debug_assert!(i != 0 || (w & 2) == 0);
        high |= w << ofs;
        ofs += 2 - u32::from(i == 0);
    }

    debug_assert_eq!(ofs, 33);

    for i in 0..16 {
        let w = w64(u32::from(alpha_weights[i]) ^ alpha_inv);
        debug_assert!(w <= 3);
        debug_assert!(i != 0 || (w & 2) == 0);
        high |= w << ofs;
        ofs += 2 - u32::from(i == 0);
    }

    debug_assert_eq!(ofs, 64);

    put_bytes(block, 8, high, 8);
}

/// C++ `bc7f::encode_mode6_rgba_block` (`basisu_transcoder.cpp`): mode 6 (7-bit RGBA endpoints, 2 unique p-bits, 4-bit weights).
pub fn encode_mode6_rgba_block(
    block: &mut Bc7Block,
    mut lr: u32,
    mut lg: u32,
    mut lb: u32,
    mut la: u32,
    mut p0: u32,
    mut hr: u32,
    mut hg: u32,
    mut hb: u32,
    mut ha: u32,
    mut p1: u32,
    weights: &[u8; 16],
) {
    debug_assert!((lr | lg | lb | la | hr | hg | hb | ha) <= 127);
    debug_assert!((p0 | p1) <= 1);

    let mut weight_inv = 0u32;
    if weights[0] & 8 != 0 {
        std::mem::swap(&mut lr, &mut hr);
        std::mem::swap(&mut lg, &mut hg);
        std::mem::swap(&mut lb, &mut hb);
        std::mem::swap(&mut la, &mut ha);
        std::mem::swap(&mut p0, &mut p1);
        weight_inv = 15;
    }

    // 9 * 7 = 63 bits
    let mut x = w64(0b100_0000 | (lr << 7) | (hr << 14));
    x |= w64(lg << 21) | (w64(hg) << 28);
    x |= (w64(lb) << 35) | (w64(hb) << 42);
    x |= (w64(la) << 49) | (w64(ha) << 56);

    put_bytes(block, 0, x, 7);
    x >>= 56;

    // x = 7 bits
    x |= w64(p0 << 7);
    block[7] = x as u8;

    let mut y = w64(p1);
    let mut ofs = 1u32;
    for i in 0..16 {
        let w = w64(u32::from(weights[i]) ^ weight_inv);
        debug_assert!(w <= 15);
        debug_assert!(i != 0 || (w & 8) == 0);
        y |= w << ofs;
        ofs += 3 + u32::from(i > 0);
    }
    debug_assert_eq!(ofs, 64);

    put_bytes(block, 8, y, 8);
}

/// C++ `bc7f::encode_mode7_rgba_block` (`basisu_transcoder.cpp`): mode 7 (2 subsets, 5-bit RGBA endpoints, 4 unique p-bits, 2-bit
/// weights).
pub fn encode_mode7_rgba_block(
    block: &mut Bc7Block,
    part_id: u32,
    lr: &mut [u32; 2],
    lg: &mut [u32; 2],
    lb: &mut [u32; 2],
    la: &mut [u32; 2],
    hr: &mut [u32; 2],
    hg: &mut [u32; 2],
    hb: &mut [u32; 2],
    ha: &mut [u32; 2],
    p: &mut [u32; 4],
    weights: &[u8; 16],
) {
    debug_assert!(part_id < 64);
    debug_assert!((lr[0] | lr[1] | lg[0] | lg[1] | lb[0] | lb[1] | la[0] | la[1]) <= 31);
    debug_assert!((hr[0] | hr[1] | hg[0] | hg[1] | hb[0] | hb[1] | ha[0] | ha[1]) <= 31);
    debug_assert!((p[0] | p[1] | p[2] | p[3]) <= 1);

    let part = (part_id & 63) as usize;
    let part_map = &G_BC7_PARTITION2[part * 16..part * 16 + 16];
    let anchor_index = G_BC7_TABLE_ANCHOR_INDEX_SECOND_SUBSET[part] as usize;

    let mut weight_inv = [0u32; 2];
    for (s, anchor) in [(0usize, 0usize), (1, anchor_index)] {
        if weights[anchor] & 2 != 0 {
            std::mem::swap(&mut lr[s], &mut hr[s]);
            std::mem::swap(&mut lg[s], &mut hg[s]);
            std::mem::swap(&mut lb[s], &mut hb[s]);
            std::mem::swap(&mut la[s], &mut ha[s]);
            p.swap(s * 2, s * 2 + 1);
            weight_inv[s] = 3;
        }
    }

    let x = 0x80u64
        | w64(part_id << 8)
        | w64(lr[0] << 14)
        | w64(hr[0] << 19)
        | w64(lr[1] << 24)
        | (w64(hr[1]) << 29)
        | (w64(lg[0]) << 34)
        | (w64(hg[0]) << 39)
        | (w64(lg[1]) << 44)
        | (w64(hg[1]) << 49)
        | (w64(lb[0]) << 54)
        | (w64(hb[0]) << 59);

    put_bytes(block, 0, x, 8);

    let mut y = w64(lb[1] | (hb[1] << 5) | (la[0] << 10) | (ha[0] << 15) | (la[1] << 20) | (ha[1] << 25))
        | (w64(p[0]) << 30)
        | (w64(p[1]) << 31)
        | (w64(p[2]) << 32)
        | (w64(p[3]) << 33);

    let mut ofs = 34u32;
    for i in 0..16 {
        let subset_index = part_map[i] as usize;
        let w = w64(u32::from(weights[i]) ^ weight_inv[subset_index]);
        let is_anchor = i == 0 || i == anchor_index;
        debug_assert!(w <= 3);
        debug_assert!(!is_anchor || (w & 2) == 0);
        y |= w << ofs;
        ofs += 2 - u32::from(is_anchor);
    }
    debug_assert_eq!(ofs, 64);

    put_bytes(block, 8, y, 8);
}
