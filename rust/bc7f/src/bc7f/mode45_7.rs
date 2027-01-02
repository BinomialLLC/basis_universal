// bc7f/mode45_7.rs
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

//! The analytical mode 4/5 (dual plane) and mode 7 (2-subset RGBA) packers: C++ `bc7f::pack_mode4_or_5` and
//! `bc7f::pack_mode7_rgba` (`basisu_transcoder.cpp`).
//!
//! The C++ `BASISU_BC7F_PERF_STATS` counters (`g_total_mode45_evals`, `g_total_mode45_bailouts`,
//! `g_total_mode7_evals`, `g_total_mode7_bailouts`) are compiled out in the default build and omitted here.
//!
//! PORTING NOTE: the C++ writes `*pActual_sse` as it goes and reads it back once (`*pActual_sse += a_sse`); the Rust
//! keeps the running value in a local and stores it before returning true. Every C++ store happens after the last
//! bail-out, so the caller sees the same value (and an untouched out param on a bail-out, as in the C++).

// The C++ is all `int` / `uint32_t` / `(float)` casts on values bounded by construction (8-bit pixels, 16 pixels);
// the loops mirror the C++ index loops (and its three-statement channel swap); the signatures mirror the C++ lists.
#![allow(
    clippy::cast_possible_truncation,
    clippy::cast_lossless,
    clippy::cast_possible_wrap,
    clippy::cast_sign_loss,
    clippy::cast_precision_loss,
    clippy::needless_range_loop,
    clippy::too_many_arguments,
    clippy::many_single_char_names,
    clippy::too_many_lines,
    clippy::similar_names,
    clippy::manual_swap
)]

#[cfg(debug_assertions)]
use super::common::calc_sse;
use super::common::{
    MAX_PATTERNS2_TO_CHECK, UNIQUE_PBIT_DISCOUNT, Vec4F, analytical_quant_est_sse, analytical_quant_est_sse_1,
    compute_least_squares_endpoints_1d, compute_least_squares_endpoints_3d, compute_pca_3d, compute_pca_4d,
    eval_weights_mode4_2bit_a, eval_weights_mode4_2bit_a_sse, eval_weights_mode4_2bit_rgb,
    eval_weights_mode4_2bit_rgb_sse, eval_weights_mode4_3bit_a, eval_weights_mode4_3bit_a_sse,
    eval_weights_mode4_3bit_rgb, eval_weights_mode4_3bit_rgb_sse, eval_weights_mode5_2bit_a,
    eval_weights_mode5_2bit_a_sse, eval_weights_mode5_2bit_rgb, eval_weights_mode5_2bit_rgb_sse,
    eval_weights_mode7_rgba, eval_weights_mode7_rgba_sse, fast_opt_m7_flt, g_bc7_2bit_ls_tab, g_bc7_3bit_ls_tab,
    g_bc7_part2_bitmasks, g_pbit_m7_diff, g_pbit_m7_q512, m7_pdist, popcount32, to_5, to_5_clamp_pbit, to_5_pbit, to_6,
    to_7,
};
use super::pack::{encode_mode4_rgba_block, encode_mode5_rgba_block, encode_mode7_rgba_block, fast_roundf_int};
use super::{C_PACK_BC7_FLAG_ASTC_COMPATIBLE, C_PACK_BC7_FLAG_PBIT_OPT};
use crate::tables::{Bc7Block, ColorRgba, G_ASTC_BC7_COMMON_PARTITIONS2_BC7, TOTAL_ASTC_BC7_COMMON_PARTITIONS2};

/// C++ `basisu::minimum(S a, S b)` on `float` (`basisu_containers.h`): `(a < b) ? a : b`.
#[inline]
fn minimumf2(a: f32, b: f32) -> f32 {
    if a < b { a } else { b }
}

/// C++ `bc7f::mode45_est_state`: intermediate estimate state produced by [`estimate_mode4_or_5`] and consumed by
/// [`finish_pack_mode4_or_5`].
#[derive(Clone, Copy, Debug)]
pub struct Mode45EstState {
    /// Channel-swizzled copy of the block pixels when `dp_chan_index != 3`.
    pub swizzled_pixels: [ColorRgba; 16],
    /// Separate-plane channel index (0..3; 3 = alpha, no rotation).
    pub dp_chan_index: u32,
    /// Low RGB endpoint pixel index (0..15).
    pub low_c: i32,
    /// High RGB endpoint pixel index (0..15).
    pub high_c: i32,
    /// Minimum value of the separate plane.
    pub min_a: i32,
    /// Maximum value of the separate plane.
    pub max_a: i32,
    /// Sum of rotated R channel across all 16 pixels.
    pub total_r: i32,
    /// Sum of rotated G channel across all 16 pixels.
    pub total_g: i32,
    /// Sum of rotated B channel across all 16 pixels.
    pub total_b: i32,
    /// Sum of rotated A (separate plane) channel across all 16 pixels.
    pub total_a: i32,
    /// Winning analytical SSE estimate.
    pub sse_est: f32,
    /// `0` = mode 5, `1` = mode 4 rgb3/a2, `2` = mode 4 rgb2/a3.
    pub submode: u8,
}

impl Default for Mode45EstState {
    fn default() -> Self {
        Self {
            swizzled_pixels: [[0; 4]; 16],
            dp_chan_index: 0,
            low_c: 0,
            high_c: 0,
            min_a: 0,
            max_a: 0,
            total_r: 0,
            total_g: 0,
            total_b: 0,
            total_a: 0,
            sse_est: 0.0,
            submode: 0,
        }
    }
}

/// C++ `bc7f::estimate_mode4_or_5`: analytically picks mode 5 or mode 4 (RGB 3-bit / A 2-bit, or RGB 2-bit / A 3-bit)
/// without packing. Returns `false` on bail-out (`best_sse_est >= sse_est_to_beat`).
#[inline]
pub fn estimate_mode4_or_5(
    out_state: &mut Mode45EstState,
    orig_pixels: &[ColorRgba; 16],
    dp_chan_index: u32,
    sse_est_to_beat: f32,
    flags: u32,
    final_sse_est: Option<&mut f32>,
) -> bool {
    debug_assert!(dp_chan_index < 4);
    let _ = flags;

    // C++ BASISU_BC7F_PERF_STATS counter (g_total_mode45_evals) not ported.

    let pixels: &[ColorRgba; 16] = if dp_chan_index == 3 {
        orig_pixels
    } else {
        out_state.swizzled_pixels = *orig_pixels;
        let ch = (dp_chan_index & 3) as usize;
        for i in 0..16 {
            let c = out_state.swizzled_pixels[i][ch];
            out_state.swizzled_pixels[i][ch] = out_state.swizzled_pixels[i][3];
            out_state.swizzled_pixels[i][3] = c;
        }
        &out_state.swizzled_pixels
    };

    let mut total_r: i32 = 0;
    let mut total_g: i32 = 0;
    let mut total_b: i32 = 0;
    let mut total_a: i32 = 0;

    // (The C++ also tracks min/max of R, G and B, which it never reads; only alpha's are kept here.)
    let mut min_a: i32 = 255;
    let mut max_a: i32 = 0;

    for i in 0..16 {
        let r = pixels[i][0] as i32;
        let g = pixels[i][1] as i32;
        let b = pixels[i][2] as i32;
        let a = pixels[i][3] as i32;

        total_r += r;
        total_g += g;
        total_b += b;
        total_a += a;

        min_a = if min_a < a { min_a } else { a };
        max_a = if max_a > a { max_a } else { a };
    }

    let mean_r = (total_r + 8) >> 4;
    let mean_g = (total_g + 8) >> 4;
    let mean_b = (total_b + 8) >> 4;

    // covar rows are:
    // 0, 1, 2
    // 1, 3, 4
    // 2, 4, 5
    let mut icov: [i32; 6] = [0; 6];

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

    let mut cov3: [f32; 6] = [0.0; 6];
    for i in 0..6 {
        cov3[i] = icov[i] as f32;
    }

    let (mut alt_xr, mut alt_xg, mut alt_xb, mut rgb_slam_to_line_sse_est) = (0.0f32, 0.0f32, 0.0f32, 0.0f32);
    let mut saxis_r: i32 = 306;
    let mut saxis_g: i32 = 601;
    let mut saxis_b: i32 = 117;

    if compute_pca_3d(&cov3, &mut alt_xr, &mut alt_xg, &mut alt_xb, Some(&mut rgb_slam_to_line_sse_est), None, None) {
        saxis_r = (alt_xr * 2048.0f32) as i32;
        saxis_g = (alt_xg * 2048.0f32) as i32;
        saxis_b = (alt_xb * 2048.0f32) as i32;
    }

    saxis_r = ((saxis_r as u32) << 4u32) as i32;
    saxis_g = ((saxis_g as u32) << 4u32) as i32;
    saxis_b = ((saxis_b as u32) << 4u32) as i32;

    let mut low_dot = i32::MAX;
    let mut high_dot = i32::MIN;

    // |saxis_*| <= 2048 << 4, so each dot is < 3 * 255 * 32768 + 16: no i32 overflow.
    let mut i = 0usize;
    while i < 16 {
        let ii = i as i32;
        let dot0 = (pixels[i][0] as i32 * saxis_r + pixels[i][1] as i32 * saxis_g + pixels[i][2] as i32 * saxis_b) + ii;
        let dot1 =
            (pixels[i + 1][0] as i32 * saxis_r + pixels[i + 1][1] as i32 * saxis_g + pixels[i + 1][2] as i32 * saxis_b)
                + ii
                + 1;
        let dot2 =
            (pixels[i + 2][0] as i32 * saxis_r + pixels[i + 2][1] as i32 * saxis_g + pixels[i + 2][2] as i32 * saxis_b)
                + ii
                + 2;
        let dot3 =
            (pixels[i + 3][0] as i32 * saxis_r + pixels[i + 3][1] as i32 * saxis_g + pixels[i + 3][2] as i32 * saxis_b)
                + ii
                + 3;

        let min_d01 = dot0.min(dot1);
        let max_d01 = dot0.max(dot1);

        let min_d23 = dot2.min(dot3);
        let max_d23 = dot2.max(dot3);

        let min_d = min_d01.min(min_d23);
        let max_d = max_d01.max(max_d23);

        low_dot = low_dot.min(min_d);
        high_dot = high_dot.max(max_d);

        i += 4;
    }

    let low_c = (low_dot & 15) as usize;
    let high_c = (high_dot & 15) as usize;

    let rgb_spans: [i32; 4] = [
        pixels[high_c][0] as i32 - pixels[low_c][0] as i32,
        pixels[high_c][1] as i32 - pixels[low_c][1] as i32,
        pixels[high_c][2] as i32 - pixels[low_c][2] as i32,
        0,
    ];
    let a_span = max_a - min_a;

    // (The C++ has `(dp_chan_index == 3) ? 1.0f : 1.0f`.)
    let second_plane_span_weight: f32 = 1.0;

    // mode 4 rgb: 5-bit endpoints, using 3-bit weights for RGB
    let mode_4_rgb_3bit_quant_sse_est = analytical_quant_est_sse(32, 8, 3, &rgb_spans, None, 1.0, 16);
    // mode 4 a: 6-bit endpoints, using 2-bit weights for RGB
    let mode_4_a_2bit_quant_sse_est = analytical_quant_est_sse_1(64, 4, a_span, second_plane_span_weight, 1.0, 16);

    // mode 4 rgb: 5-bit endpoints, using 2-bit weights for RGB
    let mode_4_rgb_2bit_quant_sse_est = analytical_quant_est_sse(32, 4, 3, &rgb_spans, None, 1.0, 16);
    // mode 4 a: 6-bit endpoints, using 3-bit weights for RGB
    let mode_4_a_3bit_quant_sse_est = analytical_quant_est_sse_1(64, 8, a_span, second_plane_span_weight, 1.0, 16);

    let total_mode_4_rgb3_a2_sse_est =
        rgb_slam_to_line_sse_est + mode_4_rgb_3bit_quant_sse_est + mode_4_a_2bit_quant_sse_est;
    let total_mode_4_rgb2_a3_sse_est =
        rgb_slam_to_line_sse_est + mode_4_rgb_2bit_quant_sse_est + mode_4_a_3bit_quant_sse_est;

    // mode 5 rgb: 7-bit endpoints, using 2-bit weights for RGB
    let mode_5_rgb_quant_sse_est = analytical_quant_est_sse(128, 4, 3, &rgb_spans, None, 1.0, 16);
    // mode 5 a: 8-bit endpoints, using 2-bit weights for RGB
    let mode_5_a_quant_sse_est = analytical_quant_est_sse_1(256, 4, a_span, second_plane_span_weight, 1.0, 16);
    let total_mode_5_rgba_sse_est = rgb_slam_to_line_sse_est + mode_5_rgb_quant_sse_est + mode_5_a_quant_sse_est;

    let (submode, best_sse_est) =
        if total_mode_5_rgba_sse_est < minimumf2(total_mode_4_rgb3_a2_sse_est, total_mode_4_rgb2_a3_sse_est) {
            (0u8, total_mode_5_rgba_sse_est)
        } else if total_mode_4_rgb3_a2_sse_est < total_mode_4_rgb2_a3_sse_est {
            (1u8, total_mode_4_rgb3_a2_sse_est)
        } else {
            (2u8, total_mode_4_rgb2_a3_sse_est)
        };

    if let Some(p) = final_sse_est {
        *p = best_sse_est;
    }

    if best_sse_est >= sse_est_to_beat {
        // C++ BASISU_BC7F_PERF_STATS counter (g_total_mode45_bailouts) not ported.
        return false;
    }

    out_state.dp_chan_index = dp_chan_index;
    out_state.low_c = low_c as i32;
    out_state.high_c = high_c as i32;
    out_state.min_a = min_a;
    out_state.max_a = max_a;
    out_state.total_r = total_r;
    out_state.total_g = total_g;
    out_state.total_b = total_b;
    out_state.total_a = total_a;
    out_state.sse_est = best_sse_est;
    out_state.submode = submode;
    true
}

/// C++ `bc7f::finish_pack_mode4_or_5`: finishes packing a mode 4 or mode 5 block from `st`.
#[inline]
pub fn finish_pack_mode4_or_5(
    block: &mut Bc7Block,
    orig_pixels: &[ColorRgba; 16],
    st: &Mode45EstState,
    actual_sse: Option<&mut u32>,
) {
    let dp_chan_index = st.dp_chan_index;
    let pixels: &[ColorRgba; 16] = if dp_chan_index == 3 { orig_pixels } else { &st.swizzled_pixels };
    let low_c = st.low_c as usize;
    let high_c = st.high_c as usize;
    let min_a = st.min_a;
    let max_a = st.max_a;
    let (total_r, total_g, total_b, total_a) = (st.total_r, st.total_g, st.total_b, st.total_a);

    let want_actual = actual_sse.is_some();
    let mut actual: u32 = 0;

    if st.submode == 0 {
        let mut lr = to_7(pixels[low_c][0] as i32);
        let mut lg = to_7(pixels[low_c][1] as i32);
        let mut lb = to_7(pixels[low_c][2] as i32);
        let mut la = min_a;
        let mut hr = to_7(pixels[high_c][0] as i32);
        let mut hg = to_7(pixels[high_c][1] as i32);
        let mut hb = to_7(pixels[high_c][2] as i32);
        let mut ha = max_a;

        let mut cur_weights0: [u8; 16] = [0; 16]; // rgb 2-bits
        let mut rgb_sse: u32 = 0;
        if want_actual {
            rgb_sse = eval_weights_mode5_2bit_rgb_sse(pixels, &mut cur_weights0, lr, lg, lb, hr, hg, hb);
        } else {
            eval_weights_mode5_2bit_rgb(pixels, &mut cur_weights0, lr, lg, lb, hr, hg, hb);
        }

        if !want_actual || (rgb_sse != 0) {
            let mut xl: Vec4F = [0.0; 4];
            let mut xh: Vec4F = [0.0; 4];
            let res = compute_least_squares_endpoints_3d(
                16,
                &cur_weights0,
                4,
                g_bc7_2bit_ls_tab(),
                &mut xl,
                &mut xh,
                pixels,
                total_r as f32,
                total_g as f32,
                total_b as f32,
            );

            if res {
                let tlr = fast_roundf_int(xl[0] * (127.0f32 / 255.0f32));
                let tlg = fast_roundf_int(xl[1] * (127.0f32 / 255.0f32));
                let tlb = fast_roundf_int(xl[2] * (127.0f32 / 255.0f32));

                let thr = fast_roundf_int(xh[0] * (127.0f32 / 255.0f32));
                let thg = fast_roundf_int(xh[1] * (127.0f32 / 255.0f32));
                let thb = fast_roundf_int(xh[2] * (127.0f32 / 255.0f32));

                if want_actual {
                    let mut trial_weights: [u8; 16] = [0; 16];
                    let ls_sse =
                        eval_weights_mode5_2bit_rgb_sse(pixels, &mut trial_weights, tlr, tlg, tlb, thr, thg, thb);
                    if ls_sse < rgb_sse {
                        rgb_sse = ls_sse;
                        lr = tlr;
                        lg = tlg;
                        lb = tlb;
                        hr = thr;
                        hg = thg;
                        hb = thb;
                        cur_weights0 = trial_weights;
                    }
                } else {
                    lr = tlr;
                    lg = tlg;
                    lb = tlb;
                    hr = thr;
                    hg = thg;
                    hb = thb;
                    eval_weights_mode5_2bit_rgb(pixels, &mut cur_weights0, lr, lg, lb, hr, hg, hb);
                }
            }
        }

        let mut cur_weights1: [u8; 16] = [0; 16]; // alpha 2-bits
        let mut a_sse: u32 = 0;
        if want_actual {
            a_sse = eval_weights_mode5_2bit_a_sse(pixels, &mut cur_weights1, la, ha);
        } else {
            eval_weights_mode5_2bit_a(pixels, &mut cur_weights1, la, ha);
        }

        if !want_actual || (a_sse != 0) {
            let mut nal: f32 = 0.0;
            let mut nah: f32 = 0.0;
            if compute_least_squares_endpoints_1d(
                16,
                &cur_weights1,
                4,
                g_bc7_2bit_ls_tab(),
                &mut nal,
                &mut nah,
                pixels,
                3,
                total_a as f32,
            ) {
                let tla = fast_roundf_int(nal);
                let tha = fast_roundf_int(nah);

                if want_actual {
                    let mut trial_weights: [u8; 16] = [0; 16];
                    let ls_a_sse = eval_weights_mode5_2bit_a_sse(pixels, &mut trial_weights, tla, tha);
                    if ls_a_sse < a_sse {
                        a_sse = ls_a_sse;
                        la = tla;
                        ha = tha;
                        cur_weights1 = trial_weights;
                    }
                } else {
                    la = tla;
                    ha = tha;
                    eval_weights_mode5_2bit_a(pixels, &mut cur_weights1, la, ha);
                }
            }
        }

        if want_actual {
            actual = rgb_sse.wrapping_add(a_sse);
        }

        // Endpoints are in range by construction (to_7 / least squares results clamped to [0, 255]): `as u32` exact.
        encode_mode5_rgba_block(
            block,
            lr as u32,
            lg as u32,
            lb as u32,
            la as u32,
            hr as u32,
            hg as u32,
            hb as u32,
            ha as u32,
            &cur_weights0,
            &cur_weights1,
            dp_chan_index.wrapping_add(1) & 3,
        );
    } else if st.submode == 1 {
        let mut lr = to_5(pixels[low_c][0] as i32);
        let mut lg = to_5(pixels[low_c][1] as i32);
        let mut lb = to_5(pixels[low_c][2] as i32);
        let mut la = to_6(min_a);
        let mut hr = to_5(pixels[high_c][0] as i32);
        let mut hg = to_5(pixels[high_c][1] as i32);
        let mut hb = to_5(pixels[high_c][2] as i32);
        let mut ha = to_6(max_a);

        let mut cur_weights0: [u8; 16] = [0; 16]; // rgb 3-bits
        let mut rgb_sse: u32 = 0;
        if want_actual {
            rgb_sse = eval_weights_mode4_3bit_rgb_sse(pixels, &mut cur_weights0, lr, lg, lb, hr, hg, hb);
        } else {
            eval_weights_mode4_3bit_rgb(pixels, &mut cur_weights0, lr, lg, lb, hr, hg, hb);
        }

        if !want_actual || (rgb_sse != 0) {
            let mut xl: Vec4F = [0.0; 4];
            let mut xh: Vec4F = [0.0; 4];
            let res = compute_least_squares_endpoints_3d(
                16,
                &cur_weights0,
                8,
                g_bc7_3bit_ls_tab(),
                &mut xl,
                &mut xh,
                pixels,
                total_r as f32,
                total_g as f32,
                total_b as f32,
            );

            if res {
                let tlr = fast_roundf_int(xl[0] * (31.0f32 / 255.0f32));
                let tlg = fast_roundf_int(xl[1] * (31.0f32 / 255.0f32));
                let tlb = fast_roundf_int(xl[2] * (31.0f32 / 255.0f32));

                let thr = fast_roundf_int(xh[0] * (31.0f32 / 255.0f32));
                let thg = fast_roundf_int(xh[1] * (31.0f32 / 255.0f32));
                let thb = fast_roundf_int(xh[2] * (31.0f32 / 255.0f32));

                if want_actual {
                    let mut trial_weights: [u8; 16] = [0; 16];
                    let ls_sse =
                        eval_weights_mode4_3bit_rgb_sse(pixels, &mut trial_weights, tlr, tlg, tlb, thr, thg, thb);
                    if ls_sse < rgb_sse {
                        rgb_sse = ls_sse;
                        lr = tlr;
                        lg = tlg;
                        lb = tlb;
                        hr = thr;
                        hg = thg;
                        hb = thb;
                        cur_weights0 = trial_weights;
                    }
                } else {
                    lr = tlr;
                    lg = tlg;
                    lb = tlb;
                    hr = thr;
                    hg = thg;
                    hb = thb;
                    eval_weights_mode4_3bit_rgb(pixels, &mut cur_weights0, lr, lg, lb, hr, hg, hb);
                }
            }
        }

        let mut cur_weights1: [u8; 16] = [0; 16]; // alpha 2-bits

        let mut a_sse: u32 = 0;
        if want_actual {
            a_sse = eval_weights_mode4_2bit_a_sse(pixels, &mut cur_weights1, la, ha);
        } else {
            eval_weights_mode4_2bit_a(pixels, &mut cur_weights1, la, ha);
        }

        if !want_actual || (a_sse != 0) {
            let mut nal: f32 = 0.0;
            let mut nah: f32 = 0.0;
            if compute_least_squares_endpoints_1d(
                16,
                &cur_weights1,
                4,
                g_bc7_2bit_ls_tab(),
                &mut nal,
                &mut nah,
                pixels,
                3,
                total_a as f32,
            ) {
                let tla = fast_roundf_int(nal * (63.0f32 / 255.0f32));
                let tha = fast_roundf_int(nah * (63.0f32 / 255.0f32));

                if want_actual {
                    let mut trial_weights: [u8; 16] = [0; 16];
                    let ls_a_sse = eval_weights_mode4_2bit_a_sse(pixels, &mut trial_weights, tla, tha);
                    if ls_a_sse < a_sse {
                        a_sse = ls_a_sse;
                        la = tla;
                        ha = tha;
                        cur_weights1 = trial_weights;
                    }
                } else {
                    la = tla;
                    ha = tha;
                    eval_weights_mode4_2bit_a(pixels, &mut cur_weights1, la, ha);
                }
            }
        }

        if want_actual {
            actual = rgb_sse.wrapping_add(a_sse);
        }

        encode_mode4_rgba_block(
            block,
            lr as u32,
            lg as u32,
            lb as u32,
            la as u32,
            hr as u32,
            hg as u32,
            hb as u32,
            ha as u32,
            &cur_weights0,
            &cur_weights1,
            dp_chan_index.wrapping_add(1) & 3,
            1,
        );
    } else {
        let mut lr = to_5(pixels[low_c][0] as i32);
        let mut lg = to_5(pixels[low_c][1] as i32);
        let mut lb = to_5(pixels[low_c][2] as i32);
        let mut la = to_6(min_a);
        let mut hr = to_5(pixels[high_c][0] as i32);
        let mut hg = to_5(pixels[high_c][1] as i32);
        let mut hb = to_5(pixels[high_c][2] as i32);
        let mut ha = to_6(max_a);

        let mut cur_weights0: [u8; 16] = [0; 16]; // rgb 2-bits
        let mut rgb_sse: u32 = 0;
        if want_actual {
            rgb_sse = eval_weights_mode4_2bit_rgb_sse(pixels, &mut cur_weights0, lr, lg, lb, hr, hg, hb);
        } else {
            eval_weights_mode4_2bit_rgb(pixels, &mut cur_weights0, lr, lg, lb, hr, hg, hb);
        }

        if !want_actual || (rgb_sse != 0) {
            let mut xl: Vec4F = [0.0; 4];
            let mut xh: Vec4F = [0.0; 4];
            let res = compute_least_squares_endpoints_3d(
                16,
                &cur_weights0,
                4,
                g_bc7_2bit_ls_tab(),
                &mut xl,
                &mut xh,
                pixels,
                total_r as f32,
                total_g as f32,
                total_b as f32,
            );

            if res {
                let tlr = fast_roundf_int(xl[0] * (31.0f32 / 255.0f32));
                let tlg = fast_roundf_int(xl[1] * (31.0f32 / 255.0f32));
                let tlb = fast_roundf_int(xl[2] * (31.0f32 / 255.0f32));

                let thr = fast_roundf_int(xh[0] * (31.0f32 / 255.0f32));
                let thg = fast_roundf_int(xh[1] * (31.0f32 / 255.0f32));
                let thb = fast_roundf_int(xh[2] * (31.0f32 / 255.0f32));

                if want_actual {
                    let mut trial_weights: [u8; 16] = [0; 16];
                    let ls_sse =
                        eval_weights_mode4_2bit_rgb_sse(pixels, &mut trial_weights, tlr, tlg, tlb, thr, thg, thb);
                    if ls_sse < rgb_sse {
                        rgb_sse = ls_sse;
                        lr = tlr;
                        lg = tlg;
                        lb = tlb;
                        hr = thr;
                        hg = thg;
                        hb = thb;
                        cur_weights0 = trial_weights;
                    }
                } else {
                    lr = tlr;
                    lg = tlg;
                    lb = tlb;
                    hr = thr;
                    hg = thg;
                    hb = thb;
                    eval_weights_mode4_2bit_rgb(pixels, &mut cur_weights0, lr, lg, lb, hr, hg, hb);
                }
            }
        }

        let mut cur_weights1: [u8; 16] = [0; 16]; // alpha 3-bits
        let mut a_sse: u32 = 0;
        if want_actual {
            a_sse = eval_weights_mode4_3bit_a_sse(pixels, &mut cur_weights1, la, ha);
        } else {
            eval_weights_mode4_3bit_a(pixels, &mut cur_weights1, la, ha);
        }

        if !want_actual || (a_sse != 0) {
            let mut nal: f32 = 0.0;
            let mut nah: f32 = 0.0;
            if compute_least_squares_endpoints_1d(
                16,
                &cur_weights1,
                8,
                g_bc7_3bit_ls_tab(),
                &mut nal,
                &mut nah,
                pixels,
                3,
                total_a as f32,
            ) {
                let tla = fast_roundf_int(nal * (63.0f32 / 255.0f32));
                let tha = fast_roundf_int(nah * (63.0f32 / 255.0f32));

                if want_actual {
                    let mut trial_weights: [u8; 16] = [0; 16];
                    let ls_a_sse = eval_weights_mode4_3bit_a_sse(pixels, &mut trial_weights, tla, tha);
                    if ls_a_sse < a_sse {
                        a_sse = ls_a_sse;
                        la = tla;
                        ha = tha;
                        cur_weights1 = trial_weights;
                    }
                } else {
                    la = tla;
                    ha = tha;
                    eval_weights_mode4_3bit_a(pixels, &mut cur_weights1, la, ha);
                }
            }
        }

        if want_actual {
            actual = rgb_sse.wrapping_add(a_sse);
        }

        encode_mode4_rgba_block(
            block,
            lr as u32,
            lg as u32,
            lb as u32,
            la as u32,
            hr as u32,
            hg as u32,
            hb as u32,
            ha as u32,
            &cur_weights0,
            &cur_weights1,
            dp_chan_index.wrapping_add(1) & 3,
            0,
        );
    }

    if let Some(p) = actual_sse {
        *p = actual;

        // C++ `#ifdef _DEBUG` check (side-effect free): the packed block's SSE vs the original (unswapped) pixels.
        #[cfg(debug_assertions)]
        {
            let expected_sse = calc_sse(block, orig_pixels);
            debug_assert_eq!(expected_sse, *p);
        }
    }
}

/// C++ `bc7f::pack_mode4_or_5` (`basisu_transcoder.cpp`): analytically picks mode 5 or mode 4 (RGB 3-bit / A 2-bit, or RGB
/// 2-bit / A 3-bit indices) for a dual-plane block whose separate (scalar) plane is channel `dp_chan_index` (0-3; 3 =
/// alpha, no rotation), and packs it if its SSE estimate is below `sse_est_to_beat`.
///
/// Returns false (block untouched) on a bail-out. `final_sse_est` (if any) always receives the chosen mode's
/// estimate; `actual_sse` (if any) receives the packed block's exact SSE on success. `flags` is unused (as in the
/// C++).
///
/// PORTING NOTE: `dp_chan_index` > 3 is C++ UB (out-of-bounds `color_rgba` channel index); the Rust masks the channel
/// index with `& 3` (no panic) and debug-asserts. The rotation argument `(dp_chan_index + 1) & 3` is a wrapping add.
pub fn pack_mode4_or_5(
    block: &mut Bc7Block,
    orig_pixels: &[ColorRgba; 16],
    dp_chan_index: u32,
    sse_est_to_beat: f32,
    flags: u32,
    final_sse_est: Option<&mut f32>,
    actual_sse: Option<&mut u32>,
) -> bool {
    let mut st = Mode45EstState::default();
    if !estimate_mode4_or_5(&mut st, orig_pixels, dp_chan_index, sse_est_to_beat, flags, final_sse_est) {
        return false;
    }
    finish_pack_mode4_or_5(block, orig_pixels, &st, actual_sse);
    true
}

/// C++ `bc7f::pack_mode7_rgba` (`basisu_transcoder.cpp`): mode 7 (2 subsets, 5-bit RGBA endpoints + unique p-bits, 2-bit
/// weights). The partition is the best match (by popcount) to the split of the pixels along the block's principal
/// axis `block_x*` around `block_mean_*`; with `C_PACK_BC7_FLAG_ASTC_COMPATIBLE` only the 30 BC7/ASTC-common 2-subset
/// patterns are considered, else the first `MAX_PATTERNS2_TO_CHECK`. `C_PACK_BC7_FLAG_PBIT_OPT` searches the p-bits.
///
/// Returns false (block untouched) when the SSE estimate is >= `sse_est_to_beat`. `final_sse_est` (if any) always
/// receives the estimate; `actual_sse` (if any) receives the packed block's exact SSE on success.
pub fn pack_mode7_rgba(
    block: &mut Bc7Block,
    pixels: &[ColorRgba; 16],
    block_xr: f32,
    block_xg: f32,
    block_xb: f32,
    block_xa: f32,
    block_mean_r: i32,
    block_mean_g: i32,
    block_mean_b: i32,
    block_mean_a: i32,
    sse_est_to_beat: f32,
    flags: u32,
    final_sse_est: Option<&mut f32>,
    actual_sse: Option<&mut u32>,
) -> bool {
    // C++ BASISU_BC7F_PERF_STATS counter (g_total_mode7_evals) not ported.

    let mut desired_pat_bits: u32 = 0;

    // PORTING NOTE: `pixel - block_mean` is C++ `int` arithmetic: a caller mean near i32::MIN / i32::MAX would be
    // UB there; here it wraps (no panic). Callers pass block means in [0, 255].
    for i in 0..16 {
        let r = (pixels[i][0] as i32).wrapping_sub(block_mean_r) as f32;
        let g = (pixels[i][1] as i32).wrapping_sub(block_mean_g) as f32;
        let b = (pixels[i][2] as i32).wrapping_sub(block_mean_b) as f32;
        let a = (pixels[i][3] as i32).wrapping_sub(block_mean_a) as f32;

        let subset = u32::from((r * block_xr + g * block_xg + b * block_xb + a * block_xa) > 0.0f32);

        desired_pat_bits |= subset << i;
    }

    let part2_bitmasks = g_bc7_part2_bitmasks();

    let mut best_diff: u32 = u32::MAX;
    if (flags & C_PACK_BC7_FLAG_ASTC_COMPATIBLE) != 0 {
        // We're actually encoding to ASTC 4x4, so we can only check the 2-subset patterns in common between BC7 and
        // ASTC (the UASTC LDR 4x4 patterns).
        for c in 0..TOTAL_ASTC_BC7_COMMON_PARTITIONS2 as usize {
            let p = G_ASTC_BC7_COMMON_PARTITIONS2_BC7[c] as u32;

            let bc6h_pat_bits = part2_bitmasks[(p & 63) as usize] as u32; // m_bc7 < 64 (table data)

            let diff = popcount32(bc6h_pat_bits ^ desired_pat_bits);
            let diff_inv = 16 - diff;

            let min_diff = ((if diff < diff_inv { diff } else { diff_inv }) << 8) as u32 | p;
            if min_diff < best_diff {
                best_diff = min_diff;
            }
        } // c
    } else {
        for p in 0..MAX_PATTERNS2_TO_CHECK {
            let bc6h_pat_bits = part2_bitmasks[(p & 63) as usize] as u32; // MAX_PATTERNS2_TO_CHECK == 64

            let diff = popcount32(bc6h_pat_bits ^ desired_pat_bits);
            let diff_inv = 16 - diff;

            let min_diff = ((if diff < diff_inv { diff } else { diff_inv }) << 8) as u32 | p;
            if min_diff < best_diff {
                best_diff = min_diff;
            }
        } // p
    }

    let best_pat_index = best_diff & 0xFF;
    let best_pat_bits = part2_bitmasks[(best_pat_index & 63) as usize] as u32; // < 64 by construction

    let mut total_r: [i32; 2] = [0; 2];
    let mut total_g: [i32; 2] = [0; 2];
    let mut total_b: [i32; 2] = [0; 2];
    let mut total_a: [i32; 2] = [0; 2];
    let mut total_c: [i32; 2] = [0; 2];
    for i in 0..16 {
        let r = pixels[i][0] as i32;
        let g = pixels[i][1] as i32;
        let b = pixels[i][2] as i32;
        let a = pixels[i][3] as i32;
        let subset = ((best_pat_bits >> i) & 1) as usize;

        total_r[subset] += r;
        total_g[subset] += g;
        total_b[subset] += b;
        total_a[subset] += a;
        total_c[subset] += 1;
    }

    // Every BC7 2-subset pattern has >= 1 pixel per subset (pixel 0 in subset 0, the anchor in subset 1), so t >= 1.
    // PORTING NOTE: the C++ `(int + uint32_t) / uint32_t` is unsigned arithmetic; all values are non-negative and
    // small, so it equals this u32 arithmetic. `checked_div(..).unwrap_or(0)` only guards the impossible t == 0.
    let mut mean_r: [i32; 2] = [0; 2];
    let mut mean_g: [i32; 2] = [0; 2];
    let mut mean_b: [i32; 2] = [0; 2];
    let mut mean_a: [i32; 2] = [0; 2];
    for s in 0..2 {
        let t = total_c[s] as u32;
        let h = t >> 1;

        mean_r[s] = (total_r[s] as u32 + h).checked_div(t).unwrap_or(0) as i32;
        mean_g[s] = (total_g[s] as u32 + h).checked_div(t).unwrap_or(0) as i32;
        mean_b[s] = (total_b[s] as u32 + h).checked_div(t).unwrap_or(0) as i32;
        mean_a[s] = (total_a[s] as u32 + h).checked_div(t).unwrap_or(0) as i32;
    }

    let mut icov4: [[i32; 10]; 2] = [[0; 10]; 2];

    // 0=rr
    // 1=rg
    // 2=rb
    // 3=ra
    //
    // 4=gg
    // 5=gb
    // 6=ga
    //
    // 7=bb
    // 8=ba
    //
    // 9=aa

    // 0 1 2 3
    //   4 5 6
    //     7 8
    //       9

    // 0 1 2 3
    // 1 4 5 6
    // 2 5 7 8
    // 3 6 8 9

    // trace at 0,4,7,9

    for i in 0..16 {
        let s = ((best_pat_bits >> i) & 1) as usize;

        let r = pixels[i][0] as i32 - mean_r[s];
        let g = pixels[i][1] as i32 - mean_g[s];
        let b = pixels[i][2] as i32 - mean_b[s];
        let a = pixels[i][3] as i32 - mean_a[s];

        icov4[s][0] += r * r;
        icov4[s][1] += r * g;
        icov4[s][2] += r * b;
        icov4[s][3] += r * a;
        icov4[s][4] += g * g;
        icov4[s][5] += g * b;
        icov4[s][6] += g * a;
        icov4[s][7] += b * b;
        icov4[s][8] += b * a;
        icov4[s][9] += a * a;
    }

    let mut ar: [i32; 2] = [0; 2];
    let mut ag: [i32; 2] = [0; 2];
    let mut ab: [i32; 2] = [0; 2];
    let mut aa: [i32; 2] = [0; 2];

    let mut slam_to_line_sse_est: f32 = 0.0;

    for s in 0..2 {
        let mut cov4: [f32; 10] = [0.0; 10];
        for i in 0..10 {
            cov4[i] = icov4[s][i] as f32;
        }

        let (mut x1, mut y1, mut z1, mut w1, mut sub_slam) = (0.0f32, 0.0f32, 0.0f32, 0.0f32, 0.0f32);
        let mut saxis_r: i32 = 256;
        let mut saxis_g: i32 = 256;
        let mut saxis_b: i32 = 256;
        let mut saxis_a: i32 = 256;

        if compute_pca_4d(&cov4, &mut x1, &mut y1, &mut z1, &mut w1, Some(&mut sub_slam), None, None) {
            saxis_r = (x1 * 2048.0f32) as i32;
            saxis_g = (y1 * 2048.0f32) as i32;
            saxis_b = (z1 * 2048.0f32) as i32;
            saxis_a = (w1 * 2048.0f32) as i32;
        }
        slam_to_line_sse_est += sub_slam;

        ar[s] = ((saxis_r as u32) << 4u32) as i32;
        ag[s] = ((saxis_g as u32) << 4u32) as i32;
        ab[s] = ((saxis_b as u32) << 4u32) as i32;
        aa[s] = ((saxis_a as u32) << 4u32) as i32;
    } // s

    let mut low_dot: [i32; 2] = [i32::MAX, i32::MAX];
    let mut high_dot: [i32; 2] = [i32::MIN, i32::MIN];

    // |axis| <= 2048 << 4, so each dot is < 4 * 255 * 32768 + 16: no i32 overflow.
    for i in 0..16 {
        let subset = ((best_pat_bits >> i) & 1) as usize;
        let saxis_r = ar[subset];
        let saxis_g = ag[subset];
        let saxis_b = ab[subset];
        let saxis_a = aa[subset];

        let d = pixels[i][0] as i32 * saxis_r
            + pixels[i][1] as i32 * saxis_g
            + pixels[i][2] as i32 * saxis_b
            + pixels[i][3] as i32 * saxis_a;
        debug_assert_eq!(d & 0xF, 0); // sanity
        let dot = d + i as i32;

        low_dot[subset] = if low_dot[subset] < dot { low_dot[subset] } else { dot };
        high_dot[subset] = if high_dot[subset] > dot { high_dot[subset] } else { dot };
    }

    let low_c: [usize; 2] = [(low_dot[0] & 15) as usize, (low_dot[1] & 15) as usize];
    let high_c: [usize; 2] = [(high_dot[0] & 15) as usize, (high_dot[1] & 15) as usize];

    let mut quant_err_sse_est: f32 = 0.0;

    for subset in 0..2 {
        let low_pixel = low_c[subset];
        let high_pixel = high_c[subset];

        let mut spans: [i32; 4] = [0; 4];
        for c in 0..4 {
            spans[c] = pixels[high_pixel][c] as i32 - pixels[low_pixel][c] as i32;
        }

        // mode 7: 5-bit endpoints, unique pbits, 2 bit weights, 4 chans
        quant_err_sse_est += analytical_quant_est_sse(
            32,
            4,
            4,
            &spans,
            None,
            if (flags & C_PACK_BC7_FLAG_PBIT_OPT) != 0 { UNIQUE_PBIT_DISCOUNT } else { 1.0f32 },
            total_c[subset],
        );
    } // subset

    let total_mode7_est_sse = slam_to_line_sse_est + quant_err_sse_est;

    if let Some(p) = final_sse_est {
        *p = total_mode7_est_sse;
    }

    if total_mode7_est_sse >= sse_est_to_beat {
        // C++ BASISU_BC7F_PERF_STATS counter (g_total_mode7_bailouts) not ported.
        return false;
    }

    let mut lr: [u32; 2] = [0; 2];
    let mut lg: [u32; 2] = [0; 2];
    let mut lb: [u32; 2] = [0; 2];
    let mut la: [u32; 2] = [0; 2];
    let mut hr: [u32; 2] = [0; 2];
    let mut hg: [u32; 2] = [0; 2];
    let mut hb: [u32; 2] = [0; 2];
    let mut ha: [u32; 2] = [0; 2];
    let mut pbits: [u32; 4] = [0; 4];

    for s in 0..2 {
        let lc = low_c[s];
        let hc = high_c[s];

        if (flags & C_PACK_BC7_FLAG_PBIT_OPT) != 0 {
            let m7_diff = g_pbit_m7_diff();
            let m7_q512 = g_pbit_m7_q512();
            let dl = i32::from(m7_diff[pixels[lc][0] as usize])
                + i32::from(m7_diff[pixels[lc][1] as usize])
                + i32::from(m7_diff[pixels[lc][2] as usize])
                + i32::from(m7_diff[pixels[lc][3] as usize]);
            let dh = i32::from(m7_diff[pixels[hc][0] as usize])
                + i32::from(m7_diff[pixels[hc][1] as usize])
                + i32::from(m7_diff[pixels[hc][2] as usize])
                + i32::from(m7_diff[pixels[hc][3] as usize]);
            let lp = u32::from((dl < 0) || ((dl == 0) && (pixels[lc][3] >= 128)));
            let hp = u32::from((dh < 0) || ((dh == 0) && (pixels[hc][3] >= 128)));
            pbits[s * 2] = lp;
            pbits[s * 2 + 1] = hp;
            let lpu = lp as usize;
            let hpu = hp as usize;
            lr[s] = u32::from(m7_q512[lpu][(pixels[lc][0] as usize) << 1]);
            lg[s] = u32::from(m7_q512[lpu][(pixels[lc][1] as usize) << 1]);
            lb[s] = u32::from(m7_q512[lpu][(pixels[lc][2] as usize) << 1]);
            la[s] = u32::from(m7_q512[lpu][(pixels[lc][3] as usize) << 1]);
            hr[s] = u32::from(m7_q512[hpu][(pixels[hc][0] as usize) << 1]);
            hg[s] = u32::from(m7_q512[hpu][(pixels[hc][1] as usize) << 1]);
            hb[s] = u32::from(m7_q512[hpu][(pixels[hc][2] as usize) << 1]);
            ha[s] = u32::from(m7_q512[hpu][(pixels[hc][3] as usize) << 1]);
        } else {
            let l_pbit_d = m7_pdist(i32::from(pixels[lc][0]))
                + m7_pdist(i32::from(pixels[lc][1]))
                + m7_pdist(i32::from(pixels[lc][2]))
                + m7_pdist(i32::from(pixels[lc][3]));
            let l_pbit = if l_pbit_d == 8 { u32::from(pixels[lc][3] >= 129) } else { u32::from(l_pbit_d < 8) };
            let h_pbit_d = m7_pdist(i32::from(pixels[hc][0]))
                + m7_pdist(i32::from(pixels[hc][1]))
                + m7_pdist(i32::from(pixels[hc][2]))
                + m7_pdist(i32::from(pixels[hc][3]));
            let h_pbit = if h_pbit_d == 8 { u32::from(pixels[hc][3] >= 129) } else { u32::from(h_pbit_d < 8) };

            pbits[s * 2] = l_pbit;
            pbits[s * 2 + 1] = h_pbit;

            // C++ overload `to_5(int c8, int pbit)` (the uint8_t channel promotes to int, the uint32_t p-bit converts).
            lr[s] = to_5_pbit(pixels[lc][0] as i32, l_pbit as i32) as u32;
            lg[s] = to_5_pbit(pixels[lc][1] as i32, l_pbit as i32) as u32;
            lb[s] = to_5_pbit(pixels[lc][2] as i32, l_pbit as i32) as u32;
            la[s] = to_5_pbit(pixels[lc][3] as i32, l_pbit as i32) as u32;

            hr[s] = to_5_pbit(pixels[hc][0] as i32, h_pbit as i32) as u32;
            hg[s] = to_5_pbit(pixels[hc][1] as i32, h_pbit as i32) as u32;
            hb[s] = to_5_pbit(pixels[hc][2] as i32, h_pbit as i32) as u32;
            ha[s] = to_5_pbit(pixels[hc][3] as i32, h_pbit as i32) as u32;
        }
    } // s

    let mut cur_weights: [u8; 16] = [0; 16];

    eval_weights_mode7_rgba(pixels, &mut cur_weights, &lr, &lg, &lb, &la, &hr, &hg, &hb, &ha, &pbits, best_pat_bits);

    let ls_tab = g_bc7_2bit_ls_tab();

    let mut z00: [f32; 2] = [0.0; 2];
    let mut z10: [f32; 2] = [0.0; 2];
    let mut z11: [f32; 2] = [0.0; 2];
    let mut q00_r: [f32; 2] = [0.0; 2];
    let mut q00_g: [f32; 2] = [0.0; 2];
    let mut q00_b: [f32; 2] = [0.0; 2];
    let mut q00_a: [f32; 2] = [0.0; 2];

    for i in 0..16 {
        let subset = ((best_pat_bits >> i) & 1) as usize;
        let sel = cur_weights[i] as usize;
        debug_assert!(sel <= 3);
        let sel = sel & 3; // 2-bit weights: <= 3 by construction (no-op mask)

        z00[subset] += ls_tab[sel][0];
        z10[subset] += ls_tab[sel][1];
        z11[subset] += ls_tab[sel][2];

        let w = ls_tab[sel][3];

        q00_r[subset] += w * pixels[i][0] as f32;
        q00_g[subset] += w * pixels[i][1] as f32;
        q00_b[subset] += w * pixels[i][2] as f32;
        q00_a[subset] += w * pixels[i][3] as f32;
    } // i

    for s in 0..2 {
        let q10_r = total_r[s] as f32 - q00_r[s];
        let q10_g = total_g[s] as f32 - q00_g[s];
        let q10_b = total_b[s] as f32 - q00_b[s];
        let q10_a = total_a[s] as f32 - q00_a[s];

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

        let sla = iz10 * q00_a[s] + iz11 * q10_a;
        let sha = iz00 * q00_a[s] + iz01 * q10_a;

        if (flags & C_PACK_BC7_FLAG_PBIT_OPT) != 0 {
            let (mut p0, mut p1) = (pbits[s * 2], pbits[s * 2 + 1]);
            fast_opt_m7_flt(
                slr, slg, slb, sla, shr, shg, shb, sha, z11[s], z00[s], z10[s], &mut lr[s], &mut lg[s], &mut lb[s],
                &mut la[s], &mut hr[s], &mut hg[s], &mut hb[s], &mut ha[s], &mut p0, &mut p1,
            );
            pbits[s * 2] = p0;
            pbits[s * 2 + 1] = p1;
        } else {
            let l_pbit_d = m7_pdist(fast_roundf_int(slr).clamp(0, 255))
                + m7_pdist(fast_roundf_int(slg).clamp(0, 255))
                + m7_pdist(fast_roundf_int(slb).clamp(0, 255))
                + m7_pdist(fast_roundf_int(sla).clamp(0, 255));
            let l_pbit = if l_pbit_d == 8 { u32::from(sla >= 129.0f32) } else { u32::from(l_pbit_d < 8) };
            let h_pbit_d = m7_pdist(fast_roundf_int(shr).clamp(0, 255))
                + m7_pdist(fast_roundf_int(shg).clamp(0, 255))
                + m7_pdist(fast_roundf_int(shb).clamp(0, 255))
                + m7_pdist(fast_roundf_int(sha).clamp(0, 255));
            let h_pbit = if h_pbit_d == 8 { u32::from(sha >= 129.0f32) } else { u32::from(h_pbit_d < 8) };

            pbits[s * 2] = l_pbit;
            pbits[s * 2 + 1] = h_pbit;

            lr[s] = to_5_clamp_pbit(slr, l_pbit) as u32;
            lg[s] = to_5_clamp_pbit(slg, l_pbit) as u32;
            lb[s] = to_5_clamp_pbit(slb, l_pbit) as u32;
            la[s] = to_5_clamp_pbit(sla, l_pbit) as u32;

            hr[s] = to_5_clamp_pbit(shr, h_pbit) as u32;
            hg[s] = to_5_clamp_pbit(shg, h_pbit) as u32;
            hb[s] = to_5_clamp_pbit(shb, h_pbit) as u32;
            ha[s] = to_5_clamp_pbit(sha, h_pbit) as u32;
        }
    } // s

    let want_actual = actual_sse.is_some();
    let mut actual: u32 = 0;
    if want_actual {
        actual = eval_weights_mode7_rgba_sse(
            pixels,
            &mut cur_weights,
            &lr,
            &lg,
            &lb,
            &la,
            &hr,
            &hg,
            &hb,
            &ha,
            &pbits,
            best_pat_bits,
        );
    } else {
        eval_weights_mode7_rgba(
            pixels,
            &mut cur_weights,
            &lr,
            &lg,
            &lb,
            &la,
            &hr,
            &hg,
            &hb,
            &ha,
            &pbits,
            best_pat_bits,
        );
    }

    encode_mode7_rgba_block(
        block,
        best_pat_index,
        &mut lr,
        &mut lg,
        &mut lb,
        &mut la,
        &mut hr,
        &mut hg,
        &mut hb,
        &mut ha,
        &mut pbits,
        &cur_weights,
    );

    if let Some(p) = actual_sse {
        *p = actual;

        // C++ `#ifdef _DEBUG` check (side-effect free): the packed block's SSE vs the pixels.
        #[cfg(debug_assertions)]
        {
            let expected_sse = calc_sse(block, pixels);
            debug_assert_eq!(expected_sse, *p);
        }
    }

    true
}

#[cfg(test)]
mod tests {
    use super::*;
    #[cfg(not(debug_assertions))]
    use crate::bc7f::common::calc_sse;
    use crate::bc7u::{determine_bc7_mode, determine_bc7_mode_4_or_5_rotation, unpack_bc7};

    /// xorshift32: deterministic test pixels.
    struct Rng(u32);
    impl Rng {
        fn next(&mut self) -> u32 {
            let mut x = self.0;
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            self.0 = x;
            x
        }
        fn byte(&mut self) -> u8 {
            (self.next() >> 24) as u8
        }
    }

    /// A mix of extreme, solid, two-colour, gradient and random blocks.
    fn test_blocks() -> Vec<[ColorRgba; 16]> {
        let mut v: Vec<[ColorRgba; 16]> =
            vec![[[0, 0, 0, 0]; 16], [[255, 255, 255, 255]; 16], [[255, 0, 255, 0]; 16], [[17, 200, 3, 129]; 16]];
        let mut checker = [[0u8; 4]; 16];
        for i in 0..16 {
            checker[i] = if (i ^ (i >> 2)) & 1 != 0 { [255, 255, 255, 255] } else { [0, 0, 0, 0] };
        }
        v.push(checker);
        let mut alt = [[0u8; 4]; 16];
        for i in 0..16 {
            alt[i] = if i & 1 != 0 { [0, 255, 0, 255] } else { [255, 0, 255, 0] };
        }
        v.push(alt);
        let mut grad = [[0u8; 4]; 16];
        for i in 0..16 {
            let x = (i * 17) as u8;
            grad[i] = [x, 255 - x, x / 2, 255 - x / 3];
        }
        v.push(grad);
        let mut rng = Rng(0x1234_5678);
        for n in 0..400 {
            let mut b = [[0u8; 4]; 16];
            for p in &mut b {
                for c in p.iter_mut() {
                    *c = match n % 4 {
                        0 => rng.byte(),
                        1 => {
                            if rng.next() & 1 != 0 {
                                255
                            } else {
                                0
                            }
                        }
                        2 => 120 + (rng.byte() & 15),
                        _ => rng.byte() | 0xF0,
                    };
                }
            }
            v.push(b);
        }
        v
    }

    /// Independent SSE recomputation through the decoder.
    fn sse_of(block: &Bc7Block, pixels: &[ColorRgba; 16]) -> u32 {
        let mut d = [[0u8; 4]; 16];
        assert!(unpack_bc7(block, &mut d));
        let mut sse = 0u32;
        for i in 0..16 {
            for c in 0..4 {
                let e = pixels[i][c] as i32 - d[i][c] as i32;
                sse += (e * e) as u32;
            }
        }
        sse
    }

    const ALL_FLAGS: [u32; 4] = [
        0,
        C_PACK_BC7_FLAG_PBIT_OPT,
        C_PACK_BC7_FLAG_ASTC_COMPATIBLE,
        C_PACK_BC7_FLAG_PBIT_OPT | C_PACK_BC7_FLAG_ASTC_COMPATIBLE,
    ];

    #[test]
    fn mode4_or_5_invariants() {
        for pixels in &test_blocks() {
            for dp in 0..4u32 {
                for &flags in &ALL_FLAGS {
                    let mut blk: Bc7Block = [0xA5; 16];
                    let mut est = -1.0f32;
                    let mut actual = u32::MAX;
                    assert!(pack_mode4_or_5(&mut blk, pixels, dp, f32::MAX, flags, Some(&mut est), Some(&mut actual)));
                    let mode = determine_bc7_mode(&blk);
                    assert!(mode == 4 || mode == 5, "mode {mode}");
                    assert_eq!(determine_bc7_mode_4_or_5_rotation(&blk), ((dp + 1) & 3) as i32);
                    assert!(est >= 0.0 && est.is_finite());
                    assert_eq!(actual, sse_of(&blk, pixels));
                    assert_eq!(actual, calc_sse(&blk, pixels));

                    // Without `actual_sse`, least-squares endpoints are adopted unconditionally, so tracking
                    // `actual_sse` (which keeps the better of pre/post LS endpoints) always produces SSE <= blk2.
                    let mut blk2: Bc7Block = [0x5A; 16];
                    assert!(pack_mode4_or_5(&mut blk2, pixels, dp, f32::MAX, flags, None, None));
                    assert_eq!(determine_bc7_mode(&blk2), mode);
                    assert_eq!(determine_bc7_mode_4_or_5_rotation(&blk2), ((dp + 1) & 3) as i32);
                    assert!(actual <= sse_of(&blk2, pixels));

                    // A bail-out leaves the block and actual_sse untouched but still reports the estimate.
                    let mut blk3: Bc7Block = [0x3C; 16];
                    let mut est3 = -1.0f32;
                    let mut actual3 = 77u32;
                    assert!(!pack_mode4_or_5(&mut blk3, pixels, dp, est, flags, Some(&mut est3), Some(&mut actual3)));
                    assert_eq!(blk3, [0x3C; 16]);
                    assert_eq!(actual3, 77);
                    assert_eq!(est3.to_bits(), est.to_bits());
                }
            }
        }
    }

    #[test]
    fn mode4_or_5_solid_blocks_are_near_exact() {
        // A solid block has zero spans: mode 5 (8-bit alpha) wins and the SSE stays small.
        for v in [0u8, 1, 127, 128, 254, 255] {
            let pixels = [[v, 255 - v, v / 2, v]; 16];
            let mut blk: Bc7Block = [0; 16];
            let mut actual = 0u32;
            assert!(pack_mode4_or_5(&mut blk, &pixels, 3, f32::MAX, 0, None, Some(&mut actual)));
            assert_eq!(determine_bc7_mode(&blk), 5);
            assert!(actual <= 16 * 3, "solid {v}: sse {actual}");
        }
    }

    fn axis_and_means(pixels: &[ColorRgba; 16], rng: &mut Rng) -> ([f32; 4], [i32; 4]) {
        let mut tot = [0i32; 4];
        for p in pixels {
            for c in 0..4 {
                tot[c] += p[c] as i32;
            }
        }
        let mean = [(tot[0] + 8) >> 4, (tot[1] + 8) >> 4, (tot[2] + 8) >> 4, (tot[3] + 8) >> 4];
        let axis = match rng.next() % 4 {
            0 => [1.0, 1.0, 1.0, 1.0],
            1 => [
                (rng.byte() as f32 - 128.0) / 64.0,
                (rng.byte() as f32 - 128.0) / 64.0,
                (rng.byte() as f32 - 128.0) / 64.0,
                (rng.byte() as f32 - 128.0) / 64.0,
            ],
            2 => [0.0; 4],
            _ => [f32::NAN, f32::INFINITY, -1.0e30, 0.5],
        };
        (axis, mean)
    }

    #[test]
    fn mode7_invariants() {
        let common: Vec<u32> = G_ASTC_BC7_COMMON_PARTITIONS2_BC7.iter().map(|&d| u32::from(d)).collect();
        let mut rng = Rng(0xC0FF_EE11);
        for pixels in &test_blocks() {
            let (x, m) = axis_and_means(pixels, &mut rng);
            for &flags in &ALL_FLAGS {
                let mut blk: Bc7Block = [0xA5; 16];
                let mut est = -1.0f32;
                let mut actual = u32::MAX;
                let ok = pack_mode7_rgba(
                    &mut blk,
                    pixels,
                    x[0],
                    x[1],
                    x[2],
                    x[3],
                    m[0],
                    m[1],
                    m[2],
                    m[3],
                    f32::MAX,
                    flags,
                    Some(&mut est),
                    Some(&mut actual),
                );
                assert!(ok);
                assert_eq!(determine_bc7_mode(&blk), 7);
                assert!(est >= 0.0 && est.is_finite());
                assert_eq!(actual, sse_of(&blk, pixels));
                assert_eq!(actual, calc_sse(&blk, pixels));
                let part = u32::from(blk[1] & 0x3F);
                if (flags & C_PACK_BC7_FLAG_ASTC_COMPATIBLE) != 0 {
                    assert!(common.contains(&part), "partition {part} not ASTC-common");
                }

                // Without the out params: the same block.
                let mut blk2: Bc7Block = [0x5A; 16];
                let ok2 = pack_mode7_rgba(
                    &mut blk2,
                    pixels,
                    x[0],
                    x[1],
                    x[2],
                    x[3],
                    m[0],
                    m[1],
                    m[2],
                    m[3],
                    f32::MAX,
                    flags,
                    None,
                    None,
                );
                assert!(ok2);
                assert_eq!(blk, blk2);

                // A bail-out leaves the block and actual_sse untouched but still reports the estimate.
                let mut blk3: Bc7Block = [0x3C; 16];
                let mut est3 = -1.0f32;
                let mut actual3 = 77u32;
                let ok3 = pack_mode7_rgba(
                    &mut blk3,
                    pixels,
                    x[0],
                    x[1],
                    x[2],
                    x[3],
                    m[0],
                    m[1],
                    m[2],
                    m[3],
                    est,
                    flags,
                    Some(&mut est3),
                    Some(&mut actual3),
                );
                assert!(!ok3);
                assert_eq!(blk3, [0x3C; 16]);
                assert_eq!(actual3, 77);
                assert_eq!(est3.to_bits(), est.to_bits());
            }
        }
    }

    #[test]
    fn mode7_extreme_args_no_panic() {
        let mut rng = Rng(7);
        for pixels in test_blocks().iter().take(40) {
            for &(m, x) in &[(i32::MIN, 1.0f32), (i32::MAX, -1.0), (0, f32::NAN), (255, f32::NEG_INFINITY)] {
                for &flags in &ALL_FLAGS {
                    let mut blk: Bc7Block = [0; 16];
                    let mut actual = 0u32;
                    let xa = f32::from(rng.byte()) - 128.0;
                    let ok = pack_mode7_rgba(
                        &mut blk,
                        pixels,
                        x,
                        -x,
                        x,
                        xa,
                        m,
                        m,
                        m,
                        m,
                        f32::MAX,
                        flags,
                        None,
                        Some(&mut actual),
                    );
                    assert!(ok);
                    assert_eq!(determine_bc7_mode(&blk), 7);
                    assert_eq!(actual, sse_of(&blk, pixels));
                }
            }
        }
    }
}
