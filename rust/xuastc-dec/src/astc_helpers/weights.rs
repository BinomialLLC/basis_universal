// weights.rs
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

//! ASTC weight infill: the bilinear taps of `compute_upsample_weights`, the reference
//! upsampler `upsample_weight_grid` and the incremental two-plane `upsample_weight_grid_xuastc_ldr`.
//!
//! The C++ functions only Debug-assert their dimension contract (block 2..=12, grid 2..=block); with other values
//! release C++ divides by zero or reads out of bounds. Rust checks the contract and the slice lengths and returns
//! `Err` (caller parameter errors: the public functions `debug_assert!` first; the decoder calls
//! the `_quiet` variants with validated values).

use super::{AstcError, MAX_BLOCK_DIM, assert_no_caller_error};

/// One texel's bilinear tap set: the top-left grid sample `(src_x, src_y)` and the four weights `[y][x]` (sum 16,
/// rounded by adding 8 before the final `>> 4`).
///
/// C++: `astc_helpers::weighted_sample` (`basisu_astc_helpers.h`)
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq, Hash)]
pub struct WeightedSample {
    /// Grid column of the top-left tap. C++: `m_src_x`.
    pub src_x: u8,
    /// Grid row of the top-left tap. C++: `m_src_y`.
    pub src_y: u8,
    /// Tap weights `[dy][dx]`, scaled by 16. C++: `m_weights[2][2]`.
    pub weights: [[u8; 2]; 2],
}

/// Checks the C++ Debug-asserted dimension contract: block 2..=12 in both dimensions, grid 2..=block.
fn check_dims(bx: u32, by: u32, wx: u32, wy: u32) -> Result<(), AstcError> {
    if !(2..=MAX_BLOCK_DIM).contains(&bx) || !(2..=MAX_BLOCK_DIM).contains(&by) {
        return Err(AstcError::InvalidBlockSize);
    }
    if wx < 2 || wy < 2 || wx > bx || wy > by {
        return Err(AstcError::InvalidGrid);
    }
    Ok(())
}

/// The taps of one texel (SPEC A.10.1): `g = (scale * texel * (grid - 1) + 32) >> 6` per axis, integer part
/// `j = g >> 4`, fraction `f = g & 15`, `w11 = (fx * fy + 8) >> 4`, `w10 = fy - w11`, `w01 = fx - w11`,
/// `w00 = 16 - fx - fy + w11`. All values are small (`scale <= 512`, texel <= 11, grid <= 12), no overflow.
fn taps_from(gx: u32, gy: u32) -> WeightedSample {
    let (jx, jy, fx, fy) = (gx >> 4, gy >> 4, gx & 0xF, gy & 0xF);
    let w11 = (fx * fy + 8) >> 4;
    // The C++ uint32_t arithmetic: 16 - fx - fy can wrap below zero before + w11 brings it back (the result is 0..=16).
    let w10 = fy.wrapping_sub(w11);
    let w01 = fx.wrapping_sub(w11);
    let w00 = 16u32.wrapping_sub(fx).wrapping_sub(fy).wrapping_add(w11);
    // jx, jy < 12 and every weight is 0..=16 (SPEC A.10.1, verified for all block sizes and grids): truncation-free.
    #[allow(clippy::cast_possible_truncation)]
    WeightedSample { src_x: jx as u8, src_y: jy as u8, weights: [[w00 as u8, w01 as u8], [w10 as u8, w11 as u8]] }
}

/// The per-axis scale `(1024 + d / 2) / (d - 1)` (`d >= 2`).
const fn axis_scale(d: u32) -> u32 {
    (1024 + d / 2) / (d - 1)
}

/// Fills `weights[x + y * block_width]` with the bilinear taps of every texel of a `block_width x block_height` block
/// for a `weight_grid_width x weight_grid_height` grid (SPEC A.10.1).
///
/// # Errors
/// [`AstcError::InvalidBlockSize`] if a block dimension is outside 2..=12 (C++: division by zero for 1, otherwise
/// Debug-asserted by its callers); [`AstcError::InvalidGrid`] for a grid dimension < 2 or larger than the block;
/// [`AstcError::BufferTooSmall`] if `weights` holds fewer than `block_width * block_height` entries. Nothing is written
/// on error.
///
/// # Panics
/// Debug builds only: `debug_assert!` on every error (caller parameter errors). Release builds
/// return the error. Data-driven callers use the non-asserting `compute_upsample_weights_quiet`.
///
/// C++: `astc_helpers::compute_upsample_weights` (`basisu_astc_helpers.h`, declared at 431)
pub fn compute_upsample_weights(
    block_width: i32,
    block_height: i32,
    weight_grid_width: i32,
    weight_grid_height: i32,
    weights: &mut [WeightedSample],
) -> Result<(), AstcError> {
    let r = compute_upsample_weights_quiet(block_width, block_height, weight_grid_width, weight_grid_height, weights);
    assert_no_caller_error(&r, "compute_upsample_weights", |_| true);
    r
}

/// Non-asserting variant of [`compute_upsample_weights`] (identical results, never `debug_assert!`s on its inputs).
///
/// # Errors
/// As [`compute_upsample_weights`].
///
/// C++: `astc_helpers::compute_upsample_weights` (`basisu_astc_helpers.h`, declared at 431)
pub(crate) fn compute_upsample_weights_quiet(
    block_width: i32,
    block_height: i32,
    weight_grid_width: i32,
    weight_grid_height: i32,
    weights: &mut [WeightedSample],
) -> Result<(), AstcError> {
    let dim = |v: i32| u32::try_from(v).unwrap_or(0);
    let (bx, by, wx, wy) = (dim(block_width), dim(block_height), dim(weight_grid_width), dim(weight_grid_height));
    check_dims(bx, by, wx, wy)?;
    let out = weights.get_mut(..(bx * by) as usize).ok_or(AstcError::BufferTooSmall)?;
    let (scale_x, scale_y) = (axis_scale(bx), axis_scale(by));
    for (i, s) in out.iter_mut().enumerate() {
        // i < 144: the casts are exact.
        #[allow(clippy::cast_possible_truncation)]
        let (x, y) = (i as u32 % bx, i as u32 / bx);
        let gx = (scale_x * x * (wx - 1) + 32) >> 6;
        let gy = (scale_y * y * (wy - 1) + 32) >> 6;
        *s = taps_from(gx, gy);
    }
    Ok(())
}

/// One plane's infill of a texel from its taps: `(8 + sum of src * w over the taps with w != 0) >> 4`. The skipped
/// zero taps are exactly the ones that could lie outside the grid (SPEC A.10.1), so every read is in range; a read
/// outside `src` would be a broken tap table and returns `None`.
fn infill(src: &[u8], wx: u32, t: WeightedSample) -> Option<u8> {
    let (sx, sy) = (u32::from(t.src_x), u32::from(t.src_y));
    let mut total = 8u32;
    for (dy, row) in t.weights.iter().enumerate() {
        for (dx, &w) in row.iter().enumerate() {
            if w != 0 {
                // dx, dy are 0 or 1.
                #[allow(clippy::cast_possible_truncation)]
                let idx = (sx + dx as u32) + (sy + dy as u32) * wx;
                total += u32::from(*src.get(idx as usize)?) * u32::from(w);
            }
        }
    }
    // Dequantised weights are 0..=64, so total >> 4 <= 64 + 0 (fits u8); larger symbols still fit: 255 * 16 + 8.
    u8::try_from(total >> 4).ok()
}

/// Upsamples a `wx x wy` grid of dequantised weights (0..=64, `[wy][wx]`) to the `bx x by` block (`[by][bx]`): a plain
/// copy when the grid has as many weights as the block, else the bilinear infill of SPEC A.10.2.
///
/// # Errors
/// [`AstcError::InvalidBlockSize`] / [`AstcError::InvalidGrid`] for the dimensions C++ Debug-asserts (block 2..=12,
/// grid 2..=block); [`AstcError::BufferTooSmall`] if `src_weights` holds fewer than `wx * wy` or `dst_weights` fewer
/// than `bx * by` values. Nothing is written on error.
///
/// # Panics
/// Debug builds only: `debug_assert!` on every error (caller parameter errors). Data-driven
/// callers use the non-asserting `upsample_weight_grid_quiet`.
///
/// C++: `astc_helpers::upsample_weight_grid` (`basisu_astc_helpers.h`, declared at 436)
pub fn upsample_weight_grid(
    bx: u32,
    by: u32,
    wx: u32,
    wy: u32,
    src_weights: &[u8],
    dst_weights: &mut [u8],
) -> Result<(), AstcError> {
    let r = upsample_weight_grid_quiet(bx, by, wx, wy, src_weights, dst_weights);
    assert_no_caller_error(&r, "upsample_weight_grid", |_| true);
    r
}

/// Non-asserting variant of [`upsample_weight_grid`] (identical results, never `debug_assert!`s on its inputs).
///
/// # Errors
/// As [`upsample_weight_grid`].
///
/// C++: `astc_helpers::upsample_weight_grid` (`basisu_astc_helpers.h`, declared at 436)
pub(crate) fn upsample_weight_grid_quiet(
    bx: u32,
    by: u32,
    wx: u32,
    wy: u32,
    src_weights: &[u8],
    dst_weights: &mut [u8],
) -> Result<(), AstcError> {
    check_dims(bx, by, wx, wy)?;
    let (ns, nd) = ((wx * wy) as usize, (bx * by) as usize);
    let src = src_weights.get(..ns).ok_or(AstcError::BufferTooSmall)?;
    let dst = dst_weights.get_mut(..nd).ok_or(AstcError::BufferTooSmall)?;
    if ns == nd {
        // Equal totals with grid <= block in both dimensions means equal dimensions (C++ Debug-asserts it).
        dst.copy_from_slice(src);
        return Ok(());
    }
    let mut taps = [WeightedSample::default(); (MAX_BLOCK_DIM * MAX_BLOCK_DIM) as usize];
    // The dimensions are checked (2..=12), so the casts and the call cannot fail.
    #[allow(clippy::cast_possible_wrap)]
    compute_upsample_weights_quiet(bx as i32, by as i32, wx as i32, wy as i32, &mut taps)?;
    for (d, t) in dst.iter_mut().zip(taps.iter()) {
        debug_assert!(t.weights.iter().flatten().any(|&w| w != 0));
        *d = infill(src, wx, *t).ok_or(AstcError::BufferTooSmall)?;
    }
    Ok(())
}

/// The XUASTC LDR fast path of [`upsample_weight_grid`]: the same taps computed incrementally (`gU = 32 + texel *
/// scale * (grid - 1)`, `g = gU >> 6`), plane 0 and, if `dst_weights1` is given, plane 1 (`src_weights1` required
/// then). Output identical to two [`upsample_weight_grid`] calls (SPEC A.10.3).
///
/// # Errors
/// As [`upsample_weight_grid`], plus [`AstcError::InvalidGrid`] when the grid equals the block (C++ Debug-asserts that
/// they differ) and [`AstcError::BufferTooSmall`] when `dst_weights1` is given without `src_weights1`. Nothing is
/// written on error.
///
/// # Panics
/// Debug builds only: `debug_assert!` on every error (caller parameter errors). Data-driven
/// callers use the non-asserting `upsample_weight_grid_xuastc_ldr_quiet`.
///
/// C++: `astc_helpers::upsample_weight_grid_xuastc_ldr` (`basisu_astc_helpers.h`, declared at 442)
#[allow(clippy::too_many_arguments)] // the C++ signature (R6)
pub fn upsample_weight_grid_xuastc_ldr(
    bx: u32,
    by: u32,
    wx: u32,
    wy: u32,
    src_weights0: &[u8],
    dst_weights0: &mut [u8],
    src_weights1: Option<&[u8]>,
    dst_weights1: Option<&mut [u8]>,
) -> Result<(), AstcError> {
    let r =
        upsample_weight_grid_xuastc_ldr_quiet(bx, by, wx, wy, src_weights0, dst_weights0, src_weights1, dst_weights1);
    assert_no_caller_error(&r, "upsample_weight_grid_xuastc_ldr", |_| true);
    r
}

/// Non-asserting variant of [`upsample_weight_grid_xuastc_ldr`] (identical results, never `debug_assert!`s on its
/// inputs).
///
/// # Errors
/// As [`upsample_weight_grid_xuastc_ldr`].
///
/// C++: `astc_helpers::upsample_weight_grid_xuastc_ldr` (`basisu_astc_helpers.h`, declared at 442)
#[allow(clippy::too_many_arguments)]
pub(crate) fn upsample_weight_grid_xuastc_ldr_quiet(
    bx: u32,
    by: u32,
    wx: u32,
    wy: u32,
    src_weights0: &[u8],
    dst_weights0: &mut [u8],
    src_weights1: Option<&[u8]>,
    dst_weights1: Option<&mut [u8]>,
) -> Result<(), AstcError> {
    check_dims(bx, by, wx, wy)?;
    if bx == wx && by == wy {
        return Err(AstcError::InvalidGrid);
    }
    let (ns, nd) = ((wx * wy) as usize, (bx * by) as usize);
    let src0 = src_weights0.get(..ns).ok_or(AstcError::BufferTooSmall)?;
    let dst0 = dst_weights0.get_mut(..nd).ok_or(AstcError::BufferTooSmall)?;
    let mut plane1 = match dst_weights1 {
        Some(d) => {
            let s = src_weights1.and_then(|s| s.get(..ns)).ok_or(AstcError::BufferTooSmall)?;
            Some((s, d.get_mut(..nd).ok_or(AstcError::BufferTooSmall)?))
        }
        None => None,
    };
    let (scale_x, scale_y) = (axis_scale(bx), axis_scale(by));
    let gy_inc = scale_y * (wy - 1);
    let gx_inc = scale_x * (wx - 1);
    let mut gyu = 32u32;
    let mut i = 0usize;
    for _ in 0..by {
        let gy = gyu >> 6;
        gyu += gy_inc;
        let mut gxu = 32u32;
        for _ in 0..bx {
            let gx = gxu >> 6;
            gxu += gx_inc;
            let t = taps_from(gx, gy);
            debug_assert!(t.weights.iter().flatten().any(|&w| w != 0));
            // i < bx * by = dst lengths (checked above).
            if let Some(d) = dst0.get_mut(i) {
                *d = infill(src0, wx, t).ok_or(AstcError::BufferTooSmall)?;
            }
            if let Some((s1, d1)) = plane1.as_mut() {
                if let Some(d) = d1.get_mut(i) {
                    *d = infill(s1, wx, t).ok_or(AstcError::BufferTooSmall)?;
                }
            }
            i += 1;
        }
    }
    Ok(())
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
    use crate::astc_helpers::G_ASTC_BLOCK_SIZES;
    use crate::astc_helpers::test_util::{Rng, crc32};

    /// SPEC A.10.1: CRC 0xB1D8709A over all taps (block sizes in table order, grid height outer, grid width inner,
    /// texel y then x; 6 bytes each), 55,164 entries; jX < gw, jY < gh and the zero-weight rule for the last row /
    /// column.
    #[test]
    fn tap_table_crc_and_bounds() {
        let mut bytes = Vec::new();
        let mut n = 0;
        for [bw, bh] in G_ASTC_BLOCK_SIZES {
            let (bw, bh) = (u32::from(bw), u32::from(bh));
            for gh in 2..=bh {
                for gw in 2..=bw {
                    let mut t = vec![WeightedSample::default(); (bw * bh) as usize];
                    compute_upsample_weights_quiet(bw as i32, bh as i32, gw as i32, gh as i32, &mut t).unwrap();
                    for s in &t {
                        let [[w00, w01], [w10, w11]] = s.weights;
                        assert_eq!(u32::from(w00) + u32::from(w01) + u32::from(w10) + u32::from(w11), 16);
                        assert!(u32::from(s.src_x) < gw && u32::from(s.src_y) < gh);
                        if u32::from(s.src_x) + 1 == gw {
                            assert!(w01 == 0 && w11 == 0);
                        }
                        if u32::from(s.src_y) + 1 == gh {
                            assert!(w10 == 0 && w11 == 0);
                        }
                        bytes.extend([s.src_x, s.src_y, w00, w01, w10, w11]);
                        n += 1;
                    }
                }
            }
        }
        assert_eq!(n, 55_164);
        assert_eq!(crc32(&bytes), 0xB1D8_709A);
    }

    #[test]
    fn xuastc_upsampler_equals_reference() {
        let mut rng = Rng::new(9);
        for [bw, bh] in G_ASTC_BLOCK_SIZES {
            let (bw, bh) = (u32::from(bw), u32::from(bh));
            for gh in 2..=bh {
                for gw in 2..=bw {
                    let src0: Vec<u8> = (0..gw * gh).map(|_| rng.below(65) as u8).collect();
                    let src1: Vec<u8> = (0..gw * gh).map(|_| rng.below(65) as u8).collect();
                    let (mut a0, mut a1) = (vec![0u8; 144], vec![0u8; 144]);
                    upsample_weight_grid_quiet(bw, bh, gw, gh, &src0, &mut a0).unwrap();
                    upsample_weight_grid_quiet(bw, bh, gw, gh, &src1, &mut a1).unwrap();
                    if gw == bw && gh == bh {
                        assert_eq!(&a0[..(bw * bh) as usize], &src0[..]);
                        assert_eq!(
                            upsample_weight_grid_xuastc_ldr_quiet(bw, bh, gw, gh, &src0, &mut [0; 144], None, None),
                            Err(AstcError::InvalidGrid)
                        );
                        continue;
                    }
                    let (mut b0, mut b1) = (vec![0u8; 144], vec![0u8; 144]);
                    upsample_weight_grid_xuastc_ldr_quiet(bw, bh, gw, gh, &src0, &mut b0, Some(&src1), Some(&mut b1))
                        .unwrap();
                    assert_eq!(a0, b0);
                    assert_eq!(a1, b1);
                    assert!(a0.iter().all(|&w| w <= 64));
                }
            }
        }
    }

    #[test]
    fn contract_errors() {
        let mut t = [WeightedSample::default(); 144];
        assert_eq!(compute_upsample_weights_quiet(1, 4, 2, 2, &mut t), Err(AstcError::InvalidBlockSize));
        assert_eq!(compute_upsample_weights_quiet(13, 4, 2, 2, &mut t), Err(AstcError::InvalidBlockSize));
        assert_eq!(compute_upsample_weights_quiet(4, 4, 1, 2, &mut t), Err(AstcError::InvalidGrid));
        assert_eq!(compute_upsample_weights_quiet(4, 4, 5, 2, &mut t), Err(AstcError::InvalidGrid));
        assert_eq!(compute_upsample_weights_quiet(4, 4, 2, 2, &mut t[..15]), Err(AstcError::BufferTooSmall));
        assert_eq!(upsample_weight_grid_quiet(4, 4, 2, 2, &[0; 3], &mut [0; 16]), Err(AstcError::BufferTooSmall));
        assert_eq!(upsample_weight_grid_quiet(4, 4, 2, 2, &[0; 4], &mut [0; 15]), Err(AstcError::BufferTooSmall));
        assert_eq!(
            upsample_weight_grid_xuastc_ldr_quiet(4, 4, 2, 2, &[0; 4], &mut [0; 16], None, Some(&mut [0; 16])),
            Err(AstcError::BufferTooSmall)
        );
    }
}
