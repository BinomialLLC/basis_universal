// bc7f/common.rs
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

//! The shared `bc7f` encoder helpers (C++ namespace `bc7f` of `transcoder/basisu_transcoder.cpp`, TC):
//!
//! * `basisu_transcoder.cpp`: constants, `popcount32`, `fast_roundf_pos_int`, `fast_floorf_int`, the endpoint (de)quantizers
//!   `from_N` / `to_N`, and the `init()` tables (computed once on first use, [`init`] forces them).
//! * `basisu_transcoder.cpp`: the least squares endpoint solvers `compute_least_squares_endpoints_1D/3D/4D`.
//! * `basisu_transcoder.cpp`: the three `bc7_sse` overloads and every scalar `eval_weights_*` / `eval_weights_*_sse`.
//! * `basisu_transcoder.cpp`: `analytical_quant_est_sse` (both overloads), `estimate_slam_to_line_sse_3D/4D`, `calc_sse`.
//!
//! `fast_roundf_int` (`basisu_transcoder.cpp`) lives in [`super::pack`] (one copy; `use super::pack::fast_roundf_int`).
//!
//! PORTING NOTE (overloads: C++ overload -> Rust name):
//!
//! | C++ (TC line)                                   | Rust                    |
//! |-------------------------------------------------|-------------------------|
//! | `uint32_t from_7(uint32_t v)` (36929)           | [`from_7`]              |
//! | `uint32_t from_7(uint32_t v, uint32_t p)` (36935) | [`from_7_p`]          |
//! | `int to_7(int c8, int pbit)` (36941)            | [`to_7_pbit`]           |
//! | `int to_7(int c8)` (36948)                      | [`to_7`]                |
//! | `int to_7(float c, int pbit)` (36954)           | [`to_7_f`]              |
//! | `int to_7_clamp(float c, int pbit)` (36960)     | [`to_7_clamp`]          |
//! | `int to_5(int c8)` (36965)                      | [`to_5`]                |
//! | `int to_5_clamp(float c)` (36971)               | [`to_5_clamp`]          |
//! | `int to_6(int c8)` (36976)                      | [`to_6`]                |
//! | `int to_6(int c8, int pbit)` (36982)            | [`to_6_pbit`]           |
//! | `int to_6_clamp(float c, int pbit)` (37007)     | [`to_6_clamp`]          |
//! | `uint32_t from_6(uint32_t v, uint32_t p)` (37012) | [`from_6_p`]          |
//! | `uint32_t from_4(uint32_t v, uint32_t p)` (37020) | [`from_4`] (no overload) |
//! | `uint32_t from_5(uint32_t v)` (37028)           | [`from_5`]              |
//! | `uint32_t from_5(uint32_t v, uint32_t p)` (37035) | [`from_5_p`]          |
//! | `uint32_t from_6(uint32_t v)` (37043)           | [`from_6`]              |
//! | `int to_5(int c8, int pbit)` (37050)            | [`to_5_pbit`]           |
//! | `int to_5(float c, int pbit)` (37076, `#if 0`)  | not ported (not compiled) |
//! | `int to_5_clamp(float c, uint32_t pbit)` (37083) | [`to_5_clamp_pbit`]    |
//! | `bc7_sse(pr, lr, dr, w)` (38268)                | [`bc7_sse_1`]           |
//! | `bc7_sse(pr..pb, lr..lb, dr..db, w)` (38279)    | [`bc7_sse_3`]           |
//! | `bc7_sse(pr..pa, lr..la, dr..da, w)` (38292)    | [`bc7_sse_4`]           |
//! | `analytical_quant_est_sse(e, w, num_chans, spans[4], span_weights[4], scale, n)` (40631) | [`analytical_quant_est_sse`] |
//! | `analytical_quant_est_sse(e, w, span, span_weight, scale, n)` (40659) | [`analytical_quant_est_sse_1`] |
//! | `compute_least_squares_endpoints_1D/3D/4D`      | `compute_least_squares_endpoints_1d/_3d/_4d` |
//! | `estimate_slam_to_line_sse_3D/4D`               | `estimate_slam_to_line_sse_3d/_4d` |
//!
//! Callers convert argument types the way the C++ implicit conversions do: e.g. `to_7(pPixels[i].r, pbit)` with a
//! `uint32_t pbit` is `to_7_pbit(i32::from(pixels[i][0]), pbit as i32)`; `from_5(lr)` with `int lr` is
//! `from_5(lr as u32) as i32`. The C++ default argument `pOrtho_ratio = nullptr` is passed explicitly as `None`.
//!
//! The `init()` tables (C++ file statics filled by `bc7f::init()`) are the accessors [`g_bc7_2bit_ls_tab`],
//! [`g_bc7_3bit_ls_tab`], [`g_bc7_4bit_ls_tab`], [`g_bc7_part2_bitmasks`] and [`g_part3_bitmasks`] (computed on first
//! use with the C++ algorithm, `OnceLock`).
//!
//! Integer ranges: every `eval_weights_*` function dequantizes its endpoints with `from_N`, whose (debug-asserted,
//! like the C++ `BASIST_ASSERT`) contract keeps every endpoint in 0..=255. Then every `int` product / sum below is
//! bounded by 4 * 255 * 255 * 2 (dot products, `sofs`) or 64 * 255 (interpolation): no `i32` overflow, and the `u32`
//! SSE accumulators are bounded by 16 * 4 * 255^2 < 2^23. The float -> int selector conversions are bounded too:
//! `|dot * f| <= 4 * 255^2 * 15` when the denominator is >= 1, and the dot product is exactly 0 when the denominator is
//! the `.00000125f` epsilon (all deltas 0); the alpha-only paths give at most `255 * 7 / .00000125 ~= 1.43e9 < 2^31`.

// The C++ is `int` / `uint32_t` / `(uint8_t)` / `(int)` / `(float)` casts on values proven in range (see above); the
// loops mirror the C++ index loops; the eval functions mirror the C++ parameter lists (up to 13 scalars);
// `manual_midpoint` keeps the exact C++ `(a + b) * 0.5f` / `(a + b) >> 1` arithmetic.
#![allow(
    clippy::cast_possible_truncation,
    clippy::cast_lossless,
    clippy::cast_possible_wrap,
    clippy::cast_sign_loss,
    clippy::cast_precision_loss,
    clippy::needless_range_loop,
    clippy::too_many_arguments,
    clippy::many_single_char_names,
    clippy::manual_midpoint
)]

use std::sync::OnceLock;

use super::pack::fast_roundf_int;
use crate::tables::{
    Bc7Block, ColorRgba, G_BC7_PARTITION2, G_BC7_PARTITION3, G_BC7_WEIGHTS2, G_BC7_WEIGHTS3, G_BC7_WEIGHTS4,
};

/// C++ `vec4F` (`basisu::vec<4, float>`): `.set(a, b, c, d)` is `[a, b, c, d]`, `v[i]` is `v[i]`.
pub type Vec4F = [f32; 4];

/// C++ `bc7f::MAX_PATTERNS2_TO_CHECK` (`basisu_transcoder.cpp`).
pub const MAX_PATTERNS2_TO_CHECK: u32 = 64;
/// C++ `bc7f::MAX_PATTERNS3_TO_CHECK` (`basisu_transcoder.cpp`).
pub const MAX_PATTERNS3_TO_CHECK: u32 = 64;

/// C++ `bc7f::UNIQUE_PBIT_DISCOUNT` (`basisu_transcoder.cpp`).
pub const UNIQUE_PBIT_DISCOUNT: f32 = 0.85;
/// C++ `bc7f::SHARED_PBIT_DISCOUNT` (`basisu_transcoder.cpp`).
pub const SHARED_PBIT_DISCOUNT: f32 = 0.95;

/// C++ `basisu::SMALL_FLOAT_VAL` (`basisu.h`).
pub const SMALL_FLOAT_VAL: f32 = 0.000_012_5;

/// C++ `basisu::clamp<int>` (`(v < lo) ? lo : ((v > hi) ? hi : v)`).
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

/// C++ `basisu::maximum<float>(a, b)` (`(a > b) ? a : b`).
#[inline]
fn maximumf2(a: f32, b: f32) -> f32 {
    if a > b { a } else { b }
}

/// C++ `basisu::maximum<float>(a, b, c)` = `maximum(maximum(a, b), c)`.
#[inline]
fn maximumf3(a: f32, b: f32, c: f32) -> f32 {
    maximumf2(maximumf2(a, b), c)
}

/// C++ `basisu::maximum<float>(a, b, c, d)` = `maximum(maximum(maximum(a, b), c), d)`.
#[inline]
fn maximumf4(a: f32, b: f32, c: f32, d: f32) -> f32 {
    maximumf2(maximumf2(maximumf2(a, b), c), d)
}

/// C++ `basisu::clamp<float>` (`(v < lo) ? lo : ((v > hi) ? hi : v)`; a NaN passes through, like the C++).
#[inline]
fn clampf(value: f32, low: f32, high: f32) -> f32 {
    if value < low {
        low
    } else if value > high {
        high
    } else {
        value
    }
}

// C++ BASISU_BC7F_PERF_STATS globals (`g_total_*`, basisu_transcoder.cpp) are compiled out (= 0): not ported.

/// C++ `bc7f::popcount32` (`basisu_transcoder.cpp`).
#[inline]
#[must_use]
pub fn popcount32(x: u32) -> i32 {
    x.count_ones() as i32
}

/// C++ `bc7f::fast_roundf_pos_int` (`basisu_transcoder.cpp`).
///
/// PORTING NOTE: `as i32` saturates (NaN -> 0) where the C++ `(int)` cast is UB; equal for every in-range value.
#[inline]
#[must_use]
pub fn fast_roundf_pos_int(x: f32) -> i32 {
    debug_assert!(x >= 0.0);
    (x + 0.5) as i32
}

/// C++ `bc7f::fast_floorf_int` (`basisu_transcoder.cpp`).
///
/// PORTING NOTE: `as i32` saturates where the C++ `(int)` cast is UB (|x| >= 2^31), and the `xi - 1` is
/// `wrapping_sub` (only reachable for `x < -2^31`, C++ UB); equal for every in-range value.
#[inline]
#[must_use]
pub fn fast_floorf_int(x: f32) -> i32 {
    let xi = x as i32; // Truncate towards zero
    #[allow(clippy::float_cmp)] // the C++ exact compare
    if (x < 0.0) && (x != xi as f32) { xi.wrapping_sub(1) } else { xi }
}

/// C++ `bc7f::from_7(uint32_t v)` (`basisu_transcoder.cpp`): 7-bit -> 8-bit by bit replication.
#[inline]
#[must_use]
pub fn from_7(v: u32) -> u32 {
    debug_assert!(v < 128);
    (v << 1) | (v >> 6)
}

/// C++ `bc7f::from_7(uint32_t v, uint32_t p)` (`basisu_transcoder.cpp`): 7-bit + p-bit -> 8-bit.
#[inline]
#[must_use]
pub fn from_7_p(v: u32, p: u32) -> u32 {
    debug_assert!((v < 128) && (p <= 1));
    (v << 1) | p
}

/// C++ `bc7f::to_7(int c8, int pbit)` (`basisu_transcoder.cpp`).
///
/// The C++ does this in `uint32_t` (wrapping): `wrapping_add` here.
#[inline]
#[must_use]
pub fn to_7_pbit(c8: i32, pbit: i32) -> i32 {
    debug_assert!((0..=255).contains(&c8) && (0..=1).contains(&pbit));
    let e = (c8 as u32).wrapping_add((pbit ^ 1) as u32) >> 1;
    (if 127 < e { 127 } else { e }) as i32
}

/// C++ `bc7f::to_7(int c8)` (`basisu_transcoder.cpp`).
#[inline]
#[must_use]
pub fn to_7(c8: i32) -> i32 {
    debug_assert!((0..=255).contains(&c8));
    (c8 * 127 + 127) / 255
}

/// C++ `bc7f::to_7(float c, int pbit)` (direct quantization to `(2*q + pbit)` grid without intermediate integer
/// rounding).
#[inline]
#[must_use]
pub fn to_7_f(c: f32, pbit: i32) -> i32 {
    debug_assert!((0.0..=255.0).contains(&c) && (0..=1).contains(&pbit));
    let q = ((c + (1 - pbit) as f32) * 0.5f32) as i32;
    if q > 127 { 127 } else { q }
}

/// C++ `bc7f::to_7_clamp(float c, int pbit)`.
#[inline]
#[must_use]
pub fn to_7_clamp(c: f32, pbit: i32) -> i32 {
    debug_assert!((0..=1).contains(&pbit));
    let cc = clampf(c, 0.0f32, 255.0f32);
    let q = ((cc + (1 - pbit) as f32) * 0.5f32) as i32;
    if q > 127 { 127 } else { q }
}

/// C++ `bc7f::fast_opt_q7_int_rgb`: exact 7+1 p-bit & endpoint quantization for integer RGB (3-op bitwise majority).
#[inline]
pub fn fast_opt_q7_int_rgb(c: &ColorRgba, qr: &mut i32, qg: &mut i32, qb: &mut i32, p: &mut i32) {
    let pv = i32::from(((c[0] & c[1]) | (c[1] & c[2]) | (c[0] & c[2])) & 1);
    *p = pv;
    let add = (pv ^ 1) as u32;
    let r = (u32::from(c[0]) + add) >> 1;
    let g = (u32::from(c[1]) + add) >> 1;
    let b = (u32::from(c[2]) + add) >> 1;
    *qr = (if 127 < r { 127 } else { r }) as i32;
    *qg = (if 127 < g { 127 } else { g }) as i32;
    *qb = (if 127 < b { 127 } else { b }) as i32;
}

/// C++ `bc7f::fast_opt_q7_int_rgba`: exact 7+1 p-bit & endpoint quantization for integer RGBA.
#[inline]
pub fn fast_opt_q7_int_rgba(c: &ColorRgba, qr: &mut i32, qg: &mut i32, qb: &mut i32, qa: &mut i32, p: &mut i32) {
    let s = i32::from(c[0] & 1) + i32::from(c[1] & 1) + i32::from(c[2] & 1) + i32::from(c[3] & 1);
    let pv = i32::from((s > 2) || ((s == 2) && (c[3] >= 128)));
    *p = pv;
    let add = (pv ^ 1) as u32;
    let r = (u32::from(c[0]) + add) >> 1;
    let g = (u32::from(c[1]) + add) >> 1;
    let b = (u32::from(c[2]) + add) >> 1;
    let a = (u32::from(c[3]) + add) >> 1;
    *qr = (if 127 < r { 127 } else { r }) as i32;
    *qg = (if 127 < g { 127 } else { g }) as i32;
    *qb = (if 127 < b { 127 } else { b }) as i32;
    *qa = (if 127 < a { 127 } else { a }) as i32;
}

/// C++ `bc7f::fast_opt_q7_flt_rgba`: exact 7+1 p-bit & endpoint quantization for float RGBA.
#[inline]
#[allow(clippy::float_cmp)] // exact C++ `d0 == 2.0f` tie-break
pub fn fast_opt_q7_flt_rgba(
    r: f32,
    g: f32,
    b: f32,
    a: f32,
    qr: &mut i32,
    qg: &mut i32,
    qb: &mut i32,
    qa: &mut i32,
    p: &mut i32,
) {
    let cr = clampf(r, 0.0f32, 255.0f32);
    let cg = clampf(g, 0.0f32, 255.0f32);
    let cb = clampf(b, 0.0f32, 255.0f32);
    let ca = clampf(a, 0.0f32, 255.0f32);
    let q0r = 127i32.min(((cr + 1.0f32) * 0.5f32) as i32);
    let q0g = 127i32.min(((cg + 1.0f32) * 0.5f32) as i32);
    let q0b = 127i32.min(((cb + 1.0f32) * 0.5f32) as i32);
    let q0a = 127i32.min(((ca + 1.0f32) * 0.5f32) as i32);
    let d0 = (cr - (q0r << 1) as f32).abs()
        + (cg - (q0g << 1) as f32).abs()
        + (cb - (q0b << 1) as f32).abs()
        + (ca - (q0a << 1) as f32).abs();
    if (d0 > 2.0f32) || ((d0 == 2.0f32) && (ca >= 128.0f32)) {
        *p = 1;
        *qr = 127i32.min((cr * 0.5f32) as i32);
        *qg = 127i32.min((cg * 0.5f32) as i32);
        *qb = 127i32.min((cb * 0.5f32) as i32);
        *qa = 127i32.min((ca * 0.5f32) as i32);
    } else {
        *p = 0;
        *qr = q0r;
        *qg = q0g;
        *qb = q0b;
        *qa = q0a;
    }
}

/// C++ `bc7f::fast_opt_q7_ls_rgb`: zero-pixel-loop LS normal-equation p-bit selection for 7+1 RGB endpoints.
#[inline]
#[allow(clippy::similar_names)]
pub fn fast_opt_q7_ls_rgb(
    slr: f32,
    slg: f32,
    slb: f32,
    shr: f32,
    shg: f32,
    shb: f32,
    z11: f32,
    z00: f32,
    z10: f32,
    qlr: &mut i32,
    qlg: &mut i32,
    qlb: &mut i32,
    qhr: &mut i32,
    qhg: &mut i32,
    qhb: &mut i32,
    p0: &mut i32,
    p1: &mut i32,
) {
    let clr = clampf(slr, 0.0f32, 255.0f32);
    let clg = clampf(slg, 0.0f32, 255.0f32);
    let clb = clampf(slb, 0.0f32, 255.0f32);
    let chr = clampf(shr, 0.0f32, 255.0f32);
    let chg = clampf(shg, 0.0f32, 255.0f32);
    let chb = clampf(shb, 0.0f32, 255.0f32);
    let lq = [
        [
            127i32.min(((clr + 1.0f32) * 0.5f32) as i32),
            127i32.min(((clg + 1.0f32) * 0.5f32) as i32),
            127i32.min(((clb + 1.0f32) * 0.5f32) as i32),
        ],
        [127i32.min((clr * 0.5f32) as i32), 127i32.min((clg * 0.5f32) as i32), 127i32.min((clb * 0.5f32) as i32)],
    ];
    let hq = [
        [
            127i32.min(((chr + 1.0f32) * 0.5f32) as i32),
            127i32.min(((chg + 1.0f32) * 0.5f32) as i32),
            127i32.min(((chb + 1.0f32) * 0.5f32) as i32),
        ],
        [127i32.min((chr * 0.5f32) as i32), 127i32.min((chg * 0.5f32) as i32), 127i32.min((chb * 0.5f32) as i32)],
    ];
    let mut dl = [[0.0f32; 3]; 2];
    let mut dh = [[0.0f32; 3]; 2];
    let mut nl2 = [0.0f32; 2];
    let mut nh2 = [0.0f32; 2];
    for p in 0..2usize {
        let pi = p as i32;
        dl[p][0] = ((lq[p][0] << 1) | pi) as f32 - slr;
        dl[p][1] = ((lq[p][1] << 1) | pi) as f32 - slg;
        dl[p][2] = ((lq[p][2] << 1) | pi) as f32 - slb;
        dh[p][0] = ((hq[p][0] << 1) | pi) as f32 - shr;
        dh[p][1] = ((hq[p][1] << 1) | pi) as f32 - shg;
        dh[p][2] = ((hq[p][2] << 1) | pi) as f32 - shb;
        nl2[p] = z11 * (dl[p][0] * dl[p][0] + dl[p][1] * dl[p][1] + dl[p][2] * dl[p][2]);
        nh2[p] = z00 * (dh[p][0] * dh[p][0] + dh[p][1] * dh[p][1] + dh[p][2] * dh[p][2]);
    }
    let tz10 = 2.0f32 * z10;
    let e00 = nl2[0] + nh2[0] + tz10 * (dl[0][0] * dh[0][0] + dl[0][1] * dh[0][1] + dl[0][2] * dh[0][2]);
    let e01 = nl2[0] + nh2[1] + tz10 * (dl[0][0] * dh[1][0] + dl[0][1] * dh[1][1] + dl[0][2] * dh[1][2]);
    let e10 = nl2[1] + nh2[0] + tz10 * (dl[1][0] * dh[0][0] + dl[1][1] * dh[0][1] + dl[1][2] * dh[0][2]);
    let e11 = nl2[1] + nh2[1] + tz10 * (dl[1][0] * dh[1][0] + dl[1][1] * dh[1][1] + dl[1][2] * dh[1][2]);
    let mut be = e00;
    let mut bp0 = 0usize;
    let mut bp1 = 0usize;
    if e01 < be {
        be = e01;
        bp0 = 0;
        bp1 = 1;
    }
    if e10 < be {
        be = e10;
        bp0 = 1;
        bp1 = 0;
    }
    if e11 < be {
        bp0 = 1;
        bp1 = 1;
    }
    *p0 = bp0 as i32;
    *p1 = bp1 as i32;
    *qlr = lq[bp0][0];
    *qlg = lq[bp0][1];
    *qlb = lq[bp0][2];
    *qhr = hq[bp1][0];
    *qhg = hq[bp1][1];
    *qhb = hq[bp1][2];
}

/// C++ `bc7f::fast_opt_m1_flt`: zero-pixel-loop LS normal-equation shared p-bit selection for mode 1 (6+1 RGB).
#[inline]
#[allow(clippy::similar_names)]
pub fn fast_opt_m1_flt(
    slr: f32,
    slg: f32,
    slb: f32,
    shr: f32,
    shg: f32,
    shb: f32,
    z11: f32,
    z00: f32,
    z10: f32,
    qlr: &mut u32,
    qlg: &mut u32,
    qlb: &mut u32,
    qhr: &mut u32,
    qhg: &mut u32,
    qhb: &mut u32,
    pbit: &mut u32,
) {
    let q512 = g_pbit_m1_q512();
    let deq = g_pbit_m1_deq();
    let ilr = 510i32.min((clampf(slr, 0.0f32, 255.0f32) * 2.0f32) as i32) as usize;
    let ilg = 510i32.min((clampf(slg, 0.0f32, 255.0f32) * 2.0f32) as i32) as usize;
    let ilb = 510i32.min((clampf(slb, 0.0f32, 255.0f32) * 2.0f32) as i32) as usize;
    let ihr = 510i32.min((clampf(shr, 0.0f32, 255.0f32) * 2.0f32) as i32) as usize;
    let ihg = 510i32.min((clampf(shg, 0.0f32, 255.0f32) * 2.0f32) as i32) as usize;
    let ihb = 510i32.min((clampf(shb, 0.0f32, 255.0f32) * 2.0f32) as i32) as usize;
    let (l0r, l0g, l0b) = (q512[0][ilr], q512[0][ilg], q512[0][ilb]);
    let (h0r, h0g, h0b) = (q512[0][ihr], q512[0][ihg], q512[0][ihb]);
    let (l1r, l1g, l1b) = (q512[1][ilr], q512[1][ilg], q512[1][ilb]);
    let (h1r, h1g, h1b) = (q512[1][ihr], q512[1][ihg], q512[1][ihb]);
    let dl0r = f32::from(deq[0][l0r as usize]) - slr;
    let dl0g = f32::from(deq[0][l0g as usize]) - slg;
    let dl0b = f32::from(deq[0][l0b as usize]) - slb;
    let dh0r = f32::from(deq[0][h0r as usize]) - shr;
    let dh0g = f32::from(deq[0][h0g as usize]) - shg;
    let dh0b = f32::from(deq[0][h0b as usize]) - shb;
    let dl1r = f32::from(deq[1][l1r as usize]) - slr;
    let dl1g = f32::from(deq[1][l1g as usize]) - slg;
    let dl1b = f32::from(deq[1][l1b as usize]) - slb;
    let dh1r = f32::from(deq[1][h1r as usize]) - shr;
    let dh1g = f32::from(deq[1][h1g as usize]) - shg;
    let dh1b = f32::from(deq[1][h1b as usize]) - shb;
    let e0 = z11 * (dl0r * dl0r + dl0g * dl0g + dl0b * dl0b)
        + z00 * (dh0r * dh0r + dh0g * dh0g + dh0b * dh0b)
        + (2.0f32 * z10) * (dl0r * dh0r + dl0g * dh0g + dl0b * dh0b);
    let e1 = z11 * (dl1r * dl1r + dl1g * dl1g + dl1b * dl1b)
        + z00 * (dh1r * dh1r + dh1g * dh1g + dh1b * dh1b)
        + (2.0f32 * z10) * (dl1r * dh1r + dl1g * dh1g + dl1b * dh1b);
    if e1 < e0 {
        *pbit = 1;
        *qlr = u32::from(l1r);
        *qlg = u32::from(l1g);
        *qlb = u32::from(l1b);
        *qhr = u32::from(h1r);
        *qhg = u32::from(h1g);
        *qhb = u32::from(h1b);
    } else {
        *pbit = 0;
        *qlr = u32::from(l0r);
        *qlg = u32::from(l0g);
        *qlb = u32::from(l0b);
        *qhr = u32::from(h0r);
        *qhg = u32::from(h0g);
        *qhb = u32::from(h0b);
    }
}

/// C++ `bc7f::fast_opt_m0_flt`: zero-pixel-loop LS normal-equation unique p-bit selection for mode 0 (4+1 RGB).
#[inline]
#[allow(clippy::similar_names)]
pub fn fast_opt_m0_flt(
    slr: f32,
    slg: f32,
    slb: f32,
    shr: f32,
    shg: f32,
    shb: f32,
    z11: f32,
    z00: f32,
    z10: f32,
    qlr: &mut u32,
    qlg: &mut u32,
    qlb: &mut u32,
    qhr: &mut u32,
    qhg: &mut u32,
    qhb: &mut u32,
    p0: &mut u32,
    p1: &mut u32,
) {
    let q512 = g_pbit_m0_q512();
    let deq = g_pbit_m0_deq();
    let ilr = 510i32.min((clampf(slr, 0.0f32, 255.0f32) * 2.0f32) as i32) as usize;
    let ilg = 510i32.min((clampf(slg, 0.0f32, 255.0f32) * 2.0f32) as i32) as usize;
    let ilb = 510i32.min((clampf(slb, 0.0f32, 255.0f32) * 2.0f32) as i32) as usize;
    let ihr = 510i32.min((clampf(shr, 0.0f32, 255.0f32) * 2.0f32) as i32) as usize;
    let ihg = 510i32.min((clampf(shg, 0.0f32, 255.0f32) * 2.0f32) as i32) as usize;
    let ihb = 510i32.min((clampf(shb, 0.0f32, 255.0f32) * 2.0f32) as i32) as usize;
    let lq = [[q512[0][ilr], q512[0][ilg], q512[0][ilb]], [q512[1][ilr], q512[1][ilg], q512[1][ilb]]];
    let hq = [[q512[0][ihr], q512[0][ihg], q512[0][ihb]], [q512[1][ihr], q512[1][ihg], q512[1][ihb]]];
    let mut dl = [[0.0f32; 3]; 2];
    let mut dh = [[0.0f32; 3]; 2];
    let mut nl2 = [0.0f32; 2];
    let mut nh2 = [0.0f32; 2];
    for p in 0..2usize {
        dl[p][0] = f32::from(deq[p][lq[p][0] as usize]) - slr;
        dl[p][1] = f32::from(deq[p][lq[p][1] as usize]) - slg;
        dl[p][2] = f32::from(deq[p][lq[p][2] as usize]) - slb;
        dh[p][0] = f32::from(deq[p][hq[p][0] as usize]) - shr;
        dh[p][1] = f32::from(deq[p][hq[p][1] as usize]) - shg;
        dh[p][2] = f32::from(deq[p][hq[p][2] as usize]) - shb;
        nl2[p] = z11 * (dl[p][0] * dl[p][0] + dl[p][1] * dl[p][1] + dl[p][2] * dl[p][2]);
        nh2[p] = z00 * (dh[p][0] * dh[p][0] + dh[p][1] * dh[p][1] + dh[p][2] * dh[p][2]);
    }
    let tz10 = 2.0f32 * z10;
    let e00 = nl2[0] + nh2[0] + tz10 * (dl[0][0] * dh[0][0] + dl[0][1] * dh[0][1] + dl[0][2] * dh[0][2]);
    let e01 = nl2[0] + nh2[1] + tz10 * (dl[0][0] * dh[1][0] + dl[0][1] * dh[1][1] + dl[0][2] * dh[1][2]);
    let e10 = nl2[1] + nh2[0] + tz10 * (dl[1][0] * dh[0][0] + dl[1][1] * dh[0][1] + dl[1][2] * dh[0][2]);
    let e11 = nl2[1] + nh2[1] + tz10 * (dl[1][0] * dh[1][0] + dl[1][1] * dh[1][1] + dl[1][2] * dh[1][2]);
    let mut be = e00;
    let mut bp0 = 0usize;
    let mut bp1 = 0usize;
    if e01 < be {
        be = e01;
        bp0 = 0;
        bp1 = 1;
    }
    if e10 < be {
        be = e10;
        bp0 = 1;
        bp1 = 0;
    }
    if e11 < be {
        bp0 = 1;
        bp1 = 1;
    }
    *p0 = bp0 as u32;
    *p1 = bp1 as u32;
    *qlr = u32::from(lq[bp0][0]);
    *qlg = u32::from(lq[bp0][1]);
    *qlb = u32::from(lq[bp0][2]);
    *qhr = u32::from(hq[bp1][0]);
    *qhg = u32::from(hq[bp1][1]);
    *qhb = u32::from(hq[bp1][2]);
}

/// C++ `bc7f::fast_opt_m7_flt`: zero-pixel-loop LS normal-equation unique p-bit selection for mode 7 (5+1 RGBA).
#[inline]
#[allow(clippy::similar_names)]
pub fn fast_opt_m7_flt(
    slr: f32,
    slg: f32,
    slb: f32,
    sla: f32,
    shr: f32,
    shg: f32,
    shb: f32,
    sha: f32,
    z11: f32,
    z00: f32,
    z10: f32,
    qlr: &mut u32,
    qlg: &mut u32,
    qlb: &mut u32,
    qla: &mut u32,
    qhr: &mut u32,
    qhg: &mut u32,
    qhb: &mut u32,
    qha: &mut u32,
    p0: &mut u32,
    p1: &mut u32,
) {
    let q512 = g_pbit_m7_q512();
    let deq = g_pbit_m7_deq();
    let ilr = 510i32.min((clampf(slr, 0.0f32, 255.0f32) * 2.0f32) as i32) as usize;
    let ilg = 510i32.min((clampf(slg, 0.0f32, 255.0f32) * 2.0f32) as i32) as usize;
    let ilb = 510i32.min((clampf(slb, 0.0f32, 255.0f32) * 2.0f32) as i32) as usize;
    let ila = 510i32.min((clampf(sla, 0.0f32, 255.0f32) * 2.0f32) as i32) as usize;
    let ihr = 510i32.min((clampf(shr, 0.0f32, 255.0f32) * 2.0f32) as i32) as usize;
    let ihg = 510i32.min((clampf(shg, 0.0f32, 255.0f32) * 2.0f32) as i32) as usize;
    let ihb = 510i32.min((clampf(shb, 0.0f32, 255.0f32) * 2.0f32) as i32) as usize;
    let iha = 510i32.min((clampf(sha, 0.0f32, 255.0f32) * 2.0f32) as i32) as usize;
    let lq = [
        [q512[0][ilr], q512[0][ilg], q512[0][ilb], q512[0][ila]],
        [q512[1][ilr], q512[1][ilg], q512[1][ilb], q512[1][ila]],
    ];
    let hq = [
        [q512[0][ihr], q512[0][ihg], q512[0][ihb], q512[0][iha]],
        [q512[1][ihr], q512[1][ihg], q512[1][ihb], q512[1][iha]],
    ];
    let mut dl = [[0.0f32; 4]; 2];
    let mut dh = [[0.0f32; 4]; 2];
    let mut nl2 = [0.0f32; 2];
    let mut nh2 = [0.0f32; 2];
    for p in 0..2usize {
        dl[p][0] = f32::from(deq[p][lq[p][0] as usize]) - slr;
        dl[p][1] = f32::from(deq[p][lq[p][1] as usize]) - slg;
        dl[p][2] = f32::from(deq[p][lq[p][2] as usize]) - slb;
        dl[p][3] = f32::from(deq[p][lq[p][3] as usize]) - sla;
        dh[p][0] = f32::from(deq[p][hq[p][0] as usize]) - shr;
        dh[p][1] = f32::from(deq[p][hq[p][1] as usize]) - shg;
        dh[p][2] = f32::from(deq[p][hq[p][2] as usize]) - shb;
        dh[p][3] = f32::from(deq[p][hq[p][3] as usize]) - sha;
        nl2[p] = z11 * (dl[p][0] * dl[p][0] + dl[p][1] * dl[p][1] + dl[p][2] * dl[p][2] + dl[p][3] * dl[p][3]);
        nh2[p] = z00 * (dh[p][0] * dh[p][0] + dh[p][1] * dh[p][1] + dh[p][2] * dh[p][2] + dh[p][3] * dh[p][3]);
    }
    let tz10 = 2.0f32 * z10;
    let e00 = nl2[0]
        + nh2[0]
        + tz10 * (dl[0][0] * dh[0][0] + dl[0][1] * dh[0][1] + dl[0][2] * dh[0][2] + dl[0][3] * dh[0][3]);
    let e01 = nl2[0]
        + nh2[1]
        + tz10 * (dl[0][0] * dh[1][0] + dl[0][1] * dh[1][1] + dl[0][2] * dh[1][2] + dl[0][3] * dh[1][3]);
    let e10 = nl2[1]
        + nh2[0]
        + tz10 * (dl[1][0] * dh[0][0] + dl[1][1] * dh[0][1] + dl[1][2] * dh[0][2] + dl[1][3] * dh[0][3]);
    let e11 = nl2[1]
        + nh2[1]
        + tz10 * (dl[1][0] * dh[1][0] + dl[1][1] * dh[1][1] + dl[1][2] * dh[1][2] + dl[1][3] * dh[1][3]);
    let mut be = e00;
    let mut bp0 = 0usize;
    let mut bp1 = 0usize;
    if e01 < be {
        be = e01;
        bp0 = 0;
        bp1 = 1;
    }
    if e10 < be {
        be = e10;
        bp0 = 1;
        bp1 = 0;
    }
    if e11 < be {
        bp0 = 1;
        bp1 = 1;
    }
    *p0 = bp0 as u32;
    *p1 = bp1 as u32;
    *qlr = u32::from(lq[bp0][0]);
    *qlg = u32::from(lq[bp0][1]);
    *qlb = u32::from(lq[bp0][2]);
    *qla = u32::from(lq[bp0][3]);
    *qhr = u32::from(hq[bp1][0]);
    *qhg = u32::from(hq[bp1][1]);
    *qhb = u32::from(hq[bp1][2]);
    *qha = u32::from(hq[bp1][3]);
}

/// C++ `bc7f::to_5(int c8)` (`basisu_transcoder.cpp`).
#[inline]
#[must_use]
pub fn to_5(c8: i32) -> i32 {
    debug_assert!((0..=255).contains(&c8));
    (c8 * 31 + 127) / 255
}

/// C++ `bc7f::to_5_clamp(float c)` (`basisu_transcoder.cpp`).
#[inline]
#[must_use]
pub fn to_5_clamp(c: f32) -> i32 {
    clampi(fast_roundf_int(c * (31.0f32 / 255.0f32)), 0, 31)
}

/// C++ `bc7f::to_6(int c8)` (`basisu_transcoder.cpp`).
#[inline]
#[must_use]
pub fn to_6(c8: i32) -> i32 {
    debug_assert!((0..=255).contains(&c8));
    (c8 * 63 + 127) / 255
}

/// C++ `bc7f::to_6(int c8, int pbit)` (`basisu_transcoder.cpp`): the nearest 7-bit level with low bit `pbit`, then `>> 1`.
#[inline]
#[must_use]
pub fn to_6_pbit(c8: i32, pbit: i32) -> i32 {
    debug_assert!((0..=255).contains(&c8));
    debug_assert!((pbit == 0) || (pbit == 1));

    let mut q7 = (c8 * 127 + 127) / 255;

    if (q7 & 1) != pbit {
        let lhs = c8 * 127;
        let rhs = 255 * q7;

        if lhs >= rhs {
            q7 = if q7 < 127 { q7 + 1 } else { q7 - 1 };
        } else {
            q7 = if q7 > 0 { q7 - 1 } else { q7 + 1 };
        }
    }

    q7 >> 1
}

// Fast p-bit rules for modes 1 and 7 (C++ `bc7f::m1_pvote` / `bc7f::m7_pdist`), used only when
// `C_PACK_BC7_FLAG_PBIT_OPT` is off (no preset does this). They pick the p-bit(s) that minimize the endpoints' own
// quantization SSE, in closed form, before the endpoints are quantized.
//
// Mode 1 (6 bits + one p-bit shared by both endpoints of a subset): the 7-bit values alternate p=0/p=1 and expand to 8
// bits in steps of 2 (even values below 128, odd values from 128 up). So each 8-bit channel is either exact with one p
// and 2 off (SSE 4) with the other, or 1 off with both. `m1_pvote` returns +1 if p=1 is exact, -1 if p=0 is exact, 0 if
// both are 1 off; `k = (c ^ (c >> 7)) & 3` folds the even/odd switch at 128 into one test. The shared p-bit is the
// majority vote over the 6 channels (both endpoints, RGB): the vote sum is -1/4 of the SSE difference (p=1 minus p=0).
//
// Mode 7 (5 bits + one p-bit per endpoint): the 6-bit values expand to 8 bits as 4*q6 + (q6 >> 4), alternating p, so
// same-p points are ~8 apart. `x = (c - (c >> 6)) & 7` removes the (q6 >> 4) term, putting p=1 points at x == 4 and p=0
// points at x == 0. `m7_pdist` returns the distance d (0..4) of a channel from the nearest p=1 point; the nearest p=0
// point is 4-d away, so the SSE difference (p=1 minus p=0) is d^2 - (4-d)^2 = 8*(d-2), linear in d. Summed over RGBA,
// p=1 has the lower SSE exactly when sum(d) < 8.
//
// Both rules are exact except near the rounding boundaries, where the 8-bit grid isn't uniform: channel values 127/128
// for mode 1, and 61-64, 126-129, 191-194 for mode 7 (an exhaustive check found no non-optimal choice without such a
// channel). A tie (vote sum 0, or sum(d) == 8) falls back to the old rule (brightness for mode 1, alpha >= 129 for mode
// 7). Over all inputs, they pick the SSE-optimal p-bit(s) ~99.4% of the time for mode 1 (all 2^48 endpoint pairs) and
// ~98.3% for mode 7 (all 2^32 RGBA endpoints), versus ~61% and ~56% for the old rules alone.

/// C++ `bc7f::m1_pvote(int c)`: BC7 mode 1 p-bit vote of one 8-bit channel: +1 if p=1 represents it exactly, -1 if p=0
/// does, 0 if both are off by 1 (not exact at 127/128).
#[inline]
#[must_use]
pub fn m1_pvote(c: i32) -> i32 {
    let k = (c ^ (c >> 7)) & 3;
    i32::from(k == 2) - i32::from(k == 0)
}

/// C++ `bc7f::m7_pdist(int c)`: BC7 mode 7, distance (0..4) of an 8-bit channel from the nearest p=1 point of the 5-bit
/// + p grid (the nearest p=0 point is 4 minus this away).
#[inline]
#[must_use]
pub fn m7_pdist(c: i32) -> i32 {
    let x = (c - (c >> 6)) & 7;
    if x >= 4 { x - 4 } else { 4 - x }
}

/// C++ `bc7f::to_6_clamp(float c, int pbit)` (`basisu_transcoder.cpp`).
#[inline]
#[must_use]
pub fn to_6_clamp(c: f32, pbit: i32) -> i32 {
    to_6_pbit(clampi(fast_roundf_int(c), 0, 255), pbit)
}

/// C++ `bc7f::from_6(uint32_t v, uint32_t p)` (`basisu_transcoder.cpp`): 6-bit + p-bit -> 8-bit.
#[inline]
#[must_use]
pub fn from_6_p(v: u32, p: u32) -> u32 {
    debug_assert!((v < 64) && (p <= 1));
    let v = (v << 1) | p;
    (v << 1) | (v >> 6)
}

/// C++ `bc7f::from_4(uint32_t v, uint32_t p)` (`basisu_transcoder.cpp`): 4-bit + p-bit -> 8-bit (not overloaded in the C++).
#[inline]
#[must_use]
pub fn from_4(v: u32, p: u32) -> u32 {
    debug_assert!((v < 16) && (p <= 1));
    let v = (v << 1) | p;
    (v << 3) | (v >> 2)
}

/// C++ `bc7f::from_5(uint32_t v)` (`basisu_transcoder.cpp`): 5-bit -> 8-bit.
#[inline]
#[must_use]
pub fn from_5(v: u32) -> u32 {
    debug_assert!(v < 32);
    (v << 3) | (v >> 2)
}

/// C++ `bc7f::from_5(uint32_t v, uint32_t p)` (`basisu_transcoder.cpp`): 5-bit + p-bit -> 8-bit.
#[inline]
#[must_use]
pub fn from_5_p(v: u32, p: u32) -> u32 {
    debug_assert!((v < 32) && (p <= 1));
    let v = (v << 1) | p;
    (v << 2) | (v >> 4)
}

/// C++ `bc7f::from_6(uint32_t v)` (`basisu_transcoder.cpp`): 6-bit -> 8-bit.
#[inline]
#[must_use]
pub fn from_6(v: u32) -> u32 {
    debug_assert!(v < 64);
    (v << 2) | (v >> 4)
}

/// C++ `bc7f::to_5(int c8, int pbit)` (`basisu_transcoder.cpp`): the nearest 6-bit level with low bit `pbit`, then `>> 1`.
#[inline]
#[must_use]
pub fn to_5_pbit(c8: i32, pbit: i32) -> i32 {
    debug_assert!((0..=255).contains(&c8));
    debug_assert!((pbit == 0) || (pbit == 1));

    let mut q6 = (c8 * 63 + 127) / 255;

    if (q6 & 1) != pbit {
        let lhs = c8 * 63;
        let rhs = 255 * q6;

        if lhs >= rhs {
            q6 = if q6 < 63 { q6 + 1 } else { q6 - 1 };
        } else {
            q6 = if q6 > 0 { q6 - 1 } else { q6 + 1 };
        }
    }

    q6 >> 1
}

// C++ `to_5(float c, int pbit)` (basisu_transcoder.cpp) is `#if 0`: not ported.

/// C++ `bc7f::to_5_clamp(float c, uint32_t pbit)` (`basisu_transcoder.cpp`). The C++ passes the `uint32_t pbit` to `to_5(int, int)`.
#[inline]
#[must_use]
pub fn to_5_clamp_pbit(c: f32, pbit: u32) -> i32 {
    to_5_pbit(clampi(fast_roundf_int(c), 0, 255), pbit as i32)
}

/// The C++ `bc7f::init()` tables (`basisu_transcoder.cpp` + `init_fast_pbit_luts()`).
struct InitTables {
    bc7_2bit_ls_tab: [Vec4F; 4],
    bc7_3bit_ls_tab: [Vec4F; 8],
    bc7_4bit_ls_tab: [Vec4F; 16],
    bc7_part2_bitmasks: [u16; 64],
    part3_bitmasks: [u32; 64],
    pbit_m0_diff: [i8; 256],
    pbit_m7_diff: [i8; 256],
    pbit_m1_diff: [i8; 256],
    pbit_m0_q512: [[u8; 512]; 2],
    pbit_m7_q512: [[u8; 512]; 2],
    pbit_m1_q512: [[u8; 512]; 2],
    pbit_m0_deq: [[u8; 16]; 2],
    pbit_m7_deq: [[u8; 32]; 2],
    pbit_m1_deq: [[u8; 64]; 2],
}

/// C++ `fill_mode` lambda inside `bc7f::init_fast_pbit_luts()`.
fn fill_fast_pbit_mode(
    comp_bits: i32,
    diff256: &mut [i8; 256],
    q512: &mut [[u8; 512]; 2],
    deq0: &mut [u8],
    deq1: &mut [u8],
) {
    let total_bits = comp_bits + 1;
    let max_q = (1 << comp_bits) - 1;
    for p in 0..2i32 {
        let deq: &mut [u8] = if p != 0 { deq1 } else { deq0 };
        for q in 0..=max_q {
            let v = (q << 1) | p;
            let s = v << (8 - total_bits);
            deq[q as usize] = (s | (s >> total_bits)) as u8;
        }
        for idx in 0..512usize {
            let x = (idx as f32 + 0.5f32) * 0.5f32;
            let mut best_q = 0i32;
            let mut best_e = 1e30f32;
            for q in 0..=max_q {
                let d = f32::from(deq[q as usize]) - x;
                let e = d * d;
                if e < best_e {
                    best_e = e;
                    best_q = q;
                }
            }
            q512[p as usize][idx] = best_q as u8;
        }
    }
    for c in 0..256usize {
        let d0 = i32::from(deq0[q512[0][c << 1] as usize]) - c as i32;
        let d1 = i32::from(deq1[q512[1][c << 1] as usize]) - c as i32;
        diff256[c] = (d1 * d1 - d0 * d0) as i8;
    }
}

/// C++ `bc7f::init()` (`basisu_transcoder.cpp` + `init_fast_pbit_luts()`), computing the tables once.
///
/// PORTING NOTE: the C++ `g_part3_bitmasks[i] |= (0x10000 << j)` shifts an `int` (bit 31 for `j == 15`, then converted
/// to `uint32_t`); done in `u32` here (same bits).
fn init_tables() -> &'static InitTables {
    static TABLES: OnceLock<InitTables> = OnceLock::new();
    TABLES.get_or_init(|| {
        let mut t = InitTables {
            bc7_2bit_ls_tab: [[0.0; 4]; 4],
            bc7_3bit_ls_tab: [[0.0; 4]; 8],
            bc7_4bit_ls_tab: [[0.0; 4]; 16],
            bc7_part2_bitmasks: [0; 64],
            part3_bitmasks: [0; 64],
            pbit_m0_diff: [0; 256],
            pbit_m7_diff: [0; 256],
            pbit_m1_diff: [0; 256],
            pbit_m0_q512: [[0; 512]; 2],
            pbit_m7_q512: [[0; 512]; 2],
            pbit_m1_q512: [[0; 512]; 2],
            pbit_m0_deq: [[0; 16]; 2],
            pbit_m7_deq: [[0; 32]; 2],
            pbit_m1_deq: [[0; 64]; 2],
        };

        for i in 0..4 {
            let w = G_BC7_WEIGHTS2[i] as f32 * (1.0f32 / 64.0f32);
            t.bc7_2bit_ls_tab[i] = [w * w, (1.0 - w) * w, (1.0 - w) * (1.0 - w), w];
        }

        for i in 0..8 {
            let w = G_BC7_WEIGHTS3[i] as f32 * (1.0f32 / 64.0f32);
            t.bc7_3bit_ls_tab[i] = [w * w, (1.0 - w) * w, (1.0 - w) * (1.0 - w), w];
        }

        for i in 0..16 {
            let w = G_BC7_WEIGHTS4[i] as f32 * (1.0f32 / 64.0f32);
            t.bc7_4bit_ls_tab[i] = [w * w, (1.0 - w) * w, (1.0 - w) * (1.0 - w), w];
        }

        for i in 0..64 {
            let mut y: u16 = 0;

            for x in 0..16 {
                y |= u16::from(G_BC7_PARTITION2[i * 16 + x]) << x;
            }

            t.bc7_part2_bitmasks[i] = y;
        }

        for i in 0..64 {
            let pat = &G_BC7_PARTITION3[i * 16..i * 16 + 16];

            for j in 0..16 {
                let s = u32::from(pat[j]);

                if s == 0 {
                    t.part3_bitmasks[i] |= 1u32 << j;
                } else if s == 1 {
                    t.part3_bitmasks[i] |= 0x10000u32 << j;
                }
            }
        }

        let (m0_deq0, m0_deq1) = t.pbit_m0_deq.split_at_mut(1);
        fill_fast_pbit_mode(4, &mut t.pbit_m0_diff, &mut t.pbit_m0_q512, &mut m0_deq0[0], &mut m0_deq1[0]);
        let (m7_deq0, m7_deq1) = t.pbit_m7_deq.split_at_mut(1);
        fill_fast_pbit_mode(5, &mut t.pbit_m7_diff, &mut t.pbit_m7_q512, &mut m7_deq0[0], &mut m7_deq1[0]);
        let (m1_deq0, m1_deq1) = t.pbit_m1_deq.split_at_mut(1);
        fill_fast_pbit_mode(6, &mut t.pbit_m1_diff, &mut t.pbit_m1_q512, &mut m1_deq0[0], &mut m1_deq1[0]);

        t
    })
}

/// C++ `bc7f::g_pbit_m0_diff`: exact integer squared-error delta `err(p=1) - err(p=0)` for 4+1 endpoints.
#[must_use]
pub fn g_pbit_m0_diff() -> &'static [i8; 256] {
    &init_tables().pbit_m0_diff
}

/// C++ `bc7f::g_pbit_m7_diff`: exact integer squared-error delta `err(p=1) - err(p=0)` for 5+1 endpoints.
#[must_use]
pub fn g_pbit_m7_diff() -> &'static [i8; 256] {
    &init_tables().pbit_m7_diff
}

/// C++ `bc7f::g_pbit_m1_diff`: exact integer squared-error delta `err(p=1) - err(p=0)` for 6+1 endpoints.
#[must_use]
pub fn g_pbit_m1_diff() -> &'static [i8; 256] {
    &init_tables().pbit_m1_diff
}

/// C++ `bc7f::g_pbit_m0_q512`: exact continuous-float quantizer for 4+1 endpoints.
#[must_use]
pub fn g_pbit_m0_q512() -> &'static [[u8; 512]; 2] {
    &init_tables().pbit_m0_q512
}

/// C++ `bc7f::g_pbit_m7_q512`: exact continuous-float quantizer for 5+1 endpoints.
#[must_use]
pub fn g_pbit_m7_q512() -> &'static [[u8; 512]; 2] {
    &init_tables().pbit_m7_q512
}

/// C++ `bc7f::g_pbit_m1_q512`: exact continuous-float quantizer for 6+1 endpoints.
#[must_use]
pub fn g_pbit_m1_q512() -> &'static [[u8; 512]; 2] {
    &init_tables().pbit_m1_q512
}

/// C++ `bc7f::g_pbit_m0_deq`: bit-replicated 8-bit decoded value for 4+1 endpoints.
#[must_use]
pub fn g_pbit_m0_deq() -> &'static [[u8; 16]; 2] {
    &init_tables().pbit_m0_deq
}

/// C++ `bc7f::g_pbit_m7_deq`: bit-replicated 8-bit decoded value for 5+1 endpoints.
#[must_use]
pub fn g_pbit_m7_deq() -> &'static [[u8; 32]; 2] {
    &init_tables().pbit_m7_deq
}

/// C++ `bc7f::g_pbit_m1_deq`: bit-replicated 8-bit decoded value for 6+1 endpoints.
#[must_use]
pub fn g_pbit_m1_deq() -> &'static [[u8; 64]; 2] {
    &init_tables().pbit_m1_deq
}

/// C++ `bc7f::init()` (`basisu_transcoder.cpp`): forces the computation of the `init()` tables (they are otherwise computed on first
/// use). Thread-safe, idempotent.
pub fn init() {
    let _ = init_tables();
}

/// C++ `bc7f::g_bc7_2bit_ls_tab` (`basisu_transcoder.cpp`): per 2-bit weight `[w*w, (1-w)*w, (1-w)*(1-w), w]`, `w = weight / 64`.
#[must_use]
pub fn g_bc7_2bit_ls_tab() -> &'static [Vec4F; 4] {
    &init_tables().bc7_2bit_ls_tab
}

/// C++ `bc7f::g_bc7_3bit_ls_tab` (`basisu_transcoder.cpp`): as [`g_bc7_2bit_ls_tab`] for the 3-bit weights.
#[must_use]
pub fn g_bc7_3bit_ls_tab() -> &'static [Vec4F; 8] {
    &init_tables().bc7_3bit_ls_tab
}

/// C++ `bc7f::g_bc7_4bit_ls_tab` (`basisu_transcoder.cpp`): as [`g_bc7_2bit_ls_tab`] for the 4-bit weights.
#[must_use]
pub fn g_bc7_4bit_ls_tab() -> &'static [Vec4F; 16] {
    &init_tables().bc7_4bit_ls_tab
}

/// C++ `bc7f::g_bc7_part2_bitmasks` (`basisu_transcoder.cpp`): bit `x` = subset of pixel `x` in 2-subset pattern `i`.
#[must_use]
pub fn g_bc7_part2_bitmasks() -> &'static [u16; 64] {
    &init_tables().bc7_part2_bitmasks
}

/// C++ `bc7f::g_part3_bitmasks` (`basisu_transcoder.cpp`): bits 0-15 = pixels in subset 0, bits 16-31 = pixels in subset 1, of
/// 3-subset pattern `i`.
#[must_use]
pub fn g_part3_bitmasks() -> &'static [u32; 64] {
    &init_tables().part3_bitmasks
}

/// `selector_weights[sel]`.
///
/// PORTING NOTE: `sel >= num_weights` / past the table is C++ UB (an out-of-bounds read, asserted); here it reads
/// `[0.0; 4]` (no panic). Unreachable from the encoders (the weights come from the `eval_weights_*` functions).
#[inline]
fn ls_tab_entry(selector_weights: &[Vec4F], sel: usize) -> Vec4F {
    selector_weights.get(sel).copied().unwrap_or([0.0; 4])
}

/// C++ `bc7f::compute_least_squares_endpoints_1D` (`basisu_transcoder.cpp`): 1D least squares endpoints of channel
/// `comp_index` of the `n` colors, `xl` / `xh` clamped to [0, 255]. `t_r` is the channel's sum over the `n` colors.
/// Returns false (outputs untouched) for a singular system.
///
/// PORTING NOTE: the C++ pointers are slices here; `n` past either slice and `comp_index > 3` are C++ UB (out-of-bounds
/// reads): here `n` is clamped to the slice lengths and `comp_index` masked with `& 3` (no panic). Caller errors only.
pub fn compute_least_squares_endpoints_1d(
    n: u32,
    weights: &[u8],
    num_weights: u32,
    selector_weights: &[Vec4F],
    xl: &mut f32,
    xh: &mut f32,
    colors: &[ColorRgba],
    comp_index: u32,
    t_r: f32,
) -> bool {
    debug_assert!((n as usize) <= weights.len() && (n as usize) <= colors.len() && comp_index <= 3);
    let n = (n as usize).min(weights.len()).min(colors.len());
    let comp_index = (comp_index & 3) as usize;

    let mut z00 = 0.0f32;
    let mut z10 = 0.0f32;
    let mut z11 = 0.0f32;
    let mut q00_r = 0.0f32;

    for i in 0..n {
        let sel = weights[i] as u32;
        debug_assert!(sel < num_weights);
        let sw = ls_tab_entry(selector_weights, sel as usize);

        z00 += sw[0];
        z10 += sw[1];
        z11 += sw[2];

        let w = sw[3];

        q00_r += w * colors[i][comp_index] as f32;
    }

    let q10_r = t_r - q00_r;

    let z01 = z10;

    let mut det = z00 * z11 - z01 * z10;
    if det.abs() < 1e-8f32 {
        return false;
    }

    det = 1.0 / det;

    let iz00 = z11 * det;
    let iz01 = -z01 * det;
    let iz10 = -z10 * det;
    let iz11 = z00 * det;

    *xh = clampf(iz00 * q00_r + iz01 * q10_r, 0.0, 255.0);
    *xl = clampf(iz10 * q00_r + iz11 * q10_r, 0.0, 255.0);

    true
}

/// C++ `bc7f::compute_least_squares_endpoints_3D` (`basisu_transcoder.cpp`): RGB least squares endpoints of the `n` colors,
/// clamped to [0, 255] (`xl[3]` / `xh[3]` = 0). `t_r/g/b` are the channel sums. Returns false (outputs untouched) for
/// a singular system.
///
/// PORTING NOTE: as [`compute_least_squares_endpoints_1d`] (`n` clamped to the slice lengths).
pub fn compute_least_squares_endpoints_3d(
    n: u32,
    weights: &[u8],
    num_weights: u32,
    selector_weights: &[Vec4F],
    xl: &mut Vec4F,
    xh: &mut Vec4F,
    colors: &[ColorRgba],
    t_r: f32,
    t_g: f32,
    t_b: f32,
) -> bool {
    debug_assert!((n as usize) <= weights.len() && (n as usize) <= colors.len());
    let n = (n as usize).min(weights.len()).min(colors.len());

    let mut z00 = 0.0f32;
    let mut z10 = 0.0f32;
    let mut z11 = 0.0f32;
    let mut q00_r = 0.0f32;
    let mut q00_g = 0.0f32;
    let mut q00_b = 0.0f32;

    for i in 0..n {
        let sel = weights[i] as u32;
        debug_assert!(sel < num_weights);
        let sw = ls_tab_entry(selector_weights, sel as usize);

        z00 += sw[0];
        z10 += sw[1];
        z11 += sw[2];

        let w = sw[3];

        q00_r += w * colors[i][0] as f32;
        q00_g += w * colors[i][1] as f32;
        q00_b += w * colors[i][2] as f32;
    }

    let q10_r = t_r - q00_r;
    let q10_g = t_g - q00_g;
    let q10_b = t_b - q00_b;

    let z01 = z10;

    let mut det = z00 * z11 - z01 * z10;
    if det.abs() < 1e-8f32 {
        return false;
    }

    det = 1.0 / det;

    let iz00 = z11 * det;
    let iz01 = -z01 * det;
    let iz10 = -z10 * det;
    let iz11 = z00 * det;

    xh[0] = clampf(iz00 * q00_r + iz01 * q10_r, 0.0, 255.0);
    xl[0] = clampf(iz10 * q00_r + iz11 * q10_r, 0.0, 255.0);

    xh[1] = clampf(iz00 * q00_g + iz01 * q10_g, 0.0, 255.0);
    xl[1] = clampf(iz10 * q00_g + iz11 * q10_g, 0.0, 255.0);

    xh[2] = clampf(iz00 * q00_b + iz01 * q10_b, 0.0, 255.0);
    xl[2] = clampf(iz10 * q00_b + iz11 * q10_b, 0.0, 255.0);

    xh[3] = 0.0;
    xl[3] = 0.0;

    true
}

/// C++ `bc7f::compute_least_squares_endpoints_3D<true>`: [`compute_least_squares_endpoints_3d`] also returning the
/// normal-equation Gram entries `(z00, z10, z11)` and the unclamped continuous LS optimum `(unclamped_xl, unclamped_xh)`.
pub fn compute_least_squares_endpoints_3d_z(
    n: u32,
    weights: &[u8],
    num_weights: u32,
    selector_weights: &[Vec4F],
    xl: &mut Vec4F,
    xh: &mut Vec4F,
    colors: &[ColorRgba],
    t_r: f32,
    t_g: f32,
    t_b: f32,
    z00_out: &mut f32,
    z10_out: &mut f32,
    z11_out: &mut f32,
    unclamped_xl: &mut Vec4F,
    unclamped_xh: &mut Vec4F,
) -> bool {
    debug_assert!((n as usize) <= weights.len() && (n as usize) <= colors.len());
    let n = (n as usize).min(weights.len()).min(colors.len());

    let mut z00 = 0.0f32;
    let mut z10 = 0.0f32;
    let mut z11 = 0.0f32;
    let mut q00_r = 0.0f32;
    let mut q00_g = 0.0f32;
    let mut q00_b = 0.0f32;

    for i in 0..n {
        let sel = weights[i] as u32;
        debug_assert!(sel < num_weights);
        let sw = ls_tab_entry(selector_weights, sel as usize);

        z00 += sw[0];
        z10 += sw[1];
        z11 += sw[2];

        let w = sw[3];

        q00_r += w * colors[i][0] as f32;
        q00_g += w * colors[i][1] as f32;
        q00_b += w * colors[i][2] as f32;
    }

    let q10_r = t_r - q00_r;
    let q10_g = t_g - q00_g;
    let q10_b = t_b - q00_b;

    let z01 = z10;

    let mut det = z00 * z11 - z01 * z10;
    if det.abs() < 1e-8f32 {
        return false;
    }

    det = 1.0 / det;

    let iz00 = z11 * det;
    let iz01 = -z01 * det;
    let iz10 = -z10 * det;
    let iz11 = z00 * det;

    let uhr = iz00 * q00_r + iz01 * q10_r;
    let ulr = iz10 * q00_r + iz11 * q10_r;
    let uhg = iz00 * q00_g + iz01 * q10_g;
    let ulg = iz10 * q00_g + iz11 * q10_g;
    let uhb = iz00 * q00_b + iz01 * q10_b;
    let ulb = iz10 * q00_b + iz11 * q10_b;

    xh[0] = clampf(uhr, 0.0, 255.0);
    xl[0] = clampf(ulr, 0.0, 255.0);

    xh[1] = clampf(uhg, 0.0, 255.0);
    xl[1] = clampf(ulg, 0.0, 255.0);

    xh[2] = clampf(uhb, 0.0, 255.0);
    xl[2] = clampf(ulb, 0.0, 255.0);

    *z00_out = z00;
    *z10_out = z10;
    *z11_out = z11;
    unclamped_xh[0] = uhr;
    unclamped_xl[0] = ulr;
    unclamped_xh[1] = uhg;
    unclamped_xl[1] = ulg;
    unclamped_xh[2] = uhb;
    unclamped_xl[2] = ulb;

    xh[3] = 0.0;
    xl[3] = 0.0;

    true
}

/// C++ `bc7f::compute_least_squares_endpoints_4D` (`basisu_transcoder.cpp`): RGBA least squares endpoints of the `n` colors,
/// clamped to [0, 255]. `t_r/g/b/a` are the channel sums. Returns false (outputs untouched) for a singular system.
///
/// PORTING NOTE: as [`compute_least_squares_endpoints_1d`] (`n` clamped to the slice lengths).
pub fn compute_least_squares_endpoints_4d(
    n: u32,
    weights: &[u8],
    num_weights: u32,
    selector_weights: &[Vec4F],
    xl: &mut Vec4F,
    xh: &mut Vec4F,
    colors: &[ColorRgba],
    t_r: f32,
    t_g: f32,
    t_b: f32,
    t_a: f32,
) -> bool {
    debug_assert!((n as usize) <= weights.len() && (n as usize) <= colors.len());
    let n = (n as usize).min(weights.len()).min(colors.len());

    let mut z00 = 0.0f32;
    let mut z10 = 0.0f32;
    let mut z11 = 0.0f32;
    let mut q00_r = 0.0f32;
    let mut q00_g = 0.0f32;
    let mut q00_b = 0.0f32;
    let mut q00_a = 0.0f32;

    for i in 0..n {
        let sel = weights[i] as u32;
        debug_assert!(sel < num_weights);
        let sw = ls_tab_entry(selector_weights, sel as usize);

        z00 += sw[0];
        z10 += sw[1];
        z11 += sw[2];

        let w = sw[3];

        q00_r += w * colors[i][0] as f32;
        q00_g += w * colors[i][1] as f32;
        q00_b += w * colors[i][2] as f32;
        q00_a += w * colors[i][3] as f32;
    }

    let q10_r = t_r - q00_r;
    let q10_g = t_g - q00_g;
    let q10_b = t_b - q00_b;
    let q10_a = t_a - q00_a;

    let z01 = z10;

    let mut det = z00 * z11 - z01 * z10;
    if det.abs() < 1e-8f32 {
        return false;
    }

    det = 1.0 / det;

    let iz00 = z11 * det;
    let iz01 = -z01 * det;
    let iz10 = -z10 * det;
    let iz11 = z00 * det;

    xh[0] = clampf(iz00 * q00_r + iz01 * q10_r, 0.0, 255.0);
    xl[0] = clampf(iz10 * q00_r + iz11 * q10_r, 0.0, 255.0);

    xh[1] = clampf(iz00 * q00_g + iz01 * q10_g, 0.0, 255.0);
    xl[1] = clampf(iz10 * q00_g + iz11 * q10_g, 0.0, 255.0);

    xh[2] = clampf(iz00 * q00_b + iz01 * q10_b, 0.0, 255.0);
    xl[2] = clampf(iz10 * q00_b + iz11 * q10_b, 0.0, 255.0);

    xh[3] = clampf(iz00 * q00_a + iz01 * q10_a, 0.0, 255.0);
    xl[3] = clampf(iz10 * q00_a + iz11 * q10_a, 0.0, 255.0);

    true
}

// C++ SIMD paths not ported: `bc7_proj_minmax_indices_sse41` and
// `eval_weights_mode6_rgb_sse41` (basisu_transcoder.cpp).

/// C++ `bc7f::bc7_sse(int pr, int lr, int dr, int w)` (`basisu_transcoder.cpp`): single channel squared error of pixel `pr` against
/// the BC7 interpolation `lr + ((dr * w + 32) >> 6)`.
#[inline]
#[must_use]
pub fn bc7_sse_1(pr: i32, lr: i32, dr: i32, w: i32) -> u32 {
    debug_assert!((0..=64).contains(&w));
    let re = pr - (lr + ((dr * w + 32) >> 6));
    (re * re) as u32
}

/// C++ `bc7f::bc7_sse(pr, pg, pb, lr, lg, lb, dr, dg, db, w)` (`basisu_transcoder.cpp`): RGB squared error.
#[inline]
#[must_use]
pub fn bc7_sse_3(pr: i32, pg: i32, pb: i32, lr: i32, lg: i32, lb: i32, dr: i32, dg: i32, db: i32, w: i32) -> u32 {
    debug_assert!((0..=64).contains(&w));
    let re = pr - (lr + ((dr * w + 32) >> 6));
    let ge = pg - (lg + ((dg * w + 32) >> 6));
    let be = pb - (lb + ((db * w + 32) >> 6));
    ((re * re) + (ge * ge) + (be * be)) as u32
}

/// C++ `bc7f::bc7_sse(pr, pg, pb, pa, lr, lg, lb, la, dr, dg, db, da, w)` (`basisu_transcoder.cpp`): RGBA squared error.
#[inline]
#[must_use]
pub fn bc7_sse_4(
    pr: i32,
    pg: i32,
    pb: i32,
    pa: i32,
    lr: i32,
    lg: i32,
    lb: i32,
    la: i32,
    dr: i32,
    dg: i32,
    db: i32,
    da: i32,
    w: i32,
) -> u32 {
    debug_assert!((0..=64).contains(&w));
    let re = pr - (lr + ((dr * w + 32) >> 6));
    let ge = pg - (lg + ((dg * w + 32) >> 6));
    let be = pb - (lb + ((db * w + 32) >> 6));
    let ae = pa - (la + ((da * w + 32) >> 6));
    ((re * re) + (ge * ge) + (be * be) + (ae * ae)) as u32
}

/// C++ `bc7f::eval_weights_mode6_rgb` (`basisu_transcoder.cpp`): 4-bit weights of the RGB pixels against the mode 6 endpoints
/// (7-bit `lr..hb` + p-bits `p0` / `p1`).
pub fn eval_weights_mode6_rgb(
    pixels: &[ColorRgba; 16],
    weights: &mut [u8; 16], // 4-bits
    lr: i32,
    lg: i32,
    lb: i32,
    hr: i32,
    hg: i32,
    hb: i32,
    p0: u32,
    p1: u32,
) {
    let lr = from_7_p(lr as u32, p0) as i32;
    let lg = from_7_p(lg as u32, p0) as i32;
    let lb = from_7_p(lb as u32, p0) as i32;
    let hr = from_7_p(hr as u32, p1) as i32;
    let hg = from_7_p(hg as u32, p1) as i32;
    let hb = from_7_p(hb as u32, p1) as i32;

    let dr = hr - lr;
    let dg = hg - lg;
    let db = hb - lb;

    let f = 15.0f32 / ((dr * dr + dg * dg + db * db) as f32 + 0.000_001_25f32);

    let sofs = -(lr * dr + lg * dg + lb * db);

    for i in (0..16).step_by(4) {
        let mut sel0 = ((pixels[i][0] as i32 * dr + pixels[i][1] as i32 * dg + pixels[i][2] as i32 * db + sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel1 =
            ((pixels[i + 1][0] as i32 * dr + pixels[i + 1][1] as i32 * dg + pixels[i + 1][2] as i32 * db + sofs) as f32
                * f
                + 0.5) as i32;
        let mut sel2 =
            ((pixels[i + 2][0] as i32 * dr + pixels[i + 2][1] as i32 * dg + pixels[i + 2][2] as i32 * db + sofs) as f32
                * f
                + 0.5) as i32;
        let mut sel3 =
            ((pixels[i + 3][0] as i32 * dr + pixels[i + 3][1] as i32 * dg + pixels[i + 3][2] as i32 * db + sofs) as f32
                * f
                + 0.5) as i32;

        if (sel0 as u32) > 15 {
            sel0 = (!sel0 >> 31) & 15;
        }
        if (sel1 as u32) > 15 {
            sel1 = (!sel1 >> 31) & 15;
        }
        if (sel2 as u32) > 15 {
            sel2 = (!sel2 >> 31) & 15;
        }
        if (sel3 as u32) > 15 {
            sel3 = (!sel3 >> 31) & 15;
        }

        weights[i] = sel0 as u8;
        weights[i + 1] = sel1 as u8;
        weights[i + 2] = sel2 as u8;
        weights[i + 3] = sel3 as u8;
    }
}

/// C++ `bc7f::eval_weights_mode6_rgb_sse` (`basisu_transcoder.cpp`): [`eval_weights_mode6_rgb`] plus the RGBA SSE of the
/// result (the packed alphas are assumed 127, as in the C++).
pub fn eval_weights_mode6_rgb_sse(
    pixels: &[ColorRgba; 16],
    weights: &mut [u8; 16], // 4-bits
    lr: i32,
    lg: i32,
    lb: i32,
    hr: i32,
    hg: i32,
    hb: i32,
    p0: u32,
    p1: u32,
) -> u32 {
    let lr = from_7_p(lr as u32, p0) as i32;
    let lg = from_7_p(lg as u32, p0) as i32;
    let lb = from_7_p(lb as u32, p0) as i32;
    let hr = from_7_p(hr as u32, p1) as i32;
    let hg = from_7_p(hg as u32, p1) as i32;
    let hb = from_7_p(hb as u32, p1) as i32;

    // assumes packed a's are always 127
    let la = from_7_p(127, p0) as i32;
    let ha = from_7_p(127, p1) as i32;
    let da = ha - la;

    let dr = hr - lr;
    let dg = hg - lg;
    let db = hb - lb;

    let f = 15.0f32 / ((dr * dr + dg * dg + db * db) as f32 + 0.000_001_25f32);

    let sofs = -(lr * dr + lg * dg + lb * db);

    let mut sse: u32 = 0;

    for i in (0..16).step_by(4) {
        let mut sel0 = ((pixels[i][0] as i32 * dr + pixels[i][1] as i32 * dg + pixels[i][2] as i32 * db + sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel1 =
            ((pixels[i + 1][0] as i32 * dr + pixels[i + 1][1] as i32 * dg + pixels[i + 1][2] as i32 * db + sofs) as f32
                * f
                + 0.5) as i32;
        let mut sel2 =
            ((pixels[i + 2][0] as i32 * dr + pixels[i + 2][1] as i32 * dg + pixels[i + 2][2] as i32 * db + sofs) as f32
                * f
                + 0.5) as i32;
        let mut sel3 =
            ((pixels[i + 3][0] as i32 * dr + pixels[i + 3][1] as i32 * dg + pixels[i + 3][2] as i32 * db + sofs) as f32
                * f
                + 0.5) as i32;

        if (sel0 as u32) > 15 {
            sel0 = (!sel0 >> 31) & 15;
        }
        if (sel1 as u32) > 15 {
            sel1 = (!sel1 >> 31) & 15;
        }
        if (sel2 as u32) > 15 {
            sel2 = (!sel2 >> 31) & 15;
        }
        if (sel3 as u32) > 15 {
            sel3 = (!sel3 >> 31) & 15;
        }

        weights[i] = sel0 as u8;
        weights[i + 1] = sel1 as u8;
        weights[i + 2] = sel2 as u8;
        weights[i + 3] = sel3 as u8;

        // sel0..sel3 are in 0..=15 here.
        sse += bc7_sse_4(
            pixels[i][0] as i32,
            pixels[i][1] as i32,
            pixels[i][2] as i32,
            pixels[i][3] as i32,
            lr,
            lg,
            lb,
            la,
            dr,
            dg,
            db,
            da,
            G_BC7_WEIGHTS4[sel0 as usize] as i32,
        );
        sse += bc7_sse_4(
            pixels[i + 1][0] as i32,
            pixels[i + 1][1] as i32,
            pixels[i + 1][2] as i32,
            pixels[i + 1][3] as i32,
            lr,
            lg,
            lb,
            la,
            dr,
            dg,
            db,
            da,
            G_BC7_WEIGHTS4[sel1 as usize] as i32,
        );
        sse += bc7_sse_4(
            pixels[i + 2][0] as i32,
            pixels[i + 2][1] as i32,
            pixels[i + 2][2] as i32,
            pixels[i + 2][3] as i32,
            lr,
            lg,
            lb,
            la,
            dr,
            dg,
            db,
            da,
            G_BC7_WEIGHTS4[sel2 as usize] as i32,
        );
        sse += bc7_sse_4(
            pixels[i + 3][0] as i32,
            pixels[i + 3][1] as i32,
            pixels[i + 3][2] as i32,
            pixels[i + 3][3] as i32,
            lr,
            lg,
            lb,
            la,
            dr,
            dg,
            db,
            da,
            G_BC7_WEIGHTS4[sel3 as usize] as i32,
        );
    }

    sse
}

/// C++ `bc7f::eval_weights_mode6_rgba` (`basisu_transcoder.cpp`): 4-bit weights of the RGBA pixels against the mode 6
/// endpoints (7-bit `lr..la` / `hr..ha` + p-bits `p0` / `p1`; the C++ takes the p-bits as `int` here).
pub fn eval_weights_mode6_rgba(
    pixels: &[ColorRgba; 16],
    weights: &mut [u8; 16], // 4-bits
    lr: i32,
    lg: i32,
    lb: i32,
    la: i32,
    p0: i32,
    hr: i32,
    hg: i32,
    hb: i32,
    ha: i32,
    p1: i32,
) {
    let lr = from_7_p(lr as u32, p0 as u32) as i32;
    let lg = from_7_p(lg as u32, p0 as u32) as i32;
    let lb = from_7_p(lb as u32, p0 as u32) as i32;
    let la = from_7_p(la as u32, p0 as u32) as i32;
    let hr = from_7_p(hr as u32, p1 as u32) as i32;
    let hg = from_7_p(hg as u32, p1 as u32) as i32;
    let hb = from_7_p(hb as u32, p1 as u32) as i32;
    let ha = from_7_p(ha as u32, p1 as u32) as i32;

    let dr = hr - lr;
    let dg = hg - lg;
    let db = hb - lb;
    let da = ha - la;

    let f = 15.0f32 / ((dr * dr + dg * dg + db * db + da * da) as f32 + 0.000_001_25f32);

    let sofs = -(lr * dr + lg * dg + lb * db + la * da);

    for i in (0..16).step_by(4) {
        let mut sel0 = ((pixels[i][0] as i32 * dr
            + pixels[i][1] as i32 * dg
            + pixels[i][2] as i32 * db
            + pixels[i][3] as i32 * da
            + sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel1 = ((pixels[i + 1][0] as i32 * dr
            + pixels[i + 1][1] as i32 * dg
            + pixels[i + 1][2] as i32 * db
            + pixels[i + 1][3] as i32 * da
            + sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel2 = ((pixels[i + 2][0] as i32 * dr
            + pixels[i + 2][1] as i32 * dg
            + pixels[i + 2][2] as i32 * db
            + pixels[i + 2][3] as i32 * da
            + sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel3 = ((pixels[i + 3][0] as i32 * dr
            + pixels[i + 3][1] as i32 * dg
            + pixels[i + 3][2] as i32 * db
            + pixels[i + 3][3] as i32 * da
            + sofs) as f32
            * f
            + 0.5) as i32;

        if (sel0 as u32) > 15 {
            sel0 = (!sel0 >> 31) & 15;
        }
        if (sel1 as u32) > 15 {
            sel1 = (!sel1 >> 31) & 15;
        }
        if (sel2 as u32) > 15 {
            sel2 = (!sel2 >> 31) & 15;
        }
        if (sel3 as u32) > 15 {
            sel3 = (!sel3 >> 31) & 15;
        }

        weights[i] = sel0 as u8;
        weights[i + 1] = sel1 as u8;
        weights[i + 2] = sel2 as u8;
        weights[i + 3] = sel3 as u8;
    }
}

/// C++ `bc7f::eval_weights_mode6_rgba_sse` (`basisu_transcoder.cpp`): [`eval_weights_mode6_rgba`] plus the RGBA SSE.
pub fn eval_weights_mode6_rgba_sse(
    pixels: &[ColorRgba; 16],
    weights: &mut [u8; 16], // 4-bits
    lr: i32,
    lg: i32,
    lb: i32,
    la: i32,
    p0: i32,
    hr: i32,
    hg: i32,
    hb: i32,
    ha: i32,
    p1: i32,
) -> u32 {
    let lr = from_7_p(lr as u32, p0 as u32) as i32;
    let lg = from_7_p(lg as u32, p0 as u32) as i32;
    let lb = from_7_p(lb as u32, p0 as u32) as i32;
    let la = from_7_p(la as u32, p0 as u32) as i32;
    let hr = from_7_p(hr as u32, p1 as u32) as i32;
    let hg = from_7_p(hg as u32, p1 as u32) as i32;
    let hb = from_7_p(hb as u32, p1 as u32) as i32;
    let ha = from_7_p(ha as u32, p1 as u32) as i32;

    let dr = hr - lr;
    let dg = hg - lg;
    let db = hb - lb;
    let da = ha - la;

    let f = 15.0f32 / ((dr * dr + dg * dg + db * db + da * da) as f32 + 0.000_001_25f32);

    let sofs = -(lr * dr + lg * dg + lb * db + la * da);

    let mut sse: u32 = 0;

    for i in (0..16).step_by(4) {
        let mut sel0 = ((pixels[i][0] as i32 * dr
            + pixels[i][1] as i32 * dg
            + pixels[i][2] as i32 * db
            + pixels[i][3] as i32 * da
            + sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel1 = ((pixels[i + 1][0] as i32 * dr
            + pixels[i + 1][1] as i32 * dg
            + pixels[i + 1][2] as i32 * db
            + pixels[i + 1][3] as i32 * da
            + sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel2 = ((pixels[i + 2][0] as i32 * dr
            + pixels[i + 2][1] as i32 * dg
            + pixels[i + 2][2] as i32 * db
            + pixels[i + 2][3] as i32 * da
            + sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel3 = ((pixels[i + 3][0] as i32 * dr
            + pixels[i + 3][1] as i32 * dg
            + pixels[i + 3][2] as i32 * db
            + pixels[i + 3][3] as i32 * da
            + sofs) as f32
            * f
            + 0.5) as i32;

        if (sel0 as u32) > 15 {
            sel0 = (!sel0 >> 31) & 15;
        }
        if (sel1 as u32) > 15 {
            sel1 = (!sel1 >> 31) & 15;
        }
        if (sel2 as u32) > 15 {
            sel2 = (!sel2 >> 31) & 15;
        }
        if (sel3 as u32) > 15 {
            sel3 = (!sel3 >> 31) & 15;
        }

        weights[i] = sel0 as u8;
        weights[i + 1] = sel1 as u8;
        weights[i + 2] = sel2 as u8;
        weights[i + 3] = sel3 as u8;

        // sel0..sel3 are in 0..=15 here.
        sse += bc7_sse_4(
            pixels[i][0] as i32,
            pixels[i][1] as i32,
            pixels[i][2] as i32,
            pixels[i][3] as i32,
            lr,
            lg,
            lb,
            la,
            dr,
            dg,
            db,
            da,
            G_BC7_WEIGHTS4[sel0 as usize] as i32,
        );
        sse += bc7_sse_4(
            pixels[i + 1][0] as i32,
            pixels[i + 1][1] as i32,
            pixels[i + 1][2] as i32,
            pixels[i + 1][3] as i32,
            lr,
            lg,
            lb,
            la,
            dr,
            dg,
            db,
            da,
            G_BC7_WEIGHTS4[sel1 as usize] as i32,
        );
        sse += bc7_sse_4(
            pixels[i + 2][0] as i32,
            pixels[i + 2][1] as i32,
            pixels[i + 2][2] as i32,
            pixels[i + 2][3] as i32,
            lr,
            lg,
            lb,
            la,
            dr,
            dg,
            db,
            da,
            G_BC7_WEIGHTS4[sel2 as usize] as i32,
        );
        sse += bc7_sse_4(
            pixels[i + 3][0] as i32,
            pixels[i + 3][1] as i32,
            pixels[i + 3][2] as i32,
            pixels[i + 3][3] as i32,
            lr,
            lg,
            lb,
            la,
            dr,
            dg,
            db,
            da,
            G_BC7_WEIGHTS4[sel3 as usize] as i32,
        );
    }

    sse
}

/// C++ `bc7f::eval_weights_mode1_rgb` (`basisu_transcoder.cpp`): 3-bit weights against the two mode 1 subsets (6-bit
/// endpoints, one shared p-bit per subset); bit `i` of `subset_bitmask` is pixel `i`'s subset.
pub fn eval_weights_mode1_rgb(
    pixels: &[ColorRgba; 16],
    weights: &mut [u8; 16], // 3-bits
    blr: &[u32; 2],
    blg: &[u32; 2],
    blb: &[u32; 2],
    bhr: &[u32; 2],
    bhg: &[u32; 2],
    bhb: &[u32; 2],
    pbits: &[u32; 2],
    subset_bitmask: u32,
) {
    let mut lr = [0i32; 2];
    let mut lg = [0i32; 2];
    let mut lb = [0i32; 2];
    let mut hr = [0i32; 2];
    let mut hg = [0i32; 2];
    let mut hb = [0i32; 2];
    let mut dr = [0i32; 2];
    let mut dg = [0i32; 2];
    let mut db = [0i32; 2];

    for s in 0..2 {
        lr[s] = from_6_p(blr[s], pbits[s]) as i32;
        lg[s] = from_6_p(blg[s], pbits[s]) as i32;
        lb[s] = from_6_p(blb[s], pbits[s]) as i32;

        hr[s] = from_6_p(bhr[s], pbits[s]) as i32;
        hg[s] = from_6_p(bhg[s], pbits[s]) as i32;
        hb[s] = from_6_p(bhb[s], pbits[s]) as i32;

        dr[s] = hr[s] - lr[s];
        dg[s] = hg[s] - lg[s];
        db[s] = hb[s] - lb[s];
    }

    let f: [f32; 2] = [
        7.0f32 / ((dr[0] * dr[0] + dg[0] * dg[0] + db[0] * db[0]) as f32 + 0.000_001_25f32),
        7.0f32 / ((dr[1] * dr[1] + dg[1] * dg[1] + db[1] * db[1]) as f32 + 0.000_001_25f32),
    ];

    let sofs: [i32; 2] = [lr[0] * dr[0] + lg[0] * dg[0] + lb[0] * db[0], lr[1] * dr[1] + lg[1] * dg[1] + lb[1] * db[1]];

    for i in 0..16 {
        let subset_index = ((subset_bitmask >> i) & 1) as usize;

        let mut sel = (((pixels[i][0] as i32) * dr[subset_index]
            + (pixels[i][1] as i32) * dg[subset_index]
            + (pixels[i][2] as i32) * db[subset_index]
            - sofs[subset_index]) as f32
            * f[subset_index]
            + 0.5) as i32;

        if (sel as u32) > 7 {
            sel = (!sel >> 31) & 7;
        }

        weights[i] = sel as u8;
    }
}

/// C++ `bc7f::eval_weights_mode1_rgb_sse` (`basisu_transcoder.cpp`): [`eval_weights_mode1_rgb`] plus the RGB SSE.
pub fn eval_weights_mode1_rgb_sse(
    pixels: &[ColorRgba; 16],
    weights: &mut [u8; 16], // 3-bits
    blr: &[u32; 2],
    blg: &[u32; 2],
    blb: &[u32; 2],
    bhr: &[u32; 2],
    bhg: &[u32; 2],
    bhb: &[u32; 2],
    pbits: &[u32; 2],
    subset_bitmask: u32,
) -> u32 {
    let mut lr = [0i32; 2];
    let mut lg = [0i32; 2];
    let mut lb = [0i32; 2];
    let mut hr = [0i32; 2];
    let mut hg = [0i32; 2];
    let mut hb = [0i32; 2];
    let mut dr = [0i32; 2];
    let mut dg = [0i32; 2];
    let mut db = [0i32; 2];

    for s in 0..2 {
        lr[s] = from_6_p(blr[s], pbits[s]) as i32;
        lg[s] = from_6_p(blg[s], pbits[s]) as i32;
        lb[s] = from_6_p(blb[s], pbits[s]) as i32;

        hr[s] = from_6_p(bhr[s], pbits[s]) as i32;
        hg[s] = from_6_p(bhg[s], pbits[s]) as i32;
        hb[s] = from_6_p(bhb[s], pbits[s]) as i32;

        dr[s] = hr[s] - lr[s];
        dg[s] = hg[s] - lg[s];
        db[s] = hb[s] - lb[s];
    }

    let f: [f32; 2] = [
        7.0f32 / ((dr[0] * dr[0] + dg[0] * dg[0] + db[0] * db[0]) as f32 + 0.000_001_25f32),
        7.0f32 / ((dr[1] * dr[1] + dg[1] * dg[1] + db[1] * db[1]) as f32 + 0.000_001_25f32),
    ];

    let sofs: [i32; 2] = [lr[0] * dr[0] + lg[0] * dg[0] + lb[0] * db[0], lr[1] * dr[1] + lg[1] * dg[1] + lb[1] * db[1]];

    let mut sse: u32 = 0;

    for i in 0..16 {
        let subset_index = ((subset_bitmask >> i) & 1) as usize;

        let mut sel = (((pixels[i][0] as i32) * dr[subset_index]
            + (pixels[i][1] as i32) * dg[subset_index]
            + (pixels[i][2] as i32) * db[subset_index]
            - sofs[subset_index]) as f32
            * f[subset_index]
            + 0.5) as i32;

        if (sel as u32) > 7 {
            sel = (!sel >> 31) & 7;
        }

        weights[i] = sel as u8;

        // sel is in 0..=7 here.
        sse += bc7_sse_3(
            pixels[i][0] as i32,
            pixels[i][1] as i32,
            pixels[i][2] as i32,
            lr[subset_index],
            lg[subset_index],
            lb[subset_index],
            dr[subset_index],
            dg[subset_index],
            db[subset_index],
            G_BC7_WEIGHTS3[sel as usize] as i32,
        );
    }

    sse
}

/// C++ `bc7f::eval_weights_mode7_rgba` (`basisu_transcoder.cpp`): 2-bit weights against the two mode 7 subsets (5-bit RGBA
/// endpoints, unique p-bits `pbits[s * 2 + 0/1]`); bit `i` of `subset_bitmask` is pixel `i`'s subset.
pub fn eval_weights_mode7_rgba(
    pixels: &[ColorRgba; 16],
    weights: &mut [u8; 16], // 2-bits
    blr: &[u32; 2],
    blg: &[u32; 2],
    blb: &[u32; 2],
    bla: &[u32; 2],
    bhr: &[u32; 2],
    bhg: &[u32; 2],
    bhb: &[u32; 2],
    bha: &[u32; 2],
    pbits: &[u32; 4],
    subset_bitmask: u32,
) {
    let mut lr = [0i32; 2];
    let mut lg = [0i32; 2];
    let mut lb = [0i32; 2];
    let mut la = [0i32; 2];
    let mut hr = [0i32; 2];
    let mut hg = [0i32; 2];
    let mut hb = [0i32; 2];
    let mut ha = [0i32; 2];
    let mut dr = [0i32; 2];
    let mut dg = [0i32; 2];
    let mut db = [0i32; 2];
    let mut da = [0i32; 2];

    for s in 0..2 {
        let l_pbit = pbits[s * 2];
        let h_pbit = pbits[s * 2 + 1];

        lr[s] = from_5_p(blr[s], l_pbit) as i32;
        lg[s] = from_5_p(blg[s], l_pbit) as i32;
        lb[s] = from_5_p(blb[s], l_pbit) as i32;
        la[s] = from_5_p(bla[s], l_pbit) as i32;

        hr[s] = from_5_p(bhr[s], h_pbit) as i32;
        hg[s] = from_5_p(bhg[s], h_pbit) as i32;
        hb[s] = from_5_p(bhb[s], h_pbit) as i32;
        ha[s] = from_5_p(bha[s], h_pbit) as i32;

        dr[s] = hr[s] - lr[s];
        dg[s] = hg[s] - lg[s];
        db[s] = hb[s] - lb[s];
        da[s] = ha[s] - la[s];
    }

    let f: [f32; 2] = [
        3.0f32 / ((dr[0] * dr[0] + dg[0] * dg[0] + db[0] * db[0] + da[0] * da[0]) as f32 + 0.000_001_25f32),
        3.0f32 / ((dr[1] * dr[1] + dg[1] * dg[1] + db[1] * db[1] + da[1] * da[1]) as f32 + 0.000_001_25f32),
    ];

    let sofs: [i32; 2] = [
        lr[0] * dr[0] + lg[0] * dg[0] + lb[0] * db[0] + la[0] * da[0],
        lr[1] * dr[1] + lg[1] * dg[1] + lb[1] * db[1] + la[1] * da[1],
    ];

    for i in 0..16 {
        let subset_index = ((subset_bitmask >> i) & 1) as usize;

        let mut sel = (((pixels[i][0] as i32) * dr[subset_index]
            + (pixels[i][1] as i32) * dg[subset_index]
            + (pixels[i][2] as i32) * db[subset_index]
            + (pixels[i][3] as i32) * da[subset_index]
            - sofs[subset_index]) as f32
            * f[subset_index]
            + 0.5) as i32;

        if (sel as u32) > 3 {
            sel = (!sel >> 31) & 3;
        }

        weights[i] = sel as u8;
    }
}

/// C++ `bc7f::eval_weights_mode7_rgba_sse` (`basisu_transcoder.cpp`): [`eval_weights_mode7_rgba`] plus the RGBA SSE.
pub fn eval_weights_mode7_rgba_sse(
    pixels: &[ColorRgba; 16],
    weights: &mut [u8; 16], // 2-bits
    blr: &[u32; 2],
    blg: &[u32; 2],
    blb: &[u32; 2],
    bla: &[u32; 2],
    bhr: &[u32; 2],
    bhg: &[u32; 2],
    bhb: &[u32; 2],
    bha: &[u32; 2],
    pbits: &[u32; 4],
    subset_bitmask: u32,
) -> u32 {
    let mut lr = [0i32; 2];
    let mut lg = [0i32; 2];
    let mut lb = [0i32; 2];
    let mut la = [0i32; 2];
    let mut hr = [0i32; 2];
    let mut hg = [0i32; 2];
    let mut hb = [0i32; 2];
    let mut ha = [0i32; 2];
    let mut dr = [0i32; 2];
    let mut dg = [0i32; 2];
    let mut db = [0i32; 2];
    let mut da = [0i32; 2];

    for s in 0..2 {
        let l_pbit = pbits[s * 2];
        let h_pbit = pbits[s * 2 + 1];

        lr[s] = from_5_p(blr[s], l_pbit) as i32;
        lg[s] = from_5_p(blg[s], l_pbit) as i32;
        lb[s] = from_5_p(blb[s], l_pbit) as i32;
        la[s] = from_5_p(bla[s], l_pbit) as i32;

        hr[s] = from_5_p(bhr[s], h_pbit) as i32;
        hg[s] = from_5_p(bhg[s], h_pbit) as i32;
        hb[s] = from_5_p(bhb[s], h_pbit) as i32;
        ha[s] = from_5_p(bha[s], h_pbit) as i32;

        dr[s] = hr[s] - lr[s];
        dg[s] = hg[s] - lg[s];
        db[s] = hb[s] - lb[s];
        da[s] = ha[s] - la[s];
    }

    let f: [f32; 2] = [
        3.0f32 / ((dr[0] * dr[0] + dg[0] * dg[0] + db[0] * db[0] + da[0] * da[0]) as f32 + 0.000_001_25f32),
        3.0f32 / ((dr[1] * dr[1] + dg[1] * dg[1] + db[1] * db[1] + da[1] * da[1]) as f32 + 0.000_001_25f32),
    ];

    let sofs: [i32; 2] = [
        lr[0] * dr[0] + lg[0] * dg[0] + lb[0] * db[0] + la[0] * da[0],
        lr[1] * dr[1] + lg[1] * dg[1] + lb[1] * db[1] + la[1] * da[1],
    ];

    let mut sse: u32 = 0;

    for i in 0..16 {
        let subset_index = ((subset_bitmask >> i) & 1) as usize;

        let mut sel = (((pixels[i][0] as i32) * dr[subset_index]
            + (pixels[i][1] as i32) * dg[subset_index]
            + (pixels[i][2] as i32) * db[subset_index]
            + (pixels[i][3] as i32) * da[subset_index]
            - sofs[subset_index]) as f32
            * f[subset_index]
            + 0.5) as i32;

        if (sel as u32) > 3 {
            sel = (!sel >> 31) & 3;
        }

        weights[i] = sel as u8;

        // sel is in 0..=3 here.
        sse += bc7_sse_4(
            pixels[i][0] as i32,
            pixels[i][1] as i32,
            pixels[i][2] as i32,
            pixels[i][3] as i32,
            lr[subset_index],
            lg[subset_index],
            lb[subset_index],
            la[subset_index],
            dr[subset_index],
            dg[subset_index],
            db[subset_index],
            da[subset_index],
            G_BC7_WEIGHTS2[sel as usize] as i32,
        );
    }

    sse
}

/// C++ `bc7f::eval_weights_mode3_rgb` (`basisu_transcoder.cpp`): 2-bit weights against the two mode 3 subsets (7-bit
/// endpoints, unique p-bits `pbits[s * 2 + 0/1]`); bit `i` of `subset_bitmask` is pixel `i`'s subset.
pub fn eval_weights_mode3_rgb(
    pixels: &[ColorRgba; 16],
    weights: &mut [u8; 16], // 2-bits
    blr: &[u32; 2],
    blg: &[u32; 2],
    blb: &[u32; 2],
    bhr: &[u32; 2],
    bhg: &[u32; 2],
    bhb: &[u32; 2],
    pbits: &[u32; 4],
    subset_bitmask: u32,
) {
    let mut lr = [0i32; 2];
    let mut lg = [0i32; 2];
    let mut lb = [0i32; 2];
    let mut hr = [0i32; 2];
    let mut hg = [0i32; 2];
    let mut hb = [0i32; 2];
    let mut dr = [0i32; 2];
    let mut dg = [0i32; 2];
    let mut db = [0i32; 2];

    for s in 0..2 {
        lr[s] = from_7_p(blr[s], pbits[s * 2]) as i32;
        lg[s] = from_7_p(blg[s], pbits[s * 2]) as i32;
        lb[s] = from_7_p(blb[s], pbits[s * 2]) as i32;

        hr[s] = from_7_p(bhr[s], pbits[s * 2 + 1]) as i32;
        hg[s] = from_7_p(bhg[s], pbits[s * 2 + 1]) as i32;
        hb[s] = from_7_p(bhb[s], pbits[s * 2 + 1]) as i32;

        dr[s] = hr[s] - lr[s];
        dg[s] = hg[s] - lg[s];
        db[s] = hb[s] - lb[s];
    }

    let f: [f32; 2] = [
        3.0f32 / ((dr[0] * dr[0] + dg[0] * dg[0] + db[0] * db[0]) as f32 + 0.000_001_25f32),
        3.0f32 / ((dr[1] * dr[1] + dg[1] * dg[1] + db[1] * db[1]) as f32 + 0.000_001_25f32),
    ];

    let sofs: [i32; 2] = [lr[0] * dr[0] + lg[0] * dg[0] + lb[0] * db[0], lr[1] * dr[1] + lg[1] * dg[1] + lb[1] * db[1]];

    for i in 0..16 {
        let subset_index = ((subset_bitmask >> i) & 1) as usize;

        let mut sel = (((pixels[i][0] as i32) * dr[subset_index]
            + (pixels[i][1] as i32) * dg[subset_index]
            + (pixels[i][2] as i32) * db[subset_index]
            - sofs[subset_index]) as f32
            * f[subset_index]
            + 0.5) as i32;

        if (sel as u32) > 3 {
            sel = (!sel >> 31) & 3;
        }

        weights[i] = sel as u8;
    }
}

/// C++ `bc7f::eval_weights_mode3_rgb_sse` (`basisu_transcoder.cpp`): [`eval_weights_mode3_rgb`] plus the RGB SSE.
pub fn eval_weights_mode3_rgb_sse(
    pixels: &[ColorRgba; 16],
    weights: &mut [u8; 16], // 2-bits
    blr: &[u32; 2],
    blg: &[u32; 2],
    blb: &[u32; 2],
    bhr: &[u32; 2],
    bhg: &[u32; 2],
    bhb: &[u32; 2],
    pbits: &[u32; 4],
    subset_bitmask: u32,
) -> u32 {
    let mut lr = [0i32; 2];
    let mut lg = [0i32; 2];
    let mut lb = [0i32; 2];
    let mut hr = [0i32; 2];
    let mut hg = [0i32; 2];
    let mut hb = [0i32; 2];
    let mut dr = [0i32; 2];
    let mut dg = [0i32; 2];
    let mut db = [0i32; 2];

    for s in 0..2 {
        lr[s] = from_7_p(blr[s], pbits[s * 2]) as i32;
        lg[s] = from_7_p(blg[s], pbits[s * 2]) as i32;
        lb[s] = from_7_p(blb[s], pbits[s * 2]) as i32;

        hr[s] = from_7_p(bhr[s], pbits[s * 2 + 1]) as i32;
        hg[s] = from_7_p(bhg[s], pbits[s * 2 + 1]) as i32;
        hb[s] = from_7_p(bhb[s], pbits[s * 2 + 1]) as i32;

        dr[s] = hr[s] - lr[s];
        dg[s] = hg[s] - lg[s];
        db[s] = hb[s] - lb[s];
    }

    let f: [f32; 2] = [
        3.0f32 / ((dr[0] * dr[0] + dg[0] * dg[0] + db[0] * db[0]) as f32 + 0.000_001_25f32),
        3.0f32 / ((dr[1] * dr[1] + dg[1] * dg[1] + db[1] * db[1]) as f32 + 0.000_001_25f32),
    ];

    let sofs: [i32; 2] = [lr[0] * dr[0] + lg[0] * dg[0] + lb[0] * db[0], lr[1] * dr[1] + lg[1] * dg[1] + lb[1] * db[1]];

    let mut sse: u32 = 0;

    for i in 0..16 {
        let subset_index = ((subset_bitmask >> i) & 1) as usize;

        let mut sel = (((pixels[i][0] as i32) * dr[subset_index]
            + (pixels[i][1] as i32) * dg[subset_index]
            + (pixels[i][2] as i32) * db[subset_index]
            - sofs[subset_index]) as f32
            * f[subset_index]
            + 0.5) as i32;

        if (sel as u32) > 3 {
            sel = (!sel >> 31) & 3;
        }

        weights[i] = sel as u8;

        // sel is in 0..=3 here.
        sse += bc7_sse_3(
            pixels[i][0] as i32,
            pixels[i][1] as i32,
            pixels[i][2] as i32,
            lr[subset_index],
            lg[subset_index],
            lb[subset_index],
            dr[subset_index],
            dg[subset_index],
            db[subset_index],
            G_BC7_WEIGHTS2[sel as usize] as i32,
        );
    }

    sse
}

/// C++ `bc7f::eval_weights_mode0_rgb` (`basisu_transcoder.cpp`): 3-bit weights against the three mode 0 subsets (4-bit
/// endpoints, unique p-bits `pbits[s * 2 + 0/1]`) of 3-subset pattern `pat_index`.
///
/// PORTING NOTE: `pat_index >= 64` is C++ UB (an out-of-bounds table read; asserted `<= 15`); here the table index is
/// masked with `& 63` (no panic). Caller errors only.
pub fn eval_weights_mode0_rgb(
    pixels: &[ColorRgba; 16],
    weights: &mut [u8; 16], // 3-bits
    blr: &[u32; 3],
    blg: &[u32; 3],
    blb: &[u32; 3],
    bhr: &[u32; 3],
    bhg: &[u32; 3],
    bhb: &[u32; 3],
    pbits: &[u32; 6],
    pat_index: u32,
) {
    debug_assert!(pat_index <= 15);
    let mut lr = [0i32; 3];
    let mut lg = [0i32; 3];
    let mut lb = [0i32; 3];
    let mut hr = [0i32; 3];
    let mut hg = [0i32; 3];
    let mut hb = [0i32; 3];
    let mut dr = [0i32; 3];
    let mut dg = [0i32; 3];
    let mut db = [0i32; 3];

    for s in 0..3 {
        lr[s] = from_4(blr[s], pbits[s * 2]) as i32;
        lg[s] = from_4(blg[s], pbits[s * 2]) as i32;
        lb[s] = from_4(blb[s], pbits[s * 2]) as i32;

        hr[s] = from_4(bhr[s], pbits[s * 2 + 1]) as i32;
        hg[s] = from_4(bhg[s], pbits[s * 2 + 1]) as i32;
        hb[s] = from_4(bhb[s], pbits[s * 2 + 1]) as i32;

        dr[s] = hr[s] - lr[s];
        dg[s] = hg[s] - lg[s];
        db[s] = hb[s] - lb[s];
    }

    let f: [f32; 3] = [
        7.0f32 / ((dr[0] * dr[0] + dg[0] * dg[0] + db[0] * db[0]) as f32 + 0.000_001_25f32),
        7.0f32 / ((dr[1] * dr[1] + dg[1] * dg[1] + db[1] * db[1]) as f32 + 0.000_001_25f32),
        7.0f32 / ((dr[2] * dr[2] + dg[2] * dg[2] + db[2] * db[2]) as f32 + 0.000_001_25f32),
    ];

    let sofs: [i32; 3] = [
        lr[0] * dr[0] + lg[0] * dg[0] + lb[0] * db[0],
        lr[1] * dr[1] + lg[1] * dg[1] + lb[1] * db[1],
        lr[2] * dr[2] + lg[2] * dg[2] + lb[2] * db[2],
    ];

    let part_map_ofs = ((pat_index & 63) * 16) as usize;

    for i in 0..16 {
        // The 3-subset table holds 0..=2.
        let subset_index = G_BC7_PARTITION3[part_map_ofs + i] as usize;

        let mut sel = ((pixels[i][0] as i32 * dr[subset_index]
            + pixels[i][1] as i32 * dg[subset_index]
            + pixels[i][2] as i32 * db[subset_index]
            - sofs[subset_index]) as f32
            * f[subset_index]
            + 0.5) as i32;

        if (sel as u32) > 7 {
            sel = (!sel >> 31) & 7;
        }

        weights[i] = sel as u8;
    }
}

/// C++ `bc7f::eval_weights_mode0_rgb_sse` (`basisu_transcoder.cpp`): [`eval_weights_mode0_rgb`] plus the RGB SSE.
///
/// PORTING NOTE: as [`eval_weights_mode0_rgb`] (`pat_index & 63`).
pub fn eval_weights_mode0_rgb_sse(
    pixels: &[ColorRgba; 16],
    weights: &mut [u8; 16], // 3-bits
    blr: &[u32; 3],
    blg: &[u32; 3],
    blb: &[u32; 3],
    bhr: &[u32; 3],
    bhg: &[u32; 3],
    bhb: &[u32; 3],
    pbits: &[u32; 6],
    pat_index: u32,
) -> u32 {
    debug_assert!(pat_index <= 15);
    let mut lr = [0i32; 3];
    let mut lg = [0i32; 3];
    let mut lb = [0i32; 3];
    let mut hr = [0i32; 3];
    let mut hg = [0i32; 3];
    let mut hb = [0i32; 3];
    let mut dr = [0i32; 3];
    let mut dg = [0i32; 3];
    let mut db = [0i32; 3];

    for s in 0..3 {
        lr[s] = from_4(blr[s], pbits[s * 2]) as i32;
        lg[s] = from_4(blg[s], pbits[s * 2]) as i32;
        lb[s] = from_4(blb[s], pbits[s * 2]) as i32;

        hr[s] = from_4(bhr[s], pbits[s * 2 + 1]) as i32;
        hg[s] = from_4(bhg[s], pbits[s * 2 + 1]) as i32;
        hb[s] = from_4(bhb[s], pbits[s * 2 + 1]) as i32;

        dr[s] = hr[s] - lr[s];
        dg[s] = hg[s] - lg[s];
        db[s] = hb[s] - lb[s];
    }

    let f: [f32; 3] = [
        7.0f32 / ((dr[0] * dr[0] + dg[0] * dg[0] + db[0] * db[0]) as f32 + 0.000_001_25f32),
        7.0f32 / ((dr[1] * dr[1] + dg[1] * dg[1] + db[1] * db[1]) as f32 + 0.000_001_25f32),
        7.0f32 / ((dr[2] * dr[2] + dg[2] * dg[2] + db[2] * db[2]) as f32 + 0.000_001_25f32),
    ];

    let sofs: [i32; 3] = [
        lr[0] * dr[0] + lg[0] * dg[0] + lb[0] * db[0],
        lr[1] * dr[1] + lg[1] * dg[1] + lb[1] * db[1],
        lr[2] * dr[2] + lg[2] * dg[2] + lb[2] * db[2],
    ];

    let part_map_ofs = ((pat_index & 63) * 16) as usize;

    let mut sse: u32 = 0;

    for i in 0..16 {
        // The 3-subset table holds 0..=2.
        let subset_index = G_BC7_PARTITION3[part_map_ofs + i] as usize;

        let mut sel = ((pixels[i][0] as i32 * dr[subset_index]
            + pixels[i][1] as i32 * dg[subset_index]
            + pixels[i][2] as i32 * db[subset_index]
            - sofs[subset_index]) as f32
            * f[subset_index]
            + 0.5) as i32;

        if (sel as u32) > 7 {
            sel = (!sel >> 31) & 7;
        }

        weights[i] = sel as u8;

        // sel is in 0..=7 here.
        sse += bc7_sse_3(
            pixels[i][0] as i32,
            pixels[i][1] as i32,
            pixels[i][2] as i32,
            lr[subset_index],
            lg[subset_index],
            lb[subset_index],
            dr[subset_index],
            dg[subset_index],
            db[subset_index],
            G_BC7_WEIGHTS3[sel as usize] as i32,
        );
    }

    sse
}

/// C++ `bc7f::eval_weights_mode2_rgb` (`basisu_transcoder.cpp`): 2-bit weights against the three mode 2 subsets (5-bit
/// endpoints, no p-bits) of 3-subset pattern `pat_index`.
///
/// PORTING NOTE: `pat_index >= 64` is C++ UB (an out-of-bounds table read); here the table index is masked with
/// `& 63` (no panic). Caller errors only.
pub fn eval_weights_mode2_rgb(
    pixels: &[ColorRgba; 16],
    weights: &mut [u8; 16], // 2-bits
    blr: &[u32; 3],
    blg: &[u32; 3],
    blb: &[u32; 3],
    bhr: &[u32; 3],
    bhg: &[u32; 3],
    bhb: &[u32; 3],
    pat_index: u32,
) {
    let mut lr = [0i32; 3];
    let mut lg = [0i32; 3];
    let mut lb = [0i32; 3];
    let mut hr = [0i32; 3];
    let mut hg = [0i32; 3];
    let mut hb = [0i32; 3];
    let mut dr = [0i32; 3];
    let mut dg = [0i32; 3];
    let mut db = [0i32; 3];

    for s in 0..3 {
        lr[s] = from_5(blr[s]) as i32;
        lg[s] = from_5(blg[s]) as i32;
        lb[s] = from_5(blb[s]) as i32;

        hr[s] = from_5(bhr[s]) as i32;
        hg[s] = from_5(bhg[s]) as i32;
        hb[s] = from_5(bhb[s]) as i32;

        dr[s] = hr[s] - lr[s];
        dg[s] = hg[s] - lg[s];
        db[s] = hb[s] - lb[s];
    }

    let f: [f32; 3] = [
        3.0f32 / ((dr[0] * dr[0] + dg[0] * dg[0] + db[0] * db[0]) as f32 + 0.000_001_25f32),
        3.0f32 / ((dr[1] * dr[1] + dg[1] * dg[1] + db[1] * db[1]) as f32 + 0.000_001_25f32),
        3.0f32 / ((dr[2] * dr[2] + dg[2] * dg[2] + db[2] * db[2]) as f32 + 0.000_001_25f32),
    ];

    let sofs: [i32; 3] = [
        lr[0] * dr[0] + lg[0] * dg[0] + lb[0] * db[0],
        lr[1] * dr[1] + lg[1] * dg[1] + lb[1] * db[1],
        lr[2] * dr[2] + lg[2] * dg[2] + lb[2] * db[2],
    ];

    let part_map_ofs = ((pat_index & 63) * 16) as usize;

    for i in 0..16 {
        // The 3-subset table holds 0..=2.
        let subset_index = G_BC7_PARTITION3[part_map_ofs + i] as usize;

        let mut sel = ((pixels[i][0] as i32 * dr[subset_index]
            + pixels[i][1] as i32 * dg[subset_index]
            + pixels[i][2] as i32 * db[subset_index]
            - sofs[subset_index]) as f32
            * f[subset_index]
            + 0.5) as i32;

        if (sel as u32) > 3 {
            sel = (!sel >> 31) & 3;
        }

        weights[i] = sel as u8;
    }
}

/// C++ `bc7f::eval_weights_mode2_rgb_sse` (`basisu_transcoder.cpp`): [`eval_weights_mode2_rgb`] plus the RGB SSE.
///
/// PORTING NOTE: as [`eval_weights_mode2_rgb`] (`pat_index & 63`).
pub fn eval_weights_mode2_rgb_sse(
    pixels: &[ColorRgba; 16],
    weights: &mut [u8; 16], // 2-bits
    blr: &[u32; 3],
    blg: &[u32; 3],
    blb: &[u32; 3],
    bhr: &[u32; 3],
    bhg: &[u32; 3],
    bhb: &[u32; 3],
    pat_index: u32,
) -> u32 {
    let mut lr = [0i32; 3];
    let mut lg = [0i32; 3];
    let mut lb = [0i32; 3];
    let mut hr = [0i32; 3];
    let mut hg = [0i32; 3];
    let mut hb = [0i32; 3];
    let mut dr = [0i32; 3];
    let mut dg = [0i32; 3];
    let mut db = [0i32; 3];

    for s in 0..3 {
        lr[s] = from_5(blr[s]) as i32;
        lg[s] = from_5(blg[s]) as i32;
        lb[s] = from_5(blb[s]) as i32;

        hr[s] = from_5(bhr[s]) as i32;
        hg[s] = from_5(bhg[s]) as i32;
        hb[s] = from_5(bhb[s]) as i32;

        dr[s] = hr[s] - lr[s];
        dg[s] = hg[s] - lg[s];
        db[s] = hb[s] - lb[s];
    }

    let f: [f32; 3] = [
        3.0f32 / ((dr[0] * dr[0] + dg[0] * dg[0] + db[0] * db[0]) as f32 + 0.000_001_25f32),
        3.0f32 / ((dr[1] * dr[1] + dg[1] * dg[1] + db[1] * db[1]) as f32 + 0.000_001_25f32),
        3.0f32 / ((dr[2] * dr[2] + dg[2] * dg[2] + db[2] * db[2]) as f32 + 0.000_001_25f32),
    ];

    let sofs: [i32; 3] = [
        lr[0] * dr[0] + lg[0] * dg[0] + lb[0] * db[0],
        lr[1] * dr[1] + lg[1] * dg[1] + lb[1] * db[1],
        lr[2] * dr[2] + lg[2] * dg[2] + lb[2] * db[2],
    ];

    let part_map_ofs = ((pat_index & 63) * 16) as usize;

    let mut sse: u32 = 0;

    for i in 0..16 {
        // The 3-subset table holds 0..=2.
        let subset_index = G_BC7_PARTITION3[part_map_ofs + i] as usize;

        let mut sel = ((pixels[i][0] as i32 * dr[subset_index]
            + pixels[i][1] as i32 * dg[subset_index]
            + pixels[i][2] as i32 * db[subset_index]
            - sofs[subset_index]) as f32
            * f[subset_index]
            + 0.5) as i32;

        if (sel as u32) > 3 {
            sel = (!sel >> 31) & 3;
        }

        weights[i] = sel as u8;

        // sel is in 0..=3 here.
        sse += bc7_sse_3(
            pixels[i][0] as i32,
            pixels[i][1] as i32,
            pixels[i][2] as i32,
            lr[subset_index],
            lg[subset_index],
            lb[subset_index],
            dr[subset_index],
            dg[subset_index],
            db[subset_index],
            G_BC7_WEIGHTS2[sel as usize] as i32,
        );
    }

    sse
}

/// C++ `bc7f::eval_weights_mode4_3bit_rgb` (`basisu_transcoder.cpp`): 3-bit RGB weights against the mode 4 5-bit RGB
/// endpoints.
pub fn eval_weights_mode4_3bit_rgb(
    pixels: &[ColorRgba; 16],
    weights0: &mut [u8; 16], // 3-bits
    lr: i32,
    lg: i32,
    lb: i32,
    hr: i32,
    hg: i32,
    hb: i32,
) {
    let lr = from_5(lr as u32) as i32;
    let lg = from_5(lg as u32) as i32;
    let lb = from_5(lb as u32) as i32;
    let hr = from_5(hr as u32) as i32;
    let hg = from_5(hg as u32) as i32;
    let hb = from_5(hb as u32) as i32;

    let dr = hr - lr;
    let dg = hg - lg;
    let db = hb - lb;

    let f = 7.0f32 / ((dr * dr + dg * dg + db * db) as f32 + 0.000_001_25f32);

    let sofs = lr * dr + lg * dg + lb * db;

    for i in (0..16).step_by(4) {
        let mut sel0 = ((pixels[i][0] as i32 * dr + pixels[i][1] as i32 * dg + pixels[i][2] as i32 * db - sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel1 = ((pixels[i + 1][0] as i32 * dr + pixels[i + 1][1] as i32 * dg + pixels[i + 1][2] as i32 * db
            - sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel2 = ((pixels[i + 2][0] as i32 * dr + pixels[i + 2][1] as i32 * dg + pixels[i + 2][2] as i32 * db
            - sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel3 = ((pixels[i + 3][0] as i32 * dr + pixels[i + 3][1] as i32 * dg + pixels[i + 3][2] as i32 * db
            - sofs) as f32
            * f
            + 0.5) as i32;

        if (sel0 as u32) > 7 {
            sel0 = (!sel0 >> 31) & 7;
        }
        if (sel1 as u32) > 7 {
            sel1 = (!sel1 >> 31) & 7;
        }
        if (sel2 as u32) > 7 {
            sel2 = (!sel2 >> 31) & 7;
        }
        if (sel3 as u32) > 7 {
            sel3 = (!sel3 >> 31) & 7;
        }

        weights0[i] = sel0 as u8;
        weights0[i + 1] = sel1 as u8;
        weights0[i + 2] = sel2 as u8;
        weights0[i + 3] = sel3 as u8;
    }
}

/// C++ `bc7f::eval_weights_mode4_3bit_rgb_sse` (`basisu_transcoder.cpp`): [`eval_weights_mode4_3bit_rgb`] plus the RGB SSE.
pub fn eval_weights_mode4_3bit_rgb_sse(
    pixels: &[ColorRgba; 16],
    weights0: &mut [u8; 16], // 3-bits
    lr: i32,
    lg: i32,
    lb: i32,
    hr: i32,
    hg: i32,
    hb: i32,
) -> u32 {
    let lr = from_5(lr as u32) as i32;
    let lg = from_5(lg as u32) as i32;
    let lb = from_5(lb as u32) as i32;
    let hr = from_5(hr as u32) as i32;
    let hg = from_5(hg as u32) as i32;
    let hb = from_5(hb as u32) as i32;

    let dr = hr - lr;
    let dg = hg - lg;
    let db = hb - lb;

    let f = 7.0f32 / ((dr * dr + dg * dg + db * db) as f32 + 0.000_001_25f32);

    let sofs = lr * dr + lg * dg + lb * db;

    let mut sse: u32 = 0;

    for i in (0..16).step_by(4) {
        let mut sel0 = ((pixels[i][0] as i32 * dr + pixels[i][1] as i32 * dg + pixels[i][2] as i32 * db - sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel1 = ((pixels[i + 1][0] as i32 * dr + pixels[i + 1][1] as i32 * dg + pixels[i + 1][2] as i32 * db
            - sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel2 = ((pixels[i + 2][0] as i32 * dr + pixels[i + 2][1] as i32 * dg + pixels[i + 2][2] as i32 * db
            - sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel3 = ((pixels[i + 3][0] as i32 * dr + pixels[i + 3][1] as i32 * dg + pixels[i + 3][2] as i32 * db
            - sofs) as f32
            * f
            + 0.5) as i32;

        if (sel0 as u32) > 7 {
            sel0 = (!sel0 >> 31) & 7;
        }
        if (sel1 as u32) > 7 {
            sel1 = (!sel1 >> 31) & 7;
        }
        if (sel2 as u32) > 7 {
            sel2 = (!sel2 >> 31) & 7;
        }
        if (sel3 as u32) > 7 {
            sel3 = (!sel3 >> 31) & 7;
        }

        weights0[i] = sel0 as u8;
        weights0[i + 1] = sel1 as u8;
        weights0[i + 2] = sel2 as u8;
        weights0[i + 3] = sel3 as u8;

        // sel0..sel3 are in 0..=7 here.
        sse += bc7_sse_3(
            pixels[i][0] as i32,
            pixels[i][1] as i32,
            pixels[i][2] as i32,
            lr,
            lg,
            lb,
            dr,
            dg,
            db,
            G_BC7_WEIGHTS3[sel0 as usize] as i32,
        );
        sse += bc7_sse_3(
            pixels[i + 1][0] as i32,
            pixels[i + 1][1] as i32,
            pixels[i + 1][2] as i32,
            lr,
            lg,
            lb,
            dr,
            dg,
            db,
            G_BC7_WEIGHTS3[sel1 as usize] as i32,
        );
        sse += bc7_sse_3(
            pixels[i + 2][0] as i32,
            pixels[i + 2][1] as i32,
            pixels[i + 2][2] as i32,
            lr,
            lg,
            lb,
            dr,
            dg,
            db,
            G_BC7_WEIGHTS3[sel2 as usize] as i32,
        );
        sse += bc7_sse_3(
            pixels[i + 3][0] as i32,
            pixels[i + 3][1] as i32,
            pixels[i + 3][2] as i32,
            lr,
            lg,
            lb,
            dr,
            dg,
            db,
            G_BC7_WEIGHTS3[sel3 as usize] as i32,
        );
    }

    sse
}

/// C++ `bc7f::eval_weights_mode4_2bit_rgb` (`basisu_transcoder.cpp`): 2-bit RGB weights against the mode 4 5-bit RGB
/// endpoints.
pub fn eval_weights_mode4_2bit_rgb(
    pixels: &[ColorRgba; 16],
    weights0: &mut [u8; 16], // 2-bits
    lr: i32,
    lg: i32,
    lb: i32,
    hr: i32,
    hg: i32,
    hb: i32,
) {
    let lr = from_5(lr as u32) as i32;
    let lg = from_5(lg as u32) as i32;
    let lb = from_5(lb as u32) as i32;
    let hr = from_5(hr as u32) as i32;
    let hg = from_5(hg as u32) as i32;
    let hb = from_5(hb as u32) as i32;

    let dr = hr - lr;
    let dg = hg - lg;
    let db = hb - lb;

    let f = 3.0f32 / ((dr * dr + dg * dg + db * db) as f32 + 0.000_001_25f32);

    let sofs = lr * dr + lg * dg + lb * db;

    for i in (0..16).step_by(4) {
        let mut sel0 = ((pixels[i][0] as i32 * dr + pixels[i][1] as i32 * dg + pixels[i][2] as i32 * db - sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel1 = ((pixels[i + 1][0] as i32 * dr + pixels[i + 1][1] as i32 * dg + pixels[i + 1][2] as i32 * db
            - sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel2 = ((pixels[i + 2][0] as i32 * dr + pixels[i + 2][1] as i32 * dg + pixels[i + 2][2] as i32 * db
            - sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel3 = ((pixels[i + 3][0] as i32 * dr + pixels[i + 3][1] as i32 * dg + pixels[i + 3][2] as i32 * db
            - sofs) as f32
            * f
            + 0.5) as i32;

        if (sel0 as u32) > 3 {
            sel0 = (!sel0 >> 31) & 3;
        }
        if (sel1 as u32) > 3 {
            sel1 = (!sel1 >> 31) & 3;
        }
        if (sel2 as u32) > 3 {
            sel2 = (!sel2 >> 31) & 3;
        }
        if (sel3 as u32) > 3 {
            sel3 = (!sel3 >> 31) & 3;
        }

        weights0[i] = sel0 as u8;
        weights0[i + 1] = sel1 as u8;
        weights0[i + 2] = sel2 as u8;
        weights0[i + 3] = sel3 as u8;
    }
}

/// C++ `bc7f::eval_weights_mode4_2bit_rgb_sse` (`basisu_transcoder.cpp`): [`eval_weights_mode4_2bit_rgb`] plus the RGB SSE.
pub fn eval_weights_mode4_2bit_rgb_sse(
    pixels: &[ColorRgba; 16],
    weights0: &mut [u8; 16], // 2-bits
    lr: i32,
    lg: i32,
    lb: i32,
    hr: i32,
    hg: i32,
    hb: i32,
) -> u32 {
    let lr = from_5(lr as u32) as i32;
    let lg = from_5(lg as u32) as i32;
    let lb = from_5(lb as u32) as i32;
    let hr = from_5(hr as u32) as i32;
    let hg = from_5(hg as u32) as i32;
    let hb = from_5(hb as u32) as i32;

    let dr = hr - lr;
    let dg = hg - lg;
    let db = hb - lb;

    let f = 3.0f32 / ((dr * dr + dg * dg + db * db) as f32 + 0.000_001_25f32);

    let sofs = lr * dr + lg * dg + lb * db;

    let mut sse: u32 = 0;

    for i in (0..16).step_by(4) {
        let mut sel0 = ((pixels[i][0] as i32 * dr + pixels[i][1] as i32 * dg + pixels[i][2] as i32 * db - sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel1 = ((pixels[i + 1][0] as i32 * dr + pixels[i + 1][1] as i32 * dg + pixels[i + 1][2] as i32 * db
            - sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel2 = ((pixels[i + 2][0] as i32 * dr + pixels[i + 2][1] as i32 * dg + pixels[i + 2][2] as i32 * db
            - sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel3 = ((pixels[i + 3][0] as i32 * dr + pixels[i + 3][1] as i32 * dg + pixels[i + 3][2] as i32 * db
            - sofs) as f32
            * f
            + 0.5) as i32;

        if (sel0 as u32) > 3 {
            sel0 = (!sel0 >> 31) & 3;
        }
        if (sel1 as u32) > 3 {
            sel1 = (!sel1 >> 31) & 3;
        }
        if (sel2 as u32) > 3 {
            sel2 = (!sel2 >> 31) & 3;
        }
        if (sel3 as u32) > 3 {
            sel3 = (!sel3 >> 31) & 3;
        }

        weights0[i] = sel0 as u8;
        weights0[i + 1] = sel1 as u8;
        weights0[i + 2] = sel2 as u8;
        weights0[i + 3] = sel3 as u8;

        // sel0..sel3 are in 0..=3 here.
        sse += bc7_sse_3(
            pixels[i][0] as i32,
            pixels[i][1] as i32,
            pixels[i][2] as i32,
            lr,
            lg,
            lb,
            dr,
            dg,
            db,
            G_BC7_WEIGHTS2[sel0 as usize] as i32,
        );
        sse += bc7_sse_3(
            pixels[i + 1][0] as i32,
            pixels[i + 1][1] as i32,
            pixels[i + 1][2] as i32,
            lr,
            lg,
            lb,
            dr,
            dg,
            db,
            G_BC7_WEIGHTS2[sel1 as usize] as i32,
        );
        sse += bc7_sse_3(
            pixels[i + 2][0] as i32,
            pixels[i + 2][1] as i32,
            pixels[i + 2][2] as i32,
            lr,
            lg,
            lb,
            dr,
            dg,
            db,
            G_BC7_WEIGHTS2[sel2 as usize] as i32,
        );
        sse += bc7_sse_3(
            pixels[i + 3][0] as i32,
            pixels[i + 3][1] as i32,
            pixels[i + 3][2] as i32,
            lr,
            lg,
            lb,
            dr,
            dg,
            db,
            G_BC7_WEIGHTS2[sel3 as usize] as i32,
        );
    }

    sse
}

/// C++ `bc7f::eval_weights_mode4_2bit_a` (`basisu_transcoder.cpp`): 2-bit alpha weights against the mode 4 6-bit alpha
/// endpoints. `da` may be negative or 0 (then `f` is negative / huge, as in the C++).
pub fn eval_weights_mode4_2bit_a(
    pixels: &[ColorRgba; 16],
    weights1: &mut [u8; 16], // 2-bits
    la: i32,
    ha: i32,
) {
    let la = from_6(la as u32) as i32;
    let ha = from_6(ha as u32) as i32;

    let da = ha - la;

    let f = 3.0f32 / (da as f32 + 0.000_001_25f32);

    for i in (0..16).step_by(4) {
        let mut sel0 = ((pixels[i][3] as i32 - la) as f32 * f + 0.5) as i32;
        let mut sel1 = ((pixels[i + 1][3] as i32 - la) as f32 * f + 0.5) as i32;
        let mut sel2 = ((pixels[i + 2][3] as i32 - la) as f32 * f + 0.5) as i32;
        let mut sel3 = ((pixels[i + 3][3] as i32 - la) as f32 * f + 0.5) as i32;

        if (sel0 as u32) > 3 {
            sel0 = (!sel0 >> 31) & 3;
        }
        if (sel1 as u32) > 3 {
            sel1 = (!sel1 >> 31) & 3;
        }
        if (sel2 as u32) > 3 {
            sel2 = (!sel2 >> 31) & 3;
        }
        if (sel3 as u32) > 3 {
            sel3 = (!sel3 >> 31) & 3;
        }

        weights1[i] = sel0 as u8;
        weights1[i + 1] = sel1 as u8;
        weights1[i + 2] = sel2 as u8;
        weights1[i + 3] = sel3 as u8;
    }
}

/// C++ `bc7f::eval_weights_mode4_2bit_a_sse` (`basisu_transcoder.cpp`): [`eval_weights_mode4_2bit_a`] plus the alpha SSE.
pub fn eval_weights_mode4_2bit_a_sse(
    pixels: &[ColorRgba; 16],
    weights1: &mut [u8; 16], // 2-bits
    la: i32,
    ha: i32,
) -> u32 {
    let la = from_6(la as u32) as i32;
    let ha = from_6(ha as u32) as i32;

    let da = ha - la;

    let f = 3.0f32 / (da as f32 + 0.000_001_25f32);

    let mut sse: u32 = 0;

    for i in (0..16).step_by(4) {
        let mut sel0 = ((pixels[i][3] as i32 - la) as f32 * f + 0.5) as i32;
        let mut sel1 = ((pixels[i + 1][3] as i32 - la) as f32 * f + 0.5) as i32;
        let mut sel2 = ((pixels[i + 2][3] as i32 - la) as f32 * f + 0.5) as i32;
        let mut sel3 = ((pixels[i + 3][3] as i32 - la) as f32 * f + 0.5) as i32;

        if (sel0 as u32) > 3 {
            sel0 = (!sel0 >> 31) & 3;
        }
        if (sel1 as u32) > 3 {
            sel1 = (!sel1 >> 31) & 3;
        }
        if (sel2 as u32) > 3 {
            sel2 = (!sel2 >> 31) & 3;
        }
        if (sel3 as u32) > 3 {
            sel3 = (!sel3 >> 31) & 3;
        }

        weights1[i] = sel0 as u8;
        weights1[i + 1] = sel1 as u8;
        weights1[i + 2] = sel2 as u8;
        weights1[i + 3] = sel3 as u8;

        // sel0..sel3 are in 0..=3 here.
        sse += bc7_sse_1(pixels[i][3] as i32, la, da, G_BC7_WEIGHTS2[sel0 as usize] as i32);
        sse += bc7_sse_1(pixels[i + 1][3] as i32, la, da, G_BC7_WEIGHTS2[sel1 as usize] as i32);
        sse += bc7_sse_1(pixels[i + 2][3] as i32, la, da, G_BC7_WEIGHTS2[sel2 as usize] as i32);
        sse += bc7_sse_1(pixels[i + 3][3] as i32, la, da, G_BC7_WEIGHTS2[sel3 as usize] as i32);
    }

    sse
}

/// C++ `bc7f::eval_weights_mode4_3bit_a` (`basisu_transcoder.cpp`): 3-bit alpha weights against the mode 4 6-bit alpha
/// endpoints.
pub fn eval_weights_mode4_3bit_a(
    pixels: &[ColorRgba; 16],
    weights1: &mut [u8; 16], // 3-bits
    la: i32,
    ha: i32,
) {
    let la = from_6(la as u32) as i32;
    let ha = from_6(ha as u32) as i32;

    let da = ha - la;

    let f = 7.0f32 / (da as f32 + 0.000_001_25f32);

    for i in (0..16).step_by(4) {
        let mut sel0 = ((pixels[i][3] as i32 - la) as f32 * f + 0.5) as i32;
        let mut sel1 = ((pixels[i + 1][3] as i32 - la) as f32 * f + 0.5) as i32;
        let mut sel2 = ((pixels[i + 2][3] as i32 - la) as f32 * f + 0.5) as i32;
        let mut sel3 = ((pixels[i + 3][3] as i32 - la) as f32 * f + 0.5) as i32;

        if (sel0 as u32) > 7 {
            sel0 = (!sel0 >> 31) & 7;
        }
        if (sel1 as u32) > 7 {
            sel1 = (!sel1 >> 31) & 7;
        }
        if (sel2 as u32) > 7 {
            sel2 = (!sel2 >> 31) & 7;
        }
        if (sel3 as u32) > 7 {
            sel3 = (!sel3 >> 31) & 7;
        }

        weights1[i] = sel0 as u8;
        weights1[i + 1] = sel1 as u8;
        weights1[i + 2] = sel2 as u8;
        weights1[i + 3] = sel3 as u8;
    }
}

/// C++ `bc7f::eval_weights_mode4_3bit_a_sse` (`basisu_transcoder.cpp`): [`eval_weights_mode4_3bit_a`] plus the alpha SSE.
pub fn eval_weights_mode4_3bit_a_sse(
    pixels: &[ColorRgba; 16],
    weights1: &mut [u8; 16], // 3-bits
    la: i32,
    ha: i32,
) -> u32 {
    let la = from_6(la as u32) as i32;
    let ha = from_6(ha as u32) as i32;

    let da = ha - la;

    let f = 7.0f32 / (da as f32 + 0.000_001_25f32);

    let mut sse: u32 = 0;

    for i in (0..16).step_by(4) {
        let mut sel0 = ((pixels[i][3] as i32 - la) as f32 * f + 0.5) as i32;
        let mut sel1 = ((pixels[i + 1][3] as i32 - la) as f32 * f + 0.5) as i32;
        let mut sel2 = ((pixels[i + 2][3] as i32 - la) as f32 * f + 0.5) as i32;
        let mut sel3 = ((pixels[i + 3][3] as i32 - la) as f32 * f + 0.5) as i32;

        if (sel0 as u32) > 7 {
            sel0 = (!sel0 >> 31) & 7;
        }
        if (sel1 as u32) > 7 {
            sel1 = (!sel1 >> 31) & 7;
        }
        if (sel2 as u32) > 7 {
            sel2 = (!sel2 >> 31) & 7;
        }
        if (sel3 as u32) > 7 {
            sel3 = (!sel3 >> 31) & 7;
        }

        weights1[i] = sel0 as u8;
        weights1[i + 1] = sel1 as u8;
        weights1[i + 2] = sel2 as u8;
        weights1[i + 3] = sel3 as u8;

        // sel0..sel3 are in 0..=7 here.
        sse += bc7_sse_1(pixels[i][3] as i32, la, da, G_BC7_WEIGHTS3[sel0 as usize] as i32);
        sse += bc7_sse_1(pixels[i + 1][3] as i32, la, da, G_BC7_WEIGHTS3[sel1 as usize] as i32);
        sse += bc7_sse_1(pixels[i + 2][3] as i32, la, da, G_BC7_WEIGHTS3[sel2 as usize] as i32);
        sse += bc7_sse_1(pixels[i + 3][3] as i32, la, da, G_BC7_WEIGHTS3[sel3 as usize] as i32);
    }

    sse
}

/// C++ `bc7f::eval_weights_mode5_2bit_rgb` (`basisu_transcoder.cpp`): 2-bit RGB weights against the mode 5 7-bit RGB
/// endpoints.
pub fn eval_weights_mode5_2bit_rgb(
    pixels: &[ColorRgba; 16],
    weights0: &mut [u8; 16], // 2-bits
    lr: i32,
    lg: i32,
    lb: i32,
    hr: i32,
    hg: i32,
    hb: i32,
) {
    let lr = from_7(lr as u32) as i32;
    let lg = from_7(lg as u32) as i32;
    let lb = from_7(lb as u32) as i32;
    let hr = from_7(hr as u32) as i32;
    let hg = from_7(hg as u32) as i32;
    let hb = from_7(hb as u32) as i32;

    let dr = hr - lr;
    let dg = hg - lg;
    let db = hb - lb;

    let f = 3.0f32 / ((dr * dr + dg * dg + db * db) as f32 + 0.000_001_25f32);

    let sofs = lr * dr + lg * dg + lb * db;

    for i in (0..16).step_by(4) {
        let mut sel0 = ((pixels[i][0] as i32 * dr + pixels[i][1] as i32 * dg + pixels[i][2] as i32 * db - sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel1 = ((pixels[i + 1][0] as i32 * dr + pixels[i + 1][1] as i32 * dg + pixels[i + 1][2] as i32 * db
            - sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel2 = ((pixels[i + 2][0] as i32 * dr + pixels[i + 2][1] as i32 * dg + pixels[i + 2][2] as i32 * db
            - sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel3 = ((pixels[i + 3][0] as i32 * dr + pixels[i + 3][1] as i32 * dg + pixels[i + 3][2] as i32 * db
            - sofs) as f32
            * f
            + 0.5) as i32;

        if (sel0 as u32) > 3 {
            sel0 = (!sel0 >> 31) & 3;
        }
        if (sel1 as u32) > 3 {
            sel1 = (!sel1 >> 31) & 3;
        }
        if (sel2 as u32) > 3 {
            sel2 = (!sel2 >> 31) & 3;
        }
        if (sel3 as u32) > 3 {
            sel3 = (!sel3 >> 31) & 3;
        }

        weights0[i] = sel0 as u8;
        weights0[i + 1] = sel1 as u8;
        weights0[i + 2] = sel2 as u8;
        weights0[i + 3] = sel3 as u8;
    }
}

/// C++ `bc7f::eval_weights_mode5_2bit_rgb_sse` (`basisu_transcoder.cpp`): [`eval_weights_mode5_2bit_rgb`] plus the RGB SSE.
pub fn eval_weights_mode5_2bit_rgb_sse(
    pixels: &[ColorRgba; 16],
    weights0: &mut [u8; 16], // 2-bits
    lr: i32,
    lg: i32,
    lb: i32,
    hr: i32,
    hg: i32,
    hb: i32,
) -> u32 {
    let lr = from_7(lr as u32) as i32;
    let lg = from_7(lg as u32) as i32;
    let lb = from_7(lb as u32) as i32;
    let hr = from_7(hr as u32) as i32;
    let hg = from_7(hg as u32) as i32;
    let hb = from_7(hb as u32) as i32;

    let dr = hr - lr;
    let dg = hg - lg;
    let db = hb - lb;

    let f = 3.0f32 / ((dr * dr + dg * dg + db * db) as f32 + 0.000_001_25f32);

    let sofs = lr * dr + lg * dg + lb * db;

    let mut sse: u32 = 0;

    for i in (0..16).step_by(4) {
        let mut sel0 = ((pixels[i][0] as i32 * dr + pixels[i][1] as i32 * dg + pixels[i][2] as i32 * db - sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel1 = ((pixels[i + 1][0] as i32 * dr + pixels[i + 1][1] as i32 * dg + pixels[i + 1][2] as i32 * db
            - sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel2 = ((pixels[i + 2][0] as i32 * dr + pixels[i + 2][1] as i32 * dg + pixels[i + 2][2] as i32 * db
            - sofs) as f32
            * f
            + 0.5) as i32;
        let mut sel3 = ((pixels[i + 3][0] as i32 * dr + pixels[i + 3][1] as i32 * dg + pixels[i + 3][2] as i32 * db
            - sofs) as f32
            * f
            + 0.5) as i32;

        if (sel0 as u32) > 3 {
            sel0 = (!sel0 >> 31) & 3;
        }
        if (sel1 as u32) > 3 {
            sel1 = (!sel1 >> 31) & 3;
        }
        if (sel2 as u32) > 3 {
            sel2 = (!sel2 >> 31) & 3;
        }
        if (sel3 as u32) > 3 {
            sel3 = (!sel3 >> 31) & 3;
        }

        weights0[i] = sel0 as u8;
        weights0[i + 1] = sel1 as u8;
        weights0[i + 2] = sel2 as u8;
        weights0[i + 3] = sel3 as u8;

        // sel0..sel3 are in 0..=3 here.
        sse += bc7_sse_3(
            pixels[i][0] as i32,
            pixels[i][1] as i32,
            pixels[i][2] as i32,
            lr,
            lg,
            lb,
            dr,
            dg,
            db,
            G_BC7_WEIGHTS2[sel0 as usize] as i32,
        );
        sse += bc7_sse_3(
            pixels[i + 1][0] as i32,
            pixels[i + 1][1] as i32,
            pixels[i + 1][2] as i32,
            lr,
            lg,
            lb,
            dr,
            dg,
            db,
            G_BC7_WEIGHTS2[sel1 as usize] as i32,
        );
        sse += bc7_sse_3(
            pixels[i + 2][0] as i32,
            pixels[i + 2][1] as i32,
            pixels[i + 2][2] as i32,
            lr,
            lg,
            lb,
            dr,
            dg,
            db,
            G_BC7_WEIGHTS2[sel2 as usize] as i32,
        );
        sse += bc7_sse_3(
            pixels[i + 3][0] as i32,
            pixels[i + 3][1] as i32,
            pixels[i + 3][2] as i32,
            lr,
            lg,
            lb,
            dr,
            dg,
            db,
            G_BC7_WEIGHTS2[sel3 as usize] as i32,
        );
    }

    sse
}

/// C++ `bc7f::eval_weights_mode5_2bit_a` (`basisu_transcoder.cpp`): 2-bit alpha weights against the mode 5 8-bit alpha
/// endpoints `la` / `ha` (0..=255, no dequantization).
pub fn eval_weights_mode5_2bit_a(
    pixels: &[ColorRgba; 16],
    weights1: &mut [u8; 16], // 2-bits
    la: i32,
    ha: i32,
) {
    debug_assert!((0..=255).contains(&la) && (0..=255).contains(&ha)); // the callers' range (keeps the ints exact)
    let da = ha - la;

    let f = 3.0f32 / (da as f32 + 0.000_001_25f32);

    for i in (0..16).step_by(4) {
        let mut sel0 = ((pixels[i][3] as i32 - la) as f32 * f + 0.5) as i32;
        let mut sel1 = ((pixels[i + 1][3] as i32 - la) as f32 * f + 0.5) as i32;
        let mut sel2 = ((pixels[i + 2][3] as i32 - la) as f32 * f + 0.5) as i32;
        let mut sel3 = ((pixels[i + 3][3] as i32 - la) as f32 * f + 0.5) as i32;

        if (sel0 as u32) > 3 {
            sel0 = (!sel0 >> 31) & 3;
        }
        if (sel1 as u32) > 3 {
            sel1 = (!sel1 >> 31) & 3;
        }
        if (sel2 as u32) > 3 {
            sel2 = (!sel2 >> 31) & 3;
        }
        if (sel3 as u32) > 3 {
            sel3 = (!sel3 >> 31) & 3;
        }

        weights1[i] = sel0 as u8;
        weights1[i + 1] = sel1 as u8;
        weights1[i + 2] = sel2 as u8;
        weights1[i + 3] = sel3 as u8;
    }
}

/// C++ `bc7f::eval_weights_mode5_2bit_a_sse` (`basisu_transcoder.cpp`): [`eval_weights_mode5_2bit_a`] plus the alpha SSE.
pub fn eval_weights_mode5_2bit_a_sse(
    pixels: &[ColorRgba; 16],
    weights1: &mut [u8; 16], // 2-bits
    la: i32,
    ha: i32,
) -> u32 {
    debug_assert!((0..=255).contains(&la) && (0..=255).contains(&ha)); // the callers' range (keeps the ints exact)
    let da = ha - la;

    let f = 3.0f32 / (da as f32 + 0.000_001_25f32);

    let mut sse: u32 = 0;

    for i in (0..16).step_by(4) {
        let mut sel0 = ((pixels[i][3] as i32 - la) as f32 * f + 0.5) as i32;
        let mut sel1 = ((pixels[i + 1][3] as i32 - la) as f32 * f + 0.5) as i32;
        let mut sel2 = ((pixels[i + 2][3] as i32 - la) as f32 * f + 0.5) as i32;
        let mut sel3 = ((pixels[i + 3][3] as i32 - la) as f32 * f + 0.5) as i32;

        if (sel0 as u32) > 3 {
            sel0 = (!sel0 >> 31) & 3;
        }
        if (sel1 as u32) > 3 {
            sel1 = (!sel1 >> 31) & 3;
        }
        if (sel2 as u32) > 3 {
            sel2 = (!sel2 >> 31) & 3;
        }
        if (sel3 as u32) > 3 {
            sel3 = (!sel3 >> 31) & 3;
        }

        weights1[i] = sel0 as u8;
        weights1[i + 1] = sel1 as u8;
        weights1[i + 2] = sel2 as u8;
        weights1[i + 3] = sel3 as u8;

        // sel0..sel3 are in 0..=3 here.
        sse += bc7_sse_1(pixels[i][3] as i32, la, da, G_BC7_WEIGHTS2[sel0 as usize] as i32);
        sse += bc7_sse_1(pixels[i + 1][3] as i32, la, da, G_BC7_WEIGHTS2[sel1 as usize] as i32);
        sse += bc7_sse_1(pixels[i + 2][3] as i32, la, da, G_BC7_WEIGHTS2[sel2 as usize] as i32);
        sse += bc7_sse_1(pixels[i + 3][3] as i32, la, da, G_BC7_WEIGHTS2[sel3 as usize] as i32);
    }

    sse
}

// C++ `calc_span_est` (basisu_transcoder.cpp) is `#if 0`: not ported.
// C++ BASIST_USE_ALT_WEIGHT_QUANT_EST is 0 (basisu_transcoder.cpp): only its `#else` branch (`Dw = 1 / (w_levels - 1)`) is ported.

/// C++ `bc7f::analytical_quant_est_sse` (multi-channel, `basisu_transcoder.cpp`): the estimated total quantization SSE
/// (pixel SSE * `num_pixels`) of `num_chans` channels with the given `spans`. `span_weights = None` is the C++
/// `nullptr` (all weights 1.0).
///
/// PORTING NOTE: `num_chans > 4` is C++ UB (reads past `spans[4]`); here the loop stops at 4 (no panic; the
/// endpoint term still uses `num_chans`). `spans[i] * spans[i]` is `wrapping_mul` (C++ `int`; exact for any
/// `|span| < 46341`, the callers pass 0..=255).
#[must_use]
pub fn analytical_quant_est_sse(
    e_levels: i32,
    w_levels: i32,
    num_chans: i32,
    spans: &[i32; 4],
    span_weights: Option<&[f32; 4]>,
    endpoint_weight_scale: f32,
    num_pixels: i32,
) -> f32 {
    debug_assert!((2..=256).contains(&e_levels) && (w_levels >= 2) && (num_chans != 0));
    debug_assert!(num_chans <= 4);

    let dep = 1.0f32 / (e_levels - 1) as f32; // endpoint quant step
    let dw = 1.0f32 / (w_levels - 1) as f32; // weight quant step

    // TODO: precompute
    let n = w_levels as f32;
    let ab_sum = (2.0f32 * n - 1.0) / (3.0f32 * (n - 1.0));

    let mut pixel_sse = if e_levels == 256 {
        0.0f32
    } else {
        (dep * dep) * ((1.0f32 / 12.0f32) * ab_sum * (255.0f32 * 255.0f32)) * num_chans as f32 * endpoint_weight_scale
    };

    let k = (dw * dw) * (1.0f32 / 12.0f32);
    for i in 0..(num_chans.clamp(0, 4) as usize) {
        pixel_sse +=
            k * spans[i].wrapping_mul(spans[i]) as f32 * (if let Some(sw) = span_weights { sw[i] } else { 1.0 });
    }

    pixel_sse * num_pixels as f32
}

/// C++ `bc7f::analytical_quant_est_sse` (single channel, `basisu_transcoder.cpp`): the estimated total quantization SSE of one
/// channel of span `span`, weighted by `span_weight`.
///
/// PORTING NOTE: `span * span` is `wrapping_mul` (C++ `int`; exact for any `|span| < 46341`).
#[must_use]
pub fn analytical_quant_est_sse_1(
    e_levels: i32,
    w_levels: i32,
    span: i32,
    span_weight: f32,
    endpoint_weight_scale: f32,
    num_pixels: i32,
) -> f32 {
    debug_assert!((2..=256).contains(&e_levels) && (w_levels >= 2));

    let dep = 1.0f32 / (e_levels - 1) as f32; // endpoint quant step
    let dw = 1.0f32 / (w_levels - 1) as f32; // weight quant step

    // TODO: precompute
    let n = w_levels as f32;
    let ab_sum = (2.0f32 * n - 1.0) / (3.0f32 * (n - 1.0));

    let mut pixel_sse = if e_levels == 256 {
        0.0f32
    } else {
        (dep * dep) * ((1.0f32 / 12.0f32) * ab_sum * (255.0f32 * 255.0f32)) * endpoint_weight_scale
    };

    pixel_sse += (dw * dw) * (1.0f32 / 12.0f32) * span.wrapping_mul(span) as f32 * span_weight;

    pixel_sse * num_pixels as f32
}

/// C++ `bc7f::compute_pca_3d_fallback`: cold out-of-line column-seed fallback for [`compute_pca_3d`].
#[inline(never)]
#[allow(clippy::similar_names)]
pub fn compute_pca_3d_fallback(
    s0: f32,
    s1: f32,
    s2: f32,
    s3: f32,
    s4: f32,
    s5: f32,
    tr_s: f32,
    vx: &mut f32,
    vy: &mut f32,
    vz: &mut f32,
    nt: &mut f32,
    dot: &mut f32,
) {
    let mut best_lam = if *nt > SMALL_FLOAT_VAL { *dot / *nt } else { 0.0f32 };
    for col in 0..3u32 {
        let (cdiag, mut cx, mut cy, mut cz) = if col == 0 {
            (s0, s0, s1, s2)
        } else if col == 1 {
            (s3, s1, s3, s4)
        } else {
            (s5, s2, s4, s5)
        };
        if cdiag <= SMALL_FLOAT_VAL {
            continue;
        }
        let c_max = maximumf3(cx.abs(), cy.abs(), cz.abs());
        if c_max <= SMALL_FLOAT_VAL {
            continue;
        }
        let inv_c = 1.0f32 / c_max;
        cx *= inv_c;
        cy *= inv_c;
        cz *= inv_c;

        let mut c_nt = 0.0f32;
        let mut c_dot = 0.0f32;
        for _pair in 0..3u32 {
            let tx = s0 * cx + s1 * cy + s2 * cz;
            let ty = s1 * cx + s3 * cy + s4 * cz;
            let tz = s2 * cx + s4 * cy + s5 * cz;
            let nx = s0 * tx + s1 * ty + s2 * tz;
            let ny = s1 * tx + s3 * ty + s4 * tz;
            let nz = s2 * tx + s4 * ty + s5 * tz;
            c_nt = tx * tx + ty * ty + tz * tz;
            let c_nv = nx * nx + ny * ny + nz * nz;
            c_dot = tx * nx + ty * ny + tz * nz;
            let max_v = maximumf3(nx.abs(), ny.abs(), nz.abs());
            if max_v > SMALL_FLOAT_VAL {
                let inv_m = 1.0f32 / max_v;
                cx = nx * inv_m;
                cy = ny * inv_m;
                cz = nz * inv_m;
            } else {
                break;
            }
            let conv_thresh = if c_dot >= 0.60f32 * tr_s * c_nt { 0.999f32 } else { 0.99f32 };
            if c_dot * c_dot >= conv_thresh * c_nt * c_nv {
                break;
            }
        }
        // If this axis clearly explains most of the variance (>= 55% of trace), take it;
        // when lambda_1 and lambda_2 are close (< 55% of trace), keep all-positive brightness unless beaten by >= 25%.
        let req_ratio = if c_dot >= 0.55f32 * tr_s * c_nt { 1.0001f32 } else { 1.25f32 };
        if (c_nt > SMALL_FLOAT_VAL) && (c_dot > best_lam * c_nt * req_ratio) {
            best_lam = c_dot / c_nt;
            *vx = cx;
            *vy = cy;
            *vz = cz;
            *nt = c_nt;
            *dot = c_dot;
        }
    }
}

/// C++ `bc7f::compute_pca_3d`: fast unified adaptive 3D PCA from symmetric unnormalized covariance matrix
/// `cov = [rr, rg, rb, gg, gb, bb]`. Returns `true` when `best_diag > SMALL_FLOAT_VAL` (with `max(|out_x|) == 1.0`);
/// `false` on zero/degenerate cov.
#[inline]
#[allow(clippy::similar_names)]
pub fn compute_pca_3d(
    cov: &[f32; 6],
    out_xr: &mut f32,
    out_xg: &mut f32,
    out_xb: &mut f32,
    out_slam_sse: Option<&mut f32>,
    out_ortho_ratio: Option<&mut f32>,
    out_split: Option<&mut [f32; 3]>,
) -> bool {
    let (c0, c1, c2) = (cov[0], cov[1], cov[2]);
    let (c3, c4, c5) = (cov[3], cov[4], cov[5]);
    let total_var = c0 + c3 + c5;
    let best_diag = maximumf3(c0, c3, c5);

    if best_diag <= SMALL_FLOAT_VAL {
        *out_xr = 0.0f32;
        *out_xg = 0.0f32;
        *out_xb = 0.0f32;
        if let Some(p) = out_slam_sse {
            *p = 0.0f32;
        }
        if let Some(p) = out_ortho_ratio {
            *p = 0.0f32;
        }
        if let Some(sp) = out_split {
            *sp = [0.0f32; 3];
        }
        return false;
    }

    let inv_s = 1.0f32 / best_diag;
    let (s0, s1, s2) = (c0 * inv_s, c1 * inv_s, c2 * inv_s);
    let (s3, s4, s5) = (c3 * inv_s, c4 * inv_s, c5 * inv_s);
    let tr_s = total_var * inv_s;

    let (mut vx, mut vy, mut vz) = (s0, s3, s5);

    let (mut split_x, mut split_y, mut split_z, mut split_nt) = (0.0f32, 0.0f32, 0.0f32, 0.0f32);
    let (mut nt, mut dot) = (0.0f32, 0.0f32);
    let want_split = out_split.is_some();
    for pair in 0..4u32 {
        let tx = s0 * vx + s1 * vy + s2 * vz;
        let ty = s1 * vx + s3 * vy + s4 * vz;
        let tz = s2 * vx + s4 * vy + s5 * vz;

        let nx = s0 * tx + s1 * ty + s2 * tz;
        let ny = s1 * tx + s3 * ty + s4 * tz;
        let nz = s2 * tx + s4 * ty + s5 * tz;

        nt = tx * tx + ty * ty + tz * tz;
        if pair == 0 {
            split_x = tx;
            split_y = ty;
            split_z = tz;
            split_nt = nt;
        }
        let nv = nx * nx + ny * ny + nz * nz;
        dot = tx * nx + ty * ny + tz * nz;

        let max_v = maximumf3(nx.abs(), ny.abs(), nz.abs());
        if max_v > SMALL_FLOAT_VAL {
            let inv_m = 1.0f32 / max_v;
            vx = nx * inv_m;
            vy = ny * inv_m;
            vz = nz * inv_m;
        } else {
            break;
        }

        let clear_dom = dot >= 0.60f32 * tr_s * nt;
        let conv_thresh = if clear_dom { 0.999f32 } else { 0.99f32 };
        if (dot * dot >= conv_thresh * nt * nv) && (!want_split || (pair >= 1) || clear_dom) {
            break;
        }
    }

    if (nt <= SMALL_FLOAT_VAL) || (dot < 0.5f32 * tr_s * nt) {
        compute_pca_3d_fallback(s0, s1, s2, s3, s4, s5, tr_s, &mut vx, &mut vy, &mut vz, &mut nt, &mut dot);
    }

    if nt <= SMALL_FLOAT_VAL {
        *out_xr = 0.0f32;
        *out_xg = 0.0f32;
        *out_xb = 0.0f32;
        if let Some(p) = out_slam_sse {
            *p = 0.0f32;
        }
        if let Some(p) = out_ortho_ratio {
            *p = 0.0f32;
        }
        if let Some(sp) = out_split {
            *sp = [0.0f32; 3];
        }
        return false;
    }

    *out_xr = vx;
    *out_xg = vy;
    *out_xb = vz;

    if let Some(sp) = out_split {
        if split_nt > SMALL_FLOAT_VAL {
            *sp = [split_x, split_y, split_z];
        } else {
            *sp = [vx, vy, vz];
        }
    }

    if out_slam_sse.is_some() || out_ortho_ratio.is_some() {
        let principal_var = (dot / nt) * best_diag;
        let ortho_var = maximumf2(0.0f32, total_var - principal_var);
        if let Some(p) = out_slam_sse {
            *p = ortho_var;
        }
        if let Some(p) = out_ortho_ratio {
            *p = if total_var > SMALL_FLOAT_VAL { ortho_var / total_var } else { 0.0f32 };
        }
    }
    true
}

/// C++ `bc7f::compute_pca_4d_fallback`: cold out-of-line column-seed fallback for [`compute_pca_4d`].
#[inline(never)]
#[allow(clippy::similar_names)]
pub fn compute_pca_4d_fallback(
    s0: f32,
    s1: f32,
    s2: f32,
    s3: f32,
    s4: f32,
    s5: f32,
    s6: f32,
    s7: f32,
    s8: f32,
    s9: f32,
    tr_s: f32,
    vx: &mut f32,
    vy: &mut f32,
    vz: &mut f32,
    vw: &mut f32,
    nt: &mut f32,
    dot: &mut f32,
) {
    let mut best_lam = if *nt > SMALL_FLOAT_VAL { *dot / *nt } else { 0.0f32 };
    for col in 0..4u32 {
        let (cdiag, mut cx, mut cy, mut cz, mut cw) = if col == 0 {
            (s0, s0, s1, s2, s3)
        } else if col == 1 {
            (s4, s1, s4, s5, s6)
        } else if col == 2 {
            (s7, s2, s5, s7, s8)
        } else {
            (s9, s3, s6, s8, s9)
        };
        if cdiag <= SMALL_FLOAT_VAL {
            continue;
        }
        let c_max = maximumf4(cx.abs(), cy.abs(), cz.abs(), cw.abs());
        if c_max <= SMALL_FLOAT_VAL {
            continue;
        }
        let inv_c = 1.0f32 / c_max;
        cx *= inv_c;
        cy *= inv_c;
        cz *= inv_c;
        cw *= inv_c;

        let mut c_nt = 0.0f32;
        let mut c_dot = 0.0f32;
        for _pair in 0..3u32 {
            let tx = s0 * cx + s1 * cy + s2 * cz + s3 * cw;
            let ty = s1 * cx + s4 * cy + s5 * cz + s6 * cw;
            let tz = s2 * cx + s5 * cy + s7 * cz + s8 * cw;
            let tw = s3 * cx + s6 * cy + s8 * cz + s9 * cw;

            let nx = s0 * tx + s1 * ty + s2 * tz + s3 * tw;
            let ny = s1 * tx + s4 * ty + s5 * tz + s6 * tw;
            let nz = s2 * tx + s5 * ty + s7 * tz + s8 * tw;
            let nw = s3 * tx + s6 * ty + s8 * tz + s9 * tw;

            c_nt = tx * tx + ty * ty + tz * tz + tw * tw;
            let c_nv = nx * nx + ny * ny + nz * nz + nw * nw;
            c_dot = tx * nx + ty * ny + tz * nz + tw * nw;
            let max_v = maximumf4(nx.abs(), ny.abs(), nz.abs(), nw.abs());
            if max_v > SMALL_FLOAT_VAL {
                let inv_m = 1.0f32 / max_v;
                cx = nx * inv_m;
                cy = ny * inv_m;
                cz = nz * inv_m;
                cw = nw * inv_m;
            } else {
                break;
            }
            let conv_thresh = if c_dot >= 0.60f32 * tr_s * c_nt { 0.999f32 } else { 0.99f32 };
            if c_dot * c_dot >= conv_thresh * c_nt * c_nv {
                break;
            }
        }
        let req_ratio = if c_dot >= 0.55f32 * tr_s * c_nt { 1.0001f32 } else { 1.25f32 };
        if (c_nt > SMALL_FLOAT_VAL) && (c_dot > best_lam * c_nt * req_ratio) {
            best_lam = c_dot / c_nt;
            *vx = cx;
            *vy = cy;
            *vz = cz;
            *vw = cw;
            *nt = c_nt;
            *dot = c_dot;
        }
    }
}

/// C++ `bc7f::compute_pca_4d`: fast unified adaptive 4D PCA from symmetric unnormalized covariance matrix
/// `cov = [rr, rg, rb, ra, gg, gb, ga, bb, ba, aa]`. Returns `true` when `best_diag > SMALL_FLOAT_VAL` (with
/// `max(|out_x|) == 1.0`); `false` on zero/degenerate cov.
#[inline]
#[allow(clippy::similar_names, clippy::too_many_lines)]
pub fn compute_pca_4d(
    cov: &[f32; 10],
    out_xr: &mut f32,
    out_xg: &mut f32,
    out_xb: &mut f32,
    out_xa: &mut f32,
    out_slam_sse: Option<&mut f32>,
    out_ortho_ratio: Option<&mut f32>,
    out_split: Option<&mut [f32; 4]>,
) -> bool {
    let (c0, c1, c2, c3) = (cov[0], cov[1], cov[2], cov[3]);
    let (c4, c5, c6) = (cov[4], cov[5], cov[6]);
    let (c7, c8, c9) = (cov[7], cov[8], cov[9]);
    let total_var = c0 + c4 + c7 + c9;
    let best_diag = maximumf4(c0, c4, c7, c9);

    if best_diag <= SMALL_FLOAT_VAL {
        *out_xr = 0.0f32;
        *out_xg = 0.0f32;
        *out_xb = 0.0f32;
        *out_xa = 0.0f32;
        if let Some(p) = out_slam_sse {
            *p = 0.0f32;
        }
        if let Some(p) = out_ortho_ratio {
            *p = 0.0f32;
        }
        if let Some(sp) = out_split {
            *sp = [0.0f32; 4];
        }
        return false;
    }

    let inv_s = 1.0f32 / best_diag;
    let (s0, s1, s2, s3) = (c0 * inv_s, c1 * inv_s, c2 * inv_s, c3 * inv_s);
    let (s4, s5, s6) = (c4 * inv_s, c5 * inv_s, c6 * inv_s);
    let (s7, s8, s9) = (c7 * inv_s, c8 * inv_s, c9 * inv_s);
    let tr_s = total_var * inv_s;

    let (mut vx, mut vy, mut vz, mut vw) = (s0, s4, s7, s9);

    let (mut split_x, mut split_y, mut split_z, mut split_w, mut split_nt) = (0.0f32, 0.0f32, 0.0f32, 0.0f32, 0.0f32);
    let (mut nt, mut dot) = (0.0f32, 0.0f32);
    let want_split = out_split.is_some();
    for pair in 0..4u32 {
        let tx = s0 * vx + s1 * vy + s2 * vz + s3 * vw;
        let ty = s1 * vx + s4 * vy + s5 * vz + s6 * vw;
        let tz = s2 * vx + s5 * vy + s7 * vz + s8 * vw;
        let tw = s3 * vx + s6 * vy + s8 * vz + s9 * vw;

        let nx = s0 * tx + s1 * ty + s2 * tz + s3 * tw;
        let ny = s1 * tx + s4 * ty + s5 * tz + s6 * tw;
        let nz = s2 * tx + s5 * ty + s7 * tz + s8 * tw;
        let nw = s3 * tx + s6 * ty + s8 * tz + s9 * tw;

        nt = tx * tx + ty * ty + tz * tz + tw * tw;
        let nv = nx * nx + ny * ny + nz * nz + nw * nw;
        dot = tx * nx + ty * ny + tz * nz + tw * nw;

        let max_v = maximumf4(nx.abs(), ny.abs(), nz.abs(), nw.abs());
        if max_v > SMALL_FLOAT_VAL {
            let inv_m = 1.0f32 / max_v;
            vx = nx * inv_m;
            vy = ny * inv_m;
            vz = nz * inv_m;
            vw = nw * inv_m;
        } else {
            break;
        }

        // Cap 4D 2-subset cutting hyperplane at Step 4 (C^4 * diag(C)).
        if pair <= 1 {
            split_x = vx;
            split_y = vy;
            split_z = vz;
            split_w = vw;
            split_nt = nt;
        }

        let clear_dom = dot >= 0.60f32 * tr_s * nt;
        let conv_thresh = if clear_dom { 0.999f32 } else { 0.99f32 };
        // When a 4D split hyperplane is requested, always complete pair == 1 (Step 4 = C^4 * diag(C))
        // so split never exits early at Step 2 even on clear-dominant blocks.
        if (dot * dot >= conv_thresh * nt * nv) && (!want_split || (pair >= 1)) {
            break;
        }
    }

    if (nt <= SMALL_FLOAT_VAL) || (dot < 0.5f32 * tr_s * nt) {
        compute_pca_4d_fallback(
            s0, s1, s2, s3, s4, s5, s6, s7, s8, s9, tr_s, &mut vx, &mut vy, &mut vz, &mut vw, &mut nt, &mut dot,
        );
    }

    if nt <= SMALL_FLOAT_VAL {
        *out_xr = 0.0f32;
        *out_xg = 0.0f32;
        *out_xb = 0.0f32;
        *out_xa = 0.0f32;
        if let Some(p) = out_slam_sse {
            *p = 0.0f32;
        }
        if let Some(p) = out_ortho_ratio {
            *p = 0.0f32;
        }
        if let Some(sp) = out_split {
            *sp = [0.0f32; 4];
        }
        return false;
    }

    *out_xr = vx;
    *out_xg = vy;
    *out_xb = vz;
    *out_xa = vw;

    if let Some(sp) = out_split {
        if split_nt > SMALL_FLOAT_VAL {
            *sp = [split_x, split_y, split_z, split_w];
        } else {
            *sp = [vx, vy, vz, vw];
        }
    }

    if out_slam_sse.is_some() || out_ortho_ratio.is_some() {
        let principal_var = (dot / nt) * best_diag;
        let ortho_var = maximumf2(0.0f32, total_var - principal_var);
        if let Some(p) = out_slam_sse {
            *p = ortho_var;
        }
        if let Some(p) = out_ortho_ratio {
            *p = if total_var > SMALL_FLOAT_VAL { ortho_var / total_var } else { 0.0f32 };
        }
    }
    true
}

/// C++ `bc7f::estimate_slam_to_line_sse_3D` (`basisu_transcoder.cpp`): the variance of the 3x3 covariance `cov` (upper
/// triangle `[rr, rg, rb, gg, gb, bb]`) left over after projecting onto the axis `(xr, yr, zr)`. If `ortho_ratio` is
/// given it receives `ortho_var / total_var` (0 for a tiny total). (If `cov` wasn't divided by the pixel count, this is
/// an SSE.)
#[must_use]
pub fn estimate_slam_to_line_sse_3d(
    cov: &[f32; 6],
    mut xr: f32,
    mut yr: f32,
    mut zr: f32,
    ortho_ratio: Option<&mut f32>,
) -> f32 {
    // total var
    let total_var = cov[0] + cov[3] + cov[5];

    let mut l = (xr * xr + yr * yr + zr * zr).sqrt();
    if l < SMALL_FLOAT_VAL {
        #[allow(clippy::excessive_precision)] // the C++ literal
        let v = 0.577_350_269f32;
        xr = v;
        yr = v;
        zr = v;
    } else {
        l = 1.0 / l;
        xr *= l;
        yr *= l;
        zr *= l;
    }

    let xr2 = cov[0] * xr + cov[1] * yr + cov[2] * zr;
    let xg2 = cov[1] * xr + cov[3] * yr + cov[4] * zr;
    let xb2 = cov[2] * xr + cov[4] * yr + cov[5] * zr;

    // Rayleigh quotient/est var of principal axis
    let principal_axis_var = xr2 * xr + xg2 * yr + xb2 * zr;

    // Compute leftover var, this is the var unexplaind by the principal axis
    let d = total_var - principal_axis_var;
    let ortho_var = if 0.0f32 > d { 0.0f32 } else { d }; // basisu::maximum(0.0f, d)

    if let Some(r) = ortho_ratio {
        *r = if total_var > SMALL_FLOAT_VAL { ortho_var / total_var } else { 0.0 };
    }

    ortho_var
}

/// C++ `bc7f::estimate_slam_to_line_sse_4D` (`basisu_transcoder.cpp`): as [`estimate_slam_to_line_sse_3d`] for a 4x4
/// covariance (upper triangle `[rr, rg, rb, ra, gg, gb, ga, bb, ba, aa]`) and the axis `(xr, yr, zr, wr)`.
#[must_use]
pub fn estimate_slam_to_line_sse_4d(
    cov: &[f32; 10],
    mut xr: f32,
    mut yr: f32,
    mut zr: f32,
    mut wr: f32,
    ortho_ratio: Option<&mut f32>,
) -> f32 {
    // total var
    let total_var = cov[0] + cov[4] + cov[7] + cov[9];

    let mut l = (xr * xr + yr * yr + zr * zr + wr * wr).sqrt();
    if l < SMALL_FLOAT_VAL {
        xr = 0.5;
        yr = 0.5;
        zr = 0.5;
        wr = 0.5;
    } else {
        l = 1.0 / l;
        xr *= l;
        yr *= l;
        zr *= l;
        wr *= l;
    }

    let xr2 = cov[0] * xr + cov[1] * yr + cov[2] * zr + cov[3] * wr;
    let xg2 = cov[1] * xr + cov[4] * yr + cov[5] * zr + cov[6] * wr;
    let xb2 = cov[2] * xr + cov[5] * yr + cov[7] * zr + cov[8] * wr;
    let xa2 = cov[3] * xr + cov[6] * yr + cov[8] * zr + cov[9] * wr;

    // Rayleigh quotient/est var of principal axis
    let principal_axis_var = xr2 * xr + xg2 * yr + xb2 * zr + xa2 * wr;

    // Compute leftover var, this is the var unexplaind by the principal axis
    let d = total_var - principal_axis_var;
    let ortho_var = if 0.0f32 > d { 0.0f32 } else { d }; // basisu::maximum(0.0f, d)

    if let Some(r) = ortho_ratio {
        *r = if total_var > SMALL_FLOAT_VAL { ortho_var / total_var } else { 0.0 };
    }

    ortho_var
}

/// C++ `bc7f::calc_sse` (`basisu_transcoder.cpp`): the RGBA SSE between `pixels` and the decoded `block`; `u32::MAX` (and a
/// debug assert, like the C++) if the block doesn't decode.
#[must_use]
pub fn calc_sse(block: &Bc7Block, pixels: &[ColorRgba; 16]) -> u32 {
    let mut unpacked_pixels: [ColorRgba; 16] = [[0; 4]; 16];
    let status = crate::bc7u::unpack_bc7(block, &mut unpacked_pixels);
    if !status {
        debug_assert!(status, "calc_sse: the block failed to unpack");
        return u32::MAX;
    }

    let mut sse: u32 = 0;
    for i in 0..16 {
        let d0 = pixels[i][0] as i32 - unpacked_pixels[i][0] as i32;
        let d1 = pixels[i][1] as i32 - unpacked_pixels[i][1] as i32;
        let d2 = pixels[i][2] as i32 - unpacked_pixels[i][2] as i32;
        let d3 = pixels[i][3] as i32 - unpacked_pixels[i][3] as i32;
        sse += (d0 * d0 + d1 * d1 + d2 * d2 + d3 * d3) as u32;
    }

    sse
}

#[cfg(test)]
mod tests {
    use super::*;

    /// A small deterministic LCG for the sweeps.
    struct Lcg(u32);
    impl Lcg {
        fn next(&mut self) -> u32 {
            self.0 = self.0.wrapping_mul(1_664_525).wrapping_add(1_013_904_223);
            self.0 >> 8
        }
        fn byte(&mut self) -> u8 {
            (self.next() & 0xFF) as u8
        }
    }

    fn test_blocks() -> Vec<[ColorRgba; 16]> {
        let mut v = Vec::new();
        v.push([[0, 0, 0, 0]; 16]);
        v.push([[255, 255, 255, 255]; 16]);
        v.push([[128, 64, 32, 200]; 16]);
        let mut b = [[0u8; 4]; 16];
        for i in 0..16 {
            b[i] = if i & 1 == 0 { [0, 0, 0, 0] } else { [255, 255, 255, 255] };
        }
        v.push(b);
        for i in 0..16 {
            b[i] = if i < 8 { [255, 0, 255, 0] } else { [0, 255, 0, 255] };
        }
        v.push(b);
        let mut rng = Lcg(12345);
        for _ in 0..200 {
            for p in &mut b {
                *p = [rng.byte(), rng.byte(), rng.byte(), rng.byte()];
            }
            v.push(b);
        }
        v
    }

    #[test]
    fn small_helpers() {
        assert_eq!(popcount32(0), 0);
        assert_eq!(popcount32(0xFFFF_FFFF), 32);
        assert_eq!(popcount32(0x8000_0101), 3);
        assert_eq!(fast_roundf_pos_int(2.5), 3);
        assert_eq!(fast_roundf_pos_int(2.49), 2);
        assert_eq!(fast_floorf_int(1.7), 1);
        assert_eq!(fast_floorf_int(-1.5), -2);
        assert_eq!(fast_floorf_int(-2.0), -2);
        assert_eq!(fast_floorf_int(-0.25), -1);
        assert_eq!(fast_floorf_int(0.0), 0);
        let _ = fast_floorf_int(-3.0e9); // out of range (C++ UB): saturates and wraps, no panic
        let _ = fast_floorf_int(f32::NAN);
    }

    #[test]
    fn from_to_hand_values() {
        assert_eq!(from_7(0), 0);
        assert_eq!(from_7(127), 255);
        assert_eq!(from_7(64), 129);
        assert_eq!(from_7_p(64, 1), 129);
        assert_eq!(from_7_p(127, 0), 254);
        assert_eq!(from_6(63), 255);
        assert_eq!(from_6(32), 130);
        assert_eq!(from_6_p(63, 1), 255);
        assert_eq!(from_6_p(0, 1), 2); // 0b0000001 -> 0b00000010 | 0
        assert_eq!(from_5(31), 255);
        assert_eq!(from_5(16), 132);
        assert_eq!(from_5_p(31, 1), 255);
        assert_eq!(from_5_p(0, 1), 4); // 0b000001 -> 0b00000100
        assert_eq!(from_4(15, 1), 255);
        assert_eq!(from_4(0, 1), 8); // 0b00001 -> 0b00001000
        assert_eq!(from_4(8, 0), 132); // 0b10000 -> 0b10000100

        assert_eq!(to_7(128), 64); // (16256 + 127) / 255
        assert_eq!(to_7(255), 127);
        assert_eq!(to_5(128), 16);
        assert_eq!(to_5(255), 31);
        assert_eq!(to_6(100), 25);
        assert_eq!(to_7_pbit(255, 0), 127); // e = 128 -> min 127
        assert_eq!(to_7_pbit(255, 1), 127);
        assert_eq!(to_7_pbit(0, 0), 0);
        assert_eq!(to_7_f(254.6, 0), 127);
        assert_eq!(to_7_clamp(-30.0, 1), 0);
        assert_eq!(to_7_clamp(1000.0, 0), 127);
        assert_eq!(to_5_clamp(-1.0), 0);
        assert_eq!(to_5_clamp(255.0), 31);
        assert_eq!(to_5_clamp(1000.0), 31);
        assert_eq!(to_6_clamp(300.0, 1), 63);
        assert_eq!(to_5_clamp_pbit(-5.0, 0), 0);
        assert_eq!(to_5_clamp_pbit(300.0, 1), 31);
    }

    /// Every input: the reference formulas from the C++ text, and the round trips.
    #[test]
    fn from_to_all_inputs() {
        for c8 in 0..=255i32 {
            assert_eq!(to_7(c8), (c8 * 127 + 127) / 255);
            assert_eq!(to_6(c8), (c8 * 63 + 127) / 255);
            assert_eq!(to_5(c8), (c8 * 31 + 127) / 255);
            for p in 0..=1i32 {
                // to_7(int, pbit): the nearest (2e + p) to c8, i.e. optimal.
                let e = to_7_pbit(c8, p);
                let best = (0..128).map(|e| (from_7_p(e as u32, p as u32) as i32 - c8).abs()).min().unwrap();
                assert_eq!((from_7_p(e as u32, p as u32) as i32 - c8).abs(), best);
                // to_7(float, pbit) on integral floats == to_7(int, pbit).
                assert_eq!(to_7_f(c8 as f32, p), e);
                assert_eq!(to_7_clamp(c8 as f32, p), e);

                // to_6(int, pbit): the 7-bit level returned has parity p and is one of the two levels adjacent to
                // c8 * 127 / 255.
                let v6 = to_6_pbit(c8, p);
                assert!((0..64).contains(&v6));
                let q7 = (v6 << 1) | p;
                let exact = c8 as f32 * 127.0 / 255.0;
                assert!((q7 as f32 - exact).abs() <= 1.5, "to_6_pbit({c8}, {p}) = {v6}");
                assert_eq!(to_6_clamp(c8 as f32, p), v6);

                let v5 = to_5_pbit(c8, p);
                assert!((0..32).contains(&v5));
                let q6 = (v5 << 1) | p;
                let exact = c8 as f32 * 63.0 / 255.0;
                assert!((q6 as f32 - exact).abs() <= 1.5, "to_5_pbit({c8}, {p}) = {v5}");
                assert_eq!(to_5_clamp_pbit(c8 as f32, p as u32), v5);
            }
        }

        // Round trips: quantize(dequantize(v)) == v.
        for v in 0..128u32 {
            assert_eq!(to_7(from_7(v) as i32), v as i32);
            for p in 0..2u32 {
                assert_eq!(to_7_pbit(from_7_p(v, p) as i32, p as i32), v as i32);
            }
        }
        for v in 0..64u32 {
            assert_eq!(to_6(from_6(v) as i32), v as i32);
            for p in 0..2u32 {
                assert_eq!(to_6_pbit(from_6_p(v, p) as i32, p as i32), v as i32);
            }
        }
        for v in 0..32u32 {
            assert_eq!(to_5(from_5(v) as i32), v as i32);
            assert_eq!(to_5_clamp(from_5(v) as f32), v as i32);
            for p in 0..2u32 {
                assert_eq!(to_5_pbit(from_5_p(v, p) as i32, p as i32), v as i32);
            }
        }
        for v in 0..16u32 {
            for p in 0..2u32 {
                // 5-bit (v, p) replicated: the top 5 bits are (v << 1) | p.
                assert_eq!(from_4(v, p) >> 3, (v << 1) | p);
            }
        }
    }

    #[test]
    #[allow(clippy::float_cmp)]
    fn init_tables_values() {
        init();
        let t2 = g_bc7_2bit_ls_tab();
        assert_eq!(t2[0], [0.0, 0.0, 1.0, 0.0]);
        assert_eq!(t2[3], [1.0, 0.0, 0.0, 1.0]);
        let w = 21.0f32 / 64.0;
        assert_eq!(t2[1], [w * w, (1.0 - w) * w, (1.0 - w) * (1.0 - w), w]);
        assert_eq!(g_bc7_3bit_ls_tab()[7], [1.0, 0.0, 0.0, 1.0]);
        assert_eq!(g_bc7_4bit_ls_tab()[15], [1.0, 0.0, 0.0, 1.0]);
        assert_eq!(g_bc7_4bit_ls_tab()[0], [0.0, 0.0, 1.0, 0.0]);

        // Pattern 0 of the 2-subset table: pixels 2, 3, 6, 7, 10, 11, 14, 15 are subset 1.
        assert_eq!(g_bc7_part2_bitmasks()[0], 0xCCCC);
        for i in 0..64 {
            let m = g_bc7_part2_bitmasks()[i];
            for x in 0..16 {
                assert_eq!(u32::from((m >> x) & 1), u32::from(G_BC7_PARTITION2[i * 16 + x]));
            }
            let m3 = g_part3_bitmasks()[i];
            assert_eq!(m3 & (m3 >> 16), 0); // disjoint
            for j in 0..16 {
                let s = G_BC7_PARTITION3[i * 16 + j];
                assert_eq!((m3 >> j) & 1 == 1, s == 0);
                assert_eq!((m3 >> (16 + j)) & 1 == 1, s == 1);
            }
        }
    }

    #[test]
    fn least_squares_trivial() {
        let tab2 = g_bc7_2bit_ls_tab();
        let c0: ColorRgba = [10, 20, 30, 40];
        let c1: ColorRgba = [200, 150, 100, 250];
        let mut colors = [c0; 16];
        let mut weights = [0u8; 16];
        for i in 8..16 {
            colors[i] = c1;
            weights[i] = 3;
        }
        let mut t = [0.0f32; 4];
        for c in &colors {
            for k in 0..4 {
                t[k] += c[k] as f32;
            }
        }

        let (mut xl, mut xh) = ([0.0f32; 4], [0.0f32; 4]);
        assert!(compute_least_squares_endpoints_4d(
            16, &weights, 4, tab2, &mut xl, &mut xh, &colors, t[0], t[1], t[2], t[3]
        ));
        for k in 0..4 {
            assert!((xl[k] - c0[k] as f32).abs() < 1e-3, "{xl:?}");
            assert!((xh[k] - c1[k] as f32).abs() < 1e-3, "{xh:?}");
        }

        let (mut xl3, mut xh3) = ([9.0f32; 4], [9.0f32; 4]);
        assert!(compute_least_squares_endpoints_3d(
            16, &weights, 4, tab2, &mut xl3, &mut xh3, &colors, t[0], t[1], t[2]
        ));
        for k in 0..3 {
            assert!((xl3[k] - c0[k] as f32).abs() < 1e-3);
            assert!((xh3[k] - c1[k] as f32).abs() < 1e-3);
        }
        assert_eq!((xl3[3], xh3[3]), (0.0, 0.0));

        let (mut l1, mut h1) = (0.0f32, 0.0f32);
        assert!(compute_least_squares_endpoints_1d(16, &weights, 4, tab2, &mut l1, &mut h1, &colors, 3, t[3]));
        assert!((l1 - 40.0).abs() < 1e-3 && (h1 - 250.0).abs() < 1e-3);

        // All the same selector: singular, outputs untouched.
        let same = [1u8; 16];
        let (mut l1, mut h1) = (-1.0f32, -2.0f32);
        assert!(!compute_least_squares_endpoints_1d(16, &same, 4, tab2, &mut l1, &mut h1, &colors, 0, t[0]));
        assert_eq!((l1, h1), (-1.0, -2.0));

        // Results are clamped to [0, 255].
        let _ = compute_least_squares_endpoints_3d(16, &weights, 4, tab2, &mut xl3, &mut xh3, &colors, 1e9, -1e9, 0.0);
        for k in 0..3 {
            assert!((0.0..=255.0).contains(&xl3[k]) && (0.0..=255.0).contains(&xh3[k]));
        }
    }

    /// Caller errors (C++ UB, debug-asserted): bad selectors / `comp_index` / `n` don't panic in release.
    #[test]
    fn least_squares_caller_errors() {
        // Caller-error inputs: Debug builds debug_assert on them (like the C++ Debug asserts), so this runs in release only.
        if cfg!(debug_assertions) {
            return;
        }
        let tab2 = g_bc7_2bit_ls_tab();
        let colors = [[1u8, 2, 3, 4]; 16];
        let (mut l1, mut h1) = (0.0f32, 0.0f32);
        let wild = [0u8, 3, 0, 3, 200, 255, 0, 3, 0, 3, 0, 3, 0, 3, 0, 3];
        let _ = compute_least_squares_endpoints_1d(99, &wild, 4, tab2, &mut l1, &mut h1, &colors, 7, -1e9);
        assert!((0.0..=255.0).contains(&l1) && (0.0..=255.0).contains(&h1));
    }

    #[test]
    fn bc7_sse_values() {
        assert_eq!(bc7_sse_1(100, 0, 255, 32), (100i32 - ((255 * 32 + 32) >> 6)).pow(2) as u32);
        assert_eq!(bc7_sse_1(0, 255, -255, 64), 0);
        assert_eq!(bc7_sse_3(1, 2, 3, 1, 2, 3, 10, 10, 10, 0), 0);
        assert_eq!(bc7_sse_4(0, 0, 0, 0, 255, 255, 255, 255, -255, -255, -255, -255, 64), 0);
        assert_eq!(bc7_sse_4(255, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 13), 255 * 255);
    }

    #[test]
    fn eval_weights_solid_and_two_color() {
        // Solid endpoints: every weight 0.
        let px = [[77u8, 88, 99, 111]; 16];
        let mut w = [9u8; 16];
        eval_weights_mode6_rgb(&px, &mut w, 40, 40, 40, 40, 40, 40, 0, 0);
        assert_eq!(w, [0; 16]);
        eval_weights_mode4_2bit_a(&px, &mut w, 10, 10);
        assert!(w.iter().all(|&x| x <= 3));

        // Black / white two-color block against the full-range endpoints.
        let mut bw = [[0u8, 0, 0, 255]; 16];
        for i in 8..16 {
            bw[i] = [255, 255, 255, 255];
        }
        let sse = eval_weights_mode6_rgb_sse(&bw, &mut w, 0, 0, 0, 127, 127, 127, 0, 1);
        assert_eq!(&w[..8], &[0; 8]);
        assert_eq!(&w[8..], &[15; 8]);
        // RGB exact; alpha: la = from_7(127, 0) = 254, ha = 255: the 8 weight-0 pixels are off by 1.
        assert_eq!(sse, 8);

        let sse = eval_weights_mode6_rgba_sse(&bw, &mut w, 0, 0, 0, 127, 0, 127, 127, 127, 127, 1);
        assert_eq!(&w[..8], &[0; 8]);
        assert_eq!(&w[8..], &[15; 8]);
        assert_eq!(sse, 8); // la = 254 again

        let sse = eval_weights_mode5_2bit_rgb_sse(&bw, &mut w, 0, 0, 0, 127, 127, 127);
        assert_eq!((&w[..8], &w[8..], sse), (&[0u8; 8][..], &[3u8; 8][..], 0));
        let sse = eval_weights_mode4_3bit_rgb_sse(&bw, &mut w, 0, 0, 0, 31, 31, 31);
        assert_eq!((&w[..8], &w[8..], sse), (&[0u8; 8][..], &[7u8; 8][..], 0));
        let sse = eval_weights_mode4_2bit_rgb_sse(&bw, &mut w, 0, 0, 0, 31, 31, 31);
        assert_eq!((&w[..8], &w[8..], sse), (&[0u8; 8][..], &[3u8; 8][..], 0));

        // Alpha: 0 / 255 alternating.
        let mut a = [[0u8; 4]; 16];
        for i in 0..16 {
            a[i][3] = if i & 1 == 1 { 255 } else { 0 };
        }
        let sse = eval_weights_mode5_2bit_a_sse(&a, &mut w, 0, 255);
        assert_eq!(sse, 0);
        for i in 0..16 {
            assert_eq!(w[i], if i & 1 == 1 { 3 } else { 0 });
        }
        assert_eq!(eval_weights_mode4_2bit_a_sse(&a, &mut w, 0, 63), 0);
        assert_eq!(eval_weights_mode4_3bit_a_sse(&a, &mut w, 0, 63), 0);
        for i in 0..16 {
            assert_eq!(w[i], if i & 1 == 1 { 7 } else { 0 });
        }
        // Reversed alpha endpoints (negative da).
        assert_eq!(eval_weights_mode5_2bit_a_sse(&a, &mut w, 255, 0), 0);
        for i in 0..16 {
            assert_eq!(w[i], if i & 1 == 1 { 0 } else { 3 });
        }

        // Two subsets (mode 1/3/7): subset 1 = pixels 8..15, white endpoints there, black endpoints in subset 0.
        let mask = 0xFF00u32;
        let sse = eval_weights_mode1_rgb_sse(
            &bw,
            &mut w,
            &[0, 63],
            &[0, 63],
            &[0, 63],
            &[0, 63],
            &[0, 63],
            &[0, 63],
            &[0, 1],
            mask,
        );
        assert_eq!(sse, 0);
        let sse = eval_weights_mode3_rgb_sse(
            &bw,
            &mut w,
            &[0, 127],
            &[0, 127],
            &[0, 127],
            &[0, 127],
            &[0, 127],
            &[0, 127],
            &[0, 0, 1, 1],
            mask,
        );
        assert_eq!(sse, 0);
        // Mode 7: subset 0 RGB 0..0, alpha from_5_p(31, 0) = 251 for both ends (the pixels' alpha 255: 16 each);
        // subset 1 RGB from_5_p(0, 1) = 4 .. 255 (the white pixels pick weight 3: exact), alpha 255.
        let sse = eval_weights_mode7_rgba_sse(
            &bw,
            &mut w,
            &[0, 0],
            &[0, 0],
            &[0, 0],
            &[31, 31],
            &[0, 31],
            &[0, 31],
            &[0, 31],
            &[31, 31],
            &[0, 0, 1, 1],
            mask,
        );
        assert_eq!(&w[..8], &[0; 8]);
        assert_eq!(&w[8..], &[3; 8]);
        assert_eq!(sse, 8 * 16);
    }

    /// The `_sse` variants write the same weights as the plain variants, and their SSE matches `bc7_sse` recomputed
    /// independently; nothing panics on extreme / random pixels and endpoints.
    #[test]
    fn eval_weights_sweeps() {
        let blocks = test_blocks();
        let mut rng = Lcg(777);
        for px in &blocks {
            for _ in 0..4 {
                let mut e7 = [0i32; 8];
                for v in &mut e7 {
                    *v = (rng.next() & 127) as i32;
                }
                let (p0, p1) = (rng.next() & 1, rng.next() & 1);
                let (mut w0, mut w1) = ([0u8; 16], [0u8; 16]);

                eval_weights_mode6_rgb(px, &mut w0, e7[0], e7[1], e7[2], e7[3], e7[4], e7[5], p0, p1);
                let _ = eval_weights_mode6_rgb_sse(px, &mut w1, e7[0], e7[1], e7[2], e7[3], e7[4], e7[5], p0, p1);
                assert_eq!(w0, w1);
                assert!(w0.iter().all(|&x| x <= 15));

                eval_weights_mode6_rgba(
                    px, &mut w0, e7[0], e7[1], e7[2], e7[6], p0 as i32, e7[3], e7[4], e7[5], e7[7], p1 as i32,
                );
                let _ = eval_weights_mode6_rgba_sse(
                    px, &mut w1, e7[0], e7[1], e7[2], e7[6], p0 as i32, e7[3], e7[4], e7[5], e7[7], p1 as i32,
                );
                assert_eq!(w0, w1);

                eval_weights_mode5_2bit_rgb(px, &mut w0, e7[0], e7[1], e7[2], e7[3], e7[4], e7[5]);
                let _ = eval_weights_mode5_2bit_rgb_sse(px, &mut w1, e7[0], e7[1], e7[2], e7[3], e7[4], e7[5]);
                assert_eq!(w0, w1);

                let (la, ha) = (rng.byte() as i32, rng.byte() as i32);
                eval_weights_mode5_2bit_a(px, &mut w0, la, ha);
                let _ = eval_weights_mode5_2bit_a_sse(px, &mut w1, la, ha);
                assert_eq!(w0, w1);

                let e5: Vec<i32> = e7.iter().map(|v| v & 31).collect();
                eval_weights_mode4_3bit_rgb(px, &mut w0, e5[0], e5[1], e5[2], e5[3], e5[4], e5[5]);
                let _ = eval_weights_mode4_3bit_rgb_sse(px, &mut w1, e5[0], e5[1], e5[2], e5[3], e5[4], e5[5]);
                assert_eq!(w0, w1);
                assert!(w0.iter().all(|&x| x <= 7));
                eval_weights_mode4_2bit_rgb(px, &mut w0, e5[0], e5[1], e5[2], e5[3], e5[4], e5[5]);
                let _ = eval_weights_mode4_2bit_rgb_sse(px, &mut w1, e5[0], e5[1], e5[2], e5[3], e5[4], e5[5]);
                assert_eq!(w0, w1);
                assert!(w0.iter().all(|&x| x <= 3));

                let e6: Vec<i32> = e7.iter().map(|v| v & 63).collect();
                eval_weights_mode4_2bit_a(px, &mut w0, e6[6], e6[7]);
                let _ = eval_weights_mode4_2bit_a_sse(px, &mut w1, e6[6], e6[7]);
                assert_eq!(w0, w1);
                eval_weights_mode4_3bit_a(px, &mut w0, e6[6], e6[7]);
                let _ = eval_weights_mode4_3bit_a_sse(px, &mut w1, e6[6], e6[7]);
                assert_eq!(w0, w1);

                let mask = rng.next() & 0xFFFF;
                let b = |m: u32| -> [u32; 2] { [(e7[0] as u32) & m, (e7[3] as u32) & m] };
                let b2 = |m: u32| -> [u32; 2] { [(e7[1] as u32) & m, (e7[4] as u32) & m] };
                eval_weights_mode1_rgb(px, &mut w0, &b(63), &b2(63), &b(63), &b2(63), &b(63), &b2(63), &[p0, p1], mask);
                let _ = eval_weights_mode1_rgb_sse(
                    px,
                    &mut w1,
                    &b(63),
                    &b2(63),
                    &b(63),
                    &b2(63),
                    &b(63),
                    &b2(63),
                    &[p0, p1],
                    mask,
                );
                assert_eq!(w0, w1);
                assert!(w0.iter().all(|&x| x <= 7));

                let pb4 = [p0, p1, p1, p0];
                eval_weights_mode3_rgb(
                    px,
                    &mut w0,
                    &b(127),
                    &b2(127),
                    &b(127),
                    &b2(127),
                    &b(127),
                    &b2(127),
                    &pb4,
                    mask,
                );
                let _ = eval_weights_mode3_rgb_sse(
                    px,
                    &mut w1,
                    &b(127),
                    &b2(127),
                    &b(127),
                    &b2(127),
                    &b(127),
                    &b2(127),
                    &pb4,
                    mask,
                );
                assert_eq!(w0, w1);

                eval_weights_mode7_rgba(
                    px,
                    &mut w0,
                    &b(31),
                    &b2(31),
                    &b(31),
                    &b2(31),
                    &b2(31),
                    &b(31),
                    &b2(31),
                    &b(31),
                    &pb4,
                    mask,
                );
                let _ = eval_weights_mode7_rgba_sse(
                    px,
                    &mut w1,
                    &b(31),
                    &b2(31),
                    &b(31),
                    &b2(31),
                    &b2(31),
                    &b(31),
                    &b2(31),
                    &b(31),
                    &pb4,
                    mask,
                );
                assert_eq!(w0, w1);

                let b3 = |m: u32| -> [u32; 3] { [(e7[0] as u32) & m, (e7[3] as u32) & m, (e7[6] as u32) & m] };
                let pb6 = [p0, p1, p1, p0, p0, p0];
                let pat = rng.next() & 15;
                eval_weights_mode0_rgb(px, &mut w0, &b3(15), &b3(15), &b3(15), &b3(15), &b3(15), &b3(15), &pb6, pat);
                let _ = eval_weights_mode0_rgb_sse(
                    px,
                    &mut w1,
                    &b3(15),
                    &b3(15),
                    &b3(15),
                    &b3(15),
                    &b3(15),
                    &b3(15),
                    &pb6,
                    pat,
                );
                assert_eq!(w0, w1);
                let pat = rng.next() & 63;
                eval_weights_mode2_rgb(px, &mut w0, &b3(31), &b3(31), &b3(31), &b3(31), &b3(31), &b3(31), pat);
                let _ =
                    eval_weights_mode2_rgb_sse(px, &mut w1, &b3(31), &b3(31), &b3(31), &b3(31), &b3(31), &b3(31), pat);
                assert_eq!(w0, w1);
                assert!(w0.iter().all(|&x| x <= 3));
            }
        }
    }

    /// The mode 6 RGB `_sse` result equals an independent recomputation via `bc7_sse_4`.
    #[test]
    fn eval_weights_mode6_sse_recompute() {
        let mut rng = Lcg(4242);
        for px in &test_blocks() {
            let e: Vec<i32> = (0..6).map(|_| (rng.next() & 127) as i32).collect();
            let (p0, p1) = (rng.next() & 1, rng.next() & 1);
            let mut w = [0u8; 16];
            let sse = eval_weights_mode6_rgb_sse(px, &mut w, e[0], e[1], e[2], e[3], e[4], e[5], p0, p1);
            let l =
                [from_7_p(e[0] as u32, p0), from_7_p(e[1] as u32, p0), from_7_p(e[2] as u32, p0), from_7_p(127, p0)];
            let h =
                [from_7_p(e[3] as u32, p1), from_7_p(e[4] as u32, p1), from_7_p(e[5] as u32, p1), from_7_p(127, p1)];
            let mut expect = 0u32;
            for i in 0..16 {
                let wt = G_BC7_WEIGHTS4[w[i] as usize] as i32;
                for c in 0..4 {
                    let interp = l[c] as i32 + (((h[c] as i32 - l[c] as i32) * wt + 32) >> 6);
                    expect += ((px[i][c] as i32 - interp) * (px[i][c] as i32 - interp)) as u32;
                }
            }
            assert_eq!(sse, expect);
        }
    }

    #[test]
    fn analytical_estimates() {
        // e_levels 256: only the weight term. Dw = 1/3, (1/9) * (1/12) * 255^2 * 16.
        let v = analytical_quant_est_sse_1(256, 4, 255, 1.0, 1.0, 16);
        assert!((v - 65025.0 * 16.0 / 108.0).abs() < 0.05, "{v}");
        let m = analytical_quant_est_sse(256, 4, 1, &[255, 0, 0, 0], None, 1.0, 16);
        assert!((m - v).abs() < 0.05);
        // span_weights scale the span term.
        let m2 = analytical_quant_est_sse(256, 4, 2, &[255, 255, 0, 0], Some(&[0.5, 0.5, 9.0, 9.0]), 1.0, 16);
        assert!((m2 - v).abs() < 0.05);
        // The endpoint term: (1/127)^2 * (1/12) * ab_sum * 255^2 * chans * scale.
        let ab_sum = (2.0f32 * 4.0 - 1.0) / (3.0 * 3.0);
        let e = analytical_quant_est_sse(128, 4, 3, &[0; 4], None, 1.0, 1);
        let expect = (1.0f32 / 127.0).powi(2) * (ab_sum / 12.0) * 65025.0 * 3.0;
        assert!((e - expect).abs() < 1e-4, "{e} {expect}");
        // num_chans > 4: no panic.
        let _ = analytical_quant_est_sse(64, 8, 4, &[i32::MAX; 4], None, 1.0, 16);
    }

    #[test]
    #[allow(clippy::float_cmp)]
    fn slam_to_line() {
        // All variance along r, axis r: nothing left over.
        let mut r = -1.0f32;
        assert_eq!(estimate_slam_to_line_sse_3d(&[10.0, 0.0, 0.0, 0.0, 0.0, 0.0], 2.0, 0.0, 0.0, Some(&mut r)), 0.0);
        assert_eq!(r, 0.0);
        // Axis g: all of it is left over.
        let v = estimate_slam_to_line_sse_3d(&[10.0, 0.0, 0.0, 0.0, 0.0, 0.0], 0.0, 1.0, 0.0, Some(&mut r));
        assert_eq!((v, r), (10.0, 1.0));
        // Zero axis: the default diagonal.
        let v = estimate_slam_to_line_sse_3d(&[1.0, 0.0, 0.0, 1.0, 0.0, 1.0], 0.0, 0.0, 0.0, None);
        assert!((v - 2.0).abs() < 1e-5);
        // Tiny total: ratio 0.
        let _ = estimate_slam_to_line_sse_3d(&[0.0; 6], 1.0, 1.0, 1.0, Some(&mut r));
        assert_eq!(r, 0.0);

        let mut cov4 = [0.0f32; 10];
        cov4[9] = 4.0;
        assert_eq!(estimate_slam_to_line_sse_4d(&cov4, 0.0, 0.0, 0.0, 3.0, Some(&mut r)), 0.0);
        assert_eq!(r, 0.0);
        let v = estimate_slam_to_line_sse_4d(&cov4, 0.0, 0.0, 0.0, 0.0, Some(&mut r)); // default axis: 0.25 * 4 kept
        assert!((v - 3.0).abs() < 1e-5 && (r - 0.75).abs() < 1e-5);
    }

    #[test]
    fn calc_sse_matches_decode() {
        use super::super::pack::pack_mode5_solid;
        let mut block: Bc7Block = [0; 16];
        let c: ColorRgba = [12, 200, 77, 255];
        pack_mode5_solid(&mut block, &c);
        let mut dec = [[0u8; 4]; 16];
        assert!(crate::bc7u::unpack_bc7(&block, &mut dec));
        assert_eq!(calc_sse(&block, &dec), 0);
        let mut px = dec;
        px[3][1] = px[3][1].wrapping_add(5);
        assert_eq!(calc_sse(&block, &px), 25);
    }
}
