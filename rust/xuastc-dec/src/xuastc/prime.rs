// prime.rs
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

//! Port of XUASTC LDR model priming, "prior set 0" (striped containers, flags bit 0; syntax 3 and 4 only).
//!
//! C++: namespace `basist::arith` in `transcoder/basisu_transcoder.cpp` (tables, counts, priming, self-check) and
//! `xuastc_ldr_prime_stripe_models` (`basisu_transcoder.cpp`); declarations in `basisu_transcoder_internal.h`. Spec (normative):
//! wiki `XUASTC-LDR-Stripes.md` "Model Priming".
//!
//! Integer only: every platform must build bit-identical primed models. The per-model counts (2933 of them) are built by
//! the same algorithm as the C++ `xuastc_ldr_init_prior_counts`, but as a `const` evaluated at compile time
//! ([`G_PRIOR_COUNTS`]) instead of once per process at init: no init order, no global mutable state. The golden hash
//! [`XUASTC_LDR_PRIMED_MODELS_GOLDEN_HASH`] is checked by a unit test and, like the C++
//! (`BASISU_XUASTC_LDR_PRIMING_SELF_CHECK` = 1), once per process before the first priming (fail closed).

use super::arith::{ArithBitModel, ArithDataModel, ArithError, FNV1A_64_OFFSET_BASIS, floor_log2i};
use crate::astc_helpers;
use std::sync::OnceLock;

/// Prior shape (C++ anonymous enum, `basisu_transcoder.cpp`): DPCM residuals with wrap-around,
/// `w[r] = 4096 * rho^min(r, n - r) + p2`, `rho = (p0 + p1 * floor(log2(n))) / 4096`.
pub const PRIOR_SHAPE_DPCM: u8 = 0;
/// Prior shape: a weight table (1 past its end), plus `p0` on the symbol the model's context selects.
pub const PRIOR_SHAPE_TABLE: u8 = 1;
/// Prior shape: DCT run lengths `0..n-1` geometric with ratio `p0 / 4096`; the EOB symbol `n - 1` gets 2/5 of their total.
pub const PRIOR_SHAPE_RUN: u8 = 2;
/// Prior shape: DCT AC magnitudes `m = sym + 1`, `2^24 / (m * m * (m + 3) / 4 + 1)`.
pub const PRIOR_SHAPE_MAG: u8 = 3;
/// Prior shape: a bell around the centre, `w[j] = table[min((|2j - (n - 1)| * 25 + n) / (2n), len - 1)]`.
pub const PRIOR_SHAPE_BELL: u8 = 4;

/// One model family of the prior.
///
/// C++: `arith::xuastc_ldr_prior_family` (`basisu_transcoder.cpp`).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct XuastcLdrPriorFamily {
    /// `PRIOR_SHAPE_*`.
    pub shape: u8,
    /// Size of the family's model array.
    pub num_models: u8,
    /// The prior's total pseudo-count (strength) is `1 << strength_log2`.
    pub strength_log2: u8,
    /// Table / bell shapes: model `m`'s table is `G_PRIOR_WEIGHTS[tab_ofs + m * tab_stride..][..tab_len]`.
    pub tab_ofs: u8,
    /// Table length.
    pub tab_len: u8,
    /// Table stride per model.
    pub tab_stride: u8,
    /// Table shape: `G_PRIOR_CTX_SYMS[ctx_ofs + m]` is the symbol that gets `p0` extra (0xFF: none).
    pub ctx_ofs: u8,
    /// Shape parameter p0.
    pub p0: u16,
    /// Shape parameter p1.
    pub p1: u16,
    /// Shape parameter p2.
    pub p2: u16,
}

/// C++: `arith::g_prior_weights` (`basisu_transcoder.cpp`).
pub const G_PRIOR_WEIGHTS: [u16; 94] = [
    64, 927, 2, 2, 2, 3, // [0] mode: SOLID, RAW, REUSE L/U/D, RUN
    60, 2, 2, 2, 60, 2, 60, 2, 60, 2, 2, 2, 60, 2, // [6] CEM: the common LDR CEMs 0/4/6/8/12
    4, 2, 1, // [20] subset count
    100, 40, 30, 10, 1, // [23] CCS
    15, 15, // [28] grid size
    3, 2, 2, // [30] grid anisotropy
    4096, 3862, 3236, 2411, 1597, 940, 492, 229, 95, 35, 11, 3, 1, // [33] DCT mean bell
    345, 74, 49, 44, 23, 32, 63, 116, 45, 19, 12, 10, 9, 12, 15, 19, 16, 10, 8, 6, 6, 7, 8, 8, 8, 7, 5, 5, 5, 5, 5,
    6, // [46] endpoint reuse delta (g_reuse_xy_deltas order)
    45, 40, 57, 857, 342, 81, 55, 522, 101, 288, 48, 563, 582, 122, 24, 272, // [78] config reuse per context
];

/// C++: `arith::g_prior_ctx_syms` (`basisu_transcoder.cpp`).
pub const G_PRIOR_CTX_SYMS: [u8; 16] = [
    0, 4, 6, 8, 9, 10, 12, 13, // [0] CEM: the previous base CEM (its ldrcem index is the context)
    0, 0xFF, 0xFF, 0xFF, 0xFF, // [8] CCS: context 0 only
    0, 1, 2, // [13] the previous value is the context
];

/// `astc_helpers::TOTAL_ENDPOINT_ISE_RANGES` (`basisu_astc_helpers.h`): endpoint ranges 4..=20.
pub const TOTAL_ENDPOINT_ISE_RANGES: usize = astc_helpers::TOTAL_ENDPOINT_ISE_RANGES as usize;
/// `astc_helpers::TOTAL_WEIGHT_ISE_RANGES` (`basisu_astc_helpers.h`): weight ranges 0..=11.
pub const TOTAL_WEIGHT_ISE_RANGES: usize = astc_helpers::TOTAL_WEIGHT_ISE_RANGES as usize;
/// `astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE` (`basisu_astc_helpers.h`).
pub const FIRST_VALID_ENDPOINT_ISE_RANGE: usize = astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE as usize;
/// `astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE` (`basisu_astc_helpers.h`).
pub const FIRST_VALID_WEIGHT_ISE_RANGE: usize = astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE as usize;

/// `astc_ldr_t::xuastc_mode::cMODE_TOTAL` (`basisu_transcoder_internal.h`).
pub const XUASTC_MODE_TOTAL: u16 = 6;
/// `astc_ldr_t::OTM_NUM_CEMS` (`basisu_transcoder_internal.h`).
pub const OTM_NUM_CEMS: u16 = 14;
/// `astc_ldr_t::OTM_NUM_SUBSETS` (`basisu_transcoder_internal.h`).
pub const OTM_NUM_SUBSETS: u16 = 3;
/// `astc_ldr_t::OTM_NUM_CCS` (`basisu_transcoder_internal.h`).
pub const OTM_NUM_CCS: u16 = 5;
/// `astc_ldr_t::OTM_NUM_GRID_SIZES` (`basisu_transcoder_internal.h`).
pub const OTM_NUM_GRID_SIZES: u16 = 2;
/// `astc_ldr_t::OTM_NUM_GRID_ANISOS` (`basisu_transcoder_internal.h`).
pub const OTM_NUM_GRID_ANISOS: u16 = 3;
/// `astc_ldr_t::DCT_MEAN_LEVELS0` (`basisu_transcoder_internal.h`).
pub const DCT_MEAN_LEVELS0: u32 = 9;
/// `astc_ldr_t::DCT_MEAN_LEVELS1` (`basisu_transcoder_internal.h`).
pub const DCT_MEAN_LEVELS1: u32 = 33;
/// `astc_6x6_hdr::NUM_REUSE_XY_DELTAS` (`basisu_astc_hdr_core.h`).
pub const NUM_REUSE_XY_DELTAS: u16 = 32;
/// `astc_ldr_t::cMaxConfigReuseNeighbors` (`basisu_transcoder_internal.h`).
pub const MAX_CONFIG_REUSE_NEIGHBORS: u16 = 3;
/// The DCT run length alphabet (64 = EOB), `basisu_transcoder.cpp`.
pub const DCT_RUN_LEN_SYMS: u32 = 65;
/// The DCT AC magnitude alphabet, `basisu_transcoder.cpp`.
pub const DCT_COEFF_MAG_SYMS: u32 = 255;

/// The 14 data model families in `XuastcLdrPriorModels` order.
///
/// C++: `arith::g_prior_families` (`basisu_transcoder.cpp`).
pub const G_PRIOR_FAMILIES: [XuastcLdrPriorFamily; 14] = {
    const fn f(
        shape: u8,
        num_models: usize,
        strength_log2: u8,
        tab: (u8, u8, u8),
        ctx_ofs: u8,
        p: (u16, u16, u16),
    ) -> XuastcLdrPriorFamily {
        #[allow(clippy::cast_possible_truncation)] // <= 17
        let num_models = num_models as u8;
        XuastcLdrPriorFamily {
            shape,
            num_models,
            strength_log2,
            tab_ofs: tab.0,
            tab_len: tab.1,
            tab_stride: tab.2,
            ctx_ofs,
            p0: p.0,
            p1: p.1,
            p2: p.2,
        }
    }
    [
        f(PRIOR_SHAPE_TABLE, 1, 5, (0, 6, 0), 0xFF, (0, 0, 0)),    // mode
        f(PRIOR_SHAPE_DPCM, 4, 10, (0, 0, 0), 0xFF, (2339, 0, 3)), // solid color DPCM: rho .571
        f(PRIOR_SHAPE_DPCM, TOTAL_ENDPOINT_ISE_RANGES, 10, (0, 0, 0), 0xFF, (1282, 198, 4)), // endpoint DPCM
        f(PRIOR_SHAPE_DPCM, TOTAL_WEIGHT_ISE_RANGES, 7, (0, 0, 0), 0xFF, (1854, 403, 0)), // weight DPCM
        f(PRIOR_SHAPE_TABLE, 8, 4, (6, 14, 0), 0, (700, 0, 0)),    // CEM
        f(PRIOR_SHAPE_TABLE, OTM_NUM_SUBSETS as usize, 4, (20, 3, 0), 13, (4, 0, 0)), // subset count
        f(PRIOR_SHAPE_TABLE, OTM_NUM_CCS as usize, 4, (23, 5, 0), 8, (500, 0, 0)), // CCS
        f(PRIOR_SHAPE_TABLE, OTM_NUM_GRID_SIZES as usize, 4, (28, 2, 0), 13, (70, 0, 0)), // grid size
        f(PRIOR_SHAPE_TABLE, OTM_NUM_GRID_ANISOS as usize, 4, (30, 3, 0), 13, (4, 0, 0)), // grid anisotropy
        f(PRIOR_SHAPE_RUN, 1, 10, (0, 0, 0), 0xFF, (1438, 0, 0)),  // DCT run lengths: rho .351
        f(PRIOR_SHAPE_MAG, 1, 10, (0, 0, 0), 0xFF, (0, 0, 0)),     // DCT AC magnitudes
        f(PRIOR_SHAPE_BELL, 2, 8, (33, 13, 0), 0xFF, (0, 0, 0)),   // DCT mean
        f(PRIOR_SHAPE_TABLE, 1, 8, (46, 32, 0), 0xFF, (0, 0, 0)),  // endpoint reuse delta
        f(PRIOR_SHAPE_TABLE, 4, 4, (78, 4, 4), 0xFF, (0, 0, 0)),   // config reuse
    ]
};

/// The full arith model set of one stripe as both coders declare it: model count, alphabet size (0: the endpoint ISE
/// ranges, 1: the weight ISE ranges, 0xFFFF: `DCT_MEAN_LEVELS0/1`), `faster_update`.
///
/// C++: `arith::g_prior_hash_families` (`basisu_transcoder.cpp`).
#[allow(clippy::cast_possible_truncation)] // the model counts are <= 17
pub const G_PRIOR_HASH_FAMILIES: [[u16; 3]; 14] = [
    [1, XUASTC_MODE_TOTAL, 0],
    [4, 256, 1],
    [TOTAL_ENDPOINT_ISE_RANGES as u16, 0, 0],
    [TOTAL_WEIGHT_ISE_RANGES as u16, 1, 0],
    [8, OTM_NUM_CEMS, 0],
    [OTM_NUM_SUBSETS, OTM_NUM_SUBSETS, 0],
    [OTM_NUM_CCS, OTM_NUM_CCS, 0],
    [OTM_NUM_GRID_SIZES, OTM_NUM_GRID_SIZES, 0],
    [OTM_NUM_GRID_ANISOS, OTM_NUM_GRID_ANISOS, 0],
    [1, 65, 0],
    [1, 255, 0],
    [2, 0xFFFF, 0],
    [1, NUM_REUSE_XY_DELTAS, 0],
    [4, MAX_CONFIG_REUSE_NEIGHBORS + 1, 0],
];

/// C++: `arith::XUASTC_LDR_PRIOR_NUM_DATA_MODELS` (`basisu_transcoder.cpp`).
pub const XUASTC_LDR_PRIOR_NUM_DATA_MODELS: usize = 64;
/// C++: `arith::XUASTC_LDR_PRIOR_NUM_BIT_MODELS` (`basisu_transcoder.cpp`).
pub const XUASTC_LDR_PRIOR_NUM_BIT_MODELS: usize = 14;
/// C++: `arith::XUASTC_LDR_PRIOR_NUM_COUNTS` (`basisu_transcoder.cpp`): the sum of every data model's alphabet.
pub const XUASTC_LDR_PRIOR_NUM_COUNTS: usize = 2933;
/// C++: `arith::XUASTC_LDR_PRIMED_MODELS_GOLDEN_HASH` (`basisu_transcoder.cpp`).
pub const XUASTC_LDR_PRIMED_MODELS_GOLDEN_HASH: u64 = 0xAD08_C07F_A708_3F41;

/// The bit model families' sizes: `is_base_ofs`, `use_dpcm_endpoints`, `use_dct`, `endpoints_use_bc`,
/// `use_part_hash`. C++: `s_bit_family_sizes` (`basisu_transcoder.cpp`).
pub const BIT_FAMILY_SIZES: [usize; 5] = [1, 1, 4, 4, 4];
/// P(1) in percent per bit model, in family order. C++: `s_bit_p1_percent` (`basisu_transcoder.cpp`).
pub const BIT_P1_PERCENT: [u8; XUASTC_LDR_PRIOR_NUM_BIT_MODELS] = [
    3,  // is_base_ofs
    98, // use_dpcm_endpoints
    16, 64, 56, 95, // use_dct, ctx = left used DCT | (upper used DCT) << 1
    23, 61, 60, 82, // endpoints_use_bc
    31, 31, 31, 31, // use_part_hash
];
/// Total pseudo-count of every primed bit model. C++: `BIT_STRENGTH` (`basisu_transcoder.cpp`).
pub const BIT_STRENGTH: u32 = 16;

/// The alphabet size of data model `m` of family `f`, as both coders declare it (0 if `f` / `m` is out of range).
///
/// C++: `arith::xuastc_ldr_prior_num_syms` (`basisu_transcoder.cpp`).
#[must_use]
#[allow(clippy::indexing_slicing, clippy::cast_lossless)] // indices checked just before use; u16 -> u32 in const context
pub const fn xuastc_ldr_prior_num_syms(f: usize, m: usize) -> u32 {
    if f >= G_PRIOR_HASH_FAMILIES.len() {
        return 0;
    }
    let fam = G_PRIOR_HASH_FAMILIES[f];
    if m >= fam[0] as usize {
        return 0;
    }
    match fam[1] {
        0 => astc_helpers::G_BISE_LEVELS[FIRST_VALID_ENDPOINT_ISE_RANGE + m] as u32, // m < 17: index <= 20
        1 => astc_helpers::G_BISE_LEVELS[FIRST_VALID_WEIGHT_ISE_RANGE + m] as u32,   // m < 12
        0xFFFF => {
            if m != 0 {
                DCT_MEAN_LEVELS1
            } else {
                DCT_MEAN_LEVELS0
            }
        }
        n => n as u32,
    }
}

/// The primed counts of every data model: model `k` (in family order) gets `counts[ofs[k]..ofs[k + 1]]`.
///
/// C++: `g_prior_counts` / `g_prior_count_ofs` (`basisu_transcoder.cpp`).
#[derive(Debug, Clone, PartialEq, Eq, Hash)]
pub struct XuastcLdrPriorCounts {
    /// All counts, each in `1..=1024` (the largest strength).
    pub counts: [u16; XUASTC_LDR_PRIOR_NUM_COUNTS],
    /// Start of each model's counts; `ofs[64]` = 2933.
    pub ofs: [u16; XUASTC_LDR_PRIOR_NUM_DATA_MODELS + 1],
}

impl XuastcLdrPriorCounts {
    /// Data model `k`'s counts (family order), or `None` if `k` >= 64.
    #[must_use]
    pub fn model_counts(&self, k: usize) -> Option<&[u16]> {
        let start = usize::from(*self.ofs.get(k)?);
        let end = usize::from(*self.ofs.get(k + 1)?);
        self.counts.get(start..end)
    }
}

/// Builds the primed counts: each data model's prior shape scaled to its family's strength,
/// `count[i] = max(1, (w[i] * strength + W / 2) / W)` in u64 (`W` = sum of the weights).
///
/// C++: `arith::xuastc_ldr_init_prior_counts` (`basisu_transcoder.cpp`). Evaluated at compile time
/// ([`G_PRIOR_COUNTS`]), so every inconsistency the C++ guards against at run time (alphabet outside 2..=256, count
/// table overflow, zero total weight, an unknown shape, an out-of-bounds table index) is a compile error here.
// Const evaluation only: an out-of-bounds index or a panic fails the build. u16/u8 -> u32 `as`: `From` is not const.
// Single-letter names (w, f, m, n, g, d, i, j, k) mirror the C++.
#[allow(clippy::indexing_slicing, clippy::panic, clippy::cast_lossless, clippy::many_single_char_names)]
const fn xuastc_ldr_init_prior_counts() -> XuastcLdrPriorCounts {
    const MAX_PRIMED_SYMS: usize = 256;
    let mut out = XuastcLdrPriorCounts {
        counts: [0; XUASTC_LDR_PRIOR_NUM_COUNTS],
        ofs: [0; XUASTC_LDR_PRIOR_NUM_DATA_MODELS + 1],
    };
    let mut w = [0_u32; MAX_PRIMED_SYMS];
    let mut num_counts: usize = 0;
    let mut model_index: usize = 0;
    let mut f = 0;
    while f < G_PRIOR_FAMILIES.len() {
        let fam = G_PRIOR_FAMILIES[f];
        assert!(fam.num_models as u16 == G_PRIOR_HASH_FAMILIES[f][0], "family size mismatch");
        let mut m = 0;
        while m < fam.num_models as usize {
            let n = xuastc_ldr_prior_num_syms(f, m) as usize;
            assert!(n >= 2 && n <= MAX_PRIMED_SYMS && num_counts + n <= XUASTC_LDR_PRIOR_NUM_COUNTS);
            assert!(model_index < XUASTC_LDR_PRIOR_NUM_DATA_MODELS);
            match fam.shape {
                PRIOR_SHAPE_DPCM => {
                    #[allow(clippy::cast_possible_truncation)] // n <= 256
                    let rho = fam.p0 as u32 + fam.p1 as u32 * floor_log2i(n as u32);
                    assert!(rho < 4096);
                    let mut g: u32 = 4096;
                    let mut d = 0;
                    while d <= (n >> 1) {
                        w[d] = g + fam.p2 as u32;
                        if d != 0 {
                            w[n - d] = g + fam.p2 as u32;
                        }
                        g = (g * rho) >> 12;
                        d += 1;
                    }
                }
                PRIOR_SHAPE_TABLE => {
                    let base = fam.tab_ofs as usize + m * fam.tab_stride as usize;
                    let mut i = 0;
                    while i < n {
                        w[i] = if i < fam.tab_len as usize { G_PRIOR_WEIGHTS[base + i] as u32 } else { 1 };
                        i += 1;
                    }
                    let ctx_sym = if fam.ctx_ofs == 0xFF { 0xFF } else { G_PRIOR_CTX_SYMS[fam.ctx_ofs as usize + m] };
                    if (ctx_sym as usize) < n {
                        w[ctx_sym as usize] += fam.p0 as u32;
                    }
                }
                PRIOR_SHAPE_RUN => {
                    let mut g: u32 = 4096;
                    let mut total: u32 = 0;
                    let mut i = 0;
                    while i < n - 1 {
                        w[i] = g;
                        total += g;
                        g = (g * fam.p0 as u32) >> 12;
                        i += 1;
                    }
                    w[n - 1] = (total * 2) / 5;
                }
                PRIOR_SHAPE_MAG => {
                    let mut i = 0;
                    while i < n {
                        #[allow(clippy::cast_possible_truncation)] // <= 256
                        let mag = (i + 1) as u32;
                        w[i] = (1_u32 << 24) / (mag * mag * (mag + 3) / 4 + 1);
                        i += 1;
                    }
                }
                PRIOR_SHAPE_BELL => {
                    let mut j = 0;
                    while j < n {
                        let dist2 = (2 * j).abs_diff(n - 1); // 2 * |j - center|
                        let k = (dist2 * 25 + n) / (2 * n);
                        let last = fam.tab_len as usize - 1;
                        w[j] = G_PRIOR_WEIGHTS[fam.tab_ofs as usize + if k < last { k } else { last }] as u32;
                        j += 1;
                    }
                }
                _ => panic!("unknown prior shape"),
            }

            let strength: u64 = 1 << fam.strength_log2;
            let mut total_weight: u64 = 0;
            let mut i = 0;
            while i < n {
                total_weight += w[i] as u64;
                i += 1;
            }
            assert!(total_weight != 0);

            #[allow(clippy::cast_possible_truncation)] // <= 2933
            let ofs = num_counts as u16;
            out.ofs[model_index] = ofs;
            let mut i = 0;
            while i < n {
                // <= strength <= 1024 (w[i] <= W): fits u16.
                #[allow(clippy::cast_possible_truncation)]
                let count = ((w[i] as u64 * strength + (total_weight >> 1)) / total_weight) as u16;
                out.counts[num_counts] = if count != 0 { count } else { 1 };
                num_counts += 1;
                i += 1;
            }
            m += 1;
            model_index += 1;
        }
        f += 1;
    }
    assert!(model_index == XUASTC_LDR_PRIOR_NUM_DATA_MODELS && num_counts == XUASTC_LDR_PRIOR_NUM_COUNTS);
    #[allow(clippy::cast_possible_truncation)] // 2933
    let ofs = num_counts as u16;
    out.ofs[model_index] = ofs;
    out
}

/// The primed counts of every data model (built at compile time).
///
/// C++: `g_prior_counts` + `g_prior_count_ofs`, built by `xuastc_ldr_init_prior_counts` (`basisu_transcoder.cpp`).
pub static G_PRIOR_COUNTS: XuastcLdrPriorCounts = xuastc_ldr_init_prior_counts();

/// The models [`xuastc_ldr_prime_models`] primes: each slice is the model array the coder uses (its length must be
/// the family's model count). Data models with 0 symbols (never `init`'ed: a hybrid stripe's weight DPCM and DCT mean
/// models) are skipped.
///
/// C++: `arith::xuastc_ldr_prior_models` (`basisu_transcoder_internal.h`; pointers to arrays become slices).
#[derive(Debug)]
pub struct XuastcLdrPriorModels<'a> {
    /// `[1]` block mode (`xuastc_mode`).
    pub mode: &'a mut [ArithDataModel],
    /// `[4]` solid colour DPCM (R, G, B, A).
    pub solid_dpcm: &'a mut [ArithDataModel],
    /// `[17]` endpoint DPCM residuals (endpoint ISE ranges 4..=20).
    pub endpoint_dpcm: &'a mut [ArithDataModel],
    /// `[12]` weight DPCM residuals (the "raw weight" models; weight ISE ranges 0..=11).
    pub weight_dpcm: &'a mut [ArithDataModel],
    /// `[8]` base CEM index.
    pub cem: &'a mut [ArithDataModel],
    /// `[3]` subset count.
    pub subset: &'a mut [ArithDataModel],
    /// `[5]` dual plane channel.
    pub ccs: &'a mut [ArithDataModel],
    /// `[2]` grid size.
    pub grid_size: &'a mut [ArithDataModel],
    /// `[3]` grid anisotropy.
    pub grid_aniso: &'a mut [ArithDataModel],
    /// `[1]` DCT run length (64 = EOB).
    pub dct_run_len: &'a mut [ArithDataModel],
    /// `[1]` DCT AC magnitude - 1.
    pub dct_coeff_mag: &'a mut [ArithDataModel],
    /// `[2]` DCT DC (`DCT_MEAN_LEVELS0/1` levels).
    pub dct_mean: &'a mut [ArithDataModel],
    /// `[1]` endpoint reuse delta.
    pub endpoint_reuse_delta: &'a mut [ArithDataModel],
    /// `[4]` config reuse.
    pub config_reuse: &'a mut [ArithDataModel],
    /// `[1]` `is_base_ofs`.
    pub is_base_ofs: &'a mut [ArithBitModel],
    /// `[1]` `use_dpcm_endpoints`.
    pub use_dpcm_endpoints: &'a mut [ArithBitModel],
    /// `[4]` `use_dct`.
    pub use_dct: &'a mut [ArithBitModel],
    /// `[4]` `endpoints_use_bc`.
    pub endpoints_use_bc: &'a mut [ArithBitModel],
    /// `[4]` `use_part_hash`.
    pub use_part_hash: &'a mut [ArithBitModel],
}

/// `c1 = clamp((p1% * 16 + 50) / 100, 1, 15)`, `c0 = 16 - c1` for bit model `k` (family order).
///
/// C++: the bit model loop of `xuastc_ldr_prime_models_internal` (`basisu_transcoder.cpp`).
#[must_use]
pub fn xuastc_ldr_prior_bit_counts(k: usize) -> Option<(u32, u32)> {
    let p = u32::from(*BIT_P1_PERCENT.get(k)?);
    let c1 = ((p * BIT_STRENGTH + 50) / 100).clamp(1, BIT_STRENGTH - 1);
    Some((BIT_STRENGTH - c1, c1))
}

/// Primes the models from [`G_PRIOR_COUNTS`]. Unlike the C++, every check runs before any model changes, so on error
/// nothing is primed (the C++ may return false after priming some models; either way the models must not be used).
///
/// C++: `arith::xuastc_ldr_prime_models_internal` (`basisu_transcoder.cpp`).
fn xuastc_ldr_prime_models_internal(models: &mut XuastcLdrPriorModels<'_>) -> Result<(), ArithError> {
    let data: [&mut [ArithDataModel]; 14] = [
        &mut *models.mode,
        &mut *models.solid_dpcm,
        &mut *models.endpoint_dpcm,
        &mut *models.weight_dpcm,
        &mut *models.cem,
        &mut *models.subset,
        &mut *models.ccs,
        &mut *models.grid_size,
        &mut *models.grid_aniso,
        &mut *models.dct_run_len,
        &mut *models.dct_coeff_mag,
        &mut *models.dct_mean,
        &mut *models.endpoint_reuse_delta,
        &mut *models.config_reuse,
    ];
    let bits: [&mut [ArithBitModel]; 5] = [
        &mut *models.is_base_ofs,
        &mut *models.use_dpcm_endpoints,
        &mut *models.use_dct,
        &mut *models.endpoints_use_bc,
        &mut *models.use_part_hash,
    ];

    // Checks first: family sizes, then each initialized model's alphabet against the table.
    let mut k = 0;
    for (fam, slice) in G_PRIOR_FAMILIES.iter().zip(data.iter()) {
        if slice.len() != usize::from(fam.num_models) {
            return Err(ArithError::PrimeFamilySize);
        }
        for model in slice.iter() {
            let n = model.get_num_data_syms() as usize;
            let want = G_PRIOR_COUNTS.model_counts(k).map_or(0, <[u16]>::len);
            if n != 0 && n != want {
                return Err(ArithError::PrimeAlphabetMismatch);
            }
            k += 1;
        }
    }
    for (&size, slice) in BIT_FAMILY_SIZES.iter().zip(bits.iter()) {
        if slice.len() != size {
            return Err(ArithError::PrimeFamilySize);
        }
    }

    let mut k = 0;
    for slice in data {
        for model in slice.iter_mut() {
            if model.get_num_data_syms() != 0 {
                let counts = G_PRIOR_COUNTS.model_counts(k).ok_or(ArithError::PrimeAlphabetMismatch)?;
                model.prime(counts)?;
            }
            k += 1;
        }
    }
    let mut k = 0;
    for slice in bits {
        for model in slice.iter_mut() {
            let (c0, c1) = xuastc_ldr_prior_bit_counts(k).ok_or(ArithError::PrimeFamilySize)?;
            model.prime(c0, c1)?;
            k += 1;
        }
    }
    Ok(())
}

/// One complete primed model set (every data model of every family, initialized exactly like the full arith decoder
/// does, then the 14 bit models), as owned arrays. Used by the self-check and by tests / cross-checks.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct XuastcLdrPrimedModelSet {
    /// The 64 data models in family order.
    pub data: Vec<ArithDataModel>,
    /// The 14 bit models in family order.
    pub bits: [ArithBitModel; XUASTC_LDR_PRIOR_NUM_BIT_MODELS],
}

impl XuastcLdrPrimedModelSet {
    /// Initializes every model like the decoder (`G_PRIOR_HASH_FAMILIES`: alphabet and `faster_update`) and, if
    /// `primed`, primes them with [`xuastc_ldr_prime_models`]. `hybrid`: leave the weight DPCM and DCT mean families
    /// uninitialized (0 symbols), as a hybrid stripe does.
    ///
    /// C++: the model set built by `xuastc_ldr_hash_primed_models` (`basisu_transcoder.cpp`).
    ///
    /// # Errors
    /// Priming errors (see [`xuastc_ldr_prime_models`]); none occur with the built-in tables.
    pub fn new(primed: bool, hybrid: bool) -> Result<Self, ArithError> {
        let mut data = Vec::with_capacity(XUASTC_LDR_PRIOR_NUM_DATA_MODELS);
        for (f, fam) in G_PRIOR_HASH_FAMILIES.iter().enumerate() {
            for m in 0..usize::from(fam[0]) {
                let mut model = ArithDataModel::default();
                if !(hybrid && (f == 3 || f == 11)) {
                    model.init(xuastc_ldr_prior_num_syms(f, m), fam[2] != 0)?;
                }
                data.push(model);
            }
        }
        let mut set = Self { data, bits: [ArithBitModel::default(); XUASTC_LDR_PRIOR_NUM_BIT_MODELS] };
        if primed {
            set.with_prior_models(xuastc_ldr_prime_models_unchecked)??;
        }
        Ok(set)
    }

    /// Runs `f` on the set viewed as [`XuastcLdrPriorModels`].
    fn with_prior_models<R>(&mut self, f: impl FnOnce(&mut XuastcLdrPriorModels<'_>) -> R) -> Result<R, ArithError> {
        let (mode, rest) = self.data.split_at_mut_checked(1).ok_or(ArithError::PrimeFamilySize)?;
        let (solid_dpcm, rest) = rest.split_at_mut_checked(4).ok_or(ArithError::PrimeFamilySize)?;
        let (endpoint_dpcm, rest) = rest.split_at_mut_checked(17).ok_or(ArithError::PrimeFamilySize)?;
        let (weight_dpcm, rest) = rest.split_at_mut_checked(12).ok_or(ArithError::PrimeFamilySize)?;
        let (cem, rest) = rest.split_at_mut_checked(8).ok_or(ArithError::PrimeFamilySize)?;
        let (subset, rest) = rest.split_at_mut_checked(3).ok_or(ArithError::PrimeFamilySize)?;
        let (ccs, rest) = rest.split_at_mut_checked(5).ok_or(ArithError::PrimeFamilySize)?;
        let (grid_size, rest) = rest.split_at_mut_checked(2).ok_or(ArithError::PrimeFamilySize)?;
        let (grid_aniso, rest) = rest.split_at_mut_checked(3).ok_or(ArithError::PrimeFamilySize)?;
        let (dct_run_len, rest) = rest.split_at_mut_checked(1).ok_or(ArithError::PrimeFamilySize)?;
        let (dct_coeff_mag, rest) = rest.split_at_mut_checked(1).ok_or(ArithError::PrimeFamilySize)?;
        let (dct_mean, rest) = rest.split_at_mut_checked(2).ok_or(ArithError::PrimeFamilySize)?;
        let (endpoint_reuse_delta, config_reuse) = rest.split_at_mut_checked(1).ok_or(ArithError::PrimeFamilySize)?;
        let (is_base_ofs, rest) = self.bits.split_at_mut(1);
        let (use_dpcm_endpoints, rest) = rest.split_at_mut(1);
        let (use_dct, rest) = rest.split_at_mut(4);
        let (endpoints_use_bc, use_part_hash) = rest.split_at_mut(4);
        let mut m = XuastcLdrPriorModels {
            mode,
            solid_dpcm,
            endpoint_dpcm,
            weight_dpcm,
            cem,
            subset,
            ccs,
            grid_size,
            grid_aniso,
            dct_run_len,
            dct_coeff_mag,
            dct_mean,
            endpoint_reuse_delta,
            config_reuse,
            is_base_ofs,
            use_dpcm_endpoints,
            use_dct,
            endpoints_use_bc,
            use_part_hash,
        };
        Ok(f(&mut m))
    }

    /// FNV-1a 64 of the complete state: every data model in family order, then every bit model.
    ///
    /// C++: the hash loop of `xuastc_ldr_hash_primed_models` (`basisu_transcoder.cpp`).
    #[must_use]
    pub fn hash_state(&self) -> u64 {
        let mut h = FNV1A_64_OFFSET_BASIS;
        for m in &self.data {
            h = m.hash_state(h);
        }
        for b in &self.bits {
            h = b.hash_state(h);
        }
        h
    }
}

/// Primes a complete model set and hashes its state (FNV-1a 64); 0 if priming failed (fails the golden compare).
///
/// C++: `arith::xuastc_ldr_hash_primed_models` (`basisu_transcoder.cpp`).
#[must_use]
pub fn xuastc_ldr_hash_primed_models() -> u64 {
    XuastcLdrPrimedModelSet::new(true, false).map_or(0, |s| s.hash_state())
}

/// True if the primed state hashes to [`XUASTC_LDR_PRIMED_MODELS_GOLDEN_HASH`]; computed once per process.
///
/// C++: `arith::xuastc_ldr_prime_models_self_check` (`basisu_transcoder.cpp`; the C++ also prints the computed
/// hash to stderr on a mismatch: the library never prints, so callers see [`ArithError::PrimeSelfCheckFailed`]).
#[must_use]
pub fn xuastc_ldr_prime_models_self_check() -> bool {
    static STATE: OnceLock<bool> = OnceLock::new();
    *STATE.get_or_init(|| xuastc_ldr_hash_primed_models() == XUASTC_LDR_PRIMED_MODELS_GOLDEN_HASH)
}

/// Primes without the self-check (the self-check itself uses this).
fn xuastc_ldr_prime_models_unchecked(models: &mut XuastcLdrPriorModels<'_>) -> Result<(), ArithError> {
    xuastc_ldr_prime_models_internal(models)
}

/// Primes a stripe's models with prior set 0 (only the initial counts change; the update schedules stay). Models with
/// 0 symbols are skipped. Fails closed if the self-check fails.
///
/// C++: `arith::xuastc_ldr_prime_models` (`basisu_transcoder.cpp`; its init-order guard does not apply: the
/// counts are compile-time constants).
///
/// # Errors
/// [`ArithError::PrimeSelfCheckFailed`]; [`ArithError::PrimeFamilySize`] if a slice length differs from its family's
/// model count; [`ArithError::PrimeAlphabetMismatch`] if an initialized model's alphabet differs from the table's.
/// Nothing is primed on error.
pub fn xuastc_ldr_prime_models(models: &mut XuastcLdrPriorModels<'_>) -> Result<(), ArithError> {
    if !xuastc_ldr_prime_models_self_check() {
        return Err(ArithError::PrimeSelfCheckFailed);
    }
    xuastc_ldr_prime_models_internal(models)
}

/// The single (non-array) models of a primed stripe.
///
/// C++: `astc_ldr_t::xuastc_ldr_primed_single_models` (`basisu_transcoder.cpp`).
#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct XuastcLdrPrimedSingleModels {
    /// `mode_model` (6 symbols).
    pub mode: ArithDataModel,
    /// `dct_run_len_model` (65 symbols).
    pub dct_run_len: ArithDataModel,
    /// `dct_coeff_mag` (255 symbols).
    pub dct_coeff_mag: ArithDataModel,
    /// `endpoint_reuse_delta_model` (32 symbols).
    pub endpoint_reuse_delta: ArithDataModel,
    /// `is_base_ofs_model`.
    pub is_base_ofs: ArithBitModel,
    /// `use_dpcm_endpoints_model`.
    pub use_dpcm_endpoints: ArithBitModel,
}

/// The array models of a stripe that [`xuastc_ldr_prime_stripe_models`] primes in place.
///
/// C++: the pointer arguments of `xuastc_ldr_prime_stripe_models` (`basisu_transcoder.cpp`).
#[derive(Debug)]
pub struct XuastcLdrStripeArrayModels<'a> {
    /// `solid_color_dpcm_model[4]`.
    pub solid_dpcm: &'a mut [ArithDataModel],
    /// `dpcm_endpoint_models[17]`.
    pub endpoint_dpcm: &'a mut [ArithDataModel],
    /// `raw_weight_models[12]` (uninitialized in hybrid stripes: skipped).
    pub weight_dpcm: &'a mut [ArithDataModel],
    /// `cem_index_model[8]`.
    pub cem: &'a mut [ArithDataModel],
    /// `subset_index_model[3]`.
    pub subset: &'a mut [ArithDataModel],
    /// `ccs_index_model[5]`.
    pub ccs: &'a mut [ArithDataModel],
    /// `grid_size_model[2]`.
    pub grid_size: &'a mut [ArithDataModel],
    /// `grid_aniso_model[3]`.
    pub grid_aniso: &'a mut [ArithDataModel],
    /// `weight_mean_models[2]` (uninitialized in hybrid stripes: skipped).
    pub dct_mean: &'a mut [ArithDataModel],
    /// `config_reuse_model[4]`.
    pub config_reuse: &'a mut [ArithDataModel],
    /// `use_dct_model[4]`.
    pub use_dct: &'a mut [ArithBitModel],
    /// `endpoints_use_bc_models[4]`.
    pub use_bc: &'a mut [ArithBitModel],
    /// `use_part_hash_model[4]`.
    pub use_part_hash: &'a mut [ArithBitModel],
}

/// Primes a stripe's models for the row-range decoder: the arrays in place, the single models freshly initialized
/// (mode 6, DCT run length 65, DCT magnitude 255, reuse delta 32 symbols; reset bit models) and returned.
///
/// C++: `astc_ldr_t::xuastc_ldr_prime_stripe_models` (`basisu_transcoder.cpp`).
///
/// # Errors
/// As [`xuastc_ldr_prime_models`].
pub fn xuastc_ldr_prime_stripe_models(
    a: &mut XuastcLdrStripeArrayModels<'_>,
) -> Result<XuastcLdrPrimedSingleModels, ArithError> {
    let mut s = XuastcLdrPrimedSingleModels {
        mode: ArithDataModel::new(u32::from(XUASTC_MODE_TOTAL), false)?,
        dct_run_len: ArithDataModel::new(DCT_RUN_LEN_SYMS, false)?,
        dct_coeff_mag: ArithDataModel::new(DCT_COEFF_MAG_SYMS, false)?,
        endpoint_reuse_delta: ArithDataModel::new(u32::from(NUM_REUSE_XY_DELTAS), false)?,
        is_base_ofs: ArithBitModel::default(),
        use_dpcm_endpoints: ArithBitModel::default(),
    };
    let mut m = XuastcLdrPriorModels {
        mode: core::slice::from_mut(&mut s.mode),
        solid_dpcm: &mut *a.solid_dpcm,
        endpoint_dpcm: &mut *a.endpoint_dpcm,
        weight_dpcm: &mut *a.weight_dpcm,
        cem: &mut *a.cem,
        subset: &mut *a.subset,
        ccs: &mut *a.ccs,
        grid_size: &mut *a.grid_size,
        grid_aniso: &mut *a.grid_aniso,
        dct_run_len: core::slice::from_mut(&mut s.dct_run_len),
        dct_coeff_mag: core::slice::from_mut(&mut s.dct_coeff_mag),
        dct_mean: &mut *a.dct_mean,
        endpoint_reuse_delta: core::slice::from_mut(&mut s.endpoint_reuse_delta),
        config_reuse: &mut *a.config_reuse,
        is_base_ofs: core::slice::from_mut(&mut s.is_base_ofs),
        use_dpcm_endpoints: core::slice::from_mut(&mut s.use_dpcm_endpoints),
        use_dct: &mut *a.use_dct,
        endpoints_use_bc: &mut *a.use_bc,
        use_part_hash: &mut *a.use_part_hash,
    };
    xuastc_ldr_prime_models(&mut m)?;
    Ok(s)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::xuastc::arith::DM_MAX_COUNT;

    #[test]
    fn golden_hash() {
        let h = xuastc_ldr_hash_primed_models();
        assert_eq!(h, XUASTC_LDR_PRIMED_MODELS_GOLDEN_HASH, "computed 0x{h:016X}");
        assert!(xuastc_ldr_prime_models_self_check());
    }

    #[test]
    fn count_table_shape() {
        let c = &G_PRIOR_COUNTS;
        assert_eq!(usize::from(c.ofs[XUASTC_LDR_PRIOR_NUM_DATA_MODELS]), XUASTC_LDR_PRIOR_NUM_COUNTS);
        assert!(c.counts.iter().all(|&v| (1..=1024).contains(&v)));
        let mut k = 0;
        for (f, fam) in G_PRIOR_HASH_FAMILIES.iter().enumerate() {
            for m in 0..usize::from(fam[0]) {
                assert_eq!(c.model_counts(k).unwrap().len(), xuastc_ldr_prior_num_syms(f, m) as usize);
                // Each model's total stays well below DM_MAX_COUNT: priming never halves (wiki claim).
                let total: u32 = c.model_counts(k).unwrap().iter().map(|&v| u32::from(v)).sum();
                assert!(total < DM_MAX_COUNT, "model {k}: total {total}");
                k += 1;
            }
        }
        assert_eq!(k, XUASTC_LDR_PRIOR_NUM_DATA_MODELS);
        assert!(c.model_counts(64).is_none());
        // ISE levels copy = astc_helpers::g_bise_levels; endpoint ranges 4..=20 start at 6 levels.
        assert_eq!(xuastc_ldr_prior_num_syms(2, 0), 6);
        assert_eq!(xuastc_ldr_prior_num_syms(2, 16), 256);
        assert_eq!(xuastc_ldr_prior_num_syms(3, 11), 32);
        assert_eq!(xuastc_ldr_prior_num_syms(11, 1), 33);
        assert_eq!(xuastc_ldr_prior_num_syms(14, 0), 0);
        assert_eq!(BIT_P1_PERCENT.len(), BIT_FAMILY_SIZES.iter().sum::<usize>());
        assert_eq!(xuastc_ldr_prior_bit_counts(0), Some((15, 1))); // 3%: (48 + 50) / 100 = 0 -> 1
        assert_eq!(xuastc_ldr_prior_bit_counts(1), Some((1, 15))); // 98%: 16 -> 15
        assert_eq!(xuastc_ldr_prior_bit_counts(14), None);
    }

    #[test]
    fn mode_counts_by_hand() {
        // Table shape, weights 64, 927, 2, 2, 2, 3 (W = 1000), strength 32: (w * 32 + 500) / 1000, min 1.
        assert_eq!(G_PRIOR_COUNTS.model_counts(0).unwrap(), &[2, 30, 1, 1, 1, 1]);
    }

    #[test]
    fn hybrid_skips_weight_models_and_schedules_stay() {
        let flat = XuastcLdrPrimedModelSet::new(false, false).unwrap();
        let full = XuastcLdrPrimedModelSet::new(true, false).unwrap();
        let hybrid = XuastcLdrPrimedModelSet::new(true, true).unwrap();
        for (k, ((a, b), c)) in flat.data.iter().zip(&full.data).zip(&hybrid.data).enumerate() {
            assert_eq!(a.update_interval(), b.update_interval(), "model {k}");
            assert_eq!(a.num_syms_until_next_update(), b.num_syms_until_next_update(), "model {k}");
            let weight_side = (22..34).contains(&k) || (57..59).contains(&k);
            if weight_side {
                assert_eq!(c.get_num_data_syms(), 0);
            } else {
                assert_eq!(b, c, "model {k}");
            }
        }
        assert_eq!(full.bits, hybrid.bits);
        assert!(flat.bits.iter().all(|b| *b == ArithBitModel::default()));
    }

    #[test]
    fn prime_rejects_bad_inputs_without_changes() {
        let mut set = XuastcLdrPrimedModelSet::new(false, false).unwrap();
        set.data[5].init(7, false).unwrap(); // endpoint DPCM model 0 (6 levels): wrong alphabet
        let before = set.clone();
        let r = set.with_prior_models(xuastc_ldr_prime_models).unwrap();
        assert_eq!(r, Err(ArithError::PrimeAlphabetMismatch));
        assert_eq!(set, before);
        let mut set = XuastcLdrPrimedModelSet::new(false, false).unwrap();
        let before = set.clone();
        let r = set
            .with_prior_models(|m| {
                let cem = core::mem::take(&mut m.cem);
                m.cem = &mut cem[..7];
                xuastc_ldr_prime_models(m)
            })
            .unwrap();
        assert_eq!(r, Err(ArithError::PrimeFamilySize));
        assert_eq!(set, before);
    }

    #[test]
    fn stripe_priming_matches_full_set() {
        let full = XuastcLdrPrimedModelSet::new(true, false).unwrap();
        let mut flat = XuastcLdrPrimedModelSet::new(false, false).unwrap();
        let (d, b) = (&mut flat.data, &mut flat.bits);
        let (_, rest) = d.split_at_mut(1);
        let (solid, rest) = rest.split_at_mut(4);
        let (ep, rest) = rest.split_at_mut(17);
        let (wt, rest) = rest.split_at_mut(12);
        let (cem, rest) = rest.split_at_mut(8);
        let (sub, rest) = rest.split_at_mut(3);
        let (ccs, rest) = rest.split_at_mut(5);
        let (gs, rest) = rest.split_at_mut(2);
        let (ga, rest) = rest.split_at_mut(3);
        let (_, rest) = rest.split_at_mut(2);
        let (mean, rest) = rest.split_at_mut(2);
        let (_, cfg) = rest.split_at_mut(1);
        let (_, bits_rest) = b.split_at_mut(2);
        let (use_dct, rest) = bits_rest.split_at_mut(4);
        let (use_bc, use_part_hash) = rest.split_at_mut(4);
        let mut a = XuastcLdrStripeArrayModels {
            solid_dpcm: solid,
            endpoint_dpcm: ep,
            weight_dpcm: wt,
            cem,
            subset: sub,
            ccs,
            grid_size: gs,
            grid_aniso: ga,
            dct_mean: mean,
            config_reuse: cfg,
            use_dct,
            use_bc,
            use_part_hash,
        };
        let s = xuastc_ldr_prime_stripe_models(&mut a).unwrap();
        assert_eq!(s.mode, full.data[0]);
        assert_eq!(s.dct_run_len, full.data[55]);
        assert_eq!(s.dct_coeff_mag, full.data[56]);
        assert_eq!(s.endpoint_reuse_delta, full.data[59]);
        assert_eq!(s.is_base_ofs, full.bits[0]);
        assert_eq!(s.use_dpcm_endpoints, full.bits[1]);
        for k in (1..55).chain(57..59).chain(60..64) {
            assert_eq!(flat.data[k], full.data[k], "model {k}");
        }
        assert_eq!(flat.bits[2..], full.bits[2..]);
    }
}
