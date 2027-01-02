// bc7f/mode13_02.rs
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

//! The BC7 2-subset (modes 1 / 3) and 3-subset (modes 0 / 2) RGB packers of C++ namespace `bc7f` (`basisu_transcoder.cpp`):
//! [`pack_mode1_or_3_rgb`], [`dist3`], [`determine_3subsets`], [`pop16`], [`pick_3subset_pat_index`] and
//! [`pack_mode0_or_2_rgb`].
//!
//! `BASISU_BC7F_PERF_STATS` counters (`g_total_mode13_*`, `g_total_mode02_*`) are compiled out in the default C++ build
//! and are omitted here. The `#if 0` `s_perms3` / `pick_3subset_pat_index_slow` (`basisu_transcoder.cpp`) is not ported.
//!
//! Integer ranges (no debug overflow is reachable): pixels are 0-255, so covariance sums are <= 16 * 255^2; the
//! principal axis components are scaled so the largest magnitude is 2048 (`|saxis| <= 2048`, `|saxis << 4| <= 32768`),
//! so every `dot` is within +-(3 * 255 * 32768 + 15). Every BC7 2- and 3-subset partition pattern gives each subset at
//! least one pixel (checked by a unit test), so the per-subset mean divisions never divide by zero.

// The C++ is all `uint32_t` / `int` / `(float)` / `(int)` casts on values proven in range (see above); the loops
// mirror the C++ index loops; the packers take the C++'s long parameter lists; sibling-module glob imports
// keep the straight C++ translation readable.
// `needless_option_as_deref`: the reborrow keeps `actual_sse` usable by the Debug-only (`_DEBUG`) SSE check after it (release-only lint).
#![allow(
    clippy::needless_option_as_deref,
    clippy::cast_possible_truncation,
    clippy::cast_lossless,
    clippy::cast_possible_wrap,
    clippy::cast_sign_loss,
    clippy::cast_precision_loss,
    clippy::needless_range_loop,
    clippy::too_many_arguments,
    clippy::too_many_lines,
    clippy::many_single_char_names,
    clippy::similar_names,
    clippy::wildcard_imports
)]

use super::common::*;
use super::pack::*;
use super::{C_PACK_BC7_FLAG_ASTC_COMPATIBLE, C_PACK_BC7_FLAG_PBIT_OPT};
use crate::tables::{
    Bc7Block, ColorRgba, G_ASTC_BC7_COMMON_PARTITIONS2_BC7, G_ASTC_BC7_COMMON_PARTITIONS3_BC7, G_BC7_PARTITION3,
};

/// C++ `basisu::maximum<float>(a, b)` (`basisu_containers.h`): `(a > b) ? a : b`.
#[inline]
fn maximum_f(a: f32, b: f32) -> f32 {
    if a > b { a } else { b }
}

/// C++ `bc7f::pack_mode1_or_3_rgb` (`basisu_transcoder.cpp`): pack an RGB block as BC7 mode 1 (large span) or mode 3 (small
/// span), whichever the analytical SSE estimate prefers. `block_x*` is the block's principal axis and `block_mean_*`
/// its mean (they choose the 2-subset pattern). Returns `false` (block untouched) when the estimate is
/// `>= sse_est_to_beat`. `final_sse_est` receives the chosen mode's estimate, `actual_sse` the packed block's SSE.
pub fn pack_mode1_or_3_rgb(
    block: &mut Bc7Block,
    pixels: &[ColorRgba; 16],
    block_xr: f32,
    block_xg: f32,
    block_xb: f32,
    block_mean_r: i32,
    block_mean_g: i32,
    block_mean_b: i32,
    sse_est_to_beat: f32,
    flags: u32,
    final_sse_est: Option<&mut f32>,
    mut actual_sse: Option<&mut u32>,
) -> bool {
    // (BASISU_BC7F_PERF_STATS: g_total_mode13_evals++ omitted.)

    let mut desired_pat_bits = 0u32;

    for i in 0..16 {
        // PORTING NOTE: wrapping_sub: the C++ `int` subtraction (UB on overflow) only overflows for caller means far
        // outside 0-255; identical for every in-range mean.
        let r = i32::from(pixels[i][0]).wrapping_sub(block_mean_r) as f32;
        let g = i32::from(pixels[i][1]).wrapping_sub(block_mean_g) as f32;
        let b = i32::from(pixels[i][2]).wrapping_sub(block_mean_b) as f32;

        let subset = u32::from((r * block_xr + g * block_xg + b * block_xb) > 0.0f32);

        desired_pat_bits |= subset << i;
    }

    let mut best_diff = u32::MAX;

    if (flags & C_PACK_BC7_FLAG_ASTC_COMPATIBLE) != 0 {
        // We're actually encoding to ASTC 4x4, so we can only check the 2-subset patterns in common between BC7 and
        // ASTC (the UASTC LDR 4x4 patterns).
        for c in 0..G_ASTC_BC7_COMMON_PARTITIONS2_BC7.len() {
            let p = u32::from(G_ASTC_BC7_COMMON_PARTITIONS2_BC7[c]);

            let bc6h_pat_bits = u32::from(g_bc7_part2_bitmasks()[p as usize]);

            let diff = popcount32(bc6h_pat_bits ^ desired_pat_bits);
            let diff_inv = 16 - diff;

            let min_diff = ((diff.min(diff_inv) as u32) << 8) | p;
            if min_diff < best_diff {
                best_diff = min_diff;
            }
        } // p
    } else {
        for p in 0..MAX_PATTERNS2_TO_CHECK {
            // p < 64 (MAX_PATTERNS2_TO_CHECK = 64)
            let bc6h_pat_bits = u32::from(g_bc7_part2_bitmasks()[p as usize]);

            let diff = popcount32(bc6h_pat_bits ^ desired_pat_bits);
            let diff_inv = 16 - diff;

            let min_diff = ((diff.min(diff_inv) as u32) << 8) | p;
            if min_diff < best_diff {
                best_diff = min_diff;
            }
        } // p
    }

    let best_pat_index = best_diff & 0xFF;
    // best_pat_index < 64: it is one of the pattern indices above.
    let best_pat_bits = u32::from(g_bc7_part2_bitmasks()[best_pat_index as usize]);

    let mut total_r = [0i32; 2];
    let mut total_g = [0i32; 2];
    let mut total_b = [0i32; 2];
    let mut total_c = [0i32; 2];
    for i in 0..16 {
        let r = i32::from(pixels[i][0]);
        let g = i32::from(pixels[i][1]);
        let b = i32::from(pixels[i][2]);
        let subset = ((best_pat_bits >> i) & 1) as usize;

        total_r[subset] += r;
        total_g[subset] += g;
        total_b[subset] += b;
        total_c[subset] += 1;
    }

    let mut mean_r = [0i32; 2];
    let mut mean_g = [0i32; 2];
    let mut mean_b = [0i32; 2];
    for s in 0..2 {
        // t >= 1: every BC7 2-subset pattern has pixels in both subsets.
        let t = total_c[s] as u32;
        let h = t >> 1;

        // C++: `int + uint32_t` is unsigned arithmetic; the totals are non-negative.
        mean_r[s] = ((total_r[s] as u32 + h) / t) as i32;
        mean_g[s] = ((total_g[s] as u32 + h) / t) as i32;
        mean_b[s] = ((total_b[s] as u32 + h) / t) as i32;
    }

    let mut icov = [[0i32; 6]; 2];

    for i in 0..16 {
        let subset = ((best_pat_bits >> i) & 1) as usize;

        let r = i32::from(pixels[i][0]) - mean_r[subset];
        let g = i32::from(pixels[i][1]) - mean_g[subset];
        let b = i32::from(pixels[i][2]) - mean_b[subset];
        icov[subset][0] += r * r;
        icov[subset][1] += r * g;
        icov[subset][2] += r * b;
        icov[subset][3] += g * g;
        icov[subset][4] += g * b;
        icov[subset][5] += b * b;
    }

    let mut ar = [0i32; 2];
    let mut ag = [0i32; 2];
    let mut ab = [0i32; 2];

    // Slam to line SSE estimate is the same for both mode 1 and 3.
    let mut slam_to_line_sse_est = 0.0f32;

    for s in 0..2 {
        let mut cov = [0.0f32; 6];
        for i in 0..6 {
            cov[i] = icov[s][i] as f32;
        }

        let (mut alt_xr, mut alt_xg, mut alt_xb, mut sub_slam) = (0.0f32, 0.0f32, 0.0f32, 0.0f32);
        let mut saxis_r = 306i32;
        let mut saxis_g = 601i32;
        let mut saxis_b = 117i32;

        if compute_pca_3d(&cov, &mut alt_xr, &mut alt_xg, &mut alt_xb, Some(&mut sub_slam), None, None) {
            saxis_r = (alt_xr * 2048.0f32) as i32;
            saxis_g = (alt_xg * 2048.0f32) as i32;
            saxis_b = (alt_xb * 2048.0f32) as i32;
        }
        slam_to_line_sse_est += sub_slam;

        ar[s] = ((saxis_r as u32) << 4u32) as i32;
        ag[s] = ((saxis_g as u32) << 4u32) as i32;
        ab[s] = ((saxis_b as u32) << 4u32) as i32;
    } // s

    let mut low_dot = [i32::MAX, i32::MAX];
    let mut high_dot = [i32::MIN, i32::MIN];

    for i in 0..16 {
        let subset = ((best_pat_bits >> i) & 1) as usize;
        let saxis_r = ar[subset];
        let saxis_g = ag[subset];
        let saxis_b = ab[subset];

        let dot =
            (i32::from(pixels[i][0]) * saxis_r + i32::from(pixels[i][1]) * saxis_g + i32::from(pixels[i][2]) * saxis_b)
                + i as i32;

        low_dot[subset] = low_dot[subset].min(dot);
        high_dot[subset] = high_dot[subset].max(dot);
    }

    // The low 4 bits of each dot are its pixel index (the axis components are multiples of 16): 0-15.
    let low_c = [low_dot[0] & 15, low_dot[1] & 15];
    let high_c = [high_dot[0] & 15, high_dot[1] & 15];

    let mut subset_has_interior = [0u32; 2];
    for i in 0..16 {
        let subset = ((best_pat_bits >> i) & 1) as usize;
        let p = &pixels[i];
        let lo = &pixels[low_c[subset] as usize];
        let hi = &pixels[high_c[subset] as usize];
        let ne_lo = u32::from((p[0] != lo[0]) || (p[1] != lo[1]) || (p[2] != lo[2]));
        let ne_hi = u32::from((p[0] != hi[0]) || (p[1] != hi[1]) || (p[2] != hi[2]));
        subset_has_interior[subset] |= ne_lo & ne_hi;
    }

    let mut spans = [0i32; 4];
    spans[3] = 0;
    let zero_spans = [0i32; 4];

    // Endpoint/weight quant error estimates for modes 1 and 3
    let mut quant_err_sse_est = [0.0f32; 2];

    for subset in 0..2 {
        let low_pixel = low_c[subset] as usize;
        let high_pixel = high_c[subset] as usize;

        if subset_has_interior[subset] != 0 {
            for c in 0..3 {
                spans[c] = i32::from(pixels[high_pixel][c]) - i32::from(pixels[low_pixel][c]);
            }

            // Keep existing Mode 1/3 bailout calibration untouched against Mode 6/4/5
            quant_err_sse_est[0] += analytical_quant_est_sse(
                64,
                8,
                3,
                &spans,
                None,
                if (flags & C_PACK_BC7_FLAG_PBIT_OPT) != 0 { UNIQUE_PBIT_DISCOUNT } else { 1.0f32 },
                total_c[subset],
            );

            quant_err_sse_est[1] += analytical_quant_est_sse(
                128,
                4,
                3,
                &spans,
                None,
                if (flags & C_PACK_BC7_FLAG_PBIT_OPT) != 0 { SHARED_PBIT_DISCOUNT } else { 1.0f32 },
                total_c[subset],
            );
        } else {
            // <= 2 distinct colors in this subset: 0 actual weight quantization error for both 2-bit and 3-bit weights
            quant_err_sse_est[0] += analytical_quant_est_sse(
                64,
                2,
                3,
                &zero_spans,
                None,
                if (flags & C_PACK_BC7_FLAG_PBIT_OPT) != 0 { SHARED_PBIT_DISCOUNT } else { 1.0f32 },
                total_c[subset],
            );
            quant_err_sse_est[1] += analytical_quant_est_sse(
                128,
                2,
                3,
                &zero_spans,
                None,
                if (flags & C_PACK_BC7_FLAG_PBIT_OPT) != 0 { UNIQUE_PBIT_DISCOUNT } else { 1.0f32 },
                total_c[subset],
            );
        }
    } // subset

    let total_mode1_est_sse = slam_to_line_sse_est + quant_err_sse_est[0];
    let total_mode3_est_sse = slam_to_line_sse_est + quant_err_sse_est[1];

    if total_mode1_est_sse < total_mode3_est_sse {
        if let Some(e) = final_sse_est {
            *e = total_mode1_est_sse;
        }

        // Mode 1: Large span
        if total_mode1_est_sse >= sse_est_to_beat {
            // (BASISU_BC7F_PERF_STATS: g_total_mode13_bailouts++ omitted.)
            return false;
        }

        let mut lr = [0u32; 2];
        let mut lg = [0u32; 2];
        let mut lb = [0u32; 2];
        let mut hr = [0u32; 2];
        let mut hg = [0u32; 2];
        let mut hb = [0u32; 2];
        let mut pbits = [0u32, 0u32];

        for s in 0..2 {
            let lc = low_c[s] as usize;
            let hc = high_c[s] as usize;

            if (flags & C_PACK_BC7_FLAG_PBIT_OPT) != 0 {
                let m1_diff = g_pbit_m1_diff();
                let m1_q512 = g_pbit_m1_q512();
                let d = i32::from(m1_diff[pixels[lc][0] as usize])
                    + i32::from(m1_diff[pixels[lc][1] as usize])
                    + i32::from(m1_diff[pixels[lc][2] as usize])
                    + i32::from(m1_diff[pixels[hc][0] as usize])
                    + i32::from(m1_diff[pixels[hc][1] as usize])
                    + i32::from(m1_diff[pixels[hc][2] as usize]);
                let pb = u32::from(d < 0);
                let pbu = pb as usize;
                pbits[s] = pb;
                lr[s] = u32::from(m1_q512[pbu][(pixels[lc][0] as usize) << 1]);
                lg[s] = u32::from(m1_q512[pbu][(pixels[lc][1] as usize) << 1]);
                lb[s] = u32::from(m1_q512[pbu][(pixels[lc][2] as usize) << 1]);
                hr[s] = u32::from(m1_q512[pbu][(pixels[hc][0] as usize) << 1]);
                hg[s] = u32::from(m1_q512[pbu][(pixels[hc][1] as usize) << 1]);
                hb[s] = u32::from(m1_q512[pbu][(pixels[hc][2] as usize) << 1]);
            } else {
                let l = i32::from(pixels[lc][0]) + i32::from(pixels[lc][1]) + i32::from(pixels[lc][2]);
                let h = i32::from(pixels[hc][0]) + i32::from(pixels[hc][1]) + i32::from(pixels[hc][2]);
                let v = m1_pvote(i32::from(pixels[lc][0]))
                    + m1_pvote(i32::from(pixels[lc][1]))
                    + m1_pvote(i32::from(pixels[lc][2]))
                    + m1_pvote(i32::from(pixels[hc][0]))
                    + m1_pvote(i32::from(pixels[hc][1]))
                    + m1_pvote(i32::from(pixels[hc][2]));
                pbits[s] = if v == 0 { u32::from(l.max(h) >= 129 * 3) } else { u32::from(v > 0) };

                lr[s] = to_6_pbit(i32::from(pixels[lc][0]), pbits[s] as i32) as u32;
                lg[s] = to_6_pbit(i32::from(pixels[lc][1]), pbits[s] as i32) as u32;
                lb[s] = to_6_pbit(i32::from(pixels[lc][2]), pbits[s] as i32) as u32;

                hr[s] = to_6_pbit(i32::from(pixels[hc][0]), pbits[s] as i32) as u32;
                hg[s] = to_6_pbit(i32::from(pixels[hc][1]), pbits[s] as i32) as u32;
                hb[s] = to_6_pbit(i32::from(pixels[hc][2]), pbits[s] as i32) as u32;
            }
        } // s

        let mut cur_weights = [0u8; 16];
        eval_weights_mode1_rgb(pixels, &mut cur_weights, &lr, &lg, &lb, &hr, &hg, &hb, &pbits, best_pat_bits);

        let mut z00 = [0.0f32; 2];
        let mut z10 = [0.0f32; 2];
        let mut z11 = [0.0f32; 2];
        let mut q00_r = [0.0f32; 2];
        let mut q00_g = [0.0f32; 2];
        let mut q00_b = [0.0f32; 2];

        let ls_tab = g_bc7_3bit_ls_tab();
        for i in 0..16 {
            let subset = ((best_pat_bits >> i) & 1) as usize;
            let sel = cur_weights[i] as usize;
            debug_assert!(sel <= 7);
            // PORTING NOTE: `& 7` keeps the index in bounds (sel <= 7 always: 3-bit weights).
            let sel = sel & 7;

            z00[subset] += ls_tab[sel][0];
            z10[subset] += ls_tab[sel][1];
            z11[subset] += ls_tab[sel][2];

            let w = ls_tab[sel][3];

            q00_r[subset] += w * f32::from(pixels[i][0]);
            q00_g[subset] += w * f32::from(pixels[i][1]);
            q00_b[subset] += w * f32::from(pixels[i][2]);
        } // i

        for s in 0..2 {
            let q10_r = total_r[s] as f32 - q00_r[s];
            let q10_g = total_g[s] as f32 - q00_g[s];
            let q10_b = total_b[s] as f32 - q00_b[s];

            let z01 = z10[s];

            let mut det = z00[s] * z11[s] - z01 * z10[s];
            if det.abs() < 1e-8f32 {
                continue;
            }

            det = 1.0f32 / det;

            let iz00 = z11[s] * det;
            let iz01 = -z01 * det;
            let iz10 = -z10[s] * det;
            let iz11 = z00[s] * det;

            let shr = iz00 * q00_r[s] + iz01 * q10_r;
            let slr = iz10 * q00_r[s] + iz11 * q10_r;

            let shg = iz00 * q00_g[s] + iz01 * q10_g;
            let slg = iz10 * q00_g[s] + iz11 * q10_g;

            let shb = iz00 * q00_b[s] + iz01 * q10_b;
            let slb = iz10 * q00_b[s] + iz11 * q10_b;

            if (flags & C_PACK_BC7_FLAG_PBIT_OPT) != 0 {
                fast_opt_m1_flt(
                    slr,
                    slg,
                    slb,
                    shr,
                    shg,
                    shb,
                    z11[s],
                    z00[s],
                    z10[s],
                    &mut lr[s],
                    &mut lg[s],
                    &mut lb[s],
                    &mut hr[s],
                    &mut hg[s],
                    &mut hb[s],
                    &mut pbits[s],
                );
            } else {
                let v = m1_pvote(fast_roundf_int(slr).clamp(0, 255))
                    + m1_pvote(fast_roundf_int(slg).clamp(0, 255))
                    + m1_pvote(fast_roundf_int(slb).clamp(0, 255))
                    + m1_pvote(fast_roundf_int(shr).clamp(0, 255))
                    + m1_pvote(fast_roundf_int(shg).clamp(0, 255))
                    + m1_pvote(fast_roundf_int(shb).clamp(0, 255));
                pbits[s] = if v == 0 {
                    u32::from(maximum_f(slr + slg + slb, shr + shg + shb) >= 129.0f32 * 3.0f32)
                } else {
                    u32::from(v > 0)
                };

                lr[s] = to_6_clamp(slr, pbits[s] as i32) as u32;
                hr[s] = to_6_clamp(shr, pbits[s] as i32) as u32;

                lg[s] = to_6_clamp(slg, pbits[s] as i32) as u32;
                hg[s] = to_6_clamp(shg, pbits[s] as i32) as u32;

                lb[s] = to_6_clamp(slb, pbits[s] as i32) as u32;
                hb[s] = to_6_clamp(shb, pbits[s] as i32) as u32;
            }
        } // s

        if let Some(a) = actual_sse.as_deref_mut() {
            *a = eval_weights_mode1_rgb_sse(
                pixels,
                &mut cur_weights,
                &lr,
                &lg,
                &lb,
                &hr,
                &hg,
                &hb,
                &pbits,
                best_pat_bits,
            );
        } else {
            eval_weights_mode1_rgb(pixels, &mut cur_weights, &lr, &lg, &lb, &hr, &hg, &hb, &pbits, best_pat_bits);
        }

        encode_mode1_rgb_block(
            block,
            best_pat_index,
            &mut lr,
            &mut lg,
            &mut lb,
            &mut hr,
            &mut hg,
            &mut hb,
            pbits[0],
            pbits[1],
            &cur_weights,
        );
    } else {
        // Mode 3: Small span
        if let Some(e) = final_sse_est {
            *e = total_mode3_est_sse;
        }

        if total_mode3_est_sse >= sse_est_to_beat {
            // (BASISU_BC7F_PERF_STATS: g_total_mode13_bailouts++ omitted.)
            return false;
        }

        let mut lr = [0u32; 2];
        let mut lg = [0u32; 2];
        let mut lb = [0u32; 2];
        let mut hr = [0u32; 2];
        let mut hg = [0u32; 2];
        let mut hb = [0u32; 2];
        // PORTING NOTE: uninitialized in the C++; every entry is written below before it is read.
        let mut pbits = [0u32; 4];

        for s in 0..2 {
            let lc = low_c[s] as usize;
            let hc = high_c[s] as usize;

            if (flags & C_PACK_BC7_FLAG_PBIT_OPT) != 0 {
                let (mut qlr, mut qlg, mut qlb, mut qhr, mut qhg, mut qhb, mut p0, mut p1) = (0, 0, 0, 0, 0, 0, 0, 0);
                fast_opt_q7_int_rgb(&pixels[lc], &mut qlr, &mut qlg, &mut qlb, &mut p0);
                fast_opt_q7_int_rgb(&pixels[hc], &mut qhr, &mut qhg, &mut qhb, &mut p1);
                pbits[s * 2] = p0 as u32;
                pbits[s * 2 + 1] = p1 as u32;
                lr[s] = qlr as u32;
                lg[s] = qlg as u32;
                lb[s] = qlb as u32;
                hr[s] = qhr as u32;
                hg[s] = qhg as u32;
                hb[s] = qhb as u32;
            } else {
                // Each mode 3 p-bit is the LSB of all three 8-bit endpoint channels: a channel whose 8-bit value has
                // the p-bit's parity is exact, a mismatched one is off by 1. So pick the parity shared by most of
                // R, G, B (brightness says nothing about parity, so it's the wrong proxy).
                let l_pbit = i32::from(
                    (i32::from(pixels[lc][0] & 1) + i32::from(pixels[lc][1] & 1) + i32::from(pixels[lc][2] & 1)) >= 2,
                );
                pbits[s * 2] = l_pbit as u32;

                lr[s] = to_7_pbit(i32::from(pixels[lc][0]), l_pbit) as u32;
                lg[s] = to_7_pbit(i32::from(pixels[lc][1]), l_pbit) as u32;
                lb[s] = to_7_pbit(i32::from(pixels[lc][2]), l_pbit) as u32;

                let h_pbit = i32::from(
                    (i32::from(pixels[hc][0] & 1) + i32::from(pixels[hc][1] & 1) + i32::from(pixels[hc][2] & 1)) >= 2,
                );
                pbits[s * 2 + 1] = h_pbit as u32;

                hr[s] = to_7_pbit(i32::from(pixels[hc][0]), h_pbit) as u32;
                hg[s] = to_7_pbit(i32::from(pixels[hc][1]), h_pbit) as u32;
                hb[s] = to_7_pbit(i32::from(pixels[hc][2]), h_pbit) as u32;
            }
        } // s

        let mut cur_weights = [0u8; 16];
        eval_weights_mode3_rgb(pixels, &mut cur_weights, &lr, &lg, &lb, &hr, &hg, &hb, &pbits, best_pat_bits);

        let mut z00 = [0.0f32; 2];
        let mut z10 = [0.0f32; 2];
        let mut z11 = [0.0f32; 2];
        let mut q00_r = [0.0f32; 2];
        let mut q00_g = [0.0f32; 2];
        let mut q00_b = [0.0f32; 2];

        let ls_tab = g_bc7_2bit_ls_tab();
        for i in 0..16 {
            let subset = ((best_pat_bits >> i) & 1) as usize;
            let sel = cur_weights[i] as usize;
            debug_assert!(sel <= 3);
            // PORTING NOTE: `& 3` keeps the index in bounds (sel <= 3 always: 2-bit weights).
            let sel = sel & 3;

            z00[subset] += ls_tab[sel][0];
            z10[subset] += ls_tab[sel][1];
            z11[subset] += ls_tab[sel][2];

            let w = ls_tab[sel][3];

            q00_r[subset] += w * f32::from(pixels[i][0]);
            q00_g[subset] += w * f32::from(pixels[i][1]);
            q00_b[subset] += w * f32::from(pixels[i][2]);
        } // i

        for s in 0..2 {
            let q10_r = total_r[s] as f32 - q00_r[s];
            let q10_g = total_g[s] as f32 - q00_g[s];
            let q10_b = total_b[s] as f32 - q00_b[s];

            let z01 = z10[s];

            let mut det = z00[s] * z11[s] - z01 * z10[s];
            if det.abs() < 1e-8f32 {
                continue;
            }

            det = 1.0f32 / det;

            let iz00 = z11[s] * det;
            let iz01 = -z01 * det;
            let iz10 = -z10[s] * det;
            let iz11 = z00[s] * det;

            let shr = iz00 * q00_r[s] + iz01 * q10_r;
            let slr = iz10 * q00_r[s] + iz11 * q10_r;

            let shg = iz00 * q00_g[s] + iz01 * q10_g;
            let slg = iz10 * q00_g[s] + iz11 * q10_g;

            let shb = iz00 * q00_b[s] + iz01 * q10_b;
            let slb = iz10 * q00_b[s] + iz11 * q10_b;

            if (flags & C_PACK_BC7_FLAG_PBIT_OPT) != 0 {
                let (mut qlr, mut qlg, mut qlb, mut qhr, mut qhg, mut qhb, mut p0, mut p1) = (0, 0, 0, 0, 0, 0, 0, 0);
                fast_opt_q7_ls_rgb(
                    slr, slg, slb, shr, shg, shb, z11[s], z00[s], z10[s], &mut qlr, &mut qlg, &mut qlb, &mut qhr,
                    &mut qhg, &mut qhb, &mut p0, &mut p1,
                );
                pbits[s * 2] = p0 as u32;
                pbits[s * 2 + 1] = p1 as u32;
                lr[s] = qlr as u32;
                lg[s] = qlg as u32;
                lb[s] = qlb as u32;
                hr[s] = qhr as u32;
                hg[s] = qhg as u32;
                hb[s] = qhb as u32;
            } else {
                // Parity majority (see above) of the refined endpoint, rounded and clamped exactly as `to_7_clamp`
                // does (`i32::clamp(0, 255)` gives the same result as the C++ `basisu::clamp<int>(v, 0, 255)`).
                let l_pbit = i32::from(
                    ((fast_roundf_int(slr).clamp(0, 255) & 1)
                        + (fast_roundf_int(slg).clamp(0, 255) & 1)
                        + (fast_roundf_int(slb).clamp(0, 255) & 1))
                        >= 2,
                );
                pbits[s * 2] = l_pbit as u32;

                lr[s] = to_7_clamp(slr, l_pbit) as u32;
                lg[s] = to_7_clamp(slg, l_pbit) as u32;
                lb[s] = to_7_clamp(slb, l_pbit) as u32;

                let h_pbit = i32::from(
                    ((fast_roundf_int(shr).clamp(0, 255) & 1)
                        + (fast_roundf_int(shg).clamp(0, 255) & 1)
                        + (fast_roundf_int(shb).clamp(0, 255) & 1))
                        >= 2,
                );
                pbits[s * 2 + 1] = h_pbit as u32;

                hr[s] = to_7_clamp(shr, h_pbit) as u32;
                hg[s] = to_7_clamp(shg, h_pbit) as u32;
                hb[s] = to_7_clamp(shb, h_pbit) as u32;
            }
        } // s

        if let Some(a) = actual_sse.as_deref_mut() {
            *a = eval_weights_mode3_rgb_sse(
                pixels,
                &mut cur_weights,
                &lr,
                &lg,
                &lb,
                &hr,
                &hg,
                &hb,
                &pbits,
                best_pat_bits,
            );
        } else {
            eval_weights_mode3_rgb(pixels, &mut cur_weights, &lr, &lg, &lb, &hr, &hg, &hb, &pbits, best_pat_bits);
        }

        encode_mode3_rgb_block(
            block,
            best_pat_index,
            &mut lr,
            &mut lg,
            &mut lb,
            &mut hr,
            &mut hg,
            &mut hb,
            &mut pbits,
            &cur_weights,
        );
    }

    // C++ `#ifdef _DEBUG` check (no side effects on the output).
    #[cfg(debug_assertions)]
    if let Some(a) = actual_sse.as_deref() {
        let expected_sse = calc_sse(block, pixels);
        debug_assert_eq!(expected_sse, *a);
    }

    true
}

/// C++ `bc7f::dist3` (`basisu_transcoder.cpp`): squared RGB distance.
#[inline]
#[must_use]
pub fn dist3(lr: i32, lg: i32, lb: i32, hr: i32, hg: i32, hb: i32) -> i32 {
    // C++ `basisu::squarei(i)` is `i * i`; callers pass 0-255 values.
    (hr - lr) * (hr - lr) + (hg - lg) * (hg - lg) + (hb - lb) * (hb - lb)
}

/// C++ `bc7f::determine_3subsets` (`basisu_transcoder.cpp`): split the block's pixels into 2 halves along the principal axis,
/// then split the half with the larger SSE in two along its luma extremes. Writes 0, 1 or 2 per pixel to
/// `final_3subsets`; returns `false` (output untouched) when no 3-way split exists.
pub fn determine_3subsets(
    final_3subsets: &mut [u8; 16],
    pixels: &[ColorRgba; 16],
    block_xr: f32,
    block_xg: f32,
    block_xb: f32,
    block_mean_r: i32,
    block_mean_g: i32,
    block_mean_b: i32,
) -> bool {
    let mut subset_indices = [0u32; 16];
    let mut subset_means = [[0i32; 3]; 2];
    let mut subset_total = [0i32; 2];

    for i in 0..16 {
        // PORTING NOTE: wrapping_sub as in pack_mode1_or_3_rgb (only caller means far outside 0-255 can overflow).
        let rd = i32::from(pixels[i][0]).wrapping_sub(block_mean_r);
        let gd = i32::from(pixels[i][1]).wrapping_sub(block_mean_g);
        let bd = i32::from(pixels[i][2]).wrapping_sub(block_mean_b);

        let subset_index = u32::from((rd as f32 * block_xr + gd as f32 * block_xg + bd as f32 * block_xb) > 0.0f32);

        subset_indices[i] = subset_index;

        let si = subset_index as usize;
        subset_means[si][0] += i32::from(pixels[i][0]);
        subset_means[si][1] += i32::from(pixels[i][1]);
        subset_means[si][2] += i32::from(pixels[i][2]);

        subset_total[si] += 1;
    }

    for i in 0..2 {
        let t = subset_total[i] as u32;
        if t == 0 {
            return false;
        }

        // C++: `int + uint32_t` is unsigned arithmetic; the sums are non-negative.
        subset_means[i][0] = ((subset_means[i][0] as u32 + (t >> 1)) / t) as i32;
        subset_means[i][1] = ((subset_means[i][1] as u32 + (t >> 1)) / t) as i32;
        subset_means[i][2] = ((subset_means[i][2] as u32 + (t >> 1)) / t) as i32;
    }

    let mut subset_sses = [0i32; 2];
    for i in 0..16 {
        let subset_index = subset_indices[i] as usize;

        subset_sses[subset_index] += dist3(
            i32::from(pixels[i][0]),
            i32::from(pixels[i][1]),
            i32::from(pixels[i][2]),
            subset_means[subset_index][0],
            subset_means[subset_index][1],
            subset_means[subset_index][2],
        );
    }

    let subset_to_split = u32::from(subset_sses[1] > subset_sses[0]);
    if subset_total[subset_to_split as usize] < 2 {
        return false;
    }

    let mut lo_y = i32::MAX;
    let mut hi_y = 0i32;
    for i in 0..16 {
        if subset_indices[i] != subset_to_split {
            continue;
        }

        let y = ((i32::from(pixels[i][0]) + i32::from(pixels[i][1]) + i32::from(pixels[i][2])) << 4) + i as i32;

        lo_y = lo_y.min(y);
        hi_y = hi_y.max(y);
    }

    // 0-15 (the low 4 bits of y are the pixel index).
    let lo_y_index = (lo_y & 15) as usize;
    let hi_y_index = (hi_y & 15) as usize;
    if lo_y_index == hi_y_index {
        return false;
    }

    let lr = i32::from(pixels[lo_y_index][0]);
    let lg = i32::from(pixels[lo_y_index][1]);
    let lb = i32::from(pixels[lo_y_index][2]);
    let hr = i32::from(pixels[hi_y_index][0]);
    let hg = i32::from(pixels[hi_y_index][1]);
    let hb = i32::from(pixels[hi_y_index][2]);

    *final_3subsets = [2u8; 16];

    for i in 0..16 {
        if subset_indices[i] == subset_to_split {
            let dist0 = dist3(lr, lg, lb, i32::from(pixels[i][0]), i32::from(pixels[i][1]), i32::from(pixels[i][2]));
            let dist1 = dist3(hr, hg, hb, i32::from(pixels[i][0]), i32::from(pixels[i][1]), i32::from(pixels[i][2]));

            final_3subsets[i] = u8::from(dist1 > dist0);
        }
    }

    true
}

/// C++ `bc7f::pop16` (`basisu_transcoder.cpp`): population count of the low 16 bits.
#[inline]
#[must_use]
pub fn pop16(x: u32) -> i32 {
    (x & 0xFFFF).count_ones() as i32
}

/// C++ `bc7f::pick_3subset_pat_index` (`basisu_transcoder.cpp`): the BC7 3-subset pattern (0-63) that best matches
/// `desired_subsets` (values 0-2) under any of the 6 subset permutations. `best_pat_index_first16` receives the best
/// pattern among the first 16 (for mode 0).
///
/// PORTING NOTE: a desired subset value > 2 is C++ UB (out-of-bounds write to `M[3]`); here it is clamped to 2 (no
/// panic). Only reachable from caller errors ([`determine_3subsets`] writes 0-2).
pub fn pick_3subset_pat_index(desired_subsets: &[u8; 16], best_pat_index_first16: &mut u32, flags: u32) -> i32 {
    *best_pat_index_first16 = 0;

    let mut m = [0u16; 3];

    for i in 0..16 {
        let s = desired_subsets[i] as usize;
        debug_assert!(s < 3);
        m[s.min(2)] |= (1u32 << i) as u16;
    }

    let n0 = pop16(u32::from(m[0]));
    let n1 = pop16(u32::from(m[1]));
    let n2 = 16 - n0 - n1;

    let mut best_score = -1i32;
    let mut best_pat = 0i32;

    let part3_bitmasks = g_part3_bitmasks();

    if (flags & C_PACK_BC7_FLAG_ASTC_COMPATIBLE) != 0 {
        for t in 0..G_ASTC_BC7_COMMON_PARTITIONS3_BC7.len() as i32 {
            let p = i32::from(G_ASTC_BC7_COMMON_PARTITIONS3_BC7[t as usize]);

            // p < 64 (BC7 pattern index).
            let s0m = (part3_bitmasks[p as usize] & 0xFFFF) as u16;
            let s1m = (part3_bitmasks[p as usize] >> 16) as u16;

            // Row sums for subsets 0 and 1 via 6 popcnts; derive subset 2 by subtraction
            let c00 = pop16(u32::from(m[0] & s0m));
            let c01 = pop16(u32::from(m[0] & s1m));
            let c02 = n0 - c00 - c01;
            let c10 = pop16(u32::from(m[1] & s0m));
            let c11 = pop16(u32::from(m[1] & s1m));
            let c12 = n1 - c10 - c11;
            let c20 = pop16(u32::from(m[2] & s0m));
            let c21 = pop16(u32::from(m[2] & s1m));
            let c22 = n2 - c20 - c21;

            let s0 = c00 + c11 + c22; // (0,1,2)
            let s1 = c00 + c12 + c21; // (0,2,1)
            let s2 = c01 + c10 + c22; // (1,0,2)
            let s3 = c01 + c12 + c20; // (1,2,0)
            let s4 = c02 + c10 + c21; // (2,0,1)
            let s5 = c02 + c11 + c20; // (2,1,0)

            // Argmax over 6
            let mut s = s0;
            if s1 > s {
                s = s1;
            }
            if s2 > s {
                s = s2;
            }
            if s3 > s {
                s = s3;
            }
            if s4 > s {
                s = s4;
            }
            if s5 > s {
                s = s5;
            }

            if s > best_score {
                best_score = s;
                best_pat = p;

                if s == 16 {
                    // perfect match so early out
                    if p <= 15 {
                        *best_pat_index_first16 = best_pat as u32;
                    }
                    break;
                }
            }

            if t == 6 {
                debug_assert!(best_pat < 16);

                // for mode 0
                *best_pat_index_first16 = best_pat as u32;
            }
        } // t
    } else {
        for p in 0..MAX_PATTERNS3_TO_CHECK as i32 {
            // p < 64 (MAX_PATTERNS3_TO_CHECK = 64)
            let s0m = (part3_bitmasks[p as usize] & 0xFFFF) as u16;
            let s1m = (part3_bitmasks[p as usize] >> 16) as u16;

            // Row sums for subsets 0 and 1 via 6 popcnts; derive subset 2 by subtraction
            let c00 = pop16(u32::from(m[0] & s0m));
            let c01 = pop16(u32::from(m[0] & s1m));
            let c02 = n0 - c00 - c01;
            let c10 = pop16(u32::from(m[1] & s0m));
            let c11 = pop16(u32::from(m[1] & s1m));
            let c12 = n1 - c10 - c11;
            let c20 = pop16(u32::from(m[2] & s0m));
            let c21 = pop16(u32::from(m[2] & s1m));
            let c22 = n2 - c20 - c21;

            let s0 = c00 + c11 + c22; // (0,1,2)
            let s1 = c00 + c12 + c21; // (0,2,1)
            let s2 = c01 + c10 + c22; // (1,0,2)
            let s3 = c01 + c12 + c20; // (1,2,0)
            let s4 = c02 + c10 + c21; // (2,0,1)
            let s5 = c02 + c11 + c20; // (2,1,0)

            // Argmax over 6
            let mut s = s0;
            if s1 > s {
                s = s1;
            }
            if s2 > s {
                s = s2;
            }
            if s3 > s {
                s = s3;
            }
            if s4 > s {
                s = s4;
            }
            if s5 > s {
                s = s5;
            }

            if s > best_score {
                best_score = s;
                best_pat = p;

                if s == 16 {
                    // perfect match so early out
                    if p <= 15 {
                        *best_pat_index_first16 = best_pat as u32;
                    }
                    break;
                }
            }

            if p == 15 {
                // for mode 0
                *best_pat_index_first16 = best_pat as u32;
            }
        }
    }

    best_pat
}

/// C++ `bc7f::mode02_est_state`: intermediate estimate state produced by [`estimate_mode0_or_2_rgb`] and consumed by
/// [`finish_pack_mode0_or_2_rgb`].
#[derive(Clone, Copy, Debug, Default)]
pub struct Mode02EstState {
    /// Winning 3-subset partition pattern index (0..15 for mode 0, 0..63 for mode 2).
    pub best_pat_index: u32,
    /// Per-subset low endpoint pixel index (0..15).
    pub low_c: [i32; 3],
    /// Per-subset high endpoint pixel index (0..15).
    pub high_c: [i32; 3],
    /// Per-subset red channel sum.
    pub total_r: [i32; 3],
    /// Per-subset green channel sum.
    pub total_g: [i32; 3],
    /// Per-subset blue channel sum.
    pub total_b: [i32; 3],
    /// Winning analytical SSE estimate.
    pub sse_est: f32,
    /// `true` for mode 0, `false` for mode 2.
    pub use_mode0: bool,
}

/// C++ `bc7f::estimate_mode0_or_2_rgb`: analytical mode 0 vs mode 2 evaluation without packing. Returns `false` if no
/// 3-subset split exists (`final_sse_est` = 1e9) or the estimate is `>= sse_est_to_beat`.
#[inline]
pub fn estimate_mode0_or_2_rgb(
    out_state: &mut Mode02EstState,
    pixels: &[ColorRgba; 16],
    block_xr: f32,
    block_xg: f32,
    block_xb: f32,
    block_mean_r: i32,
    block_mean_g: i32,
    block_mean_b: i32,
    sse_est_to_beat: f32,
    flags: u32,
    mut final_sse_est: Option<&mut f32>,
) -> bool {
    // (BASISU_BC7F_PERF_STATS: g_total_mode02_evals++ omitted.)

    let mut desired_3subsets = [0u8; 16];
    if !determine_3subsets(
        &mut desired_3subsets,
        pixels,
        block_xr,
        block_xg,
        block_xb,
        block_mean_r,
        block_mean_g,
        block_mean_b,
    ) {
        // (BASISU_BC7F_PERF_STATS: g_total_mode02_bailouts++ omitted.)
        if let Some(e) = final_sse_est.as_deref_mut() {
            *e = 1e+9f32;
        }

        return false;
    }

    let mut best_pat_indices = [0u32; 2]; // mode 0 and 2
    best_pat_indices[1] = pick_3subset_pat_index(&desired_3subsets, &mut best_pat_indices[0], flags) as u32;

    debug_assert!((best_pat_indices[0] <= 15) && (best_pat_indices[1] <= 63));

    let mut total_quant_sse_mode = [0.0f32; 2];
    let mut total_slam_to_line_sse_mode = [0.0f32; 2];

    let mut mode_total_c = [[0i32; 3]; 2];
    let mut mode_low_c = [[0i32; 3]; 2];
    let mut mode_high_c = [[0i32; 3]; 2];
    let mut mode_total_r = [[0i32; 3]; 2];
    let mut mode_total_g = [[0i32; 3]; 2];
    let mut mode_total_b = [[0i32; 3]; 2];

    let mut spans = [0i32; 4];

    for mode_iter in 0..2 {
        // mode 0 vs. mode 2
        if (mode_iter != 0) && (best_pat_indices[0] == best_pat_indices[1]) {
            for s in 0..3 {
                mode_total_c[1][s] = mode_total_c[0][s];

                mode_low_c[1][s] = mode_low_c[0][s];
                mode_high_c[1][s] = mode_high_c[0][s];

                mode_total_r[1][s] = mode_total_r[0][s];
                mode_total_g[1][s] = mode_total_g[0][s];
                mode_total_b[1][s] = mode_total_b[0][s];

                total_slam_to_line_sse_mode[1] = total_slam_to_line_sse_mode[0];
            } // subset
        } else {
            // best_pat_index <= 63 (pick_3subset_pat_index returns a BC7 pattern index); `& 63` keeps the slice in
            // bounds.
            let best_pat_index = (best_pat_indices[mode_iter] & 63) as usize;
            let best_pat = &G_BC7_PARTITION3[best_pat_index * 16..best_pat_index * 16 + 16];

            let total_r = &mut mode_total_r[mode_iter];
            let total_g = &mut mode_total_g[mode_iter];
            let total_b = &mut mode_total_b[mode_iter];

            let total_c = &mut mode_total_c[mode_iter];

            for i in 0..16 {
                let r = i32::from(pixels[i][0]);
                let g = i32::from(pixels[i][1]);
                let b = i32::from(pixels[i][2]);
                // 0-2 (BC7 3-subset partition table).
                let subset = best_pat[i] as usize;

                total_r[subset] += r;
                total_g[subset] += g;
                total_b[subset] += b;
                total_c[subset] += 1;
            }

            let mut mean_r = [0i32; 3];
            let mut mean_g = [0i32; 3];
            let mut mean_b = [0i32; 3];
            for s in 0..3 {
                // t >= 1: every BC7 3-subset pattern has pixels in all 3 subsets.
                let t = total_c[s] as u32;
                let h = t >> 1;

                // C++: `int + uint32_t` is unsigned arithmetic; the totals are non-negative.
                mean_r[s] = ((total_r[s] as u32 + h) / t) as i32;
                mean_g[s] = ((total_g[s] as u32 + h) / t) as i32;
                mean_b[s] = ((total_b[s] as u32 + h) / t) as i32;
            }

            let mut icov = [[0i32; 6]; 3];

            for i in 0..16 {
                let subset = best_pat[i] as usize;

                let r = i32::from(pixels[i][0]) - mean_r[subset];
                let g = i32::from(pixels[i][1]) - mean_g[subset];
                let b = i32::from(pixels[i][2]) - mean_b[subset];
                icov[subset][0] += r * r;
                icov[subset][1] += r * g;
                icov[subset][2] += r * b;
                icov[subset][3] += g * g;
                icov[subset][4] += g * b;
                icov[subset][5] += b * b;
            }

            let mut ar = [0i32; 3];
            let mut ag = [0i32; 3];
            let mut ab = [0i32; 3];

            let mut total_slam_to_line_sse = 0.0f32;

            for s in 0..3 {
                let mut cov = [0.0f32; 6];
                for i in 0..6 {
                    cov[i] = icov[s][i] as f32;
                }

                let (mut alt_xr, mut alt_xg, mut alt_xb, mut sub_slam) = (0.0f32, 0.0f32, 0.0f32, 0.0f32);
                let mut saxis_r = 306i32;
                let mut saxis_g = 601i32;
                let mut saxis_b = 117i32;

                if compute_pca_3d(&cov, &mut alt_xr, &mut alt_xg, &mut alt_xb, Some(&mut sub_slam), None, None) {
                    saxis_r = (alt_xr * 2048.0f32) as i32;
                    saxis_g = (alt_xg * 2048.0f32) as i32;
                    saxis_b = (alt_xb * 2048.0f32) as i32;
                }
                total_slam_to_line_sse += sub_slam;

                ar[s] = ((saxis_r as u32) << 4u32) as i32;
                ag[s] = ((saxis_g as u32) << 4u32) as i32;
                ab[s] = ((saxis_b as u32) << 4u32) as i32;
            } // s

            total_slam_to_line_sse_mode[mode_iter] = total_slam_to_line_sse;

            let mut low_dot = [i32::MAX, i32::MAX, i32::MAX];
            let mut high_dot = [i32::MIN, i32::MIN, i32::MIN];

            for i in 0..16 {
                let subset = best_pat[i] as usize;
                let saxis_r = ar[subset];
                let saxis_g = ag[subset];
                let saxis_b = ab[subset];

                let dot = (i32::from(pixels[i][0]) * saxis_r
                    + i32::from(pixels[i][1]) * saxis_g
                    + i32::from(pixels[i][2]) * saxis_b)
                    + i as i32;

                low_dot[subset] = low_dot[subset].min(dot);
                high_dot[subset] = high_dot[subset].max(dot);
            }

            for subset in 0..3 {
                mode_low_c[mode_iter][subset] = low_dot[subset] & 15;
                mode_high_c[mode_iter][subset] = high_dot[subset] & 15;
            } // subset
        } // if ((mode_iter) && (best_pat_indices[0] == best_pat_indices[1]))

        let mut subset_has_interior = [0u32; 3];
        let pat_check_idx = (best_pat_indices[mode_iter] & 63) as usize;
        let pat_check = &G_BC7_PARTITION3[pat_check_idx * 16..pat_check_idx * 16 + 16];
        for i in 0..16 {
            let subset = pat_check[i] as usize;
            let p = &pixels[i];
            let lo = &pixels[mode_low_c[mode_iter][subset] as usize];
            let hi = &pixels[mode_high_c[mode_iter][subset] as usize];
            let ne_lo = u32::from((p[0] != lo[0]) || (p[1] != lo[1]) || (p[2] != lo[2]));
            let ne_hi = u32::from((p[0] != hi[0]) || (p[1] != hi[1]) || (p[2] != hi[2]));
            subset_has_interior[subset] |= ne_lo & ne_hi;
        }
        let zero_spans = [0i32; 4];

        for subset in 0..3 {
            // 0-15 (`& 15` above).
            let low_pixel = mode_low_c[mode_iter][subset] as usize;
            let high_pixel = mode_high_c[mode_iter][subset] as usize;

            let subset_sse = if subset_has_interior[subset] != 0 {
                for c in 0..3 {
                    spans[c] = i32::from(pixels[high_pixel][c]) - i32::from(pixels[low_pixel][c]);
                }

                if mode_iter == 0 {
                    // mode 0: 4-bit endpoints, unique p-bits, 3-bit weights, slight p-bit endpoint scale factor
                    analytical_quant_est_sse(
                        16,
                        8,
                        3,
                        &spans,
                        None,
                        UNIQUE_PBIT_DISCOUNT,
                        mode_total_c[mode_iter][subset],
                    )
                } else {
                    // mode 2: 5-bit endpoints, no p-bits, 2-bit weights, no endpoint scale factor
                    analytical_quant_est_sse(32, 4, 3, &spans, None, 1.0f32, mode_total_c[mode_iter][subset])
                }
            } else {
                // <= 2 distinct colors in this subset: 0 actual weight quantization error for both 2-bit and 3-bit
                // weights
                if mode_iter == 0 {
                    analytical_quant_est_sse(
                        16,
                        2,
                        3,
                        &zero_spans,
                        None,
                        UNIQUE_PBIT_DISCOUNT,
                        mode_total_c[mode_iter][subset],
                    )
                } else {
                    analytical_quant_est_sse(32, 2, 3, &zero_spans, None, 1.0f32, mode_total_c[mode_iter][subset])
                }
            };

            total_quant_sse_mode[mode_iter] += subset_sse;
        } // subset
    } // mode_iter

    let total_sse_est_mode0 = total_quant_sse_mode[0] + total_slam_to_line_sse_mode[0];
    let total_sse_est_mode2 = total_quant_sse_mode[1] + total_slam_to_line_sse_mode[1];

    let use_mode0 = total_sse_est_mode0 < total_sse_est_mode2;
    let best_sse_est = if use_mode0 { total_sse_est_mode0 } else { total_sse_est_mode2 };
    if let Some(e) = final_sse_est {
        *e = best_sse_est;
    }

    if best_sse_est >= sse_est_to_beat {
        // (BASISU_BC7F_PERF_STATS: g_total_mode02_bailouts++ omitted.)
        return false;
    }

    let m_idx = usize::from(!use_mode0);
    out_state.best_pat_index = best_pat_indices[m_idx];
    for s in 0..3 {
        out_state.low_c[s] = mode_low_c[m_idx][s];
        out_state.high_c[s] = mode_high_c[m_idx][s];
        out_state.total_r[s] = mode_total_r[m_idx][s];
        out_state.total_g[s] = mode_total_g[m_idx][s];
        out_state.total_b[s] = mode_total_b[m_idx][s];
    }
    out_state.sse_est = best_sse_est;
    out_state.use_mode0 = use_mode0;
    true
}

/// C++ `bc7f::finish_pack_mode0_or_2_rgb`: finishes packing a mode 0 or mode 2 block from `st`.
#[inline]
pub fn finish_pack_mode0_or_2_rgb(
    block: &mut Bc7Block,
    pixels: &[ColorRgba; 16],
    st: &Mode02EstState,
    mut actual_sse: Option<&mut u32>,
) {
    let best_pat_index = st.best_pat_index;
    // best_pat_index <= 63 (asserted above); `& 63` keeps the slice in bounds.
    let bpi = (best_pat_index & 63) as usize;
    let best_pat = &G_BC7_PARTITION3[bpi * 16..bpi * 16 + 16];
    let low_c = &st.low_c;
    let high_c = &st.high_c;
    let total_r = &st.total_r;
    let total_g = &st.total_g;
    let total_b = &st.total_b;

    if st.use_mode0 {
        let mut lr = [0u32; 3];
        let mut lg = [0u32; 3];
        let mut lb = [0u32; 3];
        let mut hr = [0u32; 3];
        let mut hg = [0u32; 3];
        let mut hb = [0u32; 3];
        // PORTING NOTE: uninitialized in the C++; every entry is written below before it is read.
        let mut pbits = [0u32; 6];

        let m0_diff = g_pbit_m0_diff();
        let m0_q512 = g_pbit_m0_q512();
        for s in 0..3 {
            let lc = low_c[s] as usize;
            let hc = high_c[s] as usize;
            let lp = u32::from(
                (i32::from(m0_diff[pixels[lc][0] as usize])
                    + i32::from(m0_diff[pixels[lc][1] as usize])
                    + i32::from(m0_diff[pixels[lc][2] as usize]))
                    < 0,
            );
            let hp = u32::from(
                (i32::from(m0_diff[pixels[hc][0] as usize])
                    + i32::from(m0_diff[pixels[hc][1] as usize])
                    + i32::from(m0_diff[pixels[hc][2] as usize]))
                    < 0,
            );
            pbits[s * 2] = lp;
            pbits[s * 2 + 1] = hp;
            let lpu = lp as usize;
            let hpu = hp as usize;
            lr[s] = u32::from(m0_q512[lpu][(pixels[lc][0] as usize) << 1]);
            lg[s] = u32::from(m0_q512[lpu][(pixels[lc][1] as usize) << 1]);
            lb[s] = u32::from(m0_q512[lpu][(pixels[lc][2] as usize) << 1]);
            hr[s] = u32::from(m0_q512[hpu][(pixels[hc][0] as usize) << 1]);
            hg[s] = u32::from(m0_q512[hpu][(pixels[hc][1] as usize) << 1]);
            hb[s] = u32::from(m0_q512[hpu][(pixels[hc][2] as usize) << 1]);
        } // s

        let mut cur_weights = [0u8; 16];
        eval_weights_mode0_rgb(pixels, &mut cur_weights, &lr, &lg, &lb, &hr, &hg, &hb, &pbits, best_pat_index);

        let mut z00 = [0.0f32; 3];
        let mut z10 = [0.0f32; 3];
        let mut z11 = [0.0f32; 3];
        let mut q00_r = [0.0f32; 3];
        let mut q00_g = [0.0f32; 3];
        let mut q00_b = [0.0f32; 3];

        let ls_tab = g_bc7_3bit_ls_tab();
        for i in 0..16 {
            let subset = best_pat[i] as usize;
            let sel = cur_weights[i] as usize;
            debug_assert!(sel <= 7);
            // PORTING NOTE: `& 7` keeps the index in bounds (sel <= 7 always: 3-bit weights).
            let sel = sel & 7;

            z00[subset] += ls_tab[sel][0];
            z10[subset] += ls_tab[sel][1];
            z11[subset] += ls_tab[sel][2];

            let w = ls_tab[sel][3];

            q00_r[subset] += w * f32::from(pixels[i][0]);
            q00_g[subset] += w * f32::from(pixels[i][1]);
            q00_b[subset] += w * f32::from(pixels[i][2]);
        } // i

        for s in 0..3 {
            let q10_r = total_r[s] as f32 - q00_r[s];
            let q10_g = total_g[s] as f32 - q00_g[s];
            let q10_b = total_b[s] as f32 - q00_b[s];

            let z01 = z10[s];

            let mut det = z00[s] * z11[s] - z01 * z10[s];
            if det.abs() < 1e-8f32 {
                continue;
            }

            det = 1.0f32 / det;

            let iz00 = z11[s] * det;
            let iz01 = -z01 * det;
            let iz10 = -z10[s] * det;
            let iz11 = z00[s] * det;

            let slr = iz10 * q00_r[s] + iz11 * q10_r;
            let shr = iz00 * q00_r[s] + iz01 * q10_r;
            let slg = iz10 * q00_g[s] + iz11 * q10_g;
            let shg = iz00 * q00_g[s] + iz01 * q10_g;
            let slb = iz10 * q00_b[s] + iz11 * q10_b;
            let shb = iz00 * q00_b[s] + iz01 * q10_b;
            let (mut p0, mut p1) = (pbits[s * 2], pbits[s * 2 + 1]);
            fast_opt_m0_flt(
                slr, slg, slb, shr, shg, shb, z11[s], z00[s], z10[s], &mut lr[s], &mut lg[s], &mut lb[s], &mut hr[s],
                &mut hg[s], &mut hb[s], &mut p0, &mut p1,
            );
            pbits[s * 2] = p0;
            pbits[s * 2 + 1] = p1;
        } // s

        if let Some(a) = actual_sse.as_deref_mut() {
            *a = eval_weights_mode0_rgb_sse(
                pixels,
                &mut cur_weights,
                &lr,
                &lg,
                &lb,
                &hr,
                &hg,
                &hb,
                &pbits,
                best_pat_index,
            );
        } else {
            eval_weights_mode0_rgb(pixels, &mut cur_weights, &lr, &lg, &lb, &hr, &hg, &hb, &pbits, best_pat_index);
        }

        encode_mode0_rgb_block(
            block,
            best_pat_index,
            &mut lr,
            &mut lg,
            &mut lb,
            &mut hr,
            &mut hg,
            &mut hb,
            &mut pbits,
            &cur_weights,
        );
    } else {
        let mut lr = [0u32; 3];
        let mut lg = [0u32; 3];
        let mut lb = [0u32; 3];
        let mut hr = [0u32; 3];
        let mut hg = [0u32; 3];
        let mut hb = [0u32; 3];

        for s in 0..3 {
            let lc = low_c[s] as usize;
            let hc = high_c[s] as usize;

            lr[s] = to_5(i32::from(pixels[lc][0])) as u32;
            lg[s] = to_5(i32::from(pixels[lc][1])) as u32;
            lb[s] = to_5(i32::from(pixels[lc][2])) as u32;

            hr[s] = to_5(i32::from(pixels[hc][0])) as u32;
            hg[s] = to_5(i32::from(pixels[hc][1])) as u32;
            hb[s] = to_5(i32::from(pixels[hc][2])) as u32;
        }

        let mut cur_weights = [0u8; 16];
        eval_weights_mode2_rgb(pixels, &mut cur_weights, &lr, &lg, &lb, &hr, &hg, &hb, best_pat_index);

        let mut z00 = [0.0f32; 3];
        let mut z10 = [0.0f32; 3];
        let mut z11 = [0.0f32; 3];
        let mut q00_r = [0.0f32; 3];
        let mut q00_g = [0.0f32; 3];
        let mut q00_b = [0.0f32; 3];

        let ls_tab = g_bc7_2bit_ls_tab();
        for i in 0..16 {
            let subset = best_pat[i] as usize;
            let sel = cur_weights[i] as usize;
            debug_assert!(sel <= 3);
            // PORTING NOTE: `& 3` keeps the index in bounds (sel <= 3 always: 2-bit weights).
            let sel = sel & 3;

            z00[subset] += ls_tab[sel][0];
            z10[subset] += ls_tab[sel][1];
            z11[subset] += ls_tab[sel][2];

            let w = ls_tab[sel][3];

            q00_r[subset] += w * f32::from(pixels[i][0]);
            q00_g[subset] += w * f32::from(pixels[i][1]);
            q00_b[subset] += w * f32::from(pixels[i][2]);
        } // i

        for s in 0..3 {
            let q10_r = total_r[s] as f32 - q00_r[s];
            let q10_g = total_g[s] as f32 - q00_g[s];
            let q10_b = total_b[s] as f32 - q00_b[s];

            let z01 = z10[s];

            let mut det = z00[s] * z11[s] - z01 * z10[s];
            if det.abs() < 1e-8f32 {
                continue;
            }

            det = 1.0f32 / det;

            let iz00 = z11[s] * det;
            let iz01 = -z01 * det;
            let iz10 = -z10[s] * det;
            let iz11 = z00[s] * det;

            hr[s] = to_5_clamp(iz00 * q00_r[s] + iz01 * q10_r) as u32;
            lr[s] = to_5_clamp(iz10 * q00_r[s] + iz11 * q10_r) as u32;

            hg[s] = to_5_clamp(iz00 * q00_g[s] + iz01 * q10_g) as u32;
            lg[s] = to_5_clamp(iz10 * q00_g[s] + iz11 * q10_g) as u32;

            hb[s] = to_5_clamp(iz00 * q00_b[s] + iz01 * q10_b) as u32;
            lb[s] = to_5_clamp(iz10 * q00_b[s] + iz11 * q10_b) as u32;
        } // s

        if let Some(a) = actual_sse.as_deref_mut() {
            *a = eval_weights_mode2_rgb_sse(pixels, &mut cur_weights, &lr, &lg, &lb, &hr, &hg, &hb, best_pat_index);
        } else {
            eval_weights_mode2_rgb(pixels, &mut cur_weights, &lr, &lg, &lb, &hr, &hg, &hb, best_pat_index);
        }

        encode_mode2_rgb_block(
            block,
            best_pat_index,
            &mut lr,
            &mut lg,
            &mut lb,
            &mut hr,
            &mut hg,
            &mut hb,
            &cur_weights,
        );
    }

    // C++ `#ifdef _DEBUG` check (no side effects on the output).
    #[cfg(debug_assertions)]
    if let Some(a) = actual_sse.as_deref() {
        let expected_sse = calc_sse(block, pixels);
        debug_assert_eq!(expected_sse, *a);
    }
}

/// C++ `bc7f::pack_mode02_or_13_rgb_analytical`: estimate mode 0/2, try mode 1/3 against that estimate, and finish
/// packing mode 0/2 only if mode 1/3 did not beat it (at most one block encode).
#[inline(never)]
pub fn pack_mode02_or_13_rgb_analytical(
    block: &mut Bc7Block,
    pixels: &[ColorRgba; 16],
    alt_xr: f32,
    alt_xg: f32,
    alt_xb: f32,
    mean_r: i32,
    mean_g: i32,
    mean_b: i32,
    mode6_sse_est: f32,
    flags: u32,
) -> bool {
    let mut m02 = Mode02EstState::default();
    if estimate_mode0_or_2_rgb(
        &mut m02,
        pixels,
        alt_xr,
        alt_xg,
        alt_xb,
        mean_r,
        mean_g,
        mean_b,
        mode6_sse_est,
        flags,
        None,
    ) {
        if !pack_mode1_or_3_rgb(
            block,
            pixels,
            alt_xr,
            alt_xg,
            alt_xb,
            mean_r,
            mean_g,
            mean_b,
            m02.sse_est,
            flags,
            None,
            None,
        ) {
            finish_pack_mode0_or_2_rgb(block, pixels, &m02, None);
        }
        return true;
    }
    false
}

/// C++ `bc7f::pack_mode0_or_2_rgb` (`basisu_transcoder.cpp`): pack an RGB block as BC7 mode 0 (high span) or mode 2 (low
/// span), whichever the analytical SSE estimate prefers. Returns `false` (block untouched) when no 3-subset split
/// exists (`final_sse_est` = 1e9) or the estimate is `>= sse_est_to_beat`. `final_sse_est` receives the chosen
/// mode's estimate, `actual_sse` the packed block's SSE.
pub fn pack_mode0_or_2_rgb(
    block: &mut Bc7Block,
    pixels: &[ColorRgba; 16],
    block_xr: f32,
    block_xg: f32,
    block_xb: f32,
    block_mean_r: i32,
    block_mean_g: i32,
    block_mean_b: i32,
    sse_est_to_beat: f32,
    flags: u32,
    final_sse_est: Option<&mut f32>,
    actual_sse: Option<&mut u32>,
) -> bool {
    let mut st = Mode02EstState::default();
    if !estimate_mode0_or_2_rgb(
        &mut st,
        pixels,
        block_xr,
        block_xg,
        block_xb,
        block_mean_r,
        block_mean_g,
        block_mean_b,
        sse_est_to_beat,
        flags,
        final_sse_est,
    ) {
        return false;
    }
    finish_pack_mode0_or_2_rgb(block, pixels, &st, actual_sse);
    true
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::bc7u::unpack_bc7;
    use crate::tables::G_BC7_PARTITION2;

    /// Small deterministic xorshift generator (no dependencies).
    struct Rng(u64);
    impl Rng {
        fn next(&mut self) -> u32 {
            self.0 ^= self.0 << 13;
            self.0 ^= self.0 >> 7;
            self.0 ^= self.0 << 17;
            (self.0 >> 32) as u32
        }
        fn byte(&mut self) -> u8 {
            self.next() as u8
        }
    }

    /// Block mean (rounded) and a crude principal axis (the brightest minus the darkest pixel).
    fn mean_axis(px: &[ColorRgba; 16]) -> ([i32; 3], [f32; 3]) {
        let mut t = [0i32; 3];
        for p in px {
            for c in 0..3 {
                t[c] += i32::from(p[c]);
            }
        }
        let mean = [(t[0] + 8) / 16, (t[1] + 8) / 16, (t[2] + 8) / 16];
        let luma = |p: &ColorRgba| i32::from(p[0]) + i32::from(p[1]) + i32::from(p[2]);
        let mut lo = 0;
        let mut hi = 0;
        for i in 0..16 {
            if luma(&px[i]) < luma(&px[lo]) {
                lo = i;
            }
            if luma(&px[i]) > luma(&px[hi]) {
                hi = i;
            }
        }
        let axis = [
            f32::from(px[hi][0]) - f32::from(px[lo][0]),
            f32::from(px[hi][1]) - f32::from(px[lo][1]),
            f32::from(px[hi][2]) - f32::from(px[lo][2]),
        ];
        (mean, axis)
    }

    fn mode_of(block: &Bc7Block) -> u32 {
        block[0].trailing_zeros()
    }

    /// The partition id of a mode 0-3 block.
    fn part_of(block: &Bc7Block) -> u32 {
        let v = u32::from(block[0]) | (u32::from(block[1]) << 8);
        match mode_of(block) {
            0 => (v >> 1) & 15,
            1 => (v >> 2) & 63,
            2 => (v >> 3) & 63,
            _ => (v >> 4) & 63,
        }
    }

    fn test_blocks() -> Vec<[ColorRgba; 16]> {
        let mut v = Vec::new();
        v.push([[0, 0, 0, 255]; 16]);
        v.push([[255, 255, 255, 255]; 16]);
        v.push([[17, 200, 99, 255]; 16]);
        let mut alt = [[0u8, 0, 0, 255]; 16];
        for i in 0..16 {
            if i & 1 != 0 {
                alt[i] = [255, 255, 255, 255];
            }
        }
        v.push(alt);
        let mut tri = [[0u8, 0, 0, 255]; 16];
        for i in 0..16 {
            tri[i] = match i % 3 {
                0 => [255, 0, 0, 255],
                1 => [0, 255, 0, 255],
                _ => [0, 0, 255, 255],
            };
        }
        v.push(tri);
        let mut grad = [[0u8, 0, 0, 255]; 16];
        for i in 0..16 {
            grad[i] = [(i * 17) as u8, 255 - (i * 17) as u8, (i * 5) as u8, 255];
        }
        v.push(grad);
        let mut rng = Rng(0x1234_5678_9abc_def1);
        for k in 0..400 {
            let mut px = [[0u8; 4]; 16];
            for p in &mut px {
                *p = [rng.byte(), rng.byte(), rng.byte(), 255];
                if k % 4 == 1 {
                    // 2-3 colour blocks
                    let c = rng.next() % 3;
                    *p = [(c * 120) as u8, (255 - c * 100) as u8, (c * 40) as u8, 255];
                }
                if k % 4 == 2 {
                    // extremes only
                    *p = [
                        if rng.next() & 1 != 0 { 255 } else { 0 },
                        if rng.next() & 1 != 0 { 255 } else { 0 },
                        if rng.next() & 1 != 0 { 255 } else { 0 },
                        255,
                    ];
                }
            }
            v.push(px);
        }
        v
    }

    const FLAG_SETS: [u32; 4] = [
        0,
        C_PACK_BC7_FLAG_PBIT_OPT,
        C_PACK_BC7_FLAG_ASTC_COMPATIBLE,
        C_PACK_BC7_FLAG_PBIT_OPT | C_PACK_BC7_FLAG_ASTC_COMPATIBLE,
    ];

    #[test]
    fn partitions_have_nonempty_subsets() {
        // Justifies the unchecked per-subset mean divisions.
        for p in 0..64 {
            let mut c2 = [0; 2];
            let mut c3 = [0; 3];
            for i in 0..16 {
                c2[G_BC7_PARTITION2[p * 16 + i] as usize] += 1;
                c3[G_BC7_PARTITION3[p * 16 + i] as usize] += 1;
            }
            assert!(c2.iter().all(|&c| c > 0), "pattern2 {p}");
            assert!(c3.iter().all(|&c| c > 0), "pattern3 {p}");
        }
    }

    #[test]
    fn dist3_and_pop16() {
        assert_eq!(dist3(0, 0, 0, 0, 0, 0), 0);
        assert_eq!(dist3(0, 0, 0, 255, 255, 255), 3 * 255 * 255);
        assert_eq!(dist3(10, 20, 30, 7, 24, 30), 9 + 16);
        assert_eq!(pop16(0), 0);
        assert_eq!(pop16(0xFFFF), 16);
        assert_eq!(pop16(0xFFFF_0000), 0);
        assert_eq!(pop16(0x8001_0101), 2);
    }

    #[test]
    fn pick_3subset_exact_patterns() {
        for flags in [0, C_PACK_BC7_FLAG_ASTC_COMPATIBLE] {
            let cands: Vec<usize> = if flags == 0 {
                (0..64).collect()
            } else {
                G_ASTC_BC7_COMMON_PARTITIONS3_BC7.iter().map(|&p| p as usize).collect()
            };
            for &p in &cands {
                // Permute the subset labels; the match must still be perfect.
                for perm in [[0u8, 1, 2], [2, 0, 1], [1, 2, 0]] {
                    let mut desired = [0u8; 16];
                    for i in 0..16 {
                        desired[i] = perm[G_BC7_PARTITION3[p * 16 + i] as usize];
                    }
                    let mut first16 = 99u32;
                    let best = pick_3subset_pat_index(&desired, &mut first16, flags) as usize;
                    assert!(first16 <= 15);
                    assert!(cands.contains(&best));
                    // `best` matches `desired` perfectly up to a permutation: same equivalence classes.
                    let pat = &G_BC7_PARTITION3[best * 16..best * 16 + 16];
                    for i in 0..16 {
                        for j in 0..16 {
                            assert_eq!(desired[i] == desired[j], pat[i] == pat[j], "p {p} best {best}");
                        }
                    }
                    assert!(best <= p, "first perfect match wins");
                }
            }
        }
    }

    #[test]
    fn pick_3subset_no_panic_bad_values() {
        // Caller-error inputs: Debug builds debug_assert on them (like the C++ Debug asserts), so this runs in release only.
        if cfg!(debug_assertions) {
            return;
        }
        let mut first16 = 0u32;
        let d = [7u8; 16];
        let _ = pick_3subset_pat_index(&d, &mut first16, 0);
    }

    #[test]
    fn determine_3subsets_outputs() {
        for px in test_blocks() {
            let (m, a) = mean_axis(&px);
            let mut out = [9u8; 16];
            if determine_3subsets(&mut out, &px, a[0], a[1], a[2], m[0], m[1], m[2]) {
                assert!(out.iter().all(|&s| s <= 2));
                let mut c = [0; 3];
                for &s in &out {
                    c[s as usize] += 1;
                }
                // The lo-luma pixel always lands in subset 0 (dist0 = 0); subset 1 may be empty (identical colours in the
                // split half: the C++ still returns true).
                assert!(c[0] > 0, "{out:?}");
            } else {
                assert_eq!(out, [9u8; 16]);
            }
        }
        // Solid: no split.
        let solid = [[40u8, 50, 60, 255]; 16];
        let mut out = [0u8; 16];
        assert!(!determine_3subsets(&mut out, &solid, 1.0, 1.0, 1.0, 40, 50, 60));
    }

    fn check_packed(block: &Bc7Block, px: &[ColorRgba; 16], modes: [u32; 2], sse: u32, flags: u32) {
        let mut dec = [[0u8; 4]; 16];
        assert!(unpack_bc7(block, &mut dec));
        let mode = mode_of(block);
        assert!(modes.contains(&mode), "mode {mode}");
        assert!(dec.iter().all(|p| p[3] == 255));
        assert_eq!(calc_sse(block, px), sse);
        if (flags & C_PACK_BC7_FLAG_ASTC_COMPATIBLE) != 0 {
            let part = part_of(block) as u8;
            if mode == 1 || mode == 3 {
                assert!(G_ASTC_BC7_COMMON_PARTITIONS2_BC7.contains(&part), "part2 {part}");
            } else {
                assert!(G_ASTC_BC7_COMMON_PARTITIONS3_BC7.contains(&part), "part3 {part}");
            }
        }
    }

    #[test]
    fn pack_mode1_or_3_invariants() {
        let mut rng = Rng(77);
        for px in test_blocks() {
            let (m, mut a) = mean_axis(&px);
            for &flags in &FLAG_SETS {
                for axis_kind in 0..2 {
                    if axis_kind == 1 {
                        a = [
                            rng.next() as f32 / 4e9 - 0.5,
                            rng.next() as f32 / 4e9 - 0.5,
                            rng.next() as f32 / 4e9 - 0.5,
                        ];
                    }
                    let mut block = [0u8; 16];
                    let mut est = -1.0f32;
                    let mut sse = u32::MAX;
                    let ok = pack_mode1_or_3_rgb(
                        &mut block,
                        &px,
                        a[0],
                        a[1],
                        a[2],
                        m[0],
                        m[1],
                        m[2],
                        f32::MAX,
                        flags,
                        Some(&mut est),
                        Some(&mut sse),
                    );
                    assert!(ok);
                    assert!(est >= 0.0);
                    check_packed(&block, &px, [1, 3], sse, flags);

                    // Without the optional outputs: identical block.
                    let mut block2 = [0u8; 16];
                    assert!(pack_mode1_or_3_rgb(
                        &mut block2,
                        &px,
                        a[0],
                        a[1],
                        a[2],
                        m[0],
                        m[1],
                        m[2],
                        f32::MAX,
                        flags,
                        None,
                        None
                    ));
                    assert_eq!(block, block2);

                    // Bail-out: block untouched, estimate still reported.
                    let mut block3 = [0xAAu8; 16];
                    let mut est3 = -1.0f32;
                    assert!(!pack_mode1_or_3_rgb(
                        &mut block3,
                        &px,
                        a[0],
                        a[1],
                        a[2],
                        m[0],
                        m[1],
                        m[2],
                        est,
                        flags,
                        Some(&mut est3),
                        None
                    ));
                    assert_eq!(block3, [0xAAu8; 16]);
                    assert_eq!(est3.to_bits(), est.to_bits());
                }
            }
        }
    }

    #[test]
    fn pack_mode0_or_2_invariants() {
        let mut packed = 0;
        for px in test_blocks() {
            let (m, a) = mean_axis(&px);
            for &flags in &FLAG_SETS {
                let mut block = [0x55u8; 16];
                let mut est = -1.0f32;
                let mut sse = u32::MAX;
                let ok = pack_mode0_or_2_rgb(
                    &mut block,
                    &px,
                    a[0],
                    a[1],
                    a[2],
                    m[0],
                    m[1],
                    m[2],
                    f32::MAX,
                    flags,
                    Some(&mut est),
                    Some(&mut sse),
                );
                if !ok {
                    assert_eq!(est.to_bits(), 1e9f32.to_bits());
                    assert_eq!(block, [0x55u8; 16]);
                    continue;
                }
                packed += 1;
                assert!(est >= 0.0);
                check_packed(&block, &px, [0, 2], sse, flags);

                let mut block2 = [0u8; 16];
                assert!(pack_mode0_or_2_rgb(
                    &mut block2,
                    &px,
                    a[0],
                    a[1],
                    a[2],
                    m[0],
                    m[1],
                    m[2],
                    f32::MAX,
                    flags,
                    None,
                    None
                ));
                assert_eq!(block, block2);

                let mut block3 = [0xAAu8; 16];
                let mut est3 = -1.0f32;
                assert!(!pack_mode0_or_2_rgb(
                    &mut block3,
                    &px,
                    a[0],
                    a[1],
                    a[2],
                    m[0],
                    m[1],
                    m[2],
                    est,
                    flags,
                    Some(&mut est3),
                    None
                ));
                assert_eq!(block3, [0xAAu8; 16]);
                assert_eq!(est3.to_bits(), est.to_bits());
            }
        }
        assert!(packed > 1000, "{packed}");
    }

    #[test]
    fn no_panic_extreme_args() {
        // Degenerate axes and caller-error means must not panic (the packed blocks stay valid).
        let px_sets = test_blocks();
        let axes =
            [[0.0f32, 0.0, 0.0], [f32::NAN, 1.0, 0.0], [f32::INFINITY, -f32::INFINITY, 1.0], [1e30, -1e30, 1e-30]];
        let means = [[0, 0, 0], [255, 255, 255], [i32::MAX, i32::MIN, 0], [-1000, 5000, 128]];
        for px in px_sets.iter().take(40) {
            for a in &axes {
                for m in &means {
                    for flags in [0u32, u32::MAX] {
                        let mut block = [0u8; 16];
                        let mut sse = 0u32;
                        if pack_mode1_or_3_rgb(
                            &mut block,
                            px,
                            a[0],
                            a[1],
                            a[2],
                            m[0],
                            m[1],
                            m[2],
                            f32::MAX,
                            flags,
                            None,
                            Some(&mut sse),
                        ) {
                            check_packed(&block, px, [1, 3], sse, flags);
                        }
                        if pack_mode0_or_2_rgb(
                            &mut block,
                            px,
                            a[0],
                            a[1],
                            a[2],
                            m[0],
                            m[1],
                            m[2],
                            f32::MAX,
                            flags,
                            None,
                            Some(&mut sse),
                        ) {
                            check_packed(&block, px, [0, 2], sse, flags);
                        }
                    }
                }
            }
        }
    }
}
