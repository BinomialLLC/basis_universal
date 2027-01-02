// bc7f_astc/mod.rs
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

//! Real-time ASTC LDR 4x4 encoding and BC7 -> ASTC LDR 4x4 transcoding: the ASTC part of Basis Universal's C++
//! namespace `bc7f` (`transcoder/basisu_transcoder.cpp`, `fast_pack_astc` and its helpers), a straight
//! port: same functions, control flow, integer and `f32` math, operation order.
//!
//! The two entry points:
//! * [`fast_pack_astc`]: 16 RGBA8 pixels -> one 16-byte ASTC LDR 4x4 block (real-time encoding). A solid block becomes
//!   an LDR void-extent block; otherwise the pixels are encoded to BC7 with the `bc7f` crate's real-time encoder in its
//!   ASTC-compatible mode (only BC7 partition patterns that exist in ASTC 4x4) and that block is transcoded.
//! * [`fast_pack_astc_from_bc7`]: one 16-byte BC7 block -> one ASTC LDR 4x4 block. Usually a direct ("latent")
//!   transcode of the BC7 endpoints and weights; a BC7 block using a 2- or 3-subset pattern ASTC lacks is decoded and
//!   re-encoded instead. An invalid BC7 block (first byte 0) gives an all-zero block and `false`.
//!
//! [`bc7_to_astc_4x4_blocks`] runs [`fast_pack_astc_from_bc7`] over an array of BC7 blocks (this crate's helper; the
//! C++ calls `bc7f::fast_pack_astc` per block).
//!
//! The ASTC output is plain ASTC LDR 4x4 (any decoder, sRGB or linear). Quality: about that of the `bc7f` BC7 encoder
//! on the same block, minus the ASTC endpoint / weight quantization the chosen configuration needs.
//!
//! C++ overload -> Rust name (PORTING NOTE: Rust has no overloading; every `fast_pack_astc` overload gets its own
//! name, parameters in the C++ order, default arguments explicit):
//!
//! | C++ (TC) | Rust |
//! |---|---|
//! | `fast_pack_astc(const bc7_block&, log_astc_block&, const color_rgba* pPixels)` (`basisu_transcoder.cpp`) | [`fast_pack_astc_from_bc7_log_with_pixels`] |
//! | `fast_pack_astc(log_astc_block&, const color_rgba*, uint32_t bc7f_override_flags = 0)` (`basisu_transcoder.cpp`) | [`fast_pack_astc_log`] |
//! | `fast_pack_astc(void* pASTC_block, const color_rgba*, uint32_t bc7f_override_flags = 0)` (`basisu_transcoder.cpp`) | [`fast_pack_astc`] |
//! | `fast_pack_astc(log_astc_block&, const bc7_block&, uint32_t bc7f_override_flags = 0)` (`basisu_transcoder.cpp`) | [`fast_pack_astc_from_bc7_log`] |
//! | `fast_pack_astc(void* pASTC_block, const bc7_block&, uint32_t bc7f_override_flags = 0)` (`basisu_transcoder.cpp`) | [`fast_pack_astc_from_bc7`] |
//!
//! `bc7f_override_flags` (C++ default 0): 0 selects the default `bc7f` flag set ([`FAST_PACK_ASTC_DEFAULT_BC7F_FLAGS`]
//! = `bc7f::C_PACK_BC7_FLAG_DEFAULT | C_PACK_BC7_FLAG_ASTC_COMPATIBLE`); any other value is used as given with
//! `C_PACK_BC7_FLAG_ASTC_COMPATIBLE` added. The BC7 -> ASTC overloads pass `bc7f_override_flags` unchanged to the
//! pixel re-encoder when a BC7 block has an unmappable pattern (C++ `basisu_transcoder.cpp`), so 0 selects the same full default
//! ASTC-compatible feature set there too.
//!
//! Types: C++ `void* pASTC_block` -> `&mut [u8; 16]`; `const basist::bc7_block&` -> `&Bc7Block` (`[u8; 16]`);
//! `const color_rgba* pPixels` (16 pixels, may be `nullptr` where the C++ allows it) -> `&[ColorRgba; 16]` /
//! `Option<&[ColorRgba; 16]>`; `astc_helpers::log_astc_block&` -> `&mut LogAstcBlock`; `basisu::uint8_vec` dequant table
//! references -> `&[u8; 256]` / `&[u8; 65]` ([`endpoint_tab`], [`weight_val_to_ise`]).
//!
//! C++ `bc7_mode_6` (the bitfield struct): no union / bitfield emulation; the mode 6 fields are read with
//! the named bit offsets of [`bc7f::bc7u`] (`M6_*_OFS`, [`bc7f::bc7u::m6_field`]), one copy.
//!
//! Robustness: every top-level entry point ([`fast_pack_astc`], [`fast_pack_astc_log`], [`fast_pack_astc_from_bc7`],
//! [`fast_pack_astc_from_bc7_log`], [`fast_pack_astc_from_bc7_log_with_pixels`], and [`bc7_to_astc_4x4_blocks`]) takes
//! any input without panicking (any pixels, any 16 bytes; invalid BC7 data with first byte 0 returns `false` without
//! asserting). Lower-level mode-specific `pub fn *_body` helpers expect valid mode/partition preconditions checked by
//! their callers and retain `debug_assert!`s for internal invariants.
//!
//! Not ported: C++ SIMD leaf kernels (`BASISD_TRANSCODER_SIMD` in `basisu_bc7_astc_sse41.inl` /
//! `basisu_bc7_astc_neon.inl`) and the LE-only direct physical Mode 6 / `log_bc7_block` fast paths (all 100% bit-exact
//! with the scalar logical path ported here).

// The C++ is `int` / `uint32_t` / `uint8_t` / `float` arithmetic with C casts (each cast mirrors one); the long
// functions, repeated blocks, index loops and short names are the C++'s.
#![allow(
    clippy::cast_possible_truncation,
    clippy::cast_lossless,
    clippy::cast_possible_wrap,
    clippy::cast_sign_loss,
    clippy::cast_precision_loss,
    clippy::needless_range_loop,
    clippy::too_many_lines,
    clippy::many_single_char_names,
    clippy::similar_names,
    clippy::manual_swap,
    clippy::bool_to_int_with_if,
    clippy::manual_clamp
)]

use crate::astc_helpers::{
    BISE_4_LEVELS, BISE_5_LEVELS, BISE_6_LEVELS, BISE_8_LEVELS, BISE_12_LEVELS, BISE_16_LEVELS, BISE_24_LEVELS,
    BISE_32_LEVELS, BISE_40_LEVELS, BISE_48_LEVELS, BISE_64_LEVELS, BISE_96_LEVELS, BISE_160_LEVELS, BISE_192_LEVELS,
    BISE_256_LEVELS, CEM_LDR_RGB_BASE_PLUS_OFFSET, CEM_LDR_RGB_BASE_SCALE, CEM_LDR_RGB_DIRECT, G_DEQUANT_TABLES,
    LogAstcBlock, MAX_ENDPOINT_VALS, decode_endpoint, get_num_cem_values, get_precomputed_texel_partition,
    pack_astc_block_quiet, used_blue_contraction,
};
use crate::xuastc::endpoints::{blue_contract_enc, convert_endpoints_across_cems_flags};
use bc7f::bc7f::common::from_7_p;
use bc7f::bc7f::{
    C_PACK_BC7_FLAG_ASTC_COMPATIBLE, C_PACK_BC7_FLAG_PBIT_OPT, C_PACK_BC7_FLAG_PBIT_OPT_MODE6,
    C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB, C_PACK_BC7_FLAG_USE_2_SUBSETS_RGBA, C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB,
    C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGB, C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGBA, C_PACK_BC7_FLAG_USE_TRIVIAL_MODE6,
    fast_pack_bc7_auto_rgba,
};
use bc7f::bc7u::{
    LogBc7Block, M6_A0_OFS, M6_A1_OFS, M6_B0_OFS, M6_B1_OFS, M6_ENDPOINT_BITS, M6_G0_OFS, M6_G1_OFS, M6_INDEX_BITS,
    M6_INDEX_OFS, M6_P0_OFS, M6_P1_OFS, M6_R0_OFS, M6_R1_OFS, bc7_dequant, bc7_dequant_pbit, bc7_interp,
    determine_bc7_mode, is_solid_blk, m6_field, read_bits32, unpack_bc7, unpack_bc7_log, unpack_bc7_texel,
};
use bc7f::tables::{
    G_ASTC_BC7_COMMON_PARTITIONS2, G_ASTC_BC7_COMMON_PARTITIONS3, G_ASTC_TO_BC7_PARTITION_INDEX_PERM_TABLES,
    G_BC7_TABLE_ANCHOR_INDEX_SECOND_SUBSET, TOTAL_ASTC_BC7_COMMON_PARTITIONS3,
};
pub use bc7f::{Bc7Block, ColorRgba};
use std::sync::OnceLock;

#[cfg(test)]
mod tests;

/// The `bc7f` flags [`fast_pack_astc_log`] uses when `bc7f_override_flags` is 0 (C++ `basisu_transcoder.cpp`): the BC7
/// default set (`bc7f::C_PACK_BC7_FLAG_DEFAULT`) plus `C_PACK_BC7_FLAG_ASTC_COMPATIBLE`.
pub const FAST_PACK_ASTC_DEFAULT_BC7F_FLAGS: u32 = C_PACK_BC7_FLAG_PBIT_OPT
    | C_PACK_BC7_FLAG_PBIT_OPT_MODE6
    | C_PACK_BC7_FLAG_USE_TRIVIAL_MODE6
    | C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB
    | C_PACK_BC7_FLAG_ASTC_COMPATIBLE
    | C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGB
    | C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGBA
    | C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB
    | C_PACK_BC7_FLAG_USE_2_SUBSETS_RGBA;

// ------------------------------------------------------------------------------------------------------------------
// Dequant table access
// ------------------------------------------------------------------------------------------------------------------

/// One endpoint ISE range's two dequant tables, as fixed 256-entry arrays.
///
/// PORTING NOTE: the C++ reads `astc_helpers::g_dequant_tables.get_endpoint_tab(range).m_val_to_ise` (256 entries)
/// and `.m_ISE_to_val` (one entry per level) as vectors with unchecked `[]`. Here both are copied once into 256-entry
/// arrays (`ise_to_val` zero-padded past the range's level count), so every `u8` index is in bounds by type; the
/// values read are the C++'s (every ISE symbol used is below the level count).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct EndpointTab {
    /// C++ `m_val_to_ise`: value 0..=255 -> nearest ISE symbol.
    pub val_to_ise: [u8; 256],
    /// C++ `m_ISE_to_val`: ISE symbol -> value 0..=255 (0 past the level count).
    pub ise_to_val: [u8; 256],
}

/// The [`EndpointTab`]s of endpoint ranges 0..=20 (ranges 0..=3, not endpoint ranges, are all zero).
fn endpoint_tabs() -> &'static [EndpointTab; 21] {
    static T: OnceLock<[EndpointTab; 21]> = OnceLock::new();
    T.get_or_init(|| {
        core::array::from_fn(|r| {
            let mut t = EndpointTab { val_to_ise: [0; 256], ise_to_val: [0; 256] };
            if let Some(src) = G_DEQUANT_TABLES.get_endpoint_tab(r as u32) {
                for (d, s) in t.val_to_ise.iter_mut().zip(src.val_to_ise.iter()) {
                    *d = *s;
                }
                for (d, s) in t.ise_to_val.iter_mut().zip(src.ise_to_val.iter()) {
                    *d = *s;
                }
            }
            t
        })
    })
}

/// The dequant tables of endpoint ISE range `range` (C++ `g_dequant_tables.get_endpoint_tab(range)`); an all-zero
/// table for a non-endpoint range (C++: Debug assert, release out-of-bounds read; every call here passes a constant
/// endpoint range).
#[must_use]
pub fn endpoint_tab(range: u32) -> &'static EndpointTab {
    let t = endpoint_tabs();
    t.get(range as usize).filter(|_| range >= 4).unwrap_or(&t[0])
}

/// The `m_val_to_ise` table (weight value 0..=64 -> nearest ISE symbol) of weight ISE range `range` (C++
/// `g_dequant_tables.get_weight_tab(range).m_val_to_ise`), as a 65-entry array (PORTING NOTE: see [`EndpointTab`]);
/// all zero for an invalid range.
#[must_use]
pub fn weight_val_to_ise(range: u32) -> &'static [u8; 65] {
    static ZERO: [u8; 65] = [0; 65];
    static T: OnceLock<[[u8; 65]; 12]> = OnceLock::new();
    let t = T.get_or_init(|| {
        core::array::from_fn(|r| {
            let mut a = [0u8; 65];
            if let Some(src) = G_DEQUANT_TABLES.get_weight_tab(r as u32) {
                for (d, s) in a.iter_mut().zip(src.val_to_ise.iter()) {
                    *d = *s;
                }
            }
            a
        })
    });
    t.get(range as usize).unwrap_or(&ZERO)
}

// ------------------------------------------------------------------------------------------------------------------
// Weight grid helpers (basisu_transcoder.cpp)
// ------------------------------------------------------------------------------------------------------------------

/// C++ `bc7f::astc_weight_grid_2d` (`basisu_transcoder.cpp`): the weight grid chosen for a 4x4 block. The C++ compares the enum
/// values (`grid_res >= ASTC_WEIGHT_GRID_4X3`), hence the derived ordering (declaration order = C++ values 0, 1, 2).
#[derive(Debug, Clone, Copy, PartialEq, Eq, PartialOrd, Ord)]
pub enum AstcWeightGrid2d {
    /// C++ `ASTC_WEIGHT_GRID_4X4` (0): full 4x4 grid.
    Grid4x4 = 0,
    /// C++ `ASTC_WEIGHT_GRID_4X3` (1): 4 wide, 3 high (rows 1 and 2 averaged).
    Grid4x3 = 1,
    /// C++ `ASTC_WEIGHT_GRID_3X4` (2): 3 wide, 4 high (columns 1 and 2 averaged).
    Grid3x4 = 2,
}

/// C++ `bc7f::eval_line_sse_3tap_avg` (`basisu_transcoder.cpp`, file `static`): the squared error of downsampling 4 weights to 3
/// (exact ends, averaged middle) and upsampling them back with ASTC's 3 -> 4 infill.
#[must_use]
pub fn eval_line_sse_3tap_avg(line4: &[u8; 4]) -> u32 {
    // Downsample 4 -> 3 using exact anchors and averaged center.
    let c0 = line4[0] as i32;
    let c1 = (line4[1] as i32 + line4[2] as i32 + 1) >> 1;
    let c2 = line4[3] as i32;

    // ASTC 4x3/3x4 infill coefficients: p0 = c0, p1 = (5*c0 + 11*c1 + 8) >> 4, p2 = (11*c1 + 5*c2 + 8) >> 4, p3 = c2.
    // Only p1/p2 can differ from the source, so only score those.
    let p1 = (5 * c0 + 11 * c1 + 8) >> 4;
    let p2 = (11 * c1 + 5 * c2 + 8) >> 4;

    let d1 = p1 - line4[1] as i32;
    let d2 = p2 - line4[2] as i32;

    (d1 * d1 + d2 * d2) as u32
}

/// C++ `bc7f::eval_block_sse_as_4x3` (`basisu_transcoder.cpp`, file `static`): [`eval_line_sse_3tap_avg`] over the 4 columns.
#[must_use]
#[allow(clippy::indexing_slicing)] // x < 4: indices < 16
pub fn eval_block_sse_as_4x3(weights16: &[u8; 16]) -> u32 {
    let mut err = 0u32;

    // Evaluate 4 columns.
    for x in 0..4 {
        let col = [weights16[x], weights16[x + 4], weights16[x + 8], weights16[x + 12]];

        err += eval_line_sse_3tap_avg(&col);
    }

    err
}

/// C++ `bc7f::eval_block_sse_as_3x4` (`basisu_transcoder.cpp`, file `static`): [`eval_line_sse_3tap_avg`] over the 4 rows.
#[must_use]
#[allow(clippy::indexing_slicing)] // y < 4: indices < 16
pub fn eval_block_sse_as_3x4(weights16: &[u8; 16]) -> u32 {
    let mut err = 0u32;

    // Evaluate 4 rows.
    for y in 0..4 {
        let row = [weights16[y << 2], weights16[(y << 2) + 1], weights16[(y << 2) + 2], weights16[(y << 2) + 3]];
        err += eval_line_sse_3tap_avg(&row);
    }

    err
}

/// C++ `bc7f::choose_astc_weight_grid_4x4_block` (`basisu_transcoder.cpp`, file `static`): 4x3 or 3x4 (the lower error, 4x3 on a
/// tie) if its error is at most `max_interior_sse`, else 4x4.
#[must_use]
pub fn choose_astc_weight_grid_4x4_block(weights16: &[u8; 16], max_interior_sse: u32) -> AstcWeightGrid2d {
    let err_4x3 = eval_block_sse_as_4x3(weights16);
    let err_3x4 = eval_block_sse_as_3x4(weights16);

    let ok_4x3 = err_4x3 <= max_interior_sse;
    let ok_3x4 = err_3x4 <= max_interior_sse;

    if ok_4x3 && ok_3x4 {
        return if err_4x3 <= err_3x4 { AstcWeightGrid2d::Grid4x3 } else { AstcWeightGrid2d::Grid3x4 };
    }

    if ok_4x3 {
        return AstcWeightGrid2d::Grid4x3;
    }

    if ok_3x4 {
        return AstcWeightGrid2d::Grid3x4;
    }

    AstcWeightGrid2d::Grid4x4
}

// ------------------------------------------------------------------------------------------------------------------
// Stage A-C dequantized weight / SpanV2 / Mode 4 analytical Q selector tables & helpers (basisu_transcoder.cpp)
// ------------------------------------------------------------------------------------------------------------------

/// C++ `bc7f::s_astc_w2_64` (`basisu_transcoder.cpp`): 2-bit BC7 weights in 0..=64 space.
pub const S_ASTC_W2_64: [u8; 4] = [0, 21, 43, 64];

/// C++ `bc7f::s_astc_w3_64` (`basisu_transcoder.cpp`): 3-bit BC7 weights in 0..=64 space (zero-padded to 16 entries like C++).
pub const S_ASTC_W3_64: [u8; 16] = [0, 9, 18, 27, 37, 46, 55, 64, 0, 0, 0, 0, 0, 0, 0, 0];

/// C++ `bc7f::s_astc_w4_64` (`basisu_transcoder.cpp`): 4-bit BC7 weights in 0..=64 space.
pub const S_ASTC_W4_64: [u8; 16] = [0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64];

/// C++ `bc7f::s_astc_w3_err2_q4` (`basisu_transcoder.cpp`): squared weight error of 3-bit BC7 weights quantized to 4 levels.
pub const S_ASTC_W3_ERR2_Q4: [u8; 8] = [0, 81, 9, 36, 36, 9, 81, 0];

/// C++ `bc7f::s_astc_w3_err2_q5` (`basisu_transcoder.cpp`): squared weight error of 3-bit BC7 weights quantized to 5 levels.
pub const S_ASTC_W3_ERR2_Q5: [u8; 8] = [0, 49, 4, 25, 25, 4, 49, 0];

/// C++ `bc7f::s_astc_w3_err2_q6` (`basisu_transcoder.cpp`): squared weight error of 3-bit BC7 weights quantized to 6 levels.
pub const S_ASTC_W3_ERR2_Q6: [u8; 8] = [0, 9, 36, 4, 4, 36, 9, 0];

/// Precomputed tables initialized by C++ `bc7f::init_astc_transcode_tables` (`basisu_transcoder.cpp`).
#[derive(Debug)]
pub struct AstcTranscodeTables {
    /// C++ `g_astc_row2_deq_sse`: 4-weight 2-bit line -> dequantized infill SSE.
    pub row2_deq_sse: [u16; 256],
    /// C++ `g_astc_row2_deq_max`: 4-weight 2-bit line -> max dequantized infill delta.
    pub row2_deq_max: [u8; 256],
    /// C++ `g_astc_w2_to_q4_ise`: `[inv][w2]` -> 4-level ISE weight symbol.
    pub w2_to_q4_ise: [[u8; 4]; 2],
    /// C++ `g_astc_w2_to_q5_ise`: `[inv][w2]` -> 5-level ISE weight symbol.
    pub w2_to_q5_ise: [[u8; 4]; 2],
    /// C++ `g_astc_w2_to_q6_ise`: `[inv][w2]` -> 6-level ISE weight symbol.
    pub w2_to_q6_ise: [[u8; 4]; 2],
    /// C++ `g_astc_w3_to_q4_ise`: `[inv][w3]` -> 4-level ISE weight symbol.
    pub w3_to_q4_ise: [[u8; 8]; 2],
    /// C++ `g_astc_w3_to_q5_ise`: `[inv][w3]` -> 5-level ISE weight symbol.
    pub w3_to_q5_ise: [[u8; 8]; 2],
    /// C++ `g_astc_w3_to_q6_ise`: `[inv][w3]` -> 6-level ISE weight symbol.
    pub w3_to_q6_ise: [[u8; 8]; 2],
    /// C++ `g_astc_ep_err_160`: signed quantization error at `BISE_160_LEVELS`.
    pub ep_err_160: [i8; 256],
    /// C++ `g_astc_ep_err_48`: signed quantization error at `BISE_48_LEVELS`.
    pub ep_err_48: [i8; 256],
    /// C++ `g_astc_ep_err_16`: signed quantization error at `BISE_16_LEVELS`.
    pub ep_err_16: [i8; 256],
    /// C++ `g_astc_ep_err_8`: signed quantization error at `BISE_8_LEVELS`.
    pub ep_err_8: [i8; 256],
}

/// C++ `bc7f::init_astc_transcode_tables` (`basisu_transcoder.cpp`), computed once on first use via `OnceLock`.
#[must_use]
#[allow(clippy::indexing_slicing)] // fixed bounds: inv < 2, k < 4/8, v < 256, idx < 256, w <= 64
pub fn astc_transcode_tables() -> &'static AstcTranscodeTables {
    static T: OnceLock<AstcTranscodeTables> = OnceLock::new();
    T.get_or_init(|| {
        let fill_wmap2 = |rng: u32| -> [[u8; 4]; 2] {
            let wt = weight_val_to_ise(rng);
            let mut dst = [[0u8; 4]; 2];
            for inv in 0..2usize {
                for k in 0..4usize {
                    let v = if inv != 0 { 64 - S_ASTC_W2_64[k] as usize } else { S_ASTC_W2_64[k] as usize };
                    dst[inv][k] = wt[v];
                }
            }
            dst
        };
        let fill_wmap3 = |rng: u32| -> [[u8; 8]; 2] {
            let wt = weight_val_to_ise(rng);
            let mut dst = [[0u8; 8]; 2];
            for inv in 0..2usize {
                for k in 0..8usize {
                    let v = if inv != 0 { 64 - S_ASTC_W3_64[k] as usize } else { S_ASTC_W3_64[k] as usize };
                    dst[inv][k] = wt[v];
                }
            }
            dst
        };
        let fill_eperr = |rng: u32| -> [i8; 256] {
            let et = endpoint_tab(rng);
            let mut dst = [0i8; 256];
            for v in 0..256usize {
                dst[v] = (et.ise_to_val[et.val_to_ise[v] as usize] as i32 - v as i32) as i8;
            }
            dst
        };

        let mut row2_deq_sse = [0u16; 256];
        let mut row2_deq_max = [0u8; 256];
        for a in 0..4usize {
            for b in 0..4usize {
                for c in 0..4usize {
                    for d in 0..4usize {
                        let idx = a | (b << 2) | (c << 4) | (d << 6);
                        let w0 = S_ASTC_W2_64[a] as i32;
                        let w1 = S_ASTC_W2_64[(b + c + 1) >> 1] as i32;
                        let w2 = S_ASTC_W2_64[d] as i32;
                        let d1 = (((5 * w0 + 11 * w1 + 8) >> 4) - S_ASTC_W2_64[b] as i32).abs();
                        let d2 = (((11 * w1 + 5 * w2 + 8) >> 4) - S_ASTC_W2_64[c] as i32).abs();
                        row2_deq_sse[idx] = (d1 * d1 + d2 * d2) as u16;
                        row2_deq_max[idx] = d1.max(d2) as u8;
                    }
                }
            }
        }

        AstcTranscodeTables {
            row2_deq_sse,
            row2_deq_max,
            w2_to_q4_ise: fill_wmap2(BISE_4_LEVELS),
            w2_to_q5_ise: fill_wmap2(BISE_5_LEVELS),
            w2_to_q6_ise: fill_wmap2(BISE_6_LEVELS),
            w3_to_q4_ise: fill_wmap3(BISE_4_LEVELS),
            w3_to_q5_ise: fill_wmap3(BISE_5_LEVELS),
            w3_to_q6_ise: fill_wmap3(BISE_6_LEVELS),
            ep_err_160: fill_eperr(BISE_160_LEVELS),
            ep_err_48: fill_eperr(BISE_48_LEVELS),
            ep_err_16: fill_eperr(BISE_16_LEVELS),
            ep_err_8: fill_eperr(BISE_8_LEVELS),
        }
    })
}

/// C++ `bc7f::eval_block2_deq_lut` (`basisu_transcoder.cpp`, file `static`): evaluates 3x4 and 4x3 dequantized weight infill SSE and
/// max delta for a 4x4 block of 2-bit weights (each `0..=3`).
#[allow(clippy::indexing_slicing)] // y/x < 4: indices < 16; masked 2-bit values -> k < 256
pub fn eval_block2_deq_lut(weights16: &[u8; 16], sse34: &mut u32, max34: &mut u32, sse43: &mut u32, max43: &mut u32) {
    let tabs = astc_transcode_tables();
    let (mut s34, mut m34, mut s43, mut m43) = (0u32, 0u32, 0u32, 0u32);
    for y in 0..4usize {
        let (w0, w1, w2, w3) = (weights16[y * 4], weights16[y * 4 + 1], weights16[y * 4 + 2], weights16[y * 4 + 3]);
        debug_assert!(w0 < 4 && w1 < 4 && w2 < 4 && w3 < 4);
        let k =
            (w0 & 3) as usize | (((w1 & 3) as usize) << 2) | (((w2 & 3) as usize) << 4) | (((w3 & 3) as usize) << 6);
        s34 += tabs.row2_deq_sse[k] as u32;
        if tabs.row2_deq_max[k] as u32 > m34 {
            m34 = tabs.row2_deq_max[k] as u32;
        }
    }
    for x in 0..4usize {
        let (w0, w1, w2, w3) = (weights16[x], weights16[x + 4], weights16[x + 8], weights16[x + 12]);
        debug_assert!(w0 < 4 && w1 < 4 && w2 < 4 && w3 < 4);
        let k =
            (w0 & 3) as usize | (((w1 & 3) as usize) << 2) | (((w2 & 3) as usize) << 4) | (((w3 & 3) as usize) << 6);
        s43 += tabs.row2_deq_sse[k] as u32;
        if tabs.row2_deq_max[k] as u32 > m43 {
            m43 = tabs.row2_deq_max[k] as u32;
        }
    }
    *sse34 = s34;
    *max34 = m34;
    *sse43 = s43;
    *max43 = m43;
}

/// C++ `bc7f::eval_block_deq64` / `eval_block_deq64_scalar` (`basisu_transcoder.cpp`, file `static`): evaluates 3x4 and 4x3
/// dequantized weight infill SSE and max delta for 3-bit or 4-bit weights using `wtab` (`S_ASTC_W3_64` or
/// `S_ASTC_W4_64`).
///
/// C++ SIMD path (`BASISD_TRANSCODER_SIMD` in `basisu_bc7_astc_sse41.inl` / `basisu_bc7_astc_neon.inl`) not ported.
#[allow(clippy::indexing_slicing)] // y/x < 4: indices < 16; masked 4-bit weights -> wtab index < 16
pub fn eval_block_deq64(
    weights16: &[u8; 16],
    wtab: &[u8; 16],
    sse34: &mut u32,
    max34: &mut u32,
    sse43: &mut u32,
    max43: &mut u32,
) {
    let (mut s34, mut m34, mut s43, mut m43) = (0u32, 0u32, 0u32, 0u32);
    for y in 0..4usize {
        let base = y << 2;
        let (p0, p1, p2, p3) = (
            (weights16[base] & 15) as usize,
            (weights16[base + 1] & 15) as usize,
            (weights16[base + 2] & 15) as usize,
            (weights16[base + 3] & 15) as usize,
        );
        let w0 = wtab[p0] as i32;
        let w1 = wtab[(p1 + p2 + 1) >> 1] as i32;
        let w2 = wtab[p3] as i32;
        let d1 = (((5 * w0 + 11 * w1 + 8) >> 4) - wtab[p1] as i32).abs();
        let d2 = (((11 * w1 + 5 * w2 + 8) >> 4) - wtab[p2] as i32).abs();
        s34 += (d1 * d1 + d2 * d2) as u32;
        let mx = d1.max(d2) as u32;
        if mx > m34 {
            m34 = mx;
        }
    }
    for x in 0..4usize {
        let (p0, p1, p2, p3) = (
            (weights16[x] & 15) as usize,
            (weights16[x + 4] & 15) as usize,
            (weights16[x + 8] & 15) as usize,
            (weights16[x + 12] & 15) as usize,
        );
        let w0 = wtab[p0] as i32;
        let w1 = wtab[(p1 + p2 + 1) >> 1] as i32;
        let w2 = wtab[p3] as i32;
        let d1 = (((5 * w0 + 11 * w1 + 8) >> 4) - wtab[p1] as i32).abs();
        let d2 = (((11 * w1 + 5 * w2 + 8) >> 4) - wtab[p2] as i32).abs();
        s43 += (d1 * d1 + d2 * d2) as u32;
        let mx = d1.max(d2) as u32;
        if mx > m43 {
            m43 = mx;
        }
    }
    *sse34 = s34;
    *max34 = m34;
    *sse43 = s43;
    *max43 = m43;
}

/// C++ `bc7f::select_mode4_q_analytical` (`basisu_transcoder.cpp`, file `static`): fast analytical Mode 4 4x4 dual-plane
/// weight/endpoint precision selector (0 = Q4, 1 = Q5, 2 = Q6), using signed endpoint quantization errors and exact
/// blend moments without trial endpoint encoding.
#[must_use]
#[allow(clippy::indexing_slicing)] // c < nc <= 4, i < 16, w3 < 8, w2 < 4, endpoint/t0/t1 in 0..=255
pub fn select_mode4_q_analytical(
    endpoints: &[ColorRgba; 2],
    weights: &[u8; 16],
    a_weights: &[u8; 16],
    index_mode: u32,
    ccs: u32,
    opaque_alpha: bool,
) -> i32 {
    let tabs = astc_transcode_tables();
    let nc: u32 = if opaque_alpha { 3 } else { 4 };
    let p_w3 = if index_mode != 0 { weights } else { a_weights };
    let p_w2 = if index_mode != 0 { a_weights } else { weights };

    let (mut span2_p0, mut span2_p1) = (0u32, 0u32);
    for c in 0..nc as usize {
        let d = (endpoints[1][c] as i32 - endpoints[0][c] as i32).unsigned_abs();
        if c as u32 == ccs {
            span2_p1 += d * d;
        } else {
            span2_p0 += d * d;
        }
    }
    let span2_3 = if index_mode != 0 { span2_p0 } else { span2_p1 };
    let span2_2 = if index_mode != 0 { span2_p1 } else { span2_p0 };

    let (mut wsse3_q4, mut wsse3_q5, mut wsse3_q6, mut n2_mid) = (0u32, 0u32, 0u32, 0u32);
    let (mut m00_p0, mut m11_p0, mut m01_p0) = (0i32, 0i32, 0i32);
    let (mut m00_p1, mut m11_p1, mut m01_p1) = (0i32, 0i32, 0i32);
    for i in 0..16usize {
        debug_assert!(p_w3[i] < 8 && p_w2[i] < 4);
        let w3 = (p_w3[i] & 7) as usize;
        wsse3_q4 += S_ASTC_W3_ERR2_Q4[w3] as u32;
        wsse3_q5 += S_ASTC_W3_ERR2_Q5[w3] as u32;
        wsse3_q6 += S_ASTC_W3_ERR2_Q6[w3] as u32;
        let w2 = (p_w2[i] & 3) as usize;
        n2_mid += ((w2 as u32 + 1) >> 1) & 1;

        let v0 = if index_mode != 0 { S_ASTC_W3_64[w3] as i32 } else { S_ASTC_W2_64[w2] as i32 };
        let u0 = 64 - v0;
        m00_p0 += u0 * u0;
        m11_p0 += v0 * v0;
        m01_p0 += u0 * v0;

        let v1 = if index_mode != 0 { S_ASTC_W2_64[w2] as i32 } else { S_ASTC_W3_64[w3] as i32 };
        let u1 = 64 - v1;
        m00_p1 += u1 * u1;
        m11_p1 += v1 * v1;
        m01_p1 += u1 * v1;
    }

    let dw_q4 = (span2_3 * wsse3_q4) >> 12;
    let dw_q5 = (span2_3 * wsse3_q5 + span2_2 * (n2_mid * 25)) >> 12;
    let dw_q6 = (span2_3 * wsse3_q6 + span2_2 * (n2_mid * 16)) >> 12;

    let bc_no_clamp = |col: ColorRgba| -> bool {
        let tr = col[0] as i32 * 2 - col[2] as i32;
        let tg = col[1] as i32 * 2 - col[2] as i32;
        (0..=255).contains(&tr) && (0..=255).contains(&tg)
    };
    let use_bc_est = bc_no_clamp(endpoints[0]) && bc_no_clamp(endpoints[1]);

    let ep_sse_for = |err_lut: &[i8; 256]| -> u32 {
        let mut s = 0i32;
        for c in 0..nc as usize {
            let (m00, m11, m01) = if c as u32 == ccs { (m00_p1, m11_p1, m01_p1) } else { (m00_p0, m11_p0, m01_p0) };
            let mut e0 = err_lut[endpoints[0][c] as usize] as i32;
            let mut e1 = err_lut[endpoints[1][c] as usize] as i32;
            if use_bc_est && (c < 2) {
                let b0 = endpoints[0][2] as i32 + err_lut[endpoints[0][2] as usize] as i32;
                let b1 = endpoints[1][2] as i32 + err_lut[endpoints[1][2] as usize] as i32;
                let t0 = (2 * endpoints[0][c] as i32 - b0).clamp(0, 255);
                let t1 = (2 * endpoints[1][c] as i32 - b1).clamp(0, 255);
                e0 = ((t0 + err_lut[t0 as usize] as i32 + b0) >> 1) - endpoints[0][c] as i32;
                e1 = ((t1 + err_lut[t1 as usize] as i32 + b1) >> 1) - endpoints[1][c] as i32;
            }
            let term = m00 * e0 * e0 + m11 * e1 * e1 + 2 * m01 * e0 * e1;
            s += (term + 2048) >> 12;
        }
        s.max(0) as u32
    };

    let (tot_q4, tot_q5, tot_q6) = if opaque_alpha {
        (dw_q4 + ep_sse_for(&tabs.ep_err_160), dw_q5 + ep_sse_for(&tabs.ep_err_48), dw_q6 + ep_sse_for(&tabs.ep_err_16))
    } else {
        (dw_q4 + ep_sse_for(&tabs.ep_err_48), dw_q5 + ep_sse_for(&tabs.ep_err_16), dw_q6 + ep_sse_for(&tabs.ep_err_8))
    };

    if (tot_q4 <= tot_q5) && (tot_q4 <= tot_q6) {
        return 0;
    }
    if tot_q5 <= tot_q6 {
        return 1;
    }
    2
}

/// C++ `bc7f::bc7_weights_4x4_to_4x3_avg_u` (`basisu_transcoder.cpp`, file `static`): 16 weights -> a 4x3 grid (rows 1 and 2
/// averaged, rounding up), each `^ inv_w`.
pub fn bc7_weights_4x4_to_4x3_avg_u(s: &[u8; 16], d: &mut [u8; 12], inv_w: u8) {
    let avg = |a: u8, b: u8| (((a as u32 + b as u32 + 1) >> 1) as u8) ^ inv_w;

    // Row 0
    d[0] = s[0] ^ inv_w;
    d[1] = s[1] ^ inv_w;
    d[2] = s[2] ^ inv_w;
    d[3] = s[3] ^ inv_w;

    // Row 1 (avg rows 1+2)
    d[4] = avg(s[4], s[8]);
    d[5] = avg(s[5], s[9]);
    d[6] = avg(s[6], s[10]);
    d[7] = avg(s[7], s[11]);

    // Row 2
    d[8] = s[12] ^ inv_w;
    d[9] = s[13] ^ inv_w;
    d[10] = s[14] ^ inv_w;
    d[11] = s[15] ^ inv_w;
}

/// C++ `bc7f::bc7_weights_4x4_to_3x4_avg_u` (`basisu_transcoder.cpp`, file `static`): 16 weights -> a 3x4 grid (columns 1 and 2
/// averaged, rounding up), each `^ inv_w`.
pub fn bc7_weights_4x4_to_3x4_avg_u(s: &[u8; 16], d: &mut [u8; 12], inv_w: u8) {
    let avg = |a: u8, b: u8| (((a as u32 + b as u32 + 1) >> 1) as u8) ^ inv_w;

    // Row 0
    d[0] = s[0] ^ inv_w;
    d[1] = avg(s[1], s[2]);
    d[2] = s[3] ^ inv_w;

    // Row 1
    d[3] = s[4] ^ inv_w;
    d[4] = avg(s[5], s[6]);
    d[5] = s[7] ^ inv_w;

    // Row 2
    d[6] = s[8] ^ inv_w;
    d[7] = avg(s[9], s[10]);
    d[8] = s[11] ^ inv_w;

    // Row 3
    d[9] = s[12] ^ inv_w;
    d[10] = avg(s[13], s[14]);
    d[11] = s[15] ^ inv_w;
}

/// The first 12 weights of a logical block (the 4x3 / 3x4 single-plane grids).
///
/// PORTING NOTE: the C++ passes `log_blk.m_weights` (64 entries) as the 12-entry destination pointer.
fn weights12(log_blk: &mut LogAstcBlock) -> &mut [u8; 12] {
    let Some(w) = log_blk.weights.first_chunk_mut::<12>() else {
        unreachable!("MAX_GRID_WEIGHTS (64) >= 12") // a compile-time constant length: optimized out
    };
    w
}

/// The first 16 weights of a logical block (the 4x4 single-plane grid).
fn weights16(log_blk: &mut LogAstcBlock) -> &mut [u8; 16] {
    let Some(w) = log_blk.weights.first_chunk_mut::<16>() else {
        unreachable!("MAX_GRID_WEIGHTS (64) >= 16") // a compile-time constant length: optimized out
    };
    w
}

/// C++ `bc7f::s_bc7_2subsets_to_common_pattern` (`basisu_transcoder.cpp`, file `static`): BC7 2-subset pattern 0..52 -> index into
/// [`G_ASTC_BC7_COMMON_PARTITIONS2`], -1 if ASTC has no such pattern. Generated by `scripts/gen_astc_bc7_tables.py`
/// (`bc7f_port` work dir; CRC-32 of the low bytes `0x7AE484B1`, unit test).
pub const S_BC7_2SUBSETS_TO_COMMON_PATTERN: [i16; 53] = [
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, -1, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, -1, -1, 26, -1,
    -1, 27, 28, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 29,
];

/// C++ `s_pWeight_to_ise` (`basisu_transcoder.cpp`, a function-local `static` of the mode 6 RGBA path of `fast_pack_astc`): 4-bit BC7
/// weight -> the nearest ISE symbol of the 12-level weight range. Generated by `scripts/gen_astc_bc7_tables.py`
/// (CRC-32 `0xF47E1FF4`, unit test).
pub const S_P_WEIGHT_TO_ISE: [u8; 16] = [0, 4, 8, 8, 2, 6, 10, 10, 11, 11, 7, 3, 9, 9, 5, 1];

/// C++ `bc7f::set_solid` (`basisu_transcoder.cpp`, file `static`): makes `log_blk` an LDR void-extent block of the 8-bit color
/// (each channel replicated to 16 bits: `c | (c << 8)`, truncated to 16 bits like the C++ `(uint16_t)` cast).
pub fn set_solid(log_blk: &mut LogAstcBlock, r: u32, g: u32, b: u32, a: u32) {
    log_blk.solid_color_flag_ldr = true;
    log_blk.solid_color[0] = (r | (r << 8)) as u16;
    log_blk.solid_color[1] = (g | (g << 8)) as u16;
    log_blk.solid_color[2] = (b | (b << 8)) as u16;
    log_blk.solid_color[3] = (a | (a << 8)) as u16;
}

// ------------------------------------------------------------------------------------------------------------------
// Endpoint encoders (basisu_transcoder.cpp)
// ------------------------------------------------------------------------------------------------------------------

/// C++ `bc7f::cem_encode_bc` (`basisu_transcoder.cpp`, file `static`): encodes the endpoint pair `src[0]` (low), `src[1]` (high) as
/// CEM 8 (RGB direct) or 12 (RGBA direct) ISE values into `dst` (6 or 8 values), with blue contraction unless it
/// clamps (or makes no difference); returns true if the weights must be inverted.
///
/// PORTING NOTE: the C++ takes raw pointers; here `dst` must hold at least `get_num_cem_values(cem)` values and `src`
/// at least 2 colors, else nothing is written and false is returned (`debug_assert!`: a caller error; every call in
/// this module passes enough).
#[allow(clippy::indexing_slicing)] // dst / src lengths checked on entry; u8 indices into 256-entry tables
pub fn cem_encode_bc(
    cem: u32,
    dst: &mut [u8],
    src: &[ColorRgba],
    endpoint_ise_range: u32,
    endpoint_to_ise: &[u8; 256],
    endpoint_from_ise: &[u8; 256],
) -> bool {
    debug_assert!((cem == 8) || (cem == 12));
    debug_assert!(endpoint_ise_range < BISE_256_LEVELS); // no point using BC on 256 levels
    if dst.len() < if cem == 12 { 8 } else { 6 } || src.len() < 2 {
        debug_assert!(false, "cem_encode_bc: dst or src too short");
        return false;
    }

    let l = src[0];
    let enc_lb = endpoint_from_ise[endpoint_to_ise[l[2] as usize] as usize] as i32;

    let h = src[1];
    let enc_hb = endpoint_from_ise[endpoint_to_ise[h[2] as usize] as usize] as i32;

    let mut did_clamp = false;
    let mut enc_l = blue_contract_enc(l, &mut did_clamp, enc_lb);
    let mut enc_h = blue_contract_enc(h, &mut did_clamp, enc_hb);

    let mut desired_bc = true;
    if did_clamp {
        desired_bc = false;

        enc_l = l;
        enc_h = h;
    }

    dst[0] = endpoint_to_ise[enc_l[0] as usize];
    dst[1] = endpoint_to_ise[enc_h[0] as usize];
    dst[2] = endpoint_to_ise[enc_l[1] as usize];
    dst[3] = endpoint_to_ise[enc_h[1] as usize];
    dst[4] = endpoint_to_ise[enc_l[2] as usize];
    dst[5] = endpoint_to_ise[enc_h[2] as usize];

    if cem == 12 {
        dst[6] = endpoint_to_ise[enc_l[3] as usize];
        dst[7] = endpoint_to_ise[enc_h[3] as usize];
    }

    let mut rgb_sums = [0u32; 2];
    rgb_sums[0] = endpoint_from_ise[dst[0] as usize] as u32
        + endpoint_from_ise[dst[2] as usize] as u32
        + endpoint_from_ise[dst[4] as usize] as u32;
    rgb_sums[1] = endpoint_from_ise[dst[1] as usize] as u32
        + endpoint_from_ise[dst[3] as usize] as u32
        + endpoint_from_ise[dst[5] as usize] as u32;

    let mut invert_weights = false;

    let actual_bc = rgb_sums[1] < rgb_sums[0];

    if actual_bc != desired_bc {
        if desired_bc && (rgb_sums[0] == rgb_sums[1]) {
            // just disable BC, swapping will make no difference
            dst[0] = endpoint_to_ise[l[0] as usize];
            dst[1] = endpoint_to_ise[h[0] as usize];
            dst[2] = endpoint_to_ise[l[1] as usize];
            dst[3] = endpoint_to_ise[h[1] as usize];
            dst[4] = endpoint_to_ise[l[2] as usize];
            dst[5] = endpoint_to_ise[h[2] as usize];

            // recalc sums
            rgb_sums[0] = endpoint_from_ise[dst[0] as usize] as u32
                + endpoint_from_ise[dst[2] as usize] as u32
                + endpoint_from_ise[dst[4] as usize] as u32;
            rgb_sums[1] = endpoint_from_ise[dst[1] as usize] as u32
                + endpoint_from_ise[dst[3] as usize] as u32
                + endpoint_from_ise[dst[5] as usize] as u32;

            // ensure it's always not BC
            if rgb_sums[1] < rgb_sums[0] {
                invert_weights = true;

                dst.swap(0, 1);
                dst.swap(2, 3);
                dst.swap(4, 5);
                if cem == 12 {
                    dst.swap(6, 7);
                }
            }

            desired_bc = false;
        } else {
            dst.swap(0, 1);
            dst.swap(2, 3);
            dst.swap(4, 5);
            if cem == 12 {
                dst.swap(6, 7);
            }

            // if desired_bc=true there's a double endpoint swap here now, so no inversion
            if !desired_bc {
                invert_weights = true;
            }
        }
    } else if desired_bc {
        invert_weights = true;
    }

    // C++ Debug only (`#if defined(DEBUG)`): make sure BC decode works as expected.
    debug_assert_eq!(used_blue_contraction(cem, dst, endpoint_ise_range), Some(desired_bc));

    invert_weights
}

/// C++ `bc7f::cem_encode_no_bc` (`basisu_transcoder.cpp`, file `static`): encodes the endpoint pair `src[0]`, `src[1]` as CEM 8 / 12
/// ISE values into `dst` without blue contraction (swapping the endpoints if their sums would trigger it); returns
/// true if the weights must be inverted.
///
/// PORTING NOTE: `dst` / `src` lengths as [`cem_encode_bc`].
#[allow(clippy::indexing_slicing)] // dst / src lengths checked on entry; u8 indices into 256-entry tables
pub fn cem_encode_no_bc(
    cem: u32,
    dst: &mut [u8],
    src: &[ColorRgba],
    endpoint_ise_range: u32,
    endpoint_to_ise: &[u8; 256],
    endpoint_from_ise: &[u8; 256],
) -> bool {
    debug_assert!((cem == 8) || (cem == 12));
    if dst.len() < if cem == 12 { 8 } else { 6 } || src.len() < 2 {
        debug_assert!(false, "cem_encode_no_bc: dst or src too short");
        return false;
    }

    let (l, h) = (src[0], src[1]);

    let desired_bc = false;

    dst[0] = endpoint_to_ise[l[0] as usize];
    dst[1] = endpoint_to_ise[h[0] as usize];
    dst[2] = endpoint_to_ise[l[1] as usize];
    dst[3] = endpoint_to_ise[h[1] as usize];
    dst[4] = endpoint_to_ise[l[2] as usize];
    dst[5] = endpoint_to_ise[h[2] as usize];

    if cem == 12 {
        dst[6] = endpoint_to_ise[l[3] as usize];
        dst[7] = endpoint_to_ise[h[3] as usize];
    }

    let rgb_sums = [
        endpoint_from_ise[dst[0] as usize] as u32
            + endpoint_from_ise[dst[2] as usize] as u32
            + endpoint_from_ise[dst[4] as usize] as u32,
        endpoint_from_ise[dst[1] as usize] as u32
            + endpoint_from_ise[dst[3] as usize] as u32
            + endpoint_from_ise[dst[5] as usize] as u32,
    ];

    let mut invert_weights = false;

    let actual_bc = rgb_sums[1] < rgb_sums[0];

    if actual_bc != desired_bc {
        dst.swap(0, 1);
        dst.swap(2, 3);
        dst.swap(4, 5);
        if cem == 12 {
            dst.swap(6, 7);
        }

        invert_weights = true;
    }

    // C++ Debug only (`#if defined(DEBUG)`): make sure BC decode works as expected.
    debug_assert_eq!(used_blue_contraction(cem, dst, endpoint_ise_range), Some(desired_bc));

    invert_weights
}

/// C++ `bc7f::map_astc_block_weights_rgb` (`basisu_transcoder.cpp`, file `static`): for a 4x4 block with 1-3 subsets of one CEM,
/// projects each pixel's RGB onto its subset's decoded endpoint line and quantizes it to the block's weight range
/// (`weights`: 16 ISE symbols, raster order).
///
/// PORTING NOTE: the C++ often passes `log_blk.m_weights` itself as `pWeights` next to `log_blk`; Rust borrowing
/// forbids that alias, so those callers map into a local array and copy it into `log_blk.weights` (same result: this
/// function never reads `log_blk`'s weights). `endpoint_from_ise`: see [`EndpointTab`].
#[allow(clippy::indexing_slicing)] // subset < 4 (2-bit partition values), s < 3, i < 16, value indices u8 / <= 64
pub fn map_astc_block_weights_rgb(
    pixels: &[ColorRgba; 16],
    weights: &mut [u8; 16],
    log_blk: &LogAstcBlock,
    endpoint_from_ise: &[u8; 256],
) {
    let num_subsets = log_blk.num_partitions as u32;
    let cem_index = log_blk.color_endpoint_modes[0] as u32;

    debug_assert!((1..=3).contains(&num_subsets));

    // PORTING NOTE: 4 entries (the C++ has 3): the partition table gives 2-bit values; a 4th entry is never used for
    // valid partitions (< num_subsets <= 3) and keeps the indexing in bounds without a check.
    let mut dr = [0i32; 4];
    let mut dg = [0i32; 4];
    let mut db = [0i32; 4];
    let mut sofs = [0i32; 4];
    let mut f = [0f32; 4];

    let num_vals_per_endpoint = get_num_cem_values(cem_index);
    let total_endpoint_vals = num_vals_per_endpoint * num_subsets;
    debug_assert!(total_endpoint_vals <= MAX_ENDPOINT_VALS);
    // PORTING NOTE: clamped to the array (C++: unchecked; cem_index is 6, 8 or 9 and num_subsets 2 or 3 here).
    let total_endpoint_vals = total_endpoint_vals.min(MAX_ENDPOINT_VALS) as usize;

    let mut dequant_endpoints = [0u8; MAX_ENDPOINT_VALS as usize];
    for i in 0..total_endpoint_vals {
        dequant_endpoints[i] = endpoint_from_ise[log_blk.endpoints[i] as usize];
    }

    for s in 0..num_subsets.min(3) as usize {
        debug_assert_eq!(log_blk.color_endpoint_modes[s] as u32, cem_index);

        let mut de = [[0i32; 2]; 4]; // [comp][endpoint]
        let start = (s * num_vals_per_endpoint as usize).min(MAX_ENDPOINT_VALS as usize);
        // Cannot fail: cem_index is an LDR CEM and the slice holds its values (decode_endpoint zeroes `de` otherwise).
        let _ = decode_endpoint(cem_index, &mut de, &dequant_endpoints[start..]);

        dr[s] = de[0][1] - de[0][0];
        dg[s] = de[1][1] - de[1][0];
        db[s] = de[2][1] - de[2][0];

        f[s] = 64.0f32 / ((dr[s] * dr[s] + dg[s] * dg[s] + db[s] * db[s]) as f32 + 0.000_001_25_f32);

        sofs[s] = -(de[0][0] * dr[s] + de[1][0] * dg[s] + de[2][0] * db[s]);
    }

    let weight_tab = weight_val_to_ise(log_blk.weight_ise_range as u32);

    for i in 0..16u32 {
        let subset = get_precomputed_texel_partition(4, 4, log_blk.partition_id as u32, i & 3, i >> 2, num_subsets)
            .unwrap_or(0) as usize
            & 3;

        let px = pixels[i as usize];

        let mut sel =
            ((px[0] as i32 * dr[subset] + px[1] as i32 * dg[subset] + px[2] as i32 * db[subset] + sofs[subset]) as f32
                * f[subset]
                + 0.5f32) as i32;

        if sel < 0 {
            sel = 0;
        } else if sel > 64 {
            sel = 64;
        }

        weights[i as usize] = weight_tab[sel as usize];
    }
}

// ------------------------------------------------------------------------------------------------------------------
// Latent BC7 -> ASTC transcoders (basisu_transcoder.cpp)
// ------------------------------------------------------------------------------------------------------------------

/// The `[bc7_subset * 2 ..]` endpoint pair of an endpoint array (C++ `&endpoints[bc7_subset * 2]`).
fn pair(endpoints: &[ColorRgba], bc7_subset: usize) -> &[ColorRgba] {
    endpoints.get(bc7_subset * 2..).unwrap_or(&[])
}

/// `&mut log_blk.m_endpoints[ofs]` (C++ pointer arithmetic); empty past the end (never: every offset here is < 18).
fn endpoints_at(log_blk: &mut LogAstcBlock, ofs: usize) -> &mut [u8] {
    log_blk.endpoints.get_mut(ofs..).unwrap_or(&mut [])
}

/// C++ `bc7f::fast_pack_astc_3subsets_body` (`basisu_transcoder.cpp`, file `static`): 3-subset ASTC body for BC7 modes 0 and 2
/// (base+scale, base+offset or RGB direct, 4x4 or exact-infill 4x3 / 3x4 weight grid).
#[allow(clippy::indexing_slicing)] // astc_subset < 3, perm index < 6 (table), table rows < 11, endpoints len 6
pub fn fast_pack_astc_3subsets_body(
    log_blk: &mut LogAstcBlock,
    common_idx: u32,
    endpoints: &[ColorRgba; 6],
    pixels: &[ColorRgba; 16],
) -> bool {
    log_blk.partition_id = G_ASTC_BC7_COMMON_PARTITIONS3[common_idx as usize].m_astc;

    // g_astc_to_bc7_partition_index_perm_tables row (0..5 by table construction)
    let subset_perm_index = G_ASTC_BC7_COMMON_PARTITIONS3[common_idx as usize].m_astc_to_bc7_perm as usize;

    log_blk.num_partitions = 3;

    // first try base+scale, 3x4/4x3 or 4x4
    let mut used_base_scale = true;

    log_blk.color_endpoint_modes[0] = CEM_LDR_RGB_BASE_SCALE as u8;
    log_blk.color_endpoint_modes[1] = CEM_LDR_RGB_BASE_SCALE as u8;
    log_blk.color_endpoint_modes[2] = CEM_LDR_RGB_BASE_SCALE as u8;

    let tab256 = endpoint_tab(BISE_256_LEVELS);

    for pass in 0..2u32 {
        if pass == 0 {
            log_blk.endpoint_ise_range = BISE_32_LEVELS as u8;
            log_blk.weight_ise_range = BISE_8_LEVELS as u8;
        } else {
            log_blk.endpoint_ise_range = BISE_40_LEVELS as u8;
            log_blk.weight_ise_range = BISE_4_LEVELS as u8;
        }

        let endpoint_from_ise = &endpoint_tab(log_blk.endpoint_ise_range as u32).ise_to_val;

        used_base_scale = true;

        for astc_subset in 0..3usize {
            let bc7_subset = G_ASTC_TO_BC7_PARTITION_INDEX_PERM_TABLES[subset_perm_index][astc_subset] as usize;

            let mut src_endpoints = [0u8; 6];
            cem_encode_no_bc(
                CEM_LDR_RGB_DIRECT,
                &mut src_endpoints,
                pair(endpoints, bc7_subset),
                BISE_256_LEVELS,
                &tab256.val_to_ise,
                &tab256.ise_to_val,
            );

            let (mut bc_clamped, mut base_ofs_clamped) = (false, false);

            let range = log_blk.endpoint_ise_range as u32;
            if !convert_endpoints_across_cems_flags(
                CEM_LDR_RGB_DIRECT,
                BISE_256_LEVELS,
                &src_endpoints,
                CEM_LDR_RGB_BASE_SCALE,
                range,
                endpoints_at(log_blk, astc_subset * 4),
                true,
                false,
                true,
                &mut bc_clamped,
                &mut base_ofs_clamped,
            ) {
                used_base_scale = false;
                break;
            }

            let mut l_i = bc7_subset * 2;
            let h_i = bc7_subset * 2 + 1;
            let sum_l = endpoints[l_i][0] as i32 + endpoints[l_i][1] as i32 + endpoints[l_i][2] as i32;
            let sum_h = endpoints[h_i][0] as i32 + endpoints[h_i][1] as i32 + endpoints[h_i][2] as i32;
            if sum_l > sum_h {
                l_i = h_i;
            }
            let pl = endpoints[l_i];

            let mut dequant_endpoints = [0u8; 4];
            for i in 0..4 {
                dequant_endpoints[i] = endpoint_from_ise[log_blk.endpoints[astc_subset * 4 + i] as usize];
            }

            let mut de = [[0i32; 2]; 4]; // [comp][endpoint]
            // Cannot fail: CEM 6 takes 4 values.
            let _ = decode_endpoint(CEM_LDR_RGB_BASE_SCALE, &mut de, &dequant_endpoints);

            let sq = |x: i32| x * x;
            let dist2 = sq(pl[0] as i32 - de[0][0]) + sq(pl[1] as i32 - de[1][0]) + sq(pl[2] as i32 - de[2][0]);
            //if (dist2 > 64 * 3)
            if dist2 > 256 * 3 {
                used_base_scale = false;
                break;
            }
        }

        if !used_base_scale {
            break;
        }

        let mut temp_weights = [0u8; 16];
        // PORTING NOTE: `pass ? log_blk.m_weights : temp_weights`: mapped into a local, then copied (see
        // map_astc_block_weights_rgb).
        map_astc_block_weights_rgb(pixels, &mut temp_weights, log_blk, endpoint_from_ise);
        if pass != 0 {
            *weights16(log_blk) = temp_weights;
        }

        if pass == 0 {
            // Now see if 3x4 or 4x3 is acceptable (exact infill only)
            let grid_res = choose_astc_weight_grid_4x4_block(&temp_weights, 0);

            if grid_res >= AstcWeightGrid2d::Grid4x3 {
                if grid_res == AstcWeightGrid2d::Grid3x4 {
                    log_blk.grid_width = 3;
                    bc7_weights_4x4_to_3x4_avg_u(&temp_weights, weights12(log_blk), 0);
                    break;
                }
                debug_assert_eq!(grid_res, AstcWeightGrid2d::Grid4x3);
                log_blk.grid_height = 3;
                bc7_weights_4x4_to_4x3_avg_u(&temp_weights, weights12(log_blk), 0);
                break;
            }
        }
    } // pass

    if !used_base_scale {
        let mut temp_weights = [0u8; 16];
        let mut used_base_ofs = true;

        // try base+ofs 3x4 or 4x3
        {
            log_blk.color_endpoint_modes[0] = CEM_LDR_RGB_BASE_PLUS_OFFSET as u8;
            log_blk.color_endpoint_modes[1] = CEM_LDR_RGB_BASE_PLUS_OFFSET as u8;
            log_blk.color_endpoint_modes[2] = CEM_LDR_RGB_BASE_PLUS_OFFSET as u8;

            log_blk.endpoint_ise_range = BISE_16_LEVELS as u8;
            log_blk.weight_ise_range = BISE_4_LEVELS as u8;

            let endpoint_from_ise = &endpoint_tab(log_blk.endpoint_ise_range as u32).ise_to_val;

            for astc_subset in 0..3usize {
                let bc7_subset = G_ASTC_TO_BC7_PARTITION_INDEX_PERM_TABLES[subset_perm_index][astc_subset] as usize;

                let mut src_endpoints = [0u8; 6];
                cem_encode_no_bc(
                    CEM_LDR_RGB_DIRECT,
                    &mut src_endpoints,
                    pair(endpoints, bc7_subset),
                    BISE_256_LEVELS,
                    &tab256.val_to_ise,
                    &tab256.ise_to_val,
                );

                let (mut bc_clamped, mut base_ofs_clamped) = (false, false);

                let range = log_blk.endpoint_ise_range as u32;
                if !convert_endpoints_across_cems_flags(
                    CEM_LDR_RGB_DIRECT,
                    BISE_256_LEVELS,
                    &src_endpoints,
                    CEM_LDR_RGB_BASE_PLUS_OFFSET,
                    range,
                    endpoints_at(log_blk, astc_subset * 6),
                    true,
                    true,
                    true,
                    &mut bc_clamped,
                    &mut base_ofs_clamped,
                ) {
                    base_ofs_clamped = true;
                }

                if base_ofs_clamped {
                    used_base_ofs = false;
                    break;
                }
            }

            if used_base_ofs {
                map_astc_block_weights_rgb(pixels, &mut temp_weights, log_blk, endpoint_from_ise);
            }
        }

        if !used_base_ofs {
            // try rgb direct 3x4 or 4x3
            log_blk.color_endpoint_modes[0] = CEM_LDR_RGB_DIRECT as u8;
            log_blk.color_endpoint_modes[1] = CEM_LDR_RGB_DIRECT as u8;
            log_blk.color_endpoint_modes[2] = CEM_LDR_RGB_DIRECT as u8;

            log_blk.endpoint_ise_range = BISE_16_LEVELS as u8;
            log_blk.weight_ise_range = BISE_4_LEVELS as u8;

            let tab = endpoint_tab(log_blk.endpoint_ise_range as u32);
            let (endpoint_to_ise, endpoint_from_ise) = (&tab.val_to_ise, &tab.ise_to_val);

            for astc_subset in 0..3usize {
                let bc7_subset = G_ASTC_TO_BC7_PARTITION_INDEX_PERM_TABLES[subset_perm_index][astc_subset] as usize;

                let range = log_blk.endpoint_ise_range as u32;
                cem_encode_bc(
                    CEM_LDR_RGB_DIRECT,
                    endpoints_at(log_blk, astc_subset * 6),
                    pair(endpoints, bc7_subset),
                    range,
                    endpoint_to_ise,
                    endpoint_from_ise,
                );
            }

            map_astc_block_weights_rgb(pixels, &mut temp_weights, log_blk, endpoint_from_ise);
        }

        // Now see if 3x4 or 4x3 is acceptable (exact infill only)
        let grid_res = choose_astc_weight_grid_4x4_block(&temp_weights, 0);

        if grid_res >= AstcWeightGrid2d::Grid4x3 {
            if grid_res == AstcWeightGrid2d::Grid3x4 {
                log_blk.grid_width = 3;
                bc7_weights_4x4_to_3x4_avg_u(&temp_weights, weights12(log_blk), 0);
            } else {
                debug_assert_eq!(grid_res, AstcWeightGrid2d::Grid4x3);
                log_blk.grid_height = 3;
                bc7_weights_4x4_to_4x3_avg_u(&temp_weights, weights12(log_blk), 0);
            }
        } else {
            // use 4x4
            used_base_ofs = true;

            // try base+ofs
            {
                log_blk.color_endpoint_modes[0] = CEM_LDR_RGB_BASE_PLUS_OFFSET as u8;
                log_blk.color_endpoint_modes[1] = CEM_LDR_RGB_BASE_PLUS_OFFSET as u8;
                log_blk.color_endpoint_modes[2] = CEM_LDR_RGB_BASE_PLUS_OFFSET as u8;

                log_blk.endpoint_ise_range = BISE_12_LEVELS as u8;
                log_blk.weight_ise_range = BISE_4_LEVELS as u8;

                let endpoint_from_ise = &endpoint_tab(log_blk.endpoint_ise_range as u32).ise_to_val;

                for astc_subset in 0..3usize {
                    let bc7_subset = G_ASTC_TO_BC7_PARTITION_INDEX_PERM_TABLES[subset_perm_index][astc_subset] as usize;

                    let mut src_endpoints = [0u8; 6];
                    cem_encode_no_bc(
                        CEM_LDR_RGB_DIRECT,
                        &mut src_endpoints,
                        pair(endpoints, bc7_subset),
                        BISE_256_LEVELS,
                        &tab256.val_to_ise,
                        &tab256.ise_to_val,
                    );

                    let (mut bc_clamped, mut base_ofs_clamped) = (false, false);

                    let range = log_blk.endpoint_ise_range as u32;
                    if !convert_endpoints_across_cems_flags(
                        CEM_LDR_RGB_DIRECT,
                        BISE_256_LEVELS,
                        &src_endpoints,
                        CEM_LDR_RGB_BASE_PLUS_OFFSET,
                        range,
                        endpoints_at(log_blk, astc_subset * 6),
                        true,
                        true,
                        true,
                        &mut bc_clamped,
                        &mut base_ofs_clamped,
                    ) {
                        base_ofs_clamped = true;
                    }

                    if base_ofs_clamped {
                        used_base_ofs = false;
                        break;
                    }
                }

                if used_base_ofs {
                    let mut w = [0u8; 16];
                    map_astc_block_weights_rgb(pixels, &mut w, log_blk, endpoint_from_ise);
                    *weights16(log_blk) = w;
                }
            }

            if !used_base_ofs {
                log_blk.color_endpoint_modes[0] = CEM_LDR_RGB_DIRECT as u8;
                log_blk.color_endpoint_modes[1] = CEM_LDR_RGB_DIRECT as u8;
                log_blk.color_endpoint_modes[2] = CEM_LDR_RGB_DIRECT as u8;

                log_blk.endpoint_ise_range = BISE_12_LEVELS as u8;
                log_blk.weight_ise_range = BISE_4_LEVELS as u8;

                let tab = endpoint_tab(log_blk.endpoint_ise_range as u32);
                let (endpoint_to_ise, endpoint_from_ise) = (&tab.val_to_ise, &tab.ise_to_val);

                for astc_subset in 0..3usize {
                    let bc7_subset = G_ASTC_TO_BC7_PARTITION_INDEX_PERM_TABLES[subset_perm_index][astc_subset] as usize;

                    let range = log_blk.endpoint_ise_range as u32;
                    cem_encode_bc(
                        CEM_LDR_RGB_DIRECT,
                        endpoints_at(log_blk, astc_subset * 6),
                        pair(endpoints, bc7_subset),
                        range,
                        endpoint_to_ise,
                        endpoint_from_ise,
                    );
                }

                let mut w = [0u8; 16];
                map_astc_block_weights_rgb(pixels, &mut w, log_blk, endpoint_from_ise);
                *weights16(log_blk) = w;
            }
        }
    }

    true
}

/// C++ `bc7f::fast_pack_astc_3subsets` (`basisu_transcoder.cpp`, file `static`): BC7 mode 0 / 2 (3 subsets) -> a 3-subset ASTC block
/// (base+scale, base+offset or RGB direct, 4x4 or exact-infill 4x3 / 3x4 weight grid). `pixels` may be `None` (the
/// BC7 block is unpacked only after confirming the partition pattern is mappable). Returns false (with
/// `log_blk.error_flag`) if the BC7 pattern has no ASTC equivalent.
#[allow(clippy::indexing_slicing)] // e < 6, c < 4, p < 6, table rows < 11
pub fn fast_pack_astc_3subsets(
    mode: u32,
    log_blk: &mut LogAstcBlock,
    bc7_block: &Bc7Block,
    pixels: Option<&[ColorRgba; 16]>,
) -> bool {
    const ENDPOINTS: usize = 6;
    const COMPS: usize = 3;
    let endpoint_bits: u32 = if mode == 0 { 4 } else { 5 };
    let pbits_n: u32 = if mode == 0 { 6 } else { 0 };

    let mut bit_offset = mode + 1;
    let buf = bc7_block;

    let part = read_bits32(buf, &mut bit_offset, if mode == 0 { 4 } else { 6 });

    let mut r = 0u32;
    while r < TOTAL_ASTC_BC7_COMMON_PARTITIONS3 {
        if G_ASTC_BC7_COMMON_PARTITIONS3[r as usize].m_bc7 as u32 == part {
            break;
        }
        r += 1;
    }

    if r == TOTAL_ASTC_BC7_COMMON_PARTITIONS3 {
        log_blk.error_flag = true;
        return false;
    }

    let mut block_texels = [[0u8; 4]; 16];
    let px = if let Some(p) = pixels {
        p
    } else {
        if !unpack_bc7(bc7_block, &mut block_texels) {
            return false;
        }
        &block_texels
    };

    // PORTING NOTE: zero-initialized (the C++ leaves alpha, never read before it is set to 255, uninitialized).
    let mut endpoints = [[0u8; 4]; ENDPOINTS];
    for c in 0..COMPS {
        for e in 0..ENDPOINTS {
            endpoints[e][c] = read_bits32(buf, &mut bit_offset, endpoint_bits) as u8;
        }
    }

    let mut pbits = [0u32; 6];
    for p in 0..pbits_n as usize {
        pbits[p] = read_bits32(buf, &mut bit_offset, 1);
    }

    for e in 0..ENDPOINTS {
        for c in 0..4 {
            endpoints[e][c] = if c == 3 {
                255
            } else if pbits_n != 0 {
                bc7_dequant_pbit(endpoints[e][c] as u32, pbits[e], endpoint_bits) as u8
            } else {
                bc7_dequant(endpoints[e][c] as u32, endpoint_bits) as u8
            };
        }
    }

    fast_pack_astc_3subsets_body(log_blk, r, &endpoints, px)
}

/// C++ `bc7f::fast_pack_astc_2subsets_body` (`basisu_transcoder.cpp`, file `static`): 2-subset RGB ASTC body for BC7 modes 1 and 3
/// (exact-infill RGB direct 4x3 / 3x4, else base+offset or RGB direct 4x4).
#[allow(clippy::indexing_slicing)] // common_idx < 30 (table), endpoints len 4
pub fn fast_pack_astc_2subsets_body(
    mode: u32,
    log_blk: &mut LogAstcBlock,
    common_idx: u32,
    endpoints: &[ColorRgba; 4],
    pixels: &[ColorRgba; 16],
) -> bool {
    let weight_bits: u32 = if mode == 1 { 3 } else { 2 };
    log_blk.partition_id = G_ASTC_BC7_COMMON_PARTITIONS2[common_idx as usize].m_astc;
    let invert_subsets_flag = G_ASTC_BC7_COMMON_PARTITIONS2[common_idx as usize].m_invert;

    log_blk.num_partitions = 2;

    log_blk.color_endpoint_modes[0] = CEM_LDR_RGB_DIRECT as u8;
    log_blk.color_endpoint_modes[1] = CEM_LDR_RGB_DIRECT as u8;

    {
        if weight_bits == 2 {
            log_blk.endpoint_ise_range = BISE_64_LEVELS as u8;
            log_blk.weight_ise_range = BISE_4_LEVELS as u8;
        } else {
            log_blk.endpoint_ise_range = BISE_32_LEVELS as u8;
            log_blk.weight_ise_range = BISE_8_LEVELS as u8;
        }

        let range = log_blk.endpoint_ise_range as u32;
        let tab = endpoint_tab(range);
        let (endpoint_to_ise, endpoint_from_ise) = (&tab.val_to_ise, &tab.ise_to_val);

        cem_encode_bc(
            CEM_LDR_RGB_DIRECT,
            endpoints_at(log_blk, 0),
            &endpoints[0..],
            range,
            endpoint_to_ise,
            endpoint_from_ise,
        );
        cem_encode_bc(
            CEM_LDR_RGB_DIRECT,
            endpoints_at(log_blk, 6),
            &endpoints[2..],
            range,
            endpoint_to_ise,
            endpoint_from_ise,
        );

        if invert_subsets_flag {
            for i in 0..6 {
                log_blk.endpoints.swap(i, i + 6);
            }
        }

        let mut temp_weights = [0u8; 16];
        map_astc_block_weights_rgb(pixels, &mut temp_weights, log_blk, endpoint_from_ise);

        let grid_res = choose_astc_weight_grid_4x4_block(&temp_weights, 0);

        if grid_res >= AstcWeightGrid2d::Grid4x3 {
            if grid_res == AstcWeightGrid2d::Grid3x4 {
                log_blk.grid_width = 3;
                bc7_weights_4x4_to_3x4_avg_u(&temp_weights, weights12(log_blk), 0);
            } else {
                debug_assert_eq!(grid_res, AstcWeightGrid2d::Grid4x3);
                log_blk.grid_height = 3;
                bc7_weights_4x4_to_4x3_avg_u(&temp_weights, weights12(log_blk), 0);
            }

            return true;
        }
    }

    // rgb direct
    if weight_bits == 2 {
        log_blk.endpoint_ise_range = BISE_40_LEVELS as u8;
        log_blk.weight_ise_range = BISE_4_LEVELS as u8;
    } else {
        log_blk.endpoint_ise_range = BISE_32_LEVELS as u8;
        log_blk.weight_ise_range = BISE_5_LEVELS as u8;
    }

    let range = log_blk.endpoint_ise_range as u32;
    let tab = endpoint_tab(range);
    let (endpoint_to_ise, endpoint_from_ise) = (&tab.val_to_ise, &tab.ise_to_val);
    let tab256 = endpoint_tab(BISE_256_LEVELS);

    // try base+ofs
    let mut use_base_ofs = true;

    {
        for astc_subset in 0..2usize {
            let bc7_subset = astc_subset;

            let mut src_endpoints = [0u8; 6];
            cem_encode_no_bc(
                CEM_LDR_RGB_DIRECT,
                &mut src_endpoints,
                pair(endpoints, bc7_subset),
                BISE_256_LEVELS,
                &tab256.val_to_ise,
                &tab256.ise_to_val,
            );

            let (mut bc_clamped, mut base_ofs_clamped) = (false, false);

            if !convert_endpoints_across_cems_flags(
                CEM_LDR_RGB_DIRECT,
                BISE_256_LEVELS,
                &src_endpoints,
                CEM_LDR_RGB_BASE_PLUS_OFFSET,
                range,
                endpoints_at(log_blk, astc_subset * 6),
                true,
                true,
                true,
                &mut bc_clamped,
                &mut base_ofs_clamped,
            ) {
                base_ofs_clamped = true;
            }

            if base_ofs_clamped {
                use_base_ofs = false;
                break;
            }
        }

        if use_base_ofs {
            log_blk.color_endpoint_modes[0] = CEM_LDR_RGB_BASE_PLUS_OFFSET as u8;
            log_blk.color_endpoint_modes[1] = CEM_LDR_RGB_BASE_PLUS_OFFSET as u8;
        }
    }

    if !use_base_ofs {
        debug_assert_eq!(log_blk.color_endpoint_modes[0] as u32, CEM_LDR_RGB_DIRECT);
        debug_assert_eq!(log_blk.color_endpoint_modes[1] as u32, CEM_LDR_RGB_DIRECT);

        cem_encode_bc(
            CEM_LDR_RGB_DIRECT,
            endpoints_at(log_blk, 0),
            &endpoints[0..],
            range,
            endpoint_to_ise,
            endpoint_from_ise,
        );
        cem_encode_bc(
            CEM_LDR_RGB_DIRECT,
            endpoints_at(log_blk, 6),
            &endpoints[2..],
            range,
            endpoint_to_ise,
            endpoint_from_ise,
        );
    }

    if invert_subsets_flag {
        for i in 0..6 {
            log_blk.endpoints.swap(i, i + 6);
        }
    }

    let mut w = [0u8; 16];
    map_astc_block_weights_rgb(pixels, &mut w, log_blk, endpoint_from_ise);
    *weights16(log_blk) = w;

    true
}

/// C++ `bc7f::fast_pack_astc_2subsets` (`basisu_transcoder.cpp`, file `static`): BC7 mode 1 / 3 (2 subsets, RGB) -> a 2-subset ASTC
/// block (exact-infill RGB direct 4x3 / 3x4, else base+offset or RGB direct 4x4). `pixels` may be `None` (the BC7
/// block is unpacked only after confirming the partition pattern is mappable). Returns false (with
/// `log_blk.error_flag`) if the BC7 pattern has no ASTC equivalent.
#[allow(clippy::indexing_slicing)] // e < 4, c < 4, p < 4, part < 53 (checked), r in 0..30 (table)
pub fn fast_pack_astc_2subsets(
    mode: u32,
    log_blk: &mut LogAstcBlock,
    bc7_block: &Bc7Block,
    pixels: Option<&[ColorRgba; 16]>,
) -> bool {
    // 2 subsets
    const ENDPOINTS: usize = 4;
    let comps: usize = if mode == 7 { 4 } else { 3 };
    let endpoint_bits: u32 = if mode == 7 {
        5
    } else if mode == 1 {
        6
    } else {
        7
    };
    let pbits_n: u32 = if mode == 1 { 2 } else { 4 };
    let shared_pbits: bool = mode == 1;

    let mut bit_offset = mode + 1;
    let buf = bc7_block;

    let part = read_bits32(buf, &mut bit_offset, 6);

    if part >= 53 {
        log_blk.error_flag = true;
        return false;
    }

    let r = S_BC7_2SUBSETS_TO_COMMON_PATTERN[part as usize] as i32;
    if r < 0 {
        log_blk.error_flag = true;
        return false;
    }

    debug_assert_eq!(G_ASTC_BC7_COMMON_PARTITIONS2[r as usize].m_bc7 as u32, part);

    let mut block_texels = [[0u8; 4]; 16];
    let px = if let Some(p) = pixels {
        p
    } else {
        if !unpack_bc7(bc7_block, &mut block_texels) {
            return false;
        }
        &block_texels
    };

    // PORTING NOTE: zero-initialized (the C++ leaves alpha, never read, uninitialized).
    let mut endpoints = [[0u8; 4]; ENDPOINTS];
    for c in 0..comps {
        for e in 0..ENDPOINTS {
            endpoints[e][c] = read_bits32(buf, &mut bit_offset, endpoint_bits) as u8;
        }
    }

    let mut pbits = [0u32; 4];
    for p in 0..pbits_n as usize {
        pbits[p] = read_bits32(buf, &mut bit_offset, 1);
    }

    for e in 0..ENDPOINTS {
        for c in 0..4 {
            endpoints[e][c] = if c == (if mode == 7 { 4 } else { 3 }) {
                255
            } else {
                bc7_dequant_pbit(endpoints[e][c] as u32, pbits[if shared_pbits { e >> 1 } else { e }], endpoint_bits)
                    as u8
            };
        }
    }

    fast_pack_astc_2subsets_body(mode, log_blk, r as u32, &endpoints, px)
}

/// C++ `bc7f::fast_pack_astc_mode7_body` (`basisu_transcoder.cpp`, file `static`): BC7 mode 7 (2 subsets, RGBA) -> 2-subset ASTC
/// block using blue-contraction endpoint encoding and `SpanV2` dequantized weight/grid selection.
#[allow(clippy::indexing_slicing)] // common_idx < 30 (table), s < 2, c < 4, i < 16
pub fn fast_pack_astc_mode7_body(
    log_blk: &mut LogAstcBlock,
    common_idx: u32,
    endpoints: &[ColorRgba; 4],
    weights: &[u8; 16],
) {
    const WEIGHT_MASK: u32 = 3;

    log_blk.partition_id = G_ASTC_BC7_COMMON_PARTITIONS2[common_idx as usize].m_astc;
    let invert_subsets_flag = G_ASTC_BC7_COMMON_PARTITIONS2[common_idx as usize].m_invert;

    log_blk.num_partitions = 2;
    log_blk.color_endpoint_modes[0] = 12;
    log_blk.color_endpoint_modes[1] = 12;
    log_blk.weight_ise_range = BISE_4_LEVELS as u8;

    let mut use_4x4_2subsets_flag = false;

    {
        log_blk.endpoint_ise_range = BISE_24_LEVELS as u8;

        let range = log_blk.endpoint_ise_range as u32;
        let tab = endpoint_tab(range);
        let (endpoint_to_ise, endpoint_from_ise) = (&tab.val_to_ise, &tab.ise_to_val);

        let mut invw = [0u32; 2];
        invw[0] = if cem_encode_bc(
            12,
            endpoints_at(log_blk, 0),
            &endpoints[0..],
            range,
            endpoint_to_ise,
            endpoint_from_ise,
        ) {
            WEIGHT_MASK
        } else {
            0
        };
        invw[1] = if cem_encode_bc(
            12,
            endpoints_at(log_blk, 8),
            &endpoints[2..],
            range,
            endpoint_to_ise,
            endpoint_from_ise,
        ) {
            WEIGHT_MASK
        } else {
            0
        };

        if invert_subsets_flag {
            for i in 0..8 {
                log_blk.endpoints.swap(i, i + 8);
            }
            invw.swap(0, 1);
        }

        let mut temp_weights = [0u8; 16];
        for i in 0..16u32 {
            let bc7_w = weights[i as usize] as u32;
            let subset =
                get_precomputed_texel_partition(4, 4, log_blk.partition_id as u32, i & 3, i >> 2, 2).unwrap_or(0);
            temp_weights[i as usize] = (bc7_w ^ invw.get(subset as usize).copied().unwrap_or(0)) as u8;
        }

        let (mut s34, mut m34, mut s43, mut m43) = (0u32, 0u32, 0u32, 0u32);
        eval_block2_deq_lut(&temp_weights, &mut s34, &mut m34, &mut s43, &mut m43);
        let (mut span2_avg, mut max_c) = (0u32, 0u32);
        for s in 0..2usize {
            let mut s2 = 0u32;
            for c in 0..4usize {
                let d = (endpoints[s * 2 + 1][c] as i32 - endpoints[s * 2][c] as i32).unsigned_abs();
                s2 += d * d;
                if d > max_c {
                    max_c = d;
                }
            }
            span2_avg += s2;
        }
        span2_avg >>= 1;
        let d34 = (span2_avg * s34) >> 12;
        let d43 = (span2_avg * s43) >> 12;
        let pk34 = (max_c * m34) >> 6;
        let pk43 = (max_c * m43) >> 6;
        let ok34 = (d34 <= 380) && (pk34 <= 4);
        let ok43 = (d43 <= 380) && (pk43 <= 4);

        let mut grid_choice = 0i32;
        if ok34 && ok43 {
            grid_choice = if d43 <= d34 { 2 } else { 1 };
        } else if ok43 {
            grid_choice = 2;
        } else if ok34 {
            grid_choice = 1;
        }

        if grid_choice == 1 {
            log_blk.grid_width = 3;
            bc7_weights_4x4_to_3x4_avg_u(&temp_weights, weights12(log_blk), 0);
        } else if grid_choice == 2 {
            log_blk.grid_height = 3;
            bc7_weights_4x4_to_4x3_avg_u(&temp_weights, weights12(log_blk), 0);
        } else {
            use_4x4_2subsets_flag = true;
        }
    }

    if use_4x4_2subsets_flag {
        log_blk.endpoint_ise_range = BISE_16_LEVELS as u8;

        let range = log_blk.endpoint_ise_range as u32;
        let tab = endpoint_tab(range);
        let (endpoint_to_ise, endpoint_from_ise) = (&tab.val_to_ise, &tab.ise_to_val);

        let mut invw = [0u32; 2];
        invw[0] = if cem_encode_bc(
            12,
            endpoints_at(log_blk, 0),
            &endpoints[0..],
            range,
            endpoint_to_ise,
            endpoint_from_ise,
        ) {
            WEIGHT_MASK
        } else {
            0
        };
        invw[1] = if cem_encode_bc(
            12,
            endpoints_at(log_blk, 8),
            &endpoints[2..],
            range,
            endpoint_to_ise,
            endpoint_from_ise,
        ) {
            WEIGHT_MASK
        } else {
            0
        };

        if invert_subsets_flag {
            for i in 0..8 {
                log_blk.endpoints.swap(i, i + 8);
            }
            invw.swap(0, 1);
        }

        for i in 0..16u32 {
            let bc7_w = weights[i as usize] as u32;
            let subset =
                get_precomputed_texel_partition(4, 4, log_blk.partition_id as u32, i & 3, i >> 2, 2).unwrap_or(0);
            log_blk.weights[i as usize] = (bc7_w ^ invw.get(subset as usize).copied().unwrap_or(0)) as u8;
        }
    }
}

/// C++ `bc7f::bc7_dual_plane_is_solid` (`basisu_transcoder.cpp`, file `static`): true if all 16 primary weights are equal AND all 16
/// secondary weights are equal.
#[must_use]
pub fn bc7_dual_plane_is_solid(weights: &[u8; 16], a_weights: &[u8; 16]) -> bool {
    let w0 = weights[0];
    let aw0 = a_weights[0];
    weights.iter().all(|&v| v == w0) && a_weights.iter().all(|&v| v == aw0)
}

/// C++ `bc7f::bc7_dual_plane_solid_color` (`basisu_transcoder.cpp`, file `static`): computes the decoded solid RGBA color of a
/// constant-weight Mode 4 / 5 block from its dequantized (pre-rotation) endpoints, rotation, and weight values.
#[must_use]
#[allow(clippy::indexing_slicing)] // c < 3, cr in 0..=3
pub fn bc7_dual_plane_solid_color(
    dequant_endpoints: &[ColorRgba; 2],
    comp_rot: u32,
    w0: u32,
    aw0: u32,
    weight_bits: &[u32; 2],
) -> ColorRgba {
    let mut solid_color = [0u8; 4];
    for c in 0..3 {
        solid_color[c] =
            bc7_interp(dequant_endpoints[0][c] as u32, dequant_endpoints[1][c] as u32, w0, weight_bits[0]) as u8;
    }
    solid_color[3] =
        bc7_interp(dequant_endpoints[0][3] as u32, dequant_endpoints[1][3] as u32, aw0, weight_bits[1]) as u8;
    if comp_rot >= 1 {
        let cr = (comp_rot as usize - 1) & 3;
        solid_color.swap(3, cr);
    }
    solid_color
}

/// C++ `bc7f::fast_pack_astc_mode4_5_body` (`basisu_transcoder.cpp`, file `static`): BC7 mode 4 / 5 dual-plane transcode body
/// (solid void-extent fast path, constant-CCS single-plane fast path, `SpanV2` 3x4/4x3 grid selection, Mode 5 4x4 blue
/// contraction, and Mode 4 4x4 analytical Q4/Q5/Q6 weight-quantization selector).
#[allow(clippy::indexing_slicing)] // c < nc <= 4, w < 16 / 12, invw < 2, best_q < 3, weight indices masked
pub fn fast_pack_astc_mode4_5_body(
    mode: u32,
    log_blk: &mut LogAstcBlock,
    comp_rot: u32,
    index_mode: u32,
    endpoints: &mut [ColorRgba; 2],
    weights: &[u8; 16],
    a_weights: &[u8; 16],
) {
    const WEIGHT_BITS: u32 = 2;
    let a_weight_bits: u32 = if mode == 4 { 3 } else { 2 };
    let weight_bits: [u32; 2] = [
        if index_mode != 0 { a_weight_bits } else { WEIGHT_BITS },
        if index_mode != 0 { WEIGHT_BITS } else { a_weight_bits },
    ];

    if bc7_dual_plane_is_solid(weights, a_weights) {
        let solid_color =
            bc7_dual_plane_solid_color(endpoints, comp_rot, weights[0] as u32, a_weights[0] as u32, &weight_bits);
        set_solid(log_blk, solid_color[0] as u32, solid_color[1] as u32, solid_color[2] as u32, solid_color[3] as u32);
        return;
    }

    if comp_rot >= 1 {
        let cr = (comp_rot as usize - 1) & 3;
        endpoints[0].swap(3, cr);
        endpoints[1].swap(3, cr);
    }

    let ccs = comp_rot.wrapping_sub(1) & 3;
    let opaque_alpha = (endpoints[0][3] == 255) && (endpoints[1][3] == 255);
    let nc: u32 = if opaque_alpha { 3 } else { 4 };
    let cem: u32 = if opaque_alpha { 8 } else { 12 };
    let uses_3bit_weights = (weight_bits[0] == 3) || (weight_bits[1] == 3);

    // If the separate dual-plane channel is constant, emit a single-plane block instead of wasting half the bit budget.
    if endpoints[0][ccs as usize] == endpoints[1][ccs as usize] {
        let sp_ep_rng = if !opaque_alpha && (weight_bits[0] == 3) { BISE_192_LEVELS } else { BISE_256_LEVELS };
        log_blk.num_partitions = 1;
        log_blk.dual_plane = false;
        log_blk.color_endpoint_modes[0] = cem as u8;
        log_blk.endpoint_ise_range = sp_ep_rng as u8;
        log_blk.weight_ise_range = (if weight_bits[0] == 3 { BISE_8_LEVELS } else { BISE_4_LEVELS }) as u8;

        let etab = endpoint_tab(sp_ep_rng);
        let invw = if sp_ep_rng < BISE_256_LEVELS {
            cem_encode_bc(cem, endpoints_at(log_blk, 0), endpoints, sp_ep_rng, &etab.val_to_ise, &etab.ise_to_val)
        } else {
            cem_encode_no_bc(cem, endpoints_at(log_blk, 0), endpoints, sp_ep_rng, &etab.val_to_ise, &etab.ise_to_val)
        };
        let wmask = ((1u32 << weight_bits[0]) - 1) as u8;
        for w in 0..16usize {
            log_blk.weights[w] = if invw { weights[w] ^ wmask } else { weights[w] };
        }
        return;
    }

    log_blk.num_partitions = 1;
    log_blk.dual_plane = true;
    log_blk.color_component_selector = ccs as u8;
    log_blk.color_endpoint_modes[0] = cem as u8;

    let (mut span2_p0, mut span2_p1, mut max_c0, mut max_c1) = (0u32, 0u32, 0u32, 0u32);
    for c in 0..nc as usize {
        let d = (endpoints[1][c] as i32 - endpoints[0][c] as i32).unsigned_abs();
        if c as u32 == ccs {
            span2_p1 += d * d;
            if d > max_c1 {
                max_c1 = d;
            }
        } else {
            span2_p0 += d * d;
            if d > max_c0 {
                max_c0 = d;
            }
        }
    }

    let (mut s0_34, mut m0_34, mut s0_43, mut m0_43) = (0u32, 0u32, 0u32, 0u32);
    let (mut s1_34, mut m1_34, mut s1_43, mut m1_43) = (0u32, 0u32, 0u32, 0u32);
    if weight_bits[0] == 2 {
        eval_block2_deq_lut(weights, &mut s0_34, &mut m0_34, &mut s0_43, &mut m0_43);
    } else {
        eval_block_deq64(weights, &S_ASTC_W3_64, &mut s0_34, &mut m0_34, &mut s0_43, &mut m0_43);
    }
    if weight_bits[1] == 2 {
        eval_block2_deq_lut(a_weights, &mut s1_34, &mut m1_34, &mut s1_43, &mut m1_43);
    } else {
        eval_block_deq64(a_weights, &S_ASTC_W3_64, &mut s1_34, &mut m1_34, &mut s1_43, &mut m1_43);
    }

    let d34 = (span2_p0 * s0_34 + span2_p1 * s1_34) >> 12;
    let d43 = (span2_p0 * s0_43 + span2_p1 * s1_43) >> 12;
    let pk34 = ((max_c0 * m0_34) >> 6).max((max_c1 * m1_34) >> 6);
    let pk43 = ((max_c0 * m0_43) >> 6).max((max_c1 * m1_43) >> 6);

    let mut grid_choice = 0i32;
    if uses_3bit_weights {
        let ok34 = ((s0_34 + s1_34) == 0) || ((d34 <= 32) && (pk34 <= 4));
        let ok43 = ((s0_43 + s1_43) == 0) || ((d43 <= 32) && (pk43 <= 4));
        if ok34 && ok43 {
            grid_choice = if d34 <= d43 { 1 } else { 2 };
        } else if ok34 {
            grid_choice = 1;
        } else if ok43 {
            grid_choice = 2;
        }
    } else {
        let budget: u32 = if opaque_alpha { 4 } else { 90 };
        let ok34 = (d34 <= budget) && (pk34 <= 4);
        let ok43 = (d43 <= budget) && (pk43 <= 4);
        if ok34 && ok43 {
            grid_choice = if d34 <= d43 { 1 } else { 2 };
        } else if ok34 {
            grid_choice = 1;
        } else if ok43 {
            grid_choice = 2;
        }
    }

    let tabs = astc_transcode_tables();

    if grid_choice != 0 {
        let mut weights0 = [0u8; 12];
        let mut weights1 = [0u8; 12];
        if grid_choice == 1 {
            log_blk.grid_width = 3;
            bc7_weights_4x4_to_3x4_avg_u(weights, &mut weights0, 0);
            bc7_weights_4x4_to_3x4_avg_u(a_weights, &mut weights1, 0);
        } else {
            log_blk.grid_height = 3;
            bc7_weights_4x4_to_4x3_avg_u(weights, &mut weights0, 0);
            bc7_weights_4x4_to_4x3_avg_u(a_weights, &mut weights1, 0);
        }

        if opaque_alpha {
            log_blk.endpoint_ise_range = (if uses_3bit_weights { BISE_64_LEVELS } else { BISE_256_LEVELS }) as u8;
            log_blk.weight_ise_range = (if uses_3bit_weights { BISE_8_LEVELS } else { BISE_4_LEVELS }) as u8;
        } else {
            log_blk.endpoint_ise_range = (if uses_3bit_weights { BISE_48_LEVELS } else { BISE_192_LEVELS }) as u8;
            log_blk.weight_ise_range = (if uses_3bit_weights { BISE_6_LEVELS } else { BISE_4_LEVELS }) as u8;
        }

        let range = log_blk.endpoint_ise_range as u32;
        let etab = endpoint_tab(range);
        let wtab = weight_val_to_ise(log_blk.weight_ise_range as u32);
        let invw = if range < BISE_256_LEVELS {
            cem_encode_bc(cem, endpoints_at(log_blk, 0), endpoints, range, &etab.val_to_ise, &etab.ise_to_val)
        } else {
            cem_encode_no_bc(cem, endpoints_at(log_blk, 0), endpoints, range, &etab.val_to_ise, &etab.ise_to_val)
        };

        let w0_max = (1i32 << weight_bits[0]) - 1;
        let w0_half = w0_max >> 1;
        let w1_max = (1i32 << weight_bits[1]) - 1;
        let w1_half = w1_max >> 1;

        for w in 0..12usize {
            let mut w0 = (weights0[w] as i32 * 64 + w0_half) / w0_max;
            let mut w1 = (weights1[w] as i32 * 64 + w1_half) / w1_max;
            if invw {
                w0 = 64 - w0;
                w1 = 64 - w1;
            }
            // w0, w1 in 0..=64: the weights are < 2^weight_bits
            log_blk.weights[w * 2] = wtab[w0 as usize];
            log_blk.weights[w * 2 + 1] = wtab[w1 as usize];
        }
    } else if !uses_3bit_weights {
        log_blk.endpoint_ise_range = (if opaque_alpha { BISE_160_LEVELS } else { BISE_48_LEVELS }) as u8;
        log_blk.weight_ise_range = BISE_4_LEVELS as u8;

        let range = log_blk.endpoint_ise_range as u32;
        let etab = endpoint_tab(range);
        let invw = usize::from(cem_encode_bc(
            cem,
            endpoints_at(log_blk, 0),
            endpoints,
            range,
            &etab.val_to_ise,
            &etab.ise_to_val,
        ));
        let map = &tabs.w2_to_q4_ise[invw];
        for w in 0..16usize {
            log_blk.weights[w * 2] = map[(weights[w] & 3) as usize];
            log_blk.weights[w * 2 + 1] = map[(a_weights[w] & 3) as usize];
        }
    } else {
        const S_EP_C8: [u8; 3] = [BISE_160_LEVELS as u8, BISE_48_LEVELS as u8, BISE_16_LEVELS as u8];
        const S_EP_C12: [u8; 3] = [BISE_48_LEVELS as u8, BISE_16_LEVELS as u8, BISE_8_LEVELS as u8];
        const S_W_RNGS: [u8; 3] = [BISE_4_LEVELS as u8, BISE_5_LEVELS as u8, BISE_6_LEVELS as u8];

        let best_q = select_mode4_q_analytical(endpoints, weights, a_weights, index_mode, ccs, opaque_alpha) as usize;

        log_blk.endpoint_ise_range = if opaque_alpha { S_EP_C8[best_q] } else { S_EP_C12[best_q] };
        log_blk.weight_ise_range = S_W_RNGS[best_q];

        let range = log_blk.endpoint_ise_range as u32;
        let etab = endpoint_tab(range);
        let invw = usize::from(cem_encode_bc(
            cem,
            endpoints_at(log_blk, 0),
            endpoints,
            range,
            &etab.val_to_ise,
            &etab.ise_to_val,
        ));

        let (p_map0, p_map1): (&[u8], &[u8]) = if best_q == 0 {
            (
                if weight_bits[0] == 3 { &tabs.w3_to_q4_ise[invw][..] } else { &tabs.w2_to_q4_ise[invw][..] },
                if weight_bits[1] == 3 { &tabs.w3_to_q4_ise[invw][..] } else { &tabs.w2_to_q4_ise[invw][..] },
            )
        } else if best_q == 1 {
            (
                if weight_bits[0] == 3 { &tabs.w3_to_q5_ise[invw][..] } else { &tabs.w2_to_q5_ise[invw][..] },
                if weight_bits[1] == 3 { &tabs.w3_to_q5_ise[invw][..] } else { &tabs.w2_to_q5_ise[invw][..] },
            )
        } else {
            (
                if weight_bits[0] == 3 { &tabs.w3_to_q6_ise[invw][..] } else { &tabs.w2_to_q6_ise[invw][..] },
                if weight_bits[1] == 3 { &tabs.w3_to_q6_ise[invw][..] } else { &tabs.w2_to_q6_ise[invw][..] },
            )
        };

        let mask0: u8 = if weight_bits[0] == 3 { 7 } else { 3 };
        let mask1: u8 = if weight_bits[1] == 3 { 7 } else { 3 };
        for w in 0..16usize {
            log_blk.weights[w * 2] = p_map0[(weights[w] & mask0) as usize];
            log_blk.weights[w * 2 + 1] = p_map1[(a_weights[w] & mask1) as usize];
        }
    }
}

/// C++ `bc7f::fast_pack_astc(const basist::bc7_block& phys_bc7_block, astc_helpers::log_astc_block& log_blk,
/// const color_rgba* pPixels)` (`basisu_transcoder.cpp`): the latent BC7 -> logical ASTC LDR 4x4 transcode of one block. `pixels`
/// (the block's texels) may be `None`; the 2- and 3-subset modes then decode the BC7 block to get them (only after
/// checking partition mappability).
///
/// WARNING (C++ `basisu_transcoder.cpp`): Whenever `fast_pack_astc` (or `fast_pack_astc_2subsets` / `fast_pack_astc_3subsets`)
/// returns `true`, EVERY emitted logical ASTC block MUST be a valid XUASTC LDR 4x4 block accepted by
/// `ldr_astc_block_encode_image_fast_4x4()`: valid for physical ASTC 4x4 packing (`pack_astc_block` / `unpack_block`),
/// valid for `is_block_xuastc_ldr()` and `g_encoder_trial_modes[0]` with maximal `endpoint_ise_range`, AND obeying the
/// `grid_size == 1` bucket constraint (`grid_w >= 3 && grid_h >= 3`, i.e., 4x4, 3x4, 4x3, or 3x3).
///
/// Returns false if the block can't be mapped losslessly: an invalid BC7 block (first byte 0, `log_blk.error_flag`),
/// a mode 0-3 / 7 partition pattern ASTC 4x4 lacks (`log_blk.error_flag`), or a mode 0-3 block that doesn't decode
/// (only possible with `pixels` = `None`). [`fast_pack_astc_from_bc7_log`] then re-encodes the texels.
#[allow(clippy::indexing_slicing)] // e < 4 / 2, c < 4, i / w < 16, part < 53 (checked), anchor table 64 entries
pub fn fast_pack_astc_from_bc7_log_with_pixels(
    phys_bc7_block: &Bc7Block,
    log_blk: &mut LogAstcBlock,
    pixels: Option<&[ColorRgba; 16]>,
) -> bool {
    log_blk.clear();
    log_blk.grid_width = 4;
    log_blk.grid_height = 4;

    let mode = determine_bc7_mode(phys_bc7_block);

    match mode {
        7 => {
            const ENDPOINTS: usize = 4;
            const COMPS: usize = 4;
            const WEIGHT_BITS: u32 = 2;
            const ENDPOINT_BITS: u32 = 5;
            const PBITS: usize = 4;

            let mut bit_offset = mode as u32 + 1;
            let buf = phys_bc7_block;

            let part = read_bits32(buf, &mut bit_offset, 6);

            if part >= 53 {
                log_blk.error_flag = true;
                return false;
            }

            let r = S_BC7_2SUBSETS_TO_COMMON_PATTERN[part as usize] as i32;
            if r < 0 {
                log_blk.error_flag = true;
                return false;
            }

            debug_assert_eq!(G_ASTC_BC7_COMMON_PARTITIONS2[r as usize].m_bc7 as u32, part);

            let mut endpoints = [[0u8; 4]; ENDPOINTS];
            for c in 0..COMPS {
                for e in 0..ENDPOINTS {
                    endpoints[e][c] = read_bits32(buf, &mut bit_offset, ENDPOINT_BITS) as u8;
                }
            }

            let mut pbits = [0u32; 4];
            for p in 0..PBITS {
                pbits[p] = read_bits32(buf, &mut bit_offset, 1);
            }

            let mut weights = [0u8; 16];
            let anchor1 = G_BC7_TABLE_ANCHOR_INDEX_SECOND_SUBSET[part as usize] as usize;
            for i in 0..16 {
                weights[i] = read_bits32(
                    buf,
                    &mut bit_offset,
                    if (i == 0) || (i == anchor1) { WEIGHT_BITS - 1 } else { WEIGHT_BITS },
                ) as u8;
            }

            debug_assert_eq!(bit_offset, 128);

            for e in 0..ENDPOINTS {
                for c in 0..4 {
                    endpoints[e][c] = bc7_dequant_pbit(endpoints[e][c] as u32, pbits[e], ENDPOINT_BITS) as u8;
                }
            }

            fast_pack_astc_mode7_body(log_blk, r as u32, &endpoints, &weights);
        }
        0 | 2 => {
            return fast_pack_astc_3subsets(mode as u32, log_blk, phys_bc7_block, pixels);
        }
        1 | 3 => {
            return fast_pack_astc_2subsets(mode as u32, log_blk, phys_bc7_block, pixels);
        }
        4 | 5 => {
            // dual plane
            const ENDPOINTS: usize = 2;
            const COMPS: usize = 4;
            const WEIGHT_BITS: u32 = 2;
            let a_weight_bits: u32 = if mode == 4 { 3 } else { 2 };
            let endpoint_bits: u32 = if mode == 4 { 5 } else { 7 };
            let a_endpoint_bits: u32 = if mode == 4 { 6 } else { 8 };

            let mut bit_offset = mode as u32 + 1;
            let buf = phys_bc7_block;

            let comp_rot = read_bits32(buf, &mut bit_offset, 2);
            let index_mode = if mode == 4 { read_bits32(buf, &mut bit_offset, 1) } else { 0 };

            let mut endpoints = [[0u8; 4]; ENDPOINTS];
            for c in 0..COMPS {
                for e in 0..ENDPOINTS {
                    endpoints[e][c] =
                        read_bits32(buf, &mut bit_offset, if c == 3 { a_endpoint_bits } else { endpoint_bits }) as u8;
                }
            }

            let weight_bits: [u32; 2] = [
                if index_mode != 0 { a_weight_bits } else { WEIGHT_BITS },
                if index_mode != 0 { WEIGHT_BITS } else { a_weight_bits },
            ];

            let mut weights = [0u8; 16];
            let mut a_weights = [0u8; 16];

            // index_mode is 0 or 1 (a 1-bit read)
            let im = index_mode as usize & 1;
            for i in 0..16 {
                let v = read_bits32(buf, &mut bit_offset, weight_bits[im] - if i == 0 { 1 } else { 0 }) as u8;
                if index_mode != 0 {
                    a_weights[i] = v;
                } else {
                    weights[i] = v;
                }
            }

            for i in 0..16 {
                let v = read_bits32(buf, &mut bit_offset, weight_bits[1 - im] - if i == 0 { 1 } else { 0 }) as u8;
                if index_mode != 0 {
                    weights[i] = v;
                } else {
                    a_weights[i] = v;
                }
            }

            debug_assert_eq!(bit_offset, 128);

            for e in 0..ENDPOINTS {
                for c in 0..4 {
                    endpoints[e][c] =
                        bc7_dequant(endpoints[e][c] as u32, if c == 3 { a_endpoint_bits } else { endpoint_bits }) as u8;
                }
            }

            // C++ Debug only (`#if BASISU_DEBUG_CHECKS`): verify fast solid check and solid color against bc7u.
            if cfg!(debug_assertions) {
                let mut bc7_log_blk = LogBc7Block::default();
                if unpack_bc7_log(phys_bc7_block, &mut bc7_log_blk) {
                    let solid_fast = bc7_dual_plane_is_solid(&weights, &a_weights);
                    debug_assert_eq!(solid_fast, is_solid_blk(&bc7_log_blk));
                    if solid_fast {
                        let mut ref_solid: ColorRgba = [0; 4];
                        unpack_bc7_texel(&bc7_log_blk, &mut ref_solid, 0, 0);
                        let fast_solid = bc7_dual_plane_solid_color(
                            &endpoints,
                            comp_rot,
                            weights[0] as u32,
                            a_weights[0] as u32,
                            &weight_bits,
                        );
                        debug_assert_eq!(ref_solid, fast_solid);
                    }
                }
            }

            fast_pack_astc_mode4_5_body(
                mode as u32,
                log_blk,
                comp_rot,
                index_mode,
                &mut endpoints,
                &weights,
                &a_weights,
            );
        }
        6 => {
            // mode 6
            debug_assert_eq!(mode, 6);

            // C++ extracts the 64-bit lo/hi words directly; PORTING NOTE (owner): no union / bitfields, fields read
            // with bc7u's named bit offsets from the 128-bit LE value (bit-identical to lo/hi shifts).
            let v = u128::from_le_bytes(*phys_bc7_block);
            let f = |ofs: u32| m6_field(v, ofs, M6_ENDPOINT_BITS);

            let mut weights = [0u8; 16];
            for i in 0..16 {
                // texel i (raster order) at M6_INDEX_OFS[i] (3 bits for i = 0, 4 bits for i = 1..15)
                weights[i] = m6_field(v, M6_INDEX_OFS[i], M6_INDEX_BITS[i]) as u8;
            }

            log_blk.num_partitions = 1;

            let p0 = m6_field(v, M6_P0_OFS, 1);
            let r0 = from_7_p(f(M6_R0_OFS), p0) as i32;
            let g0 = from_7_p(f(M6_G0_OFS), p0) as i32;
            let b0 = from_7_p(f(M6_B0_OFS), p0) as i32;

            let p1 = m6_field(v, M6_P1_OFS, 1);
            let r1 = from_7_p(f(M6_R1_OFS), p1) as i32;
            let g1 = from_7_p(f(M6_G1_OFS), p1) as i32;
            let b1 = from_7_p(f(M6_B1_OFS), p1) as i32;

            let a0_raw = f(M6_A0_OFS);
            let a1_raw = f(M6_A1_OFS);

            if (a0_raw < 127) || (a1_raw < 127) {
                log_blk.color_endpoint_modes[0] = 12;
                log_blk.endpoint_ise_range = BISE_96_LEVELS as u8;
                log_blk.weight_ise_range = BISE_12_LEVELS as u8;

                let range = log_blk.endpoint_ise_range as u32;
                let tab = endpoint_tab(range);
                let (endpoint_to_ise, endpoint_from_ise) = (&tab.val_to_ise, &tab.ise_to_val);

                let a0 = from_7_p(a0_raw, p0) as i32;
                let a1 = from_7_p(a1_raw, p1) as i32;

                // C++ color_rgba(int, int, int, int): (uint8_t) casts of 0..=255 values
                let endpoints: [ColorRgba; 2] =
                    [[r0 as u8, g0 as u8, b0 as u8, a0 as u8], [r1 as u8, g1 as u8, b1 as u8, a1 as u8]];
                let invw: u8 = if cem_encode_bc(
                    12,
                    endpoints_at(log_blk, 0),
                    &endpoints,
                    range,
                    endpoint_to_ise,
                    endpoint_from_ise,
                ) {
                    15
                } else {
                    0
                };

                // C++ SIMD path (`mode6_rgba_weights_w64_simd`) not ported; scalar table lookup is bit-exact.
                for w in 0..16 {
                    // weights are 4-bit, invw 0 or 15
                    log_blk.weights[w] = S_P_WEIGHT_TO_ISE[((weights[w] ^ invw) & 15) as usize];
                }

                return true;
            }

            let dr = (r1 - r0).unsigned_abs();
            let dg = (g1 - g0).unsigned_abs();
            let db = (b1 - b0).unsigned_abs();
            let span2 = dr * dr + dg * dg + db * db;
            let max_c = dr.max(dg).max(db);

            let (mut s34, mut m34, mut s43, mut m43) = (0u32, 0u32, 0u32, 0u32);
            eval_block_deq64(&weights, &S_ASTC_W4_64, &mut s34, &mut m34, &mut s43, &mut m43);
            let d34 = (span2 * s34) >> 12;
            let d43 = (span2 * s43) >> 12;
            let pk34 = (max_c * m34) >> 6;
            let pk43 = (max_c * m43) >> 6;
            let ok34 = (d34 <= 2) && (pk34 <= 2);
            let ok43 = (d43 <= 2) && (pk43 <= 2);

            let mut grid_choice = 0i32;
            if ok34 && ok43 {
                grid_choice = if d43 <= d34 { 2 } else { 1 };
            } else if ok43 {
                grid_choice = 2;
            } else if ok34 {
                grid_choice = 1;
            }

            if grid_choice != 0 {
                if grid_choice == 1 {
                    log_blk.grid_width = 3;
                } else {
                    log_blk.grid_height = 3;
                }

                log_blk.color_endpoint_modes[0] = 8;
                log_blk.endpoint_ise_range = BISE_256_LEVELS as u8;
                log_blk.weight_ise_range = BISE_16_LEVELS as u8;

                let endpoints: [ColorRgba; 2] =
                    [[r0 as u8, g0 as u8, b0 as u8, 255], [r1 as u8, g1 as u8, b1 as u8, 255]];

                let range = log_blk.endpoint_ise_range as u32;
                let tab = endpoint_tab(range);
                let (endpoint_to_ise, endpoint_from_ise) = (&tab.val_to_ise, &tab.ise_to_val);

                let invw: u8 = if cem_encode_no_bc(
                    8,
                    endpoints_at(log_blk, 0),
                    &endpoints,
                    range,
                    endpoint_to_ise,
                    endpoint_from_ise,
                ) {
                    15
                } else {
                    0
                };

                if grid_choice == 1 {
                    bc7_weights_4x4_to_3x4_avg_u(&weights, weights12(log_blk), invw);
                } else {
                    bc7_weights_4x4_to_4x3_avg_u(&weights, weights12(log_blk), invw);
                }
            } else {
                log_blk.color_endpoint_modes[0] = 8;
                log_blk.endpoint_ise_range = BISE_192_LEVELS as u8;
                log_blk.weight_ise_range = BISE_16_LEVELS as u8;

                let range = log_blk.endpoint_ise_range as u32;
                let tab = endpoint_tab(range);
                let (endpoint_to_ise, endpoint_from_ise) = (&tab.val_to_ise, &tab.ise_to_val);

                let endpoints: [ColorRgba; 2] =
                    [[r0 as u8, g0 as u8, b0 as u8, 255], [r1 as u8, g1 as u8, b1 as u8, 255]];
                let invw: u8 = if cem_encode_bc(
                    8,
                    endpoints_at(log_blk, 0),
                    &endpoints,
                    range,
                    endpoint_to_ise,
                    endpoint_from_ise,
                ) {
                    15
                } else {
                    0
                };

                for w in 0..16 {
                    log_blk.weights[w] = weights[w] ^ invw;
                }
            }
        }
        _ => {
            // Invalid BC7 block (reserved mode, first byte 0): a failure return, never an assert.
            log_blk.error_flag = true;
            return false;
        }
    }

    true
}

/// C++ `bc7f::fast_pack_astc(astc_helpers::log_astc_block& log_blk, const color_rgba* pPixels, uint32_t
/// bc7f_override_flags = 0)` (`basisu_transcoder.cpp`): encodes 16 pixels (raster order) to a logical ASTC LDR 4x4 block. A solid
/// block (all 16 pixels equal) gives an LDR void extent; otherwise the pixels are encoded to BC7 with
/// `bc7f::fast_pack_bc7_auto_rgba` (flags: [`FAST_PACK_ASTC_DEFAULT_BC7F_FLAGS`] if `bc7f_override_flags` is 0, else
/// `bc7f_override_flags | C_PACK_BC7_FLAG_ASTC_COMPATIBLE`) and transcoded with
/// [`fast_pack_astc_from_bc7_log_with_pixels`]. Returns false only if that transcode fails (not expected: the
/// ASTC-compatible BC7 encoder only uses mappable patterns).
#[allow(clippy::indexing_slicing)] // k < 15
pub fn fast_pack_astc_log(log_blk: &mut LogAstcBlock, pixels: &[ColorRgba; 16], bc7f_override_flags: u32) -> bool {
    log_blk.clear();

    // C++ compares the pixels as uint32_t's (the same as comparing the 4 bytes).
    let fc = pixels[0];
    if fc == pixels[15] {
        let mut k = 1;
        while k < 15 {
            if pixels[k] != fc {
                break;
            }
            k += 1;
        }

        if k == 15 {
            let (r, g, b, a) = (pixels[0][0] as u32, pixels[0][1] as u32, pixels[0][2] as u32, pixels[0][3] as u32);

            set_solid(log_blk, r, g, b, a);
            return true;
        }
    }

    log_blk.grid_width = 4;
    log_blk.grid_height = 4;

    let mut bc7_block: Bc7Block = [0; 16];
    let mut flags = bc7f_override_flags;
    if flags == 0 {
        flags = FAST_PACK_ASTC_DEFAULT_BC7F_FLAGS;
    } else {
        // ensure it's on otherwise the transcode can/will fail
        flags |= C_PACK_BC7_FLAG_ASTC_COMPATIBLE;
    }

    fast_pack_bc7_auto_rgba(&mut bc7_block, pixels, flags);

    fast_pack_astc_from_bc7_log_with_pixels(&bc7_block, log_blk, Some(pixels))
}

/// Real-time ASTC LDR 4x4 encoding: encodes 16 RGBA8 pixels (a 4x4 block, raster order) into one 16-byte physical
/// ASTC LDR 4x4 block. All-equal pixels give an LDR void-extent (solid) block that decodes to exactly that color.
/// `bc7f_override_flags`: 0 for the default (`FAST_PACK_ASTC_DEFAULT_BC7F_FLAGS`), else the `bc7f` flags
/// (`bc7f::bc7f::C_PACK_BC7_FLAG_*`) of the intermediate BC7 encode (`C_PACK_BC7_FLAG_ASTC_COMPATIBLE` is always
/// added). Returns false (and an all-zero block) only on an internal failure (not expected for any input).
///
/// ```
/// use xuastc_dec::astc_helpers::{DECODE_MODE_LDR8, PixelsMut, decode_block, unpack_block};
/// use xuastc_dec::bc7f_astc::fast_pack_astc;
///
/// // A smooth 4x4 block, RGBA8, raster order (pixel (x, y) at index x + 4 * y).
/// let mut pixels = [[0u8; 4]; 16];
/// for (i, p) in pixels.iter_mut().enumerate() {
///     let v = 100 + 8 * (i % 4) as u8 + 2 * (i / 4) as u8;
///     *p = [v, v / 2, 255 - v, 255];
/// }
/// let mut astc = [0u8; 16];
/// assert!(fast_pack_astc(&mut astc, &pixels, 0));
///
/// // Any ASTC LDR decoder reads it; here this crate's.
/// let log = unpack_block(&astc, 4, 4, true).unwrap();
/// let mut out = [0u8; 64];
/// decode_block(&log, PixelsMut::Rgba8(&mut out), 4, 4, DECODE_MODE_LDR8).unwrap();
/// for (p, q) in pixels.iter().zip(out.chunks_exact(4)) {
///     assert!(p.iter().zip(q).all(|(&a, &b)| a.abs_diff(b) <= 2), "{p:?} {q:?}");
/// }
/// ```
///
/// C++: `bc7f::fast_pack_astc(void* pASTC_block, const color_rgba* pPixels, uint32_t bc7f_override_flags = 0)`
/// (`basisu_transcoder.cpp`).
pub fn fast_pack_astc(astc_block: &mut [u8; 16], pixels: &[ColorRgba; 16], bc7f_override_flags: u32) -> bool {
    let mut log_blk = LogAstcBlock::default();

    if !fast_pack_astc_log(&mut log_blk, pixels, bc7f_override_flags) {
        debug_assert!(false, "fast_pack_astc: the ASTC-compatible BC7 block did not map to ASTC");
        *astc_block = [0; 16];
        return false;
    }

    // C++ `astc_helpers::pack_astc_block(*(astc_block*)pASTC_block, log_blk)` (default arguments: no expected range, no
    // stats, flags 0).
    let pack_status = pack_astc_block_quiet(&log_blk, 0, None);
    // C++: BASIST_ASSERT(pack_status). PORTING NOTE: not a `debug_assert!` (no assertion on any input, module docs);
    // it never fails for the blocks the unit tests generate.

    let Ok(phys) = pack_status else {
        *astc_block = [0; 16];
        return false;
    };
    *astc_block = phys.vals;

    true
}

/// C++ `bc7f::fast_pack_astc(astc_helpers::log_astc_block& log_astc_blk, const basist::bc7_block& phys_bc7_block,
/// uint32_t bc7f_override_flags = 0)` (`basisu_transcoder.cpp`): BC7 -> logical ASTC LDR 4x4. First the latent transcode
/// ([`fast_pack_astc_from_bc7_log_with_pixels`]); if that fails (a 2/3-subset pattern ASTC lacks, hopefully rarely),
/// the BC7 block is decoded and re-encoded with [`fast_pack_astc_log`] passing `bc7f_override_flags` unchanged (0
/// selects [`FAST_PACK_ASTC_DEFAULT_BC7F_FLAGS`]; any non-zero mask gets `C_PACK_BC7_FLAG_ASTC_COMPATIBLE` OR'd in).
/// Returns false (with `log_astc_blk.error_flag`) for an invalid BC7 block.
pub fn fast_pack_astc_from_bc7_log(
    log_astc_blk: &mut LogAstcBlock,
    phys_bc7_block: &Bc7Block,
    bc7f_override_flags: u32,
) -> bool {
    // First try latent to latent transcoding, if that fails due to an unmappable 2/3 subset pattern index (hopefully
    // rarely!) fall back to real-time raw encoding using bc7f in ASTC-friendly mode, then transcode.
    let pack_status = fast_pack_astc_from_bc7_log_with_pixels(phys_bc7_block, log_astc_blk, None);
    if !pack_status {
        // Fallback, should be relatively rare
        let mut block_texels = [[0u8; 4]; 16];
        if !unpack_bc7(phys_bc7_block, &mut block_texels) {
            log_astc_blk.error_flag = true;
            return false;
        }

        // Pass bc7f_override_flags unchanged (do NOT OR C_PACK_BC7_FLAG_ASTC_COMPATIBLE here):
        // fast_pack_astc_log treats 0 as "use the full default ASTC-compatible feature set" and always forces
        // C_PACK_BC7_FLAG_ASTC_COMPATIBLE on both the 0 and non-zero branches (C++ commit f6f31bd7).
        if !fast_pack_astc_log(log_astc_blk, &block_texels, bc7f_override_flags) {
            debug_assert!(false, "fast_pack_astc_from_bc7_log: ASTC-compatible fallback re-encode failed");
            log_astc_blk.error_flag = true;
            return false;
        }
    }

    true
}

/// BC7 -> ASTC LDR 4x4 transcoding: converts one 16-byte BC7 block into one 16-byte physical ASTC LDR 4x4 block
/// (both 4x4 texels). Most blocks are transcoded directly ("latent to latent": the BC7 endpoints and weights are
/// requantized); a block using a 2- or 3-subset partition pattern ASTC lacks is decoded and re-encoded with the
/// real-time encoder ([`fast_pack_astc`]), passing `bc7f_override_flags` unchanged (0 uses
/// [`FAST_PACK_ASTC_DEFAULT_BC7F_FLAGS`]; any non-zero mask gets `C_PACK_BC7_FLAG_ASTC_COMPATIBLE` added). An invalid
/// BC7 block (first byte 0) gives an all-zero block and false.
///
/// ```
/// use bc7f::bc7f::{C_PACK_BC7_FLAG_DEFAULT, fast_pack_bc7_auto_rgba};
/// use xuastc_dec::bc7f_astc::fast_pack_astc_from_bc7;
///
/// let mut pixels = [[0u8; 4]; 16];
/// for (i, p) in pixels.iter_mut().enumerate() {
///     *p = [200, (i * 10) as u8, 40, 255];
/// }
/// let mut bc7 = [0u8; 16];
/// fast_pack_bc7_auto_rgba(&mut bc7, &pixels, C_PACK_BC7_FLAG_DEFAULT);
///
/// let mut astc = [0u8; 16];
/// assert!(fast_pack_astc_from_bc7(&mut astc, &bc7, 0));
/// assert!(!fast_pack_astc_from_bc7(&mut astc, &[0u8; 16], 0)); // invalid BC7 block
/// assert_eq!(astc, [0u8; 16]);
/// ```
///
/// C++: `bc7f::fast_pack_astc(void* pASTC_block, const basist::bc7_block& phys_bc7_block, uint32_t
/// bc7f_override_flags = 0)` (`basisu_transcoder.cpp`).
pub fn fast_pack_astc_from_bc7(astc_block: &mut [u8; 16], phys_bc7_block: &Bc7Block, bc7f_override_flags: u32) -> bool {
    let mut log_blk = LogAstcBlock::default();

    if !fast_pack_astc_from_bc7_log(&mut log_blk, phys_bc7_block, bc7f_override_flags) {
        *astc_block = [0; 16];
        return false;
    }

    // C++ `astc_helpers::pack_astc_block(*(astc_block*)pASTC_block, log_blk)` (default arguments: no expected range, no
    // stats, flags 0).
    let pack_status = pack_astc_block_quiet(&log_blk, 0, None);
    // C++: BASIST_ASSERT(pack_status). PORTING NOTE: not a `debug_assert!` (no assertion on any input, module docs);
    // it never fails for the blocks the unit tests generate.

    let Ok(phys) = pack_status else {
        *astc_block = [0; 16];
        return false;
    };
    *astc_block = phys.vals;

    true
}

/// BC7 -> ASTC LDR 4x4 for an array of blocks: `bc7_blocks` holds 16-byte BC7 blocks (any order, e.g. a raster-order
/// image), the result the same number of 16-byte ASTC LDR 4x4 blocks in the same order ([`fast_pack_astc_from_bc7`]
/// per block; invalid BC7 blocks give all-zero ASTC blocks, counted in the second value). `None` if the length is not a
/// multiple of 16. This crate's helper (the C++ calls `fast_pack_astc` per block inside its transcoders).
///
/// ```
/// use xuastc_dec::bc7f_astc::bc7_to_astc_4x4_blocks;
///
/// let bc7 = [0x40u8; 32]; // two mode 6 blocks
/// let (astc, invalid) = bc7_to_astc_4x4_blocks(&bc7, 0).unwrap();
/// assert_eq!((astc.len(), invalid), (32, 0));
/// assert!(bc7_to_astc_4x4_blocks(&bc7[..17], 0).is_none());
/// ```
#[must_use]
pub fn bc7_to_astc_4x4_blocks(bc7_blocks: &[u8], bc7f_override_flags: u32) -> Option<(Vec<u8>, usize)> {
    if !bc7_blocks.len().is_multiple_of(16) {
        return None;
    }
    let mut out = vec![0u8; bc7_blocks.len()];
    let mut invalid = 0usize;
    for (src, dst) in bc7_blocks.chunks_exact(16).zip(out.chunks_exact_mut(16)) {
        let (Ok(src), Ok(dst)) = (<&Bc7Block>::try_from(src), <&mut [u8; 16]>::try_from(dst)) else {
            return None; // unreachable: chunks_exact(16)
        };
        if !fast_pack_astc_from_bc7(dst, src, bc7f_override_flags) {
            invalid += 1;
        }
    }
    Some((out, invalid))
}
