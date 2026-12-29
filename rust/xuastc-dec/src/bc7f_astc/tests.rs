// bc7f_astc/tests.rs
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

//! Unit tests of the `bc7f::fast_pack_astc` port: tables, the weight grid helpers, the endpoint encoders, and round
//! trips (pixels / BC7 -> ASTC -> unpack + decode) incl. no-panic sweeps over extreme / random pixels and random BC7
//! blocks. Exactness against the C++ is the xcheck gates' job.

#![allow(clippy::cast_possible_truncation, clippy::cast_sign_loss, clippy::cast_possible_wrap, clippy::cast_lossless)]

use super::*;
use crate::astc_helpers::{DECODE_MODE_LDR8, PixelsMut, decode_block, unpack_block};
use bc7f::bc7f::{
    C_PACK_BC7_FLAG_DEFAULT, C_PACK_BC7_FLAG_DEFAULT_FAST, C_PACK_BC7_FLAG_DEFAULT_FASTEST,
    C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL, fast_pack_bc7_auto_rgb,
};

fn crc32(bytes: impl IntoIterator<Item = u8>) -> u32 {
    let mut crc = 0xFFFF_FFFFu32;
    for b in bytes {
        crc ^= u32::from(b);
        for _ in 0..8 {
            crc = if crc & 1 != 0 { (crc >> 1) ^ 0xEDB8_8320 } else { crc >> 1 };
        }
    }
    !crc
}

/// xorshift32 (deterministic test data; one draw per statement).
struct Rng(u32);
impl Rng {
    fn next(&mut self) -> u32 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 17;
        self.0 ^= self.0 << 5;
        self.0
    }
    fn byte(&mut self) -> u8 {
        (self.next() >> 24) as u8
    }
}

/// Unpacks and decodes a physical ASTC 4x4 block (LDR8), asserting both succeed.
fn decode_astc(astc: &[u8; 16]) -> [ColorRgba; 16] {
    let log = unpack_block(astc, 4, 4, true).unwrap_or_else(|e| panic!("unpack {astc:02X?}: {e:?}"));
    let mut out = [0u8; 64];
    decode_block(&log, PixelsMut::Rgba8(&mut out), 4, 4, DECODE_MODE_LDR8)
        .unwrap_or_else(|e| panic!("decode {astc:02X?}: {e:?}"));
    let mut px = [[0u8; 4]; 16];
    for (p, c) in px.iter_mut().zip(out.chunks_exact(4)) {
        p.copy_from_slice(c);
    }
    px
}

fn sse(a: &[ColorRgba; 16], b: &[ColorRgba; 16]) -> u64 {
    a.iter().flatten().zip(b.iter().flatten()).map(|(&x, &y)| u64::from(x.abs_diff(y)).pow(2)).sum()
}

fn psnr(sse: u64, n: u64) -> f64 {
    if sse == 0 {
        return 99.0;
    }
    let mse = sse as f64 / n as f64;
    10.0 * (255.0f64 * 255.0 / mse).log10()
}

#[test]
fn table_crcs_and_consistency() {
    assert_eq!(crc32(S_BC7_2SUBSETS_TO_COMMON_PATTERN.iter().map(|&v| v as u8)), 0x7AE4_84B1);
    assert_eq!(crc32(S_P_WEIGHT_TO_ISE), 0xF47E_1FF4);
    // Every mappable BC7 2-subset pattern points at its own row of the common table, and every row is reached.
    let mut seen = [false; 30];
    for (part, &r) in S_BC7_2SUBSETS_TO_COMMON_PATTERN.iter().enumerate() {
        if r >= 0 {
            assert_eq!(usize::from(G_ASTC_BC7_COMMON_PARTITIONS2[r as usize].m_bc7), part);
            seen[r as usize] = true;
        }
    }
    assert!(seen.iter().all(|&s| s));
    // S_P_WEIGHT_TO_ISE: the 4-bit BC7 weight's 0..64 value -> the nearest 12-level ISE symbol.
    let tab = weight_val_to_ise(BISE_12_LEVELS);
    for (w, &ise) in S_P_WEIGHT_TO_ISE.iter().enumerate() {
        assert_eq!(ise, tab[bc7f::tables::G_BC7_WEIGHTS4[w] as usize], "w {w}");
    }
}

#[test]
fn dequant_table_copies() {
    for r in 4..=20u32 {
        let src = G_DEQUANT_TABLES.get_endpoint_tab(r).unwrap();
        let t = endpoint_tab(r);
        assert_eq!(&t.val_to_ise[..], &src.val_to_ise[..]);
        assert_eq!(&t.ise_to_val[..src.ise_to_val.len()], &src.ise_to_val[..]);
    }
    for r in 0..=11u32 {
        assert_eq!(&weight_val_to_ise(r)[..], &G_DEQUANT_TABLES.get_weight_tab(r).unwrap().val_to_ise[..]);
    }
    assert!(endpoint_tab(3).val_to_ise.iter().all(|&v| v == 0));
    assert!(endpoint_tab(99).ise_to_val.iter().all(|&v| v == 0));
    assert!(weight_val_to_ise(12).iter().all(|&v| v == 0));
}

#[test]
fn weight_grid_helpers() {
    // p1 = (0 + 11 * 8 + 8) >> 4 = 6 (src 5), p2 = (88 + 75 + 8) >> 4 = 10 (src 10): error 1.
    assert_eq!(eval_line_sse_3tap_avg(&[0, 5, 10, 15]), 1);
    assert_eq!(eval_line_sse_3tap_avg(&[7, 7, 7, 7]), 0);
    // A ramp left to right: rows are lines (3x4 error 4 * 1), columns are flat (4x3 error 0).
    let ramp: [u8; 16] = core::array::from_fn(|i| [0, 5, 10, 15][i & 3]);
    assert_eq!(eval_block_sse_as_3x4(&ramp), 4);
    assert_eq!(eval_block_sse_as_4x3(&ramp), 0);
    assert_eq!(choose_astc_weight_grid_4x4_block(&ramp, 0), AstcWeightGrid2d::Grid4x3);
    let transposed: [u8; 16] = core::array::from_fn(|i| [0, 5, 10, 15][i >> 2]);
    assert_eq!(choose_astc_weight_grid_4x4_block(&transposed, 0), AstcWeightGrid2d::Grid3x4);
    assert_eq!(choose_astc_weight_grid_4x4_block(&[3; 16], 0), AstcWeightGrid2d::Grid4x3); // tie -> 4x3
    let checker: [u8; 16] = core::array::from_fn(|i| if ((i & 3) ^ (i >> 2)) & 1 != 0 { 15 } else { 0 });
    assert_eq!(choose_astc_weight_grid_4x4_block(&checker, 6), AstcWeightGrid2d::Grid4x4);
    assert!(AstcWeightGrid2d::Grid3x4 >= AstcWeightGrid2d::Grid4x3);
    assert!(AstcWeightGrid2d::Grid4x4 < AstcWeightGrid2d::Grid4x3);

    let s: [u8; 16] = core::array::from_fn(|i| i as u8);
    let mut d = [0u8; 12];
    bc7_weights_4x4_to_4x3_avg_u(&s, &mut d, 0);
    assert_eq!(d, [0, 1, 2, 3, 6, 7, 8, 9, 12, 13, 14, 15]);
    bc7_weights_4x4_to_3x4_avg_u(&s, &mut d, 0);
    assert_eq!(d, [0, 2, 3, 4, 6, 7, 8, 10, 11, 12, 14, 15]);
    bc7_weights_4x4_to_3x4_avg_u(&s, &mut d, 15);
    assert_eq!(d, [15, 13, 12, 11, 9, 8, 7, 5, 4, 3, 1, 0]);
}

#[test]
fn set_solid_replicates() {
    let mut b = LogAstcBlock::default();
    set_solid(&mut b, 0x12, 0, 255, 0x80);
    assert!(b.solid_color_flag_ldr);
    assert_eq!(b.solid_color, [0x1212, 0, 0xFFFF, 0x8080]);
}

/// Decodes CEM 8 / 12 ISE values at `range` to (low, high) RGBA.
fn decode_cem(cem: u32, vals: &[u8], range: u32) -> ([i32; 4], [i32; 4]) {
    let t = endpoint_tab(range);
    let deq: Vec<u8> = vals.iter().map(|&v| t.ise_to_val[v as usize]).collect();
    let mut de = [[0i32; 2]; 4];
    decode_endpoint(cem, &mut de, &deq).unwrap();
    ([de[0][0], de[1][0], de[2][0], de[3][0]], [de[0][1], de[1][1], de[2][1], de[3][1]])
}

#[test]
fn cem_encoders_round_trip() {
    let mut rng = Rng(0x1234_5678);
    for iter in 0..20_000u32 {
        let cem = if iter & 1 == 0 { 8 } else { 12 };
        let ranges = [BISE_12_LEVELS, BISE_16_LEVELS, BISE_32_LEVELS, BISE_48_LEVELS, BISE_96_LEVELS, BISE_192_LEVELS];
        let range = ranges[(rng.next() % 6) as usize];
        let lo = [rng.byte(), rng.byte(), rng.byte(), rng.byte()];
        let hi =
            if iter.is_multiple_of(7) { [rng.byte(); 4] } else { [rng.byte(), rng.byte(), rng.byte(), rng.byte()] };
        let src: [ColorRgba; 2] = [lo, hi];
        let t = endpoint_tab(range);
        let levels = crate::astc_helpers::get_ise_levels(range).unwrap();
        let step = 255 / (levels as i32 - 1);
        for bc in [false, true] {
            let mut dst = [0u8; 8];
            let inv = if bc {
                cem_encode_bc(cem, &mut dst, &src, range, &t.val_to_ise, &t.ise_to_val)
            } else {
                cem_encode_no_bc(cem, &mut dst, &src, range, &t.val_to_ise, &t.ise_to_val)
            };
            let n = if cem == 12 { 8 } else { 6 };
            assert!(dst[..n].iter().all(|&v| u32::from(v) < levels));
            let (dl, dh) = decode_cem(cem, &dst[..n], range);
            // The decoded pair approximates the source pair, swapped iff the weights must be inverted.
            let (want_lo, want_hi) = if inv { (src[1], src[0]) } else { (src[0], src[1]) };
            let max_err =
                |a: [i32; 4], b: ColorRgba| (0..n / 2).map(|c| (a[c] - i32::from(b[c])).abs()).max().unwrap_or(0);
            // Within one quantization step (blue contraction doubles R/G's error: two steps).
            let lim = if bc { 2 * step + 2 } else { step };
            assert!(max_err(dl, want_lo) <= lim && max_err(dh, want_hi) <= lim, "{cem} {range} {src:?} {bc} {dst:?}");
        }
    }
}

#[test]
fn cem_encoders_reject_short_buffers_in_release() {
    // A caller error: debug builds assert, release builds return false without writing.
    if cfg!(debug_assertions) {
        return;
    }
    let t = endpoint_tab(BISE_16_LEVELS);
    let mut dst = [0u8; 5];
    assert!(!cem_encode_bc(8, &mut dst, &[[1; 4], [2; 4]], BISE_16_LEVELS, &t.val_to_ise, &t.ise_to_val));
    assert!(!cem_encode_no_bc(12, &mut [0u8; 7], &[[1; 4], [2; 4]], BISE_16_LEVELS, &t.val_to_ise, &t.ise_to_val));
    assert_eq!(dst, [0; 5]);
}

#[test]
fn solid_pixels_give_void_extent() {
    for c in [[0u8, 0, 0, 0], [255; 4], [1, 2, 3, 4], [200, 100, 50, 255], [0, 255, 0, 128]] {
        let px = [c; 16];
        let mut log = LogAstcBlock::default();
        assert!(fast_pack_astc_log(&mut log, &px, 0));
        assert!(log.solid_color_flag_ldr);
        assert_eq!(log.solid_color, c.map(|v| u16::from(v) * 257));
        let mut astc = [0u8; 16];
        assert!(fast_pack_astc(&mut astc, &px, 0));
        assert_eq!(&astc[..8], &[0xFC, 0xFD, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF], "LDR void extent header");
        assert_eq!(decode_astc(&astc), px);
    }
}

/// Smooth gradient blocks encode well.
#[test]
fn encode_quality_smooth_blocks() {
    let mut total_sse = 0u64;
    let mut rng = Rng(77);
    for _ in 0..2000 {
        let base = [rng.byte(), rng.byte(), rng.byte()];
        let dx = (rng.next() % 9) as i32 - 4;
        let dy = (rng.next() % 9) as i32 - 4;
        let alpha = rng.next().is_multiple_of(3);
        let px: [ColorRgba; 16] = core::array::from_fn(|i| {
            let (x, y) = ((i & 3) as i32, (i >> 2) as i32);
            let v = |b: u8, k: i32| (i32::from(b) + (x * dx + y * dy) * k).clamp(0, 255) as u8;
            [v(base[0], 3), v(base[1], 2), v(base[2], 1), if alpha { v(128, 5) } else { 255 }]
        });
        let mut astc = [0u8; 16];
        assert!(fast_pack_astc(&mut astc, &px, 0));
        let dec = decode_astc(&astc);
        total_sse += sse(&px, &dec);
    }
    let p = psnr(total_sse, 2000 * 64);
    assert!(p > 40.0, "smooth gradient PSNR {p:.2}");
}

#[test]
fn encode_no_panic_on_extreme_and_random_pixels() {
    let mut rng = Rng(0xBEEF);
    let flag_sets = [
        0,
        C_PACK_BC7_FLAG_DEFAULT,
        C_PACK_BC7_FLAG_DEFAULT_FAST,
        C_PACK_BC7_FLAG_DEFAULT_FASTEST,
        C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL,
        C_PACK_BC7_FLAG_ASTC_COMPATIBLE,
        u32::MAX,
    ];
    let n = if cfg!(debug_assertions) { 4000 } else { 40_000 };
    for iter in 0..n {
        let kind = iter % 4;
        let px: [ColorRgba; 16] = core::array::from_fn(|_| match kind {
            0 => [rng.byte(), rng.byte(), rng.byte(), rng.byte()],
            1 => {
                let m = rng.byte();
                [m & 1, m & 2, m & 4, m & 8].map(|v| if v != 0 { 255 } else { 0 })
            }
            2 => [rng.byte(), rng.byte(), rng.byte(), 255],
            _ => {
                let v = rng.byte();
                let a = if rng.byte() & 1 != 0 { 0 } else { 255 };
                [v, v, v, a]
            }
        });
        let flags = flag_sets[iter % flag_sets.len()];
        let mut astc = [0u8; 16];
        assert!(fast_pack_astc(&mut astc, &px, flags), "pixels {px:?} flags {flags:#X}");
        let _ = decode_astc(&astc);
    }
}

/// Every BC7 mode the encoder produces transcodes; the ASTC block decodes close to the BC7 block.
#[test]
fn bc7_transcode_round_trip_all_encoder_modes() {
    let mut rng = Rng(4242);
    let mut mode_hits = [0u32; 8];
    let mut total = (0u64, 0u64);
    let mut per_mode = [(0u64, 0u64); 8];
    let n = if cfg!(debug_assertions) { 3000 } else { 30_000 };
    for iter in 0..n {
        let alpha = iter % 3 == 0;
        let noise = (iter % 5) as u32 * 12 + 1;
        let base = [rng.byte(), rng.byte(), rng.byte(), rng.byte()];
        let dx = (rng.next() % 9) as i32 - 4;
        let dy = (rng.next() % 9) as i32 - 4;
        let mut px = [[0u8; 4]; 16];
        for (i, p) in px.iter_mut().enumerate() {
            let (x, y) = ((i & 3) as i32, (i >> 2) as i32);
            for k in 0..4 {
                let edge = if iter % 2 == 0 && (x + y) > 3 { 90 } else { 0 };
                let r = (rng.next() % noise) as i32;
                let v = i32::from(base[k]) + (x * dx - y * dy) * (k as i32 + 1) + edge * ((k as i32) - 1) + r;
                p[k] = v.clamp(0, 255) as u8;
            }
            if !alpha {
                p[3] = 255;
            }
        }
        let mut bc7 = [0u8; 16];
        if alpha {
            fast_pack_bc7_auto_rgba(&mut bc7, &px, C_PACK_BC7_FLAG_DEFAULT);
        } else {
            fast_pack_bc7_auto_rgb(&mut bc7, &px, C_PACK_BC7_FLAG_DEFAULT);
        }
        let mode = determine_bc7_mode(&bc7);
        mode_hits[mode as usize] += 1;
        let mut bc7_px = [[0u8; 4]; 16];
        assert!(unpack_bc7(&bc7, &mut bc7_px));
        let mut astc = [0u8; 16];
        assert!(fast_pack_astc_from_bc7(&mut astc, &bc7, 0), "bc7 {bc7:02X?}");
        let dec = decode_astc(&astc);
        total.0 += sse(&bc7_px, &dec);
        total.1 += 64;
        per_mode[mode as usize].0 += sse(&bc7_px, &dec);
        per_mode[mode as usize].1 += 64;
        // The log form agrees with the physical one.
        let mut log = LogAstcBlock::default();
        assert!(fast_pack_astc_from_bc7_log(&mut log, &bc7, 0));
        assert_eq!(pack_astc_block_quiet(&log, 0, None).unwrap().vals, astc);
    }
    // Measured (debug, these 3000 blocks): modes 0-7 28.8 / 41.3 / 30.1 / 48.3 / 36.1 / 43.0 / 47.6 / 35.6 dB, all
    // 37.0 dB (3-subset endpoint quantization is the C++'s "brutal" case). Floors well below, to catch gross errors.
    for (m, &(e, c)) in per_mode.iter().enumerate() {
        assert!(c > 0, "BC7 mode {m} never produced: {mode_hits:?}");
        let p = psnr(e, c);
        assert!(p > 26.0, "mode {m}: BC7 -> ASTC PSNR vs the BC7 decode {p:.2}");
    }
    let p = psnr(total.0, total.1);
    assert!(p > 35.0, "BC7 -> ASTC PSNR vs the BC7 decode {p:.2} ({mode_hits:?})");
}

/// Random 16-byte blocks of every mode (random partitions, endpoints, weights): never a panic; every valid block
/// (first byte != 0) transcodes (latent or via the re-encode fallback) to a block that unpacks and decodes.
#[test]
fn bc7_transcode_random_blocks() {
    let mut rng = Rng(0xC0FF_EE11);
    let n: u32 = if cfg!(debug_assertions) { 20_000 } else { 200_000 };
    let mut latent = 0u32;
    let mut mode_hits = [0u32; 8];
    for iter in 0..n {
        let mut bc7: Bc7Block = core::array::from_fn(|_| rng.byte());
        let sel = iter % 10;
        match sel {
            0..8 => {
                // a single mode bit: mode `sel` with random fields
                bc7[0] = (bc7[0] & !((2u8 << sel).wrapping_sub(1))) | (1 << sel);
            }
            8 => {
                bc7[0] = 0; // invalid
            }
            _ => {}
        }
        let mut astc = [0xAAu8; 16];
        let ok = fast_pack_astc_from_bc7(&mut astc, &bc7, 0);
        assert_eq!(ok, bc7[0] != 0, "bc7 {bc7:02X?}");
        if ok {
            mode_hits[determine_bc7_mode(&bc7) as usize] += 1;
            let _ = decode_astc(&astc);
            let mut log = LogAstcBlock::default();
            if fast_pack_astc_from_bc7_log_with_pixels(&bc7, &mut log, None) {
                latent += 1;
            } else {
                assert!(matches!(determine_bc7_mode(&bc7), 0..=3 | 7), "only 2/3-subset modes fall back");
            }
        } else {
            assert_eq!(astc, [0; 16]);
            let mut log = LogAstcBlock::default();
            assert!(!fast_pack_astc_from_bc7_log(&mut log, &bc7, 0));
            assert!(log.error_flag);
        }
    }
    assert!(mode_hits.iter().all(|&h| h > 0), "{mode_hits:?}");
    assert!(latent > n / 2, "latent transcodes {latent} of {n}");
}

/// Unmappable 2/3-subset patterns: the latent transcode fails with the error flag, the full transcode re-encodes.
#[test]
fn unmappable_patterns_fall_back() {
    // Mode 1 (bit 1), pattern 16 (no ASTC equivalent: S_BC7_2SUBSETS_TO_COMMON_PATTERN[16] == -1).
    let mut bc7 = [0u8; 16];
    bc7[0] = 0b10 | (16 << 2);
    let mut log = LogAstcBlock::default();
    assert!(!fast_pack_astc_from_bc7_log_with_pixels(&bc7, &mut log, None));
    assert!(log.error_flag);
    assert!(fast_pack_astc_from_bc7_log(&mut log, &bc7, 0));
    assert!(!log.error_flag);
    // Mode 7 (bit 7), pattern 60 (>= 53).
    let mut bc7 = [0u8; 16];
    bc7[0] = 0x80;
    bc7[1] = 60;
    assert!(!fast_pack_astc_from_bc7_log_with_pixels(&bc7, &mut log, None));
    assert!(log.error_flag);
    let mut astc = [0u8; 16];
    assert!(fast_pack_astc_from_bc7(&mut astc, &bc7, 0));
    // Mode 0 (bit 0), pattern 0: not one of the 11 common 3-subset patterns.
    let bc7 = [1u8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0];
    assert!(!fast_pack_astc_from_bc7_log_with_pixels(&bc7, &mut log, Some(&[[0; 4]; 16])));
    assert!(log.error_flag);
}

/// Mode 5 blocks with all-equal weights become void extents of the BC7 block's color.
#[test]
fn solid_mode5_block_is_void_extent() {
    for c in [[10u8, 20, 30, 255], [255, 0, 128, 7]] {
        let mut bc7 = [0u8; 16];
        bc7f::bc7f::pack::pack_mode5_solid(&mut bc7, &c);
        assert_eq!(determine_bc7_mode(&bc7), 5);
        let mut log = LogAstcBlock::default();
        assert!(fast_pack_astc_from_bc7_log_with_pixels(&bc7, &mut log, None));
        assert!(log.solid_color_flag_ldr);
        let mut bc7_px = [[0u8; 4]; 16];
        assert!(unpack_bc7(&bc7, &mut bc7_px));
        let mut astc = [0u8; 16];
        assert!(fast_pack_astc_from_bc7(&mut astc, &bc7, 0));
        assert_eq!(decode_astc(&astc), bc7_px);
    }
}

#[test]
fn block_array_helper() {
    let mut rng = Rng(9);
    let mut src = Vec::new();
    for i in 0..64 {
        let px: [ColorRgba; 16] = core::array::from_fn(|_| [rng.byte(), rng.byte(), 50, 255]);
        let mut b = [0u8; 16];
        fast_pack_bc7_auto_rgba(&mut b, &px, C_PACK_BC7_FLAG_DEFAULT);
        if i == 5 {
            b = [0; 16];
        }
        src.extend_from_slice(&b);
    }
    let (out, invalid) = bc7_to_astc_4x4_blocks(&src, 0).unwrap();
    assert_eq!((out.len(), invalid), (src.len(), 1));
    for (s, d) in src.chunks_exact(16).zip(out.chunks_exact(16)) {
        let mut one = [0u8; 16];
        let ok = fast_pack_astc_from_bc7(&mut one, s.try_into().unwrap(), 0);
        assert_eq!(&one[..], d);
        assert_eq!(ok, s[0] != 0);
    }
    assert!(bc7_to_astc_4x4_blocks(&src[..15], 0).is_none());
    assert_eq!(bc7_to_astc_4x4_blocks(&[], 0), Some((Vec::new(), 0)));
}

#[test]
fn convert_flags_report_clamping() {
    use crate::xuastc::endpoints::convert_endpoints_across_cems_flags as conv;
    let r = BISE_256_LEVELS;
    let (mut bc, mut bo) = (true, true);
    let mut out = [0u8; 6];
    // A small difference fits base+offset: no clamp.
    assert!(conv(8, r, &[100, 110, 100, 110, 100, 110], 9, r, &mut out, true, true, true, &mut bc, &mut bo));
    assert!(!bo);
    // A large difference does not.
    assert!(conv(8, r, &[0, 200, 0, 200, 0, 200], 9, r, &mut out, true, true, true, &mut bc, &mut bo));
    assert!(bo);
    // Blue contraction of (255, 0, 0) - (0, 0, 0): 2 * 0 - 255 < 0 clamps.
    assert!(conv(8, r, &[0, 255, 0, 0, 0, 0], 8, r, &mut out, true, true, false, &mut bc, &mut bo));
    assert!(bc && !bo);
}

/// Regression test for C++ commit `f6f31bd7`: unmappable BC7 blocks falling back with `bc7f_override_flags == 0`
/// MUST use `FAST_PACK_ASTC_DEFAULT_BC7F_FLAGS`, NOT `C_PACK_BC7_FLAG_ASTC_COMPATIBLE` alone.
#[test]
fn unmappable_fallback_preserves_default_flags_when_zero() {
    // Build a high-contrast 2-subset Mode 1 block on unmappable pattern 16 (S_BC7_2SUBSETS_TO_COMMON_PATTERN[16] == -1)
    // with two very distinct saturated subsets so full default flags (2-subset/dual-plane/pbit-opt) produce a
    // different and much higher-PSNR ASTC block than C_PACK_BC7_FLAG_ASTC_COMPATIBLE alone (trivial Mode 6).
    let mut lb = LogBc7Block { m_mode: 1, m_pattern_index: 16, ..LogBc7Block::default() };
    // Subset 0: deep red -> bright yellow; Subset 1: deep blue -> bright cyan.
    lb.m_endpoints[0][0] = [5, 0, 0, 255];
    lb.m_endpoints[0][1] = [63, 60, 0, 255];
    lb.m_endpoints[1][0] = [0, 0, 5, 255];
    lb.m_endpoints[1][1] = [0, 60, 63, 255];
    lb.m_pbits[0] = 1;
    lb.m_pbits[1] = 1;
    for i in 0..16 {
        lb.m_weights[0][i] = ((i & 3) * 2) as u8; // 0, 2, 4, 6 (3-bit weights, anchor 0 = 0 < 4)
    }
    // Ensure subset 1 anchor weight has MSB = 0 as well.
    let anchor1 = G_BC7_TABLE_ANCHOR_INDEX_SECOND_SUBSET[16] as usize;
    lb.m_weights[0][anchor1] = 2;

    let mut bc7 = [0u8; 16];
    assert!(bc7f::bc7u::pack_bc7(&lb, &mut bc7));
    assert_eq!(determine_bc7_mode(&bc7), 1);

    let mut log = LogAstcBlock::default();
    assert!(!fast_pack_astc_from_bc7_log_with_pixels(&bc7, &mut log, None));
    assert!(log.error_flag);

    let mut bc7_px = [[0u8; 4]; 16];
    assert!(unpack_bc7(&bc7, &mut bc7_px));

    let mut astc_zero = [0u8; 16];
    let mut astc_direct_default = [0u8; 16];
    let mut astc_compat_only = [0u8; 16];
    let mut astc_direct_compat = [0u8; 16];

    assert!(fast_pack_astc_from_bc7(&mut astc_zero, &bc7, 0));
    assert!(fast_pack_astc(&mut astc_direct_default, &bc7_px, 0));
    assert_eq!(astc_zero, astc_direct_default, "flags=0 fallback must match fast_pack_astc(..., 0)");

    assert!(fast_pack_astc_from_bc7(&mut astc_compat_only, &bc7, C_PACK_BC7_FLAG_ASTC_COMPATIBLE));
    assert!(fast_pack_astc(&mut astc_direct_compat, &bc7_px, C_PACK_BC7_FLAG_ASTC_COMPATIBLE));
    assert_eq!(astc_compat_only, astc_direct_compat);

    assert_ne!(
        astc_zero, astc_compat_only,
        "flags=0 fallback must not collapse to C_PACK_BC7_FLAG_ASTC_COMPATIBLE alone"
    );
    let sse_zero = sse(&bc7_px, &decode_astc(&astc_zero));
    let sse_compat = sse(&bc7_px, &decode_astc(&astc_compat_only));
    assert!(sse_zero < sse_compat, "default fallback SSE ({sse_zero}) should beat compat-only ({sse_compat})");
}

/// Stage A-C tables, dequantized weight LUT helpers, and analytical Mode 4 Q4/Q5/Q6 selector.
#[test]
fn stage_ac_tables_and_helpers() {
    let tabs = astc_transcode_tables();
    let mut rng = Rng(0xA57C_0001);

    // eval_block2_deq_lut must agree with eval_block_deq64 using S_ASTC_W2_64.
    let mut w2_tab16 = [0u8; 16];
    w2_tab16[..4].copy_from_slice(&S_ASTC_W2_64);
    for _ in 0..500 {
        let w: [u8; 16] = core::array::from_fn(|_| rng.byte() & 3);
        let (mut a34, mut am34, mut a43, mut am43) = (0, 0, 0, 0);
        let (mut b34, mut bm34, mut b43, mut bm43) = (0, 0, 0, 0);
        eval_block2_deq_lut(&w, &mut a34, &mut am34, &mut a43, &mut am43);
        eval_block_deq64(&w, &w2_tab16, &mut b34, &mut bm34, &mut b43, &mut bm43);
        assert_eq!((a34, am34, a43, am43), (b34, bm34, b43, bm43));
    }

    // Verify select_mode4_q_analytical exercises all 3 precision choices (Q4=0, Q5=1, Q6=2).
    for opaque in [true, false] {
        let mut seen = [false; 3];
        for iter in 0..4000u32 {
            let mut ep: [ColorRgba; 2] = [
                [rng.byte(), rng.byte(), rng.byte(), if opaque { 255 } else { rng.byte() }],
                [rng.byte(), rng.byte(), rng.byte(), if opaque { 255 } else { rng.byte() }],
            ];
            if iter % 3 == 0 {
                // Force high span on one plane to exercise Q5 / Q6.
                ep[0] = [0, 0, 0, if opaque { 255 } else { 0 }];
                ep[1] = [255, 255, 255, 255];
            }
            let index_mode = iter & 1;
            let ccs = if opaque { iter % 3 } else { iter & 3 };
            let w: [u8; 16] = core::array::from_fn(|_| rng.byte() & if index_mode != 0 { 7 } else { 3 });
            let aw: [u8; 16] = core::array::from_fn(|_| rng.byte() & if index_mode != 0 { 3 } else { 7 });
            let q = select_mode4_q_analytical(&ep, &w, &aw, index_mode, ccs, opaque);
            assert!((0..=2).contains(&q));
            seen[q as usize] = true;
        }
        assert!(seen.iter().all(|&s| s), "opaque={opaque}: not all Q4/Q5/Q6 hit: {seen:?}");
    }

    // Spot-check ep_err tables match endpoint_tab.
    for (rng_id, lut) in [
        (BISE_160_LEVELS, &tabs.ep_err_160),
        (BISE_48_LEVELS, &tabs.ep_err_48),
        (BISE_16_LEVELS, &tabs.ep_err_16),
        (BISE_8_LEVELS, &tabs.ep_err_8),
    ] {
        let et = endpoint_tab(rng_id);
        for v in 0..256usize {
            assert_eq!(i32::from(lut[v]), i32::from(et.ise_to_val[et.val_to_ise[v] as usize]) - v as i32);
        }
    }
}

/// Stage C Mode 4/5 constant-CCS single-plane fast path (incl. Mode 4 `index_mode=1` RGBA at `BISE_192_LEVELS`) and
/// Mode 4/5 solid void-extent fast path.
#[test]
fn mode4_5_const_ccs_and_solid_paths() {
    let mut rng = Rng(0x4545_9999);
    for mode in [4u32, 5u32] {
        let ep_mask = if mode == 4 { 31u8 } else { 127u8 };
        let a_mask = if mode == 4 { 63u8 } else { 255u8 };
        for rot in 0..4u32 {
            for index_mode in 0..if mode == 4 { 2u32 } else { 1u32 } {
                for opaque in [false, true] {
                    // 1. Constant-CCS non-solid block -> single-plane ASTC block
                    let mut lb = LogBc7Block {
                        m_mode: mode as i8,
                        m_dp_rotation_index: rot as u8,
                        m_mode4_index_selector: index_mode as u8,
                        ..LogBc7Block::default()
                    };
                    for e in 0..2 {
                        for c in 0..3 {
                            lb.m_endpoints[0][e][c] = rng.byte() & ep_mask;
                        }
                        lb.m_endpoints[0][e][3] = rng.byte() & a_mask;
                    }
                    if opaque {
                        if rot == 0 {
                            lb.m_endpoints[0][0][3] = a_mask;
                            lb.m_endpoints[0][1][3] = a_mask;
                        } else {
                            let cr = (rot - 1) as usize;
                            lb.m_endpoints[0][0][cr] = ep_mask;
                            lb.m_endpoints[0][1][cr] = ep_mask;
                        }
                    }
                    // Separate channel before rotation is channel 3 -> make constant!
                    lb.m_endpoints[0][1][3] = lb.m_endpoints[0][0][3];
                    // Varying weights (anchor 0 has MSB 0)
                    let p1_mask = if mode == 4 { 7u8 } else { 3u8 };
                    for k in 0..16 {
                        lb.m_weights[0][k] = if k == 0 { 0 } else { (k as u8) & 3 };
                        lb.m_weights[1][k] = if k == 0 { 0 } else { (k as u8) & p1_mask };
                    }

                    let mut bc7 = [0u8; 16];
                    assert!(bc7f::bc7u::pack_bc7(&lb, &mut bc7));
                    let mut log = LogAstcBlock::default();
                    assert!(fast_pack_astc_from_bc7_log_with_pixels(&bc7, &mut log, None));
                    assert!(!log.solid_color_flag_ldr);
                    assert!(
                        !log.dual_plane,
                        "const-CCS must emit single-plane (mode={mode} rot={rot} im={index_mode})"
                    );
                    assert_eq!(log.num_partitions, 1);
                    if !opaque && mode == 4 && index_mode == 1 {
                        assert_eq!(u32::from(log.endpoint_ise_range), BISE_192_LEVELS);
                        assert_eq!(u32::from(log.weight_ise_range), BISE_8_LEVELS);
                    }
                    let mut astc = [0u8; 16];
                    assert!(fast_pack_astc_from_bc7(&mut astc, &bc7, 0));
                    let _ = decode_astc(&astc);

                    // 2. Solid Mode 4/5 block -> void-extent matching unpack_bc7 exactly
                    for k in 0..16 {
                        lb.m_weights[0][k] = 1;
                        lb.m_weights[1][k] = if mode == 4 { 3 } else { 2 };
                    }
                    assert!(bc7f::bc7u::pack_bc7(&lb, &mut bc7));
                    let mut bc7_px = [[0u8; 4]; 16];
                    assert!(unpack_bc7(&bc7, &mut bc7_px));
                    assert!(fast_pack_astc_from_bc7_log_with_pixels(&bc7, &mut log, None));
                    assert!(log.solid_color_flag_ldr, "solid mode {mode} rot={rot} im={index_mode}");
                    assert!(fast_pack_astc_from_bc7(&mut astc, &bc7, 0));
                    assert_eq!(decode_astc(&astc), bc7_px);
                }
            }
        }
    }
}

/// Stage A-B Mode 6 & Mode 7 `SpanV2` grid selection and Mode 1/3 exact-infill grid selection.
#[test]
fn stage_ab_grid_selection_paths() {
    // Mode 6 opaque with 1D horizontal gradient -> 3x4 or 4x3 grid at BISE_256_LEVELS.
    let mut lb6 = LogBc7Block { m_mode: 6, m_pbits: [0, 1, 0, 0, 0, 0], ..LogBc7Block::default() };
    lb6.m_endpoints[0][0] = [50, 60, 70, 127];
    lb6.m_endpoints[0][1] = [55, 65, 75, 127];
    for i in 0..16 {
        lb6.m_weights[0][i] = ((i & 3) * 5) as u8; // flat vertically -> 4x3 exact
    }
    let mut bc7 = [0u8; 16];
    assert!(bc7f::bc7u::pack_bc7(&lb6, &mut bc7));
    let mut log = LogAstcBlock::default();
    assert!(fast_pack_astc_from_bc7_log_with_pixels(&bc7, &mut log, None));
    assert_eq!((log.grid_width, log.grid_height), (4, 3));
    assert_eq!(u32::from(log.endpoint_ise_range), BISE_256_LEVELS);

    // High-span checkerboard Mode 6 -> 4x4 grid at BISE_192_LEVELS.
    lb6.m_endpoints[0][0] = [0, 0, 0, 127];
    lb6.m_endpoints[0][1] = [127, 127, 127, 127];
    for i in 0..16 {
        lb6.m_weights[0][i] = if ((i & 3) ^ (i >> 2)) & 1 != 0 { 15 } else { 0 };
    }
    assert!(bc7f::bc7u::pack_bc7(&lb6, &mut bc7));
    assert!(fast_pack_astc_from_bc7_log_with_pixels(&bc7, &mut log, None));
    assert_eq!((log.grid_width, log.grid_height), (4, 4));
    assert_eq!(u32::from(log.endpoint_ise_range), BISE_192_LEVELS);
}
