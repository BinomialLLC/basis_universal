// bc7u/tests.rs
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

//! Unit tests of the BC7 decoder: hand-derived golden blocks (BC7 spec bit layouts), the physical <-> logical round
//! trip, logical vs direct decoding, and no-panic sweeps over random blocks.

#![allow(clippy::cast_possible_truncation)]

use super::*;
use crate::bc7f::pack::pack_mode5_solid;

/// A 64-bit LCG (Knuth MMIX constants); the top bits are used.
struct Lcg(u64);

impl Lcg {
    fn next_u32(&mut self) -> u32 {
        self.0 = self.0.wrapping_mul(6_364_136_223_846_793_005).wrapping_add(1_442_695_040_888_963_407);
        (self.0 >> 32) as u32
    }

    fn block(&mut self) -> Bc7Block {
        let mut b = [0u8; 16];
        for chunk in b.chunks_mut(4) {
            chunk.copy_from_slice(&self.next_u32().to_le_bytes());
        }
        b
    }

    fn below(&mut self, n: u32) -> u32 {
        self.next_u32() % n
    }
}

/// Sets the `n`-bit field at bit `ofs` of a block (BC7 bit order: LSB of byte 0 first). Independent of the decoder.
fn set_bits(b: &mut Bc7Block, ofs: u32, n: u32, v: u32) {
    for i in 0..n {
        let bit = ofs + i;
        if (v >> i) & 1 != 0 {
            b[(bit >> 3) as usize] |= 1 << (bit & 7);
        } else {
            b[(bit >> 3) as usize] &= !(1 << (bit & 7));
        }
    }
}

/// A random block of the given mode (byte 0's lowest set bit forced to `mode`).
fn random_block_of_mode(rng: &mut Lcg, mode: u32) -> Bc7Block {
    let mut b = rng.block();
    set_bits(&mut b, 0, mode + 1, 1 << mode);
    b
}

// ---- golden blocks (fields placed by hand per the BC7 spec) ----

#[test]
fn golden_mode6() {
    // Mode 6: mode 7 bits (bit 6 set), R0 R1 G0 G1 B0 B1 A0 A1 (7 bits each, from bit 7), P0 (63), P1 (64), indices
    // from bit 65 (texel 0: 3 bits, the rest 4 bits).
    let mut b = [0u8; 16];
    set_bits(&mut b, 0, 7, 0x40);
    let fields = [0x40, 0x20, 1, 2, 3, 4, 127, 126]; // r0 r1 g0 g1 b0 b1 a0 a1
    for (k, &f) in fields.iter().enumerate() {
        set_bits(&mut b, 7 + 7 * k as u32, 7, f);
    }
    set_bits(&mut b, 63, 1, 1); // p0
    set_bits(&mut b, 64, 1, 0); // p1
    // texel i gets index i (texel 0: 0)
    let mut ofs = 65;
    for i in 0..16u32 {
        let n = if i == 0 { 3 } else { 4 };
        set_bits(&mut b, ofs, n, i);
        ofs += n;
    }
    assert_eq!(ofs, 128);

    // Endpoints: lo = (v << 1) | 1 = (129, 3, 7, 255), hi = (v << 1) | 0 = (64, 4, 8, 252).
    let mut px = [[0u8; 4]; 16];
    assert!(unpack_bc7(&b, &mut px));
    assert_eq!(px[0], [129, 3, 7, 255]); // weight 0
    assert_eq!(px[15], [64, 4, 8, 252]); // weight 64
    // weight 34: R (129 * 30 + 64 * 34 + 32) >> 6 = 6078 >> 6 = 94; G (90 + 136 + 32) >> 6 = 4;
    // B (210 + 272 + 32) >> 6 = 8; A (7650 + 8568 + 32) >> 6 = 253
    assert_eq!(px[8], [94, 4, 8, 253]);

    // The named offsets match the spec layout used above.
    assert_eq!(
        [M6_R0_OFS, M6_R1_OFS, M6_G0_OFS, M6_G1_OFS, M6_B0_OFS, M6_B1_OFS, M6_A0_OFS, M6_A1_OFS],
        [7, 14, 21, 28, 35, 42, 49, 56]
    );
    assert_eq!((M6_P0_OFS, M6_P1_OFS), (63, 64));
    for i in 1..16 {
        assert_eq!(M6_INDEX_OFS[i], M6_INDEX_OFS[i - 1] + M6_INDEX_BITS[i - 1]);
    }
    assert_eq!(M6_INDEX_OFS[15] + M6_INDEX_BITS[15], 128);

    // The logical path reads the same fields with fetch_bits().
    let mut log = LogBc7Block::default();
    assert!(unpack_bc7_log(&b, &mut log));
    assert_eq!(log.m_endpoints[0][0], [0x40, 1, 3, 127]);
    assert_eq!(log.m_endpoints[0][1], [0x20, 2, 4, 126]);
    assert_eq!(log.m_pbits[..2], [1, 0]);
    assert_eq!(log.m_weights[0], core::array::from_fn(|i| i as u8));
}

#[test]
fn golden_mode6_field_isolation() {
    // Each single field bit set alone must move exactly the expected output.
    let mut base = [0u8; 16];
    set_bits(&mut base, 0, 7, 0x40);
    let mut px = [[0u8; 4]; 16];
    assert!(unpack_bc7(&base, &mut px));
    assert!(px.iter().all(|p| *p == [0, 0, 0, 0]));

    // p1 alone: every endpoint-1 component is 1; texels at weight 0 stay 0.
    let mut b = base;
    set_bits(&mut b, 64, 1, 1);
    assert!(unpack_bc7(&b, &mut px));
    assert_eq!(px[0], [0, 0, 0, 0]);

    // texel 5's index field (bits 84-87) = 15 -> texel 5 = endpoint 1; with a1 = 127, p1 = 1 -> A = 255.
    let mut b = base;
    set_bits(&mut b, 56, 7, 127);
    set_bits(&mut b, 64, 1, 1);
    set_bits(&mut b, 84, 4, 15);
    assert!(unpack_bc7(&b, &mut px));
    for (i, p) in px.iter().enumerate() {
        assert_eq!(*p, if i == 5 { [1, 1, 1, 255] } else { [0, 0, 0, 0] }, "texel {i}");
    }

    // Mode field must be exactly 64: a set bit below bit 6 makes it another mode.
    assert_eq!(determine_bc7_mode(&base), 6);
    let mut b = base;
    b[0] |= 1;
    assert_eq!(determine_bc7_mode(&b), 0);
    assert!(!unpack_bc7_mode6(&b, &mut px));
}

#[test]
fn golden_mode5_rotation() {
    // Mode 5: mode 6 bits (bit 5), rotation 2 bits (6-7), R0 R1 G0 G1 B0 B1 7 bits each (8-49), A0 A1 8 bits each
    // (50-65), color indices 31 bits (66-96), alpha indices 31 bits (97-127).
    let mut b = [0u8; 16];
    set_bits(&mut b, 0, 6, 0x20);
    set_bits(&mut b, 6, 2, 1); // rotation 1: swap R and A
    set_bits(&mut b, 8, 7, 127); // R0 -> 255
    set_bits(&mut b, 58, 8, 255); // A1
    // alpha indices: texel 0 = 1 (1 bit), others 3
    set_bits(&mut b, 97, 1, 1);
    for i in 1..16 {
        set_bits(&mut b, 98 + 2 * (i - 1), 2, 3);
    }
    let mut px = [[0u8; 4]; 16];
    assert!(unpack_bc7(&b, &mut px));
    // texel 0: alpha (255 * 21 + 32) >> 6 = 84, swapped with R (255)
    assert_eq!(px[0], [84, 0, 0, 255]);
    for p in &px[1..] {
        assert_eq!(*p, [255, 0, 0, 255]);
    }
    assert_eq!(determine_bc7_mode_4_or_5_rotation(&b), 1);
    assert_eq!(determine_bc7_mode_4_index_mode(&b), -1);
}

#[test]
fn golden_mode3_partition0() {
    // Mode 3: mode 4 bits (bit 3), partition 6 bits (4-9), R (4 x 7 bits: s0 lo, s0 hi, s1 lo, s1 hi) 10-37, G 38-65,
    // B 66-93, 4 p-bits 94-97, indices 98-127. Partition 0 = columns {0,1} subset 0, {2,3} subset 1.
    let mut b = [0u8; 16];
    set_bits(&mut b, 0, 4, 8);
    set_bits(&mut b, 10, 7, 127); // subset 0 lo R
    set_bits(&mut b, 94, 1, 1); // p-bit of subset 0 lo
    let mut px = [[0u8; 4]; 16];
    assert!(unpack_bc7(&b, &mut px));
    for (i, p) in px.iter().enumerate() {
        let expect = if (i & 3) < 2 { [255, 1, 1, 255] } else { [0, 0, 0, 255] };
        assert_eq!(*p, expect, "texel {i}");
    }
}

#[test]
fn golden_mode0_and_mode4() {
    // Mode 0: mode 1 bit, partition 4 bits (1-4), R G B 6 endpoints x 4 bits each (5-76), 6 p-bits (77-82), indices.
    // Partition 0 (third_subset tables) all-zero weights: texel = its subset's lo endpoint.
    let mut b = [0u8; 16];
    set_bits(&mut b, 0, 1, 1);
    set_bits(&mut b, 5, 4, 15); // subset 0 lo R
    set_bits(&mut b, 77, 1, 1); // p-bit subset 0 lo -> R = (15 << 1 | 1) = 31 -> 5 bits -> 255
    let mut px = [[0u8; 4]; 16];
    assert!(unpack_bc7(&b, &mut px));
    // subset 0 lo G = B = 0 with p-bit 1 -> (0 << 1 | 1) << 3 | (1 >> 2) = 8
    for i in 0..16 {
        let s = G_BC7_PARTITION3[i];
        assert_eq!(px[i], if s == 0 { [255, 8, 8, 255] } else { [0, 0, 0, 255] });
    }

    // Mode 4: mode 5 bits (bit 4), rotation 2 bits, index mode 1 bit (7), R0 R1 G0 G1 B0 B1 5 bits (8-37), A0 A1 6 bits
    // (38-49), 2-bit indices (50-80), 3-bit indices (81-127). Index mode 1: RGB uses the 3-bit indices.
    let mut b = [0u8; 16];
    set_bits(&mut b, 0, 5, 16);
    set_bits(&mut b, 7, 1, 1);
    set_bits(&mut b, 13, 5, 31); // R1 -> 255
    set_bits(&mut b, 44, 6, 63); // A1 -> 255
    // texel 1: 2-bit index 3 (alpha), 3-bit index 7 (RGB)
    set_bits(&mut b, 50 + 1, 2, 3);
    set_bits(&mut b, 81 + 2, 3, 7);
    assert!(unpack_bc7(&b, &mut px));
    assert_eq!(px[0], [0, 0, 0, 0]);
    assert_eq!(px[1], [255, 0, 0, 255]);
    assert_eq!(determine_bc7_mode_4_index_mode(&b), 1);
}

#[test]
fn invalid_block_is_rejected_untouched() {
    let b = [0u8; 16];
    let mut px = [[7u8; 4]; 16];
    assert!(!unpack_bc7(&b, &mut px));
    assert_eq!(px, [[7u8; 4]; 16]);
    assert_eq!(determine_bc7_mode(&b), -1);
    let mut log = LogBc7Block::default();
    assert!(!unpack_bc7_log(&b, &mut log));
    assert_eq!(log.m_mode, -1);
}

// ---- logical layer ----

#[test]
fn log_round_trip_and_decode_match_random() {
    let mut rng = Lcg(0x1234_5678_9ABC_DEF0);
    for iter in 0..200_000u32 {
        let b = random_block_of_mode(&mut rng, iter & 7);

        let mut log = LogBc7Block::default();
        assert!(unpack_bc7_log(&b, &mut log));
        assert!(validate_log_blk(&log), "{b:02x?}");

        // physical -> logical -> physical is lossless
        let mut packed = [0u8; 16];
        assert!(pack_bc7(&log, &mut packed));
        assert_eq!(packed, b, "mode {}", iter & 7);

        // logical decode == direct decode
        let mut px_direct = [[0u8; 4]; 16];
        let mut px_log = [[0u8; 4]; 16];
        assert!(unpack_bc7(&b, &mut px_direct));
        assert!(unpack_bc7_log_to_pixels(&log, &mut px_log));
        assert_eq!(px_direct, px_log, "{b:02x?}");

        // texel decode == block decode
        for y in 0..4 {
            for x in 0..4 {
                let mut t = [0u8; 4];
                assert!(unpack_bc7_texel(&log, &mut t, x, y));
                assert_eq!(t, px_log[(x + y * 4) as usize]);
            }
        }

        // canonicalize is lossless in pixel space, and so is packing the result (endpoint swaps in the packers)
        let mut canon = log;
        canonicalize_endpoints(&mut canon);
        assert!(validate_log_blk(&canon));
        let mut px_canon = [[0u8; 4]; 16];
        assert!(unpack_bc7_log_to_pixels(&canon, &mut px_canon));
        assert_eq!(px_canon, px_direct);
        let mut packed2 = [0u8; 16];
        assert!(pack_bc7(&canon, &mut packed2));
        let mut px_packed2 = [[0u8; 4]; 16];
        assert!(unpack_bc7(&packed2, &mut px_packed2));
        assert_eq!(px_packed2, px_direct);

        assert!(compare_block_full(&log, &log));
        assert!(compare_block_configs(&log, &canon, true));
    }
}

/// A random valid logical block of `mode`: every field in range, anchor weights may have their MSB set.
fn random_valid_log_blk(rng: &mut Lcg, mode: u32) -> LogBc7Block {
    let mut log = LogBc7Block::default();
    init_log_blk(&mut log, mode);
    log.m_pattern_index = rng.below(1 << log.m_pattern_bits) as u8;
    if log.m_num_planes == 2 {
        log.m_dp_rotation_index = rng.below(4) as u8;
        if mode == 4 {
            log.m_mode4_index_selector = rng.below(2) as u8;
        }
    }
    for s in 0..usize::from(log.m_num_partitions) {
        for e in 0..2 {
            for c in 0..4 {
                let bits = log.m_endpoint_bits[usize::from(c == 3)];
                log.m_endpoints[s][e][c] = rng.below(1 << bits) as u8;
            }
        }
    }
    for p in 0..usize::from(log.m_num_pbits) {
        log.m_pbits[p] = rng.below(2) as u8;
    }
    if log.m_shared_pbits {
        // nothing more: one p-bit per subset
    }
    for p in 0..usize::from(log.m_num_planes) {
        for w in 0..16 {
            log.m_weights[p][w] = rng.below(1 << log.m_weight_bits[p]) as u8;
        }
    }
    assert!(validate_log_blk(&log));
    log
}

#[test]
fn pack_any_valid_log_blk_is_lossless_in_pixels() {
    let mut rng = Lcg(42);
    for iter in 0..100_000u32 {
        let log = random_valid_log_blk(&mut rng, iter & 7);
        let mut px_log = [[0u8; 4]; 16];
        assert!(unpack_bc7_log_to_pixels(&log, &mut px_log));
        let mut phys = [0u8; 16];
        assert!(pack_bc7(&log, &mut phys));
        let mut px = [[0u8; 4]; 16];
        assert!(unpack_bc7(&phys, &mut px));
        assert_eq!(px, px_log, "{log:?}");
    }
}

#[test]
fn endpoint_dpcm_round_trip() {
    let mut rng = Lcg(7);
    for iter in 0..50_000u32 {
        let pred = random_valid_log_blk(&mut rng, iter & 7);
        let log = random_valid_log_blk(&mut rng, (iter >> 3) & 7);
        let pred_subset = rng.below(u32::from(pred.m_num_partitions));
        let subset = rng.below(u32::from(log.m_num_partitions));

        let mut residuals = [0u8; 8];
        let mut num_residuals = 0;
        let mut bits = [0u8; 2];
        let mut num_pbits = 0;
        let mut enc = log;
        endpoint_dpcm(
            false,
            &pred,
            pred_subset,
            &mut enc,
            subset,
            &mut residuals,
            &mut num_residuals,
            &mut bits,
            &mut num_pbits,
        );
        assert_eq!(enc, log);
        assert_eq!(num_residuals, log.get_num_comps() * 2);

        // decode into a block with the subset's endpoints / p-bits scrambled
        let mut dec = log;
        dec.m_endpoints[subset as usize] = [[0; 4]; 2];
        let npb = num_pbits as usize;
        for p in 0..npb {
            dec.m_pbits[subset as usize * npb + p] ^= 1;
        }
        endpoint_dpcm(
            true,
            &pred,
            pred_subset,
            &mut dec,
            subset,
            &mut residuals,
            &mut num_residuals,
            &mut bits,
            &mut num_pbits,
        );

        // components without endpoint bits decode as 0 (they were 0 in `log` too)
        assert_eq!(dec, log, "mode {} pred mode {}", log.m_mode, pred.m_mode);
    }
}

#[test]
fn weight_quant_tables() {
    for bits in 2..=4u32 {
        for i in 0..(1u32 << bits) {
            assert_eq!(u32::from(quant_weight(dequant_weight(i, bits), bits)), i);
        }
        assert_eq!(quant_weight(-5, bits), 0);
        assert_eq!(u32::from(quant_weight(1000, bits)), (1 << bits) - 1);
    }
    // ties go to the lower index: weights2 = 0, 21, 43, 64; 32 is 11 from 21 and 11 from 43
    assert_eq!(quant_weight(32, 2), 1);
}

#[test]
fn solid_blocks() {
    let mut rng = Lcg(99);
    for _ in 0..2000 {
        let c = rng.next_u32().to_le_bytes();
        let mut log = LogBc7Block::default();
        create_solid_blk(&mut log, &c);
        assert!(validate_log_blk(&log));
        assert!(is_solid_blk(&log));
        let mut px = [[0u8; 4]; 16];
        assert!(unpack_bc7_log_to_pixels(&log, &mut px));
        assert!(px.iter().all(|p| *p == c), "{c:?} {px:?}");

        let mut phys = [0u8; 16];
        pack_mode5_solid(&mut phys, &c);
        assert!(unpack_bc7(&phys, &mut px));
        assert!(px.iter().all(|p| *p == c));
        let mut phys2 = [0u8; 16];
        assert!(pack_bc7(&log, &mut phys2));
        assert_eq!(phys, phys2);
    }
}

#[test]
fn pack_endpoints_in_range() {
    let mut rng = Lcg(5);
    for iter in 0..20_000u32 {
        let mode = iter & 7;
        let src = [rng.next_u32().to_le_bytes(), rng.next_u32().to_le_bytes()];
        let fmt = G_ENDPOINT_FORMATS[mode as usize];
        for int in [false, true] {
            let mut dst = [[0u8; 4]; 2];
            let mut pb = [9u8; 2];
            if int {
                pack_endpoints_int(mode, &src, &mut dst, &mut pb);
            } else {
                pack_endpoints(mode, &src, &mut dst, &mut pb);
            }
            assert!(pb[0] <= 1 && pb[1] <= 1);
            for e in dst {
                for c in 0..3 {
                    assert!(u32::from(e[c]) < (1 << fmt.m_num_rgb_bits));
                }
                if fmt.m_num_a_bits != 0 {
                    assert!(u32::from(e[3]) < (1 << fmt.m_num_a_bits));
                }
            }
        }
    }
}

// ---- robustness ----

#[test]
fn random_blocks_never_panic() {
    let mut rng = Lcg(0xDEAD_BEEF);
    let n = if cfg!(debug_assertions) { 300_000 } else { 1_000_000 };
    for _ in 0..n {
        let b = rng.block();
        let mut px = [[0u8; 4]; 16];
        let ok = unpack_bc7(&b, &mut px);
        assert_eq!(ok, b[0] != 0);
        let mut log = LogBc7Block::default();
        assert_eq!(unpack_bc7_log(&b, &mut log), ok);
        let _ = determine_bc7_mode_4_index_mode(&b);
        let _ = determine_bc7_mode_4_or_5_rotation(&b);
    }
}

/// Random (mostly invalid) logical blocks: no panic in release builds (debug builds assert on these caller errors,
/// like the C++).
#[test]
fn random_log_blocks_never_panic_release() {
    // Caller-error inputs: Debug builds debug_assert on them (like the C++ Debug asserts), so this runs in release only.
    if cfg!(debug_assertions) {
        return;
    }
    let mut rng = Lcg(31337);
    for _ in 0..300_000 {
        let r = rng.block();
        let r2 = rng.block();
        let r3 = rng.block();
        let r4 = rng.block();
        let mut log = LogBc7Block {
            m_mode: r[0] as i8,
            m_num_partitions: r[1] % 5,
            m_pattern_bits: r[2],
            m_pattern_index: r[3],
            m_num_planes: r[4] % 4,
            m_dp_rotation_index: r[5] % 6,
            m_mode4_index_selector: r[6] % 3,
            m_endpoint_bits: [r[7] % 10, r[8] % 10],
            m_endpoints: [
                [[r2[0], r2[1], r2[2], r2[3]], [r2[4], r2[5], r2[6], r2[7]]],
                [[r2[8]; 4], [r2[9]; 4]],
                [[r2[10]; 4], [r2[11]; 4]],
            ],
            m_weight_bits: [r[9] % 6, r[10] % 6],
            m_weights: [r3, r4],
            m_num_pbits: r[11] % 8,
            m_shared_pbits: r[12] & 1 != 0,
            m_pbits: [r[13], r[14], r[15], 1, 0, 3],
        };
        let mut px = [[0u8; 4]; 16];
        let _ = unpack_bc7_log_to_pixels(&log, &mut px);
        let mut t = [0u8; 4];
        let _ = unpack_bc7_texel(&log, &mut t, r[0] as u32 & 7, r[1] as u32 & 7);
        let mut phys = [0u8; 16];
        let _ = pack_bc7(&log, &mut phys);
        let _ = validate_log_blk(&log);
        let _ = is_solid_blk(&log);
        let _ = compare_block_full(&log, &log);
        let mut e = [[0u8; 4]; 2];
        unpack_endpoints(&log, &mut e, u32::from(r[2] & 3));
        set_endpoints(&mut log, u32::from(r[3] & 3), &e, &[1, 0]);
        let mut res = [0u8; 8];
        let (mut nr, mut npb) = (0, 0);
        let mut pb = [0u8; 2];
        let pred = log;
        endpoint_dpcm(
            r[4] & 1 != 0,
            &pred,
            u32::from(r[5] & 3),
            &mut log,
            u32::from(r[6] & 3),
            &mut res,
            &mut nr,
            &mut pb,
            &mut npb,
        );
        canonicalize_endpoints(&mut log);
        let mut dst = [[0u8; 4]; 2];
        pack_endpoints(u32::from(r[7] & 15), &e, &mut dst, &mut pb);
        pack_endpoints_int(u32::from(r[8] & 15), &e, &mut dst, &mut pb);
        init_log_blk(&mut log, u32::from(r[9] & 15));
        let _ = quant_weight(i32::from(r[10]), u32::from(r[11] & 7));
        let _ = dequant_weight(u32::from(r[12]), u32::from(r[13] & 7));
    }
}

#[cfg(not(debug_assertions))]
#[test]
fn pack_bc7_invalid_blocks_zero_and_return_false_release() {
    for bad_mode in [-128i8, -1, 8, 9, 127] {
        let log = LogBc7Block { m_mode: bad_mode, ..LogBc7Block::default() };
        let mut phys = [0xA5u8; 16];
        assert!(!pack_bc7(&log, &mut phys), "mode {bad_mode} must return false");
        assert_eq!(phys, [0u8; 16], "mode {bad_mode} must zero the physical block");
    }

    for bad_sel in [2u8, 3, 255] {
        let mut log = LogBc7Block::default();
        init_log_blk(&mut log, 4);
        log.m_mode4_index_selector = bad_sel;
        let mut phys = [0x5Au8; 16];
        assert!(!pack_bc7(&log, &mut phys), "mode 4 selector {bad_sel} must return false");
        assert_eq!(phys, [0u8; 16], "mode 4 selector {bad_sel} must zero the physical block");
    }
}

#[cfg(debug_assertions)]
#[test]
#[should_panic(expected = "pack_bc7: invalid block")]
fn pack_bc7_mode_negative_asserts_in_debug() {
    let log = LogBc7Block { m_mode: -1, ..LogBc7Block::default() };
    let mut phys = [0xA5u8; 16];
    let _ = pack_bc7(&log, &mut phys);
}

#[cfg(debug_assertions)]
#[test]
#[should_panic(expected = "pack_bc7: bad mode 8")]
fn pack_bc7_mode_gt_7_asserts_in_debug() {
    let log = LogBc7Block { m_mode: 8, ..LogBc7Block::default() };
    let mut phys = [0xA5u8; 16];
    let _ = pack_bc7(&log, &mut phys);
}

#[cfg(debug_assertions)]
#[test]
#[should_panic(expected = "pack_bc7: mode 4 index selector 2 > 1")]
fn pack_bc7_mode4_bad_selector_asserts_in_debug() {
    let mut log = LogBc7Block::default();
    init_log_blk(&mut log, 4);
    log.m_mode4_index_selector = 2;
    let mut phys = [0x5Au8; 16];
    let _ = pack_bc7(&log, &mut phys);
}
