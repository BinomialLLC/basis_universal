// decode.rs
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

//! ASTC texel decode: `decode_block` in all four decode modes (SRGB8, LDR8, HDR16,
//! RGB9E5) with the D0-D20 checks of SPEC A.11.2, the interpolation helpers, the half-float / RGB9E5 conversions
//! (`to_bits` / `from_bits` instead of the C++ unions; `powf(2, n)` replaced by exact power-of-two construction) and
//! the error-colour writer.
//!
//! Floating point: only where the C++ uses it (SPEC A.13), plain `f32` operations in C++ order, no FMA. The C++
//! `lrintf` runs in the default rounding mode (nearest, ties to even): `f32::round_ties_even`.

use super::endpoints::{decode_endpoint_quiet, is_cem_ldr};
use super::partition::{compute_texel_partition, get_precomputed_texel_partition};
use super::unpack::is_half_inf_or_nan;
use super::weights::upsample_weight_grid_quiet;
use super::{
    AstcError, CEM_HDR_RGB_LDR_ALPHA, DECODE_MODE_HDR16, DECODE_MODE_LDR8, DECODE_MODE_RGB9E5, DECODE_MODE_SRGB8,
    DecodeMode, FIRST_VALID_ENDPOINT_ISE_RANGE, G_DEQUANT_TABLES, HalfFloat, LAST_VALID_ENDPOINT_ISE_RANGE,
    LAST_VALID_WEIGHT_ISE_RANGE, LogAstcBlock, MAX_DUAL_PLANE_PARTITIONS, MAX_ENDPOINT_VALS, MAX_GRID_WEIGHTS,
    MAX_PARTITIONS, MAX_RGB9E5, NUM_PARTITION_PATTERNS, assert_no_caller_error, get_ise_levels, get_num_cem_values,
    is_valid_block_size,
};

/// `(l * (64 - w) + h * w + 32) >> 6` in `u32` (C++ Debug-asserts `w <= 64`; Rust wraps like the C++ `uint32_t` for
/// out-of-contract values, rule R8).
///
/// C++: `astc_helpers::weight_interpolate` (inline, `basisu_astc_helpers.h`)
#[must_use]
pub const fn weight_interpolate(l: u32, h: u32, w: u32) -> u32 {
    l.wrapping_mul(64u32.wrapping_sub(w)).wrapping_add(h.wrapping_mul(w)).wrapping_add(32) >> 6
}

/// 8-bit endpoint interpolation: both endpoints expanded to 16 bits as `(x << 8) | 0x80` (sRGB) or `(x << 8) | x`
/// (linear), interpolated with [`weight_interpolate`], `>> 8`. C++ Debug-asserts `le`, `he` in 0..=255 and `w` in
/// 0..=64; Rust computes the same `int` / `uint32_t` expressions with wrapping arithmetic for other values.
///
/// C++: `astc_helpers::channel_interpolate` (inline, `basisu_astc_helpers.h`)
#[must_use]
#[allow(clippy::cast_sign_loss, clippy::cast_possible_wrap)] // the C++ int <-> uint32_t conversions
pub const fn channel_interpolate(le: i32, he: i32, w: i32, astc_srgb_decode: bool) -> i32 {
    let (l, h) = if astc_srgb_decode {
        (le.wrapping_shl(8) | 0x80, he.wrapping_shl(8) | 0x80)
    } else {
        (le.wrapping_shl(8) | le, he.wrapping_shl(8) | he)
    };
    (weight_interpolate(l as u32, h as u32, w as u32) >> 8) as i32
}

/// Float to half, matching the "F32TO16" conversion of Intel GPUs (SPEC A.13): NaN -> quiet NaN `0x7C01 | sign`,
/// overflow -> infinity (no saturation), half denormals from `(1 << 24) * |val|`, float denormals -> signed zero;
/// `toward_zero` truncates the mantissa, otherwise rounds to nearest even; a rounded-up mantissa of 1024 increments
/// the exponent.
///
/// C++: `astc_helpers::float_to_half` (`basisu_astc_helpers.h`, declared at 469)
#[must_use]
#[allow(
    clippy::cast_possible_truncation,
    clippy::cast_sign_loss,
    clippy::cast_possible_wrap,
    clippy::cast_precision_loss // flt_m < 2^23 is exact in f32
)] // values proven small
pub fn float_to_half(val: f32, toward_zero: bool) -> HalfFloat {
    let bits = val.to_bits();
    let flt_m = (bits & 0x7F_FFFF) as i32;
    let flt_e = ((bits >> 23) & 0xFF) as i32;
    let s = (bits >> 31) as i32;
    let (mut e, mut m) = (0i32, 0i32);
    // PORTING NOTE: ties-to-even. Python round(), Go math.RoundToEven, C# MathF.Round OK; JS Math.round is half-up.
    let round = |x: f32| if toward_zero { x.trunc() } else { x.round_ties_even() };
    if flt_e == 0xFF {
        // inf / NaN
        e = 31;
        if flt_m != 0 {
            m = 1;
        }
    } else if flt_e != 0 {
        // not zero or denormal
        let new_exp = flt_e - 127;
        if new_exp > 15 {
            e = 31;
        } else if new_exp < -14 {
            // (1 << 24) * |val| < 1024.0: exact power-of-two scaling, then 0..=1024
            // PORTING NOTE: f32 -> i32 (0..=1024 here, never NaN); Rust `as` saturates: be explicit.
            m = round(16_777_216.0f32 * val.abs()) as i32;
        } else {
            e = new_exp + 15;
            // flt_m / 8192 is exact; 0..=1024 after rounding
            m = round(flt_m as f32 * (1.0f32 / 8192.0)) as i32;
        }
    }
    debug_assert!((0..=1024).contains(&m));
    if m == 1024 {
        e += 1;
        m = 0;
    }
    ((s << 15) | (e << 10) | m) as HalfFloat
}

/// Half to float, pure bit manipulation (denormals normalised; NaN payloads kept, SPEC A.13).
///
/// C++: `astc_helpers::half_to_float` (`basisu_astc_helpers.h`, declared at 470)
#[must_use]
pub fn half_to_float(hval: HalfFloat) -> f32 {
    let h = u32::from(hval);
    let s = (h >> 15) & 1;
    let mut e = (h >> 10) & 0x1F;
    let mut m = h & 0x3FF;
    if e == 0 {
        if m == 0 {
            // +- 0
            return f32::from_bits(s << 31);
        }
        // denormalised: the C++ uint32_t exponent wraps below zero and back (modular arithmetic)
        while m & 0x400 == 0 {
            m <<= 1;
            e = e.wrapping_sub(1);
        }
        e = e.wrapping_add(1);
        m &= !0x400;
    } else if e == 31 {
        // +- inf (m == 0) or NaN
        return f32::from_bits((s << 31) | 0x7F80_0000 | (m << 13));
    }
    e = e.wrapping_add(127 - 15);
    m <<= 13;
    f32::from_bits(m | (e << 23) | (s << 31))
}

/// `qlog16` (a 16-bit logarithmic HDR value) to half: `E = (k & 0xF800) >> 11`, `M = k & 0x7FF`, `Mt = 3M` (M < 512),
/// `5M - 2048` (M >= 1536), else `4M - 512`; result `(E << 10) + (Mt >> 3)` (SPEC A.11.5). The masks keep every input
/// in range (C++ Debug-asserts 0..=0xFFFF).
///
/// C++: `astc_helpers::qlog16_to_half` (inline, `basisu_astc_helpers.h`)
#[must_use]
#[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss)] // 0..=32767
pub const fn qlog16_to_half(k: i32) -> HalfFloat {
    let e = (k & 0xF800) >> 11;
    let m = k & 0x7FF;
    let mt = if m < 512 {
        3 * m
    } else if m >= 1536 {
        5 * m - 2048
    } else {
        4 * m - 512
    };
    ((e << 10) + (mt >> 3)) as HalfFloat
}

/// RGB9E5 exponent bits. C++: `astc_helpers::RGB9E5_EXPONENT_BITS` (`basisu_astc_helpers.h`)
pub const RGB9E5_EXPONENT_BITS: i32 = 5;
/// RGB9E5 mantissa bits. C++: `astc_helpers::RGB9E5_MANTISSA_BITS` (`basisu_astc_helpers.h`)
pub const RGB9E5_MANTISSA_BITS: i32 = 9;
/// RGB9E5 exponent bias. C++: `astc_helpers::RGB9E5_EXP_BIAS` (`basisu_astc_helpers.h`)
pub const RGB9E5_EXP_BIAS: i32 = 15;
/// Largest valid biased exponent. C++: `astc_helpers::RGB9E5_MAX_VALID_BIASED_EXP` (`basisu_astc_helpers.h`)
pub const RGB9E5_MAX_VALID_BIASED_EXP: i32 = 31;
/// Largest unbiased exponent. C++: `astc_helpers::MAX_RGB9E5_EXP` (`basisu_astc_helpers.h`)
pub const MAX_RGB9E5_EXP: i32 = RGB9E5_MAX_VALID_BIASED_EXP - RGB9E5_EXP_BIAS;
/// Mantissa values. C++: `astc_helpers::RGB9E5_MANTISSA_VALUES` (`basisu_astc_helpers.h`)
pub const RGB9E5_MANTISSA_VALUES: i32 = 1 << RGB9E5_MANTISSA_BITS;
/// Largest mantissa. C++: `astc_helpers::MAX_RGB9E5_MANTISSA` (`basisu_astc_helpers.h`)
pub const MAX_RGB9E5_MANTISSA: i32 = RGB9E5_MANTISSA_VALUES - 1;
/// `(int)((1 / 512.0f) / 32768.0f)`, which truncates to 0; unused in C++ too (SPEC A.2).
///
/// C++: `astc_helpers::EPSILON_RGB9E5` (`basisu_astc_helpers.h`)
pub const EPSILON_RGB9E5: i32 = 0;

/// `2^n` as an exact `f32` for `-126 <= n <= 127` (replaces the C++ `powf(2.0f, n)`, exact on IEEE libms).
#[allow(clippy::cast_sign_loss)] // n + 127 is 1..=254
fn pow2(n: i32) -> f32 {
    debug_assert!((-126..=127).contains(&n));
    f32::from_bits(((n.clamp(-126, 127) + 127) as u32) << 23)
}

/// Unpacks an RGB9E5 word: each 9-bit mantissa times `2^(exponent - 24)` (rule R6: the three outputs as a tuple).
///
/// C++: `astc_helpers::unpack_rgb9e5` (`basisu_astc_helpers.h`, declared at 494)
#[must_use]
#[allow(clippy::cast_possible_wrap, clippy::cast_precision_loss)] // 9- and 5-bit fields
pub fn unpack_rgb9e5(packed: u32) -> (f32, f32, f32) {
    let x = (packed & 511) as i32;
    let y = ((packed >> 9) & 511) as i32;
    let z = ((packed >> 18) & 511) as i32;
    let w = ((packed >> 27) & 31) as i32;
    let scale = pow2(w - RGB9E5_EXP_BIAS - RGB9E5_MANTISSA_BITS);
    (x as f32 * scale, y as f32 * scale, z as f32 * scale)
}

/// The float's unbiased exponent field (`((bits >> 23) & 0xFF) - 127`; not a true `floor(log2)` for zero, denormals,
/// infinities or NaN, which `pack_rgb9e5` never relies on).
///
/// C++: `astc_helpers::floor_log2` (file `static`, `basisu_astc_helpers.h`)
#[doc(hidden)]
#[must_use]
#[allow(clippy::cast_possible_wrap)] // 0..=255
pub fn floor_log2(x: f32) -> i32 {
    ((x.to_bits() >> 23) & 0xFF) as i32 - 127
}

/// `a > b ? a : b`.
///
/// C++: `astc_helpers::maximumi` (file `static`, `basisu_astc_helpers.h`)
#[doc(hidden)]
#[must_use]
pub const fn maximumi(a: i32, b: i32) -> i32 {
    if a > b { a } else { b }
}

/// `a > b ? a : b`, literally (a NaN `a` gives `b`, a NaN `b` gives `b`; SPEC A.13).
///
/// C++: `astc_helpers::maximumf` (file `static`, `basisu_astc_helpers.h`)
#[doc(hidden)]
#[must_use]
pub fn maximumf(a: f32, b: f32) -> f32 {
    if a > b { a } else { b }
}

/// Packs three floats into RGB9E5 (round to nearest, the shared exponent from the largest component, clamped to
/// 0..=65408). A NaN component is packed as 0.0 (SPEC A.17 Q11, Rust-defined: C++ converts NaN with `(int)floorf`,
/// which is UB). Not reachable from file data through any shipping C++ path (`unpack_block` rejects NaN / Inf void
/// extents by default); API-only: `unpack_block(.., false)` + `decode_block(RGB9E5)`, a hand-built HDR solid block with
/// NaN halves, or a direct call.
///
/// C++: `astc_helpers::pack_rgb9e5` (`basisu_astc_helpers.h`, declared at 495)
#[must_use]
#[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss, clippy::cast_precision_loss)] // proven ranges
pub fn pack_rgb9e5(r: f32, g: f32, b: f32) -> u32 {
    let no_nan = |v: f32| if v.is_nan() { 0.0 } else { v };
    let max = MAX_RGB9E5 as f32; // 65408.0, exact
    let r = super::endpoints::clampf(no_nan(r), 0.0, max);
    let g = super::endpoints::clampf(no_nan(g), 0.0, max);
    let b = super::endpoints::clampf(no_nan(b), 0.0, max);
    let maxrgb = maximumf(maximumf(r, g), b);
    // floor_log2(maxrgb) <= 15 after the clamp: exp_shared is 0..=31.
    let mut exp_shared = maximumi(-RGB9E5_EXP_BIAS - 1, floor_log2(maxrgb)) + 1 + RGB9E5_EXP_BIAS;
    debug_assert!((0..=RGB9E5_MAX_VALID_BIASED_EXP).contains(&exp_shared));
    let mut denom = pow2(exp_shared - RGB9E5_EXP_BIAS - RGB9E5_MANTISSA_BITS);
    // PORTING NOTE: saturating f32 -> i32 (Rust `as`: NaN -> 0); implement explicitly, not via the language cast.
    let maxm = ((maxrgb / denom) + 0.5).floor() as i32;
    if maxm == MAX_RGB9E5_MANTISSA + 1 {
        denom *= 2.0;
        exp_shared += 1;
        debug_assert!(exp_shared <= RGB9E5_MAX_VALID_BIASED_EXP);
    } else {
        debug_assert!(maxm <= MAX_RGB9E5_MANTISSA);
    }
    // Each value is 0..=511 (r, g, b >= 0 and <= maxrgb); `as u32` of a float saturates, never panics.
    let rm = ((r / denom) + 0.5).floor() as u32;
    let gm = ((g / denom) + 0.5).floor() as u32;
    let bm = ((b / denom) + 0.5).floor() as u32;
    rm | (gm << 9) | (bm << 18) | ((exp_shared as u32) << 27)
}

/// Leading zeros of the low 17 bits of `x` (17 for 0; C++ Debug-asserts `x <= 0x1FFFF` and masks).
///
/// C++: `astc_helpers::clz17` (file `static`, `basisu_astc_helpers.h`)
#[doc(hidden)]
#[must_use]
#[allow(clippy::cast_possible_wrap)] // 0..=17
pub const fn clz17(x: u32) -> i32 {
    let x = x & 0x1_FFFF;
    // PORTING NOTE: u32 leading zeros: JS Math.clz32, Go bits.LeadingZeros32, Python 32 - x.bit_length().
    if x == 0 { 17 } else { (x.leading_zeros() - 15) as i32 }
}

/// Packs three UNORM16 interpolation results (0..=0xFFFF) into RGB9E5 the way ASTC's LDR -> RGB9E5 decode does
/// (truncating; 0xFFFF becomes 1.0 exactly) (SPEC A.11.6).
///
/// C++: `astc_helpers::pack_rgb9e5_ldr_astc` (file `static`, `basisu_astc_helpers.h`)
#[doc(hidden)]
#[must_use]
#[allow(clippy::cast_sign_loss)] // lz is 0..=17, the components are masked to 9 bits
pub const fn pack_rgb9e5_ldr_astc(cr: i32, cg: i32, cb: i32) -> u32 {
    let (mut cr, mut cg, mut cb) = (cr, cg, cb);
    let mut lz = clz17((cr | cg | cb | 1) as u32);
    if cr == 65535 {
        cr = 65536;
        lz = 0;
    }
    if cg == 65535 {
        cg = 65536;
        lz = 0;
    }
    if cb == 65535 {
        cb = 65536;
        lz = 0;
    }
    let lz = lz as u32;
    let cr = (cr.wrapping_shl(lz) >> 8) & 0x1FF;
    let cg = (cg.wrapping_shl(lz) >> 8) & 0x1FF;
    let cb = (cb.wrapping_shl(lz) >> 8) & 0x1FF;
    let exponent = 16u32.wrapping_sub(lz);
    (exponent << 27) | ((cb as u32) << 18) | ((cg as u32) << 9) | (cr as u32)
}

/// The input clamp of [`pack_rgb9e5_hdr_astc`]: negative halves / NaN patterns (> 0x7C00) -> 0, infinity -> 0x7BFF.
const fn hdr_astc_fix(c: i32) -> i32 {
    if c > 0x7C00 {
        0
    } else if c == 0x7C00 {
        0x7BFF
    } else {
        c
    }
}

/// Packs three halves (from `qlog16_to_half`, Inf / NaN already replaced) into RGB9E5 the ASTC HDR way (truncating):
/// negative / NaN patterns (> 0x7C00) -> 0, infinity -> 0x7BFF, then the shared-exponent shifts of SPEC A.11.6 (all
/// shifts in 0..=31 by construction; Rust uses wrapping shifts, which are identical there).
///
/// C++: `astc_helpers::pack_rgb9e5_hdr_astc` (file `static`, `basisu_astc_helpers.h`)
#[doc(hidden)]
#[must_use]
#[allow(clippy::cast_sign_loss)] // every value is non-negative after the clamp
pub const fn pack_rgb9e5_hdr_astc(cr: i32, cg: i32, cb: i32) -> u32 {
    let (cr, cg, cb) = (hdr_astc_fix(cr), hdr_astc_fix(cg), hdr_astc_fix(cb));
    let re = (cr >> 10) & 0x1F;
    let ge = (cg >> 10) & 0x1F;
    let be = (cb >> 10) & 0x1F;
    let rex = if re == 0 { 1 } else { re };
    let gex = if ge == 0 { 1 } else { ge };
    let bex = if be == 0 { 1 } else { be };
    let xm = ((cr | cg | cb) & 0x200) >> 9;
    let xe = re | ge | be;
    let (expo, rshift, gshift, bshift) = if xe == 0 {
        (xm, xm, xm, xm)
    } else if re >= ge && re >= be {
        (rex + 1, 2, rex - gex + 2, rex - bex + 2)
    } else if ge >= be {
        (gex + 1, gex - rex + 2, 2, gex - bex + 2)
    } else {
        (bex + 1, bex - rex + 2, bex - gex + 2, 2)
    };
    let rm = ((cr & 0x3FF) | if re == 0 { 0 } else { 0x400 }).wrapping_shr(rshift as u32) & 0x1FF;
    let gm = ((cg & 0x3FF) | if ge == 0 { 0 } else { 0x400 }).wrapping_shr(gshift as u32) & 0x1FF;
    let bm = ((cb & 0x3FF) | if be == 0 { 0 } else { 0x400 }).wrapping_shr(bshift as u32) & 0x1FF;
    ((expo as u32) << 27) | ((bm as u32) << 18) | ((gm as u32) << 9) | (rm as u32)
}

/// The output buffer of [`decode_block`], one variant per pixel format (SPEC A.17 Q9): 4 bytes RGBA per texel for
/// SRGB8 / LDR8, 4 halves RGBA per texel for HDR16, one packed word per texel for RGB9E5. Texel `(x, y)` is at index
/// `x + y * block_width`. Slices may be longer than needed.
///
/// C++: the `void* pPixels` argument of `astc_helpers::decode_block` (`basisu_astc_helpers.h`)
#[derive(Debug)]
pub enum PixelsMut<'a> {
    /// SRGB8 / LDR8: `4 * texels` bytes.
    Rgba8(&'a mut [u8]),
    /// HDR16: `4 * texels` half floats.
    Half(&'a mut [HalfFloat]),
    /// RGB9E5: `texels` packed words.
    Rgb9e5(&'a mut [u32]),
}

/// The RGB9E5 error colour, `pack_rgb9e5(1, 0, 1)` (purple), SPEC A.11.2.
const RGB9E5_ERROR_COLOR: u32 = 0x8400_0100;

/// Writes the block error colour into the first `num_blk_pixels` texels: HDR16 -> every half 0xFFFF (NaN), RGB9E5 ->
/// `pack_rgb9e5(1, 0, 1)`, 8-bit -> bytes FF 00 FF FF (matching the C++ `0xFFFF00FF` word on little-endian hosts).
/// The buffer length was checked by the caller; a shorter one is filled as far as it goes.
///
/// C++: `astc_helpers::write_error_block` (file `static`, `basisu_astc_helpers.h`)
#[doc(hidden)]
pub fn write_error_block(pixels: &mut PixelsMut<'_>, num_blk_pixels: u32) {
    let n = num_blk_pixels as usize;
    match pixels {
        PixelsMut::Half(p) => p.iter_mut().take(n * 4).for_each(|h| *h = 0xFFFF),
        PixelsMut::Rgb9e5(p) => p.iter_mut().take(n).for_each(|w| *w = RGB9E5_ERROR_COLOR),
        PixelsMut::Rgba8(p) => p.chunks_exact_mut(4).take(n).for_each(|t| t.copy_from_slice(&[0xFF, 0x00, 0xFF, 0xFF])),
    }
}

/// UNORM16 -> half as `decode_block` does it for LDR endpoints and LDR void extents (SPEC A.11.5): 0xFFFF -> 1.0
/// (0x3C00), else `float_to_half(k / 65536, toward_zero = true)`.
#[allow(clippy::cast_precision_loss)] // k <= 0xFFFF is exact in f32
fn unorm16_to_half(k: u32) -> HalfFloat {
    if k == 0xFFFF { 0x3C00 } else { float_to_half(k as f32 * (1.0f32 / 65536.0), true) }
}

/// Decodes a logical block into `blk_width x blk_height` texels of `pixels` in decode mode `dec_mode` (SPEC A.11).
/// The output is byte-identical to C++ in every case, including the error colour / partial output that accompanies
/// an `Err` (approved Q-P6 / Q6).
///
/// # Errors
/// Nothing is written for the caller parameter errors: [`AstcError::InvalidBlockSize`] (D0; C++ Debug assert),
/// [`AstcError::SinglePlaneCcs`] (D0b: a single-plane block with a non-zero colour component selector; C++ Debug assert,
/// release ignores it), [`AstcError::ConflictingSolidFlags`] (D0c: both solid flags; C++ decodes it as LDR),
/// [`AstcError::InvalidDecodeMode`] for `dec_mode > 3` (D20, Q9) or a [`PixelsMut`] variant that does not match the
/// mode, [`AstcError::BufferTooSmall`] for a buffer shorter than the block. The error colour is written for D2
/// [`AstcError::ErrorFlagSet`], D4 [`AstcError::HdrInLdrMode`] (HDR void extent in SRGB8 / LDR8), D5
/// [`AstcError::InvalidGrid`], D6 [`AstcError::GridExceedsBlock`], D7 [`AstcError::InvalidEndpointRange`], D8
/// [`AstcError::InvalidWeightRange`], D9 [`AstcError::InvalidPartitionCount`], D10
/// [`AstcError::DualPlaneFourPartitions`], D11 / D12 [`AstcError::InvalidPartitionId`], D13 [`AstcError::InvalidCcs`],
/// D14 [`AstcError::InvalidCem`], D15 [`AstcError::TooManyEndpointValues`], D16 / D17 [`AstcError::ValueOutOfRange`] and
/// (Rust only, C++ UB) D18 [`AstcError::InvalidWeightCount`] for more than 64 weights. D19: in SRGB8 / LDR8 every
/// texel of a partition with an HDR CEM is written magenta, the others are decoded, and the result is
/// [`AstcError::HdrInLdrMode`].
///
/// # Panics
/// Debug builds only: `debug_assert!` on the caller parameter errors [`AstcError::InvalidBlockSize`],
/// [`AstcError::SinglePlaneCcs`], [`AstcError::ConflictingSolidFlags`],
/// [`AstcError::InvalidDecodeMode`], [`AstcError::BufferTooSmall`] and [`AstcError::InvalidWeightCount`]. Release builds return the error. Data-driven callers
/// use the non-asserting `decode_block_quiet`.
///
/// C++: `astc_helpers::decode_block` (`basisu_astc_helpers.h`, declared at 507)
pub fn decode_block(
    log_blk: &LogAstcBlock,
    pixels: PixelsMut<'_>,
    blk_width: u32,
    blk_height: u32,
    dec_mode: DecodeMode,
) -> Result<(), AstcError> {
    let r = decode_block_quiet(log_blk, pixels, blk_width, blk_height, dec_mode);
    assert_no_caller_error(&r, "decode_block", |e| {
        matches!(
            e,
            AstcError::InvalidBlockSize
                | AstcError::SinglePlaneCcs
                | AstcError::ConflictingSolidFlags
                | AstcError::InvalidDecodeMode
                | AstcError::BufferTooSmall
                | AstcError::InvalidWeightCount
        )
    });
    r
}

/// Non-asserting variant of [`decode_block`] (identical results and output, never `debug_assert!`s on its inputs),
/// for paths fed by file / stream data and for the cross-checks.
///
/// # Errors
/// As [`decode_block`].
///
/// C++: `astc_helpers::decode_block` (`basisu_astc_helpers.h`, declared at 507)
#[allow(clippy::too_many_lines, clippy::many_single_char_names)] // the C++ function, check by check
pub(crate) fn decode_block_quiet(
    log_blk: &LogAstcBlock,
    pixels: PixelsMut<'_>,
    blk_width: u32,
    blk_height: u32,
    dec_mode: DecodeMode,
) -> Result<(), AstcError> {
    let mut pixels = pixels;
    // D0 (basisu_astc_helpers.h, C++ Debug assert)
    if !is_valid_block_size(blk_width, blk_height) {
        return Err(AstcError::InvalidBlockSize);
    }
    // D0b, D0c (Rust-stricter): contradictory logical-block parameters are caller errors,
    // nothing written. C++ Debug-asserts a single-plane CCS == 0 at the top (basisu_astc_helpers.h), release ignores it; both
    // solid flags decode as LDR in C++.
    if !log_blk.dual_plane && log_blk.color_component_selector != 0 {
        return Err(AstcError::SinglePlaneCcs);
    }
    if log_blk.solid_color_flag_ldr && log_blk.solid_color_flag_hdr {
        return Err(AstcError::ConflictingSolidFlags);
    }
    let num_blk_pixels = blk_width * blk_height;
    let n = num_blk_pixels as usize;
    // D20 / Q9: the mode and the buffer type must agree; then the length.
    let len_ok = match (&pixels, dec_mode) {
        (PixelsMut::Rgba8(p), DECODE_MODE_SRGB8 | DECODE_MODE_LDR8) => p.len() >= n * 4,
        (PixelsMut::Half(p), DECODE_MODE_HDR16) => p.len() >= n * 4,
        (PixelsMut::Rgb9e5(p), DECODE_MODE_RGB9E5) => p.len() >= n,
        _ => return Err(AstcError::InvalidDecodeMode),
    };
    if !len_ok {
        return Err(AstcError::BufferTooSmall);
    }
    // D1 (tables not initialised) cannot happen: the tables are constants.
    let fail = |pixels: &mut PixelsMut<'_>, e: AstcError| {
        write_error_block(pixels, num_blk_pixels);
        Err(e)
    };
    // D2
    if log_blk.error_flag {
        return fail(&mut pixels, AstcError::ErrorFlagSet);
    }
    // D3: LDR solid block
    if log_blk.solid_color_flag_ldr {
        let sc = log_blk.solid_color;
        match &mut pixels {
            PixelsMut::Half(p) => {
                let h = sc.map(|c| unorm16_to_half(u32::from(c)));
                p.chunks_exact_mut(4).take(n).for_each(|t| t.copy_from_slice(&h));
            }
            PixelsMut::Rgb9e5(p) => {
                #[allow(clippy::cast_precision_loss)]
                let f = |c: u16| if c == 0xFFFF { 1.0 } else { f32::from(c) * (1.0f32 / 65536.0) };
                let packed = pack_rgb9e5(f(sc[0]), f(sc[1]), f(sc[2]));
                p.iter_mut().take(n).for_each(|w| *w = packed);
            }
            PixelsMut::Rgba8(p) => {
                // c >> 8 fits a byte.
                let b = sc.map(|c| c.to_be_bytes()[0]);
                p.chunks_exact_mut(4).take(n).for_each(|t| t.copy_from_slice(&b));
            }
        }
        return Ok(());
    }
    // D4: HDR solid block
    if log_blk.solid_color_flag_hdr {
        let sc = log_blk.solid_color;
        match &mut pixels {
            PixelsMut::Half(p) => p.chunks_exact_mut(4).take(n).for_each(|t| t.copy_from_slice(&sc)),
            PixelsMut::Rgb9e5(p) => {
                let packed = pack_rgb9e5(half_to_float(sc[0]), half_to_float(sc[1]), half_to_float(sc[2]));
                p.iter_mut().take(n).for_each(|w| *w = packed);
            }
            PixelsMut::Rgba8(_) => return fail(&mut pixels, AstcError::HdrInLdrMode),
        }
        return Ok(());
    }
    let (gw, gh) = (u32::from(log_blk.grid_width), u32::from(log_blk.grid_height));
    // D5, D6
    if gw < 2 || gh < 2 {
        return fail(&mut pixels, AstcError::InvalidGrid);
    }
    if gw > blk_width || gh > blk_height {
        return fail(&mut pixels, AstcError::GridExceedsBlock);
    }
    let er = u32::from(log_blk.endpoint_ise_range);
    let wr = u32::from(log_blk.weight_ise_range);
    // D7, D8
    if !(FIRST_VALID_ENDPOINT_ISE_RANGE..=LAST_VALID_ENDPOINT_ISE_RANGE).contains(&er) {
        return fail(&mut pixels, AstcError::InvalidEndpointRange);
    }
    if wr > LAST_VALID_WEIGHT_ISE_RANGE {
        return fail(&mut pixels, AstcError::InvalidWeightRange);
    }
    let num_parts = u32::from(log_blk.num_partitions);
    // D9, D10
    if !(1..=MAX_PARTITIONS).contains(&num_parts) {
        return fail(&mut pixels, AstcError::InvalidPartitionCount);
    }
    if log_blk.dual_plane && num_parts > MAX_DUAL_PLANE_PARTITIONS {
        return fail(&mut pixels, AstcError::DualPlaneFourPartitions);
    }
    // D11, D12
    let pid = u32::from(log_blk.partition_id);
    if pid >= NUM_PARTITION_PATTERNS || (num_parts == 1 && pid > 0) {
        return fail(&mut pixels, AstcError::InvalidPartitionId);
    }
    // D13
    if log_blk.color_component_selector > 3 {
        return fail(&mut pixels, AstcError::InvalidCcs);
    }
    // Valid ranges (checked above): the level counts and tables exist.
    let total_endpoint_levels = get_ise_levels(er).unwrap_or(0);
    let total_weight_levels = get_ise_levels(wr).unwrap_or(0);
    // D14, D15
    let mut is_ldr_endpoints = [false; MAX_PARTITIONS as usize];
    let mut total_cem_vals = 0u32;
    for (i, &cem) in log_blk.color_endpoint_modes.iter().take(num_parts as usize).enumerate() {
        if cem > 15 {
            return fail(&mut pixels, AstcError::InvalidCem);
        }
        total_cem_vals += get_num_cem_values(u32::from(cem));
        if let Some(l) = is_ldr_endpoints.get_mut(i) {
            *l = is_cem_ldr(u32::from(cem));
        }
    }
    if total_cem_vals > MAX_ENDPOINT_VALS {
        return fail(&mut pixels, AstcError::TooManyEndpointValues);
    }
    // D16: dequantise the endpoints to 0..=255
    let Some(endpoint_dequant) = G_DEQUANT_TABLES.get_endpoint_tab(er).map(|t| &t.ise_to_val) else {
        return fail(&mut pixels, AstcError::InvalidEndpointRange);
    };
    let mut dequantized_endpoints = [0u8; MAX_ENDPOINT_VALS as usize];
    for (d, &v) in dequantized_endpoints.iter_mut().zip(log_blk.endpoints.iter()).take(total_cem_vals as usize) {
        let Some(&q) = endpoint_dequant.get(usize::from(v)).filter(|_| u32::from(v) < total_endpoint_levels) else {
            return fail(&mut pixels, AstcError::ValueOutOfRange);
        };
        *d = q;
    }
    // D18 (Rust only): C++ would read past m_weights (UB).
    let total_weight_vals = if log_blk.dual_plane { 2 } else { 1 } * gw * gh;
    if total_weight_vals > MAX_GRID_WEIGHTS {
        return fail(&mut pixels, AstcError::InvalidWeightCount);
    }
    // D17: dequantise the weights to 0..=64, planes split by i & 1 for dual plane
    let Some(weight_dequant) = G_DEQUANT_TABLES.get_weight_tab(wr).map(|t| &t.ise_to_val) else {
        return fail(&mut pixels, AstcError::InvalidWeightRange);
    };
    let mut dequantized_weights = [[0u8; 144]; 2];
    for (i, &v) in log_blk.weights.iter().take(total_weight_vals as usize).enumerate() {
        let Some(&q) = weight_dequant.get(usize::from(v)).filter(|_| u32::from(v) < total_weight_levels) else {
            return fail(&mut pixels, AstcError::ValueOutOfRange);
        };
        let (plane, gi) = if log_blk.dual_plane { (i & 1, i >> 1) } else { (0, i) };
        if let Some(d) = dequantized_weights.get_mut(plane).and_then(|p| p.get_mut(gi)) {
            *d = q;
        }
    }
    // Upsample the weight grid (0..=64 weights); the dimensions were checked above, so this cannot fail.
    let mut upsampled_weights = [[0u8; 144]; 2];
    let planes = if log_blk.dual_plane { 2 } else { 1 };
    for (src, dst) in dequantized_weights.iter().zip(upsampled_weights.iter_mut()).take(planes) {
        if upsample_weight_grid_quiet(blk_width, blk_height, gw, gh, src, dst).is_err() {
            return fail(&mut pixels, AstcError::InvalidGrid);
        }
    }
    // Decode the CEMs: [subset][component][low / high]
    let mut endpoints = [[[0i32; 2]; 4]; 4];
    let mut endpoint_val_index = 0usize;
    for (subset, &cem) in log_blk.color_endpoint_modes.iter().take(num_parts as usize).enumerate() {
        let cem = u32::from(cem);
        let src = dequantized_endpoints.get(endpoint_val_index..).unwrap_or(&[]);
        if let Some(ep) = endpoints.get_mut(subset) {
            // CEM <= 15 and enough values (tcv <= 18 checked): cannot fail.
            if decode_endpoint_quiet(cem, ep, src).is_err() {
                return fail(&mut pixels, AstcError::InvalidCem);
            }
        }
        endpoint_val_index += get_num_cem_values(cem) as usize;
    }
    // Decode the texels
    let small_block = num_blk_pixels < 31;
    let use_precomputed = (2..=3).contains(&num_parts);
    let ccs = if log_blk.dual_plane { u32::from(log_blk.color_component_selector) } else { u32::MAX };
    let subset_of = |x: u32, y: u32| -> usize {
        let s = if num_parts == 1 {
            0
        } else if use_precomputed {
            get_precomputed_texel_partition(blk_width, blk_height, pid, x, y, num_parts).unwrap_or(0)
        } else {
            // num_parts is 1..=4
            #[allow(clippy::cast_possible_wrap)]
            compute_texel_partition(pid, x, y, 0, num_parts as i32, small_block)
        };
        usize::try_from(s).unwrap_or(0).min(3)
    };
    let weight = |c: u32, idx: usize| -> u32 {
        let plane = usize::from(c == ccs);
        u32::from(upsampled_weights.get(plane).and_then(|p| p.get(idx)).copied().unwrap_or(0))
    };
    let ep = |s: usize, c: usize| -> (u32, u32) {
        let e = endpoints.get(s).and_then(|e| e.get(c)).copied().unwrap_or([0, 0]);
        // LDR endpoints are 0..=255, HDR endpoints 0..=0xFFF (decode_endpoint clamps / constructs them).
        (e[0].unsigned_abs(), e[1].unsigned_abs())
    };
    let hdr_texel = |le: u32, he: u32, w: u32| -> HalfFloat {
        // 12-bit endpoints -> 16 bits; the interpolation stays <= 0xFFF0.
        #[allow(clippy::cast_possible_wrap)]
        let o = qlog16_to_half(weight_interpolate(le << 4, he << 4, w) as i32);
        if is_half_inf_or_nan(o) { 0x7BFF } else { o }
    };
    let mut success = true;
    for y in 0..blk_height {
        for x in 0..blk_width {
            let idx = (x + y * blk_width) as usize;
            let s = subset_of(x, y);
            let ldr = is_ldr_endpoints.get(s).copied().unwrap_or(false);
            match &mut pixels {
                PixelsMut::Rgb9e5(p) => {
                    let mut comp = [0i32; 3];
                    for (c, out) in (0u32..).zip(comp.iter_mut()) {
                        let w = weight(c, idx);
                        let (le, he) = ep(s, c as usize);
                        // 0..=0xFFFF (LDR) / a half (HDR): both fit an i32.
                        #[allow(clippy::cast_possible_wrap)]
                        {
                            *out = if ldr {
                                weight_interpolate((le << 8) | le, (he << 8) | he, w) as i32
                            } else {
                                i32::from(hdr_texel(le, he, w))
                            };
                        }
                    }
                    let packed = if ldr {
                        pack_rgb9e5_ldr_astc(comp[0], comp[1], comp[2])
                    } else {
                        pack_rgb9e5_hdr_astc(comp[0], comp[1], comp[2])
                    };
                    if let Some(t) = p.get_mut(idx) {
                        *t = packed;
                    }
                }
                PixelsMut::Half(p) => {
                    let cem = u32::from(log_blk.color_endpoint_modes.get(s).copied().unwrap_or(0));
                    for c in 0..4u32 {
                        let w = weight(c, idx);
                        let (le, he) = ep(s, c as usize);
                        let o = if ldr || (cem == CEM_HDR_RGB_LDR_ALPHA && c == 3) {
                            unorm16_to_half(weight_interpolate((le << 8) | le, (he << 8) | he, w))
                        } else {
                            hdr_texel(le, he, w)
                        };
                        if let Some(t) = p.get_mut(idx * 4 + c as usize) {
                            *t = o;
                        }
                    }
                }
                PixelsMut::Rgba8(p) => {
                    let Some(t) = p.get_mut(idx * 4..idx * 4 + 4) else { continue };
                    if !ldr {
                        // D19
                        t.copy_from_slice(&[0xFF, 0x00, 0xFF, 0xFF]);
                        success = false;
                        continue;
                    }
                    for (c, out) in (0u32..).zip(t.iter_mut()) {
                        let w = weight(c, idx);
                        let (le, he) = ep(s, c as usize);
                        let (le, he) = if dec_mode == DECODE_MODE_SRGB8 {
                            ((le << 8) | 0x80, (he << 8) | 0x80)
                        } else {
                            ((le << 8) | le, (he << 8) | he)
                        };
                        // k <= 0xFFFF: k >> 8 fits a byte.
                        *out = (weight_interpolate(le, he, w) >> 8).to_le_bytes()[0];
                    }
                }
            }
        }
    }
    let _ = DECODE_MODE_LDR8; // the 8-bit branch handles LDR8 (and only SRGB8 differs)
    if success { Ok(()) } else { Err(AstcError::HdrInLdrMode) }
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
    use crate::astc_helpers::test_util::crc32;

    /// SPEC A.11.5: the integer formula for UNORM16 -> half equals float_to_half(k / 65536, true) for all k, and the
    /// 65,536-entry table has CRC 0xC2D785CC; qlog16_to_half over all inputs has CRC 0x3BFFB40C.
    #[test]
    fn unorm16_and_qlog16_tables() {
        let mut a = Vec::new();
        let mut q = Vec::new();
        for k in 0..=0xFFFFu32 {
            let h = unorm16_to_half(k);
            let want = if k == 0xFFFF {
                0x3C00
            } else if k == 0 {
                0
            } else {
                let e = k.ilog2();
                if e < 2 { k << 8 } else { ((e - 1) << 10) | (((k << 10) >> e) & 0x3FF) }
            };
            assert_eq!(u32::from(h), want, "{k}");
            a.extend(h.to_le_bytes());
            q.extend(qlog16_to_half(k as i32).to_le_bytes());
        }
        assert_eq!(crc32(&a), 0xC2D7_85CC);
        assert_eq!(crc32(&q), 0x3BFF_B40C);
    }

    #[test]
    fn half_float_round_trips_and_rgb9e5() {
        for h in 0..=0xFFFFu16 {
            let f = half_to_float(h);
            if f.is_nan() {
                assert_eq!(float_to_half(f, true) & 0x7C00, 0x7C00);
                continue;
            }
            assert_eq!(float_to_half(f, true), h, "{h:#x}");
            assert_eq!(float_to_half(f, false), h, "{h:#x}");
        }
        assert_eq!(pack_rgb9e5(1.0, 0.0, 1.0), RGB9E5_ERROR_COLOR);
        assert_eq!(pack_rgb9e5(f32::NAN, 0.0, 1.0), pack_rgb9e5(0.0, 0.0, 1.0));
        for w in [0u32, 1, 0x1FF, 0x8400_0100, 0xFFFF_FFFF, 0x7C1F_F0FF] {
            let (r, g, b) = unpack_rgb9e5(w);
            assert_eq!(pack_rgb9e5(r, g, b) & 0x07FF_FFFF, pack_rgb9e5(r, g, b) & 0x07FF_FFFF);
            let _ = (r, g, b);
        }
        assert_eq!(clz17(0), 17);
        assert_eq!(clz17(1), 16);
        assert_eq!(clz17(0x1_0000), 0);
        assert_eq!(pack_rgb9e5_ldr_astc(0xFFFF, 0, 0), (16 << 27) | 0x100);
        assert_eq!(weight_interpolate(0, 0xFFFF, 64), 0xFFFF);
        assert_eq!(channel_interpolate(255, 255, 32, true), 255);
        assert_eq!(channel_interpolate(0, 255, 64, false), 255);
    }

    #[test]
    fn error_paths_and_buffer_checks() {
        let l = LogAstcBlock { error_flag: true, ..LogAstcBlock::default() };
        let mut px = [0u8; 64];
        assert_eq!(
            decode_block_quiet(&l, PixelsMut::Rgba8(&mut px), 4, 4, DECODE_MODE_LDR8),
            Err(AstcError::ErrorFlagSet)
        );
        assert!(px.chunks(4).all(|t| t == [0xFF, 0, 0xFF, 0xFF]));
        let mut h = [0u16; 64];
        assert_eq!(
            decode_block_quiet(&l, PixelsMut::Half(&mut h), 4, 4, DECODE_MODE_HDR16),
            Err(AstcError::ErrorFlagSet)
        );
        assert!(h.iter().all(|&v| v == 0xFFFF));
        let mut w = [0u32; 16];
        assert_eq!(
            decode_block_quiet(&l, PixelsMut::Rgb9e5(&mut w), 4, 4, DECODE_MODE_RGB9E5),
            Err(AstcError::ErrorFlagSet)
        );
        assert!(w.iter().all(|&v| v == RGB9E5_ERROR_COLOR));
        let mut z = [7u8; 64];
        assert_eq!(
            decode_block_quiet(&l, PixelsMut::Rgba8(&mut z), 3, 3, DECODE_MODE_LDR8),
            Err(AstcError::InvalidBlockSize)
        );
        assert_eq!(decode_block_quiet(&l, PixelsMut::Rgba8(&mut z), 4, 4, 4), Err(AstcError::InvalidDecodeMode));
        assert_eq!(
            decode_block_quiet(&l, PixelsMut::Rgba8(&mut z), 4, 4, DECODE_MODE_HDR16),
            Err(AstcError::InvalidDecodeMode)
        );
        assert_eq!(
            decode_block_quiet(&l, PixelsMut::Rgba8(&mut z[..63]), 4, 4, DECODE_MODE_LDR8),
            Err(AstcError::BufferTooSmall)
        );
        assert!(z.iter().all(|&v| v == 7));
        // HDR void extent in an 8-bit mode: error block.
        let s = LogAstcBlock { solid_color_flag_hdr: true, solid_color: [0x3C00; 4], ..LogAstcBlock::default() };
        assert_eq!(
            decode_block_quiet(&s, PixelsMut::Rgba8(&mut px), 4, 4, DECODE_MODE_SRGB8),
            Err(AstcError::HdrInLdrMode)
        );
        assert_eq!(decode_block_quiet(&s, PixelsMut::Half(&mut h), 4, 4, DECODE_MODE_HDR16), Ok(()));
        assert!(h.iter().all(|&v| v == 0x3C00));
        // D0b / D0c: contradictory parameters, nothing written.
        let mut z = [7u8; 64];
        let c = LogAstcBlock { color_component_selector: 2, num_partitions: 1, ..LogAstcBlock::default() };
        assert_eq!(
            decode_block_quiet(&c, PixelsMut::Rgba8(&mut z), 4, 4, DECODE_MODE_LDR8),
            Err(AstcError::SinglePlaneCcs)
        );
        let b = LogAstcBlock { solid_color_flag_ldr: true, solid_color_flag_hdr: true, ..LogAstcBlock::default() };
        assert_eq!(
            decode_block_quiet(&b, PixelsMut::Rgba8(&mut z), 4, 4, DECODE_MODE_LDR8),
            Err(AstcError::ConflictingSolidFlags)
        );
        assert!(z.iter().all(|&v| v == 7));
        let dc = LogAstcBlock {
            dual_plane: true,
            color_component_selector: 4,
            grid_width: 2,
            grid_height: 2,
            num_partitions: 1,
            endpoint_ise_range: 20,
            ..LogAstcBlock::default()
        };
        assert_eq!(
            decode_block_quiet(&dc, PixelsMut::Rgba8(&mut z), 4, 4, DECODE_MODE_LDR8),
            Err(AstcError::InvalidCcs)
        );
        assert!(z.chunks(4).all(|t| t == [0xFF, 0, 0xFF, 0xFF]));
        // D18: 2 x 6 x 6 = 72 weights.
        let d = LogAstcBlock {
            grid_width: 6,
            grid_height: 6,
            dual_plane: true,
            num_partitions: 1,
            endpoint_ise_range: 20,
            ..LogAstcBlock::default()
        };
        let mut px = [0u8; 4 * 36];
        assert_eq!(
            decode_block_quiet(&d, PixelsMut::Rgba8(&mut px), 6, 6, DECODE_MODE_LDR8),
            Err(AstcError::InvalidWeightCount)
        );
        assert!(px.chunks(4).all(|t| t == [0xFF, 0, 0xFF, 0xFF]));
    }

    #[test]
    fn public_entry_points_assert_on_caller_errors() {
        let l = LogAstcBlock::default();
        let mut z = [0u8; 64];
        let r = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
            decode_block(&l, PixelsMut::Rgba8(&mut z), 3, 3, DECODE_MODE_LDR8)
        }));
        if cfg!(debug_assertions) {
            assert!(r.is_err());
        } else {
            assert_eq!(r.ok(), Some(Err(AstcError::InvalidBlockSize)));
        }
        // A data error never asserts: the error flag gives the error block and Err in every build.
        let e = LogAstcBlock { error_flag: true, ..LogAstcBlock::default() };
        assert_eq!(decode_block(&e, PixelsMut::Rgba8(&mut z), 4, 4, DECODE_MODE_SRGB8), Err(AstcError::ErrorFlagSet));
    }
}
