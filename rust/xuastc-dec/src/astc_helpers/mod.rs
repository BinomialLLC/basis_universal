// mod.rs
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

//! Port of the C++ `astc_helpers` module (`transcoder/basisu_astc_helpers.h`: namespace `astc_helpers` and
//! `basisu_astc::astc`).
//!
//! The port covers the whole module: every function, table, struct, enum and constant, LDR and HDR,
//! unpack, pack (incl. the suboptimal-CEM encoding), every decode mode.
//!
//! Naming rules, applied mechanically:
//! * R1 free functions keep their C++ `snake_case` names (`unpack_block`, `pack_astc_block`, `decode_block`, ...);
//! * R2 types: `log_astc_block` -> `LogAstcBlock`; R3 `cDecodeModeSRGB8` -> `DECODE_MODE_SRGB8` (`pub const` of a
//!   `pub type DecodeMode = u32` alias); R4 `g_foo` -> `G_FOO`; R5 fields lose `m_` (lower-cased, `p` prefix dropped);
//! * R6 `bool f(.., T& out)`: failure -> `Result<T, AstcError>`, ordinary "no" -> `Option<T>`, predicates stay `bool`;
//! * R7 every item's doc comment names its original, written with backticks for clippy's `doc_markdown`:
//!   ``C++: `astc_helpers::<name>` (`basisu_astc_helpers.h`)``;
//! * R8 `Option` for value functions that are UB on bad input in C++; R9 `_mut` / descriptive overload suffixes;
//!   R10 function-local statics -> private `<FN>_<TABLE>` consts; R11 default arguments passed explicitly.
//!
//! Submodules: `tables`, `bise`, `uint128`, `blocks`, `block_mode`, `partition`, `unpack`, `pack`, `endpoints`,
//! `weights`, `decode`. No global mutable state: everything is `Send + Sync`.
//!
//! Coverage: the header's scalar constants and all six enums (this file), the inline header
//! helpers `bounds_check`, `get_bits`, `get_ise_levels`, `get_ise_sequence_bits`, `get_num_cem_values` (this file), every
//! table and the dequant/quant/rank tables ([`tables`]), BISE encode (two separate implementations) and decode
//! ([`bise`]), the whole `uint128` class with `divide` ([`uint128`]); the block structs ([`blocks`]), block modes
//! and block-size helpers ([`block_mode`]), partitions and the partition table ([`partition`]), the void-extent
//! decoder / packers; `unpack_block` ([`unpack`]), `pack_astc_block` and the separately implemented streamlined
//! packer `pack_astc_block_xuastc_ldr` ([`pack`]); colour endpoint decoding for all 16 CEMs and the CEM helpers
//! ([`endpoints`]), weight infill ([`weights`]), and `decode_block` in all four decode modes with the half / RGB9E5
//! conversions ([`decode`]).
//!
//! Not ported (not needed by the image decoder): the XUASTC helpers
//! `decode_block_xuastc_ldr`, `XuastcLdrBlockDecoder` and `is_block_xuastc_ldr`, the name / statistics helpers (e.g.
//! `get_cem_name`), and the `basisu_astc` emulation (the planned `basisu-astc-emu` feature). The RGBA8 path uses
//! `decode_block` (`crate::decoder` module docs). Other language ports need none of these either.

use core::fmt;

pub mod bise;
pub mod block_mode;
pub mod blocks;
pub mod decode;
pub mod endpoints;
pub mod pack;
pub mod partition;
pub mod tables;
pub mod uint128;
pub mod unpack;
pub mod weights;

pub use bise::{decode_bise, decode_bise_u128, encode_bise, encode_bise_fast, rev_dword, rev_qword};
pub use block_mode::{
    AstcDecRow, S_DEC_ROWS, decode_config, find_astc_block_size_index, get_astc_block_size_by_index,
    get_bitrate_from_block_size, get_block_size_index, get_config_bits, is_valid_block_size,
};
pub use blocks::{AstcBlock, HalfFloat, LogAstcBlock, PackStats, set_ldr_solid_block};
pub use decode::{
    EPSILON_RGB9E5, MAX_RGB9E5_EXP, MAX_RGB9E5_MANTISSA, PixelsMut, RGB9E5_EXP_BIAS, RGB9E5_EXPONENT_BITS,
    RGB9E5_MANTISSA_BITS, RGB9E5_MANTISSA_VALUES, RGB9E5_MAX_VALID_BIASED_EXP, channel_interpolate, clz17,
    decode_block, float_to_half, floor_log2, half_to_float, maximumf, maximumi, pack_rgb9e5, pack_rgb9e5_hdr_astc,
    pack_rgb9e5_ldr_astc, qlog16_to_half, unpack_rgb9e5, weight_interpolate, write_error_block,
};
pub use endpoints::{
    apply_delta_to_bise_endpoint_val, bit_transfer_signed, bit_transfer_signed_dec, bit_transfer_signed_enc,
    block_has_any_hdr_cems, block_has_any_ldr_cems, blue_contract, blue_contract_rg, cem_is_ldr_base_plus_ofs,
    cem_is_ldr_base_scale, cem_is_ldr_direct, cem_supports_bc, cem8_or_12_used_blue_contraction,
    cem9_or_13_used_blue_contraction, clamp, clampf, decode_endpoint, does_cem_have_alpha, get_base_cem_without_alpha,
    is_cem_hdr, is_cem_ldr, sign_extend, used_blue_contraction,
};
pub use pack::{
    pack_astc_block, pack_astc_block_xuastc_ldr, pack_astc_block_xuastc_ldr_internal, pack_void_extent_hdr,
    pack_void_extent_ldr,
};
pub use partition::{
    TexelPartitionPlane, TexelPartitionTable, compute_texel_partition, get_precomputed_texel_partition, hash52,
    is_small_block, precompute_texel_partition, precompute_texel_partitions, sanity_check_texel_partition_tables,
    texel_partitions,
};
pub use tables::{
    DequantTable, DequantTables, G_ASTC_BLOCK_SIZES, G_ASTC_QUINT_ENCODE, G_ASTC_TRIT_ENCODE, G_BISE_LEVELS,
    G_DEQUANT_TABLES, G_ISE_RANGE_TABLE, S_QUINT_DECODE, S_TRIT_DECODE, create_quant_tables, dequant_bise_endpoint,
    dequant_bise_weight, find_nearest_bise_endpoint, find_nearest_bise_weight, init_tables,
};
pub use uint128::{Uint128, divide};
// The non-asserting forms of the public entry points, for the crate's data paths (and, behind `xcheck-internals`,
// [`quiet`] for the cross-check harness).
pub use unpack::{decode_void_extent, is_half_inf_or_nan, unpack_block};
pub use weights::{WeightedSample, compute_upsample_weights, upsample_weight_grid, upsample_weight_grid_xuastc_ldr};
#[allow(unused_imports, reason = "some are used by unit tests only")]
pub(crate) use {
    bise::{decode_bise_quiet, decode_bise_u128_quiet, encode_bise_fast_quiet, encode_bise_quiet},
    decode::decode_block_quiet,
    endpoints::{decode_endpoint_quiet, sign_extend_quiet},
    pack::pack_astc_block_quiet,
    tables::create_quant_tables_quiet,
    unpack::unpack_block_quiet,
    weights::{compute_upsample_weights_quiet, upsample_weight_grid_quiet, upsample_weight_grid_xuastc_ldr_quiet},
};

/// Test support for the C++ cross-check harness only (feature `xcheck-internals`, off by default; NOT
/// part of the API): the non-asserting forms of the public entry points. Each has the same results and output as its
/// public counterpart (e.g. [`decode_block`] for [`quiet::decode_block_quiet`]) but never `debug_assert!`s on its
/// arguments, so the harness can feed out-of-contract inputs in Debug builds. The library's own data paths use the
/// crate-internal originals for the same reason (file data never asserts).
#[cfg(feature = "xcheck-internals")]
#[doc(hidden)]
#[allow(missing_docs, clippy::missing_errors_doc, clippy::too_many_arguments)]
pub mod quiet {
    use super::{
        AstcBlock, AstcError, DecodeMode, LogAstcBlock, PackFlags, PackStats, PixelsMut, Uint128, WeightedSample,
    };

    pub fn encode_bise_quiet(
        dst: &mut [u8; 16],
        src_vals: &[u8],
        bit_pos: u32,
        range: i32,
        stats: Option<&mut u32>,
    ) -> Result<(), AstcError> {
        super::bise::encode_bise_quiet(dst, src_vals, bit_pos, range, stats)
    }
    pub fn encode_bise_fast_quiet(
        dst: &mut [u8; 16],
        src_vals: &[u8],
        bit_pos: u32,
        range: i32,
        stats: Option<&mut u32>,
    ) -> Result<(), AstcError> {
        super::bise::encode_bise_fast_quiet(dst, src_vals, bit_pos, range, stats)
    }
    pub fn decode_bise_u128_quiet(
        ise_range: u32,
        vals: &mut [u8],
        bits: &Uint128,
        bit_ofs: u32,
    ) -> Result<(), AstcError> {
        super::bise::decode_bise_u128_quiet(ise_range, vals, bits, bit_ofs)
    }
    pub fn decode_bise_quiet(
        ise_range: u32,
        vals: &mut [u8],
        bits128: &[u8; 16],
        bit_ofs: u32,
    ) -> Result<(), AstcError> {
        super::bise::decode_bise_quiet(ise_range, vals, bits128, bit_ofs)
    }
    pub fn decode_block_quiet(
        log_blk: &LogAstcBlock,
        pixels: PixelsMut<'_>,
        blk_width: u32,
        blk_height: u32,
        dec_mode: DecodeMode,
    ) -> Result<(), AstcError> {
        super::decode::decode_block_quiet(log_blk, pixels, blk_width, blk_height, dec_mode)
    }
    #[must_use]
    pub const fn sign_extend_quiet(src: i32, num_src_bits: i32) -> Option<i32> {
        super::endpoints::sign_extend_quiet(src, num_src_bits)
    }
    pub fn decode_endpoint_quiet(cem_index: u32, endpoints: &mut [[i32; 2]; 4], e: &[u8]) -> Result<(), AstcError> {
        super::endpoints::decode_endpoint_quiet(cem_index, endpoints, e)
    }
    pub fn pack_astc_block_quiet(
        log_block: &LogAstcBlock,
        pack_flags: PackFlags,
        stats: Option<&mut PackStats>,
    ) -> Result<AstcBlock, AstcError> {
        super::pack::pack_astc_block_quiet(log_block, pack_flags, stats)
    }
    pub fn create_quant_tables_quiet(
        val_to_ise: Option<&mut [u8]>,
        ise_to_val: Option<&mut [u8]>,
        ise_to_rank: Option<&mut [u8]>,
        rank_to_ise: Option<&mut [u8]>,
        ise_range: u32,
        weight_flag: bool,
    ) -> Result<(), AstcError> {
        super::tables::create_quant_tables_quiet(
            val_to_ise,
            ise_to_val,
            ise_to_rank,
            rank_to_ise,
            ise_range,
            weight_flag,
        )
    }
    pub fn unpack_block_quiet(
        astc_block: &[u8; 16],
        blk_width: u32,
        blk_height: u32,
        reject_void_extent_nan_infs: bool,
    ) -> Result<LogAstcBlock, AstcError> {
        super::unpack::unpack_block_quiet(astc_block, blk_width, blk_height, reject_void_extent_nan_infs)
    }
    pub fn compute_upsample_weights_quiet(
        block_width: i32,
        block_height: i32,
        weight_grid_width: i32,
        weight_grid_height: i32,
        weights: &mut [WeightedSample],
    ) -> Result<(), AstcError> {
        super::weights::compute_upsample_weights_quiet(
            block_width,
            block_height,
            weight_grid_width,
            weight_grid_height,
            weights,
        )
    }
    pub fn upsample_weight_grid_quiet(
        bx: u32,
        by: u32,
        wx: u32,
        wy: u32,
        src_weights: &[u8],
        dst_weights: &mut [u8],
    ) -> Result<(), AstcError> {
        super::weights::upsample_weight_grid_quiet(bx, by, wx, wy, src_weights, dst_weights)
    }
    pub fn upsample_weight_grid_xuastc_ldr_quiet(
        bx: u32,
        by: u32,
        wx: u32,
        wy: u32,
        src_weights0: &[u8],
        dst_weights0: &mut [u8],
        src_weights1: Option<&[u8]>,
        dst_weights1: Option<&mut [u8]>,
    ) -> Result<(), AstcError> {
        super::weights::upsample_weight_grid_xuastc_ldr_quiet(
            bx,
            by,
            wx,
            wy,
            src_weights0,
            dst_weights0,
            src_weights1,
            dst_weights1,
        )
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Scalar constants (SPEC A.1.1, A.15.1). Types follow the C++ (`const uint32_t` -> `u32`, `const int` -> `i32`).

/// The minimum dimension of a block's weight grid.
///
/// C++: `astc_helpers::MIN_GRID_DIM` (`basisu_astc_helpers.h`)
pub const MIN_GRID_DIM: u32 = 2;
/// The smallest valid block dimension in texels.
///
/// C++: `astc_helpers::MIN_BLOCK_DIM` (`basisu_astc_helpers.h`)
pub const MIN_BLOCK_DIM: u32 = 4;
/// The largest valid block dimension in texels.
///
/// C++: `astc_helpers::MAX_BLOCK_DIM` (`basisu_astc_helpers.h`)
pub const MAX_BLOCK_DIM: u32 = 12;
/// The largest number of texels in a block (`MAX_BLOCK_DIM * MAX_BLOCK_DIM`).
///
/// C++: `astc_helpers::MAX_BLOCK_PIXELS` (`basisu_astc_helpers.h`)
pub const MAX_BLOCK_PIXELS: u32 = MAX_BLOCK_DIM * MAX_BLOCK_DIM;
/// A block has at most 64 weight-grid values (both planes together).
///
/// C++: `astc_helpers::MAX_GRID_WEIGHTS` (`basisu_astc_helpers.h`)
pub const MAX_GRID_WEIGHTS: u32 = 64;
/// The most ISE values any CEM needs (8; the minimum is 2).
///
/// C++: `astc_helpers::MAX_CEM_ENDPOINT_VALS` (`basisu_astc_helpers.h`)
pub const MAX_CEM_ENDPOINT_VALS: u32 = 8;
/// ISE values of CEM 0 (the C++ TODO at `basisu_astc_helpers.h` says these should be named `_ENDPOINT_VALS`; names kept verbatim).
///
/// C++: `astc_helpers::NUM_MODE0_ENDPOINTS` (`basisu_astc_helpers.h`)
pub const NUM_MODE0_ENDPOINTS: u32 = 2;
/// ISE values of CEM 4.
///
/// C++: `astc_helpers::NUM_MODE4_ENDPOINTS` (`basisu_astc_helpers.h`)
pub const NUM_MODE4_ENDPOINTS: u32 = 4;
/// ISE values of CEM 6 (LDR RGB).
///
/// C++: `astc_helpers::NUM_MODE6_ENDPOINTS` (`basisu_astc_helpers.h`)
pub const NUM_MODE6_ENDPOINTS: u32 = 4;
/// ISE values of CEM 8 (LDR RGB).
///
/// C++: `astc_helpers::NUM_MODE8_ENDPOINTS` (`basisu_astc_helpers.h`)
pub const NUM_MODE8_ENDPOINTS: u32 = 6;
/// ISE values of CEM 9 (LDR RGB).
///
/// C++: `astc_helpers::NUM_MODE9_ENDPOINTS` (`basisu_astc_helpers.h`)
pub const NUM_MODE9_ENDPOINTS: u32 = 6;
/// ISE values of CEM 10 (LDR RGBA).
///
/// C++: `astc_helpers::NUM_MODE10_ENDPOINTS` (`basisu_astc_helpers.h`)
pub const NUM_MODE10_ENDPOINTS: u32 = 6;
/// ISE values of CEM 12 (LDR RGBA).
///
/// C++: `astc_helpers::NUM_MODE12_ENDPOINTS` (`basisu_astc_helpers.h`)
pub const NUM_MODE12_ENDPOINTS: u32 = 8;
/// ISE values of CEM 13 (LDR RGBA).
///
/// C++: `astc_helpers::NUM_MODE13_ENDPOINTS` (`basisu_astc_helpers.h`)
pub const NUM_MODE13_ENDPOINTS: u32 = 8;
/// ISE values of CEM 11 (HDR).
///
/// C++: `astc_helpers::NUM_MODE11_ENDPOINTS` (`basisu_astc_helpers.h`)
pub const NUM_MODE11_ENDPOINTS: u32 = 6;
/// ISE values of CEM 7 (HDR).
///
/// C++: `astc_helpers::NUM_MODE7_ENDPOINTS` (`basisu_astc_helpers.h`)
pub const NUM_MODE7_ENDPOINTS: u32 = 4;
/// The most levels of any weight ISE range (the max number of colours per endpoint pair).
///
/// C++: `astc_helpers::MAX_WEIGHTS` (`basisu_astc_helpers.h`)
pub const MAX_WEIGHTS: u32 = 32;
/// Dequantized grid weights (weight interpolants) range over `0..=64`.
///
/// C++: `astc_helpers::MAX_WEIGHT_INTERPOLANT_VALUE` (`basisu_astc_helpers.h`)
pub const MAX_WEIGHT_INTERPOLANT_VALUE: u32 = 64;
/// The 14 2D block sizes ASTC supports.
///
/// C++: `astc_helpers::NUM_ASTC_BLOCK_SIZES` (`basisu_astc_helpers.h`)
pub const NUM_ASTC_BLOCK_SIZES: u32 = 14;
/// The number of BISE (ISE) ranges, `0..=20`.
///
/// C++: `astc_helpers::TOTAL_ISE_RANGES` (`basisu_astc_helpers.h`)
pub const TOTAL_ISE_RANGES: u32 = 21;
/// The lowest valid endpoint ISE range ([`BISE_6_LEVELS`]).
///
/// C++: `astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE` (`basisu_astc_helpers.h`)
pub const FIRST_VALID_ENDPOINT_ISE_RANGE: u32 = BISE_6_LEVELS;
/// The highest valid endpoint ISE range ([`BISE_256_LEVELS`]).
///
/// C++: `astc_helpers::LAST_VALID_ENDPOINT_ISE_RANGE` (`basisu_astc_helpers.h`)
pub const LAST_VALID_ENDPOINT_ISE_RANGE: u32 = BISE_256_LEVELS;
/// The number of valid endpoint ISE ranges (17).
///
/// C++: `astc_helpers::TOTAL_ENDPOINT_ISE_RANGES` (`basisu_astc_helpers.h`)
pub const TOTAL_ENDPOINT_ISE_RANGES: u32 = LAST_VALID_ENDPOINT_ISE_RANGE - FIRST_VALID_ENDPOINT_ISE_RANGE + 1;
/// The lowest valid weight ISE range ([`BISE_2_LEVELS`]).
///
/// C++: `astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE` (`basisu_astc_helpers.h`)
pub const FIRST_VALID_WEIGHT_ISE_RANGE: u32 = BISE_2_LEVELS;
/// The highest valid weight ISE range ([`BISE_32_LEVELS`]).
///
/// C++: `astc_helpers::LAST_VALID_WEIGHT_ISE_RANGE` (`basisu_astc_helpers.h`)
pub const LAST_VALID_WEIGHT_ISE_RANGE: u32 = BISE_32_LEVELS;
/// The number of valid weight ISE ranges (12).
///
/// C++: `astc_helpers::TOTAL_WEIGHT_ISE_RANGES` (`basisu_astc_helpers.h`)
pub const TOTAL_WEIGHT_ISE_RANGES: u32 = LAST_VALID_WEIGHT_ISE_RANGE - FIRST_VALID_WEIGHT_ISE_RANGE + 1;
/// The most partitions (subsets) of a single-plane block.
///
/// C++: `astc_helpers::MAX_PARTITIONS` (`basisu_astc_helpers.h`)
pub const MAX_PARTITIONS: u32 = 4;
/// The most partitions of a dual-plane block.
///
/// C++: `astc_helpers::MAX_DUAL_PLANE_PARTITIONS` (`basisu_astc_helpers.h`)
pub const MAX_DUAL_PLANE_PARTITIONS: u32 = 3;
/// The number of partition pattern seeds (10 bits).
///
/// C++: `astc_helpers::NUM_PARTITION_PATTERNS` (`basisu_astc_helpers.h`)
pub const NUM_PARTITION_PATTERNS: u32 = 1024;
/// The most endpoint ISE values in one block.
///
/// C++: `astc_helpers::MAX_ENDPOINT_VALS` (`basisu_astc_helpers.h`)
pub const MAX_ENDPOINT_VALS: u32 = 18;
/// The largest RGB9E5 component value (65408.0 as a float clamp bound). C++ `const int`.
///
/// C++: `astc_helpers::MAX_RGB9E5` (`basisu_astc_helpers.h`)
pub const MAX_RGB9E5: i32 = 0xFF80;

// ---------------------------------------------------------------------------------------------------------------------
// Enums (SPEC A.1.2, A.15.2). Rule R3: a `pub type <Enum> = u32` alias plus one `pub const` per enumerator; C++
// ALL_CAPS enumerator names stay verbatim, `c`-prefixed CamelCase ones become SCREAMING_SNAKE.

/// The colour endpoint modes (CEMs).
///
/// C++: `astc_helpers::cems` (`basisu_astc_helpers.h`)
pub type Cems = u32;
/// CEM 0: LDR luminance, direct.
///
/// C++: `astc_helpers::CEM_LDR_LUM_DIRECT` (`basisu_astc_helpers.h`)
pub const CEM_LDR_LUM_DIRECT: Cems = 0;
/// CEM 1: LDR luminance, base + offset.
///
/// C++: `astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS` (`basisu_astc_helpers.h`)
pub const CEM_LDR_LUM_BASE_PLUS_OFS: Cems = 1;
/// CEM 2: HDR luminance, large range.
///
/// C++: `astc_helpers::CEM_HDR_LUM_LARGE_RANGE` (`basisu_astc_helpers.h`)
pub const CEM_HDR_LUM_LARGE_RANGE: Cems = 2;
/// CEM 3: HDR luminance, small range.
///
/// C++: `astc_helpers::CEM_HDR_LUM_SMALL_RANGE` (`basisu_astc_helpers.h`)
pub const CEM_HDR_LUM_SMALL_RANGE: Cems = 3;
/// CEM 4: LDR luminance + alpha, direct.
///
/// C++: `astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT` (`basisu_astc_helpers.h`)
pub const CEM_LDR_LUM_ALPHA_DIRECT: Cems = 4;
/// CEM 5: LDR luminance + alpha, base + offset.
///
/// C++: `astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS` (`basisu_astc_helpers.h`)
pub const CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS: Cems = 5;
/// CEM 6: LDR RGB, base + scale.
///
/// C++: `astc_helpers::CEM_LDR_RGB_BASE_SCALE` (`basisu_astc_helpers.h`)
pub const CEM_LDR_RGB_BASE_SCALE: Cems = 6;
/// CEM 7: HDR RGB, base + scale.
///
/// C++: `astc_helpers::CEM_HDR_RGB_BASE_SCALE` (`basisu_astc_helpers.h`)
pub const CEM_HDR_RGB_BASE_SCALE: Cems = 7;
/// CEM 8: LDR RGB, direct.
///
/// C++: `astc_helpers::CEM_LDR_RGB_DIRECT` (`basisu_astc_helpers.h`)
pub const CEM_LDR_RGB_DIRECT: Cems = 8;
/// CEM 9: LDR RGB, base + offset.
///
/// C++: `astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET` (`basisu_astc_helpers.h`)
pub const CEM_LDR_RGB_BASE_PLUS_OFFSET: Cems = 9;
/// CEM 10: LDR RGB, base + scale plus two alphas.
///
/// C++: `astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A` (`basisu_astc_helpers.h`)
pub const CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A: Cems = 10;
/// CEM 11: HDR RGB.
///
/// C++: `astc_helpers::CEM_HDR_RGB` (`basisu_astc_helpers.h`)
pub const CEM_HDR_RGB: Cems = 11;
/// CEM 12: LDR RGBA, direct.
///
/// C++: `astc_helpers::CEM_LDR_RGBA_DIRECT` (`basisu_astc_helpers.h`)
pub const CEM_LDR_RGBA_DIRECT: Cems = 12;
/// CEM 13: LDR RGBA, base + offset.
///
/// C++: `astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET` (`basisu_astc_helpers.h`)
pub const CEM_LDR_RGBA_BASE_PLUS_OFFSET: Cems = 13;
/// CEM 14: HDR RGB + LDR alpha.
///
/// C++: `astc_helpers::CEM_HDR_RGB_LDR_ALPHA` (`basisu_astc_helpers.h`)
pub const CEM_HDR_RGB_LDR_ALPHA: Cems = 14;
/// CEM 15: HDR RGB + HDR alpha.
///
/// C++: `astc_helpers::CEM_HDR_RGB_HDR_ALPHA` (`basisu_astc_helpers.h`)
pub const CEM_HDR_RGB_HDR_ALPHA: Cems = 15;

/// The BISE (ISE) ranges: weights use `0..=11`, endpoints `4..=20`.
///
/// C++: `astc_helpers::bise_levels` (`basisu_astc_helpers.h`)
pub type BiseLevels = u32;
/// ISE range 0: 2 levels.
///
/// C++: `astc_helpers::BISE_2_LEVELS` (`basisu_astc_helpers.h`)
pub const BISE_2_LEVELS: BiseLevels = 0;
/// ISE range 1: 3 levels.
///
/// C++: `astc_helpers::BISE_3_LEVELS` (`basisu_astc_helpers.h`)
pub const BISE_3_LEVELS: BiseLevels = 1;
/// ISE range 2: 4 levels.
///
/// C++: `astc_helpers::BISE_4_LEVELS` (`basisu_astc_helpers.h`)
pub const BISE_4_LEVELS: BiseLevels = 2;
/// ISE range 3: 5 levels.
///
/// C++: `astc_helpers::BISE_5_LEVELS` (`basisu_astc_helpers.h`)
pub const BISE_5_LEVELS: BiseLevels = 3;
/// ISE range 4: 6 levels.
///
/// C++: `astc_helpers::BISE_6_LEVELS` (`basisu_astc_helpers.h`)
pub const BISE_6_LEVELS: BiseLevels = 4;
/// ISE range 5: 8 levels.
///
/// C++: `astc_helpers::BISE_8_LEVELS` (`basisu_astc_helpers.h`)
pub const BISE_8_LEVELS: BiseLevels = 5;
/// ISE range 6: 10 levels.
///
/// C++: `astc_helpers::BISE_10_LEVELS` (`basisu_astc_helpers.h`)
pub const BISE_10_LEVELS: BiseLevels = 6;
/// ISE range 7: 12 levels.
///
/// C++: `astc_helpers::BISE_12_LEVELS` (`basisu_astc_helpers.h`)
pub const BISE_12_LEVELS: BiseLevels = 7;
/// ISE range 8: 16 levels.
///
/// C++: `astc_helpers::BISE_16_LEVELS` (`basisu_astc_helpers.h`)
pub const BISE_16_LEVELS: BiseLevels = 8;
/// ISE range 9: 20 levels.
///
/// C++: `astc_helpers::BISE_20_LEVELS` (`basisu_astc_helpers.h`)
pub const BISE_20_LEVELS: BiseLevels = 9;
/// ISE range 10: 24 levels.
///
/// C++: `astc_helpers::BISE_24_LEVELS` (`basisu_astc_helpers.h`)
pub const BISE_24_LEVELS: BiseLevels = 10;
/// ISE range 11: 32 levels.
///
/// C++: `astc_helpers::BISE_32_LEVELS` (`basisu_astc_helpers.h`)
pub const BISE_32_LEVELS: BiseLevels = 11;
/// ISE range 12: 40 levels.
///
/// C++: `astc_helpers::BISE_40_LEVELS` (`basisu_astc_helpers.h`)
pub const BISE_40_LEVELS: BiseLevels = 12;
/// ISE range 13: 48 levels.
///
/// C++: `astc_helpers::BISE_48_LEVELS` (`basisu_astc_helpers.h`)
pub const BISE_48_LEVELS: BiseLevels = 13;
/// ISE range 14: 64 levels.
///
/// C++: `astc_helpers::BISE_64_LEVELS` (`basisu_astc_helpers.h`)
pub const BISE_64_LEVELS: BiseLevels = 14;
/// ISE range 15: 80 levels.
///
/// C++: `astc_helpers::BISE_80_LEVELS` (`basisu_astc_helpers.h`)
pub const BISE_80_LEVELS: BiseLevels = 15;
/// ISE range 16: 96 levels.
///
/// C++: `astc_helpers::BISE_96_LEVELS` (`basisu_astc_helpers.h`)
pub const BISE_96_LEVELS: BiseLevels = 16;
/// ISE range 17: 128 levels.
///
/// C++: `astc_helpers::BISE_128_LEVELS` (`basisu_astc_helpers.h`)
pub const BISE_128_LEVELS: BiseLevels = 17;
/// ISE range 18: 160 levels.
///
/// C++: `astc_helpers::BISE_160_LEVELS` (`basisu_astc_helpers.h`)
pub const BISE_160_LEVELS: BiseLevels = 18;
/// ISE range 19: 192 levels.
///
/// C++: `astc_helpers::BISE_192_LEVELS` (`basisu_astc_helpers.h`)
pub const BISE_192_LEVELS: BiseLevels = 19;
/// ISE range 20: 256 levels.
///
/// C++: `astc_helpers::BISE_256_LEVELS` (`basisu_astc_helpers.h`)
pub const BISE_256_LEVELS: BiseLevels = 20;

/// Block-size indices, ordered by texel count (NOT the usual graphics-API order). The C++ enum is anonymous; the Rust
/// alias name is `BlockSizeIndex`.
///
/// C++: anonymous enum `astc_helpers::cBLOCK_SIZE_*` (`basisu_astc_helpers.h`)
pub type BlockSizeIndex = u32;
/// 4x4 (16 texels).
///
/// C++: `astc_helpers::cBLOCK_SIZE_4x4` (`basisu_astc_helpers.h`)
pub const BLOCK_SIZE_4X4: BlockSizeIndex = 0;
/// 5x4 (20 texels).
///
/// C++: `astc_helpers::cBLOCK_SIZE_5x4` (`basisu_astc_helpers.h`)
pub const BLOCK_SIZE_5X4: BlockSizeIndex = 1;
/// 5x5 (25 texels).
///
/// C++: `astc_helpers::cBLOCK_SIZE_5x5` (`basisu_astc_helpers.h`)
pub const BLOCK_SIZE_5X5: BlockSizeIndex = 2;
/// 6x5 (30 texels).
///
/// C++: `astc_helpers::cBLOCK_SIZE_6x5` (`basisu_astc_helpers.h`)
pub const BLOCK_SIZE_6X5: BlockSizeIndex = 3;
/// 6x6 (36 texels).
///
/// C++: `astc_helpers::cBLOCK_SIZE_6x6` (`basisu_astc_helpers.h`)
pub const BLOCK_SIZE_6X6: BlockSizeIndex = 4;
/// 8x5 (40 texels).
///
/// C++: `astc_helpers::cBLOCK_SIZE_8x5` (`basisu_astc_helpers.h`)
pub const BLOCK_SIZE_8X5: BlockSizeIndex = 5;
/// 8x6 (48 texels).
///
/// C++: `astc_helpers::cBLOCK_SIZE_8x6` (`basisu_astc_helpers.h`)
pub const BLOCK_SIZE_8X6: BlockSizeIndex = 6;
/// 10x5 (50 texels).
///
/// C++: `astc_helpers::cBLOCK_SIZE_10x5` (`basisu_astc_helpers.h`)
pub const BLOCK_SIZE_10X5: BlockSizeIndex = 7;
/// 10x6 (60 texels).
///
/// C++: `astc_helpers::cBLOCK_SIZE_10x6` (`basisu_astc_helpers.h`)
pub const BLOCK_SIZE_10X6: BlockSizeIndex = 8;
/// 8x8 (64 texels).
///
/// C++: `astc_helpers::cBLOCK_SIZE_8x8` (`basisu_astc_helpers.h`)
pub const BLOCK_SIZE_8X8: BlockSizeIndex = 9;
/// 10x8 (80 texels).
///
/// C++: `astc_helpers::cBLOCK_SIZE_10x8` (`basisu_astc_helpers.h`)
pub const BLOCK_SIZE_10X8: BlockSizeIndex = 10;
/// 10x10 (100 texels).
///
/// C++: `astc_helpers::cBLOCK_SIZE_10x10` (`basisu_astc_helpers.h`)
pub const BLOCK_SIZE_10X10: BlockSizeIndex = 11;
/// 12x10 (120 texels).
///
/// C++: `astc_helpers::cBLOCK_SIZE_12x10` (`basisu_astc_helpers.h`)
pub const BLOCK_SIZE_12X10: BlockSizeIndex = 12;
/// 12x12 (144 texels).
///
/// C++: `astc_helpers::cBLOCK_SIZE_12x12` (`basisu_astc_helpers.h`)
pub const BLOCK_SIZE_12X12: BlockSizeIndex = 13;
/// The number of block sizes (14).
///
/// C++: `astc_helpers::cTOTAL_BLOCK_SIZES` (`basisu_astc_helpers.h`)
pub const TOTAL_BLOCK_SIZES: BlockSizeIndex = 14;

/// Colour component selector of dual-plane blocks: the named channel uses weight plane 1.
///
/// C++: `astc_helpers::ccs` (`basisu_astc_helpers.h`)
pub type Ccs = u32;
/// Red uses plane 1.
///
/// C++: `astc_helpers::CCS_GBA_R` (`basisu_astc_helpers.h`)
pub const CCS_GBA_R: Ccs = 0;
/// Green uses plane 1.
///
/// C++: `astc_helpers::CCS_RBA_G` (`basisu_astc_helpers.h`)
pub const CCS_RBA_G: Ccs = 1;
/// Blue uses plane 1.
///
/// C++: `astc_helpers::CCS_RGA_B` (`basisu_astc_helpers.h`)
pub const CCS_RGA_B: Ccs = 2;
/// Alpha uses plane 1.
///
/// C++: `astc_helpers::CCS_RGB_A` (`basisu_astc_helpers.h`)
pub const CCS_RGB_A: Ccs = 3;

/// `pack_astc_block` flags (SPEC A.8.3). The C++ enum is anonymous; the Rust alias name is `PackFlags`.
///
/// C++: anonymous enum `astc_helpers::cValidate*` (`basisu_astc_helpers.h`)
pub type PackFlags = u32;
/// Stop after the endpoint ISE checks (validation only).
///
/// C++: `astc_helpers::cValidateEarlyOutAtEndpointISEChecks` (`basisu_astc_helpers.h`)
pub const VALIDATE_EARLY_OUT_AT_ENDPOINT_ISE_CHECKS: PackFlags = 1;
/// Skip the final endpoint and weight packing.
///
/// C++: `astc_helpers::cValidateSkipFinalEndpointWeightPacking` (`basisu_astc_helpers.h`)
pub const VALIDATE_SKIP_FINAL_ENDPOINT_WEIGHT_PACKING: PackFlags = 2;

/// Texel output format of `decode_block` (SPEC A.1.2). Values above 3 are representable (SPEC A.17 Q9).
///
/// C++: `astc_helpers::decode_mode` (`basisu_astc_helpers.h`)
pub type DecodeMode = u32;
/// RGBA8 with sRGB-profile interpolation (not valid on HDR blocks).
///
/// C++: `astc_helpers::cDecodeModeSRGB8` (`basisu_astc_helpers.h`)
pub const DECODE_MODE_SRGB8: DecodeMode = 0;
/// RGBA8 with the linear (unorm8) profile (not valid on HDR blocks).
///
/// C++: `astc_helpers::cDecodeModeLDR8` (`basisu_astc_helpers.h`)
pub const DECODE_MODE_LDR8: DecodeMode = 1;
/// RGBA half floats (valid on all LDR / HDR blocks).
///
/// C++: `astc_helpers::cDecodeModeHDR16` (`basisu_astc_helpers.h`)
pub const DECODE_MODE_HDR16: DecodeMode = 2;
/// One packed RGB9E5 `u32` per texel.
///
/// C++: `astc_helpers::cDecodeModeRGB9E5` (`basisu_astc_helpers.h`)
pub const DECODE_MODE_RGB9E5: DecodeMode = 3;

// ---------------------------------------------------------------------------------------------------------------------
// Caller parameter errors (debug_assert! in Debug builds, Err in Release builds).

/// Debug builds: `debug_assert!`s that `r` is not an error `is_caller_error` classifies as a caller parameter error
/// (a value only the calling programmer can supply, the conditions C++ checks with Debug asserts /
/// `BASISU_ASSERT_CALLER_ERROR`). Release builds: nothing. The public entry points call their crate-internal
/// non-asserting `_quiet` form and then this; paths fed by file / stream data call the `_quiet` forms directly, so
/// corrupt data never
/// asserts.
#[inline]
#[track_caller]
pub(crate) fn assert_no_caller_error<T>(
    r: &Result<T, AstcError>,
    func: &str,
    is_caller_error: impl Fn(&AstcError) -> bool,
) {
    if let Err(e) = r {
        debug_assert!(!is_caller_error(e), "{func}: caller parameter error: {e}");
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Inline header helpers used by the tables and BISE (SPEC A.15.5).

/// Open-interval bounds check: C++ Debug-asserts `l <= v < h` and returns `v` (release: just `v`). Rust returns `v`
/// and never panics, in Debug either: the values may come from a caller, so this is not an invariant for a
/// `debug_assert!`. Callers that need the check test the range themselves.
///
/// C++: `astc_helpers::bounds_check(int, int, int)` (`basisu_astc_helpers.h`)
#[must_use]
pub fn bounds_check(v: i32, l: i32, h: i32) -> i32 {
    let _ = (l, h);
    v
}

/// Unsigned overload of [`bounds_check`] (rule R9: descriptive suffix); returns `v`, never panics.
///
/// C++: `astc_helpers::bounds_check(uint32_t, uint32_t, uint32_t)` (`basisu_astc_helpers.h`)
#[must_use]
pub fn bounds_check_u32(v: u32, l: u32, h: u32) -> u32 {
    let _ = (l, h);
    v
}

/// Bits `low..=high` of `val`. C++ Debug-asserts a width of 1..=32 (release: UB shifts outside it); Rust is total:
/// a negative `low` or a width outside 1..=32 gives `None` (rule R8), never a panic.
///
/// C++: `astc_helpers::get_bits` (`basisu_astc_helpers.h`)
#[must_use]
pub fn get_bits(val: u32, low: i32, high: i32) -> Option<u32> {
    let num_bits = i64::from(high) - i64::from(low) + 1;
    if !(1..=32).contains(&num_bits) {
        return None;
    }
    let shifted = val.checked_shr(u32::try_from(low).ok()?)?;
    // num_bits is in 1..=32 here (checked above).
    let num_bits = u32::try_from(num_bits).ok()?;
    Some(if num_bits == 32 { shifted } else { shifted & ((1u32 << num_bits) - 1) })
}

/// The number of levels of ISE range `ise_range` ([`G_BISE_LEVELS`]); `None` for a range outside `0..=20` (C++:
/// Debug assert, release reads past the table; rule R8). The C++ Debug-asserts the identity
/// `levels = (1 + 2 * trits + 4 * quints) << bits`, which a unit test checks for every range.
///
/// C++: `astc_helpers::get_ise_levels` (`basisu_astc_helpers.h`)
#[must_use]
pub const fn get_ise_levels(ise_range: u32) -> Option<u32> {
    if ise_range >= TOTAL_ISE_RANGES {
        return None;
    }
    // The index is < 21 (checked above); `as usize` of a u32 is lossless on every supported target.
    #[allow(clippy::indexing_slicing)]
    let levels = G_BISE_LEVELS[ise_range as usize];
    Some(levels as u32)
}

/// The number of bits a BISE sequence of `count` values of ISE range `range` takes (ASTC "Data Size Determination"):
/// `bits * count + (trits * 8 * count + 4) / 5 + (quints * 7 * count + 2) / 3`, integer division truncating toward
/// zero exactly like C++ (a negative `count` is accepted and computed the same way). `None` for a range outside
/// `0..=20` (C++ reads past the table) or when the `i32` arithmetic would overflow (C++ signed-overflow UB; rule R8).
///
/// C++: `astc_helpers::get_ise_sequence_bits` (`basisu_astc_helpers.h`)
#[must_use]
pub fn get_ise_sequence_bits(count: i32, range: i32) -> Option<i32> {
    let row = G_ISE_RANGE_TABLE.get(usize::try_from(range).ok()?)?;
    let [bits, trits, quints] = row.map(i32::from);
    let mut total_bits = bits.checked_mul(count)?;
    total_bits = total_bits.checked_add(trits.checked_mul(8)?.checked_mul(count)?.checked_add(4)? / 5)?;
    total_bits.checked_add(quints.checked_mul(7)?.checked_mul(count)?.checked_add(2)? / 3)
}

/// The number of endpoint ISE values of colour endpoint mode `cem`: `2 + 2 * (cem >> 2)`. C++ Debug-asserts `cem <= 15`;
/// the formula is total (and so is Rust). No `debug_assert!` (review nit): the function is also a query on values that
/// can come from data (a CEM field of a physical block, `decode_block` before its D14 check), and every result is defined.
///
/// C++: `astc_helpers::get_num_cem_values` (`basisu_astc_helpers.h`)
#[must_use]
pub const fn get_num_cem_values(cem: u32) -> u32 {
    2 + 2 * (cem >> 2)
}

/// Test helpers shared by the unit tests of this module (CRC-32 for the SPEC table checksums, a small PRNG).
#[cfg(test)]
pub(crate) mod test_util {
    /// CRC-32 (IEEE 802.3, reflected polynomial 0xEDB88320, init and final XOR 0xFFFFFFFF; = zlib `crc32`).
    pub(crate) fn crc32(data: &[u8]) -> u32 {
        let mut crc = !0u32;
        for &b in data {
            crc ^= u32::from(b);
            for _ in 0..8 {
                crc = if crc & 1 != 0 { (crc >> 1) ^ 0xEDB8_8320 } else { crc >> 1 };
            }
        }
        !crc
    }

    /// PCG32 (XSH-RR), the same generator the cross-check harness uses.
    pub(crate) struct Rng(u64, u64);

    impl Rng {
        pub(crate) fn new(seed: u64) -> Self {
            let mut r = Self(0, (54 << 1) | 1);
            r.next_u32();
            r.0 = r.0.wrapping_add(seed);
            r.next_u32();
            r
        }
        #[allow(clippy::cast_possible_truncation)]
        pub(crate) fn next_u32(&mut self) -> u32 {
            let old = self.0;
            self.0 = old.wrapping_mul(6_364_136_223_846_793_005).wrapping_add(self.1);
            let x = (((old >> 18) ^ old) >> 27) as u32;
            x.rotate_right((old >> 59) as u32)
        }
        /// Uniform in `0..n` (`n > 0`).
        pub(crate) fn below(&mut self, n: u32) -> u32 {
            let threshold = 0u32.wrapping_sub(n) % n;
            loop {
                let r = self.next_u32();
                if r >= threshold {
                    return r % n;
                }
            }
        }
    }

    #[test]
    fn crc32_check_value() {
        assert_eq!(crc32(b"123456789"), 0xCBF4_3926);
        assert_eq!(Rng::new(42).next_u32(), Rng::new(42).next_u32());
    }
}

#[cfg(test)]
#[allow(clippy::cast_possible_wrap, clippy::cast_possible_truncation, clippy::needless_range_loop)]
mod header_tests {
    use super::*;

    #[test]
    fn constants_match_cpp() {
        assert_eq!(MAX_BLOCK_PIXELS, 144);
        assert_eq!((TOTAL_ENDPOINT_ISE_RANGES, TOTAL_WEIGHT_ISE_RANGES), (17, 12));
        assert_eq!((FIRST_VALID_ENDPOINT_ISE_RANGE, LAST_VALID_ENDPOINT_ISE_RANGE), (4, 20));
        assert_eq!((FIRST_VALID_WEIGHT_ISE_RANGE, LAST_VALID_WEIGHT_ISE_RANGE), (0, 11));
        assert_eq!(MAX_RGB9E5, 65408);
        assert_eq!(NUM_ASTC_BLOCK_SIZES, TOTAL_BLOCK_SIZES);
        assert_eq!(G_ASTC_BLOCK_SIZES.len(), NUM_ASTC_BLOCK_SIZES as usize);
    }

    #[test]
    fn get_bits_matches_shift_mask() {
        for low in 0..32 {
            for high in low..32 {
                for v in [0u32, u32::MAX, 0x1234_5678, 0x8000_0001] {
                    let w = high - low + 1;
                    let want = if w == 32 { v } else { (v >> low) & ((1u32 << w) - 1) };
                    assert_eq!(get_bits(v, low, high), Some(want));
                }
            }
        }
        assert_eq!(get_bits(1, 3, 2), None);
        assert_eq!(get_bits(1, -1, 2), None);
        assert_eq!(get_bits(1, 0, 32), None);
        assert_eq!(get_bits(1, 32, 32), None);
        assert_eq!(get_bits(1, i32::MIN, i32::MAX), None);
    }

    #[test]
    fn ise_levels_identity_and_sequence_bits() {
        for r in 0..TOTAL_ISE_RANGES {
            let [b, t, q] = G_ISE_RANGE_TABLE[r as usize].map(|x| u32::try_from(x).unwrap());
            assert_eq!(get_ise_levels(r), Some((1 + 2 * t + 4 * q) << b), "range {r}");
            // Per-group bit counts (SPEC A.2.1): a full trit group of 5 values = 5n + 8, quint group of 3 = 3n + 7.
            let ri = r as i32;
            if t == 1 {
                assert_eq!(get_ise_sequence_bits(5, ri), Some((5 * b + 8) as i32));
            } else if q == 1 {
                assert_eq!(get_ise_sequence_bits(3, ri), Some((3 * b + 7) as i32));
            } else {
                assert_eq!(get_ise_sequence_bits(7, ri), Some((7 * b) as i32));
            }
            assert_eq!(get_ise_sequence_bits(0, ri), Some(0));
        }
        assert_eq!(get_ise_levels(TOTAL_ISE_RANGES), None);
        assert_eq!(get_ise_sequence_bits(1, 21), None);
        assert_eq!(get_ise_sequence_bits(1, -1), None);
        assert_eq!(get_ise_sequence_bits(i32::MAX, 20), None);
        assert_eq!(get_ise_sequence_bits(i32::MAX / 7, 1), None);
        // Negative counts truncate toward zero like C++: bits = 1*(-3) + (8*(-3)+4)/5 = -3 + (-20/5) = -7.
        assert_eq!(get_ise_sequence_bits(-3, 4), Some(-3 + (-20 / 5)));
    }

    #[test]
    fn bounds_check_returns_value() {
        assert_eq!(bounds_check(3, 0, 4), 3);
        assert_eq!(bounds_check_u32(0, 0, 1), 0);
        // Out-of-interval caller values: returned unchanged, no panic (C++ release behaviour).
        assert_eq!(bounds_check(9, 0, 4), 9);
        assert_eq!(bounds_check_u32(u32::MAX, 1, 0), u32::MAX);
    }
}

/// Which part of the streamlined packer's own contract failed (checks 1-8).
///
/// C++: `pack_astc_block_xuastc_ldr_internal` (`basisu_astc_helpers.h`) only Debug-asserts these; release C++ has
/// undefined behaviour on them. Rust checks exactly these, in this order, and NOT the stricter `is_block_xuastc_ldr`.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
#[non_exhaustive]
pub enum StreamlinedCheck {
    /// Check 1 (`basisu_astc_helpers.h`): error flag, HDR solid flag or suboptimal-CEM flag set.
    Flags,
    /// Check 2 (`basisu_astc_helpers.h`): partition count outside 1..=4, CEM > 15, or CEMs not all equal.
    PartitionsOrCems,
    /// Check 3 (`basisu_astc_helpers.h`): weight ISE range > 11 or endpoint ISE range outside 4..=20.
    IseRanges,
    /// Check 4 (`basisu_astc_helpers.h`): dual plane with CCS > 3 or more than 3 partitions, or CCS != 0 without dual plane.
    DualPlane,
    /// Check 5 (`basisu_astc_helpers.h`): weight count outside 1..=64, or more than 18 endpoint values.
    Counts,
    /// Check 6 (`basisu_astc_helpers.h`): weight bits outside 24..=96, or the endpoint ISE range is not the derived one.
    EndpointRangeNotDerived,
    /// Check 7 (`basisu_astc_helpers.h`): an endpoint or weight value is not below its range's level count.
    ValueOutOfRange,
    /// Check 8 (`basisu_astc_helpers.h`; after the block-mode encoding, as in C++): more than one partition and a partition
    /// id >= 1024, or one partition and a non-zero partition id. C++ Debug asserts; release ORs the unmasked id into
    /// the header.
    PartitionId,
}

impl fmt::Display for StreamlinedCheck {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(match self {
            Self::Flags => "check 1: error, HDR solid or suboptimal-CEM flag set",
            Self::PartitionsOrCems => "check 2: partition count or CEMs",
            Self::IseRanges => "check 3: weight or endpoint ISE range",
            Self::DualPlane => "check 4: dual plane / colour component selector",
            Self::Counts => "check 5: weight or endpoint value count",
            Self::EndpointRangeNotDerived => "check 6: weight bits or endpoint ISE range not the derived one",
            Self::ValueOutOfRange => "check 7: endpoint or weight value out of range",
            Self::PartitionId => "check 8: partition id",
        })
    }
}

/// Every rejection / failure of the `astc_helpers` port (SPEC A.16; one variant per distinct cause).
///
/// Each variant's doc lists the SPEC condition ids (U* = `unpack_block`, SPEC A.7.3; P* = `pack_astc_block`, A.8.2;
/// D* = `decode_block`, A.11.2; C-P* = XUASTC decoder preconditions, Appendix C section 5.3) and how the C++ reports
/// the condition: a `false` return, an error block (magenta texels), a Debug assert only (undefined behaviour in
/// release), or nothing. Where C++ only Debug-asserts, Rust returning an error is the documented "Rust-stricter"
/// class of the cross-checks: never fed to Debug C++ runs, counted separately in release runs.
///
/// Not errors (C++ behaviour kept): `uint128` division by zero, `compute_texel_partition` with any inputs, `is_*`
/// predicates, `get_block_size_index` on invalid sizes (0), `get_bitrate_from_block_size` (0.0),
/// `find_astc_block_size_index` (`None`), and `decode_bise` reads past bit 127 (deterministic zero-fill).
///
/// C++: no single equivalent type.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
#[non_exhaustive]
pub enum AstcError {
    /// U0, D0; the block-size checks in `decode_block_xuastc_ldr`, `xuastc_ldr_block_decoder::init`,
    /// `compute_upsample_weights` (dimensions < 2) and `upsample_weight_grid*`.
    /// C++: Debug assert only (release: UB / division by zero). Rust-stricter.
    InvalidBlockSize,
    /// U1, U2, U6, U7: reserved block mode. C++: `unpack_block` returns false.
    ReservedBlockMode,
    /// U3: void-extent reserved bits not as required. C++: false.
    VoidExtentReservedBits,
    /// U4: invalid void-extent coordinates. C++: false.
    VoidExtentBadCoords,
    /// U5: HDR void extent with a NaN/Inf colour while `reject_void_extent_nan_infs` is true. C++: false.
    VoidExtentNanInf,
    /// U8, D5 (grid larger than the block; a grid dimension < 2 is [`AstcError::InvalidGrid`]), D6.
    /// C++: false / error block.
    GridExceedsBlock,
    /// D5 with a weight-grid dimension < 2; the XUASTC decoder precondition `2 <= grid <= block dims`.
    /// C++: error block / Debug assert.
    InvalidGrid,
    /// U9, P7, D18 (Rust-only: C++ reads past `m_weights`, A.17 Q8), and the `test_pack_astc_block_xuastc_ldr`
    /// skip: more than 64 weights. C++: false / UB (D18).
    InvalidWeightCount,
    /// U10, P16, D10: dual plane with four partitions. C++: false / error block.
    DualPlaneFourPartitions,
    /// U11, U12, U13, P12, P17: the fields do not fit in 128 bits. C++: false.
    NotEnoughBits,
    /// U14, P18, D15, and the `test_pack_astc_block_xuastc_ldr` skip: more than 18 endpoint values.
    /// C++: false / error block.
    TooManyEndpointValues,
    /// U15, P19: the derived endpoint ISE range is too low. C++: false.
    EndpointRangeTooLow,
    /// P1, D2: the logical block's error flag is set. C++: false / error block.
    ErrorFlagSet,
    /// P2, D9; XUASTC paths with more than 3 partitions. C++: false / error block.
    InvalidPartitionCount,
    /// P3, D8: invalid weight ISE range ([`AstcError::InvalidIseRange`] for table / helper calls).
    /// C++: false / error block.
    InvalidWeightRange,
    /// P4, D7: invalid endpoint ISE range. C++: false / error block.
    InvalidEndpointRange,
    /// An out-of-range ISE range passed to `encode_bise*`, `decode_bise*`, `create_quant_tables` or `dequant_bise_*`
    /// (the value-returning ones give `None`, R8). C++: Debug assert / UB.
    InvalidIseRange,
    /// P5, D13: a dual-plane colour component selector > 3. C++: false / error block (a data error; the single-plane
    /// case is [`AstcError::SinglePlaneCcs`]).
    InvalidCcs,
    /// P6: `get_config_bits` cannot encode the block mode; the streamlined packer's config failure. C++: false.
    UnencodableBlockMode,
    /// P8, P14, D11, D12: invalid partition id. C++: false / error block.
    InvalidPartitionId,
    /// P9, P15, D14: CEM > 15; also `decode_endpoint` with `cem > 15` (C++ writes zeros: Rust-stricter).
    /// C++: false / error block / zeros.
    InvalidCem,
    /// P10, P11: the CEMs span more than two adjacent CEM classes. C++: false.
    CemClassSpan,
    /// P13: the suboptimal-CEM flag on a single-partition block. C++: false.
    SuboptimalSinglePartition,
    /// P20: the logical block's endpoint ISE range differs from the one the remaining bits imply.
    /// C++: false + the `pExpected_endpoint_range` out parameter, which `expected` replaces.
    EndpointRangeMismatch {
        /// The endpoint ISE range the packer derived (C++ `*pExpected_endpoint_range`).
        expected: u8,
    },
    /// P21 (encode values `>= levels`, A.17 Q4), D16, D17; `apply_delta_to_bise_endpoint_val` and the
    /// blue-contraction predicates out of contract (as `None`). C++: Debug assert / UB in the packers, error block
    /// in `decode_block`.
    ValueOutOfRange,
    /// D4 (HDR void extent decoded in SRGB8 / LDR8), D19 (texel with an HDR CEM in an LDR mode; output still
    /// written, magenta texels). C++: error block / partial output and false.
    HdrInLdrMode,
    /// `decode_block_xuastc_ldr` or `xuastc_ldr_block_decoder::init` given a block that violates their
    /// preconditions (SPEC Appendix C section 5.3, C-P1..C-P13; C-P7 as total weights). C++: Debug assert / UB.
    NotXuastcLdr,
    /// `pack_astc_block_xuastc_ldr`: its OWN contract (SPEC A.8.5 checks 1-8) failed; deliberately not
    /// `is_block_xuastc_ldr`. C++: Debug assert / UB.
    StreamlinedContract(StreamlinedCheck),
    /// XUASTC (LDR-only) paths given HDR16 / RGB9E5; any decode mode > 3 (D20). C++: Debug assert / falls into the
    /// 8-bit path.
    InvalidDecodeMode,
    /// `decode_block_xuastc_ldr` with `start >= end` or `end` beyond the block. C++: Debug assert / UB.
    InvalidRect,
    /// Any output or input slice shorter than required (pixels, weights, taps, endpoint values, quant tables).
    /// C++: n/a (raw pointers).
    BufferTooSmall,
    /// `XuastcLdrBlockDecoder::decode_texel` before `init` (SPEC A.17 Q13). C++: UB.
    DecoderNotInitialized,
    /// `XuastcLdrBlockDecoder::decode_texel` with a block whose configuration differs from `init`'s, or with an
    /// out-of-range texel coordinate (SPEC A.17 Q13). C++: UB.
    ConfigMismatch,
    /// P0a / D0c (Rust-stricter): a logical block with both solid
    /// flags set passed to `pack_astc_block` or `decode_block`. C++: Debug assert in the packer (release packs the
    /// LDR void extent); `decode_block` decodes it as LDR.
    ConflictingSolidFlags,
    /// P0b / D0b (Rust-stricter): a single-plane logical block with a non-zero colour component
    /// selector passed to `pack_astc_block` or `decode_block`. C++: Debug assert (`basisu_astc_helpers.h`); release ignores the
    /// selector. Distinct from [`AstcError::InvalidCcs`] (P5 / D13: a dual-plane selector > 3, a data error).
    SinglePlaneCcs,
}

impl fmt::Display for AstcError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        let msg = match self {
            Self::InvalidBlockSize => "invalid ASTC block size",
            Self::ReservedBlockMode => "reserved block mode",
            Self::VoidExtentReservedBits => "void-extent block with invalid reserved bits",
            Self::VoidExtentBadCoords => "void-extent block with invalid coordinates",
            Self::VoidExtentNanInf => "HDR void-extent block with a NaN or infinite colour",
            Self::GridExceedsBlock => "weight grid larger than the block",
            Self::InvalidGrid => "invalid weight grid dimensions",
            Self::InvalidWeightCount => "invalid number of weights",
            Self::DualPlaneFourPartitions => "dual plane with four partitions",
            Self::NotEnoughBits => "block fields do not fit in 128 bits",
            Self::TooManyEndpointValues => "more than 18 endpoint values",
            Self::EndpointRangeTooLow => "endpoint ISE range too low",
            Self::ErrorFlagSet => "logical block has its error flag set",
            Self::InvalidPartitionCount => "invalid partition count",
            Self::InvalidWeightRange => "invalid weight ISE range",
            Self::InvalidEndpointRange => "invalid endpoint ISE range",
            Self::InvalidIseRange => "invalid ISE range",
            Self::InvalidCcs => "invalid colour component selector",
            Self::UnencodableBlockMode => "block mode cannot be encoded",
            Self::InvalidPartitionId => "invalid partition id",
            Self::InvalidCem => "invalid colour endpoint mode",
            Self::CemClassSpan => "colour endpoint modes span more than two adjacent classes",
            Self::SuboptimalSinglePartition => "suboptimal CEM encoding requested for a single-partition block",
            Self::EndpointRangeMismatch { expected } => {
                return write!(f, "endpoint ISE range mismatch (expected {expected})");
            }
            Self::ValueOutOfRange => "endpoint or weight value out of range",
            Self::HdrInLdrMode => "HDR content decoded in an LDR decode mode",
            Self::NotXuastcLdr => "block violates the XUASTC LDR decoder preconditions",
            Self::StreamlinedContract(check) => {
                return write!(f, "streamlined XUASTC LDR packer contract failed ({check})");
            }
            Self::InvalidDecodeMode => "invalid decode mode",
            Self::InvalidRect => "invalid texel rectangle",
            Self::BufferTooSmall => "buffer too small",
            Self::DecoderNotInitialized => "block decoder used before init",
            Self::ConfigMismatch => "block or texel does not match the block decoder's configuration",
            Self::ConflictingSolidFlags => "logical block has both the LDR and the HDR solid flags set",
            Self::SinglePlaneCcs => "single-plane logical block with a non-zero colour component selector",
        };
        f.write_str(msg)
    }
}

impl std::error::Error for AstcError {}

#[cfg(test)]
mod tests {
    use super::{AstcError, StreamlinedCheck};
    use std::collections::HashSet;

    /// Number of `AstcError` variants.
    const NUM_VARIANTS: usize = 35;

    /// Position of each variant. The match has no wildcard arm, so adding a variant fails to compile here until it
    /// is added to this function, to `ALL` and to `NUM_VARIANTS`.
    fn variant_index(e: AstcError) -> usize {
        match e {
            AstcError::InvalidBlockSize => 0,
            AstcError::ReservedBlockMode => 1,
            AstcError::VoidExtentReservedBits => 2,
            AstcError::VoidExtentBadCoords => 3,
            AstcError::VoidExtentNanInf => 4,
            AstcError::GridExceedsBlock => 5,
            AstcError::InvalidGrid => 6,
            AstcError::InvalidWeightCount => 7,
            AstcError::DualPlaneFourPartitions => 8,
            AstcError::NotEnoughBits => 9,
            AstcError::TooManyEndpointValues => 10,
            AstcError::EndpointRangeTooLow => 11,
            AstcError::ErrorFlagSet => 12,
            AstcError::InvalidPartitionCount => 13,
            AstcError::InvalidWeightRange => 14,
            AstcError::InvalidEndpointRange => 15,
            AstcError::InvalidIseRange => 16,
            AstcError::InvalidCcs => 17,
            AstcError::UnencodableBlockMode => 18,
            AstcError::InvalidPartitionId => 19,
            AstcError::InvalidCem => 20,
            AstcError::CemClassSpan => 21,
            AstcError::SuboptimalSinglePartition => 22,
            AstcError::EndpointRangeMismatch { .. } => 23,
            AstcError::ValueOutOfRange => 24,
            AstcError::HdrInLdrMode => 25,
            AstcError::NotXuastcLdr => 26,
            AstcError::StreamlinedContract(_) => 27,
            AstcError::InvalidDecodeMode => 28,
            AstcError::InvalidRect => 29,
            AstcError::BufferTooSmall => 30,
            AstcError::DecoderNotInitialized => 31,
            AstcError::ConfigMismatch => 32,
            AstcError::ConflictingSolidFlags => 33,
            AstcError::SinglePlaneCcs => 34,
        }
    }

    /// Every variant once, in `variant_index` order.
    const ALL: [AstcError; NUM_VARIANTS] = [
        AstcError::InvalidBlockSize,
        AstcError::ReservedBlockMode,
        AstcError::VoidExtentReservedBits,
        AstcError::VoidExtentBadCoords,
        AstcError::VoidExtentNanInf,
        AstcError::GridExceedsBlock,
        AstcError::InvalidGrid,
        AstcError::InvalidWeightCount,
        AstcError::DualPlaneFourPartitions,
        AstcError::NotEnoughBits,
        AstcError::TooManyEndpointValues,
        AstcError::EndpointRangeTooLow,
        AstcError::ErrorFlagSet,
        AstcError::InvalidPartitionCount,
        AstcError::InvalidWeightRange,
        AstcError::InvalidEndpointRange,
        AstcError::InvalidIseRange,
        AstcError::InvalidCcs,
        AstcError::UnencodableBlockMode,
        AstcError::InvalidPartitionId,
        AstcError::InvalidCem,
        AstcError::CemClassSpan,
        AstcError::SuboptimalSinglePartition,
        AstcError::EndpointRangeMismatch { expected: 7 },
        AstcError::ValueOutOfRange,
        AstcError::HdrInLdrMode,
        AstcError::NotXuastcLdr,
        AstcError::StreamlinedContract(StreamlinedCheck::Counts),
        AstcError::InvalidDecodeMode,
        AstcError::InvalidRect,
        AstcError::BufferTooSmall,
        AstcError::DecoderNotInitialized,
        AstcError::ConfigMismatch,
        AstcError::ConflictingSolidFlags,
        AstcError::SinglePlaneCcs,
    ];

    /// Every `StreamlinedCheck` once.
    const ALL_CHECKS: [StreamlinedCheck; 8] = [
        StreamlinedCheck::Flags,
        StreamlinedCheck::PartitionsOrCems,
        StreamlinedCheck::IseRanges,
        StreamlinedCheck::DualPlane,
        StreamlinedCheck::Counts,
        StreamlinedCheck::EndpointRangeNotDerived,
        StreamlinedCheck::ValueOutOfRange,
        StreamlinedCheck::PartitionId,
    ];

    #[test]
    fn all_lists_every_variant_once() {
        for (i, e) in ALL.iter().enumerate() {
            assert_eq!(variant_index(*e), i, "{e:?}");
        }
    }

    #[test]
    fn display_messages_are_distinct_and_non_empty() {
        let mut seen = HashSet::new();
        for e in ALL {
            let s = e.to_string();
            assert!(!s.is_empty(), "{e:?}");
            assert!(seen.insert(s.clone()), "duplicate message {s:?}");
        }
        let mut seen = HashSet::new();
        for c in ALL_CHECKS {
            assert!(seen.insert(c.to_string()), "{c:?}");
        }
    }

    #[test]
    fn payloads_are_shown() {
        assert!(AstcError::EndpointRangeMismatch { expected: 13 }.to_string().contains("13"));
        let s = AstcError::StreamlinedContract(StreamlinedCheck::DualPlane).to_string();
        assert!(s.contains("check 4"), "{s}");
        assert!(!s.contains("DualPlane"), "Display must not use Debug formatting: {s}");
    }

    #[test]
    fn is_std_error_send_sync() {
        fn check<T: std::error::Error + Send + Sync + 'static>(_: &T) {}
        check(&AstcError::BufferTooSmall);
        let boxed: Box<dyn std::error::Error> = Box::new(AstcError::InvalidCem);
        assert_eq!(boxed.to_string(), "invalid colour endpoint mode");
    }
}
