// deblock_tests.rs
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

//! Unit tests of the deblocking filter and policy (`deblock.rs`). The C++ cross-check (real `xuastc_deblock_filter`
//! on PCG32 images) is verified separately against the C++ transcoder.

// Test code: narrowing casts on values proven in range by the generators (and the C++ float expression itself).
#![allow(clippy::cast_possible_truncation, clippy::cast_sign_loss, clippy::cast_precision_loss)]

use super::*;

/// The serial filter into a new image (test helper over [`xuastc_deblock_filter_into`]).
fn xuastc_deblock_filter(g: &DeblockGeometry, src: &[u8]) -> Result<Vec<u8>, DeblockError> {
    let mut dst = vec![0; g.image_bytes()];
    xuastc_deblock_filter_into(g, src, &mut dst).map(|()| dst)
}

/// [`xuastc_deblock_filter_banded_into`] into a new image (test helper).
fn xuastc_deblock_filter_banded(
    g: &DeblockGeometry,
    src: &[u8],
    num_threads: u32,
    block_rows_per_band: u32,
) -> Result<Vec<u8>, DeblockError> {
    let mut dst = vec![0; g.image_bytes()];
    xuastc_deblock_filter_banded_into(g, src, &mut dst, num_threads, block_rows_per_band).map(|()| dst)
}

/// [`xuastc_deblock_filter_parallel_into`] into a new image (test helper).
fn xuastc_deblock_filter_parallel(
    g: &DeblockGeometry,
    src: &[u8],
    total_threads: u32,
) -> Result<Vec<u8>, DeblockError> {
    let mut dst = vec![0; g.image_bytes()];
    xuastc_deblock_filter_parallel_into(g, src, &mut dst, total_threads).map(|()| dst)
}

/// The 14 ASTC 2D block sizes (`astc_helpers::is_valid_block_size`).
const ASTC_SIZES: [(u32, u32); 14] = [
    (4, 4),
    (5, 4),
    (5, 5),
    (6, 5),
    (6, 6),
    (8, 5),
    (8, 6),
    (10, 5),
    (10, 6),
    (8, 8),
    (10, 8),
    (10, 10),
    (12, 10),
    (12, 12),
];

/// Tile sizes the filter accepts that are not ASTC sizes (generality of the port; the C++ only asserts >= 3).
const EXTRA_SIZES: [(u32, u32); 4] = [(3, 3), (3, 7), (13, 5), (16, 16)];

/// Small deterministic generator (splitmix64) for test images.
struct Rng(u64);

impl Rng {
    fn next(&mut self) -> u64 {
        self.0 = self.0.wrapping_add(0x9E37_79B9_7F4A_7C15);
        let mut z = self.0;
        z = (z ^ (z >> 30)).wrapping_mul(0xBF58_476D_1CE4_E5B9);
        z = (z ^ (z >> 27)).wrapping_mul(0x94D0_49BB_1331_11EB);
        z ^ (z >> 31)
    }

    fn below(&mut self, n: u32) -> u32 {
        (self.next() % u64::from(n)) as u32
    }

    fn image(&mut self, w: u32, h: u32, pattern: u32) -> Vec<u8> {
        let n = (w * h * 4) as usize;
        let solid = self.next().to_le_bytes();
        (0..n)
            .map(|i| {
                let b = self.next() as u8;
                match pattern {
                    0 => b,
                    1 => {
                        if b & 1 != 0 {
                            255
                        } else {
                            0
                        }
                    }
                    2 => solid[i % 4],
                    _ => {
                        if b & 0x80 != 0 {
                            0xF8 | (b & 7)
                        } else {
                            b & 7
                        }
                    }
                }
            })
            .collect()
    }
}

/// Direct transliteration of the C++ (`deblock_block_region_interior` + `xuastc_deblock_filter`, `basisu_transcoder.cpp`): int
/// coordinates, `get_clamped` / `set_clipped` on the whole image, every corner / edge value computed (also those
/// dropped by `set_clipped`), and the corner in the C++ float form. The port must match it byte for byte.
#[allow(clippy::many_single_char_names)]
fn reference(src: &[u8], w: u32, h: u32, fbw: u32, fbh: u32) -> Vec<u8> {
    let (wi, hi) = (i64::from(w), i64::from(h));
    let get = |x: i64, y: i64| -> [u32; 4] {
        let x = x.clamp(0, wi - 1);
        let y = y.clamp(0, hi - 1);
        let i = ((y * wi + x) * 4) as usize;
        [src[i].into(), src[i + 1].into(), src[i + 2].into(), src[i + 3].into()]
    };
    let mut dst = vec![0u8; src.len()];
    let mut set = |x: i64, y: i64, p: [u8; 4]| {
        if x < 0 || y < 0 || x >= wi || y >= hi {
            return;
        }
        let i = ((y * wi + x) * 4) as usize;
        dst[i..i + 4].copy_from_slice(&p);
    };
    let (fbw, fbh) = (i64::from(fbw), i64::from(fbh));
    let nbx = (wi + fbw - 1) / fbw;
    let nby = (hi + fbh - 1) / fbh;
    for tby in 0..nby {
        for tbx in 0..nbx {
            let (bx, by) = (tbx * fbw, tby * fbh);
            let (xl, xr, yt, yb) = (bx, bx + fbw - 1, by, by + fbh - 1);
            for (sx, sy) in [(xl, yt), (xr, yt), (xl, yb), (xr, yb)] {
                let (l, c, r, u, d) = (get(sx - 1, sy), get(sx, sy), get(sx + 1, sy), get(sx, sy - 1), get(sx, sy + 1));
                let mut out = [0u8; 4];
                for k in 0..4 {
                    let sum = l[k] + 2 * c[k] + r[k] + u[k] + d[k];
                    out[k] = (((sum as f32) * (1.0f32 / 6.0f32) + 0.5f32) as i32).min(255) as u8;
                }
                set(sx, sy, out);
            }
            let mut sy = yt;
            while sy <= yb {
                for t in 1..fbw - 1 {
                    let sx = bx + t;
                    let (u, c, d) = (get(sx, sy - 1), get(sx, sy), get(sx, sy + 1));
                    let out: [u8; 4] = std::array::from_fn(|k| ((u[k] + c[k] + d[k] + 1) / 3) as u8);
                    set(sx, sy, out);
                }
                sy += fbh - 1;
            }
            let mut sx = xl;
            while sx <= xr {
                for t in 1..fbh - 1 {
                    let sy = by + t;
                    let (l, c, r) = (get(sx - 1, sy), get(sx, sy), get(sx + 1, sy));
                    let out: [u8; 4] = std::array::from_fn(|k| ((l[k] + c[k] + r[k] + 1) / 3) as u8);
                    set(sx, sy, out);
                }
                sx += fbw - 1;
            }
            for ty in 1..fbh - 1 {
                for tx in 1..fbw - 1 {
                    let p = get(bx + tx, by + ty);
                    set(bx + tx, by + ty, p.map(|v| v as u8));
                }
            }
        }
    }
    dst
}

#[test]
fn corner_tap_matches_cpp_float_formula() {
    // C++: minimum<int>(255, (int)((float)sum * (1.0f / 6.0f) + 0.5f)), unfused (as compiled on every platform we
    // build: no FMA contraction of the multiply and the add). Every possible sum: 0..=6*255.
    let mut fused_diffs = 0;
    for sum in 0..=1530u32 {
        let f = ((sum as f32) * (1.0f32 / 6.0f32) + 0.5f32) as i32;
        assert_eq!(i32::from(corner_tap(sum)), f.min(255), "sum {sum}");
        assert_eq!(u32::from(corner_tap(sum)), (sum + 3) / 6, "sum {sum}");
        // A compiler contracting the expression into an FMA would compute this instead.
        let fused = (sum as f32).mul_add(1.0f32 / 6.0f32, 0.5f32) as i32;
        fused_diffs += i32::from(fused.min(255) != f.min(255));
    }
    // Measured: the fused form agrees too (pinned, so a change is noticed).
    assert_eq!(fused_diffs, 0, "FMA-contracted C++ corner formula would differ");
}

#[test]
fn edge_tap_exhaustive() {
    // C++: (uint8_t)(((uint32_t)u + c + d + 1u) / 3u), every input triple.
    for a in 0..=255u8 {
        for b in 0..=255u8 {
            for c in 0..=255u8 {
                let want = (u32::from(a) + u32::from(b) + u32::from(c) + 1) / 3;
                assert_eq!(u32::from(edge_tap(a, b, c)), want);
            }
        }
    }
}

#[test]
fn matches_reference_all_sizes() {
    let mut rng = Rng(0x1234_5678);
    let dims = [1, 2, 3, 4, 5, 7, 8, 11, 12, 13, 16, 17, 23, 24, 25, 31, 37];
    for (fbw, fbh) in ASTC_SIZES.iter().chain(EXTRA_SIZES.iter()).copied() {
        for &w in &dims {
            for &h in &dims {
                let pattern = rng.below(4);
                let src = rng.image(w, h, pattern);
                let g = DeblockGeometry::new(w, h, fbw, fbh).unwrap();
                let want = reference(&src, w, h, fbw, fbh);
                assert_eq!(xuastc_deblock_filter(&g, &src).unwrap(), want, "{w}x{h} tiles {fbw}x{fbh}");
            }
        }
    }
}

#[test]
fn matches_reference_random_large() {
    let mut rng = Rng(77);
    for i in 0..40 {
        let (fbw, fbh) = ASTC_SIZES[(i % 14) as usize];
        let w = 1 + rng.below(300);
        let h = 1 + rng.below(300);
        let pattern = rng.below(4);
        let src = rng.image(w, h, pattern);
        let g = DeblockGeometry::new(w, h, fbw, fbh).unwrap();
        assert_eq!(xuastc_deblock_filter(&g, &src).unwrap(), reference(&src, w, h, fbw, fbh), "{w}x{h} {fbw}x{fbh}");
    }
}

#[test]
fn banded_and_threaded_identical_to_serial() {
    let mut rng = Rng(99);
    for (i, (fbw, fbh)) in ASTC_SIZES.iter().chain(EXTRA_SIZES.iter()).copied().enumerate() {
        let w = 1 + rng.below(200);
        let h = 1 + rng.below(260);
        let src = rng.image(w, h, (i % 4) as u32);
        let g = DeblockGeometry::new(w, h, fbw, fbh).unwrap();
        let serial = xuastc_deblock_filter(&g, &src).unwrap();
        for rows in [0, 1, 2, 3, 5, 64, u32::MAX] {
            for threads in [0, 1, 2, 3, 8, 33] {
                let b = xuastc_deblock_filter_banded(&g, &src, threads, rows).unwrap();
                assert_eq!(b, serial, "{w}x{h} {fbw}x{fbh} rows {rows} threads {threads}");
            }
        }
        for t in [0, 1, 2, 4, 16, 1024, 5000, u32::MAX] {
            assert_eq!(xuastc_deblock_filter_parallel(&g, &src, t).unwrap(), serial, "parallel {t}");
        }
        // Hand-assembled bands through the public band API.
        let mut out = vec![0u8; g.image_bytes()];
        let mut off = 0;
        let mut by = 0;
        while by < g.num_blocks_y() {
            let by_end = (by + 3).min(g.num_blocks_y());
            let y0 = by * fbh;
            let y1 = (by_end * fbh).min(h);
            let n = ((y1 - y0) * w * 4) as usize;
            xuastc_deblock_filter_band_task(&g, &src, by, by_end, &mut out[off..off + n]).unwrap();
            off += n;
            by = by_end;
        }
        assert_eq!(off, out.len());
        assert_eq!(out, serial);
    }
}

#[test]
fn big_image_parallel_actually_bands() {
    // 1024x1024 at 4x4: 256x256 tiles, so 8 threads give 32 target bands of 8 rows (>= ceil(256/256) = 1, >= 2).
    let g = DeblockGeometry::new(1024, 1024, 4, 4).unwrap();
    assert_eq!(deblock_block_rows_per_band(&g, 8), Some(8));
    let mut rng = Rng(5);
    let src = rng.image(1024, 1024, 0);
    let serial = xuastc_deblock_filter(&g, &src).unwrap();
    assert_eq!(xuastc_deblock_filter_parallel(&g, &src, 8).unwrap(), serial);
}

#[test]
fn rows_per_band_formula() {
    let g = |w, h, bw, bh| DeblockGeometry::new(w, h, bw, bh).unwrap();
    // Serial cases.
    assert_eq!(deblock_block_rows_per_band(&g(1024, 1024, 4, 4), 0), None);
    assert_eq!(deblock_block_rows_per_band(&g(1024, 1024, 4, 4), 1), None);
    // 128x128 at 12x12: 11x11 tiles; min rows = ceil(256 / 11) = 24 -> clamped to 11 -> >= 11 rows -> serial.
    assert_eq!(deblock_block_rows_per_band(&g(128, 128, 12, 12), 16), None);
    // 4096x4096 at 12x12: 342x342 tiles; 16 threads -> 64 bands -> ceil(342/64) = 6; min rows ceil(256/342) = 1.
    assert_eq!(deblock_block_rows_per_band(&g(4096, 4096, 12, 12), 16), Some(6));
    // Huge thread counts are capped at 1024 * 4 target bands; the row minimum 2 applies.
    assert_eq!(deblock_block_rows_per_band(&g(4096, 4096, 4, 4), u32::MAX), Some(2));
    // Narrow image: 4 tiles per row -> 64 rows per band minimum.
    assert_eq!(deblock_block_rows_per_band(&g(16, 4096, 4, 4), 8), Some(64));
    // Empty image.
    assert_eq!(deblock_block_rows_per_band(&g(0, 0, 4, 4), 8), None);
}

#[test]
fn solid_in_solid_out_and_small_images() {
    for (fbw, fbh) in ASTC_SIZES {
        for (w, h) in [(1, 1), (1, 5), (5, 1), (fbw, fbh), (fbw + 1, fbh * 2 + 3)] {
            let src: Vec<u8> = (0..w * h).flat_map(|_| [17u8, 0, 255, 128]).collect();
            let g = DeblockGeometry::new(w, h, fbw, fbh).unwrap();
            assert_eq!(xuastc_deblock_filter(&g, &src).unwrap(), src);
        }
    }
    // 1x1: the corner tap of a single pixel is (6p + 3) / 6 = p.
    let g = DeblockGeometry::new(1, 1, 12, 12).unwrap();
    assert_eq!(xuastc_deblock_filter(&g, &[1, 2, 3, 4]).unwrap(), vec![1, 2, 3, 4]);
}

#[test]
fn empty_images() {
    for (w, h) in [(0, 0), (0, 7), (9, 0)] {
        let g = DeblockGeometry::new(w, h, 4, 4).unwrap();
        assert_eq!(xuastc_deblock_filter(&g, &[]).unwrap(), Vec::<u8>::new());
        assert_eq!(xuastc_deblock_filter_banded(&g, &[], 4, 1).unwrap(), Vec::<u8>::new());
        assert_eq!(xuastc_deblock_filter_parallel(&g, &[], 4).unwrap(), Vec::<u8>::new());
    }
}

#[test]
fn errors() {
    for (bw, bh) in [(0, 4), (2, 4), (4, 2), (4, 65536), (u32::MAX, 4)] {
        assert_eq!(DeblockGeometry::new(8, 8, bw, bh), Err(DeblockError::InvalidFilterBlockSize { fbw: bw, fbh: bh }));
    }
    assert!(DeblockGeometry::new(8, 8, 65535, 3).is_ok());
    assert_eq!(
        DeblockGeometry::new(u32::MAX, 1, 4, 4),
        Err(DeblockError::ImageTooLarge { width: u32::MAX, height: 1 })
    );
    #[cfg(target_pointer_width = "64")]
    assert!(DeblockGeometry::new(MAX_IMAGE_DIM, MAX_IMAGE_DIM, 4, 4).is_ok());
    let g = DeblockGeometry::new(5, 3, 4, 4).unwrap();
    assert_eq!(xuastc_deblock_filter(&g, &[0; 59]), Err(DeblockError::SrcLength { expected: 60, actual: 59 }));
    let src = [0u8; 60];
    let mut dst = [0u8; 61];
    assert_eq!(
        xuastc_deblock_filter_into(&g, &src, &mut dst),
        Err(DeblockError::DstLength { expected: 60, actual: 61 })
    );
    assert_eq!(
        xuastc_deblock_filter_banded_into(&g, &src, &mut dst, 2, 1),
        Err(DeblockError::DstLength { expected: 60, actual: 61 })
    );
    assert_eq!(
        xuastc_deblock_filter_band_task(&g, &src, 0, 2, &mut dst),
        Err(DeblockError::InvalidBand { by_begin: 0, by_end: 2, num_blocks_y: 1 })
    );
    assert_eq!(
        xuastc_deblock_filter_band_task(&g, &src, 1, 1, &mut dst),
        Err(DeblockError::InvalidBand { by_begin: 1, by_end: 1, num_blocks_y: 1 })
    );
    assert_eq!(
        xuastc_deblock_filter_band_task(&g, &src, 0, 1, &mut dst),
        Err(DeblockError::DstLength { expected: 60, actual: 61 })
    );
    // Every error displays.
}

#[test]
fn no_panic_sweep() {
    // Random (often invalid) parameters and buffer lengths: only Ok or Err, never a panic.
    let mut rng = Rng(3);
    for _ in 0..3000 {
        let w = rng.below(40);
        let h = rng.below(40);
        let bw = rng.below(20);
        let bh = rng.below(20);
        let len = if rng.below(4) == 0 { rng.below(7000) as usize } else { (w * h * 4) as usize };
        let src = vec![0x5Au8; len];
        if let Ok(g) = DeblockGeometry::new(w, h, bw, bh) {
            let _ = xuastc_deblock_filter(&g, &src);
            let _ = xuastc_deblock_filter_banded(&g, &src, rng.below(5), rng.below(4));
            let mut band = vec![0u8; rng.below(7000) as usize];
            let _ = xuastc_deblock_filter_band_task(&g, &src, rng.below(6), rng.below(6), &mut band);
        }
    }
}

#[test]
fn policy_low_level() {
    use DeblockTarget::{AstcLdr4x4, AstcLdrOther, NonAstc};
    const NO: u32 = DECODE_FLAGS_NO_DEBLOCK_FILTERING;
    const FORCE: u32 = DECODE_FLAGS_FORCE_DEBLOCK_FILTERING;
    for (bw, bh) in ASTC_SIZES {
        let big = bw * bh >= 80;
        assert_eq!(xuastc_astc_ldr_deblock_policy(bw, bh, 0), big);
        assert!(xuastc_astc_ldr_deblock_policy(bw, bh, FORCE));
        assert!(!xuastc_astc_ldr_deblock_policy(bw, bh, NO));
        assert!(!xuastc_astc_ldr_deblock_policy(bw, bh, NO | FORCE), "No beats Force");
        // Unrelated flag bits do not matter.
        assert_eq!(xuastc_astc_ldr_deblock_policy(bw, bh, !(NO | FORCE)), big);

        for flags in [0, NO, FORCE, NO | FORCE] {
            let p = xuastc_astc_ldr_deblock_policy(bw, bh, flags);
            assert_eq!(basis_will_deblock(NonAstc, bw, bh, flags), p);
            if (bw, bh) == (4, 4) {
                // 4x4 -> 4x4: passthrough unless the policy deblocks (only Force at 16 texels).
                assert_eq!(basis_will_deblock(AstcLdr4x4, 4, 4, flags), flags == FORCE);
            } else {
                // The native NxN target is a passthrough, never deblocked.
                assert!(!basis_will_deblock(AstcLdrOther, bw, bh, flags));
                // ASTC 4x4 from NxN: always a re-encode, deblocked per the policy.
                assert_eq!(basis_will_deblock(AstcLdr4x4, bw, bh, flags), p);
            }
        }
    }
    assert_eq!(BASISU_DEBLOCKING_BLOCK_SIZE_THRESHOLD, 80);
    // 10x8 is the smallest default-deblocked ASTC size; 10x6 and 8x8 are not.
    assert!(xuastc_astc_ldr_deblock_policy(10, 8, 0));
    assert!(!xuastc_astc_ldr_deblock_policy(10, 6, 0));
    assert!(!xuastc_astc_ldr_deblock_policy(8, 8, 0));
    // Passthrough truth table.
    assert!(xuastc_astc_ldr_is_astc_passthrough(true, false, 12, 12, true));
    assert!(xuastc_astc_ldr_is_astc_passthrough(true, true, 4, 4, false));
    assert!(!xuastc_astc_ldr_is_astc_passthrough(true, true, 4, 4, true));
    assert!(!xuastc_astc_ldr_is_astc_passthrough(true, true, 6, 6, false));
    assert!(!xuastc_astc_ldr_is_astc_passthrough(false, false, 4, 4, false));
}

#[test]
fn policy_ktx2() {
    use DeblockTarget::{AstcLdr4x4, AstcLdrOther, NonAstc};
    const NO: u32 = DECODE_FLAGS_NO_DEBLOCK_FILTERING;
    const FORCE: u32 = DECODE_FLAGS_FORCE_DEBLOCK_FILTERING;
    for (bw, bh) in ASTC_SIZES {
        for index in [0, 1, 2] {
            // A caller flag always wins and is returned unchanged.
            for flags in [NO, FORCE, NO | FORCE, NO | 1, FORCE | 2048] {
                assert_eq!(ktx2_resolve_deblock_flags(flags, index, bw, bh, false), flags);
                assert_eq!(ktx2_resolve_deblock_flags(flags, index, bw, bh, true), flags);
            }
            // No flags: the index decides, at every block size (no 80-texel default for KTX2).
            let r = ktx2_resolve_deblock_flags(0x10, index, bw, bh, false);
            assert_eq!(r, 0x10 | if index >= 1 { FORCE } else { NO });
            assert_eq!(ktx2_will_deblock(NonAstc, bw, bh, 0, index), index >= 1);
            assert!(!ktx2_will_deblock(NonAstc, bw, bh, NO, index));
            assert!(ktx2_will_deblock(NonAstc, bw, bh, FORCE, index));
            if (bw, bh) == (4, 4) {
                // The key never turns 4x4 -> ASTC 4x4 into a re-encode; only the caller's Force does.
                assert_eq!(ktx2_resolve_deblock_flags(0, index, 4, 4, true), NO);
                assert!(!ktx2_will_deblock(AstcLdr4x4, 4, 4, 0, index));
                assert!(ktx2_will_deblock(AstcLdr4x4, 4, 4, FORCE, index));
            } else {
                assert!(!ktx2_will_deblock(AstcLdrOther, bw, bh, 0, index));
                assert!(!ktx2_will_deblock(AstcLdrOther, bw, bh, FORCE, index));
                assert_eq!(ktx2_will_deblock(AstcLdr4x4, bw, bh, 0, index), index >= 1);
            }
        }
    }
}

#[test]
fn from_block_grid_is_the_padded_image() {
    for (bw, bh) in ASTC_SIZES {
        let g = DeblockGeometry::from_block_grid(3, 2, bw, bh).unwrap();
        assert_eq!((g.width(), g.height(), g.fbw(), g.fbh()), (3 * bw, 2 * bh, bw, bh));
        assert_eq!((g.num_blocks_x(), g.num_blocks_y()), (3, 2));
    }
    assert_eq!(
        DeblockGeometry::from_block_grid(u32::MAX, 1, 4, 4),
        Err(DeblockError::ImageTooLarge { width: u32::MAX, height: 4 })
    );
    assert_eq!(
        DeblockGeometry::from_block_grid(1, 1, 2, 4),
        Err(DeblockError::InvalidFilterBlockSize { fbw: 2, fbh: 4 })
    );
    // Why the decode path must filter the padded image and crop afterwards: filtering the cropped image differs when a
    // crop edge is the first column / row of a tile (width % bw == 1 or height % bh == 1: its 3-tap reads the clamped
    // neighbour instead of the padded one). Other crops happen to give the same pixels.
    let mut rng = Rng(11);
    let (bw, bh, crop_w, crop_h) = (12u32, 12u32, 25u32, 17u32);
    let g = DeblockGeometry::from_block_grid(crop_w.div_ceil(bw), crop_h.div_ceil(bh), bw, bh).unwrap();
    let padded = rng.image(g.width(), g.height(), 0);
    let filtered = xuastc_deblock_filter(&g, &padded).unwrap();
    let crop = |img: &[u8], w: u32| -> Vec<u8> {
        (0..crop_h).flat_map(|y| img[(y * w * 4) as usize..((y * w + crop_w) * 4) as usize].to_vec()).collect()
    };
    let gc = DeblockGeometry::new(crop_w, crop_h, bw, bh).unwrap();
    let cropped_first = xuastc_deblock_filter(&gc, &crop(&padded, g.width())).unwrap();
    assert_ne!(crop(&filtered, g.width()), cropped_first);
}

#[test]
fn thread_cap() {
    // Thread counts far above MAX_DEBLOCK_THREADS give the same image (and spawn at most 1023 helpers).
    let g = DeblockGeometry::new(64, 2048, 4, 4).unwrap();
    let src = Rng(2).image(64, 2048, 0);
    let serial = xuastc_deblock_filter(&g, &src).unwrap();
    assert_eq!(xuastc_deblock_filter_banded(&g, &src, u32::MAX, 1).unwrap(), serial);
    assert_eq!(MAX_DEBLOCK_THREADS, 1024);
}
