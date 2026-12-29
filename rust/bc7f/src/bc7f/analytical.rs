// bc7f/analytical.rs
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

//! The top-level BC7 encoders (C++ `bc7f`, `basisu_transcoder.cpp`): [`fast_pack_bc7_rgb_analytical`],
//! [`fast_pack_bc7_rgb_partial_analytical`], [`fast_pack_bc7_rgba_analytical`],
//! [`fast_pack_bc7_rgba_partial_analytical`] and the dispatchers [`fast_pack_bc7_auto_rgba`] /
//! [`fast_pack_bc7_auto_rgb`].
//!
//! A straight port of the C++ scalar path (SIMD paths not ported; each SIMD site is
//! noted where it was), no perf statistics (`BASISU_BC7F_PERF_STATS` = 0: the `g_total_*` counter increments are
//! omitted), and only the compiled branch of each `#if 0` / `#else` (noted at each site). The C++ repeats the solid
//! check, the covariance, the trivial mode 6 path and the mode 6 fallback in each function; so does this port.
//!
//! PORTING NOTES (whole file):
//! * the C++ compares whole pixels as `*(const uint32_t*)&pPixels[i]`: here `px32` (the same 4 bytes, little-endian;
//!   only compared for equality);
//! * the C++ `int` / `uint32_t` mixes in the principal-axis dot products (`(int expr) + i` with `uint32_t i`, then
//!   stored to `int`) are `wrapping_add` on i32 (the same bits); every product sum is at most 255 * 32768 * 4 < 2^31
//!   (`|saxis| <= 2048 << 4`);
//! * the C++ `(int)((uint32_t)saxis << 4U)` is `((saxis as u32) << 4) as i32`;
//! * `float -> int` casts are `as i32` (saturating; the C++ values are in range for every 8-bit input);
//! * uninitialized C++ locals (`cur_weights`, candidate blocks, `x1..w1`) are zero-initialized: every element is written
//!   before it is read (candidate blocks are copied only after their packer returned success / an actual SSE);
//! * the C++ `fabs(float)` on a `float` is exact in f32 (or through double: the same value);
//! * C++ `basisu::minimum` / `maximum` (2, 3 and 4 arguments) are `minimum`, `maximum`, ... with the C++'s exact
//!   comparisons and nesting.

// The C++ is all `int` / `uint32_t` / `float` casts (each mirrors a C++ cast); the long functions, the bool-to-int
// conversions, the repeated branches and the single-letter names are the C++'s.
#![allow(
    clippy::cast_possible_truncation,
    clippy::cast_lossless,
    clippy::cast_possible_wrap,
    clippy::cast_sign_loss,
    clippy::cast_precision_loss,
    clippy::needless_range_loop,
    clippy::too_many_lines,
    clippy::many_single_char_names,
    clippy::similar_names,
    clippy::bool_to_int_with_if,
    clippy::if_same_then_else,
    clippy::needless_late_init,
    clippy::collapsible_else_if,
    clippy::verbose_bit_mask,
    clippy::trivially_copy_pass_by_ref
)]

use super::common::{
    Vec4F, analytical_quant_est_sse, calc_sse, compute_least_squares_endpoints_3d,
    compute_least_squares_endpoints_3d_z, compute_least_squares_endpoints_4d, compute_pca_3d, compute_pca_4d,
    eval_weights_mode6_rgb, eval_weights_mode6_rgb_sse, eval_weights_mode6_rgba, eval_weights_mode6_rgba_sse,
    fast_opt_q7_flt_rgba, fast_opt_q7_int_rgb, fast_opt_q7_int_rgba, fast_opt_q7_ls_rgb, g_bc7_4bit_ls_tab, to_7_f,
    to_7_pbit,
};
use super::mode13_02::{pack_mode0_or_2_rgb, pack_mode1_or_3_rgb, pack_mode02_or_13_rgb_analytical};
use super::mode45_7::{Mode45EstState, estimate_mode4_or_5, finish_pack_mode4_or_5, pack_mode4_or_5, pack_mode7_rgba};
use super::pack::{encode_mode6_rgba_block, pack_mode5_solid};
use super::{
    C_PACK_BC7_FLAG_DISABLE_RGB_DUAL_PLANE, C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA, C_PACK_BC7_FLAG_NON_ANALYTICAL_RGB,
    C_PACK_BC7_FLAG_NON_ANALYTICAL_RGBA, C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB,
    C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA, C_PACK_BC7_FLAG_PBIT_OPT_MODE6, C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB,
    C_PACK_BC7_FLAG_USE_2_SUBSETS_RGBA, C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB, C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGB,
    C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGBA, C_PACK_BC7_FLAG_USE_TRIVIAL_MODE6,
};
use crate::tables::{Bc7Block, ColorRgba};

/// C++ `TRIVIAL_BLOCK_THRESH_RGB` (`basisu_transcoder.cpp`): skip PCA/LS threshold (uses the trivial mode 6 encoder).
pub const TRIVIAL_BLOCK_THRESH_RGB: i32 = 20 * 16;
/// C++ `TRIVIAL_BLOCK_THRESH_RGBA` (`basisu_transcoder.cpp`).
pub const TRIVIAL_BLOCK_THRESH_RGBA: i32 = 2 * 16;

// Dual plane (basisu_transcoder.cpp; the `#if 0` alternative values are not compiled).
/// C++ `DP_BLOCK_VAR_THRESH`: use dual plane threshold.
pub const DP_BLOCK_VAR_THRESH: i32 = 2 * 16;
/// C++ `STRONG_CORR_THRESH`.
pub const STRONG_CORR_THRESH: f32 = 0.85;

// 2-3 subsets (basisu_transcoder.cpp; the `#if 0` alternative values are not compiled).
/// C++ `MIN_BLOCK_MAX_VAR_23SUBSETS`.
pub const MIN_BLOCK_MAX_VAR_23SUBSETS: i32 = 100 * 16;
/// C++ `HIGH_ORTHO_ENERGY_THRESH`: use 2+ subsets threshold.
pub const HIGH_ORTHO_ENERGY_THRESH: f32 = 1.0 * 16.0;
/// C++ `ORTHO_RATIO_23SUBSET_RATIO_THRESH`.
pub const ORTHO_RATIO_23SUBSET_RATIO_THRESH: f32 = 0.004;
/// C++ `ABS_ORTHO_ENERGY_BYPASS_THRESH`: absolute off-axis SSE bypass (4.0 MSE * 48 samples) for high-contrast blocks.
pub const ABS_ORTHO_ENERGY_BYPASS_THRESH: f32 = 192.0;

// RGBA dual plane (basisu_transcoder.cpp; the `#if 0` alternative values are not compiled).
/// C++ `DP_BLOCK_VAR_THRESH_RGBA`: use dual plane threshold.
pub const DP_BLOCK_VAR_THRESH_RGBA: i32 = 16;
/// C++ `ALPHA_DECORR_THRESHOLD`.
pub const ALPHA_DECORR_THRESHOLD: f32 = 0.995;
/// C++ `STRONG_DECORR_THRESH_RGBA`.
pub const STRONG_DECORR_THRESH_RGBA: f32 = 0.85;

/// C++ `MIN_BLOCK_MAX_VAR_3SUBSETS` (`basisu_transcoder.cpp`): use 3 subsets threshold.
pub const MIN_BLOCK_MAX_VAR_3SUBSETS: i32 = 500 * 16;

/// C++ `MIN_BLOCK_MAX_VAR_23SUBSETS_RGBA` (`basisu_transcoder.cpp`).
pub const MIN_BLOCK_MAX_VAR_23SUBSETS_RGBA: i32 = 100 * 16;
/// C++ `HIGH_ORTHO_ENERGY_THRESH_RGBA` (`basisu_transcoder.cpp`): use 2+ subsets threshold.
pub const HIGH_ORTHO_ENERGY_THRESH_RGBA: f32 = 1.0 * 16.0;
/// C++ `ORTHO_RATIO_23SUBSET_RATIO_THRESH_RGBA` (`basisu_transcoder.cpp`).
pub const ORTHO_RATIO_23SUBSET_RATIO_THRESH_RGBA: f32 = 0.004;
/// C++ `ABS_ORTHO_ENERGY_BYPASS_THRESH_RGBA`: absolute off-axis SSE bypass (4.0 MSE * 64 samples) for high-contrast
/// blocks.
pub const ABS_ORTHO_ENERGY_BYPASS_THRESH_RGBA: f32 = 256.0;

/// C++ `basisu::minimum(S a, S b)` (`basisu_containers.h`): `(a < b) ? a : b`.
#[inline]
fn minimum<S: PartialOrd>(a: S, b: S) -> S {
    if a < b { a } else { b }
}

/// C++ `basisu::maximum(S a, S b)` (`basisu_containers.h`): `(a > b) ? a : b`.
#[inline]
fn maximum<S: PartialOrd>(a: S, b: S) -> S {
    if a > b { a } else { b }
}

/// C++ `basisu::minimum(a, b, c)` = `minimum(minimum(a, b), c)`.
#[inline]
fn minimum3<S: PartialOrd>(a: S, b: S, c: S) -> S {
    minimum(minimum(a, b), c)
}

/// C++ `basisu::maximum(a, b, c)` = `maximum(maximum(a, b), c)`.
#[inline]
fn maximum3<S: PartialOrd>(a: S, b: S, c: S) -> S {
    maximum(maximum(a, b), c)
}

/// C++ `basisu::minimum(a, b, c, d)` = `minimum(minimum(minimum(a, b), c), d)`.
#[inline]
fn minimum4<S: PartialOrd>(a: S, b: S, c: S, d: S) -> S {
    minimum(minimum(minimum(a, b), c), d)
}

/// C++ `basisu::maximum(a, b, c, d)` = `maximum(maximum(maximum(a, b), c), d)`.
#[inline]
fn maximum4<S: PartialOrd>(a: S, b: S, c: S, d: S) -> S {
    maximum(maximum(maximum(a, b), c), d)
}

/// The C++ `*(const uint32_t*)&pPixels[i]` whole-pixel value (only compared for equality).
#[inline]
fn px32(p: &ColorRgba) -> u32 {
    u32::from_le_bytes(*p)
}

/// One RGB dot product of the C++ principal-axis min/max search: `(r * saxis_r + g * saxis_g + b * saxis_b) + i`
/// (the `+ i` is the C++'s `int + uint32_t`, stored to `int`: a wrapping add).
#[inline]
fn dot3(p: &ColorRgba, saxis_r: i32, saxis_g: i32, saxis_b: i32, i: u32) -> i32 {
    (p[0] as i32 * saxis_r + p[1] as i32 * saxis_g + p[2] as i32 * saxis_b).wrapping_add(i as i32)
}

/// The RGBA form of [`dot3`].
#[inline]
fn dot4(p: &ColorRgba, saxis_r: i32, saxis_g: i32, saxis_b: i32, saxis_a: i32, i: u32) -> i32 {
    (p[0] as i32 * saxis_r + p[1] as i32 * saxis_g + p[2] as i32 * saxis_b + p[3] as i32 * saxis_a)
        .wrapping_add(i as i32)
}

/// C++ `bc7f::pack_mode45_or_subsets_rgb_analytical`: cold out-of-line helper for RGB analytical blocks that qualify
/// for both 2/3-subset modes and dual-plane (strictly <= 1 encode/block).
#[inline(never)]
#[allow(clippy::too_many_arguments)]
pub fn pack_mode45_or_subsets_rgb_analytical(
    block: &mut Bc7Block,
    pixels: &[ColorRgba; 16],
    desired_dp_chan: u32,
    block_max_var: i32,
    alt_xr: f32,
    alt_xg: f32,
    alt_xb: f32,
    mean_r: i32,
    mean_g: i32,
    mean_b: i32,
    mode6_sse_est: f32,
    flags: u32,
) -> bool {
    let mut m45 = Mode45EstState::default();
    let mode45_valid = estimate_mode4_or_5(&mut m45, pixels, desired_dp_chan, mode6_sse_est, flags, None);
    let subset_sse_to_beat = if mode45_valid { m45.sse_est } else { mode6_sse_est };

    if ((flags & C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB) != 0)
        && (block_max_var >= MIN_BLOCK_MAX_VAR_3SUBSETS)
        && pack_mode02_or_13_rgb_analytical(
            block,
            pixels,
            alt_xr,
            alt_xg,
            alt_xb,
            mean_r,
            mean_g,
            mean_b,
            subset_sse_to_beat,
            flags,
        )
    {
        return true;
    }

    if pack_mode1_or_3_rgb(
        block,
        pixels,
        alt_xr,
        alt_xg,
        alt_xb,
        mean_r,
        mean_g,
        mean_b,
        subset_sse_to_beat,
        flags,
        None,
        None,
    ) {
        return true;
    }

    if mode45_valid {
        finish_pack_mode4_or_5(block, pixels, &m45, None);
        return true;
    }

    false
}

/// C++ `bc7f::fast_pack_bc7_rgb_analytical` (`basisu_transcoder.cpp`). Assumes the block has NO ALPHA (the solid block check
/// assumes every A is 255).
pub fn fast_pack_bc7_rgb_analytical(block: &mut Bc7Block, pixels: &[ColorRgba; 16], mut flags: u32) {
    debug_assert!(g_bc7_4bit_ls_tab()[1][0] != 0.0);

    // Opaque in, opaque out: mode 6's p-bits are shared with alpha, so they're forced to 1 (A = 255) instead of chosen
    // for RGB. The other modes used here keep A = 255 on their own.
    if (flags & C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA) != 0 {
        flags &= !C_PACK_BC7_FLAG_PBIT_OPT_MODE6;
    }

    let fc = px32(&pixels[0]);
    if fc == px32(&pixels[15]) {
        let mut k = 1usize;
        while k < 15 {
            if px32(&pixels[k]) != fc {
                break;
            }
            k += 1;
        }

        if k == 15 {
            pack_mode5_solid(block, &pixels[0]);
            return;
        }
    }

    let (mut total_r, mut total_g, mut total_b) = (0i32, 0i32, 0i32);

    let (mut min_r, mut min_g, mut min_b) = (255i32, 255i32, 255i32);
    let (mut max_r, mut max_g, mut max_b) = (0i32, 0i32, 0i32);

    for i in 0..16 {
        let (r, g, b) = (pixels[i][0] as i32, pixels[i][1] as i32, pixels[i][2] as i32);

        total_r += r;
        total_g += g;
        total_b += b;

        min_r = minimum(min_r, r);
        min_g = minimum(min_g, g);
        min_b = minimum(min_b, b);
        max_r = maximum(max_r, r);
        max_g = maximum(max_g, g);
        max_b = maximum(max_b, b);
    }

    let (mean_r, mean_g, mean_b) = ((total_r + 8) >> 4, (total_g + 8) >> 4, (total_b + 8) >> 4);

    // covar rows are:
    // 0, 1, 2
    // 1, 3, 4
    // 2, 4, 5
    let mut icov = [0i32; 6];

    for i in 0..16 {
        let r = pixels[i][0] as i32 - mean_r;
        let g = pixels[i][1] as i32 - mean_g;
        let b = pixels[i][2] as i32 - mean_b;
        icov[0] += r * r;
        icov[1] += r * g;
        icov[2] += r * b;
        icov[3] += g * g;
        icov[4] += g * b;
        icov[5] += b * b;
    }

    let block_max_var = maximum3(icov[0], icov[3], icov[5]); // not divided by 16, i.e. scaled by 16

    // not redundant due to uint32_t test above, which could be fooled by alpha accidentally passed in
    if block_max_var == 0 {
        pack_mode5_solid(block, &pixels[0]);
        return;
    }

    // check for dual plane, if a single component is very strongly decorrelated then switch to modes 4/5
    let mut desired_dp_chan: i32 = -1;

    if (flags & C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGB) != 0
        && ((flags & C_PACK_BC7_FLAG_DISABLE_RGB_DUAL_PLANE) == 0)
        && (block_max_var >= DP_BLOCK_VAR_THRESH)
    {
        // 0,1
        // 0,2
        // 1,2
        let (has_r, has_g, has_b) = (icov[0] > 16, icov[3] > 16, icov[5] > 16);

        let total_active_chans = has_r as u32 + has_g as u32 + has_b as u32;

        if total_active_chans >= 2 {
            let (r_var, g_var, b_var) = (icov[0] as f32, icov[3] as f32, icov[5] as f32);

            let rg_corr = if has_r && has_g { (icov[1] as f32 / (r_var * g_var).sqrt()).abs() } else { 1.0f32 };
            let rb_corr = if has_r && has_b { (icov[2] as f32 / (r_var * b_var).sqrt()).abs() } else { 1.0f32 };
            let gb_corr = if has_g && has_b { (icov[4] as f32 / (g_var * b_var).sqrt()).abs() } else { 1.0f32 };

            let min_p = minimum3(rg_corr, rb_corr, gb_corr);
            if min_p < STRONG_CORR_THRESH {
                if total_active_chans == 2 {
                    if !has_r {
                        desired_dp_chan = 1;
                    } else if !has_g {
                        desired_dp_chan = 0;
                    } else {
                        desired_dp_chan = 0;
                    }
                } else {
                    // see if rg/rb is weakly correlated vs. gb
                    if (rg_corr < gb_corr) && (rb_corr < gb_corr) {
                        desired_dp_chan = 0;
                    }
                    // see if gr/gb is weakly correlated vs. rb
                    else if (rg_corr < rb_corr) && (gb_corr < rb_corr) {
                        desired_dp_chan = 1;
                    }
                    // assume b is weakest
                    else {
                        desired_dp_chan = 2;
                    }
                }
            }
        }
    }

    if (flags & C_PACK_BC7_FLAG_USE_TRIVIAL_MODE6) != 0
        && ((desired_dp_chan == -1) && (block_max_var < TRIVIAL_BLOCK_THRESH_RGB))
    {
        let mut low_c = i32::MAX;
        let mut high_c = 0i32;

        for i in 0..16 {
            let y =
                ((16 * 2) * pixels[i][0] as i32 + (16 * 4) * pixels[i][1] as i32 + 16 * pixels[i][2] as i32) + i as i32;
            low_c = minimum(low_c, y);
            high_c = maximum(high_c, y);
        }

        low_c &= 0xF;
        high_c &= 0xF;
        let (low_c, high_c) = (low_c as usize, high_c as usize);

        let (mut p0, mut p1, mut lr, mut lg, mut lb, mut hr, mut hg, mut hb) = (0i32, 0, 0, 0, 0, 0, 0, 0);

        if (flags & C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0 {
            fast_opt_q7_int_rgb(&pixels[low_c], &mut lr, &mut lg, &mut lb, &mut p0);
            fast_opt_q7_int_rgb(&pixels[high_c], &mut hr, &mut hg, &mut hb, &mut p1);
        } else {
            p0 = 1;
            p1 = 1;

            lr = to_7_pbit(pixels[low_c][0] as i32, p0);
            lg = to_7_pbit(pixels[low_c][1] as i32, p0);
            lb = to_7_pbit(pixels[low_c][2] as i32, p0);
            hr = to_7_pbit(pixels[high_c][0] as i32, p1);
            hg = to_7_pbit(pixels[high_c][1] as i32, p1);
            hb = to_7_pbit(pixels[high_c][2] as i32, p1);
        }

        let mut cur_weights = [0u8; 16];

        // C++ SIMD path not ported.
        eval_weights_mode6_rgb(pixels, &mut cur_weights, lr, lg, lb, hr, hg, hb, p0 as u32, p1 as u32);

        encode_mode6_rgba_block(
            block,
            lr as u32,
            lg as u32,
            lb as u32,
            127,
            p0 as u32,
            hr as u32,
            hg as u32,
            hb as u32,
            127,
            p1 as u32,
            &cur_weights,
        );

        return;
    }

    let mut cov = [0.0f32; 6];
    for i in 0..6 {
        cov[i] = icov[i] as f32;
    }

    // quite rough mode 6 SSE estimate (explictly higher bound): if some other mode can't even beat this, don't use it
    // and we fall back to a decently strong mode 6
    let spans: [i32; 4] = [max_r - min_r, max_g - min_g, max_b - min_b, 0];

    // need_sse_estimates MUST be set correctly or subtle mode selection issues will occur.
    let need_sse_estimates = ((flags & C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB) != 0) || (desired_dp_chan >= 0);

    let (mut alt_xr, mut alt_xg, mut alt_xb) = (0.0f32, 0.0f32, 0.0f32);
    let mut split = [0.0f32; 3];
    let (mut mode6_slam_to_line_sse_est, mut mode6_ortho_ratio) = (0.0f32, 0.0f32);
    let has_pca = compute_pca_3d(
        &cov,
        &mut alt_xr,
        &mut alt_xg,
        &mut alt_xb,
        if need_sse_estimates { Some(&mut mode6_slam_to_line_sse_est) } else { None },
        if need_sse_estimates { Some(&mut mode6_ortho_ratio) } else { None },
        Some(&mut split),
    );
    let (split_xr, split_xg, split_xb) = (split[0], split[1], split[2]);
    let mode6_sse_est = if need_sse_estimates {
        mode6_slam_to_line_sse_est + analytical_quant_est_sse(128, 16, 3, &spans, None, 1.0, 16)
    } else {
        0.0
    };

    let try_subsets = ((flags & C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB) != 0)
        && (block_max_var >= MIN_BLOCK_MAX_VAR_23SUBSETS)
        && (((mode6_ortho_ratio > ORTHO_RATIO_23SUBSET_RATIO_THRESH)
            && (mode6_slam_to_line_sse_est >= HIGH_ORTHO_ENERGY_THRESH))
            || (mode6_slam_to_line_sse_est >= ABS_ORTHO_ENERGY_BYPASS_THRESH));

    if try_subsets {
        debug_assert!(need_sse_estimates);

        if desired_dp_chan >= 0 {
            if pack_mode45_or_subsets_rgb_analytical(
                block,
                pixels,
                desired_dp_chan as u32,
                block_max_var,
                split_xr,
                split_xg,
                split_xb,
                mean_r,
                mean_g,
                mean_b,
                mode6_sse_est,
                flags,
            ) {
                return;
            }
        } else {
            if ((flags & C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB) != 0)
                && (block_max_var >= MIN_BLOCK_MAX_VAR_3SUBSETS)
                && pack_mode02_or_13_rgb_analytical(
                    block,
                    pixels,
                    split_xr,
                    split_xg,
                    split_xb,
                    mean_r,
                    mean_g,
                    mean_b,
                    mode6_sse_est,
                    flags,
                )
            {
                return;
            }

            if pack_mode1_or_3_rgb(
                block,
                pixels,
                split_xr,
                split_xg,
                split_xb,
                mean_r,
                mean_g,
                mean_b,
                mode6_sse_est,
                flags,
                None,
                None,
            ) {
                return;
            }
        }
    } else if desired_dp_chan >= 0 {
        debug_assert!(need_sse_estimates);

        if pack_mode4_or_5(block, pixels, desired_dp_chan as u32, mode6_sse_est, flags, None, None) {
            return;
        }
    }

    let (mut saxis_r, mut saxis_g, mut saxis_b) = (306i32, 601i32, 117i32);
    if has_pca {
        saxis_r = (alt_xr * 2048.0f32) as i32;
        saxis_g = (alt_xg * 2048.0f32) as i32;
        saxis_b = (alt_xb * 2048.0f32) as i32;
    }

    saxis_r = ((saxis_r as u32) << 4) as i32;
    saxis_g = ((saxis_g as u32) << 4) as i32;
    saxis_b = ((saxis_b as u32) << 4) as i32;

    let mut low_dot = i32::MAX;
    let mut high_dot = i32::MIN;

    // C++ SIMD path (`bc7_proj_minmax_indices_sse41`) not ported.
    let mut i = 0usize;
    while i < 16 {
        debug_assert_eq!(dot3(&pixels[i], saxis_r, saxis_g, saxis_b, 0) & 0xF, 0); // sanity
        debug_assert_eq!(dot3(&pixels[i + 1], saxis_r, saxis_g, saxis_b, 0) & 0xF, 0);
        debug_assert_eq!(dot3(&pixels[i + 2], saxis_r, saxis_g, saxis_b, 0) & 0xF, 0);
        debug_assert_eq!(dot3(&pixels[i + 3], saxis_r, saxis_g, saxis_b, 0) & 0xF, 0);

        let dot0 = dot3(&pixels[i], saxis_r, saxis_g, saxis_b, i as u32);
        let dot1 = dot3(&pixels[i + 1], saxis_r, saxis_g, saxis_b, i as u32 + 1);
        let dot2 = dot3(&pixels[i + 2], saxis_r, saxis_g, saxis_b, i as u32 + 2);
        let dot3_ = dot3(&pixels[i + 3], saxis_r, saxis_g, saxis_b, i as u32 + 3);

        let min_d01 = minimum(dot0, dot1);
        let max_d01 = maximum(dot0, dot1);

        let min_d23 = minimum(dot2, dot3_);
        let max_d23 = maximum(dot2, dot3_);

        let min_d = minimum(min_d01, min_d23);
        let max_d = maximum(max_d01, max_d23);

        low_dot = minimum(low_dot, min_d);
        high_dot = maximum(high_dot, max_d);

        i += 4;
    }

    let low_c = (low_dot & 15) as usize;
    let high_c = (high_dot & 15) as usize;

    let (mut p0, mut p1, mut lr, mut lg, mut lb, mut hr, mut hg, mut hb) = (0i32, 0, 0, 0, 0, 0, 0, 0);

    if (flags & C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0 {
        fast_opt_q7_int_rgb(&pixels[low_c], &mut lr, &mut lg, &mut lb, &mut p0);
        fast_opt_q7_int_rgb(&pixels[high_c], &mut hr, &mut hg, &mut hb, &mut p1);
    } else {
        // explictly force pbits to 1, that way alpha is always 255 and we don't slow down the entire encoder by 4-8%
        // for a tiny ~.1 dB PSNR gain (not worth it)
        p0 = 1;
        p1 = 1;
        lr = to_7_pbit(pixels[low_c][0] as i32, p0);
        lg = to_7_pbit(pixels[low_c][1] as i32, p0);
        lb = to_7_pbit(pixels[low_c][2] as i32, p0);
        hr = to_7_pbit(pixels[high_c][0] as i32, p1);
        hg = to_7_pbit(pixels[high_c][1] as i32, p1);
        hb = to_7_pbit(pixels[high_c][2] as i32, p1);
    }

    let mut cur_weights = [0u8; 16];

    // C++ SIMD path not ported.
    eval_weights_mode6_rgb(pixels, &mut cur_weights, lr, lg, lb, hr, hg, hb, p0 as u32, p1 as u32);

    let mut xl: Vec4F = [0.0; 4];
    let mut xh: Vec4F = [0.0; 4];
    let mut uxl: Vec4F = [0.0; 4];
    let mut uxh: Vec4F = [0.0; 4];
    let (mut m6_z00, mut m6_z10, mut m6_z11) = (0.0f32, 0.0f32, 0.0f32);
    let res = if (flags & C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0 {
        compute_least_squares_endpoints_3d_z(
            16,
            &cur_weights,
            16,
            g_bc7_4bit_ls_tab(),
            &mut xl,
            &mut xh,
            pixels,
            total_r as f32,
            total_g as f32,
            total_b as f32,
            &mut m6_z00,
            &mut m6_z10,
            &mut m6_z11,
            &mut uxl,
            &mut uxh,
        )
    } else {
        compute_least_squares_endpoints_3d(
            16,
            &cur_weights,
            16,
            g_bc7_4bit_ls_tab(),
            &mut xl,
            &mut xh,
            pixels,
            total_r as f32,
            total_g as f32,
            total_b as f32,
        )
    };

    if res {
        if (flags & C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0 {
            fast_opt_q7_ls_rgb(
                uxl[0], uxl[1], uxl[2], uxh[0], uxh[1], uxh[2], m6_z11, m6_z00, m6_z10, &mut lr, &mut lg, &mut lb,
                &mut hr, &mut hg, &mut hb, &mut p0, &mut p1,
            );
        } else {
            p0 = 1;
            p1 = 1;
            lr = to_7_f(xl[0], p0);
            lg = to_7_f(xl[1], p0);
            lb = to_7_f(xl[2], p0);

            hr = to_7_f(xh[0], p1);
            hg = to_7_f(xh[1], p1);
            hb = to_7_f(xh[2], p1);
        }

        // C++ SIMD path not ported.
        eval_weights_mode6_rgb(pixels, &mut cur_weights, lr, lg, lb, hr, hg, hb, p0 as u32, p1 as u32);
    }

    // pbits set to 1 to ensure alpha is always decoded to fully opaque (255)
    encode_mode6_rgba_block(
        block,
        lr as u32,
        lg as u32,
        lb as u32,
        127,
        p0 as u32,
        hr as u32,
        hg as u32,
        hb as u32,
        127,
        p1 as u32,
        &cur_weights,
    );
}

/// C++ `bc7f::fast_pack_bc7_rgb_partial_analytical` (`basisu_transcoder.cpp`). Assumes the block has NO ALPHA. Returns the
/// block's actual SSE (0 for the solid paths, like the C++).
pub fn fast_pack_bc7_rgb_partial_analytical(block: &mut Bc7Block, pixels: &[ColorRgba; 16], mut flags: u32) -> u32 {
    debug_assert!(g_bc7_4bit_ls_tab()[1][0] != 0.0);

    // Opaque in, opaque out: as in fast_pack_bc7_rgb_analytical(), mode 6's p-bits are forced to 1. When that changes
    // the encoding (the caller asked for cPackBC7FlagPBitOptMode6), an accepted mode 6 least squares refit gets a
    // second refit pass, kept only if its actual SSE is lower.
    let exact_opaque_refit = (flags & (C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA | C_PACK_BC7_FLAG_PBIT_OPT_MODE6))
        == (C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA | C_PACK_BC7_FLAG_PBIT_OPT_MODE6);
    if exact_opaque_refit {
        flags &= !C_PACK_BC7_FLAG_PBIT_OPT_MODE6;
    }

    let fc = px32(&pixels[0]);
    if fc == px32(&pixels[15]) {
        let mut k = 1usize;
        while k < 15 {
            if px32(&pixels[k]) != fc {
                break;
            }
            k += 1;
        }

        if k == 15 {
            pack_mode5_solid(block, &pixels[0]);
            return 0;
        }
    }

    let (mut total_r, mut total_g, mut total_b) = (0i32, 0i32, 0i32);

    let (mut min_r, mut min_g, mut min_b) = (255i32, 255i32, 255i32);
    let (mut max_r, mut max_g, mut max_b) = (0i32, 0i32, 0i32);

    for i in 0..16 {
        let (r, g, b) = (pixels[i][0] as i32, pixels[i][1] as i32, pixels[i][2] as i32);

        total_r += r;
        total_g += g;
        total_b += b;

        min_r = minimum(min_r, r);
        min_g = minimum(min_g, g);
        min_b = minimum(min_b, b);
        max_r = maximum(max_r, r);
        max_g = maximum(max_g, g);
        max_b = maximum(max_b, b);
    }
    // (min_* / max_* are computed but never read in this function, as in the C++.)
    let _ = (min_r, min_g, min_b, max_r, max_g, max_b);

    let (mean_r, mean_g, mean_b) = ((total_r + 8) >> 4, (total_g + 8) >> 4, (total_b + 8) >> 4);

    // covar rows are:
    // 0, 1, 2
    // 1, 3, 4
    // 2, 4, 5
    let mut icov = [0i32; 6];

    for i in 0..16 {
        let r = pixels[i][0] as i32 - mean_r;
        let g = pixels[i][1] as i32 - mean_g;
        let b = pixels[i][2] as i32 - mean_b;
        icov[0] += r * r;
        icov[1] += r * g;
        icov[2] += r * b;
        icov[3] += g * g;
        icov[4] += g * b;
        icov[5] += b * b;
    }

    let block_max_var = maximum3(icov[0], icov[3], icov[5]); // not divided by 16, i.e. scaled by 16

    // not redundant due to uint32_t test above, which could be fooled by alpha accidentally passed in
    if block_max_var == 0 {
        pack_mode5_solid(block, &pixels[0]);
        return 0;
    }

    // check for dual plane, if a single component is very strongly decorrelated then switch to modes 4/5
    let mut desired_dp_chan: i32 = -1;

    let non_analytical_flag = (flags & C_PACK_BC7_FLAG_NON_ANALYTICAL_RGB) != 0;
    if non_analytical_flag {
        debug_assert!((flags & C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB) != 0);
    }

    if (flags & C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGB) != 0
        && ((flags & C_PACK_BC7_FLAG_DISABLE_RGB_DUAL_PLANE) == 0)
        && ((!non_analytical_flag && (block_max_var >= DP_BLOCK_VAR_THRESH))
            || (non_analytical_flag && (block_max_var >= (DP_BLOCK_VAR_THRESH / 2))))
    {
        // 0,1
        // 0,2
        // 1,2
        let (has_r, has_g, has_b) = (icov[0] > 16, icov[3] > 16, icov[5] > 16);

        let total_active_chans = has_r as u32 + has_g as u32 + has_b as u32;

        if total_active_chans >= 2 {
            let (r_var, g_var, b_var) = (icov[0] as f32, icov[3] as f32, icov[5] as f32);

            let rg_corr = if has_r && has_g { (icov[1] as f32 / (r_var * g_var).sqrt()).abs() } else { 1.0f32 };
            let rb_corr = if has_r && has_b { (icov[2] as f32 / (r_var * b_var).sqrt()).abs() } else { 1.0f32 };
            let gb_corr = if has_g && has_b { (icov[4] as f32 / (g_var * b_var).sqrt()).abs() } else { 1.0f32 };

            let min_p = minimum3(rg_corr, rb_corr, gb_corr);

            let corr_thresh = if non_analytical_flag { 0.999f32 } else { STRONG_CORR_THRESH };

            if min_p < corr_thresh {
                if total_active_chans == 2 {
                    if !has_r {
                        desired_dp_chan = 1;
                    } else if !has_g {
                        desired_dp_chan = 0;
                    } else {
                        desired_dp_chan = 0;
                    }
                } else {
                    // see if rg/rb is weakly correlated vs. gb
                    if (rg_corr < gb_corr) && (rb_corr < gb_corr) {
                        desired_dp_chan = 0;
                    }
                    // see if gr/gb is weakly correlated vs. rb
                    else if (rg_corr < rb_corr) && (gb_corr < rb_corr) {
                        desired_dp_chan = 1;
                    }
                    // assume b is weakest
                    else {
                        desired_dp_chan = 2;
                    }
                }
            }
        }
    }

    if (flags & C_PACK_BC7_FLAG_USE_TRIVIAL_MODE6) != 0
        && ((desired_dp_chan == -1) && (block_max_var < TRIVIAL_BLOCK_THRESH_RGB))
    {
        let mut low_c = i32::MAX;
        let mut high_c = 0i32;

        for i in 0..16 {
            let y =
                ((16 * 2) * pixels[i][0] as i32 + (16 * 4) * pixels[i][1] as i32 + 16 * pixels[i][2] as i32) + i as i32;
            low_c = minimum(low_c, y);
            high_c = maximum(high_c, y);
        }

        low_c &= 0xF;
        high_c &= 0xF;
        let (low_c, high_c) = (low_c as usize, high_c as usize);

        let (mut p0, mut p1, mut lr, mut lg, mut lb, mut hr, mut hg, mut hb) = (0i32, 0, 0, 0, 0, 0, 0, 0);

        if (flags & C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0 {
            fast_opt_q7_int_rgb(&pixels[low_c], &mut lr, &mut lg, &mut lb, &mut p0);
            fast_opt_q7_int_rgb(&pixels[high_c], &mut hr, &mut hg, &mut hb, &mut p1);
        } else {
            p0 = 1;
            p1 = 1;

            lr = to_7_pbit(pixels[low_c][0] as i32, p0);
            lg = to_7_pbit(pixels[low_c][1] as i32, p0);
            lb = to_7_pbit(pixels[low_c][2] as i32, p0);
            hr = to_7_pbit(pixels[high_c][0] as i32, p1);
            hg = to_7_pbit(pixels[high_c][1] as i32, p1);
            hb = to_7_pbit(pixels[high_c][2] as i32, p1);
        }

        let mut cur_weights = [0u8; 16];
        let mode6_actual_sse =
            eval_weights_mode6_rgb_sse(pixels, &mut cur_weights, lr, lg, lb, hr, hg, hb, p0 as u32, p1 as u32);

        encode_mode6_rgba_block(
            block,
            lr as u32,
            lg as u32,
            lb as u32,
            127,
            p0 as u32,
            hr as u32,
            hg as u32,
            hb as u32,
            127,
            p1 as u32,
            &cur_weights,
        );

        // C++ `#ifdef _DEBUG` final sanity check.
        debug_assert_eq!(calc_sse(block, pixels), mode6_actual_sse);

        return mode6_actual_sse;
    }

    let mut cov = [0.0f32; 6];
    for i in 0..6 {
        cov[i] = icov[i] as f32;
    }

    let (mut alt_xr, mut alt_xg, mut alt_xb) = (0.0f32, 0.0f32, 0.0f32);
    let mut split = [0.0f32; 3];
    let (mut mode6_slam_to_line_sse_est, mut mode6_ortho_ratio) = (0.0f32, 0.0f32);
    let has_pca = compute_pca_3d(
        &cov,
        &mut alt_xr,
        &mut alt_xg,
        &mut alt_xb,
        Some(&mut mode6_slam_to_line_sse_est),
        Some(&mut mode6_ortho_ratio),
        Some(&mut split),
    );
    let (split_xr, split_xg, split_xb) = (split[0], split[1], split[2]);

    let (mut saxis_r, mut saxis_g, mut saxis_b) = (306i32, 601i32, 117i32);
    if has_pca {
        saxis_r = (alt_xr * 2048.0f32) as i32;
        saxis_g = (alt_xg * 2048.0f32) as i32;
        saxis_b = (alt_xb * 2048.0f32) as i32;
    }

    saxis_r = ((saxis_r as u32) << 4) as i32;
    saxis_g = ((saxis_g as u32) << 4) as i32;
    saxis_b = ((saxis_b as u32) << 4) as i32;

    let mut low_dot = i32::MAX;
    let mut high_dot = i32::MIN;

    // C++ SIMD path (`bc7_proj_minmax_indices_sse41`) not ported.
    let mut i = 0usize;
    while i < 16 {
        debug_assert_eq!(dot3(&pixels[i], saxis_r, saxis_g, saxis_b, 0) & 0xF, 0); // sanity
        debug_assert_eq!(dot3(&pixels[i + 1], saxis_r, saxis_g, saxis_b, 0) & 0xF, 0);
        debug_assert_eq!(dot3(&pixels[i + 2], saxis_r, saxis_g, saxis_b, 0) & 0xF, 0);
        debug_assert_eq!(dot3(&pixels[i + 3], saxis_r, saxis_g, saxis_b, 0) & 0xF, 0);

        let dot0 = dot3(&pixels[i], saxis_r, saxis_g, saxis_b, i as u32);
        let dot1 = dot3(&pixels[i + 1], saxis_r, saxis_g, saxis_b, i as u32 + 1);
        let dot2 = dot3(&pixels[i + 2], saxis_r, saxis_g, saxis_b, i as u32 + 2);
        let dot3_ = dot3(&pixels[i + 3], saxis_r, saxis_g, saxis_b, i as u32 + 3);

        let min_d01 = minimum(dot0, dot1);
        let max_d01 = maximum(dot0, dot1);

        let min_d23 = minimum(dot2, dot3_);
        let max_d23 = maximum(dot2, dot3_);

        let min_d = minimum(min_d01, min_d23);
        let max_d = maximum(max_d01, max_d23);

        low_dot = minimum(low_dot, min_d);
        high_dot = maximum(high_dot, max_d);

        i += 4;
    }

    let low_c = (low_dot & 15) as usize;
    let high_c = (high_dot & 15) as usize;

    let (mut p0, mut p1, mut lr, mut lg, mut lb, mut hr, mut hg, mut hb) = (0i32, 0, 0, 0, 0, 0, 0, 0);

    if (flags & C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0 {
        fast_opt_q7_int_rgb(&pixels[low_c], &mut lr, &mut lg, &mut lb, &mut p0);
        fast_opt_q7_int_rgb(&pixels[high_c], &mut hr, &mut hg, &mut hb, &mut p1);
    } else {
        // explictly force pbits to 1, that way alpha is always 255 and we don't slow down the entire encoder by 4-8%
        // for a tiny ~.1 dB PSNR gain (not worth it)
        p0 = 1;
        p1 = 1;
        lr = to_7_pbit(pixels[low_c][0] as i32, p0);
        lg = to_7_pbit(pixels[low_c][1] as i32, p0);
        lb = to_7_pbit(pixels[low_c][2] as i32, p0);
        hr = to_7_pbit(pixels[high_c][0] as i32, p1);
        hg = to_7_pbit(pixels[high_c][1] as i32, p1);
        hb = to_7_pbit(pixels[high_c][2] as i32, p1);
    }

    let mut cur_weights = [0u8; 16];

    let mut mode6_actual_sse =
        eval_weights_mode6_rgb_sse(pixels, &mut cur_weights, lr, lg, lb, hr, hg, hb, p0 as u32, p1 as u32);

    if mode6_actual_sse != 0 {
        let mut xl: Vec4F = [0.0; 4];
        let mut xh: Vec4F = [0.0; 4];
        let mut uxl: Vec4F = [0.0; 4];
        let mut uxh: Vec4F = [0.0; 4];
        let (mut m6_z00, mut m6_z10, mut m6_z11) = (0.0f32, 0.0f32, 0.0f32);
        let res = if (flags & C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0 {
            compute_least_squares_endpoints_3d_z(
                16,
                &cur_weights,
                16,
                g_bc7_4bit_ls_tab(),
                &mut xl,
                &mut xh,
                pixels,
                total_r as f32,
                total_g as f32,
                total_b as f32,
                &mut m6_z00,
                &mut m6_z10,
                &mut m6_z11,
                &mut uxl,
                &mut uxh,
            )
        } else {
            compute_least_squares_endpoints_3d(
                16,
                &cur_weights,
                16,
                g_bc7_4bit_ls_tab(),
                &mut xl,
                &mut xh,
                pixels,
                total_r as f32,
                total_g as f32,
                total_b as f32,
            )
        };

        if res {
            let (
                mut trial_p0,
                mut trial_p1,
                mut trial_lr,
                mut trial_lg,
                mut trial_lb,
                mut trial_hr,
                mut trial_hg,
                mut trial_hb,
            ) = (0i32, 0, 0, 0, 0, 0, 0, 0);

            if (flags & C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0 {
                fast_opt_q7_ls_rgb(
                    uxl[0],
                    uxl[1],
                    uxl[2],
                    uxh[0],
                    uxh[1],
                    uxh[2],
                    m6_z11,
                    m6_z00,
                    m6_z10,
                    &mut trial_lr,
                    &mut trial_lg,
                    &mut trial_lb,
                    &mut trial_hr,
                    &mut trial_hg,
                    &mut trial_hb,
                    &mut trial_p0,
                    &mut trial_p1,
                );
            } else {
                trial_p0 = 1;
                trial_p1 = 1;
                trial_lr = to_7_f(xl[0], trial_p0);
                trial_lg = to_7_f(xl[1], trial_p0);
                trial_lb = to_7_f(xl[2], trial_p0);

                trial_hr = to_7_f(xh[0], trial_p1);
                trial_hg = to_7_f(xh[1], trial_p1);
                trial_hb = to_7_f(xh[2], trial_p1);
            }

            let mut trial_weights = [0u8; 16];
            let mut mode6_ls_actual_sse = eval_weights_mode6_rgb_sse(
                pixels,
                &mut trial_weights,
                trial_lr,
                trial_lg,
                trial_lb,
                trial_hr,
                trial_hg,
                trial_hb,
                trial_p0 as u32,
                trial_p1 as u32,
            );
            if mode6_ls_actual_sse < mode6_actual_sse {
                mode6_actual_sse = mode6_ls_actual_sse;
                cur_weights = trial_weights;
                p0 = trial_p0;
                p1 = trial_p1;
                lr = trial_lr;
                lg = trial_lg;
                lb = trial_lb;
                hr = trial_hr;
                hg = trial_hg;
                hb = trial_hb;

                // cPackBC7FlagExactOpaqueAlpha: refit again from the new weights (the p-bits stay 1).
                if exact_opaque_refit
                    && compute_least_squares_endpoints_3d(
                        16,
                        &cur_weights,
                        16,
                        g_bc7_4bit_ls_tab(),
                        &mut xl,
                        &mut xh,
                        pixels,
                        total_r as f32,
                        total_g as f32,
                        total_b as f32,
                    )
                {
                    debug_assert!((p0 == 1) && (p1 == 1));

                    trial_lr = to_7_f(xl[0], 1);
                    trial_lg = to_7_f(xl[1], 1);
                    trial_lb = to_7_f(xl[2], 1);
                    trial_hr = to_7_f(xh[0], 1);
                    trial_hg = to_7_f(xh[1], 1);
                    trial_hb = to_7_f(xh[2], 1);

                    mode6_ls_actual_sse = eval_weights_mode6_rgb_sse(
                        pixels,
                        &mut trial_weights,
                        trial_lr,
                        trial_lg,
                        trial_lb,
                        trial_hr,
                        trial_hg,
                        trial_hb,
                        1,
                        1,
                    );
                    if mode6_ls_actual_sse < mode6_actual_sse {
                        mode6_actual_sse = mode6_ls_actual_sse;
                        cur_weights = trial_weights;
                        lr = trial_lr;
                        lg = trial_lg;
                        lb = trial_lb;
                        hr = trial_hr;
                        hg = trial_hg;
                        hb = trial_hb;
                    }
                }
            }
        }
    }

    let mut mode02_actual_sse = u32::MAX;
    let mut mode02_candidate_block: Bc7Block = [0; 16];

    let mut mode13_actual_sse = u32::MAX;
    let mut mode13_candidate_block: Bc7Block = [0; 16];

    let mut mode45_actual_sse = u32::MAX;
    let mut mode45_candidate_block: Bc7Block = [0; 16];

    if mode6_actual_sse != 0 {
        if non_analytical_flag {
            // No gates: very expensive.
            if (flags & C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB) != 0 {
                if (flags & C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB) != 0 {
                    pack_mode0_or_2_rgb(
                        &mut mode02_candidate_block,
                        pixels,
                        split_xr,
                        split_xg,
                        split_xb,
                        mean_r,
                        mean_g,
                        mean_b,
                        1e+9f32,
                        flags,
                        None,
                        Some(&mut mode02_actual_sse),
                    );
                }

                pack_mode1_or_3_rgb(
                    &mut mode13_candidate_block,
                    pixels,
                    split_xr,
                    split_xg,
                    split_xb,
                    mean_r,
                    mean_g,
                    mean_b,
                    1e+9f32,
                    flags,
                    None,
                    Some(&mut mode13_actual_sse),
                );
            }

            if ((flags & C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGB) != 0)
                && ((flags & C_PACK_BC7_FLAG_DISABLE_RGB_DUAL_PLANE) == 0)
            {
                // todo: determine best def channel here
                pack_mode4_or_5(
                    &mut mode45_candidate_block,
                    pixels,
                    if desired_dp_chan >= 0 { desired_dp_chan as u32 } else { 1 },
                    1e+9f32,
                    flags,
                    None,
                    Some(&mut mode45_actual_sse),
                );
            }
        } else {
            if ((flags & C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB) != 0) && (block_max_var >= MIN_BLOCK_MAX_VAR_23SUBSETS) {
                let high_ortho_energy_flag = ((mode6_ortho_ratio > ORTHO_RATIO_23SUBSET_RATIO_THRESH)
                    && (mode6_slam_to_line_sse_est >= HIGH_ORTHO_ENERGY_THRESH))
                    || (mode6_slam_to_line_sse_est >= ABS_ORTHO_ENERGY_BYPASS_THRESH);

                if high_ortho_energy_flag {
                    if (flags & C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB) != 0 && (block_max_var >= MIN_BLOCK_MAX_VAR_3SUBSETS)
                    {
                        pack_mode0_or_2_rgb(
                            &mut mode02_candidate_block,
                            pixels,
                            split_xr,
                            split_xg,
                            split_xb,
                            mean_r,
                            mean_g,
                            mean_b,
                            1e+9f32,
                            flags,
                            None,
                            Some(&mut mode02_actual_sse),
                        );
                        pack_mode1_or_3_rgb(
                            &mut mode13_candidate_block,
                            pixels,
                            split_xr,
                            split_xg,
                            split_xb,
                            mean_r,
                            mean_g,
                            mean_b,
                            1e+9f32,
                            flags,
                            None,
                            Some(&mut mode13_actual_sse),
                        );
                    } else {
                        pack_mode1_or_3_rgb(
                            &mut mode13_candidate_block,
                            pixels,
                            split_xr,
                            split_xg,
                            split_xb,
                            mean_r,
                            mean_g,
                            mean_b,
                            1e+9f32,
                            flags,
                            None,
                            Some(&mut mode13_actual_sse),
                        );
                    }
                }
            }

            if desired_dp_chan >= 0 {
                debug_assert!((flags & C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGB) != 0);

                pack_mode4_or_5(
                    &mut mode45_candidate_block,
                    pixels,
                    desired_dp_chan as u32,
                    1e+9f32,
                    flags,
                    None,
                    Some(&mut mode45_actual_sse),
                );
            }
        }
    }

    let best_actual_sse = minimum4(mode6_actual_sse, mode02_actual_sse, mode13_actual_sse, mode45_actual_sse);

    if mode6_actual_sse == best_actual_sse {
        // pbits set to 1 to ensure alpha is always decoded to fully opaque (255)
        encode_mode6_rgba_block(
            block,
            lr as u32,
            lg as u32,
            lb as u32,
            127,
            p0 as u32,
            hr as u32,
            hg as u32,
            hb as u32,
            127,
            p1 as u32,
            &cur_weights,
        );
    } else if (mode45_actual_sse != u32::MAX) && (best_actual_sse == mode45_actual_sse) {
        *block = mode45_candidate_block;
    } else if (mode02_actual_sse != u32::MAX) && (best_actual_sse == mode02_actual_sse) {
        *block = mode02_candidate_block;
    } else if (mode13_actual_sse != u32::MAX) && (best_actual_sse == mode13_actual_sse) {
        *block = mode13_candidate_block;
    } else {
        debug_assert!(false, "fast_pack_bc7_rgb_partial_analytical: no candidate");
    }

    // C++ `#ifdef _DEBUG` final sanity check.
    debug_assert_eq!(calc_sse(block, pixels), best_actual_sse);

    best_actual_sse
}

/// C++ `bc7f::exact_opaque_to_rgb` (`basisu_transcoder.cpp`): with `cPackBC7FlagExactOpaqueAlpha`, is the block opaque (it then
/// goes to the RGB encoder `fast_pack_bc7_auto_rgba()` would pick)?
#[inline]
#[must_use]
pub fn exact_opaque_to_rgb(pixels: &[ColorRgba; 16], flags: u32) -> bool {
    if (flags & C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA) == 0 {
        return false;
    }
    let mut i = 0usize;
    while i < 16 {
        if (pixels[i][3] < 255) || (pixels[i + 1][3] < 255) || (pixels[i + 2][3] < 255) || (pixels[i + 3][3] < 255) {
            return false;
        }
        i += 4;
    }
    true
}

/// C++ `bc7f::pack_mode45_or_7_rgba_analytical`: cold out-of-line helper for RGBA analytical blocks that qualify for
/// both mode 7 and dual-plane (strictly <= 1 encode/block).
#[inline(never)]
#[allow(clippy::too_many_arguments)]
pub fn pack_mode45_or_7_rgba_analytical(
    block: &mut Bc7Block,
    pixels: &[ColorRgba; 16],
    desired_dp_chan: u32,
    x1: f32,
    y1: f32,
    z1: f32,
    w1: f32,
    mean_r: i32,
    mean_g: i32,
    mean_b: i32,
    mean_a: i32,
    mode6_sse_est: f32,
    flags: u32,
) -> bool {
    let mut m45 = Mode45EstState::default();
    let mode45_valid_flag = estimate_mode4_or_5(&mut m45, pixels, desired_dp_chan, mode6_sse_est, flags, None);
    let mode7_sse_to_beat = if mode45_valid_flag { m45.sse_est } else { mode6_sse_est };
    if pack_mode7_rgba(
        block,
        pixels,
        x1,
        y1,
        z1,
        w1,
        mean_r,
        mean_g,
        mean_b,
        mean_a,
        mode7_sse_to_beat,
        flags,
        None,
        None,
    ) {
        return true;
    }
    if mode45_valid_flag {
        finish_pack_mode4_or_5(block, pixels, &m45, None);
        return true;
    }
    false
}

/// C++ `bc7f::fast_pack_bc7_rgba_analytical` (`basisu_transcoder.cpp`). Assumes the block HAS alpha (an opaque block isn't
/// what you want here: it won't use the 2-3 subset RGB modes; with `cPackBC7FlagExactOpaqueAlpha` an opaque block goes
/// to the RGB encoder).
pub fn fast_pack_bc7_rgba_analytical(block: &mut Bc7Block, pixels: &[ColorRgba; 16], flags: u32) {
    debug_assert!(g_bc7_4bit_ls_tab()[1][0] != 0.0);

    if exact_opaque_to_rgb(pixels, flags) {
        if (flags & C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB) != 0 {
            fast_pack_bc7_rgb_partial_analytical(block, pixels, flags);
        } else {
            fast_pack_bc7_rgb_analytical(block, pixels, flags);
        }
        return;
    }

    let fc = px32(&pixels[0]);
    if fc == px32(&pixels[15]) {
        let mut k = 1usize;
        while k < 15 {
            if px32(&pixels[k]) != fc {
                break;
            }
            k += 1;
        }

        if k == 15 {
            pack_mode5_solid(block, &pixels[0]);
            return;
        }
    }

    let (mut total_r, mut total_g, mut total_b, mut total_a) = (0i32, 0i32, 0i32, 0i32);
    let (mut min_r, mut min_g, mut min_b, mut min_a) = (255i32, 255i32, 255i32, 255i32);
    let (mut max_r, mut max_g, mut max_b, mut max_a) = (0i32, 0i32, 0i32, 0i32);

    for i in 0..16 {
        let (r, g, b, a) = (pixels[i][0] as i32, pixels[i][1] as i32, pixels[i][2] as i32, pixels[i][3] as i32);

        total_r += r;
        total_g += g;
        total_b += b;
        total_a += a;

        min_r = minimum(min_r, r);
        min_g = minimum(min_g, g);
        min_b = minimum(min_b, b);
        min_a = minimum(min_a, a);
        max_r = maximum(max_r, r);
        max_g = maximum(max_g, g);
        max_b = maximum(max_b, b);
        max_a = maximum(max_a, a);
    }

    debug_assert!((min_r != max_r) || (min_g != max_g) || (min_b != max_b) || (min_a != max_a));

    let (mean_r, mean_g, mean_b, mean_a) =
        ((total_r + 8) >> 4, (total_g + 8) >> 4, (total_b + 8) >> 4, (total_a + 8) >> 4);

    // covar rows are:
    // 0=rr 1=rg 2=rb 3=ra / 4=gg 5=gb 6=ga / 7=bb 8=ba / 9=aa
    //
    // 0 1 2 3
    // 1 4 5 6
    // 2 5 7 8
    // 3 6 8 9
    //
    // trace at 0,4,7,9
    let mut icov4 = [0i32; 10];

    for i in 0..16 {
        let r = pixels[i][0] as i32 - mean_r;
        let g = pixels[i][1] as i32 - mean_g;
        let b = pixels[i][2] as i32 - mean_b;
        let a = pixels[i][3] as i32 - mean_a;

        icov4[0] += r * r;
        icov4[1] += r * g;
        icov4[2] += r * b;
        icov4[3] += r * a;
        icov4[4] += g * g;
        icov4[5] += g * b;
        icov4[6] += g * a;
        icov4[7] += b * b;
        icov4[8] += b * a;
        icov4[9] += a * a;
    }

    let block_max_var4 = maximum4(icov4[0], icov4[4], icov4[7], icov4[9]); // not divided by 16, i.e. scaled by 16
    debug_assert!(block_max_var4 != 0); // solid blocks already filtered out

    // check for dual plane, if a single component is very strongly decorrelated then switch to modes 4/5
    let mut desired_dp_chan: i32 = -1;

    if (flags & C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGBA) != 0 && (block_max_var4 >= DP_BLOCK_VAR_THRESH_RGBA) {
        // Prefer A, if not strongly decorrelated then check RGB.
        let (r_var, g_var, b_var, a_var) = (icov4[0] as f32, icov4[4] as f32, icov4[7] as f32, icov4[9] as f32);

        let has_a = icov4[9] > 0;

        if has_a {
            let p_03 = if icov4[0] != 0 { (icov4[3] as f32 / (r_var * a_var).sqrt()).abs() } else { 1.0f32 };
            let p_13 = if icov4[4] != 0 { (icov4[6] as f32 / (g_var * a_var).sqrt()).abs() } else { 1.0f32 };
            let p_23 = if icov4[7] != 0 { (icov4[8] as f32 / (b_var * a_var).sqrt()).abs() } else { 1.0f32 };

            let min_p = minimum3(p_03, p_13, p_23);
            if min_p < ALPHA_DECORR_THRESHOLD {
                desired_dp_chan = 3;
            }
        }

        if (desired_dp_chan < 0) && ((flags & C_PACK_BC7_FLAG_DISABLE_RGB_DUAL_PLANE) == 0) {
            let (has_r, has_g, has_b) = (icov4[0] > 16, icov4[4] > 16, icov4[7] > 16);
            let total_active_chans_rgb = has_r as u32 + has_g as u32 + has_b as u32;

            if total_active_chans_rgb >= 2 {
                let rg_corr = if has_r && has_g { (icov4[1] as f32 / (r_var * g_var).sqrt()).abs() } else { 1.0f32 };
                let rb_corr = if has_r && has_b { (icov4[2] as f32 / (r_var * b_var).sqrt()).abs() } else { 1.0f32 };
                let gb_corr = if has_g && has_b { (icov4[5] as f32 / (g_var * b_var).sqrt()).abs() } else { 1.0f32 };

                let min_p = minimum3(rg_corr, rb_corr, gb_corr);
                if min_p < STRONG_DECORR_THRESH_RGBA {
                    if total_active_chans_rgb == 2 {
                        if !has_r {
                            desired_dp_chan = 1;
                        } else if !has_g {
                            desired_dp_chan = 0;
                        } else {
                            desired_dp_chan = 0;
                        }
                    } else {
                        // see if rg/rb is weakly correlated vs. gb
                        if (rg_corr < gb_corr) && (rb_corr < gb_corr) {
                            desired_dp_chan = 0;
                        }
                        // see if gr/gb is weakly correlated vs. rb
                        else if (rg_corr < rb_corr) && (gb_corr < rb_corr) {
                            desired_dp_chan = 1;
                        }
                        // assume b is weakest
                        else {
                            desired_dp_chan = 2;
                        }
                    }
                }
            }
        }
    }

    if (flags & C_PACK_BC7_FLAG_USE_TRIVIAL_MODE6) != 0
        && ((desired_dp_chan == -1) && (block_max_var4 < TRIVIAL_BLOCK_THRESH_RGBA))
    {
        let mut low_c = i32::MAX;
        let mut high_c = 0i32;

        for i in 0..16 {
            let mut y = (16 * 2) * pixels[i][0] as i32
                + (16 * 4) * pixels[i][1] as i32
                + 16 * pixels[i][2] as i32
                + (16 * 4) * pixels[i][3] as i32;
            debug_assert_eq!(y & 0xF, 0);
            y += i as i32;
            low_c = minimum(low_c, y);
            high_c = maximum(high_c, y);
        }

        low_c &= 0xF;
        high_c &= 0xF;
        let (low_c, high_c) = (low_c as usize, high_c as usize);

        let (mut p0, mut p1, mut lr, mut lg, mut lb, mut la, mut hr, mut hg, mut hb, mut ha) =
            (0i32, 0, 0, 0, 0, 0, 0, 0, 0, 0);

        if (flags & C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0 {
            fast_opt_q7_int_rgba(&pixels[low_c], &mut lr, &mut lg, &mut lb, &mut la, &mut p0);
            fast_opt_q7_int_rgba(&pixels[high_c], &mut hr, &mut hg, &mut hb, &mut ha, &mut p1);
        } else {
            p0 = (pixels[low_c][3] > 128) as i32;
            p1 = (pixels[high_c][3] > 128) as i32;

            lr = to_7_pbit(pixels[low_c][0] as i32, p0);
            lg = to_7_pbit(pixels[low_c][1] as i32, p0);
            lb = to_7_pbit(pixels[low_c][2] as i32, p0);
            la = to_7_pbit(pixels[low_c][3] as i32, p0);
            hr = to_7_pbit(pixels[high_c][0] as i32, p1);
            hg = to_7_pbit(pixels[high_c][1] as i32, p1);
            hb = to_7_pbit(pixels[high_c][2] as i32, p1);
            ha = to_7_pbit(pixels[high_c][3] as i32, p1);
        }

        let mut cur_weights = [0u8; 16];
        eval_weights_mode6_rgba(pixels, &mut cur_weights, lr, lg, lb, la, p0, hr, hg, hb, ha, p1);

        encode_mode6_rgba_block(
            block,
            lr as u32,
            lg as u32,
            lb as u32,
            la as u32,
            p0 as u32,
            hr as u32,
            hg as u32,
            hb as u32,
            ha as u32,
            p1 as u32,
            &cur_weights,
        );

        return;
    }

    let mut cov4 = [0.0f32; 10];
    for i in 0..10 {
        cov4[i] = icov4[i] as f32;
    }

    let (mut x1, mut y1, mut z1, mut w1) = (0.0f32, 0.0f32, 0.0f32, 0.0f32);
    let mut split = [0.0f32; 4];
    let (mut mode6_slam_to_line_sse_est, mut mode6_ortho_ratio) = (0.0f32, 0.0f32);
    let has_pca = compute_pca_4d(
        &cov4,
        &mut x1,
        &mut y1,
        &mut z1,
        &mut w1,
        Some(&mut mode6_slam_to_line_sse_est),
        Some(&mut mode6_ortho_ratio),
        Some(&mut split),
    );
    let (split_x1, split_y1, split_z1, split_w1) = (split[0], split[1], split[2], split[3]);

    let spans: [i32; 4] = [max_r - min_r, max_g - min_g, max_b - min_b, max_a - min_a];
    let mode6_sse_est = mode6_slam_to_line_sse_est + analytical_quant_est_sse(128, 16, 4, &spans, None, 1.0, 16);

    let try_mode7 = ((flags & C_PACK_BC7_FLAG_USE_2_SUBSETS_RGBA) != 0)
        && (block_max_var4 >= MIN_BLOCK_MAX_VAR_23SUBSETS_RGBA)
        && (((mode6_ortho_ratio > ORTHO_RATIO_23SUBSET_RATIO_THRESH_RGBA)
            && (mode6_slam_to_line_sse_est >= HIGH_ORTHO_ENERGY_THRESH_RGBA))
            || (mode6_slam_to_line_sse_est >= ABS_ORTHO_ENERGY_BYPASS_THRESH_RGBA));

    if try_mode7 {
        if desired_dp_chan >= 0 {
            if pack_mode45_or_7_rgba_analytical(
                block,
                pixels,
                desired_dp_chan as u32,
                split_x1,
                split_y1,
                split_z1,
                split_w1,
                mean_r,
                mean_g,
                mean_b,
                mean_a,
                mode6_sse_est,
                flags,
            ) {
                return;
            }
        } else if pack_mode7_rgba(
            block,
            pixels,
            split_x1,
            split_y1,
            split_z1,
            split_w1,
            mean_r,
            mean_g,
            mean_b,
            mean_a,
            mode6_sse_est,
            flags,
            None,
            None,
        ) {
            return;
        }
    } else if (desired_dp_chan >= 0)
        && pack_mode4_or_5(block, pixels, desired_dp_chan as u32, mode6_sse_est, flags, None, None)
    {
        return;
    }

    // Fall back to mode 6
    let (mut saxis_r, mut saxis_g, mut saxis_b, mut saxis_a) = (256i32, 256i32, 256i32, 256i32);
    if has_pca {
        saxis_r = (x1 * 2048.0f32) as i32;
        saxis_g = (y1 * 2048.0f32) as i32;
        saxis_b = (z1 * 2048.0f32) as i32;
        saxis_a = (w1 * 2048.0f32) as i32;
    }

    saxis_r = ((saxis_r as u32) << 4) as i32;
    saxis_g = ((saxis_g as u32) << 4) as i32;
    saxis_b = ((saxis_b as u32) << 4) as i32;
    saxis_a = ((saxis_a as u32) << 4) as i32;

    let mut low_dot = i32::MAX;
    let mut high_dot = i32::MIN;

    let mut i = 0usize;
    while i < 16 {
        debug_assert_eq!(dot4(&pixels[i], saxis_r, saxis_g, saxis_b, saxis_a, 0) & 0xF, 0); // sanity
        debug_assert_eq!(dot4(&pixels[i + 1], saxis_r, saxis_g, saxis_b, saxis_a, 0) & 0xF, 0);
        debug_assert_eq!(dot4(&pixels[i + 2], saxis_r, saxis_g, saxis_b, saxis_a, 0) & 0xF, 0);
        debug_assert_eq!(dot4(&pixels[i + 3], saxis_r, saxis_g, saxis_b, saxis_a, 0) & 0xF, 0);

        let dot0 = dot4(&pixels[i], saxis_r, saxis_g, saxis_b, saxis_a, i as u32);
        let dot1 = dot4(&pixels[i + 1], saxis_r, saxis_g, saxis_b, saxis_a, i as u32 + 1);
        let dot2 = dot4(&pixels[i + 2], saxis_r, saxis_g, saxis_b, saxis_a, i as u32 + 2);
        let dot3_ = dot4(&pixels[i + 3], saxis_r, saxis_g, saxis_b, saxis_a, i as u32 + 3);

        let min_d01 = minimum(dot0, dot1);
        let max_d01 = maximum(dot0, dot1);

        let min_d23 = minimum(dot2, dot3_);
        let max_d23 = maximum(dot2, dot3_);

        let min_d = minimum(min_d01, min_d23);
        let max_d = maximum(max_d01, max_d23);

        low_dot = minimum(low_dot, min_d);
        high_dot = maximum(high_dot, max_d);

        i += 4;
    }

    let low_c = (low_dot & 15) as usize;
    let high_c = (high_dot & 15) as usize;

    let (mut p0, mut p1, mut lr, mut lg, mut lb, mut la, mut hr, mut hg, mut hb, mut ha) =
        (0i32, 0, 0, 0, 0, 0, 0, 0, 0, 0);

    if (flags & C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0 {
        fast_opt_q7_int_rgba(&pixels[low_c], &mut lr, &mut lg, &mut lb, &mut la, &mut p0);
        fast_opt_q7_int_rgba(&pixels[high_c], &mut hr, &mut hg, &mut hb, &mut ha, &mut p1);
    } else {
        p0 = (pixels[low_c][3] > 128) as i32;
        p1 = (pixels[high_c][3] > 128) as i32;

        lr = to_7_pbit(pixels[low_c][0] as i32, p0);
        lg = to_7_pbit(pixels[low_c][1] as i32, p0);
        lb = to_7_pbit(pixels[low_c][2] as i32, p0);
        la = to_7_pbit(pixels[low_c][3] as i32, p0);
        hr = to_7_pbit(pixels[high_c][0] as i32, p1);
        hg = to_7_pbit(pixels[high_c][1] as i32, p1);
        hb = to_7_pbit(pixels[high_c][2] as i32, p1);
        ha = to_7_pbit(pixels[high_c][3] as i32, p1);
    }

    let mut cur_weights = [0u8; 16];
    eval_weights_mode6_rgba(pixels, &mut cur_weights, lr, lg, lb, la, p0, hr, hg, hb, ha, p1);

    let mut xl: Vec4F = [0.0; 4];
    let mut xh: Vec4F = [0.0; 4];
    let res = compute_least_squares_endpoints_4d(
        16,
        &cur_weights,
        16,
        g_bc7_4bit_ls_tab(),
        &mut xl,
        &mut xh,
        pixels,
        total_r as f32,
        total_g as f32,
        total_b as f32,
        total_a as f32,
    );

    if res {
        if (flags & C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0 {
            fast_opt_q7_flt_rgba(xl[0], xl[1], xl[2], xl[3], &mut lr, &mut lg, &mut lb, &mut la, &mut p0);
            fast_opt_q7_flt_rgba(xh[0], xh[1], xh[2], xh[3], &mut hr, &mut hg, &mut hb, &mut ha, &mut p1);
        } else {
            p0 = (xl[3] >= 129.0f32) as i32;
            lr = to_7_f(xl[0], p0);
            lg = to_7_f(xl[1], p0);
            lb = to_7_f(xl[2], p0);
            la = to_7_f(xl[3], p0);

            p1 = (xh[3] >= 129.0f32) as i32;
            hr = to_7_f(xh[0], p1);
            hg = to_7_f(xh[1], p1);
            hb = to_7_f(xh[2], p1);
            ha = to_7_f(xh[3], p1);
        }

        eval_weights_mode6_rgba(pixels, &mut cur_weights, lr, lg, lb, la, p0, hr, hg, hb, ha, p1);
    }

    encode_mode6_rgba_block(
        block,
        lr as u32,
        lg as u32,
        lb as u32,
        la as u32,
        p0 as u32,
        hr as u32,
        hg as u32,
        hb as u32,
        ha as u32,
        p1 as u32,
        &cur_weights,
    );
}

/// C++ `bc7f::fast_pack_bc7_rgba_partial_analytical` (`basisu_transcoder.cpp`). Returns the block's actual SSE (0 for a solid
/// block, like the C++; with `cPackBC7FlagExactOpaqueAlpha` an opaque block's RGBA SSE from the RGB encoder).
pub fn fast_pack_bc7_rgba_partial_analytical(block: &mut Bc7Block, pixels: &[ColorRgba; 16], flags: u32) -> u32 {
    debug_assert!(g_bc7_4bit_ls_tab()[1][0] != 0.0);

    // Opaque in, opaque out (see exact_opaque_to_rgb()). Returns the block's RGBA SSE either way (the analytical RGB
    // encoder doesn't compute it).
    if exact_opaque_to_rgb(pixels, flags) {
        if (flags & C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB) != 0 {
            return fast_pack_bc7_rgb_partial_analytical(block, pixels, flags);
        }
        fast_pack_bc7_rgb_analytical(block, pixels, flags);
        return calc_sse(block, pixels);
    }

    let fc = px32(&pixels[0]);
    if fc == px32(&pixels[15]) {
        let mut k = 1usize;
        while k < 15 {
            if px32(&pixels[k]) != fc {
                break;
            }
            k += 1;
        }

        if k == 15 {
            pack_mode5_solid(block, &pixels[0]);
            return 0;
        }
    }

    let (mut total_r, mut total_g, mut total_b, mut total_a) = (0i32, 0i32, 0i32, 0i32);
    let (mut min_r, mut min_g, mut min_b, mut min_a) = (255i32, 255i32, 255i32, 255i32);
    let (mut max_r, mut max_g, mut max_b, mut max_a) = (0i32, 0i32, 0i32, 0i32);

    for i in 0..16 {
        let (r, g, b, a) = (pixels[i][0] as i32, pixels[i][1] as i32, pixels[i][2] as i32, pixels[i][3] as i32);

        total_r += r;
        total_g += g;
        total_b += b;
        total_a += a;

        min_r = minimum(min_r, r);
        min_g = minimum(min_g, g);
        min_b = minimum(min_b, b);
        min_a = minimum(min_a, a);
        max_r = maximum(max_r, r);
        max_g = maximum(max_g, g);
        max_b = maximum(max_b, b);
        max_a = maximum(max_a, a);
    }

    debug_assert!((min_r != max_r) || (min_g != max_g) || (min_b != max_b) || (min_a != max_a));

    let (mean_r, mean_g, mean_b, mean_a) =
        ((total_r + 8) >> 4, (total_g + 8) >> 4, (total_b + 8) >> 4, (total_a + 8) >> 4);

    // covar rows are:
    // 0=rr 1=rg 2=rb 3=ra / 4=gg 5=gb 6=ga / 7=bb 8=ba / 9=aa
    //
    // 0 1 2 3
    // 1 4 5 6
    // 2 5 7 8
    // 3 6 8 9
    //
    // trace at 0,4,7,9
    let mut icov4 = [0i32; 10];

    for i in 0..16 {
        let r = pixels[i][0] as i32 - mean_r;
        let g = pixels[i][1] as i32 - mean_g;
        let b = pixels[i][2] as i32 - mean_b;
        let a = pixels[i][3] as i32 - mean_a;

        icov4[0] += r * r;
        icov4[1] += r * g;
        icov4[2] += r * b;
        icov4[3] += r * a;
        icov4[4] += g * g;
        icov4[5] += g * b;
        icov4[6] += g * a;
        icov4[7] += b * b;
        icov4[8] += b * a;
        icov4[9] += a * a;
    }

    let block_max_var4 = maximum4(icov4[0], icov4[4], icov4[7], icov4[9]); // not divided by 16, i.e. scaled by 16
    debug_assert!(block_max_var4 != 0); // solid blocks already filtered out

    // check for dual plane, if a single component is very strongly decorrelated then switch to modes 4/5
    let mut desired_dp_chan: i32 = -1;

    let non_analytical_flag = (flags & C_PACK_BC7_FLAG_NON_ANALYTICAL_RGBA) != 0;
    if non_analytical_flag {
        debug_assert!((flags & C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA) != 0);
    }

    if (flags & C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGBA) != 0
        && ((!non_analytical_flag && (block_max_var4 >= DP_BLOCK_VAR_THRESH_RGBA))
            || (non_analytical_flag && (block_max_var4 > 16)))
    {
        // Prefer A, if not strongly decorrelated then check RGB.
        let (r_var, g_var, b_var, a_var) = (icov4[0] as f32, icov4[4] as f32, icov4[7] as f32, icov4[9] as f32);

        let has_a = icov4[9] > 0;

        if has_a {
            let p_03 = if icov4[0] != 0 { (icov4[3] as f32 / (r_var * a_var).sqrt()).abs() } else { 1.0f32 };
            let p_13 = if icov4[4] != 0 { (icov4[6] as f32 / (g_var * a_var).sqrt()).abs() } else { 1.0f32 };
            let p_23 = if icov4[7] != 0 { (icov4[8] as f32 / (b_var * a_var).sqrt()).abs() } else { 1.0f32 };

            let min_p = minimum3(p_03, p_13, p_23);
            if min_p < ALPHA_DECORR_THRESHOLD {
                desired_dp_chan = 3;
            }
        }

        if (desired_dp_chan < 0) && ((flags & C_PACK_BC7_FLAG_DISABLE_RGB_DUAL_PLANE) == 0) {
            let (has_r, has_g, has_b) = (icov4[0] > 16, icov4[4] > 16, icov4[7] > 16);
            let total_active_chans_rgb = has_r as u32 + has_g as u32 + has_b as u32;

            if total_active_chans_rgb >= 2 {
                let rg_corr = if has_r && has_g { (icov4[1] as f32 / (r_var * g_var).sqrt()).abs() } else { 1.0f32 };
                let rb_corr = if has_r && has_b { (icov4[2] as f32 / (r_var * b_var).sqrt()).abs() } else { 1.0f32 };
                let gb_corr = if has_g && has_b { (icov4[5] as f32 / (g_var * b_var).sqrt()).abs() } else { 1.0f32 };

                let min_p = minimum3(rg_corr, rb_corr, gb_corr);

                let decorr_thresh = if non_analytical_flag { 0.999f32 } else { STRONG_DECORR_THRESH_RGBA };
                if min_p < decorr_thresh {
                    if total_active_chans_rgb == 2 {
                        if !has_r {
                            desired_dp_chan = 1;
                        } else if !has_g {
                            desired_dp_chan = 0;
                        } else {
                            desired_dp_chan = 0;
                        }
                    } else {
                        // see if rg/rb is weakly correlated vs. gb
                        if (rg_corr < gb_corr) && (rb_corr < gb_corr) {
                            desired_dp_chan = 0;
                        }
                        // see if gr/gb is weakly correlated vs. rb
                        else if (rg_corr < rb_corr) && (gb_corr < rb_corr) {
                            desired_dp_chan = 1;
                        }
                        // assume b is weakest
                        else {
                            desired_dp_chan = 2;
                        }
                    }
                }
            }
        }
    }

    if (flags & C_PACK_BC7_FLAG_USE_TRIVIAL_MODE6) != 0
        && ((desired_dp_chan == -1) && (block_max_var4 < TRIVIAL_BLOCK_THRESH_RGBA))
    {
        let mut low_c = i32::MAX;
        let mut high_c = 0i32;

        for i in 0..16 {
            let mut y = (16 * 2) * pixels[i][0] as i32
                + (16 * 4) * pixels[i][1] as i32
                + 16 * pixels[i][2] as i32
                + (16 * 4) * pixels[i][3] as i32;
            debug_assert_eq!(y & 0xF, 0);
            y += i as i32;
            low_c = minimum(low_c, y);
            high_c = maximum(high_c, y);
        }

        low_c &= 0xF;
        high_c &= 0xF;
        let (low_c, high_c) = (low_c as usize, high_c as usize);

        let (mut p0, mut p1, mut lr, mut lg, mut lb, mut la, mut hr, mut hg, mut hb, mut ha) =
            (0i32, 0, 0, 0, 0, 0, 0, 0, 0, 0);

        if (flags & C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0 {
            fast_opt_q7_int_rgba(&pixels[low_c], &mut lr, &mut lg, &mut lb, &mut la, &mut p0);
            fast_opt_q7_int_rgba(&pixels[high_c], &mut hr, &mut hg, &mut hb, &mut ha, &mut p1);
        } else {
            p0 = (pixels[low_c][3] > 128) as i32;
            p1 = (pixels[high_c][3] > 128) as i32;

            lr = to_7_pbit(pixels[low_c][0] as i32, p0);
            lg = to_7_pbit(pixels[low_c][1] as i32, p0);
            lb = to_7_pbit(pixels[low_c][2] as i32, p0);
            la = to_7_pbit(pixels[low_c][3] as i32, p0);
            hr = to_7_pbit(pixels[high_c][0] as i32, p1);
            hg = to_7_pbit(pixels[high_c][1] as i32, p1);
            hb = to_7_pbit(pixels[high_c][2] as i32, p1);
            ha = to_7_pbit(pixels[high_c][3] as i32, p1);
        }

        let mut cur_weights = [0u8; 16];
        let mode6_actual_sse =
            eval_weights_mode6_rgba_sse(pixels, &mut cur_weights, lr, lg, lb, la, p0, hr, hg, hb, ha, p1);

        encode_mode6_rgba_block(
            block,
            lr as u32,
            lg as u32,
            lb as u32,
            la as u32,
            p0 as u32,
            hr as u32,
            hg as u32,
            hb as u32,
            ha as u32,
            p1 as u32,
            &cur_weights,
        );

        // C++ `#ifdef _DEBUG` final sanity check.
        debug_assert_eq!(calc_sse(block, pixels), mode6_actual_sse);

        return mode6_actual_sse;
    }

    let mut cov4 = [0.0f32; 10];
    for i in 0..10 {
        cov4[i] = icov4[i] as f32;
    }

    let (mut x1, mut y1, mut z1, mut w1) = (0.0f32, 0.0f32, 0.0f32, 0.0f32);
    let mut split = [0.0f32; 4];
    let (mut mode6_slam_to_line_sse_est, mut mode6_ortho_ratio) = (0.0f32, 0.0f32);
    let has_pca = compute_pca_4d(
        &cov4,
        &mut x1,
        &mut y1,
        &mut z1,
        &mut w1,
        Some(&mut mode6_slam_to_line_sse_est),
        Some(&mut mode6_ortho_ratio),
        Some(&mut split),
    );
    let (split_x1, split_y1, split_z1, split_w1) = (split[0], split[1], split[2], split[3]);

    // (min_* / max_* are computed but not read past this point in this function, as in the C++.)
    let _ = (min_r, min_g, min_b, min_a, max_r, max_g, max_b, max_a);

    // Fall back to mode 6
    let (mut saxis_r, mut saxis_g, mut saxis_b, mut saxis_a) = (256i32, 256i32, 256i32, 256i32);
    if has_pca {
        saxis_r = (x1 * 2048.0f32) as i32;
        saxis_g = (y1 * 2048.0f32) as i32;
        saxis_b = (z1 * 2048.0f32) as i32;
        saxis_a = (w1 * 2048.0f32) as i32;
    }

    saxis_r = ((saxis_r as u32) << 4) as i32;
    saxis_g = ((saxis_g as u32) << 4) as i32;
    saxis_b = ((saxis_b as u32) << 4) as i32;
    saxis_a = ((saxis_a as u32) << 4) as i32;

    let mut low_dot = i32::MAX;
    let mut high_dot = i32::MIN;

    let mut i = 0usize;
    while i < 16 {
        debug_assert_eq!(dot4(&pixels[i], saxis_r, saxis_g, saxis_b, saxis_a, 0) & 0xF, 0); // sanity
        debug_assert_eq!(dot4(&pixels[i + 1], saxis_r, saxis_g, saxis_b, saxis_a, 0) & 0xF, 0);
        debug_assert_eq!(dot4(&pixels[i + 2], saxis_r, saxis_g, saxis_b, saxis_a, 0) & 0xF, 0);
        debug_assert_eq!(dot4(&pixels[i + 3], saxis_r, saxis_g, saxis_b, saxis_a, 0) & 0xF, 0);

        let dot0 = dot4(&pixels[i], saxis_r, saxis_g, saxis_b, saxis_a, i as u32);
        let dot1 = dot4(&pixels[i + 1], saxis_r, saxis_g, saxis_b, saxis_a, i as u32 + 1);
        let dot2 = dot4(&pixels[i + 2], saxis_r, saxis_g, saxis_b, saxis_a, i as u32 + 2);
        let dot3_ = dot4(&pixels[i + 3], saxis_r, saxis_g, saxis_b, saxis_a, i as u32 + 3);

        let min_d01 = minimum(dot0, dot1);
        let max_d01 = maximum(dot0, dot1);

        let min_d23 = minimum(dot2, dot3_);
        let max_d23 = maximum(dot2, dot3_);

        let min_d = minimum(min_d01, min_d23);
        let max_d = maximum(max_d01, max_d23);

        low_dot = minimum(low_dot, min_d);
        high_dot = maximum(high_dot, max_d);

        i += 4;
    }

    let low_c = (low_dot & 15) as usize;
    let high_c = (high_dot & 15) as usize;

    let (mut p0, mut p1, mut lr, mut lg, mut lb, mut la, mut hr, mut hg, mut hb, mut ha) =
        (0i32, 0, 0, 0, 0, 0, 0, 0, 0, 0);

    if (flags & C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0 {
        fast_opt_q7_int_rgba(&pixels[low_c], &mut lr, &mut lg, &mut lb, &mut la, &mut p0);
        fast_opt_q7_int_rgba(&pixels[high_c], &mut hr, &mut hg, &mut hb, &mut ha, &mut p1);
    } else {
        p0 = (pixels[low_c][3] > 128) as i32;
        p1 = (pixels[high_c][3] > 128) as i32;

        lr = to_7_pbit(pixels[low_c][0] as i32, p0);
        lg = to_7_pbit(pixels[low_c][1] as i32, p0);
        lb = to_7_pbit(pixels[low_c][2] as i32, p0);
        la = to_7_pbit(pixels[low_c][3] as i32, p0);
        hr = to_7_pbit(pixels[high_c][0] as i32, p1);
        hg = to_7_pbit(pixels[high_c][1] as i32, p1);
        hb = to_7_pbit(pixels[high_c][2] as i32, p1);
        ha = to_7_pbit(pixels[high_c][3] as i32, p1);
    }

    let mut cur_weights = [0u8; 16];
    let mut mode6_actual_sse =
        eval_weights_mode6_rgba_sse(pixels, &mut cur_weights, lr, lg, lb, la, p0, hr, hg, hb, ha, p1);

    if mode6_actual_sse != 0 {
        let mut xl: Vec4F = [0.0; 4];
        let mut xh: Vec4F = [0.0; 4];
        let res = compute_least_squares_endpoints_4d(
            16,
            &cur_weights,
            16,
            g_bc7_4bit_ls_tab(),
            &mut xl,
            &mut xh,
            pixels,
            total_r as f32,
            total_g as f32,
            total_b as f32,
            total_a as f32,
        );

        if res {
            let (
                mut trial_p0,
                mut trial_p1,
                mut trial_lr,
                mut trial_lg,
                mut trial_lb,
                mut trial_la,
                mut trial_hr,
                mut trial_hg,
                mut trial_hb,
                mut trial_ha,
            ) = (0i32, 0, 0, 0, 0, 0, 0, 0, 0, 0);

            if (flags & C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0 {
                fast_opt_q7_flt_rgba(
                    xl[0],
                    xl[1],
                    xl[2],
                    xl[3],
                    &mut trial_lr,
                    &mut trial_lg,
                    &mut trial_lb,
                    &mut trial_la,
                    &mut trial_p0,
                );
                fast_opt_q7_flt_rgba(
                    xh[0],
                    xh[1],
                    xh[2],
                    xh[3],
                    &mut trial_hr,
                    &mut trial_hg,
                    &mut trial_hb,
                    &mut trial_ha,
                    &mut trial_p1,
                );
            } else {
                trial_p0 = (xl[3] >= 129.0f32) as i32;
                trial_lr = to_7_f(xl[0], trial_p0);
                trial_lg = to_7_f(xl[1], trial_p0);
                trial_lb = to_7_f(xl[2], trial_p0);
                trial_la = to_7_f(xl[3], trial_p0);

                trial_p1 = (xh[3] >= 129.0f32) as i32;
                trial_hr = to_7_f(xh[0], trial_p1);
                trial_hg = to_7_f(xh[1], trial_p1);
                trial_hb = to_7_f(xh[2], trial_p1);
                trial_ha = to_7_f(xh[3], trial_p1);
            }

            let mut trial_weights = [0u8; 16];
            let mode6_ls_actual_sse = eval_weights_mode6_rgba_sse(
                pixels,
                &mut trial_weights,
                trial_lr,
                trial_lg,
                trial_lb,
                trial_la,
                trial_p0,
                trial_hr,
                trial_hg,
                trial_hb,
                trial_ha,
                trial_p1,
            );

            if mode6_ls_actual_sse < mode6_actual_sse {
                mode6_actual_sse = mode6_ls_actual_sse;
                cur_weights = trial_weights;
                p0 = trial_p0;
                p1 = trial_p1;
                lr = trial_lr;
                lg = trial_lg;
                lb = trial_lb;
                la = trial_la;
                hr = trial_hr;
                hg = trial_hg;
                hb = trial_hb;
                ha = trial_ha;
            }
        }
    }

    let mut mode7_actual_sse = u32::MAX;
    let mut mode7_candidate_block: Bc7Block = [0; 16];

    let mut mode45_actual_sse = u32::MAX;
    let mut mode45_candidate_block: Bc7Block = [0; 16];

    if mode6_actual_sse != 0 {
        if non_analytical_flag {
            // No gates: very expensive.
            if (flags & C_PACK_BC7_FLAG_USE_2_SUBSETS_RGBA) != 0 {
                pack_mode7_rgba(
                    &mut mode7_candidate_block,
                    pixels,
                    split_x1,
                    split_y1,
                    split_z1,
                    split_w1,
                    mean_r,
                    mean_g,
                    mean_b,
                    mean_a,
                    1e+9f32,
                    flags,
                    None,
                    Some(&mut mode7_actual_sse),
                );
            }

            if (flags & C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGBA) != 0 {
                // todo: determine best def channel here
                pack_mode4_or_5(
                    &mut mode45_candidate_block,
                    pixels,
                    if desired_dp_chan >= 0 { desired_dp_chan as u32 } else { 3 },
                    1e+9f32,
                    flags,
                    None,
                    Some(&mut mode45_actual_sse),
                );
            }
        } else {
            if ((flags & C_PACK_BC7_FLAG_USE_2_SUBSETS_RGBA) != 0)
                && (block_max_var4 >= MIN_BLOCK_MAX_VAR_23SUBSETS_RGBA)
            {
                let high_ortho_energy_flag = ((mode6_ortho_ratio > ORTHO_RATIO_23SUBSET_RATIO_THRESH_RGBA)
                    && (mode6_slam_to_line_sse_est >= HIGH_ORTHO_ENERGY_THRESH_RGBA))
                    || (mode6_slam_to_line_sse_est >= ABS_ORTHO_ENERGY_BYPASS_THRESH_RGBA);

                if high_ortho_energy_flag {
                    pack_mode7_rgba(
                        &mut mode7_candidate_block,
                        pixels,
                        split_x1,
                        split_y1,
                        split_z1,
                        split_w1,
                        mean_r,
                        mean_g,
                        mean_b,
                        mean_a,
                        1e+9f32,
                        flags,
                        None,
                        Some(&mut mode7_actual_sse),
                    );
                }
            }

            if desired_dp_chan >= 0 {
                pack_mode4_or_5(
                    &mut mode45_candidate_block,
                    pixels,
                    desired_dp_chan as u32,
                    1e+9f32,
                    flags,
                    None,
                    Some(&mut mode45_actual_sse),
                );
            }
        }
    }

    let best_actual_sse = minimum3(mode6_actual_sse, mode45_actual_sse, mode7_actual_sse);

    if (mode45_actual_sse != u32::MAX) && (best_actual_sse == mode45_actual_sse) {
        *block = mode45_candidate_block;
    } else if (mode7_actual_sse != u32::MAX) && (best_actual_sse == mode7_actual_sse) {
        *block = mode7_candidate_block;
    } else {
        debug_assert_eq!(mode6_actual_sse, best_actual_sse);

        encode_mode6_rgba_block(
            block,
            lr as u32,
            lg as u32,
            lb as u32,
            la as u32,
            p0 as u32,
            hr as u32,
            hg as u32,
            hb as u32,
            ha as u32,
            p1 as u32,
            &cur_weights,
        );
    }

    // C++ `#ifdef _DEBUG` final sanity check.
    debug_assert_eq!(calc_sse(block, pixels), best_actual_sse);

    best_actual_sse
}

/// C++ `bc7f::fast_pack_bc7_auto_rgba` (`basisu_transcoder.cpp`): routes to the RGB or the RGBA encoder by whether any alpha is
/// below 255, and to the partially analytical form by the flags. Returns the actual SSE from the partially analytical
/// encoders, else 0.
pub fn fast_pack_bc7_auto_rgba(block: &mut Bc7Block, pixels: &[ColorRgba; 16], flags: u32) -> u32 {
    let mut i = 0usize;
    while i < 16 {
        if (pixels[i][3] < 255) || (pixels[i + 1][3] < 255) || (pixels[i + 2][3] < 255) || (pixels[i + 3][3] < 255) {
            if (flags & C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA) != 0 {
                return fast_pack_bc7_rgba_partial_analytical(block, pixels, flags);
            }
            fast_pack_bc7_rgba_analytical(block, pixels, flags);
            return 0;
        }
        i += 4;
    }

    if (flags & C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB) != 0 {
        return fast_pack_bc7_rgb_partial_analytical(block, pixels, flags);
    }
    fast_pack_bc7_rgb_analytical(block, pixels, flags);
    0
}

/// C++ `bc7f::fast_pack_bc7_auto_rgb` (`basisu_transcoder.cpp`): for opaque blocks (no alpha detection; dispatches to the RGB
/// encoders by `cPackBC7FlagPartiallyAnalyticalRGB`). The C++'s Debug-only opaque check is `#if 0`'d (a lying file
/// may pass alpha here; harmless), so not ported.
pub fn fast_pack_bc7_auto_rgb(block: &mut Bc7Block, pixels: &[ColorRgba; 16], flags: u32) -> u32 {
    if (flags & C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB) != 0 {
        return fast_pack_bc7_rgb_partial_analytical(block, pixels, flags);
    }
    fast_pack_bc7_rgb_analytical(block, pixels, flags);
    0
}

#[cfg(test)]
mod tests {
    use super::super::{
        C_PACK_BC7_FLAG_DEFAULT, C_PACK_BC7_FLAG_DEFAULT_FAST, C_PACK_BC7_FLAG_DEFAULT_FASTER,
        C_PACK_BC7_FLAG_DEFAULT_FASTEST, C_PACK_BC7_FLAG_DEFAULT_NON_ANALYTICAL,
        C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL, C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA,
    };
    use super::*;
    use crate::bc7u::unpack_bc7;

    /// A small LCG (test data only).
    struct Lcg(u64);
    impl Lcg {
        fn next(&mut self) -> u32 {
            self.0 = self.0.wrapping_mul(6_364_136_223_846_793_005).wrapping_add(1_442_695_040_888_963_407);
            (self.0 >> 33) as u32
        }
    }

    fn test_blocks() -> Vec<[ColorRgba; 16]> {
        let mut v = Vec::new();
        let mut rng = Lcg(12345);
        for kind in 0..12u32 {
            for _ in 0..60 {
                let mut b = [[0u8; 4]; 16];
                let c0: ColorRgba = [rng.next() as u8, rng.next() as u8, rng.next() as u8, rng.next() as u8];
                let c1: ColorRgba = [rng.next() as u8, rng.next() as u8, rng.next() as u8, rng.next() as u8];
                let c2: ColorRgba = [rng.next() as u8, rng.next() as u8, rng.next() as u8, rng.next() as u8];
                for (i, p) in b.iter_mut().enumerate() {
                    *p = match kind {
                        0 => c0,                         // solid
                        1 => [c0[0], c0[1], c0[2], 255], // solid opaque
                        2 => {
                            let d = (rng.next() % 3) as u8;
                            [c0[0].saturating_add(d), c0[1], c0[2].saturating_sub(d), 255]
                        } // near-solid
                        3 => {
                            if i % 2 == 0 {
                                c0
                            } else {
                                c1
                            }
                        } // 2 colors
                        4 => [c0[0], c0[1], c0[2], 255].map(|x| x ^ (i as u8 * 16)), // gradient-ish
                        5 => [(i * 17) as u8, (255 - i * 17) as u8, (i * 5) as u8, 255], // gradient
                        6 => [rng.next() as u8, rng.next() as u8, rng.next() as u8, 255], // noise opaque
                        7 => [rng.next() as u8, rng.next() as u8, rng.next() as u8, rng.next() as u8], // noise
                        8 => [if i & 1 == 0 { 0 } else { 255 }; 4], // extremes
                        9 => [c0[0], c0[1], c0[2], (i * 16) as u8], // alpha gradient
                        10 => match i % 3 {
                            0 => c0,
                            1 => c1,
                            _ => c2,
                        }, // 3 colors
                        _ => [if (i >> 2) < 2 { c0[0] } else { c1[0] }, c0[1], (i * 16) as u8, 255],
                    };
                }
                v.push(b);
            }
        }
        v
    }

    /// Every preset (and with exact opaque alpha) through both dispatchers: valid BC7 out (decodes), the partially
    /// analytical encoders' returned SSE equals the real SSE (also checked by the C++-style debug asserts), opaque in /
    /// opaque out with `C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA`, no panics.
    #[test]
    fn presets_produce_valid_blocks() {
        let presets = [
            C_PACK_BC7_FLAG_DEFAULT_FASTEST,
            C_PACK_BC7_FLAG_DEFAULT_FASTER,
            C_PACK_BC7_FLAG_DEFAULT_FAST,
            C_PACK_BC7_FLAG_DEFAULT,
            C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL,
            C_PACK_BC7_FLAG_DEFAULT_NON_ANALYTICAL,
        ];
        for px in test_blocks() {
            let opaque = px.iter().all(|p| p[3] == 255);
            for &preset in &presets {
                for flags in [preset, preset | C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA] {
                    let mut blk = [0u8; 16];
                    let sse = fast_pack_bc7_auto_rgba(&mut blk, &px, flags);
                    let mut out = [[0u8; 4]; 16];
                    assert!(unpack_bc7(&blk, &mut out), "{blk:?}");
                    if (flags & (C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB | C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA))
                        != 0
                        && !px.iter().all(|p| *p == px[0])
                    {
                        assert_eq!(sse, calc_sse(&blk, &px));
                    }
                    if opaque && (flags & C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA) != 0 {
                        assert!(out.iter().all(|p| p[3] == 255), "{flags:#x} {px:?}");
                    }
                    if opaque {
                        let mut blk2 = [0u8; 16];
                        fast_pack_bc7_auto_rgb(&mut blk2, &px, flags);
                        assert_eq!(blk, blk2, "auto_rgb == auto_rgba on opaque blocks");
                    }
                }
            }
        }
    }
}
