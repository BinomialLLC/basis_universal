// partition.rs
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

//! ASTC partitions: the ASTC partition hash and function, and the precomputed 2/3-subset
//! table [`texel_partitions`] (computed once on first use, like the C++ `init_tables()`; CRC-32 0x654ABD2F).
//! `compute_texel_partition` stays the reference; a unit test proves the table equal to it.

use super::{MAX_BLOCK_DIM, NUM_PARTITION_PATTERNS};

/// The ASTC partition-selection hash (all `u32` wrapping arithmetic).
///
/// C++: `astc_helpers::hash52` (`basisu_astc_helpers.h`)
// PORTING NOTE: u32 math. JS: `>>>` for every right shift and `>>> 0` after every add/sub/shl; Python: mask each step.
#[must_use]
pub const fn hash52(v: u32) -> u32 {
    let mut p = v;
    p ^= p >> 15;
    p = p.wrapping_sub(p << 17);
    p = p.wrapping_add(p << 7);
    p = p.wrapping_add(p << 4);
    p ^= p >> 5;
    p = p.wrapping_add(p << 16);
    p ^= p >> 7;
    p ^= p >> 3;
    p ^= p << 6;
    p ^= p >> 17;
    p
}

/// True for blocks with fewer than 31 texels (4x4, 5x4, 5x5, 6x5), whose partition coordinates are doubled. C++
/// Debug-asserts dimensions 4..=12; release computes `w * h < 31` for any input (u32 wrapping), and so does Rust.
///
/// C++: `astc_helpers::is_small_block` (`basisu_astc_helpers.h`)
#[must_use]
pub const fn is_small_block(block_width: u32, block_height: u32) -> bool {
    block_width.wrapping_mul(block_height) < 31
}

/// `0x3f & (s1 * x + s2 * y + s3 * z + r)` in wrapping `u32` arithmetic.
#[allow(clippy::cast_possible_wrap)] // a 6-bit value
#[allow(clippy::many_single_char_names)] // the C++ expression's names
const fn term(s1: u8, s2: u8, s3: u8, x: u32, y: u32, z: u32, r: u32) -> i32 {
    let v = (s1 as u32)
        .wrapping_mul(x)
        .wrapping_add((s2 as u32).wrapping_mul(y))
        .wrapping_add((s3 as u32).wrapping_mul(z))
        .wrapping_add(r);
    (v & 0x3f) as i32
}

/// The partition (0..=3) of texel `(x_in, y_in, z_in)` for partition seed `seed_in` and `num_partitions` subsets (ASTC
/// "Partition Pattern Generation"). Total, as in C++ release: `z_in != 0` (C++ Debug-asserts 0) is honoured, and
/// `num_partitions` values outside 2..=4 are computed with the same formula (1 gives 0 or 1; SPEC A.17 Q21). The
/// `u32` sums wrap exactly like the C++ unsigned arithmetic.
///
/// C++: `astc_helpers::compute_texel_partition` (`basisu_astc_helpers.h`, declared at 453)
#[must_use]
#[allow(clippy::many_single_char_names, clippy::cast_possible_truncation, clippy::cast_sign_loss)] // C++ names / casts
pub const fn compute_texel_partition(
    seed_in: u32,
    x_in: u32,
    y_in: u32,
    z_in: u32,
    num_partitions: i32,
    small_block: bool,
) -> i32 {
    let x = if small_block { x_in << 1 } else { x_in };
    let y = if small_block { y_in << 1 } else { y_in };
    let z = if small_block { z_in << 1 } else { z_in };
    // C++: seedIn + 1024 * (num_partitions - 1), int product converted to unsigned.
    let seed = seed_in.wrapping_add(1024i32.wrapping_mul(num_partitions.wrapping_sub(1)) as u32);
    let rnum = hash52(seed);

    let mut seed1 = (rnum & 0xf) as u8;
    let mut seed2 = ((rnum >> 4) & 0xf) as u8;
    let mut seed3 = ((rnum >> 8) & 0xf) as u8;
    let mut seed4 = ((rnum >> 12) & 0xf) as u8;
    let mut seed5 = ((rnum >> 16) & 0xf) as u8;
    let mut seed6 = ((rnum >> 20) & 0xf) as u8;
    let mut seed7 = ((rnum >> 24) & 0xf) as u8;
    let mut seed8 = ((rnum >> 28) & 0xf) as u8;
    let mut seed9 = ((rnum >> 18) & 0xf) as u8;
    let mut seed10 = ((rnum >> 22) & 0xf) as u8;
    let mut seed11 = ((rnum >> 26) & 0xf) as u8;
    // PORTING NOTE: no rotate operator in Python/JS: use the C++ form on the right, masked to u32 (JS: `>>> 0`).
    let mut seed12 = (rnum.rotate_left(2) & 0xf) as u8; // C++: ((rnum >> 30) | (rnum << 2)) & 0xf

    // Squares of nibbles: at most 225, no overflow.
    seed1 *= seed1;
    seed2 *= seed2;
    seed3 *= seed3;
    seed4 *= seed4;
    seed5 *= seed5;
    seed6 *= seed6;
    seed7 *= seed7;
    seed8 *= seed8;
    seed9 *= seed9;
    seed10 *= seed10;
    seed11 *= seed11;
    seed12 *= seed12;

    let sh_a = if (seed & 2) != 0 { 4 } else { 5 };
    let sh_b = if num_partitions == 3 { 6 } else { 5 };
    let sh1 = if (seed & 1) != 0 { sh_a } else { sh_b };
    let sh2 = if (seed & 1) != 0 { sh_b } else { sh_a };
    let sh3 = if (seed & 0x10) != 0 { sh1 } else { sh2 };

    seed1 >>= sh1;
    seed2 >>= sh2;
    seed3 >>= sh1;
    seed4 >>= sh2;
    seed5 >>= sh1;
    seed6 >>= sh2;
    seed7 >>= sh1;
    seed8 >>= sh2;
    seed9 >>= sh3;
    seed10 >>= sh3;
    seed11 >>= sh3;
    seed12 >>= sh3;

    let a = term(seed1, seed2, seed11, x, y, z, rnum >> 14);
    let b = term(seed3, seed4, seed12, x, y, z, rnum >> 10);
    let c = if num_partitions >= 3 { term(seed5, seed6, seed9, x, y, z, rnum >> 6) } else { 0 };
    let d = if num_partitions >= 4 { term(seed7, seed8, seed10, x, y, z, rnum >> 2) } else { 0 };

    if a >= b && a >= c && a >= d {
        0
    } else if b >= c && b >= d {
        1
    } else if c >= d {
        2
    } else {
        3
    }
}

/// One seed's plane of the table: `[y][x]`.
pub type TexelPartitionPlane = [[u8; MAX_BLOCK_DIM as usize]; MAX_BLOCK_DIM as usize];

/// The whole table: `NUM_PARTITION_PATTERNS` (1024) planes, indexed `[seed][y][x]` (147,456 bytes).
pub type TexelPartitionTable = [TexelPartitionPlane; NUM_PARTITION_PATTERNS as usize];

/// Builds the partition table at run time: per `[seed][y][x]`, low nibble (only for `x <= 6 && y <= 5`) =
/// small-block partitions `p2 | p3 << 2`, high nibble = large-block `p2 | p3 << 2` (SPEC A.4.2). Returns the 1024
/// planes on the heap. [`texel_partitions`] calls it once to build the shared table.
///
/// C++: `astc_helpers::precompute_texel_partition` (`basisu_astc_helpers.h`; C++ fills the static table)
#[doc(hidden)]
#[must_use]
#[allow(clippy::cast_sign_loss)] // partitions are 0..=3
pub fn precompute_texel_partition() -> Vec<TexelPartitionPlane> {
    let mut t = vec![[[0u8; 12]; 12]; NUM_PARTITION_PATTERNS as usize];
    for (seed, plane) in (0u32..).zip(t.iter_mut()) {
        for (y, row) in (0u32..).zip(plane.iter_mut()) {
            for (x, cell) in (0u32..).zip(row.iter_mut()) {
                let mut k = 0u32;
                // small block (width * height < 31)
                if x <= 6 && y <= 5 {
                    let v2 = compute_texel_partition(seed, x, y, 0, 2, true) as u32;
                    let v3 = compute_texel_partition(seed, x, y, 0, 3, true) as u32;
                    k |= v2 | (v3 << 2);
                }
                // not small block
                let v2 = compute_texel_partition(seed, x, y, 0, 2, false) as u32;
                let v3 = compute_texel_partition(seed, x, y, 0, 3, false) as u32;
                k |= (v2 | (v3 << 2)) << 4;
                // v2 <= 1, v3 <= 2: k <= 0xAA.
                *cell = k.to_le_bytes()[0];
            }
        }
    }
    t
}

/// The table, built once on first use (thread-safe).
static TEXEL_PARTITIONS: std::sync::OnceLock<Vec<TexelPartitionPlane>> = std::sync::OnceLock::new();

/// Precomputed 2/3-subset partitions of every seed, small and large blocks (1024 planes, 147,456 bytes, CRC-32
/// 0x654ABD2F). Like the C++, the table is computed by code rather than shipped as data: the first call runs
/// [`precompute_texel_partition`] (thread-safe, once per process); later calls return the same table. Unit tests pin
/// its CRC and its equality with [`compute_texel_partition`]; gate `partition` compares it with the C++ table.
///
/// C++: `astc_helpers::g_texel_partitions` (`basisu_astc_helpers.h`), filled by `init_tables()`
#[must_use]
pub fn texel_partitions() -> &'static [TexelPartitionPlane] {
    TEXEL_PARTITIONS.get_or_init(precompute_texel_partition)
}

/// The 2- or 3-subset partition of texel `(x, y)` from [`texel_partitions`]:
/// `(table[seed][y][x] >> ((subsets == 3 ? 2 : 0) + (w * h >= 31 ? 4 : 0))) & 3`. C++ Debug-asserts `seed < 1024`,
/// `subsets` 2..=3 and `x < block_width`, `y < block_height`; release only needs the table index in range, so Rust
/// returns `None` only for `seed >= 1024`, `x >= 12` or `y >= 12` (out-of-bounds reads in C++; rule R8) and the
/// C++ release value otherwise. Parameter order as in C++ (A.15 lists `num_partitions` last).
///
/// C++: `astc_helpers::get_precomputed_texel_partition` (`basisu_astc_helpers.h`, declared at 456)
#[must_use]
#[allow(clippy::cast_possible_wrap)] // a 2-bit value
pub fn get_precomputed_texel_partition(
    block_width: u32,
    block_height: u32,
    seed: u32,
    x: u32,
    y: u32,
    subsets: u32,
) -> Option<i32> {
    let v = *texel_partitions()
        .get(usize::try_from(seed).ok()?)?
        .get(usize::try_from(y).ok()?)?
        .get(usize::try_from(x).ok()?)?;
    let mut shift = if subsets == 3 { 2 } else { 0 };
    shift += u32::from(block_width.wrapping_mul(block_height) >= 31) * 4;
    let res = ((u32::from(v) >> shift) & 3) as i32;
    // The C++ Debug sanity check (basisu_astc_helpers.h), only for in-contract arguments, where it is an invariant of the table:
    // a valid block size, 2 or 3 subsets, the texel inside the block.
    if cfg!(debug_assertions)
        && (subsets == 2 || subsets == 3)
        && super::is_valid_block_size(block_width, block_height)
        && x < block_width
        && y < block_height
    {
        #[allow(clippy::cast_possible_wrap)] // 2 or 3
        let np = subsets as i32;
        debug_assert_eq!(res, compute_texel_partition(seed, x, y, 0, np, is_small_block(block_width, block_height)));
    }
    Some(res)
}

/// Builds the partition table now (if not yet built), then runs the empty sanity check, like the C++. Optional: the
/// table is also built on first use.
///
/// C++: `astc_helpers::precompute_texel_partitions` (`basisu_astc_helpers.h`)
pub fn precompute_texel_partitions() {
    let _ = texel_partitions();
    sanity_check_texel_partition_tables();
}

/// Empty in C++ (its body is `#if 0`); the check it would perform (table == function for every size, seed, texel, 2
/// and 3 subsets) is the unit test `lut_equals_compute_texel_partition`.
///
/// C++: `astc_helpers::sanity_check_texel_partition_tables` (`basisu_astc_helpers.h`)
pub fn sanity_check_texel_partition_tables() {}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::astc_helpers::G_ASTC_BLOCK_SIZES;
    use crate::astc_helpers::test_util::crc32;

    #[test]
    fn hash52_vectors() {
        assert_eq!([0, 1, 1024, 2047, 4095].map(hash52), [0, 0x0C46_F563, 0xBD3D_4343, 0x94F7_5EB7, 0x85C5_59B5]);
    }

    #[test]
    fn lut_crc_and_spec_crcs() {
        let t = texel_partitions();
        assert_eq!(t.len(), 1024);
        assert_eq!(crc32(t.as_flattened().as_flattened()), 0x654A_BD2F);
        assert_eq!(t[0][0][0], 136);
        assert!(core::ptr::eq(t, texel_partitions())); // built once
        let mut p4 = Vec::new();
        let mut all = Vec::new();
        for &[w, h] in &G_ASTC_BLOCK_SIZES {
            let (w, h) = (u32::from(w), u32::from(h));
            let small = is_small_block(w, h);
            for seed in 0..1024 {
                for y in 0..h {
                    for x in 0..w {
                        p4.push(u8::try_from(compute_texel_partition(seed, x, y, 0, 4, small)).unwrap());
                    }
                }
            }
            for np in 2..=4 {
                for seed in 0..1024 {
                    for y in 0..h {
                        for x in 0..w {
                            all.push(u8::try_from(compute_texel_partition(seed, x, y, 0, np, small)).unwrap());
                        }
                    }
                }
            }
        }
        assert_eq!(crc32(&p4), 0xFD82_F156);
        assert_eq!((all.len(), crc32(&all)), (2_558_976, 0xFE93_44CD));
    }

    #[test]
    fn lut_equals_compute_texel_partition() {
        for &[w, h] in &G_ASTC_BLOCK_SIZES {
            let (w, h) = (u32::from(w), u32::from(h));
            for seed in 0..1024 {
                for y in 0..h {
                    for x in 0..w {
                        for np in [2u32, 3] {
                            let want = compute_texel_partition(
                                seed,
                                x,
                                y,
                                0,
                                i32::try_from(np).unwrap(),
                                is_small_block(w, h),
                            );
                            assert_eq!(get_precomputed_texel_partition(w, h, seed, x, y, np), Some(want));
                        }
                    }
                }
            }
        }
        assert_eq!(get_precomputed_texel_partition(4, 4, 1024, 0, 0, 2), None);
        assert_eq!(get_precomputed_texel_partition(12, 12, 0, 12, 0, 2), None);
        assert!(get_precomputed_texel_partition(4, 4, 5, 11, 11, 4).is_some());
        assert!(is_small_block(6, 5) && !is_small_block(6, 6) && !is_small_block(u32::MAX, 2));
        // Out-of-contract arguments are total (no panic).
        let _ = compute_texel_partition(u32::MAX, u32::MAX, u32::MAX, 7, i32::MIN, true);
        let _ = compute_texel_partition(3, 1, 2, 0, i32::MAX, false);
        precompute_texel_partitions();
    }
}
