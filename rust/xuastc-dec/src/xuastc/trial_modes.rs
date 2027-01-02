// trial_modes.rs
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

//! The XUASTC LDR configuration tables: the per-block-size trial mode list (`g_encoder_trial_modes`), its grouping by
//! (CEM, subsets, CCS, grid size, grid anisotropy) (`g_grouped_encoder_trial_modes`), the unique partition pattern to
//! ASTC seed tables, the endpoint reuse deltas and the small constants the block decoders share.
//!
//! C++: `astc_ldr_t::create_encoder_trial_modes_table` (`basisu_transcoder.cpp`), `trial_mode` /
//! `grouped_trial_modes` (`basisu_transcoder_internal.h`), `s_astc_cfg_table` (`basisu_astc_cfgs.inl`,
//! embedded here as `astc_cfgs.bin`, 10311 x 3 bytes), `g_unique_to_seed_*` (`basisu_transcoder.cpp`,
//! generated into `part_seeds.rs`), `astc_6x6_hdr::g_reuse_xy_deltas` (`basisu_transcoder.cpp`).
//!
//! Every table is pure data or derived from data by integer code: identical on every platform.

use super::part_seeds::{G_TOTAL_UNIQUE_PATTERNS, G_UNIQUE_INDEX_TO_ASTC_PART_SEED};
use crate::astc_helpers::{
    CEM_LDR_LUM_ALPHA_DIRECT, CEM_LDR_LUM_DIRECT, CEM_LDR_RGB_BASE_PLUS_OFFSET, CEM_LDR_RGB_BASE_SCALE,
    CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A, CEM_LDR_RGB_DIRECT, CEM_LDR_RGBA_BASE_PLUS_OFFSET, CEM_LDR_RGBA_DIRECT,
    FIRST_VALID_ENDPOINT_ISE_RANGE, G_ASTC_BLOCK_SIZES, NUM_ASTC_BLOCK_SIZES,
};
use std::sync::OnceLock;

/// The packed configuration table: 10311 entries of 3 bytes (24 bits, LSB first). C++: `s_astc_cfg_table`
/// (`basisu_astc_cfgs.inl`, `BU_TOTAL_ASTC_CFGS` = 10311). CRC-32 0x35D156E9 (unit test).
static S_ASTC_CFG_TABLE: &[u8; 30_933] = include_bytes!("astc_cfgs.bin");

/// `BU_TOTAL_ASTC_CFGS` (`basisu_astc_cfgs.inl`).
#[cfg(test)]
pub const BU_TOTAL_ASTC_CFGS: usize = 10_311;

/// `CFG_PACK_EISE_BITS` (`basisu_transcoder_internal.h`).
const CFG_PACK_EISE_BITS: u32 = 5;
/// `CFG_PACK_WISE_BITS`.
const CFG_PACK_WISE_BITS: u32 = 4;
/// `CFG_PACK_CCS_BITS`.
const CFG_PACK_CCS_BITS: u32 = 3;
/// `CFG_PACK_SUBSETS_BITS`.
const CFG_PACK_SUBSETS_BITS: u32 = 2;
/// `CFG_PACK_CEM_BITS`.
const CFG_PACK_CEM_BITS: u32 = 3;
/// `CFG_PACK_GRID_BITS`.
const CFG_PACK_GRID_BITS: u32 = 7;

/// The six base CEMs a trial mode can use. C++: `s_unique_ldr_index_to_astc_cem` (`basisu_transcoder.cpp`).
pub const S_UNIQUE_LDR_INDEX_TO_ASTC_CEM: [u32; 6] = [
    CEM_LDR_LUM_DIRECT,
    CEM_LDR_LUM_ALPHA_DIRECT,
    CEM_LDR_RGB_BASE_SCALE,
    CEM_LDR_RGB_DIRECT,
    CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A,
    CEM_LDR_RGBA_DIRECT,
];

/// `OTM_NUM_CEMS` (`basisu_transcoder_internal.h`): CEMs 0..=13.
pub const OTM_NUM_CEMS: usize = 14;
/// `OTM_NUM_SUBSETS`: 1..=3 subsets.
pub const OTM_NUM_SUBSETS: usize = 3;
/// `OTM_NUM_CCS`: CCS -1..=3.
pub const OTM_NUM_CCS: usize = 5;
/// `OTM_NUM_GRID_SIZES`: small / large.
pub const OTM_NUM_GRID_SIZES: usize = 2;
/// `OTM_NUM_GRID_ANISOS`: W = H, W > H, W < H.
pub const OTM_NUM_GRID_ANISOS: usize = 3;
/// Number of (CEM, subsets, CCS, grid size, aniso) groups (1260).
pub const NUM_TM_GROUPS: usize =
    OTM_NUM_CEMS * OTM_NUM_SUBSETS * OTM_NUM_CCS * OTM_NUM_GRID_SIZES * OTM_NUM_GRID_ANISOS;

/// One trial mode (an ASTC block configuration without endpoints, weights and partition seed).
///
/// C++: `astc_ldr_t::trial_mode` (`basisu_transcoder_internal.h`).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct TrialMode {
    /// Weight grid width (2..=block width). C++: `m_grid_width`.
    pub grid_width: u32,
    /// Weight grid height. C++: `m_grid_height`.
    pub grid_height: u32,
    /// Base CEM (one of [`S_UNIQUE_LDR_INDEX_TO_ASTC_CEM`]). C++: `m_cem`.
    pub cem: u32,
    /// Dual plane channel, -1 = single plane. C++: `m_ccs_index`.
    pub ccs_index: i32,
    /// Endpoint ISE range (4..=20). C++: `m_endpoint_ise_range`.
    pub endpoint_ise_range: u32,
    /// Weight ISE range (0..=11). C++: `m_weight_ise_range`.
    pub weight_ise_range: u32,
    /// Partitions (1..=3). C++: `m_num_parts`.
    pub num_parts: u32,
}

/// `calc_grid_aniso_val` (`basisu_transcoder_internal.h`): 0 if `gw/bw == gh/bh`, 1 if X dominant, 2 if Y dominant (integer math).
#[must_use]
pub fn calc_grid_aniso_val(gw: u32, gh: u32, bw: u32, bh: u32) -> u32 {
    let lhs = gw * bh;
    let rhs = gh * bw;
    if lhs == rhs {
        0
    } else if lhs >= rhs {
        1
    } else {
        2
    }
}

/// `calc_grid_size_val` (`basisu_transcoder_internal.h`): 1 if the grid is at least `block - 1` in both dimensions.
#[must_use]
pub fn calc_grid_size_val(gw: u32, gh: u32, bw: u32, bh: u32) -> u32 {
    u32::from(gw >= bw.saturating_sub(1) && gh >= bh.saturating_sub(1))
}

/// The flat index of a group key (`[cem][subset][ccs][grid size][aniso]`, C++ array order), or `None` if a key part
/// is out of range.
#[must_use]
#[allow(clippy::many_single_char_names)]
pub fn group_index(cem: u32, subset: u32, ccs: u32, grid_size: u32, aniso: u32) -> Option<usize> {
    let (c, s, k, g, a) = (cem as usize, subset as usize, ccs as usize, grid_size as usize, aniso as usize);
    if c >= OTM_NUM_CEMS
        || s >= OTM_NUM_SUBSETS
        || k >= OTM_NUM_CCS
        || g >= OTM_NUM_GRID_SIZES
        || a >= OTM_NUM_GRID_ANISOS
    {
        return None;
    }
    Some(((((c * OTM_NUM_SUBSETS) + s) * OTM_NUM_CCS + k) * OTM_NUM_GRID_SIZES + g) * OTM_NUM_GRID_ANISOS + a)
}

/// The trial modes of one block size and their groups.
///
/// C++: `g_encoder_trial_modes[i]` + `g_grouped_encoder_trial_modes[i]`, built by `create_encoder_trial_modes_table`.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct TrialModes {
    /// Block size index (`astc_helpers::g_astc_block_sizes` order).
    pub block_size_index: u32,
    /// Block width.
    pub block_width: u32,
    /// Block height.
    pub block_height: u32,
    /// The modes, in table order (a stream's `tm_index` indexes this).
    pub modes: Vec<TrialMode>,
    /// For each group (see [`group_index`]), the trial mode indices in ascending order.
    pub groups: Vec<Vec<u32>>,
}

impl TrialModes {
    /// Builds the table for block size `block_size_index` (0..14).
    ///
    /// C++: `create_encoder_trial_modes_table` (`basisu_transcoder.cpp`; break on `gw > bw`, skip `gh > bh`).
    #[must_use]
    #[allow(clippy::many_single_char_names)]
    pub fn build(block_size_index: u32) -> Option<Self> {
        let &[bw, bh] = G_ASTC_BLOCK_SIZES.get(block_size_index as usize)?;
        let (bw, bh) = (u32::from(bw), u32::from(bh));
        let mut modes = Vec::with_capacity(3072);
        let mut groups = vec![Vec::new(); NUM_TM_GROUPS];
        for e in S_ASTC_CFG_TABLE.chunks_exact(3) {
            let &[b0, b1, b2] = e else { break };
            let mut packed = u32::from(b0) | (u32::from(b1) << 8) | (u32::from(b2) << 16);
            let mut take = |bits: u32| {
                let v = packed & ((1u32 << bits) - 1);
                packed >>= bits;
                v
            };
            let eise = take(CFG_PACK_EISE_BITS);
            let wise = take(CFG_PACK_WISE_BITS);
            let ccs = take(CFG_PACK_CCS_BITS);
            let subsets = take(CFG_PACK_SUBSETS_BITS);
            let cem_idx = take(CFG_PACK_CEM_BITS);
            let grid_wh = take(CFG_PACK_GRID_BITS);
            let gw = grid_wh / 11 + 2;
            if gw > bw {
                break; // sorted by grid width
            }
            let gh = grid_wh % 11 + 2;
            if gh > bh {
                continue;
            }
            let cem = *S_UNIQUE_LDR_INDEX_TO_ASTC_CEM.get(cem_idx as usize)?;
            #[allow(clippy::cast_possible_wrap)] // ccs <= 7
            let tm = TrialMode {
                ccs_index: ccs as i32 - 1,
                cem,
                endpoint_ise_range: eise + FIRST_VALID_ENDPOINT_ISE_RANGE,
                weight_ise_range: wise,
                grid_width: gw,
                grid_height: gh,
                num_parts: subsets + 1,
            };
            #[allow(clippy::cast_possible_truncation)] // < 10311
            let tm_index = modes.len() as u32;
            let gs = calc_grid_size_val(gw, gh, bw, bh);
            let ga = calc_grid_aniso_val(gw, gh, bw, bh);
            #[allow(clippy::cast_sign_loss)] // ccs_index >= -1
            let g = group_index(cem, subsets, (tm.ccs_index + 1) as u32, gs, ga)?;
            groups.get_mut(g)?.push(tm_index);
            modes.push(tm);
        }
        Some(Self { block_size_index, block_width: bw, block_height: bh, modes, groups })
    }

    /// The shared table of block size `block_size_index` (built once per process; `None` for an invalid index).
    #[must_use]
    pub fn get(block_size_index: u32) -> Option<&'static Self> {
        static TABLES: [OnceLock<Option<TrialModes>>; NUM_ASTC_BLOCK_SIZES as usize] =
            [const { OnceLock::new() }; NUM_ASTC_BLOCK_SIZES as usize];
        TABLES.get(block_size_index as usize)?.get_or_init(|| Self::build(block_size_index)).as_ref()
    }

    #[cfg(test)]
    /// The candidates of a group (empty if the key is out of range). C++: `get_tm_candidates` (`basisu_transcoder_internal.h`).
    #[must_use]
    pub fn candidates(&self, cem: u32, subset: u32, ccs: u32, grid_size: u32, aniso: u32) -> &[u32] {
        group_index(cem, subset, ccs, grid_size, aniso).and_then(|g| self.groups.get(g)).map_or(&[], Vec::as_slice)
    }
}

/// `g_total_unique_patterns[block size][parts - 2]`, or 0 for an invalid size / part count. C++:
/// `get_total_unique_patterns` (`basisu_transcoder.cpp`).
#[must_use]
pub fn get_total_unique_patterns(block_size_index: u32, num_parts: u32) -> u32 {
    let Some(p) = num_parts.checked_sub(2) else { return 0 };
    G_TOTAL_UNIQUE_PATTERNS.get(block_size_index as usize).and_then(|r| r.get(p as usize)).map_or(0, |&v| u32::from(v))
}

/// The ASTC partition seed of unique pattern `unique_pat_index`, or `None` if out of range. C++:
/// `unique_pat_index_to_part_seed` (`basisu_transcoder.cpp`).
#[must_use]
pub fn unique_pat_index_to_part_seed(block_size_index: u32, num_parts: u32, unique_pat_index: u32) -> Option<u16> {
    let p = num_parts.checked_sub(2)?;
    G_UNIQUE_INDEX_TO_ASTC_PART_SEED
        .get(p as usize)?
        .get(block_size_index as usize)?
        .get(unique_pat_index as usize)
        .copied()
}

/// `PART_HASH_BITS` (`basisu_transcoder_internal.h`).
pub const PART_HASH_BITS: u32 = 6;
/// `PART_HASH_SIZE`.
pub const PART_HASH_SIZE: usize = 1 << PART_HASH_BITS;
/// `TM_HASH_BITS` (`basisu_transcoder_internal.h`, full Zstd only).
pub const TM_HASH_BITS: u32 = 7;
/// `TM_HASH_SIZE`.
pub const TM_HASH_SIZE: usize = 1 << TM_HASH_BITS;

/// Fibonacci hash into the partition hash table. C++: `part_hash_index` (`basisu_transcoder_internal.h`).
#[must_use]
pub const fn part_hash_index(x: u32) -> usize {
    (x.wrapping_mul(2_654_435_769) & ((1 << PART_HASH_BITS) - 1)) as usize
}

/// Fibonacci hash into the trial mode hash table (full Zstd only). C++: `tm_hash_index` (`basisu_transcoder_internal.h`).
#[must_use]
pub const fn tm_hash_index(x: u32) -> usize {
    (x.wrapping_mul(2_654_435_769) & ((1 << TM_HASH_BITS) - 1)) as usize
}

/// `NUM_REUSE_XY_DELTAS` (`basisu_astc_hdr_core.h`).
pub const NUM_REUSE_XY_DELTAS: usize = 32;

/// The endpoint DPCM predictor offsets `(dx, dy)`, all causal (at most 4 rows up). C++:
/// `astc_6x6_hdr::g_reuse_xy_deltas` (`basisu_transcoder.cpp`).
pub const G_REUSE_XY_DELTAS: [(i32, i32); NUM_REUSE_XY_DELTAS] = [
    (-1, 0),
    (-2, 0),
    (-3, 0),
    (-4, 0),
    (3, -1),
    (2, -1),
    (1, -1),
    (0, -1),
    (-1, -1),
    (-2, -1),
    (-3, -1),
    (-4, -1),
    (3, -2),
    (2, -2),
    (1, -2),
    (0, -2),
    (-1, -2),
    (-2, -2),
    (-3, -2),
    (-4, -2),
    (3, -3),
    (2, -3),
    (1, -3),
    (0, -3),
    (-1, -3),
    (-2, -3),
    (-3, -3),
    (-4, -3),
    (3, -4),
    (2, -4),
    (1, -4),
    (0, -4),
];

/// The 8 base CEMs' model context index. C++: `cem_to_ldrcem_index` (`basisu_transcoder_internal.h`; any other CEM: Debug assert, 0).
#[must_use]
pub const fn cem_to_ldrcem_index(cem: u32) -> usize {
    match cem {
        CEM_LDR_LUM_ALPHA_DIRECT => 1,
        CEM_LDR_RGB_BASE_SCALE => 2,
        CEM_LDR_RGB_DIRECT => 3,
        CEM_LDR_RGB_BASE_PLUS_OFFSET => 4,
        CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A => 5,
        CEM_LDR_RGBA_DIRECT => 6,
        CEM_LDR_RGBA_BASE_PLUS_OFFSET => 7,
        _ => 0, // CEM_LDR_LUM_DIRECT, and (C++ Debug assert) anything else
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::astc_helpers::test_util::crc32;

    #[test]
    fn cfg_table_crc() {
        assert_eq!(crc32(S_ASTC_CFG_TABLE), 0x35D1_56E9);
        assert_eq!(S_ASTC_CFG_TABLE.len(), BU_TOTAL_ASTC_CFGS * 3);
    }

    #[test]
    fn seed_table_crc() {
        let mut bytes = Vec::new();
        let mut n = 0;
        for p in &G_UNIQUE_INDEX_TO_ASTC_PART_SEED {
            for t in p {
                for &v in *t {
                    bytes.extend_from_slice(&v.to_le_bytes());
                    n += 1;
                }
            }
        }
        assert_eq!(n, 15_990);
        assert_eq!(crc32(&bytes), 0x65DE_957D);
        for b in 0..14 {
            for p in 2..=3 {
                let t = get_total_unique_patterns(b, p);
                assert!(unique_pat_index_to_part_seed(b, p, t - 1).is_some());
                assert!(unique_pat_index_to_part_seed(b, p, t).is_none());
            }
        }
        assert_eq!(get_total_unique_patterns(0, 1), 0);
        assert_eq!(get_total_unique_patterns(14, 2), 0);
    }

    #[test]
    fn mode_counts() {
        // Expected trial mode counts per ASTC block size, in g_astc_block_sizes order.
        let want = [2219, 2944, 3801, 4534, 5320, 5610, 6460, 6359, 7248, 7681, 8483, 9285, 9798, 10_311];
        for (i, &n) in (0u32..).zip(want.iter()) {
            let t = TrialModes::get(i).unwrap();
            assert_eq!(t.modes.len(), n, "block size {i}");
            let grouped: usize = t.groups.iter().map(Vec::len).sum();
            assert_eq!(grouped, t.modes.len());
            for g in &t.groups {
                assert!(g.windows(2).all(|w| w[0] < w[1]));
            }
        }
        let t = TrialModes::get(0).unwrap();
        assert_ne!(t.candidates(8, 0, 0, 1, 0), &[] as &[u32]);
        assert_eq!(t.candidates(3, 0, 0, 0, 0), &[] as &[u32]);
        assert_eq!(t.candidates(14, 0, 0, 0, 0), &[] as &[u32]);
        assert!(TrialModes::get(14).is_none());
    }

    #[test]
    fn hashes() {
        assert_eq!(part_hash_index(0), 0);
        assert_eq!(part_hash_index(1), (0x9E37_79B9u32 & 0x3F) as usize);
        assert_eq!(tm_hash_index(3), (3u32.wrapping_mul(2_654_435_769) & 0x7F) as usize);
        assert_eq!(cem_to_ldrcem_index(13), 7);
        assert_eq!(cem_to_ldrcem_index(5), 0);
    }
}
