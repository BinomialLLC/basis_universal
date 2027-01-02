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

//! Unit tests: caller errors and their order, the pixel pipeline, layouts, banding and threading. Byte-exactness against
//! the C++ is in `tests/golden.rs`.

// Test data generation casts freely (as xuastc-dec's bc7f_astc tests).
#![allow(clippy::cast_possible_truncation, clippy::cast_lossless)]

use super::*;
use bc7f::bc7f::{
    C_PACK_BC7_FLAG_DEFAULT_NON_ANALYTICAL, C_PACK_BC7_FLAG_NON_ANALYTICAL_RGB, C_PACK_BC7_FLAG_NON_ANALYTICAL_RGBA,
    C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB, C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA,
    C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB, C_PACK_BC7_FLAG_USE_2_SUBSETS_RGBA, C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB,
};

const FORMATS: [Format; 2] = [Format::Bc7Rgba, Format::AstcLdr4x4Rgba];
const SENTINEL: u8 = 0xA5;

/// A small deterministic generator (xorshift64*).
struct Rng(u64);

impl Rng {
    fn next(&mut self) -> u32 {
        self.0 ^= self.0 >> 12;
        self.0 ^= self.0 << 25;
        self.0 ^= self.0 >> 27;
        (self.0.wrapping_mul(0x2545_F491_4F6C_DD1D) >> 32) as u32
    }

    fn bytes(&mut self, n: usize) -> Vec<u8> {
        (0..n).map(|_| self.next() as u8).collect()
    }
}

/// Encodes a tight image into a fresh tight buffer.
fn enc(src: &[u8], w: u32, h: u32, nc: u32, fmt: Format, p: &Params) -> Vec<u8> {
    let mut dst = vec![SENTINEL; output_size_in_bytes(fmt, w, h, 0).unwrap()];
    encode_image(src, w, h, nc, 0, &mut dst, fmt, p, 0).unwrap();
    dst
}

/// Checks `encode_image` fails with `e` and leaves `dst` untouched.
#[allow(clippy::too_many_arguments)]
fn expect_err(
    e: Error,
    src: &[u8],
    w: u32,
    h: u32,
    nc: u32,
    src_pitch: u32,
    dst_len: usize,
    fmt: Format,
    p: &Params,
    dst_pitch: u32,
) {
    let mut dst = vec![SENTINEL; dst_len];
    assert_eq!(encode_image(src, w, h, nc, src_pitch, &mut dst, fmt, p, dst_pitch), Err(e));
    assert!(dst.iter().all(|&b| b == SENTINEL), "dst written on error {e:?}");
}

#[test]
fn defaults_and_set_high_quality() {
    let p = Params::default();
    assert_eq!(p.swizzle, [SWIZZLE_DEFAULT; 4]);
    assert_eq!((p.bc7f_flags, p.astc_bc7f_flags), (C_PACK_BC7_FLAG_DEFAULT, C_PACK_BC7_FLAG_DEFAULT));
    assert!(!p.bc7_exact_opaque_alpha);
    assert_eq!(p.threads, 1);

    let mut q = Params { swizzle: [3, 2, 1, 0], astc_bc7f_flags: 0, bc7_exact_opaque_alpha: true, threads: 7, ..p };
    q.set_high_quality(true);
    assert_eq!(q.bc7f_flags, C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL);
    // Everything else unchanged (C++ set_high_quality()).
    assert_eq!((q.swizzle, q.astc_bc7f_flags, q.bc7_exact_opaque_alpha, q.threads), ([3, 2, 1, 0], 0, true, 7));
    q.set_high_quality(false);
    assert_eq!(q.bc7f_flags, C_PACK_BC7_FLAG_DEFAULT);
}

#[test]
fn format_queries() {
    for fmt in FORMATS {
        assert!(is_format_supported(fmt));
        assert_eq!(bytes_per_block(fmt), 16);
    }
}

#[test]
fn padded_dimensions_values() {
    assert_eq!(padded_dimensions(1, 1), (4, 4));
    assert_eq!(padded_dimensions(4, 5), (4, 8));
    assert_eq!(padded_dimensions(0, 3), (0, 4));
    assert_eq!(padded_dimensions(16385, 16384), (16388, 16384));
    assert_eq!(padded_dimensions(u32::MAX - 3, u32::MAX - 4), (u32::MAX - 3, u32::MAX - 3));
    assert_eq!(padded_dimensions(u32::MAX, u32::MAX - 2), (u32::MAX, u32::MAX - 2));
}

#[test]
fn output_size_values_and_errors() {
    for fmt in FORMATS {
        assert_eq!(output_size_in_bytes(fmt, 1, 1, 0), Ok(16));
        assert_eq!(output_size_in_bytes(fmt, 5, 9, 0), Ok(2 * 3 * 16));
        assert_eq!(output_size_in_bytes(fmt, 5, 9, 2), Ok(2 * 3 * 16));
        assert_eq!(output_size_in_bytes(fmt, 5, 9, 7), Ok((2 * 7 + 2) * 16));
        // One block row: the pitch is not used (C++ needed blocks = (nby - 1) * pitch + nbx).
        assert_eq!(output_size_in_bytes(fmt, 9, 4, u32::MAX), Ok(3 * 16));
        assert_eq!(output_size_in_bytes(fmt, 0, 4, 0), Err(Error::ZeroSize));
        assert_eq!(output_size_in_bytes(fmt, 4, 0, 0), Err(Error::ZeroSize));
        assert_eq!(output_size_in_bytes(fmt, 9, 8, 2), Err(Error::DstPitch));
        // ZeroSize wins over DstPitch.
        assert_eq!(output_size_in_bytes(fmt, 0, 8, 1), Err(Error::ZeroSize));
        // (nby - 1) * pitch + nbx > 2^32 - 1.
        assert_eq!(output_size_in_bytes(fmt, 4, 8, u32::MAX), Err(Error::DstBlocksOverflow));
        assert_eq!(output_size_in_bytes(fmt, u32::MAX, u32::MAX, 0), Err(Error::DstBlocksOverflow));
        // Exactly 2^32 - 1 blocks: fits 32 bits (bytes: fits usize on 64-bit only).
        let r = output_size_in_bytes(fmt, 4 * 65535, 4 * 65537, 0);
        if usize::BITS >= 64 {
            assert_eq!(r.map(|n| n as u64), Ok(0xFFFF_FFFF_u64 * 16));
        } else {
            assert_eq!(r, Err(Error::DstSizeOverflow));
        }
    }
}

#[test]
fn bc7f_flags_rules() {
    assert!(bc7f_flags_valid(0));
    for f in [
        C_PACK_BC7_FLAG_DEFAULT,
        C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL,
        C_PACK_BC7_FLAG_DEFAULT_NON_ANALYTICAL,
        0x7FFF,
        C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA,
    ] {
        assert!(bc7f_flags_valid(f), "{f:#x}");
    }
    for bit in 15..32 {
        assert!(!bc7f_flags_valid(1 << bit));
    }
    assert!(!bc7f_flags_valid(C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB));
    assert!(bc7f_flags_valid(C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB | C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB));
    // USE_2_SUBSETS_RGBA doesn't satisfy the RGB rule.
    assert!(!bc7f_flags_valid(C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB | C_PACK_BC7_FLAG_USE_2_SUBSETS_RGBA));
    assert!(!bc7f_flags_valid(C_PACK_BC7_FLAG_NON_ANALYTICAL_RGB));
    assert!(bc7f_flags_valid(C_PACK_BC7_FLAG_NON_ANALYTICAL_RGB | C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB));
    assert!(!bc7f_flags_valid(C_PACK_BC7_FLAG_NON_ANALYTICAL_RGB | C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA));
    assert!(!bc7f_flags_valid(C_PACK_BC7_FLAG_NON_ANALYTICAL_RGBA));
    assert!(bc7f_flags_valid(C_PACK_BC7_FLAG_NON_ANALYTICAL_RGBA | C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA));
    // The full bit set minus one dependency.
    assert!(!bc7f_flags_valid(0x7FFF & !C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB));
    assert!(!bc7f_flags_valid(0x7FFF & !C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB));
    assert!(!bc7f_flags_valid(0x7FFF & !C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA));
}

#[test]
fn every_caller_error_class() {
    let src = vec![7u8; 4096];
    let p = Params::default();
    for fmt in FORMATS {
        expect_err(Error::ZeroSize, &src, 0, 4, 4, 0, 64, fmt, &p, 0);
        expect_err(Error::ZeroSize, &src, 4, 0, 4, 0, 64, fmt, &p, 0);
        expect_err(Error::NumComps, &src, 4, 4, 0, 0, 64, fmt, &p, 0);
        expect_err(Error::NumComps, &src, 4, 4, 5, 0, 64, fmt, &p, 0);
        expect_err(Error::NumComps, &src, 4, 4, u32::MAX, 0, 64, fmt, &p, 0);
        for i in 0..4 {
            for v in [6u8, 7, 0x80, 0xFE] {
                let mut q = p.clone();
                q.swizzle[i] = v;
                expect_err(Error::Swizzle, &src, 4, 4, 4, 0, 64, fmt, &q, 0);
            }
        }
        // Both flag sets are validated for both formats (C++ basisu_rt_encode.inl).
        for bad in [1 << 15, 1 << 31, C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB, C_PACK_BC7_FLAG_NON_ANALYTICAL_RGB] {
            let q = Params { bc7f_flags: bad, ..p.clone() };
            expect_err(Error::Bc7fFlags, &src, 4, 4, 4, 0, 64, fmt, &q, 0);
            let q = Params { astc_bc7f_flags: bad, ..p.clone() };
            expect_err(Error::AstcBc7fFlags, &src, 4, 4, 4, 0, 64, fmt, &q, 0);
        }
        // EXACT_OPAQUE_ALPHA is ORed in after validation: a valid flag set stays valid.
        let q = Params { bc7f_flags: 0, bc7_exact_opaque_alpha: true, ..p.clone() };
        let mut dst = vec![0u8; 16];
        assert_eq!(encode_image(&src, 4, 4, 4, 0, &mut dst, fmt, &q, 0), Ok(()));

        expect_err(Error::SrcPitch, &src, 4, 4, 4, 15, 64, fmt, &p, 0);
        expect_err(Error::SrcPitch, &src, 5, 4, 3, 14, 64, fmt, &p, 0);
        // src_pitch 0 = tight; exactly width * num_comps is fine.
        let mut dst = vec![0u8; 16];
        assert_eq!(encode_image(&src, 4, 4, 4, 16, &mut dst, fmt, &p, 0), Ok(()));

        // Source too short (Rust only): (h - 1) * pitch + w * nc bytes are needed.
        expect_err(Error::SrcTooSmall, &src[..63], 4, 4, 4, 0, 64, fmt, &p, 0);
        expect_err(Error::SrcTooSmall, &src[..3 * 20 + 15], 4, 4, 4, 20, 64, fmt, &p, 0);
        expect_err(Error::SrcTooSmall, &[], 1, 1, 1, 0, 64, fmt, &p, 0);
        let mut dst = vec![0u8; 16];
        // The last row needs only w * nc bytes, not a whole pitch.
        assert_eq!(encode_image(&src[..3 * 20 + 16], 4, 4, 4, 20, &mut dst, fmt, &p, 0), Ok(()));

        expect_err(Error::DstPitch, &src, 8, 8, 1, 0, 1024, fmt, &p, 1);
        // (nby - 1) * pitch + nbx > 2^32 - 1, with a cheap source (w 1, nc 1: (h - 1) + 1 bytes).
        let tall = vec![0u8; 8];
        expect_err(Error::DstBlocksOverflow, &tall, 1, 8, 1, 0, 1024, fmt, &p, u32::MAX);

        // dst too small: one block short; whole blocks count (a length that's not a multiple of 16 is fine).
        expect_err(Error::DstTooSmall, &src, 8, 8, 1, 0, 4 * 16 - 1, fmt, &p, 0);
        expect_err(Error::DstTooSmall, &src, 8, 8, 1, 0, 0, fmt, &p, 0);
        expect_err(Error::DstTooSmall, &src, 8, 8, 1, 0, (3 + 2) * 16 - 1, fmt, &p, 3);
        let mut dst = vec![SENTINEL; 4 * 16 + 15];
        assert_eq!(encode_image(&src, 8, 8, 1, 0, &mut dst, fmt, &p, 0), Ok(()));
        assert!(dst[64..].iter().all(|&b| b == SENTINEL));
    }
}

#[cfg(target_pointer_width = "32")]
#[test]
fn size_overflows_32_bit() {
    let p = Params::default();
    for fmt in FORMATS {
        // (h - 1) * pitch + w * nc > usize::MAX.
        expect_err(Error::SrcSizeOverflow, &[], 65536, 65537, 1, 0, 0, fmt, &p, 0);
        expect_err(Error::SrcSizeOverflow, &[], 1, 2, 1, u32::MAX, 0, fmt, &p, 0);
        // 2^28 blocks * 16 = 2^32 bytes > usize::MAX (a cheap 1-byte-per-row source: w 1, nc 1).
        let src = vec![0u8; 8];
        expect_err(Error::DstSizeOverflow, &src, 1, 8, 1, 0, 0, fmt, &p, 1 << 28);
    }
}

#[test]
fn error_order_follows_cpp() {
    // Each step has every fault from that step on; the first one must be reported.
    let src = vec![0u8; 16];
    let bad = Params { swizzle: [9, 0, 0, 0], bc7f_flags: 1 << 20, astc_bc7f_flags: 1 << 21, ..Params::default() };
    let bad_flags = Params { bc7f_flags: 1 << 20, astc_bc7f_flags: 1 << 21, ..Params::default() };
    let bad_astc = Params { astc_bc7f_flags: 1 << 21, ..Params::default() };
    let ok = Params::default();
    for fmt in FORMATS {
        expect_err(Error::ZeroSize, &src, 0, 8, 9, 1, 0, fmt, &bad, 1);
        expect_err(Error::NumComps, &src, 8, 8, 9, 1, 0, fmt, &bad, 1);
        expect_err(Error::Swizzle, &src, 8, 8, 4, 1, 0, fmt, &bad, 1);
        expect_err(Error::Bc7fFlags, &src, 8, 8, 4, 1, 0, fmt, &bad_flags, 1);
        expect_err(Error::AstcBc7fFlags, &src, 8, 8, 4, 1, 0, fmt, &bad_astc, 1);
        expect_err(Error::SrcPitch, &src, 8, 8, 4, 1, 0, fmt, &ok, 1);
        // Every target: (2^32 - 2) * 4 * (2^32 - 1) + 4 * (2^32 - 1) bytes don't fit 64 bits.
        expect_err(Error::SrcSizeOverflow, &[], u32::MAX, u32::MAX, 4, 0, 0, fmt, &ok, 1);
        expect_err(Error::SrcTooSmall, &src, 8, 8, 4, 0, 0, fmt, &ok, 1);
        let big = vec![0u8; 8 * 8 * 4];
        expect_err(Error::DstPitch, &big, 8, 8, 4, 0, 0, fmt, &ok, 1);
        expect_err(Error::DstTooSmall, &big, 8, 8, 4, 0, 0, fmt, &ok, 0);
    }
}

#[test]
fn padding_between_rows_and_after_last_block_untouched() {
    let mut r = Rng(0x1234_5678_9abc_def1);
    for fmt in FORMATS {
        for &(w, h, pitch) in &[(9u32, 13u32, 5u32), (4, 8, 1), (1, 5, 3), (17, 4, 100)] {
            let src = r.bytes((w * h * 4) as usize);
            let nbx = w.div_ceil(4) as usize;
            let nby = h.div_ceil(4) as usize;
            let need = output_size_in_bytes(fmt, w, h, pitch).unwrap();
            let mut dst = vec![SENTINEL; need + 48];
            encode_image(&src, w, h, 4, 0, &mut dst, fmt, &Params::default(), pitch).unwrap();
            let tight = enc(&src, w, h, 4, fmt, &Params::default());
            let pb = if nby > 1 { pitch as usize * 16 } else { nbx * 16 };
            for by in 0..nby {
                let row = &dst[by * pb..by * pb + nbx * 16];
                assert_eq!(row, &tight[by * nbx * 16..(by + 1) * nbx * 16]);
                if by + 1 < nby {
                    assert!(dst[by * pb + nbx * 16..(by + 1) * pb].iter().all(|&b| b == SENTINEL));
                }
            }
            assert!(dst[need..].iter().all(|&b| b == SENTINEL));
        }
    }
}

#[test]
fn single_block_row_huge_pitch() {
    let src = Rng(5).bytes(13 * 3 * 4);
    for fmt in FORMATS {
        let tight = enc(&src, 13, 3, 4, fmt, &Params::default());
        let mut dst = vec![SENTINEL; tight.len() + 16];
        encode_image(&src, 13, 3, 4, 0, &mut dst, fmt, &Params::default(), u32::MAX).unwrap();
        assert_eq!(&dst[..tight.len()], &tight[..]);
        assert!(dst[tight.len()..].iter().all(|&b| b == SENTINEL));
    }
}

/// Expands `src` (`nc` components) to RGBA as the C++ does, then swizzles (0-3 = R/G/B/A, 4 = 0, 5 = 255, 0xFF = channel index).
fn reference_rgba(src: &[u8], w: u32, h: u32, nc: u32, pitch: usize, swz: [u8; 4]) -> Vec<u8> {
    let mut out = Vec::with_capacity((w * h * 4) as usize);
    for y in 0..h as usize {
        for x in 0..w as usize {
            let p = &src[y * pitch + x * nc as usize..];
            let rgba = match nc {
                1 => [p[0], p[0], p[0], 255],
                2 => [p[0], p[0], p[0], p[1]],
                3 => [p[0], p[1], p[2], 255],
                _ => [p[0], p[1], p[2], p[3]],
            };
            out.extend(swz.iter().enumerate().map(|(i, &s)| match s {
                4 => 0,
                5 => 255,
                SWIZZLE_DEFAULT => rgba[i],
                _ => rgba[s as usize],
            }));
        }
    }
    out
}

#[test]
fn num_comps_swizzle_and_pitch_match_expanded_rgba() {
    let mut r = Rng(0xfeed_beef_cafe_0001);
    let swizzles = [
        [0, 1, 2, 3],
        [SWIZZLE_DEFAULT; 4],
        [3, 2, 1, 0],
        [0, 0, 0, 0],
        [3, 3, 3, 3],
        [0, 1, 2, 1],
        [2, 1, 0, 3],
        [1, 3, 0, 2],
        [4, 4, 4, 4],
        [5, 5, 5, 5],
        [0, 4, 5, 3],
        [SWIZZLE_DEFAULT, 4, 5, SWIZZLE_DEFAULT],
        [4, SWIZZLE_DEFAULT, SWIZZLE_DEFAULT, 5],
        [5, 0, 4, 4],
    ];
    for &(w, h) in &[(1u32, 1u32), (3, 5), (4, 4), (7, 9), (13, 2), (21, 17)] {
        for nc in 1..=4u32 {
            for extra in [0usize, 3] {
                let pitch = (w * nc) as usize + extra;
                let src = r.bytes(pitch * h as usize);
                for swz in swizzles {
                    for fmt in FORMATS {
                        let p = Params { swizzle: swz, ..Params::default() };
                        let mut got = vec![SENTINEL; output_size_in_bytes(fmt, w, h, 0).unwrap()];
                        let sp = if extra == 0 { 0 } else { pitch as u32 };
                        encode_image(&src, w, h, nc, sp, &mut got, fmt, &p, 0).unwrap();
                        let rgba = reference_rgba(&src, w, h, nc, pitch, swz);
                        let want = enc(&rgba, w, h, 4, fmt, &Params::default());
                        assert_eq!(got, want, "{w}x{h} nc {nc} pitch {pitch} swz {swz:?} {fmt:?}");
                    }
                }
            }
        }
    }
}

#[test]
fn swizzle_constants_default_and_rejection() {
    let src = Rng(0x55aa_1234).bytes(4 * 4 * 4);
    for fmt in FORMATS {
        // Exhaustive check of all 256 u8 swizzle values in every slot: 0..=5 and 0xFF succeed, 6..=0xFE fail.
        for slot in 0..4 {
            for v in 0u8..=255 {
                let mut swz = [SWIZZLE_DEFAULT; 4];
                swz[slot] = v;
                let p = Params { swizzle: swz, ..Params::default() };
                let mut dst = vec![SENTINEL; 16];
                let res = encode_image(&src, 4, 4, 4, 0, &mut dst, fmt, &p, 0);
                if v <= 5 || v == SWIZZLE_DEFAULT {
                    assert_eq!(res, Ok(()), "slot {slot} val {v} {fmt:?}");
                } else {
                    assert_eq!(res, Err(Error::Swizzle), "slot {slot} val {v} {fmt:?}");
                    assert!(dst.iter().all(|&b| b == SENTINEL));
                }
            }
        }
        // All-default matches explicit identity [0, 1, 2, 3] for all num_comps 1..=4.
        for nc in 1..=4 {
            let s = &src[..(4 * 4 * nc) as usize];
            let a = enc(s, 4, 4, nc, fmt, &Params::default().with_swizzle([SWIZZLE_DEFAULT; 4]));
            let b = enc(s, 4, 4, nc, fmt, &Params::default().with_swizzle([0, 1, 2, 3]));
            assert_eq!(a, b, "default vs identity nc {nc} {fmt:?}");
            // Swizzle 4 (const 0) and 5 (const 255) match explicit all-zero / all-255 RGBA blocks.
            let zeros = vec![0u8; 4 * 4 * 4];
            let ones = vec![255u8; 4 * 4 * 4];
            assert_eq!(
                enc(s, 4, 4, nc, fmt, &Params::default().with_swizzle([SWIZZLE_ZERO; 4])),
                enc(&zeros, 4, 4, 4, fmt, &Params::default())
            );
            assert_eq!(
                enc(s, 4, 4, nc, fmt, &Params::default().with_swizzle([SWIZZLE_ONE; 4])),
                enc(&ones, 4, 4, 4, fmt, &Params::default())
            );
        }
    }
}

#[test]
fn alpha_const255_is_structural() {
    let src = [255u8; 64];
    let j = |nc: u32, swz: [u8; 4]| {
        let p = Params { swizzle: swz, ..Params::default() };
        validate(&src, 2, 2, nc, 0, Format::Bc7Rgba, &p, 0).map(|j| j.alpha_const255).unwrap()
    };
    assert!(j(1, [0, 1, 2, 3]));
    assert!(j(3, [0, 1, 2, 3]));
    assert!(j(1, [SWIZZLE_DEFAULT; 4]));
    assert!(j(3, [SWIZZLE_DEFAULT; 4]));
    assert!(j(3, [2, 2, 2, 3]));
    assert!(!j(3, [0, 1, 3, 0])); // A from R
    assert!(!j(1, [3, 3, 3, 0]));
    // 2 and 4 components: A comes from the data, even when the data is all 255.
    assert!(!j(2, [0, 1, 2, 3]));
    assert!(!j(4, [0, 1, 2, 3]));
    assert!(!j(2, [SWIZZLE_DEFAULT; 4]));
    assert!(!j(4, [SWIZZLE_DEFAULT; 4]));
    // Constant 255 (swizzle 5) makes output A structurally 255 for every num_comps.
    for nc in 1..=4 {
        assert!(j(nc, [0, 1, 2, SWIZZLE_ONE]));
        assert!(j(nc, [SWIZZLE_DEFAULT, SWIZZLE_DEFAULT, SWIZZLE_DEFAULT, SWIZZLE_ONE]));
        // Constant 0 (swizzle 4) is never 255.
        assert!(!j(nc, [0, 1, 2, SWIZZLE_ZERO]));
    }
}

#[test]
fn rgb_and_rgba_paths_agree_on_opaque_input() {
    let mut r = Rng(42);
    for flags in [
        C_PACK_BC7_FLAG_DEFAULT,
        C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL,
        C_PACK_BC7_FLAG_DEFAULT_NON_ANALYTICAL,
        0,
        C_PACK_BC7_FLAG_DEFAULT | C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA,
    ] {
        // Directly: fast_pack_bc7_auto_rgb == fast_pack_bc7_auto_rgba on opaque blocks.
        for _ in 0..300 {
            let mut px = [[0u8; 4]; 16];
            for c in &mut px {
                *c = [r.next() as u8, r.next() as u8, r.next() as u8, 255];
            }
            let (mut a, mut b) = ([0u8; 16], [0u8; 16]);
            bc7f::bc7f::fast_pack_bc7_auto_rgb(&mut a, &px, flags);
            bc7f::bc7f::fast_pack_bc7_auto_rgba(&mut b, &px, flags);
            assert_eq!(a, b);
        }
        // Through the API: RGB (the _rgb path) == RGBA with alpha 255 (the _rgba path).
        let (w, h) = (23u32, 19u32);
        let rgb = r.bytes((w * h * 3) as usize);
        let rgba: Vec<u8> = rgb.chunks_exact(3).flat_map(|c| [c[0], c[1], c[2], 255]).collect();
        let p = Params { bc7f_flags: flags, ..Params::default() };
        assert_eq!(enc(&rgb, w, h, 3, Format::Bc7Rgba, &p), enc(&rgba, w, h, 4, Format::Bc7Rgba, &p));
    }
}

/// The image padded to a multiple of 4 by replicating the last column / row (basisu's `crop_dup_borders()`).
fn pad_by_replication(src: &[u8], w: u32, h: u32, nc: u32) -> (Vec<u8>, u32, u32) {
    let (pw, ph) = padded_dimensions(w, h);
    let nc = nc as usize;
    let mut out = Vec::with_capacity(pw as usize * ph as usize * nc);
    for y in 0..ph as usize {
        let sy = y.min(h as usize - 1);
        for x in 0..pw as usize {
            let sx = x.min(w as usize - 1);
            let o = (sy * w as usize + sx) * nc;
            out.extend_from_slice(&src[o..o + nc]);
        }
    }
    (out, pw, ph)
}

#[test]
fn padded_copy_encodes_identically() {
    let mut r = Rng(7);
    for &(w, h) in &[(1u32, 1u32), (2, 3), (5, 5), (6, 1), (13, 22), (33, 31), (4, 7)] {
        for nc in 1..=4 {
            let src = r.bytes((w * h * nc) as usize);
            let (padded, pw, ph) = pad_by_replication(&src, w, h, nc);
            for fmt in FORMATS {
                for swz in [[0, 1, 2, 3], [3, 0, 1, 2]] {
                    let p = Params { swizzle: swz, ..Params::default() };
                    assert_eq!(enc(&src, w, h, nc, fmt, &p), enc(&padded, pw, ph, nc, fmt, &p), "{w}x{h} nc {nc}");
                }
            }
        }
    }
}

#[test]
fn huge_sides_16384_16385() {
    let p = Params::default();
    for &(w, h) in &[(16384u32, 1u32), (16385, 1), (1, 16384), (1, 16385), (16385, 5)] {
        let src = Rng(u64::from(w) * 3 + u64::from(h)).bytes((w * h) as usize);
        for fmt in FORMATS {
            let a = enc(&src, w, h, 1, fmt, &p);
            assert_eq!(a.len(), w.div_ceil(4) as usize * h.div_ceil(4) as usize * 16);
            // The last block column of 16385 (one real texel, replicated) equals a 1x1 image of that texel.
            if w == 16385 && h == 1 {
                let b = enc(&src[16384..], 1, 1, 1, fmt, &p);
                assert_eq!(&a[a.len() - 16..], &b[..]);
            }
        }
    }
}

#[test]
fn band_rule_matches_cpp() {
    // Serial: fewer than 1024 blocks, one thread, or a single band.
    assert_eq!(block_rows_per_band(8, 8, 4), None); // 64 blocks: < 1024
    assert_eq!(block_rows_per_band(33, 31, 4), None); // 1023 blocks: < 1024
    assert_eq!(block_rows_per_band(1000, 1000, 1), None);
    assert_eq!(block_rows_per_band(1000, 1000, 0), None);
    assert_eq!(block_rows_per_band(1024, 1, 8), None); // one block row
    // 32x32 blocks (128x128 texels = 1024 blocks, exact threshold): min 2 rows (64 blocks/band).
    assert_eq!(block_rows_per_band(32, 32, 2), Some(4)); // 8 bands
    assert_eq!(block_rows_per_band(32, 32, 4), Some(2)); // 16 bands
    assert_eq!(block_rows_per_band(32, 32, 16), Some(2)); // capped by min 64 blocks/band -> 16 bands
    // 64x16 blocks (1024 blocks): min 1 row, 8 threads -> 32 target bands -> 1 row (16 bands).
    assert_eq!(block_rows_per_band(64, 16, 8), Some(1));
    // 256x256 blocks (1024x1024 texels), 4 threads: 16 target bands -> 16 rows (min 1).
    assert_eq!(block_rows_per_band(256, 256, 4), Some(16));
    // 64x64 blocks (256x256 texels): min 1 row per band -> 16 bands at 4 threads, 64 bands at 64 threads.
    assert_eq!(block_rows_per_band(64, 64, 4), Some(4));
    assert_eq!(block_rows_per_band(64, 64, 64), Some(1));
    // 1024x16 blocks (4096x64 texels): min 1 row, 4 threads -> 16 target bands -> 1 row.
    assert_eq!(block_rows_per_band(1024, 16, 4), Some(1));
    // The 1024 thread cap: 4096 target bands.
    assert_eq!(block_rows_per_band(1024, 100_000, 5000), Some(25));
    assert_eq!(block_rows_per_band(1024, 100_000, 1024), Some(25));
    // Tall/skinny: 1x1000 (< 1024) serial; 1x1024 -> min 64 rows -> 16 bands.
    assert_eq!(block_rows_per_band(1, 1000, 8), None);
    assert_eq!(block_rows_per_band(1, 1024, 8), Some(64));
    assert_eq!(block_rows_per_band(u32::MAX, 2, 8), Some(1));
}

#[test]
fn threads_give_identical_bytes() {
    let mut r = Rng(99);
    let sizes: &[(u32, u32, u32)] = if cfg!(debug_assertions) {
        &[(256, 256, 4), (4096, 64, 3), (1024, 1024, 4), (300, 257, 2)]
    } else {
        &[(256, 256, 4), (4096, 64, 3), (1024, 1024, 4), (1024, 1024, 1), (300, 257, 2), (2048, 2048, 4)]
    };
    for &(w, h, nc) in sizes {
        let src = r.bytes((w * h * nc) as usize);
        for fmt in FORMATS {
            for flags in [C_PACK_BC7_FLAG_DEFAULT, C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL] {
                let p1 = Params { bc7f_flags: flags, astc_bc7f_flags: flags, ..Params::default() };
                let serial = enc(&src, w, h, nc, fmt, &p1);
                for threads in [4, 0, 3, 64, 2000, usize::MAX] {
                    let p = Params { threads, ..p1.clone() };
                    // A padded pitch too, with sentinels between rows.
                    let pitch = w.div_ceil(4) + 1;
                    let mut dst = vec![SENTINEL; output_size_in_bytes(fmt, w, h, pitch).unwrap() + 16];
                    encode_image(&src, w, h, nc, 0, &mut dst, fmt, &p, pitch).unwrap();
                    let rowb = w.div_ceil(4) as usize * 16;
                    let pb = pitch as usize * 16;
                    for by in 0..h.div_ceil(4) as usize {
                        assert_eq!(&dst[by * pb..by * pb + rowb], &serial[by * rowb..(by + 1) * rowb]);
                        if by + 1 < h.div_ceil(4) as usize {
                            assert!(dst[by * pb + rowb..(by + 1) * pb].iter().all(|&b| b == SENTINEL));
                        }
                    }
                    let end = output_size_in_bytes(fmt, w, h, pitch).unwrap();
                    assert!(dst[end..].iter().all(|&b| b == SENTINEL));
                    assert_eq!(enc(&src, w, h, nc, fmt, &p), serial, "{w}x{h} threads {threads}");
                }
            }
        }
    }
}

#[test]
fn every_flag_bit_encodes() {
    // Every valid single-bit-plus-dependencies flag set encodes without panicking, for both formats.
    let src = Rng(3).bytes(9 * 7 * 4);
    for bit in 0..15 {
        let mut f = 1u32 << bit;
        if f & C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB != 0 {
            f |= C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB;
        }
        if f & C_PACK_BC7_FLAG_NON_ANALYTICAL_RGB != 0 {
            f |= C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB;
        }
        if f & C_PACK_BC7_FLAG_NON_ANALYTICAL_RGBA != 0 {
            f |= C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA;
        }
        for fmt in FORMATS {
            for exact in [false, true] {
                let p =
                    Params { bc7f_flags: f, astc_bc7f_flags: f, bc7_exact_opaque_alpha: exact, ..Params::default() };
                let _ = enc(&src, 9, 7, 4, fmt, &p);
            }
        }
    }
}

#[test]
fn exact_opaque_alpha_ors_the_flag() {
    let src = Rng(11).bytes(8 * 8 * 3);
    let a = enc(&src, 8, 8, 3, Format::Bc7Rgba, &Params { bc7_exact_opaque_alpha: true, ..Params::default() });
    let b = enc(
        &src,
        8,
        8,
        3,
        Format::Bc7Rgba,
        &Params { bc7f_flags: C_PACK_BC7_FLAG_DEFAULT | C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA, ..Params::default() },
    );
    assert_eq!(a, b);
}

#[test]
fn display_messages() {
    let all = [
        (Error::Unsupported, "isn't supported"),
        (Error::ZeroSize, "width or height is 0"),
        (Error::NumComps, "num_comps"),
        (Error::Swizzle, "swizzle"),
        (Error::Bc7fFlags, "bc7f_flags"),
        (Error::AstcBc7fFlags, "astc_bc7f_flags"),
        (Error::SrcPitch, "src_row_pitch_in_bytes"),
        (Error::SrcSizeOverflow, "source image's size"),
        (Error::SrcTooSmall, "source slice"),
        (Error::DstPitch, "dst_row_pitch_in_blocks"),
        (Error::DstBlocksOverflow, "in blocks"),
        (Error::DstSizeOverflow, "in bytes"),
        (Error::DstTooSmall, "dst is too small"),
    ];
    let msgs: Vec<String> = all.iter().map(|(e, _)| e.to_string()).collect();
    for ((e, key), m) in all.iter().zip(&msgs) {
        assert!(m.contains(key), "{e:?}: {m:?} lacks {key:?}");
        assert_eq!(msgs.iter().filter(|o| *o == m).count(), 1, "{e:?}: {m:?} is not distinct");
    }
    // The astc_bc7f_flags message must not be confused with bc7f_flags'.
    assert!(!msgs[4].contains("astc"));
}

#[test]
fn builder_methods() {
    let p = Params::default()
        .with_swizzle([3, 2, 1, 0])
        .with_bc7f_flags(5)
        .with_astc_bc7f_flags(7)
        .with_bc7_exact_opaque_alpha(true)
        .with_threads(9);
    assert_eq!(
        (p.swizzle, p.bc7f_flags, p.astc_bc7f_flags, p.bc7_exact_opaque_alpha, p.threads),
        ([3, 2, 1, 0], 5, 7, true, 9)
    );
    let mut q = p.clone();
    q.set_high_quality(true);
    assert_eq!(p.clone().with_high_quality(true), q);
    assert_eq!(p.with_high_quality(false).bc7f_flags, C_PACK_BC7_FLAG_DEFAULT);
}

#[test]
fn bc7f_flags_reexports() {
    use crate::bc7f_flags as f;
    // basisu_pack's -bc7f_level 0 / 1 / 2.
    assert_eq!(
        (
            f::C_PACK_BC7_FLAG_DEFAULT,
            f::C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL,
            f::C_PACK_BC7_FLAG_DEFAULT_NON_ANALYTICAL
        ),
        (0xFF, 0x3FF, 0xF7F)
    );
    assert_eq!(Params::default().bc7f_flags, f::C_PACK_BC7_FLAG_DEFAULT);
    let bits = [
        f::C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB,
        f::C_PACK_BC7_FLAG_USE_2_SUBSETS_RGBA,
        f::C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB,
        f::C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGB,
        f::C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGBA,
        f::C_PACK_BC7_FLAG_PBIT_OPT,
        f::C_PACK_BC7_FLAG_PBIT_OPT_MODE6,
        f::C_PACK_BC7_FLAG_USE_TRIVIAL_MODE6,
        f::C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB,
        f::C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA,
        f::C_PACK_BC7_FLAG_NON_ANALYTICAL_RGB,
        f::C_PACK_BC7_FLAG_NON_ANALYTICAL_RGBA,
        f::C_PACK_BC7_FLAG_ASTC_COMPATIBLE,
        f::C_PACK_BC7_FLAG_DISABLE_RGB_DUAL_PLANE,
        f::C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA,
    ];
    for (i, b) in bits.iter().enumerate() {
        assert_eq!(*b, 1 << i);
    }
    for preset in [
        f::C_PACK_BC7_FLAG_DEFAULT_FASTEST,
        f::C_PACK_BC7_FLAG_DEFAULT_FASTER,
        f::C_PACK_BC7_FLAG_DEFAULT_FAST,
        f::C_PACK_BC7_FLAG_DEFAULT,
        f::C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL,
        f::C_PACK_BC7_FLAG_DEFAULT_NON_ANALYTICAL,
    ] {
        assert!(f::is_valid(preset));
    }
    assert!(!f::is_valid(1 << 15));
    assert!(!f::is_valid(f::C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB));
}
