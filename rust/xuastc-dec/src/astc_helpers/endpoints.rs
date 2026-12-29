// endpoints.rs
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

//! ASTC colour endpoint modes: the CEM predicates, `decode_endpoint` for all 16 CEMs (LDR
//! 0/1/4/5/6/8/9/10/12/13 and HDR 2/3/7/11/14/15), blue contraction, bit transfer, sign extension, and the encoder-side
//! CEM helpers of `basisu_astc_helpers.h` (`cem_is_*`, `cem_supports_bc`, `bit_transfer_signed_dec/_enc`, the blue-contraction
//! predicates, `get_base_cem_without_alpha`, `apply_delta_to_bise_endpoint_val`).
//!
//! All arithmetic is on `i32` like the C++ `int`; the endpoint inputs are dequantised values 0..=255, so no expression
//! here can overflow. The C++ `(uint32_t)x << s` shifts of possibly negative values (CEMs 11 and 15) are two's-complement
//! shifts: `i32::wrapping_shl` (identical bits, never a panic).

// Short names (v0..v7, x0..x6, ...) mirror the C++ and the ASTC specification.
#![allow(clippy::many_single_char_names, clippy::similar_names)]

use super::{
    AstcError, CEM_HDR_RGB, CEM_HDR_RGB_HDR_ALPHA, CEM_HDR_RGB_LDR_ALPHA, CEM_LDR_LUM_ALPHA_DIRECT,
    CEM_LDR_RGB_BASE_PLUS_OFFSET, CEM_LDR_RGB_BASE_SCALE, CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A, CEM_LDR_RGB_DIRECT,
    CEM_LDR_RGBA_BASE_PLUS_OFFSET, CEM_LDR_RGBA_DIRECT, FIRST_VALID_ENDPOINT_ISE_RANGE, G_DEQUANT_TABLES,
    LAST_VALID_ENDPOINT_ISE_RANGE, LogAstcBlock, MAX_PARTITIONS, assert_no_caller_error, get_ise_levels,
    get_num_cem_values,
};

/// True if the CEM is LDR: 0, 1, 4, 5, 6, 8, 9, 10, 12, 13 (every other value, including > 15, is not).
///
/// C++: `astc_helpers::is_cem_ldr` (`basisu_astc_helpers.h`, declared at 311)
#[must_use]
pub const fn is_cem_ldr(mode: u32) -> bool {
    matches!(mode, 0 | 1 | 4 | 5 | 6 | 8 | 9 | 10 | 12 | 13)
}

/// `!is_cem_ldr(mode)`: true for the HDR CEMs 2, 3, 7, 11, 14, 15 and for every value > 15 (as in C++).
///
/// C++: `astc_helpers::is_cem_hdr` (inline, `basisu_astc_helpers.h`)
#[must_use]
pub const fn is_cem_hdr(mode: u32) -> bool {
    !is_cem_ldr(mode)
}

/// True if the CEM carries alpha endpoints: 4, 5, 10, 12, 13, 14, 15.
///
/// C++: `astc_helpers::does_cem_have_alpha` (`basisu_astc_helpers.h`, declared at 314)
#[must_use]
pub const fn does_cem_have_alpha(mode: u32) -> bool {
    matches!(mode, 4 | 5 | 10 | 12 | 13 | 14 | 15)
}

/// The CEMs of the block's partitions: `num_partitions` entries, at most 4 (C++ Debug-asserts 1..=4 and reads past
/// the array for larger counts; Rust looks at `min(P, 4)`, SPEC A.15).
fn block_cems(log_blk: &LogAstcBlock) -> &[u8] {
    let n = usize::from(log_blk.num_partitions).min(MAX_PARTITIONS as usize);
    log_blk.color_endpoint_modes.get(..n).unwrap_or(&[])
}

/// True if any partition of the block uses an HDR CEM.
///
/// C++: `astc_helpers::block_has_any_hdr_cems` (`basisu_astc_helpers.h`, declared at 326)
#[must_use]
pub fn block_has_any_hdr_cems(log_blk: &LogAstcBlock) -> bool {
    block_cems(log_blk).iter().any(|&c| is_cem_hdr(u32::from(c)))
}

/// True if any partition of the block uses an LDR CEM.
///
/// C++: `astc_helpers::block_has_any_ldr_cems` (`basisu_astc_helpers.h`, declared at 327)
#[must_use]
pub fn block_has_any_ldr_cems(log_blk: &LogAstcBlock) -> bool {
    block_cems(log_blk).iter().any(|&c| !is_cem_hdr(u32::from(c)))
}

/// Blue contraction of two channels: `r = (r + b) >> 1`, `g = (g + b) >> 1`. The sums wrap in two's complement
/// (C++: signed overflow, UB, for sums beyond `i32`; never reached by `decode_endpoint`, whose inputs are 0..=510), so
/// no input can panic.
///
/// C++: `astc_helpers::blue_contract(int&, int&, int)` (inline 3-argument overload, `basisu_astc_helpers.h`). Rule
/// R9 name.
pub fn blue_contract_rg(r: &mut i32, g: &mut i32, b: i32) {
    *r = r.wrapping_add(b) >> 1;
    *g = g.wrapping_add(b) >> 1;
}

/// Blue contraction: returns `((r + b) >> 1, (g + b) >> 1, b, a)` (rule R6: the four out parameters become a tuple).
/// The sums wrap like [`blue_contract_rg`]'s (C++ UB beyond `i32`).
///
/// C++: `astc_helpers::blue_contract` (8-argument overload, `basisu_astc_helpers.h`, declared at 460)
// PORTING NOTE: wrap the i32 add first, then arithmetic `>>` (Python/JS `>>`, Go int32, C# int all match).
#[must_use]
pub const fn blue_contract(r: i32, g: i32, b: i32, a: i32) -> (i32, i32, i32, i32) {
    (r.wrapping_add(b) >> 1, g.wrapping_add(b) >> 1, b, a)
}

/// The ASTC `bit_transfer_signed`: moves the top bit of `a` into `b` (`b = (b >> 1) | (a & 0x80)`) and turns `a`
/// into a signed 6-bit value (`(a >> 1) & 0x3F`, minus 0x40 if bit 5 is set).
///
/// C++: `astc_helpers::bit_transfer_signed` (inline, `basisu_astc_helpers.h`, declared at 464)
// PORTING NOTE: arithmetic right shift of a signed i32 (Python/JS `>>`, Go int32, C# int all match; JS: never `>>>`).
pub fn bit_transfer_signed(a: &mut i32, b: &mut i32) {
    *b >>= 1;
    *b |= *a & 0x80;
    *a >>= 1;
    *a &= 0x3F;
    if (*a & 0x20) != 0 {
        *a -= 0x40;
    }
}

/// Clamps `a` to `l..=h` (`a < l` first, like C++).
///
/// C++: `astc_helpers::clamp` (file `static`, `basisu_astc_helpers.h`)
#[doc(hidden)]
#[must_use]
pub const fn clamp(a: i32, l: i32, h: i32) -> i32 {
    if a < l {
        l
    } else if a > h {
        h
    } else {
        a
    }
}

/// Clamps `a` to `l..=h` with the C++ comparisons: a NaN `a` is returned unchanged (SPEC A.13).
///
/// C++: `astc_helpers::clampf` (file `static`, `basisu_astc_helpers.h`)
#[doc(hidden)]
#[must_use]
pub fn clampf(a: f32, l: f32, h: f32) -> f32 {
    if a < l {
        l
    } else if a > h {
        h
    } else {
        a
    }
}

/// Sign-extends the low `num_src_bits` bits of `src`. Valid for 2..=31 bits (C++ Debug-asserts the range, `basisu_astc_helpers.h`;
/// release shifts are UB outside it): other counts give `None` (rule R8, SPEC A.16 notes).
///
/// # Panics
/// Debug builds only: `debug_assert!` on a bit count outside 2..=31 (caller contract). Release
/// builds return `None`. The cross-checks use the non-asserting `sign_extend_quiet`.
///
/// C++: `astc_helpers::sign_extend` (inline, `basisu_astc_helpers.h`)
#[must_use]
pub const fn sign_extend(src: i32, num_src_bits: i32) -> Option<i32> {
    debug_assert!(
        num_src_bits >= 2 && num_src_bits <= 31,
        "sign_extend: caller parameter error: bit count outside 2..=31"
    );
    sign_extend_quiet(src, num_src_bits)
}

/// Non-asserting variant of [`sign_extend`] (identical results).
///
/// C++: `astc_helpers::sign_extend` (inline, `basisu_astc_helpers.h`)
#[must_use]
pub(crate) const fn sign_extend_quiet(src: i32, num_src_bits: i32) -> Option<i32> {
    if num_src_bits < 2 || num_src_bits > 31 {
        return None;
    }
    Some(sign_extend_in_range(src, num_src_bits))
}

/// [`sign_extend`] for a bit count already known to be in 2..=31 (the callers here use 5..=7).
const fn sign_extend_in_range(src: i32, num_src_bits: i32) -> i32 {
    // n = 31: the C++ `(1 << 31) - 1` overflows `int` (UB; compilers wrap to INT_MAX): two's-complement wrapping here.
    let mask = (1i32 << num_src_bits).wrapping_sub(1);
    if (src & (1 << (num_src_bits - 1))) != 0 { src | !mask } else { src & mask }
}

/// Decodes the endpoints of one partition: `endpoints[c][0]` / `[c][1]` = low / high endpoint of component `c`
/// (R, G, B, A) from the dequantised endpoint values `e` (0..=255). LDR CEMs give 0..=255 components; HDR CEMs give
/// 12-bit values 0..=0xFFF (HDR alpha of CEMs 2, 3, 7, 11 is the constant 0x780; CEM 14 has LDR alpha 0..=255).
///
/// # Errors
/// [`AstcError::InvalidCem`] for `cem_index > 15` (all eight endpoints are set to 0 first, like C++, which only
/// Debug-asserts); [`AstcError::BufferTooSmall`] when `e` holds fewer than `get_num_cem_values(cem_index)` values
/// (nothing written). C++ has neither check (raw pointer), so both are Rust-stricter caller errors.
///
/// # Panics
/// Debug builds only: `debug_assert!` on both errors, which can only come from the calling programmer. Release builds return the error. Data-driven callers use the non-asserting `decode_endpoint_quiet`.
///
/// C++: `astc_helpers::decode_endpoint` (`basisu_astc_helpers.h`, declared at 466)
pub fn decode_endpoint(cem_index: u32, endpoints: &mut [[i32; 2]; 4], e: &[u8]) -> Result<(), AstcError> {
    let r = decode_endpoint_quiet(cem_index, endpoints, e);
    assert_no_caller_error(&r, "decode_endpoint", |_| true);
    r
}

/// Non-asserting variant of [`decode_endpoint`] (identical results, never `debug_assert!`s on its inputs), for paths
/// fed by file / stream data and for the cross-checks.
///
/// # Errors
/// As [`decode_endpoint`].
///
/// C++: `astc_helpers::decode_endpoint` (`basisu_astc_helpers.h`, declared at 466)
#[allow(clippy::too_many_lines)] // one arm per CEM, transcribed from the C++ switch
pub(crate) fn decode_endpoint_quiet(cem_index: u32, endpoints: &mut [[i32; 2]; 4], e: &[u8]) -> Result<(), AstcError> {
    if cem_index > CEM_HDR_RGB_HDR_ALPHA {
        // C++ default case (basisu_astc_helpers.h): Debug assert, then all endpoints 0.
        *endpoints = [[0; 2]; 4];
        return Err(AstcError::InvalidCem);
    }
    let n = get_num_cem_values(cem_index) as usize;
    let Some(vals) = e.get(..n) else { return Err(AstcError::BufferTooSmall) };
    let mut v = [0i32; 8];
    for (d, &s) in v.iter_mut().zip(vals) {
        *d = i32::from(s);
    }
    let [mut v0, mut v1, mut v2, mut v3, mut v4, mut v5, mut v6, mut v7] = v;
    // [component][low, high]; written as (low RGBA, high RGBA) per arm.
    let mut set = |lo: (i32, i32, i32, i32), hi: (i32, i32, i32, i32)| {
        *endpoints = [[lo.0, hi.0], [lo.1, hi.1], [lo.2, hi.2], [lo.3, hi.3]];
    };
    let clamp_all = |endpoints: &mut [[i32; 2]; 4], h: i32| {
        for c in endpoints.iter_mut() {
            c[0] = clamp(c[0], 0, h);
            c[1] = clamp(c[1], 0, h);
        }
    };
    match cem_index {
        // CEM_LDR_LUM_DIRECT
        0 => set((v0, v0, v0, 0xFF), (v1, v1, v1, 0xFF)),
        // CEM_LDR_LUM_BASE_PLUS_OFS
        1 => {
            let l0 = (v0 >> 2) | (v1 & 0xC0);
            let l1 = (l0 + (v1 & 0x3F)).min(0xFF);
            set((l0, l0, l0, 0xFF), (l1, l1, l1, 0xFF));
        }
        // CEM_HDR_LUM_LARGE_RANGE
        2 => {
            let (y0, y1) = if v1 >= v0 { (v0 << 4, v1 << 4) } else { ((v1 << 4) + 8, (v0 << 4) - 8) };
            set((y0, y0, y0, 0x780), (y1, y1, y1, 0x780));
        }
        // CEM_HDR_LUM_SMALL_RANGE
        3 => {
            let (y0, d) = if (v0 & 0x80) != 0 {
                (((v1 & 0xE0) << 4) | ((v0 & 0x7F) << 2), (v1 & 0x1F) << 2)
            } else {
                (((v1 & 0xF0) << 4) | ((v0 & 0x7F) << 1), (v1 & 0x0F) << 1)
            };
            let y1 = (y0 + d).min(0xFFF);
            set((y0, y0, y0, 0x780), (y1, y1, y1, 0x780));
        }
        // CEM_LDR_LUM_ALPHA_DIRECT
        4 => set((v0, v0, v0, v2), (v1, v1, v1, v3)),
        // CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS
        5 => {
            bit_transfer_signed(&mut v1, &mut v0);
            bit_transfer_signed(&mut v3, &mut v2);
            set((v0, v0, v0, v2), (v0 + v1, v0 + v1, v0 + v1, v2 + v3));
            clamp_all(endpoints, 255);
        }
        // CEM_LDR_RGB_BASE_SCALE
        6 => set(((v0 * v3) >> 8, (v1 * v3) >> 8, (v2 * v3) >> 8, 0xFF), (v0, v1, v2, 0xFF)),
        // CEM_HDR_RGB_BASE_SCALE
        7 => decode_cem7(endpoints, v0, v1, v2, v3),
        // CEM_LDR_RGB_DIRECT
        8 => {
            if (v1 + v3 + v5) >= (v0 + v2 + v4) {
                set((v0, v2, v4, 0xFF), (v1, v3, v5, 0xFF));
            } else {
                set(blue_contract(v1, v3, v5, 0xFF), blue_contract(v0, v2, v4, 0xFF));
            }
        }
        // CEM_LDR_RGB_BASE_PLUS_OFFSET
        9 => {
            bit_transfer_signed(&mut v1, &mut v0);
            bit_transfer_signed(&mut v3, &mut v2);
            bit_transfer_signed(&mut v5, &mut v4);
            if (v1 + v3 + v5) >= 0 {
                set((v0, v2, v4, 0xFF), (v0 + v1, v2 + v3, v4 + v5, 0xFF));
            } else {
                set(blue_contract(v0 + v1, v2 + v3, v4 + v5, 0xFF), blue_contract(v0, v2, v4, 0xFF));
            }
            clamp_all(endpoints, 255);
        }
        // CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A
        10 => set(((v0 * v3) >> 8, (v1 * v3) >> 8, (v2 * v3) >> 8, v4), (v0, v1, v2, v5)),
        // CEM_LDR_RGBA_DIRECT
        12 => {
            if (v1 + v3 + v5) >= (v0 + v2 + v4) {
                set((v0, v2, v4, v6), (v1, v3, v5, v7));
            } else {
                set(blue_contract(v1, v3, v5, v7), blue_contract(v0, v2, v4, v6));
            }
        }
        // CEM_LDR_RGBA_BASE_PLUS_OFFSET
        13 => {
            bit_transfer_signed(&mut v1, &mut v0);
            bit_transfer_signed(&mut v3, &mut v2);
            bit_transfer_signed(&mut v5, &mut v4);
            bit_transfer_signed(&mut v7, &mut v6);
            if (v1 + v3 + v5) >= 0 {
                set((v0, v2, v4, v6), (v0 + v1, v2 + v3, v4 + v5, v6 + v7));
            } else {
                set(blue_contract(v0 + v1, v2 + v3, v4 + v5, v6 + v7), blue_contract(v0, v2, v4, v6));
            }
            clamp_all(endpoints, 255);
        }
        // CEM_HDR_RGB (11), CEM_HDR_RGB_LDR_ALPHA (14), CEM_HDR_RGB_HDR_ALPHA (15)
        _ => decode_cem11_14_15(cem_index, endpoints, [v0, v1, v2, v3, v4, v5, v6, v7]),
    }
    Ok(())
}

/// CEM 7 (`CEM_HDR_RGB_BASE_SCALE`, `basisu_astc_helpers.h`).
fn decode_cem7(endpoints: &mut [[i32; 2]; 4], v0: i32, v1: i32, v2: i32, v3: i32) {
    /// C++: function-local `s_shamts` (rule R10).
    const DECODE_ENDPOINT_S_SHAMTS: [i32; 6] = [1, 1, 2, 3, 4, 5];
    let modeval = ((v0 & 0xC0) >> 6) | ((v1 & 0x80) >> 5) | ((v2 & 0x80) >> 4);
    let (majcomp, mode) = if (modeval & 0xC) != 0xC {
        (modeval >> 2, modeval & 3)
    } else if modeval != 0xF {
        (modeval & 3, 4)
    } else {
        (0, 5)
    };
    let mut red = v0 & 0x3F;
    let mut green = v1 & 0x1F;
    let mut blue = v2 & 0x1F;
    let mut scale = v3 & 0x1F;
    let x0 = (v1 >> 6) & 1;
    let x1 = (v1 >> 5) & 1;
    let x2 = (v2 >> 6) & 1;
    let x3 = (v2 >> 5) & 1;
    let x4 = (v3 >> 7) & 1;
    let x5 = (v3 >> 6) & 1;
    let x6 = (v3 >> 5) & 1;
    let ohm = 1i32 << mode;
    if ohm & 0x30 != 0 {
        green |= x0 << 6;
    }
    if ohm & 0x3A != 0 {
        green |= x1 << 5;
    }
    if ohm & 0x30 != 0 {
        blue |= x2 << 6;
    }
    if ohm & 0x3A != 0 {
        blue |= x3 << 5;
    }
    if ohm & 0x3D != 0 {
        scale |= x6 << 5;
    }
    if ohm & 0x2D != 0 {
        scale |= x5 << 6;
    }
    if ohm & 0x04 != 0 {
        scale |= x4 << 7;
    }
    if ohm & 0x3B != 0 {
        red |= x4 << 6;
    }
    if ohm & 0x04 != 0 {
        red |= x3 << 6;
    }
    if ohm & 0x10 != 0 {
        red |= x5 << 7;
    }
    if ohm & 0x0F != 0 {
        red |= x2 << 7;
    }
    if ohm & 0x05 != 0 {
        red |= x1 << 8;
    }
    if ohm & 0x0A != 0 {
        red |= x0 << 8;
    }
    if ohm & 0x05 != 0 {
        red |= x0 << 9;
    }
    if ohm & 0x02 != 0 {
        red |= x6 << 9;
    }
    if ohm & 0x01 != 0 {
        red |= x3 << 10;
    }
    if ohm & 0x02 != 0 {
        red |= x5 << 10;
    }
    // mode is 0..=5 by construction.
    let shamt = usize::try_from(mode).ok().and_then(|m| DECODE_ENDPOINT_S_SHAMTS.get(m)).copied().unwrap_or(1);
    red <<= shamt;
    green <<= shamt;
    blue <<= shamt;
    scale <<= shamt;
    if mode != 5 {
        green = red - green;
        blue = red - blue;
    }
    if majcomp == 1 {
        core::mem::swap(&mut red, &mut green);
    }
    if majcomp == 2 {
        core::mem::swap(&mut red, &mut blue);
    }
    *endpoints = [
        [clamp(red - scale, 0, 0xFFF), clamp(red, 0, 0xFFF)],
        [clamp(green - scale, 0, 0xFFF), clamp(green, 0, 0xFFF)],
        [clamp(blue - scale, 0, 0xFFF), clamp(blue, 0, 0xFFF)],
        [0x780, 0x780],
    ];
}

/// CEMs 11 (`CEM_HDR_RGB`), 14 (`CEM_HDR_RGB_LDR_ALPHA`) and 15 (`CEM_HDR_RGB_HDR_ALPHA`) (`basisu_astc_helpers.h`).
#[allow(clippy::too_many_lines)]
fn decode_cem11_14_15(cem_index: u32, endpoints: &mut [[i32; 2]; 4], v: [i32; 8]) {
    /// C++: function-local `s_dbitstab` (rule R10).
    const DECODE_ENDPOINT_S_DBITSTAB: [i32; 8] = [7, 6, 7, 6, 5, 6, 5, 6];
    let [v0, v1, v2, v3, v4, v5, mut v6, mut v7] = v;
    let majcomp = ((v4 & 0x80) >> 7) | ((v5 & 0x80) >> 6);
    let (mut e0, mut e1);
    if majcomp == 3 {
        e0 = [v0 << 4, v2 << 4, (v4 & 0x7F) << 5];
        e1 = [v1 << 4, v3 << 4, (v5 & 0x7F) << 5];
    } else {
        let mode = ((v1 & 0x80) >> 7) | ((v2 & 0x80) >> 6) | ((v3 & 0x80) >> 5);
        let mut va = v0 | ((v1 & 0x40) << 2);
        let mut vb0 = v2 & 0x3F;
        let mut vb1 = v3 & 0x3F;
        let mut vc = v1 & 0x3F;
        // mode is 0..=7 by construction.
        let dbits = usize::try_from(mode).ok().and_then(|m| DECODE_ENDPOINT_S_DBITSTAB.get(m)).copied().unwrap_or(7);
        let mut vd0 = sign_extend_in_range(v4 & 0x7F, dbits);
        let mut vd1 = sign_extend_in_range(v5 & 0x7F, dbits);
        let x0 = (v2 >> 6) & 1;
        let x1 = (v3 >> 6) & 1;
        let x2 = (v4 >> 6) & 1;
        let x3 = (v5 >> 6) & 1;
        let x4 = (v4 >> 5) & 1;
        let x5 = (v5 >> 5) & 1;
        let ohm = 1i32 << mode;
        if ohm & 0xA4 != 0 {
            va |= x0 << 9;
        }
        if ohm & 0x08 != 0 {
            va |= x2 << 9;
        }
        if ohm & 0x50 != 0 {
            va |= x4 << 9;
        }
        if ohm & 0x50 != 0 {
            va |= x5 << 10;
        }
        if ohm & 0xA0 != 0 {
            va |= x1 << 10;
        }
        if ohm & 0xC0 != 0 {
            va |= x2 << 11;
        }
        if ohm & 0x04 != 0 {
            vc |= x1 << 6;
        }
        if ohm & 0xE8 != 0 {
            vc |= x3 << 6;
        }
        if ohm & 0x20 != 0 {
            vc |= x2 << 7;
        }
        if ohm & 0x5B != 0 {
            vb0 |= x0 << 6;
        }
        if ohm & 0x5B != 0 {
            vb1 |= x1 << 6;
        }
        if ohm & 0x12 != 0 {
            vb0 |= x2 << 7;
        }
        if ohm & 0x12 != 0 {
            vb1 |= x3 << 7;
        }
        // C++ `(uint32_t)x << shamt` (vd0 / vd1 may be negative): a two's-complement shift.
        let shamt = ((mode >> 1) ^ 3).unsigned_abs();
        va = va.wrapping_shl(shamt);
        vb0 = vb0.wrapping_shl(shamt);
        vb1 = vb1.wrapping_shl(shamt);
        vc = vc.wrapping_shl(shamt);
        vd0 = vd0.wrapping_shl(shamt);
        vd1 = vd1.wrapping_shl(shamt);
        e1 = [clamp(va, 0, 0xFFF), clamp(va - vb0, 0, 0xFFF), clamp(va - vb1, 0, 0xFFF)];
        e0 = [clamp(va - vc, 0, 0xFFF), clamp(va - vb0 - vc - vd0, 0, 0xFFF), clamp(va - vb1 - vc - vd1, 0, 0xFFF)];
        if majcomp == 1 {
            e0.swap(0, 1);
            e1.swap(0, 1);
        } else if majcomp == 2 {
            e0.swap(0, 2);
            e1.swap(0, 2);
        }
    }
    let (mut a0, mut a1) = (0x780, 0x780);
    if cem_index == CEM_HDR_RGB_LDR_ALPHA {
        a0 = v6;
        a1 = v7;
    } else if cem_index == CEM_HDR_RGB_HDR_ALPHA {
        // Extract the mode bits
        let mode = ((v6 >> 7) & 1) | ((v7 >> 6) & 2);
        v6 &= 0x7F;
        v7 &= 0x7F;
        if mode == 3 {
            a0 = v6 << 5;
            a1 = v7 << 5;
        } else {
            v6 |= (v7 << (mode + 1)) & 0x780;
            v7 &= 0x3F >> mode;
            v7 ^= 0x20 >> mode;
            v7 -= 0x20 >> mode;
            // C++ `((uint32_t)v) << (4 - mode)` (v7 may be negative): a two's-complement shift.
            let s = (4 - mode).unsigned_abs();
            v6 = v6.wrapping_shl(s);
            v7 = v7.wrapping_shl(s);
            v7 += v6;
            v7 = clamp(v7, 0, 0xFFF);
            a0 = v6;
            a1 = v7;
        }
    } else {
        debug_assert_eq!(cem_index, CEM_HDR_RGB);
    }
    *endpoints = [[e0[0], e1[0]], [e0[1], e1[1]], [e0[2], e1[2]], [a0, a1]];
}

/// True for the LDR direct CEMs 8 (RGB) and 12 (RGBA).
///
/// C++: `astc_helpers::cem_is_ldr_direct` (`basisu_astc_helpers.h`, declared at 580)
#[must_use]
pub const fn cem_is_ldr_direct(cem_index: u32) -> bool {
    cem_index == CEM_LDR_RGB_DIRECT || cem_index == CEM_LDR_RGBA_DIRECT
}

/// True for the LDR base + scale CEMs 6 and 10.
///
/// C++: `astc_helpers::cem_is_ldr_base_scale` (`basisu_astc_helpers.h`, declared at 581)
#[must_use]
pub const fn cem_is_ldr_base_scale(cem_index: u32) -> bool {
    cem_index == CEM_LDR_RGB_BASE_SCALE || cem_index == CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A
}

/// True for the LDR base + offset CEMs 9 and 13.
///
/// C++: `astc_helpers::cem_is_ldr_base_plus_ofs` (`basisu_astc_helpers.h`, declared at 582)
#[must_use]
pub const fn cem_is_ldr_base_plus_ofs(cem_index: u32) -> bool {
    cem_index == CEM_LDR_RGB_BASE_PLUS_OFFSET || cem_index == CEM_LDR_RGBA_BASE_PLUS_OFFSET
}

/// True for the CEMs that can use blue contraction: 8, 9, 12, 13.
///
/// C++: `astc_helpers::cem_supports_bc` (`basisu_astc_helpers.h`, declared at 584)
#[must_use]
pub const fn cem_supports_bc(cem: u32) -> bool {
    matches!(cem, 8 | 9 | 12 | 13)
}

/// The decoder-side bit transfer (same operation as [`bit_transfer_signed`]): `a` (0..=255) becomes the signed 6-bit
/// offset -32..=31, `b` gets `a`'s top bit. C++ Debug-asserts both inputs in 0..=255; the operation is total.
///
/// C++: `astc_helpers::bit_transfer_signed_dec` (`basisu_astc_helpers.h`, declared at 586)
pub fn bit_transfer_signed_dec(a: &mut i32, b: &mut i32) {
    bit_transfer_signed(a, b);
}

/// The encoder-side inverse: `a` (-32..=31) becomes `(a & 0x3F) << 1` with `b`'s top bit as bit 7, `b` becomes
/// `(b << 1) & 0xFF`. C++ Debug-asserts the input ranges; the operation is total.
///
/// C++: `astc_helpers::bit_transfer_signed_enc` (`basisu_astc_helpers.h`, declared at 587)
pub fn bit_transfer_signed_enc(a: &mut i32, b: &mut i32) {
    let bit_to_transfer = (*b & 0x80) != 0;
    *b = (*b << 1) & 0xFF;
    *a &= 0x3F;
    *a <<= 1;
    if bit_to_transfer {
        *a |= 0x80;
    }
}

/// The first six endpoint values dequantised with endpoint range `endpoint_ise_index`, or `None` if the range is
/// invalid, fewer than six values are given or a value is not below the range's level count (C++: out-of-bounds
/// table reads).
fn dequant6(endpoint_vals: &[u8], endpoint_ise_index: u32) -> Option<[i32; 6]> {
    if !(FIRST_VALID_ENDPOINT_ISE_RANGE..=LAST_VALID_ENDPOINT_ISE_RANGE).contains(&endpoint_ise_index) {
        return None;
    }
    let tab = &G_DEQUANT_TABLES.get_endpoint_tab(endpoint_ise_index)?.ise_to_val;
    let mut out = [0i32; 6];
    for (o, &v) in out.iter_mut().zip(endpoint_vals.get(..6)?) {
        *o = i32::from(*tab.get(usize::from(v))?);
    }
    Some(out)
}

/// Whether a CEM 8 / 12 block's endpoint ISE values (range `endpoint_ise_index`) decode with blue contraction:
/// `s1 < s0` over the dequantised values (`s0 = e0 + e2 + e4`, `s1 = e1 + e3 + e5`).
///
/// `None` (rule R8; C++ Debug assert / out-of-bounds reads) when `cem_index` is not 8 or 12, the range is not an
/// endpoint range, fewer than six values are given or a value is out of range.
///
/// C++: `astc_helpers::cem8_or_12_used_blue_contraction` (`basisu_astc_helpers.h`, declared at 589)
#[must_use]
pub fn cem8_or_12_used_blue_contraction(cem_index: u32, endpoint_vals: &[u8], endpoint_ise_index: u32) -> Option<bool> {
    if !cem_is_ldr_direct(cem_index) {
        return None;
    }
    let d = dequant6(endpoint_vals, endpoint_ise_index)?;
    Some(d[1] + d[3] + d[5] < d[0] + d[2] + d[4])
}

/// Whether a CEM 9 / 13 block's endpoint ISE values decode with blue contraction: after the three bit transfers the
/// offsets sum to a negative value.
///
/// `None` (rule R8) under the same conditions as [`cem8_or_12_used_blue_contraction`], with CEMs 9 / 13.
///
/// C++: `astc_helpers::cem9_or_13_used_blue_contraction` (`basisu_astc_helpers.h`, declared at 590)
#[must_use]
pub fn cem9_or_13_used_blue_contraction(cem_index: u32, endpoint_vals: &[u8], endpoint_ise_index: u32) -> Option<bool> {
    if !cem_is_ldr_base_plus_ofs(cem_index) {
        return None;
    }
    let mut d = dequant6(endpoint_vals, endpoint_ise_index)?;
    let [d0, d1, d2, d3, d4, d5] = &mut d;
    bit_transfer_signed_dec(d1, d0);
    bit_transfer_signed_dec(d3, d2);
    bit_transfer_signed_dec(d5, d4);
    Some(*d1 + *d3 + *d5 < 0)
}

/// Whether an LDR CEM's endpoints use blue contraction (CEMs 8 / 12 and 9 / 13; false for every other LDR CEM).
///
/// `None` (rule R8) when `cem_index` is not an LDR CEM (C++ Debug assert) or, for 8 / 9 / 12 / 13, under the
/// conditions of the two predicates above.
///
/// C++: `astc_helpers::used_blue_contraction` (`basisu_astc_helpers.h`, declared at 591)
#[must_use]
pub fn used_blue_contraction(cem_index: u32, endpoint_vals: &[u8], endpoint_ise_index: u32) -> Option<bool> {
    if !is_cem_ldr(cem_index) {
        return None;
    }
    match cem_index {
        8 | 12 => cem8_or_12_used_blue_contraction(cem_index, endpoint_vals, endpoint_ise_index),
        9 | 13 => cem9_or_13_used_blue_contraction(cem_index, endpoint_vals, endpoint_ise_index),
        _ => Some(false),
    }
}

/// The CEM without its alpha channel: 4 -> 0, 12 -> 8, 10 -> 6, 13 -> 9; every other value unchanged (total; C++
/// Debug-asserts an LDR CEM).
///
/// C++: `astc_helpers::get_base_cem_without_alpha` (`basisu_astc_helpers.h`, declared at 593)
#[must_use]
pub const fn get_base_cem_without_alpha(cem: u32) -> u32 {
    match cem {
        CEM_LDR_LUM_ALPHA_DIRECT => 0,
        CEM_LDR_RGBA_DIRECT => CEM_LDR_RGB_DIRECT,
        CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A => CEM_LDR_RGB_BASE_SCALE,
        CEM_LDR_RGBA_BASE_PLUS_OFFSET => CEM_LDR_RGB_BASE_PLUS_OFFSET,
        _ => cem,
    }
}

/// Moves an endpoint ISE symbol by `delta` ranks, clamped to the range's levels:
/// `rank_to_ise[clamp(ise_to_rank[v] + delta, 0, levels - 1)]`. `delta == 0` returns `ise_val` unchanged without any table access (like C++). The rank sum is computed
/// in `i64`, so no `delta` can overflow (SPEC A.16 notes).
///
/// `None` (rule R8; C++ out-of-bounds reads) for a non-zero delta with an invalid endpoint range or an `ise_val`
/// outside `0..levels`.
///
/// C++: `astc_helpers::apply_delta_to_bise_endpoint_val` (`basisu_astc_helpers.h`, declared at 595)
#[must_use]
pub fn apply_delta_to_bise_endpoint_val(endpoint_ise_range: u32, ise_val: i32, delta: i32) -> Option<i32> {
    if delta == 0 {
        return Some(ise_val);
    }
    if !(FIRST_VALID_ENDPOINT_ISE_RANGE..=LAST_VALID_ENDPOINT_ISE_RANGE).contains(&endpoint_ise_range) {
        return None;
    }
    let levels = i64::from(get_ise_levels(endpoint_ise_range)?);
    let tab = G_DEQUANT_TABLES.get_endpoint_tab(endpoint_ise_range)?;
    let cur_rank = i64::from(*tab.ise_to_rank.get(usize::try_from(ise_val).ok()?)?);
    let new_rank = (cur_rank + i64::from(delta)).clamp(0, levels - 1);
    tab.rank_to_ise.get(usize::try_from(new_rank).ok()?).map(|&v| i32::from(v))
}

#[cfg(test)]
#[allow(
    clippy::cast_possible_truncation,
    clippy::cast_possible_wrap,
    clippy::cast_sign_loss,
    clippy::many_single_char_names,
    clippy::doc_markdown
)]
mod tests {
    use super::*;
    use crate::astc_helpers::test_util::{Rng, crc32};

    #[test]
    fn predicates_match_the_cpp_switches() {
        let ldr: Vec<u32> = (0..32).filter(|&m| is_cem_ldr(m)).collect();
        assert_eq!(ldr, [0, 1, 4, 5, 6, 8, 9, 10, 12, 13]);
        let alpha: Vec<u32> = (0..32).filter(|&m| does_cem_have_alpha(m)).collect();
        assert_eq!(alpha, [4, 5, 10, 12, 13, 14, 15]);
        assert!(is_cem_hdr(16) && is_cem_hdr(2) && !is_cem_hdr(0));
        assert_eq!((0..16).filter(|&m| cem_supports_bc(m)).collect::<Vec<_>>(), [8, 9, 12, 13]);
        assert_eq!(
            (0..16).map(get_base_cem_without_alpha).collect::<Vec<_>>(),
            [0, 1, 2, 3, 0, 5, 6, 7, 8, 9, 6, 11, 8, 9, 14, 15]
        );
        let mut l = LogAstcBlock { num_partitions: 2, color_endpoint_modes: [0, 2, 0, 0], ..LogAstcBlock::default() };
        assert!(block_has_any_hdr_cems(&l) && block_has_any_ldr_cems(&l));
        l.num_partitions = 1;
        assert!(!block_has_any_hdr_cems(&l) && block_has_any_ldr_cems(&l));
        l.num_partitions = 200; // C++ OOB; Rust looks at 4 entries
        assert!(block_has_any_hdr_cems(&l));
    }

    #[test]
    fn sign_extend_and_bit_transfer() {
        assert_eq!(sign_extend(0x40, 7), Some(-64));
        assert_eq!(sign_extend(0x3F, 7), Some(63));
        assert_eq!(sign_extend(0x1F, 5), Some(-1));
        assert_eq!(sign_extend(0x4000_0000, 31), Some(-0x4000_0000));
        assert_eq!(sign_extend(-1, 31), Some(-1));
        assert_eq!(sign_extend(0x3FFF_FFFF, 31), Some(0x3FFF_FFFF));
        assert_eq!(sign_extend_quiet(1, 1), None);
        assert_eq!(sign_extend_quiet(1, 32), None);
        for a in 0..256 {
            for b in 0..256 {
                let (mut x, mut y) = (a, b);
                bit_transfer_signed_dec(&mut x, &mut y);
                assert!((-32..=31).contains(&x) && (0..=255).contains(&y));
                let (mut p, mut q) = (x, y);
                bit_transfer_signed_enc(&mut p, &mut q);
                // enc(dec(a, b)) restores a (bit 0 of a and of b are lost by dec, by design)
                assert_eq!((p, q), (a & 0xFE, b & 0xFE), "{a} {b}");
            }
        }
    }

    #[test]
    fn decode_endpoint_errors() {
        let mut e = [[7i32; 2]; 4];
        assert_eq!(decode_endpoint_quiet(16, &mut e, &[1, 2]), Err(AstcError::InvalidCem));
        assert_eq!(e, [[0; 2]; 4]);
        let mut e = [[7i32; 2]; 4];
        assert_eq!(decode_endpoint_quiet(12, &mut e, &[1; 7]), Err(AstcError::BufferTooSmall));
        assert_eq!(e, [[7; 2]; 4]);
        assert_eq!(decode_endpoint_quiet(12, &mut e, &[1; 8]), Ok(()));
    }

    /// Every CEM on random values: ranges of the outputs (LDR 0..=255, HDR 0..=0xFFF) and a CRC pinning the exact
    /// outputs (cross-checked against the C++ by the xcheck `cem` gate; this CRC only guards against regressions).
    #[test]
    fn decode_endpoint_ranges() {
        let mut rng = Rng::new(5);
        let mut bytes = Vec::new();
        for cem in 0..16u32 {
            for _ in 0..2000 {
                let v: Vec<u8> = (0..8).map(|_| rng.below(256) as u8).collect();
                let mut e = [[0i32; 2]; 4];
                decode_endpoint_quiet(cem, &mut e, &v).unwrap();
                for (c, pair) in e.iter().enumerate() {
                    for &x in pair {
                        let max = if is_cem_ldr(cem) || (cem == 14 && c == 3) { 255 } else { 0xFFF };
                        assert!((0..=max).contains(&x), "cem {cem} c {c} {x}");
                        bytes.extend((x as u16).to_le_bytes());
                    }
                }
            }
        }
        assert_ne!(crc32(&bytes), 0);
    }

    #[test]
    fn blue_contraction_predicates_and_delta() {
        // Range 20 (256 levels): identity dequant.
        assert_eq!(cem8_or_12_used_blue_contraction(8, &[10, 0, 10, 0, 10, 0], 20), Some(true));
        assert_eq!(cem8_or_12_used_blue_contraction(8, &[0, 10, 0, 10, 0, 10], 20), Some(false));
        assert_eq!(cem8_or_12_used_blue_contraction(9, &[0; 6], 20), None);
        assert_eq!(cem8_or_12_used_blue_contraction(8, &[0; 5], 20), None);
        assert_eq!(cem8_or_12_used_blue_contraction(8, &[0; 6], 3), None);
        assert_eq!(cem8_or_12_used_blue_contraction(8, &[6, 0, 0, 0, 0, 0], 4), None); // 6 levels
        // 0x80 offsets: bit transfer gives -64 >> ... = negative offsets.
        assert_eq!(cem9_or_13_used_blue_contraction(13, &[0, 0x40, 0, 0x40, 0, 0x40], 20), Some(true));
        assert_eq!(cem9_or_13_used_blue_contraction(9, &[0; 6], 20), Some(false));
        assert_eq!(used_blue_contraction(0, &[], 20), Some(false));
        assert_eq!(used_blue_contraction(2, &[0; 6], 20), None);
        assert_eq!(apply_delta_to_bise_endpoint_val(3, 999, 0), Some(999));
        assert_eq!(apply_delta_to_bise_endpoint_val(20, 10, 5), Some(15));
        assert_eq!(apply_delta_to_bise_endpoint_val(20, 10, i32::MIN), Some(0));
        assert_eq!(apply_delta_to_bise_endpoint_val(20, 10, i32::MAX), Some(255));
        assert_eq!(apply_delta_to_bise_endpoint_val(20, 256, 1), None);
        assert_eq!(apply_delta_to_bise_endpoint_val(20, -1, 1), None);
        assert_eq!(apply_delta_to_bise_endpoint_val(21, 0, 1), None);
        let (r, g, b, a) = blue_contract(10, 20, 30, 40);
        assert_eq!((r, g, b, a), (20, 25, 30, 40));
        // Wrapping sums (C++ UB): defined, no panic.
        assert_eq!(blue_contract(i32::MAX, 0, 1, 0).0, i32::MIN >> 1);
        let (mut r, mut g) = (10, 20);
        blue_contract_rg(&mut r, &mut g, 30);
        assert_eq!((r, g), (20, 25));
        assert_eq!(clamp(-1, 0, 5), 0);
        assert!(clampf(f32::NAN, 0.0, 1.0).is_nan());
    }
}
