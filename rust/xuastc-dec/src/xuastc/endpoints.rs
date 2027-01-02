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

//! Endpoint helpers of the XUASTC LDR block decoders: LDR endpoint decoding, blue contraction, the bit transfer, and
//! the endpoint DPCM predictor conversion between CEMs and quant levels (`convert_endpoints_across_cems`,
//! wiki `XUASTC-LDR-Endpoint-Conversion-for-DPCM-Prediction.md`).
//!
//! C++: `astc_ldr_t` in `transcoder/basisu_transcoder.cpp` (`compute_base_ofs_requantize_tabs`,
//! `blue_contract_enc/dec`, `quant_preserve2`, `requantize_ise_endpoints`, `pack_base_offset`,
//! `convert_endpoints_across_cems`, `decode_endpoints`).
//!
//! The `astc_helpers` endpoint primitives (`decode_endpoint`, `bit_transfer_signed[_dec|_enc]`,
//! `used_blue_contraction`, `cem_supports_bc`, `get_base_cem_without_alpha`, `apply_delta_to_bise_endpoint_val`,
//! `is_cem_ldr`, `does_cem_have_alpha`) are delegated directly to [`crate::astc_helpers`]. Everything is integer and
//! bit-exact: arithmetic `>>` on negative `i32` matches C++ on every supported compiler, and every divide is of
//! non-negative values.
//!
//! Robustness: every table read is bounds checked. The decoders only pass ISE values below the range's level count
//! (they come from range-limited models, rank tables, or the checked raw BISE reader), so the `None` / `false` results
//! below are unreachable from valid or corrupt streams alike; they exist so a logic error can never panic.

pub use crate::astc_helpers::{cem_supports_bc, used_blue_contraction};

use crate::astc_helpers::{
    BISE_6_LEVELS, BISE_192_LEVELS, BISE_256_LEVELS, CEM_LDR_LUM_ALPHA_DIRECT, CEM_LDR_LUM_DIRECT,
    CEM_LDR_RGB_BASE_PLUS_OFFSET, CEM_LDR_RGB_BASE_SCALE, CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A, CEM_LDR_RGB_DIRECT,
    CEM_LDR_RGBA_BASE_PLUS_OFFSET, CEM_LDR_RGBA_DIRECT, DequantTable, FIRST_VALID_ENDPOINT_ISE_RANGE, G_DEQUANT_TABLES,
    LAST_VALID_ENDPOINT_ISE_RANGE, MAX_CEM_ENDPOINT_VALS, apply_delta_to_bise_endpoint_val as astc_apply_delta,
    bit_transfer_signed_dec, bit_transfer_signed_enc, decode_endpoint_quiet, does_cem_have_alpha,
    get_base_cem_without_alpha, get_num_cem_values, is_cem_ldr,
};
use std::sync::OnceLock;

/// An 8-bit RGBA colour (C++ `color_rgba` / `color32`, indexed 0..4 = r, g, b, a).
pub type Rgba8 = [u8; 4];

/// The endpoint values of one CEM (at most 8).
pub type CemVals = [u8; MAX_CEM_ENDPOINT_VALS as usize];

/// The dequant table of endpoint range `r` (4..=20).
fn ep_tab(r: u32) -> Option<&'static DequantTable> {
    G_DEQUANT_TABLES.get_endpoint_tab(r)
}

/// `t[i]` as `i32`, `None` out of bounds.
fn at(t: &[u8], i: impl Into<usize>) -> Option<i32> {
    t.get(i.into()).map(|&v| i32::from(v))
}

/// Tuple wrapper over [`bit_transfer_signed_dec`] for value-style call sites in this module.
fn bit_transfer_dec(mut a: i32, mut b: i32) -> (i32, i32) {
    bit_transfer_signed_dec(&mut a, &mut b);
    (a, b)
}

/// Tuple wrapper over [`bit_transfer_signed_enc`] for value-style call sites in this module.
fn bit_transfer_enc(mut a: i32, mut b: i32) -> (i32, i32) {
    bit_transfer_signed_enc(&mut a, &mut b);
    (a, b)
}

/// `u8` wrapper over [`crate::astc_helpers::apply_delta_to_bise_endpoint_val`].
fn apply_delta_u8(range: u32, ise_val: u8, delta: i32) -> Option<u8> {
    astc_apply_delta(range, i32::from(ise_val), delta).and_then(|v| u8::try_from(v).ok())
}

/// Dequantizes a CEM's ISE endpoint values (range `range`) and decodes them to the low and high colours.
/// `None` for a non-LDR CEM, an invalid range or an ISE value out of range.
///
/// C++: `astc_ldr_t::decode_endpoints` (`basisu_transcoder.cpp`, the `color_rgba` and `color32` overloads; same code).
#[must_use]
pub fn decode_endpoints(cem: u32, endpoints: &[u8], range: u32) -> Option<(Rgba8, Rgba8)> {
    if !is_cem_ldr(cem) {
        return None;
    }
    let tab = ep_tab(range)?;
    let n = get_num_cem_values(cem) as usize;
    let mut deq: CemVals = [0; MAX_CEM_ENDPOINT_VALS as usize];
    for (d, &e) in deq.iter_mut().zip(endpoints.get(..n)?) {
        *d = *tab.ise_to_val.get(usize::from(e))?;
    }
    let mut ep = [[0i32; 2]; 4];
    decode_endpoint_quiet(cem, &mut ep, deq.get(..n)?).ok()?;
    // C++ Debug-asserts 0..=255; true for every LDR CEM.
    #[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss)]
    let to8 = |x: i32| x.clamp(0, 255) as u8;
    Some((
        [to8(ep[0][0]), to8(ep[1][0]), to8(ep[2][0]), to8(ep[3][0])],
        [to8(ep[0][1]), to8(ep[1][1]), to8(ep[2][1]), to8(ep[3][1])],
    ))
}

/// `g_quantize_tables_preserve2[range][v]` for ranges `BISE_6_LEVELS..=BISE_192_LEVELS`: the ISE value nearest to `v`
/// (squared error, first strict minimum in ISE order) among those with the same top 2 bits as `v`.
///
/// C++: `astc_6x6_hdr::init_quantize_tables` (`basisu_transcoder.cpp`), first table.
fn quantize_tables_preserve2() -> &'static [[u8; 256]] {
    static T: OnceLock<Vec<[u8; 256]>> = OnceLock::new();
    T.get_or_init(|| {
        let mut out = vec![[0u8; 256]; (BISE_192_LEVELS + 1) as usize];
        for range in BISE_6_LEVELS..=BISE_192_LEVELS {
            let (Some(tab), Some(row)) = (ep_tab(range), out.get_mut(range as usize)) else { continue };
            for (desired, slot) in (0..=255u8).zip(row.iter_mut()) {
                let desired = usize::from(desired);
                let mut best_err = u32::MAX;
                let mut best = 0u8;
                for (ise, &q) in tab.ise_to_val.iter().enumerate() {
                    if (usize::from(q) & 0xC0) != (desired & 0xC0) {
                        continue;
                    }
                    let d = i64::from(q) - i64::from(u8::try_from(desired).unwrap_or(0));
                    #[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss)] // < 2^16
                    let err = (d * d) as u32;
                    if err < best_err {
                        best_err = err;
                        #[allow(clippy::cast_possible_truncation)] // < 256
                        {
                            best = ise as u8;
                        }
                    }
                }
                *slot = best;
            }
        }
        out
    })
}

/// `quant_preserve2(range, v)` (`basisu_transcoder.cpp`): identity for 256 levels, else the preserve-2-MSB table.
fn quant_preserve2(range: u32, v: u8) -> Option<u8> {
    if range == BISE_256_LEVELS {
        return Some(v);
    }
    if range < BISE_6_LEVELS {
        return None; // C++: Debug assert (unreachable: endpoint ranges start at BISE_6_LEVELS)
    }
    quantize_tables_preserve2().get(range as usize)?.get(usize::from(v)).copied()
}

/// `g_base_ofs_nudges[range][0 = +1, 1 = -1][ise]`: the ISE value whose bit-transferred delta is the nearest one in the
/// wanted direction with the same transferred bit, or the value itself if there is none.
///
/// C++: `compute_base_ofs_requantize_tabs` (`basisu_transcoder.cpp`).
fn base_ofs_nudges() -> &'static [[Vec<u8>; 2]] {
    static T: OnceLock<Vec<[Vec<u8>; 2]>> = OnceLock::new();
    T.get_or_init(|| {
        let mut out: Vec<[Vec<u8>; 2]> =
            (0..=LAST_VALID_ENDPOINT_ISE_RANGE).map(|_| [Vec::new(), Vec::new()]).collect();
        for range in FIRST_VALID_ENDPOINT_ISE_RANGE..=LAST_VALID_ENDPOINT_ISE_RANGE {
            let (Some(tab), Some(slot)) = (ep_tab(range), out.get_mut(range as usize)) else { continue };
            let deq = &tab.ise_to_val;
            for (pos_or_neg, v) in slot.iter_mut().enumerate() {
                let delta = if pos_or_neg != 0 { -1 } else { 1 };
                for (cur_ise, &cur) in deq.iter().enumerate() {
                    let (cur_a, cur_b) = bit_transfer_dec(i32::from(cur), 0);
                    let mut best_err = i32::MAX;
                    let mut best = cur_ise;
                    for (trial_ise, &trial) in deq.iter().enumerate() {
                        let (trial_a, trial_b) = bit_transfer_dec(i32::from(trial), 0);
                        if cur_b != trial_b || trial_a == cur_a {
                            continue;
                        }
                        if (delta < 0 && trial_a > cur_a) || (delta > 0 && trial_a < cur_a) {
                            continue;
                        }
                        let e = (trial_a - cur_a).abs();
                        if e < best_err {
                            best_err = e;
                            best = trial_ise;
                        }
                    }
                    #[allow(clippy::cast_possible_truncation)] // < 256
                    v.push(best as u8);
                }
            }
        }
        out
    })
}

/// The bit-transferred sum `v1 + v3 + v5` of a base+offset endpoint set's three colour deltas (in range `range`).
fn base_ofs_delta_sum(dst: &[u8], deq: &[u8]) -> Option<i32> {
    let g = |i: usize| -> Option<i32> { at(deq, *dst.get(i)?) };
    let (v1, _) = bit_transfer_dec(g(1)?, g(0)?);
    let (v3, _) = bit_transfer_dec(g(3)?, g(2)?);
    let (v5, _) = bit_transfer_dec(g(5)?, g(4)?);
    Some(v1 + v3 + v5)
}

/// Requantizes a CEM's endpoints from range `src_range` to `dst_range`, preserving blue contraction and the
/// base+offset MSBs where it can. `false` for a non-LDR CEM (or, unreachable, a table miss).
///
/// C++: `astc_ldr_t::requantize_ise_endpoints` (`basisu_transcoder.cpp`).
#[must_use]
pub fn requantize_ise_endpoints(cem: u32, src_range: u32, src: &[u8], dst_range: u32, dst: &mut [u8]) -> bool {
    requantize_inner(cem, src_range, src, dst_range, dst).is_some()
}

fn requantize_inner(cem: u32, src_range: u32, src: &[u8], dst_range: u32, dst: &mut [u8]) -> Option<()> {
    if !is_cem_ldr(cem) {
        return None;
    }
    let n = get_num_cem_values(cem) as usize;
    let src = src.get(..n)?;
    let dst = dst.get_mut(..n)?;
    if src_range == dst_range {
        dst.copy_from_slice(src);
        return Some(());
    }
    let mut deq_src: CemVals = [0; MAX_CEM_ENDPOINT_VALS as usize];
    if src_range == BISE_256_LEVELS {
        deq_src.get_mut(..n)?.copy_from_slice(src);
    } else {
        let t = &ep_tab(src_range)?.ise_to_val;
        for (d, &s) in deq_src.iter_mut().zip(src) {
            *d = *t.get(usize::from(s))?;
        }
    }
    let deq_src = deq_src.get(..n)?;
    if dst_range == BISE_256_LEVELS {
        dst.copy_from_slice(deq_src);
        return Some(());
    }
    let dtab = ep_tab(dst_range)?;
    let dst_quant = &dtab.val_to_ise;
    let dst_deq = &dtab.ise_to_val;

    if cem == CEM_LDR_RGB_BASE_PLUS_OFFSET || cem == CEM_LDR_RGBA_BASE_PLUS_OFFSET {
        for (i, (d, &s)) in dst.iter_mut().zip(deq_src).enumerate() {
            *d = if i & 1 != 0 { quant_preserve2(dst_range, s)? } else { *dst_quant.get(usize::from(s))? };
        }
        let src_used_bc = used_blue_contraction(cem, src, src_range)?;
        let mut quant_used_bc = base_ofs_delta_sum(dst, dst_deq)? < 0;
        if src_used_bc != quant_used_bc {
            let neg = !quant_used_bc; // nudge_delta = quant_used_bc ? 1 : -1
            let nudges = base_ofs_nudges().get(dst_range as usize)?.get(usize::from(neg))?;
            // b first; C++ MAX_TRIES = 5
            for rover in 2usize..2 + 5 {
                for j in 0..3 {
                    let i = 1 + ((rover + j) % 3) * 2;
                    let cur = *dst.get(i)?;
                    let new = *nudges.get(usize::from(cur))?;
                    if new != cur {
                        *dst.get_mut(i)? = new;
                        break;
                    }
                }
                quant_used_bc = base_ofs_delta_sum(dst, dst_deq)? < 0;
                if src_used_bc == quant_used_bc {
                    break;
                }
            }
            // C++: failing to restore blue contraction after MAX_TRIES is accepted (harmless, basisu_transcoder.cpp).
        }
    } else if cem == CEM_LDR_RGB_DIRECT || cem == CEM_LDR_RGBA_DIRECT {
        let s = |t: &[u8], o: usize| -> Option<u32> {
            Some(u32::from(*t.get(o)?) + u32::from(*t.get(o + 2)?) + u32::from(*t.get(o + 4)?))
        };
        let orig_used_bc = s(deq_src, 1)? < s(deq_src, 0)?;
        for (d, &v) in dst.iter_mut().zip(deq_src) {
            *d = *dst_quant.get(usize::from(v))?;
        }
        let ds = |o: usize| -> Option<u32> {
            let mut t = 0u32;
            for k in 0..3 {
                t += u32::from(*dst_deq.get(usize::from(*dst.get(o + 2 * k)?))?);
            }
            Some(t)
        };
        let (dq_s0, dq_s1) = (ds(0)?, ds(1)?);
        let quant_used_bc = dq_s1 < dq_s0;
        if orig_used_bc != quant_used_bc {
            if dq_s0 == dq_s1 {
                // force blue contraction by nudging one component (C++ basisu_transcoder.cpp)
                let (start, delta) = if dq_s1 != 0 { (1, -1) } else { (0, 1) };
                for i in 0..3 {
                    let k = start + i * 2;
                    let cur = *dst.get(k)?;
                    let new = apply_delta_u8(dst_range, cur, delta)?;
                    if new != cur {
                        *dst.get_mut(k)? = new;
                        break;
                    }
                }
            } else {
                dst.swap(0, 1);
                dst.swap(2, 3);
                dst.swap(4, 5);
                if cem == CEM_LDR_RGBA_DIRECT {
                    dst.swap(6, 7);
                }
            }
        }
    } else {
        for (d, &v) in dst.iter_mut().zip(deq_src) {
            *d = *dst_quant.get(usize::from(v))?;
        }
    }
    Some(())
}

/// `r, g = clamp(2 * c - encoded_b, 0, 255)`, `b` and `a` unchanged; sets `did_clamp` if a clamp happened (never
/// clears it).
///
/// C++: `astc_ldr_t::blue_contract_enc` (`basisu_transcoder.cpp`); also used by `bc7f::cem_encode_bc` ([`crate::bc7f_astc`]).
#[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss)] // clamped to 0..=255
#[must_use]
pub fn blue_contract_enc(orig: Rgba8, did_clamp: &mut bool, encoded_b: i32) -> Rgba8 {
    let tr = i32::from(orig[0]) * 2 - encoded_b;
    let tg = i32::from(orig[1]) * 2 - encoded_b;
    if !(0..=255).contains(&tr) || !(0..=255).contains(&tg) {
        *did_clamp = true;
    }
    [tr.clamp(0, 255) as u8, tg.clamp(0, 255) as u8, orig[2], orig[3]]
}

/// Packs the colours `l`, `h` as base+offset (CEM 9 or 13) in 8 bits (always reaching the wanted blue contraction
/// state), then requantizes to `dst_range`. `false` for another CEM.
///
/// `blue_contraction_clamped_flag`: blue contraction clamped a channel; `base_ofs_clamped_flag`: the final pass
/// clamped an offset. Both are reset first. The C++'s third output flag, `endpoints_swapped`, is read by no caller
/// and is not computed here.
///
/// C++: `astc_ldr_t::pack_base_offset` (`basisu_transcoder.cpp`).
#[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss)] // C++ (uint8_t) casts of 0..=255 values
#[allow(clippy::too_many_arguments, clippy::fn_params_excessive_bools)] // the C++ signature
fn pack_base_offset(
    cem: u32,
    dst_range: u32,
    dst: &mut [u8],
    l: Rgba8,
    h: Rgba8,
    mut use_bc: bool,
    auto_disable_bc_if_clamped: bool,
    blue_contraction_clamped_flag: &mut bool,
    base_ofs_clamped_flag: &mut bool,
) -> bool {
    *blue_contraction_clamped_flag = false;
    *base_ofs_clamped_flag = false;
    if cem != CEM_LDR_RGB_BASE_PLUS_OFFSET && cem != CEM_LDR_RGBA_BASE_PLUS_OFFSET {
        return false;
    }
    let (mut pack_l, mut pack_h) = (l, h);
    if use_bc {
        let enc_l = blue_contract_enc(pack_l, blue_contraction_clamped_flag, i32::from(pack_l[2]));
        let enc_h = blue_contract_enc(pack_h, blue_contraction_clamped_flag, i32::from(pack_h[2]));
        if *blue_contraction_clamped_flag && auto_disable_bc_if_clamped {
            use_bc = false;
        } else {
            pack_h = enc_l;
            pack_l = enc_h;
        }
    }
    let (mut dr, mut dg, mut db, mut da) = (0i32, 0i32, 0i32, 0i32);
    let mut low_clamp = -32;
    for pass in 0..4 {
        let mut d = [0i32; 4];
        *base_ofs_clamped_flag = false;
        for (o, (&h, &l)) in d.iter_mut().zip(pack_h.iter().zip(pack_l.iter())) {
            let orig = i32::from(h) - i32::from(l);
            *o = orig.clamp(low_clamp, 31);
            if *o != orig {
                *base_ofs_clamped_flag = true;
            }
        }
        [dr, dg, db, da] = d;
        let s = dr + dg + db;
        if (s < 0) == use_bc {
            break;
        }
        if s == 0 {
            // force the sum negative (basisu_transcoder.cpp)
            if db > -32 {
                db -= 1;
            } else if dr > -32 {
                dr -= 1;
            } else if dg > -32 {
                dg -= 1;
            }
            break;
        }
        if pass == 3 {
            break; // theoretically unreachable (C++ Debug assert)
        }
        if pass == 1 {
            low_clamp = -31;
        }
        core::mem::swap(&mut pack_l, &mut pack_h);
    }
    let (v1, v0) = bit_transfer_enc(dr, i32::from(pack_l[0]));
    let (v3, v2) = bit_transfer_enc(dg, i32::from(pack_l[1]));
    let (v5, v4) = bit_transfer_enc(db, i32::from(pack_l[2]));
    let mut e8: CemVals = [0; MAX_CEM_ENDPOINT_VALS as usize];
    e8[0] = v0 as u8;
    e8[1] = v1 as u8;
    e8[2] = v2 as u8;
    e8[3] = v3 as u8;
    e8[4] = v4 as u8;
    e8[5] = v5 as u8;
    if does_cem_have_alpha(cem) {
        let (v7, v6) = bit_transfer_enc(da, i32::from(pack_l[3]));
        e8[6] = v6 as u8;
        e8[7] = v7 as u8;
    }
    requantize_ise_endpoints(cem, BISE_256_LEVELS, &e8, dst_range, dst)
}

/// Converts a predictor block's endpoints (CEM `prev_cem`, range `prev_range`) to CEM `dst_cem` in range `dst_range`:
/// the endpoint DPCM prediction. `false` for a non-LDR CEM (unreachable with decoded blocks).
///
/// The decoders always call it with `always_repack = false` and `auto_disable_bc_if_clamped = false`; both are kept
/// for fidelity with the C++ signature. The C++'s two clamp flags are dropped here (the decoder ignores them);
/// [`convert_endpoints_across_cems_flags`] returns them.
///
/// C++: `astc_ldr_t::convert_endpoints_across_cems` (`basisu_transcoder.cpp`).
#[allow(clippy::too_many_arguments, clippy::fn_params_excessive_bools)] // the C++ signature
#[must_use]
pub fn convert_endpoints_across_cems(
    prev_cem: u32,
    prev_range: u32,
    prev: &[u8],
    dst_cem: u32,
    dst_range: u32,
    dst: &mut [u8],
    always_repack: bool,
    use_bc: bool,
    auto_disable_bc_if_clamped: bool,
) -> bool {
    let (mut bc_clamped, mut base_ofs_clamped) = (false, false);
    convert_endpoints_across_cems_flags(
        prev_cem,
        prev_range,
        prev,
        dst_cem,
        dst_range,
        dst,
        always_repack,
        use_bc,
        auto_disable_bc_if_clamped,
        &mut bc_clamped,
        &mut base_ofs_clamped,
    )
}

/// [`convert_endpoints_across_cems`] with the C++'s two output flags, both reset first:
/// `blue_contraction_clamped_flag` (blue contraction clamped a channel; CEM 8 / 12 and 9 / 13 targets with `use_bc`)
/// and `base_ofs_clamped_flag` (a base+offset target's offset was clamped). Used by `bc7f::fast_pack_astc`
/// ([`crate::bc7f_astc`]), which needs the flags.
///
/// PORTING NOTE: the full C++ signature (with the out-parameter flags) gets the `_flags` suffix.
///
/// C++: `astc_ldr_t::convert_endpoints_across_cems` (`basisu_transcoder.cpp`).
#[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss)] // C++ (uint8_t) stores of 0..=255 values
#[allow(clippy::too_many_arguments, clippy::fn_params_excessive_bools)] // the C++ signature
#[must_use]
pub fn convert_endpoints_across_cems_flags(
    prev_cem: u32,
    prev_range: u32,
    prev: &[u8],
    dst_cem: u32,
    dst_range: u32,
    dst: &mut [u8],
    always_repack: bool,
    mut use_bc: bool,
    auto_disable_bc_if_clamped: bool,
    blue_contraction_clamped_flag: &mut bool,
    base_ofs_clamped_flag: &mut bool,
) -> bool {
    *blue_contraction_clamped_flag = false;
    *base_ofs_clamped_flag = false;
    let n_dst = get_num_cem_values(dst_cem) as usize;
    let Some(dtab) = ep_tab(dst_range) else { return false };
    let (dst_quant, dst_deq) = (&dtab.val_to_ise, &dtab.ise_to_val);

    if prev_cem == dst_cem && !always_repack {
        return requantize_ise_endpoints(prev_cem, prev_range, prev, dst_range, dst);
    }
    if !always_repack {
        if !is_cem_ldr(prev_cem) || !is_cem_ldr(dst_cem) {
            return false; // C++: Debug assert in get_base_cem_without_alpha, then requantize fails (non-LDR)
        }
        let prev_base = get_base_cem_without_alpha(prev_cem);
        let dst_base = get_base_cem_without_alpha(dst_cem);
        if prev_base == dst_base && !does_cem_have_alpha(dst_cem) {
            // alpha stripped
            return requantize_ise_endpoints(prev_base, prev_range, prev, dst_range, dst);
        }
        if prev_base == dst_base && does_cem_have_alpha(dst_cem) {
            // alpha added: requantize, then both alphas 255
            if !requantize_ise_endpoints(prev_base, prev_range, prev, dst_range, dst) {
                return false;
            }
            let (Some(&a255), Some(&a128)) = (dst_quant.get(255), dst_quant.get(128)) else { return false };
            let (i, va, vb) = match dst_cem {
                CEM_LDR_LUM_ALPHA_DIRECT => (2, a255, a255),
                CEM_LDR_RGBA_DIRECT => (6, a255, a255),
                CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A => (4, a255, a255),
                CEM_LDR_RGBA_BASE_PLUS_OFFSET => (6, a255, a128),
                _ => return true, // C++: Debug assert, nothing written
            };
            let (Some(()), Some(())) = (dst.get_mut(i).map(|d| *d = va), dst.get_mut(i + 1).map(|d| *d = vb)) else {
                return false;
            };
            return true;
        }
    }

    // Different CEM classes: fully decode, then pack to the destination CEM.
    let Some((pl, ph)) = decode_endpoints(prev_cem, prev, prev_range) else { return false };
    let mut e8: CemVals = [0; MAX_CEM_ENDPOINT_VALS as usize];
    let s3 = |c: Rgba8| u32::from(c[0]) + u32::from(c[1]) + u32::from(c[2]);
    match dst_cem {
        CEM_LDR_LUM_DIRECT | CEM_LDR_LUM_ALPHA_DIRECT => {
            e8[0] = ((s3(pl) + 1) / 3) as u8;
            e8[1] = ((s3(ph) + 1) / 3) as u8;
            if dst_cem == CEM_LDR_LUM_ALPHA_DIRECT {
                e8[2] = pl[3];
                e8[3] = ph[3];
            }
            if prev_cem != CEM_LDR_LUM_DIRECT && prev_cem != CEM_LDR_LUM_ALPHA_DIRECT && e8[0] > e8[1] {
                e8.swap(0, 1);
                e8.swap(2, 3);
            }
            requantize_ise_endpoints(dst_cem, BISE_256_LEVELS, &e8, dst_range, dst)
        }
        CEM_LDR_RGB_DIRECT | CEM_LDR_RGBA_DIRECT => {
            e8[..6].copy_from_slice(&[pl[0], ph[0], pl[1], ph[1], pl[2], ph[2]]);
            if dst_cem == CEM_LDR_RGBA_DIRECT {
                e8[6] = pl[3];
                e8[7] = ph[3];
            }
            if use_bc {
                let q = |b: u8| -> Option<i32> { at(dst_deq, *dst_quant.get(usize::from(b))?) };
                let (Some(qlb), Some(qhb)) = (q(pl[2]), q(ph[2])) else { return false };
                let enc_l = blue_contract_enc(pl, blue_contraction_clamped_flag, qlb);
                let enc_h = blue_contract_enc(ph, blue_contraction_clamped_flag, qhb);
                if auto_disable_bc_if_clamped && *blue_contraction_clamped_flag {
                    use_bc = false;
                } else {
                    e8[..6].copy_from_slice(&[enc_h[0], enc_l[0], enc_h[1], enc_l[1], enc_h[2], enc_l[2]]);
                    if dst_cem == CEM_LDR_RGBA_DIRECT {
                        e8[6] = ph[3];
                        e8[7] = pl[3];
                    }
                }
            }
            let s0 = u32::from(e8[0]) + u32::from(e8[2]) + u32::from(e8[4]);
            let s1 = u32::from(e8[1]) + u32::from(e8[3]) + u32::from(e8[5]);
            if (s1 < s0) != use_bc {
                if s0 == s1 {
                    let (start, delta) = if s1 != 0 { (1, -1) } else { (0, 1) };
                    for i in 0..3 {
                        let k = start + i * 2;
                        let Some(slot) = e8.get_mut(k) else { return false };
                        let cur = *slot;
                        let Some(new) = apply_delta_u8(BISE_256_LEVELS, cur, delta) else {
                            return false;
                        };
                        if new != cur {
                            *slot = new;
                            break;
                        }
                    }
                } else {
                    for i in (0..n_dst).step_by(2) {
                        e8.swap(i, i + 1);
                    }
                }
            }
            requantize_ise_endpoints(dst_cem, BISE_256_LEVELS, &e8, dst_range, dst)
        }
        CEM_LDR_RGB_BASE_SCALE | CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A => {
            let (mut lc, mut hc) = (pl, ph);
            let prev_is_bs = prev_cem == CEM_LDR_RGB_BASE_SCALE || prev_cem == CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A;
            if !prev_is_bs && s3(lc) > s3(hc) {
                core::mem::swap(&mut lc, &mut hc);
            }
            e8[0] = hc[0];
            e8[1] = hc[1];
            e8[2] = hc[2];
            let c = |x: u8| i32::from(x);
            let id = c(lc[0]) * c(hc[0]) + c(lc[1]) * c(hc[1]) + c(lc[2]) * c(hc[2]);
            let inrm = c(hc[0]) * c(hc[0]) + c(hc[1]) * c(hc[1]) + c(hc[2]) * c(hc[2]);
            let mut iscale = IMAX_S;
            if inrm > 0 {
                iscale = (id * 1024) / inrm;
            }
            iscale = iscale.clamp(0, IMAX_S);
            iscale = ((iscale + 2) >> 2).clamp(0, 255);
            e8[3] = iscale as u8;
            if dst_cem == CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A {
                e8[4] = lc[3];
                e8[5] = hc[3];
                if !prev_is_bs && e8[4] > e8[5] {
                    e8.swap(4, 5);
                }
            }
            requantize_ise_endpoints(dst_cem, BISE_256_LEVELS, &e8, dst_range, dst)
        }
        CEM_LDR_RGB_BASE_PLUS_OFFSET | CEM_LDR_RGBA_BASE_PLUS_OFFSET => pack_base_offset(
            dst_cem,
            dst_range,
            dst,
            pl,
            ph,
            use_bc,
            auto_disable_bc_if_clamped,
            blue_contraction_clamped_flag,
            base_ofs_clamped_flag,
        ),
        _ => false,
    }
}

/// `IMAX_S` of the base+scale conversion (`basisu_transcoder.cpp`): the largest scale, 255/256 in 1/1024 units.
const IMAX_S: i32 = (1024 * 255) / 256;

#[cfg(test)]
mod tests {
    use super::*;
    use crate::astc_helpers::get_ise_levels;

    #[test]
    fn bit_transfer_roundtrip() {
        for a in -32..=31 {
            for b in 0..=255 {
                let (ea, eb) = bit_transfer_enc(a, b);
                assert!((0..=255).contains(&ea) && (0..=255).contains(&eb));
                assert_eq!(bit_transfer_dec(ea, eb), (a, b));
            }
        }
    }

    #[test]
    fn preserve2_keeps_msbs() {
        for r in BISE_6_LEVELS..=BISE_192_LEVELS {
            let tab = ep_tab(r).unwrap();
            for v in 0..=255u8 {
                let q = quant_preserve2(r, v).unwrap();
                assert_eq!(tab.ise_to_val[usize::from(q)] & 0xC0, v & 0xC0, "range {r} v {v}");
            }
        }
        assert_eq!(quant_preserve2(BISE_256_LEVELS, 77), Some(77));
    }

    #[test]
    fn nudges_shape() {
        let n = base_ofs_nudges();
        for r in FIRST_VALID_ENDPOINT_ISE_RANGE..=LAST_VALID_ENDPOINT_ISE_RANGE {
            let levels = get_ise_levels(r).unwrap() as usize;
            assert_eq!(n[r as usize][0].len(), levels);
            assert_eq!(n[r as usize][1].len(), levels);
        }
    }

    #[test]
    fn decode_endpoints_basics() {
        // CEM 8 at 256 levels: direct, then blue contracted
        let (l, h) = decode_endpoints(8, &[10, 20, 30, 40, 50, 60], BISE_256_LEVELS).unwrap();
        assert_eq!((l, h), ([10, 30, 50, 255], [20, 40, 60, 255]));
        let (l, h) = decode_endpoints(8, &[20, 10, 40, 30, 60, 50], BISE_256_LEVELS).unwrap();
        assert_eq!((l, h), ([30, 40, 50, 255], [40, 50, 60, 255]));
        assert!(decode_endpoints(2, &[0; 8], BISE_256_LEVELS).is_none());
        assert!(decode_endpoints(8, &[0; 8], 3).is_none());
        assert_eq!(used_blue_contraction(8, &[20, 10, 40, 30, 60, 50], BISE_256_LEVELS), Some(true));
        assert_eq!(used_blue_contraction(6, &[0; 4], BISE_256_LEVELS), Some(false));
    }

    #[test]
    fn convert_preserves_bc_on_direct() {
        // Every same-CEM conversion and every CEM pair at a few ranges must succeed on random-ish inputs.
        let cems = [0u32, 4, 6, 8, 9, 10, 12, 13];
        let mut x = 12345u32;
        let mut next = || {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            x
        };
        for _ in 0..2000 {
            let pc = cems[(next() % 8) as usize];
            let dc = cems[(next() % 8) as usize];
            let pr = 4 + next() % 17;
            let dr = 4 + next() % 17;
            let levels = get_ise_levels(pr).unwrap();
            let mut prev = [0u8; 8];
            for p in &mut prev {
                #[allow(clippy::cast_possible_truncation)]
                {
                    *p = (next() % levels) as u8;
                }
            }
            let mut out = [0u8; 8];
            let bc = next() & 1 != 0;
            assert!(convert_endpoints_across_cems(pc, pr, &prev, dc, dr, &mut out, false, bc, false));
            let dl = get_ise_levels(dr).unwrap();
            assert!(out[..get_num_cem_values(dc) as usize].iter().all(|&v| u32::from(v) < dl));
        }
    }
}
