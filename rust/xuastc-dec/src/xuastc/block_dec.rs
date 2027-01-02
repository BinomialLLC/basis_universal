// block_dec.rs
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

//! The XUASTC LDR row decoder cores: symbols to logical ASTC blocks.
//!
//! * `decode_arith_rows`: full arith (syntax 0, and syntax 3 stripes) and hybrid (syntax 1, syntax 4 stripes: the
//!   weights come from 9 side streams). C++: `astc_ldr_t::xuastc_ldr_decode_arith_rows` (`basisu_transcoder.cpp`).
//! * `decode_full_zstd_rows`: full Zstd (syntax 2, syntax 5 stripes): a raw bit stream plus 19 side streams. C++:
//!   `astc_ldr_t::xuastc_ldr_decode_full_zstd_rows` (`basisu_transcoder.cpp`).
//!
//! Both decode the block rows `[first_row, first_row + num_rows)` of one stripe and hand every block, in raster
//! order, to a [`BlockSink`]. Blocks above the stripe's first row are unavailable, like the top edge of the image.
//! The neighbourhood (left, up, diagonal, the endpoint DPCM predictors up to 4 rows up) lives in ring buffers of 8
//! block rows (logical blocks) and 2 rows (per-block coding state), exactly like the C++, so memory is bounded by the
//! image width, not its area.
//!
//! Differences from the C++ that are not observable in the logical blocks' meaningful fields: every block is fully
//! cleared before it is decoded (the C++ full Zstd path clears only up to `m_weights`, leaving stale weight bytes past
//! the grid and stale endpoint bytes past the CEM's values from the ring slot's previous row), and the C++ union of
//! `m_weights` / `m_solid_color` is two fields in [`LogAstcBlock`].

use super::arith::{ArithBitModel, ArithDataModel, ArithDec, ArithGammaContexts};
use super::bits::{BitwiseDecoder, SimplifiedBitwiseDecoder};
use super::dct::{DctCoeff, DctPlaneParams, DctSyms, GridWeightDct};
use super::endpoints::{cem_supports_bc, convert_endpoints_across_cems, decode_endpoints, used_blue_contraction};
use super::error::XuastcError;
use super::prime::{XuastcLdrStripeArrayModels, xuastc_ldr_prime_stripe_models};
use super::trial_modes::{
    G_REUSE_XY_DELTAS, NUM_TM_GROUPS, OTM_NUM_CCS, OTM_NUM_GRID_ANISOS, OTM_NUM_GRID_SIZES, OTM_NUM_SUBSETS,
    PART_HASH_BITS, PART_HASH_SIZE, TM_HASH_BITS, TM_HASH_SIZE, TrialMode, TrialModes, cem_to_ldrcem_index,
    get_total_unique_patterns, group_index, part_hash_index, tm_hash_index, unique_pat_index_to_part_seed,
};
use crate::astc_helpers::{
    BISE_8_LEVELS, CEM_LDR_RGB_BASE_PLUS_OFFSET, CEM_LDR_RGB_DIRECT, CEM_LDR_RGBA_BASE_PLUS_OFFSET,
    CEM_LDR_RGBA_DIRECT, FIRST_VALID_ENDPOINT_ISE_RANGE, FIRST_VALID_WEIGHT_ISE_RANGE, G_ASTC_BLOCK_SIZES,
    G_DEQUANT_TABLES, LogAstcBlock, MAX_PARTITIONS, NUM_ASTC_BLOCK_SIZES, TOTAL_ENDPOINT_ISE_RANGES,
    TOTAL_WEIGHT_ISE_RANGES, get_ise_levels, get_num_cem_values,
};
use std::sync::OnceLock;
use std::sync::atomic::{AtomicBool, Ordering};

/// `ARITH_HEADER_MARKER` / `FULL_ZSTD_HEADER_MARKER` (`basisu_transcoder_internal.h`): the 5-bit level header marker.
pub const HEADER_MARKER: u32 = 1;
/// `FINAL_SYNC_MARKER` (`basisu_transcoder_internal.h`): the 8-bit marker after the last block.
pub const FINAL_SYNC_MARKER: u32 = 0xAF;
/// `DCT_RUN_LEN_EOB_SYM_INDEX` (`basisu_transcoder_internal.h`).
const DCT_RUN_LEN_EOB: u32 = 64;
/// `DCT_MEAN_LEVELS1` (`basisu_transcoder_internal.h`): DC levels of weight ranges above `BISE_8_LEVELS`.
const DCT_MEAN_LEVELS1: u32 = 33;
/// `cMaxConfigReuseNeighbors` (`basisu_transcoder_internal.h`).
const MAX_CONFIG_REUSE_NEIGHBORS: u32 = 3;

/// The hybrid profile's side streams (C++ `xuastc_ldr_hybrid_side`, `basisu_transcoder.cpp`), in section order.
pub const HYBRID_NUM_SIDE: usize = 9;
/// The full Zstd profile's side streams (C++ `xuastc_ldr_full_zstd_side`, `basisu_transcoder.cpp`), in section order.
pub const FULL_ZSTD_NUM_SIDE: usize = 19;

/// Hybrid side indices (C++ `cHybridSide*`).
mod hs {
    pub const MEAN0: usize = 0;
    pub const MEAN1: usize = 1;
    pub const RUN: usize = 2;
    pub const COEFF: usize = 3;
    pub const SIGN: usize = 4;
    pub const W2: usize = 5;
    pub const W3: usize = 6;
    pub const W4: usize = 7;
    pub const W8: usize = 8;
}

/// Full Zstd side indices (C++ `cZstdSide*`).
mod zs {
    pub const MODE: usize = 0;
    pub const SOLID: usize = 1;
    pub const REUSE: usize = 2;
    pub const USE_BC: usize = 3;
    pub const EP3: usize = 4;
    pub const EP4: usize = 5;
    pub const EP5: usize = 6;
    pub const EP6: usize = 7;
    pub const EP7: usize = 8;
    pub const EP8: usize = 9;
    pub const MEAN0: usize = 10;
    pub const MEAN1: usize = 11;
    pub const RUN: usize = 12;
    pub const COEFF: usize = 13;
    pub const SIGN: usize = 14;
    pub const W2: usize = 15;
    pub const W3: usize = 16;
    pub const W4: usize = 17;
    pub const W8: usize = 18;
}

/// Full Zstd mode byte flags (`basisu_transcoder_internal.h`).
mod mb {
    pub const IS_BASE_OFS: u32 = 1 << 3;
    pub const PART_HASH_HIT: u32 = 1 << 4;
    pub const DPCM_ENDPOINTS: u32 = 1 << 5;
    pub const TM_HASH_HIT: u32 = 1 << 6;
    pub const USE_DCT: u32 = 1 << 7;
}

/// The level header every arith section and every full Zstd `raw_bits` section starts with.
///
/// C++: `astc_ldr_t::xuastc_ldr_arith_level_header` (`basisu_transcoder.cpp`).
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct LevelHeader {
    /// Block size index (`astc_helpers::g_astc_block_sizes` order).
    pub block_size_index: u32,
    /// Block width.
    pub block_width: u32,
    /// Block height.
    pub block_height: u32,
    /// The ASTC decode profile: sRGB8 (true) or LDR8. The RGBA8 output uses this, not the KTX2 DFD.
    pub srgb_decode_profile: bool,
    /// Image width in texels (`1..=65535`).
    pub width: u32,
    /// Image height in texels (`1..=65535`).
    pub height: u32,
    /// The stream codes alpha.
    pub has_alpha: bool,
    /// DCT weight coding is enabled.
    pub use_dct: bool,
    /// The 8-bit DCT quality field (0 when DCT is off).
    pub int_q: u32,
    /// `int_q / 2.0` (f32).
    pub dct_q: f32,
}

impl LevelHeader {
    /// `ceil(width / block_width)`.
    #[must_use]
    pub fn num_blocks_x(&self) -> u32 {
        self.width.div_ceil(self.block_width.max(1))
    }
    /// `ceil(height / block_height)`.
    #[must_use]
    pub fn num_blocks_y(&self) -> u32 {
        self.height.div_ceil(self.block_height.max(1))
    }
    /// The fields the striped validator compares between stripes (`basisu_transcoder.cpp`): everything but the derived `dct_q`.
    #[must_use]
    pub fn same_as(&self, o: &Self) -> bool {
        self.block_size_index == o.block_size_index
            && self.srgb_decode_profile == o.srgb_decode_profile
            && self.width == o.width
            && self.height == o.height
            && self.has_alpha == o.has_alpha
            && self.use_dct == o.use_dct
            && self.int_q == o.int_q
    }
}

/// Common tail of both header readers: block size, the DCT quality check.
fn finish_header(
    block_size_index: u32,
    srgb: bool,
    width: u32,
    height: u32,
    has_alpha: bool,
    use_dct: bool,
    int_q: u32,
) -> Result<LevelHeader, XuastcError> {
    let &[bw, bh] = G_ASTC_BLOCK_SIZES
        .get(block_size_index as usize)
        .ok_or(XuastcError::InvalidBlockSizeIndex { index: block_size_index })?;
    #[allow(clippy::cast_precision_loss)] // int_q <= 255
    let dct_q = int_q as f32 / 2.0;
    if use_dct && (dct_q <= 0.0 || dct_q > 100.0) {
        return Err(XuastcError::InvalidDctQuality { int_q });
    }
    Ok(LevelHeader {
        block_size_index,
        block_width: u32::from(bw),
        block_height: u32::from(bh),
        srgb_decode_profile: srgb,
        width,
        height,
        has_alpha,
        use_dct,
        int_q,
        dct_q,
    })
}

/// Reads and validates the level header from a fresh range decoder.
///
/// C++: `xuastc_ldr_decode_arith_level_header` (`basisu_transcoder.cpp`): marker (5 bits), block size (4), sRGB (`get_bit`), width
/// and height (16 each, both >= 1), `has_alpha` (`get_bit`), `use_dct` (1), `int_q` (8, if DCT; 1..=200).
///
/// # Errors
/// R6, R7, R8, R9.
pub(crate) fn decode_arith_level_header(dec: &mut ArithDec<'_>) -> Result<LevelHeader, XuastcError> {
    let marker = dec.get_bits(5);
    if marker != HEADER_MARKER {
        return Err(XuastcError::BadHeaderMarker { marker });
    }
    let bsi = dec.get_bits(4);
    if bsi >= NUM_ASTC_BLOCK_SIZES {
        return Err(XuastcError::InvalidBlockSizeIndex { index: bsi });
    }
    let srgb = dec.get_bit() != 0;
    let width = dec.get_bits(16);
    let height = dec.get_bits(16);
    if width < 1 || height < 1 {
        return Err(XuastcError::InvalidDimensions { width, height });
    }
    let has_alpha = dec.get_bit() != 0;
    let use_dct = dec.get_bits(1) != 0;
    let int_q = if use_dct { dec.get_bits(8) } else { 0 };
    finish_header(bsi, srgb, width, height, has_alpha, use_dct, int_q)
}

/// Reads and validates the level header at the start of a full Zstd `raw_bits` section, rejecting zero dimensions so
/// `num_blocks_x/y` are always `>= 1` (matching C++ commit `9522d065`).
///
/// C++: `xuastc_ldr_decode_full_zstd_level_header` (`transcoder/basisu_transcoder.cpp`).
///
/// # Errors
/// R6, R7, R8, R9.
pub(crate) fn decode_full_zstd_level_header(rb: &mut BitwiseDecoder<'_>) -> Result<LevelHeader, XuastcError> {
    let marker = rb.get_bits(5);
    if marker != HEADER_MARKER {
        return Err(XuastcError::BadHeaderMarker { marker });
    }
    let bsi = rb.get_bits(4);
    if bsi >= NUM_ASTC_BLOCK_SIZES {
        return Err(XuastcError::InvalidBlockSizeIndex { index: bsi });
    }
    let srgb = rb.get_bits(1) != 0;
    let width = rb.get_bits(16);
    let height = rb.get_bits(16);
    if width < 1 || height < 1 {
        return Err(XuastcError::InvalidDimensions { width, height });
    }
    let has_alpha = rb.get_bits(1) != 0;
    let use_dct = rb.get_bits(1) != 0;
    let int_q = if use_dct { rb.get_bits(8) } else { 0 };
    finish_header(bsi, srgb, width, height, has_alpha, use_dct, int_q)
}

/// How a block was coded (the stream command that produced it).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub enum BlockCoding {
    /// A solid colour (LDR void extent) block.
    #[default]
    Solid,
    /// A new configuration or a configuration reused from a neighbour, with its own endpoints and weights.
    Raw,
    /// Configuration, partition and endpoints copied from the left block; own weights.
    ReuseLeft,
    /// ... from the upper block.
    ReuseUp,
    /// ... from the upper left block.
    ReuseDiag,
    /// A copy of the left (or, in column 0, the upper) block, as part of a run.
    Run,
}

/// Side information about one decoded block (not part of the logical block).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct BlockMeta {
    /// How the block was coded.
    pub coding: BlockCoding,
    /// Its weights came from the DCT path (for a run copy: the copied block's), so they are lossy float results;
    /// every other field is exact integer data.
    pub dct: bool,
}

/// Receives the decoded blocks of one stripe, in raster order.
pub trait BlockSink {
    /// One decoded block at block coordinates `(bx, by)` of the level.
    ///
    /// # Errors
    /// Any error stops the decode and is returned by the row decoder.
    fn put(&mut self, bx: u32, by: u32, blk: &LogAstcBlock, meta: BlockMeta) -> Result<(), XuastcError>;
}

/// The per-stripe arguments of a row decoder call.
///
/// C++: `astc_ldr_t::xuastc_ldr_row_decode_args` (`basisu_transcoder.cpp`).
#[derive(Debug, Clone, Copy)]
pub(crate) struct RowArgs<'s> {
    /// The stripe's first block row.
    pub first_row: u32,
    /// Block rows to decode (clamped to the image; `u32::MAX` = to the bottom).
    pub num_rows: u32,
    /// The stripe index (error context).
    pub stripe_index: u32,
    /// Arith only: the models start from the prior (container flags bit 0).
    pub primed: bool,
    /// Every side span (and full Zstd's `raw_bits`) must be consumed exactly (a stripe of a striped container).
    pub exact_side_spans: bool,
    /// Another stripe failed: stop at the next block row (checked at every row start).
    pub stop: Option<&'s AtomicBool>,
}

/// Error used to stop a stripe because another one failed (the driver discards it).
pub(crate) const STOPPED: XuastcError = XuastcError::Internal("stripe stopped: another stripe failed");

/// A ring of the last `R` block rows (`R` a power of 2), indexed by absolute block row. C++: `ring_rows_view`
/// (`basisu_transcoder.cpp`).
struct Ring<T: Copy + Default, const R: usize> {
    nbx: usize,
    v: Vec<T>,
}

impl<T: Copy + Default, const R: usize> Ring<T, R> {
    fn new(nbx: u32) -> Result<Self, XuastcError> {
        let nbx = nbx as usize;
        let n = nbx.checked_mul(R).ok_or(XuastcError::OutOfMemory)?;
        let mut v = Vec::new();
        v.try_reserve_exact(n).map_err(|_| XuastcError::OutOfMemory)?;
        v.resize(n, T::default());
        Ok(Self { nbx, v })
    }
    fn idx(&self, x: u32, y: u32) -> usize {
        (y as usize & (R - 1)) * self.nbx + x as usize
    }
    fn get(&self, x: u32, y: u32) -> Result<&T, XuastcError> {
        self.v.get(self.idx(x, y)).ok_or(XuastcError::Internal("ring index"))
    }
    fn set(&mut self, x: u32, y: u32, t: T) -> Result<(), XuastcError> {
        let i = self.idx(x, y);
        *self.v.get_mut(i).ok_or(XuastcError::Internal("ring index"))? = t;
        Ok(())
    }
}

/// The per-block coding state the arith decoder's contexts read.
///
/// C++: `astc_ldr_t::prev_block_state` (`basisu_transcoder_internal.h`).
#[derive(Debug, Clone, Copy, Default)]
#[allow(dead_code)] // `was_solid_color`: a C++ field the decoder writes but never reads (kept for fidelity)
#[allow(clippy::struct_excessive_bools)] // the C++ fields
struct PrevBlockState {
    was_solid_color: bool,
    used_weight_dct: bool,
    first_endpoint_uses_bc: bool,
    reused_full_cfg: bool,
    used_part_hash: bool,
    /// -1 = solid.
    tm_index: i32,
    base_cem_index: u32,
    subset_index: u32,
    ccs_index: u32,
    grid_size: u32,
    grid_aniso: u32,
}

/// The ring slot of a decoded block: the block and whether its weights came from the DCT.
#[derive(Debug, Clone, Copy, Default)]
struct Slot {
    blk: LogAstcBlock,
    dct: bool,
}

/// The shared DCT reconstruction tables of a block size (built once per process).
fn grid_dct(block_size_index: u32) -> Result<&'static GridWeightDct, XuastcError> {
    static T: [OnceLock<Option<GridWeightDct>>; NUM_ASTC_BLOCK_SIZES as usize] =
        [const { OnceLock::new() }; NUM_ASTC_BLOCK_SIZES as usize];
    let cell = T.get(block_size_index as usize).ok_or(XuastcError::Internal("block size index"))?;
    cell.get_or_init(|| {
        let &[bw, bh] = G_ASTC_BLOCK_SIZES.get(block_size_index as usize)?;
        GridWeightDct::new(u32::from(bw), u32::from(bh)).ok()
    })
    .as_ref()
    .ok_or(XuastcError::Internal("DCT tables"))
}

// PORTING NOTE: wrap the sum to u32 BEFORE the `%` (Python: `((a + b) & 0xFFFFFFFF) % levels`; JS: `>>> 0` first).
/// `(a + b) % levels`. C++: `dpcm_wrap_add` (`basisu_transcoder.cpp`; its conditional subtract plus `%` fallback is exactly this).
fn dpcm_wrap_add(a: u32, b: u32, levels: u32) -> u32 {
    a.wrapping_add(b) % levels.max(1)
}

// PORTING NOTE: f32, one rounding per op in the order written, no FMA; sqrt = correctly rounded f32 sqrt.
/// The DCT span length of a plane: dual plane, the CCS channel's (plane 1) or the other channels' (plane 0) endpoint
/// distance of subset 0; single plane, the largest RGBA endpoint distance over the subsets, always decoded with
/// `cem[0]`. f32, summed in channel order, `sqrtf`.
///
/// C++: `grid_weight_dct::get_max_span_len` (`basisu_transcoder.cpp`).
#[allow(clippy::many_single_char_names)] // l, h, s: the C++ names
fn get_max_span_len(blk: &LogAstcBlock, plane: u32) -> Option<f32> {
    let cem = u32::from(blk.color_endpoint_modes[0]);
    let range = u32::from(blk.endpoint_ise_range);
    let sq = |a: u8, b: u8| {
        let d = f32::from(b) - f32::from(a);
        d * d
    };
    if blk.dual_plane {
        let (l, h) = decode_endpoints(cem, &blk.endpoints, range)?;
        let ccs = usize::from(blk.color_component_selector);
        let mut s = 0.0f32;
        for (c, (&lc, &hc)) in l.iter().zip(h.iter()).enumerate() {
            if (plane == 1) == (c == ccs) {
                s += sq(lc, hc);
            }
        }
        Some(s.sqrt())
    } else {
        let nv = get_num_cem_values(cem) as usize;
        let mut span = 0.0f32;
        for i in 0..usize::from(blk.num_partitions) {
            let (l, h) = decode_endpoints(cem, blk.endpoints.get(nv * i..)?, range)?;
            let part = (sq(l[0], h[0]) + sq(l[1], h[1]) + sq(l[2], h[2]) + sq(l[3], h[3])).sqrt();
            if part > span {
                span = part;
            }
        }
        Some(span)
    }
}

/// Reconstructs one DCT plane into `blk.weights` (ISE symbols at `plane + i * planes`).
///
/// C++: `decode_dct_block_weights` (`basisu_transcoder.cpp`) -> `grid_weight_dct::decode_block_weights` (scalar IDCT order).
fn decode_dct_plane(
    gd: &GridWeightDct,
    q: f32,
    blk: &mut LogAstcBlock,
    plane: u32,
    dc_sym: u32,
    coeffs: &[DctCoeff],
    (bx, by): (u32, u32),
) -> Result<(), XuastcError> {
    let span_len = get_max_span_len(blk, plane).ok_or(XuastcError::EndpointPrediction { bx, by })?;
    let params = DctPlaneParams {
        grid_width: u32::from(blk.grid_width),
        grid_height: u32::from(blk.grid_height),
        dual_plane: blk.dual_plane,
        plane_index: plane,
        weight_ise_range: u32::from(blk.weight_ise_range),
        span_len,
    };
    gd.decode_block_weights(q, &params, &DctSyms { dc_sym, coeffs }, &mut blk.weights)
        .map_err(|err| XuastcError::Dct { bx, by, err })?;
    let tab = G_DEQUANT_TABLES
        .get_weight_tab(u32::from(blk.weight_ise_range))
        .ok_or(XuastcError::Internal("weight range"))?;
    let planes = if blk.dual_plane { 2 } else { 1 };
    let total = usize::from(blk.grid_width) * usize::from(blk.grid_height);
    for i in 0..total {
        if let Some(w) = blk.weights.get_mut(plane as usize + i * planes) {
            *w = *tab.val_to_ise.get(usize::from(*w)).ok_or(XuastcError::Internal("weight value"))?;
        }
    }
    Ok(())
}

/// Applies a trial mode's configuration to a cleared block (C++: the "fill in the log block from tm" step).
#[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss)] // trial mode fields are small
fn apply_trial_mode(blk: &mut LogAstcBlock, tm: &TrialMode, actual_cem: u32) {
    for p in 0..(tm.num_parts as usize).min(MAX_PARTITIONS as usize) {
        if let Some(c) = blk.color_endpoint_modes.get_mut(p) {
            *c = actual_cem as u8;
        }
    }
    blk.num_partitions = tm.num_parts as u8;
    blk.dual_plane = tm.ccs_index >= 0;
    if blk.dual_plane {
        blk.color_component_selector = tm.ccs_index as u8;
    }
    blk.weight_ise_range = tm.weight_ise_range as u8;
    blk.endpoint_ise_range = tm.endpoint_ise_range as u8;
    blk.grid_width = tm.grid_width as u8;
    blk.grid_height = tm.grid_height as u8;
}

/// Copies configuration, partition and endpoints from a neighbour (the REUSE modes).
fn copy_cfg_from(blk: &mut LogAstcBlock, cfg: &LogAstcBlock) -> Result<u32, XuastcError> {
    let actual_cem = u32::from(cfg.color_endpoint_modes[0]);
    for p in 0..usize::from(cfg.num_partitions).min(MAX_PARTITIONS as usize) {
        if let Some(c) = blk.color_endpoint_modes.get_mut(p) {
            *c = cfg.color_endpoint_modes[0];
        }
    }
    blk.dual_plane = cfg.dual_plane;
    blk.color_component_selector = cfg.color_component_selector;
    blk.num_partitions = cfg.num_partitions;
    blk.partition_id = cfg.partition_id;
    blk.endpoint_ise_range = cfg.endpoint_ise_range;
    blk.weight_ise_range = cfg.weight_ise_range;
    blk.grid_width = cfg.grid_width;
    blk.grid_height = cfg.grid_height;
    let n = get_num_cem_values(actual_cem) as usize * usize::from(cfg.num_partitions);
    let (Some(d), Some(s)) = (blk.endpoints.get_mut(..n), cfg.endpoints.get(..n)) else {
        return Err(XuastcError::Internal("endpoint count"));
    };
    d.copy_from_slice(s);
    Ok(actual_cem)
}

/// The SOLID predictor: the left block, else (below the stripe's first row) the upper block; a solid predictor's
/// colour, or the midpoint of the first CEM's decoded endpoints; (0, 0, 0, 0) without a predictor.
///
/// C++: `basisu_transcoder.cpp` (arith and full Zstd paths).
fn solid_predictor(pred: Option<&LogAstcBlock>) -> Option<[u32; 4]> {
    let Some(p) = pred else { return Some([0; 4]) };
    if p.solid_color_flag_ldr {
        return Some(p.solid_color.map(|c| u32::from(c >> 8)));
    }
    let (l, h) = decode_endpoints(u32::from(p.color_endpoint_modes[0]), &p.endpoints, u32::from(p.endpoint_ise_range))?;
    let mut out = [0u32; 4];
    for (o, (&a, &b)) in out.iter_mut().zip(l.iter().zip(h.iter())) {
        *o = (u32::from(a) + u32::from(b) + 1) >> 1;
    }
    Some(out)
}

/// Makes a solid block of the predictor plus the deltas (mod 256). Alpha is 255 unless `delta_a` is given.
#[allow(clippy::cast_possible_truncation, clippy::many_single_char_names)] // masked to 8 bits; r, g, b, a
fn make_solid(pred: [u32; 4], d: [u32; 3], delta_a: Option<u32>) -> LogAstcBlock {
    let r = (pred[0].wrapping_add(d[0])) & 0xFF;
    let g = (pred[1].wrapping_add(d[1])) & 0xFF;
    let b = (pred[2].wrapping_add(d[2])) & 0xFF;
    let a = delta_a.map_or(255, |da| (pred[3].wrapping_add(da)) & 0xFF);
    LogAstcBlock {
        solid_color_flag_ldr: true,
        solid_color: [r, g, b, a].map(|v| (v | (v << 8)) as u16),
        ..LogAstcBlock::default()
    }
}

/// The endpoint DPCM predictions of every subset: the predictor block's FIRST subset converted to the current CEM
/// and range, with each subset's blue contraction choice.
fn predict_endpoints(
    pred: &LogAstcBlock,
    blk: &LogAstcBlock,
    use_bc: [bool; MAX_PARTITIONS as usize],
    (bx, by): (u32, u32),
) -> Result<[[u8; 8]; MAX_PARTITIONS as usize], XuastcError> {
    let mut out = [[0u8; 8]; MAX_PARTITIONS as usize];
    for (p, o) in out.iter_mut().enumerate().take(usize::from(blk.num_partitions)) {
        if !convert_endpoints_across_cems(
            u32::from(pred.color_endpoint_modes[0]),
            u32::from(pred.endpoint_ise_range),
            &pred.endpoints,
            u32::from(blk.color_endpoint_modes[0]),
            u32::from(blk.endpoint_ise_range),
            o,
            false,
            use_bc.get(p).copied().unwrap_or(false),
            false,
        ) {
            return Err(XuastcError::EndpointPrediction { bx, by });
        }
    }
    Ok(out)
}

/// Adds the DPCM deltas (`delta(i)`) to the predictions in rank space: `rank_to_ISE[(ISE_to_rank[pred] + d) % levels]`.
fn apply_endpoint_dpcm(
    blk: &mut LogAstcBlock,
    pred: &[[u8; 8]; MAX_PARTITIONS as usize],
    num_parts: u32,
    nv: usize,
    mut delta: impl FnMut() -> u32,
) -> Result<(), XuastcError> {
    let range = u32::from(blk.endpoint_ise_range);
    let tab = G_DEQUANT_TABLES.get_endpoint_tab(range).ok_or(XuastcError::Internal("endpoint range"))?;
    let levels = get_ise_levels(range).ok_or(XuastcError::Internal("endpoint range"))?;
    for p in 0..num_parts as usize {
        for v in 0..nv {
            let pv = *pred.get(p).and_then(|r| r.get(v)).ok_or(XuastcError::Internal("prediction index"))?;
            let rank = u32::from(*tab.ise_to_rank.get(usize::from(pv)).ok_or(XuastcError::Internal("rank"))?);
            let e = dpcm_wrap_add(rank, delta(), levels);
            *blk.endpoints.get_mut(p * nv + v).ok_or(XuastcError::Internal("endpoint index"))? =
                *tab.rank_to_ise.get(e as usize).ok_or(XuastcError::Internal("rank"))?;
        }
    }
    Ok(())
}

/// Decodes `total` raw endpoint values in XUASTC's own BISE layout (all trit / quint bundles first, then each value's
/// bits). Every digit is `accum % 3` (or `% 5`), so every value is below the range's level count, even for corrupt
/// bundles (non-canonical bundle values just alias).
///
/// C++: `astc_6x6_hdr::decode_values` (`basisu_transcoder.cpp`).
fn decode_values(rb: &mut BitwiseDecoder<'_>, total: usize, range: u32, out: &mut [u8]) -> Result<(), XuastcError> {
    let row = crate::astc_helpers::G_ISE_RANGE_TABLE.get(range as usize).ok_or(XuastcError::Internal("range"))?;
    #[allow(clippy::cast_sign_loss)] // table entries are 0..=8
    let (bits, trits, quints) = (row[0] as u32, row[1] != 0, row[2] != 0);
    let (bundle, mul) = if trits {
        (5usize, 3u32)
    } else if quints {
        (3usize, 5u32)
    } else {
        (0, 0)
    };
    let mut tq = [0u32; 32];
    let total_tqs = if bundle != 0 { total.div_ceil(bundle) } else { 0 };
    for i in 0..total_tqs {
        let mut nbits = if trits { 8 } else { 7 };
        if i == total_tqs - 1 {
            let rem = total - (total_tqs - 1) * bundle;
            nbits = match (trits, rem) {
                (true, 1) => 2,
                (true, 2) => 4,
                (true, 3) | (false, 2) => 5,
                (true, 4) => 7,
                (false, 1) => 3,
                _ => nbits,
            };
        }
        *tq.get_mut(i).ok_or(XuastcError::Internal("tq count"))? = rb.get_bits(nbits);
    }
    let (mut accum, mut left, mut next) = (0u32, 0usize, 0usize);
    for o in out.iter_mut().take(total) {
        let mut value = rb.get_bits(bits);
        if total_tqs != 0 {
            if left == 0 {
                accum = *tq.get(next).ok_or(XuastcError::Internal("tq index"))?;
                next += 1;
                left = bundle;
            }
            let v = accum % mul;
            accum /= mul;
            left -= 1;
            value |= v << bits;
        }
        #[allow(clippy::cast_possible_truncation)] // < levels <= 256
        {
            *o = value as u8;
        }
    }
    Ok(())
}

/// Which hybrid weight stream a weight range's DPCM residuals come from: <= 4 levels w2, <= 8 w3, <= 16 w4, else w8.
fn hybrid_weight_side(levels: u32) -> (usize, u32) {
    if levels <= 4 {
        (hs::W2, 2)
    } else if levels <= 8 {
        (hs::W3, 4)
    } else if levels <= 16 {
        (hs::W4, 4)
    } else {
        (hs::W8, 8)
    }
}

/// `sd[i]`, or an internal error (side indices are constants of the profile).
fn sdm<'b, 'a>(
    sd: &'b mut [SimplifiedBitwiseDecoder<'a>],
    i: usize,
) -> Result<&'b mut SimplifiedBitwiseDecoder<'a>, XuastcError> {
    sd.get_mut(i).ok_or(XuastcError::Internal("side index"))
}

/// Reads one code of `width` bits (2, 4 or 8) from a side stream.
fn sget(d: &mut SimplifiedBitwiseDecoder<'_>, width: u32) -> u32 {
    if width == 8 { d.get_bits8() } else { d.get_bits(width) }
}

/// `ldr_cem`, the predictor's context fields (or the defaults CEM 8, 0, 0, 0, 0 without one).
fn pred_ctx(p: Option<&PrevBlockState>) -> (u32, u32, u32, u32, u32) {
    p.map_or((CEM_LDR_RGB_DIRECT, 0, 0, 0, 0), |s| {
        (s.base_cem_index, s.subset_index, s.ccs_index, s.grid_size, s.grid_aniso)
    })
}

/// A 2-bit context from the left and upper blocks' flags (a missing neighbour counts as 1).
fn ctx2(l: Option<&PrevBlockState>, u: Option<&PrevBlockState>, f: impl Fn(&PrevBlockState) -> bool) -> usize {
    usize::from(l.is_none_or(&f)) | (usize::from(u.is_none_or(&f)) << 1)
}

/// The DCT coefficient symbols of one plane read so far (C++ `dct_syms` + `begin/add/end_dct_coeffs`).
struct CoeffBuf {
    v: Vec<DctCoeff>,
}

impl CoeffBuf {
    fn push(&mut self, run: u32, coeff: i32) {
        #[allow(clippy::cast_possible_truncation)] // run < 64, |coeff| <= 256
        self.v.push(DctCoeff { num_zeros: run as u16, coeff: coeff as i16 });
    }
}

/// The arith decoder's models of one stripe. C++: the model locals of `xuastc_ldr_decode_arith_rows` (`basisu_transcoder.cpp`).
struct ArithModels {
    mode: ArithDataModel,
    solid: [ArithDataModel; 4],
    raw_endpoint: Vec<ArithDataModel>,
    dpcm_endpoint: Vec<ArithDataModel>,
    is_base_ofs: ArithBitModel,
    use_dct: [ArithBitModel; 4],
    use_dpcm_endpoints: ArithBitModel,
    cem: Vec<ArithDataModel>,
    subset: Vec<ArithDataModel>,
    ccs: Vec<ArithDataModel>,
    grid_size: Vec<ArithDataModel>,
    grid_aniso: Vec<ArithDataModel>,
    dct_run_len: ArithDataModel,
    dct_coeff_mag: ArithDataModel,
    weight_mean: Vec<ArithDataModel>,
    raw_weight: Vec<ArithDataModel>,
    endpoints_use_bc: [ArithBitModel; 4],
    endpoint_reuse_delta: ArithDataModel,
    config_reuse: Vec<ArithDataModel>,
    run_len: ArithGammaContexts,
    use_part_hash: [ArithBitModel; 4],
    part2_hash_index: ArithDataModel,
    part3_hash_index: ArithDataModel,
    submode_index: Vec<u16>,
    submode: Vec<ArithDataModel>,
}

const SUBMODE_MODEL_UNUSED: u16 = 0xFFFF;

impl ArithModels {
    fn new(hybrid: bool, primed: bool) -> Result<Self, XuastcError> {
        let m = |n: u32, fu: bool| ArithDataModel::new(n, fu).map_err(|_| XuastcError::Internal("model init"));
        let many = |count: usize, n: &dyn Fn(usize) -> u32| -> Result<Vec<ArithDataModel>, XuastcError> {
            (0..count).map(|i| m(n(i), false)).collect()
        };
        let levels = |r: u32| get_ise_levels(r).unwrap_or(0);
        #[allow(clippy::cast_possible_truncation)]
        let ep = |i: usize| levels(FIRST_VALID_ENDPOINT_ISE_RANGE + i as u32);
        #[allow(clippy::cast_possible_truncation)]
        let wl = |i: usize| levels(FIRST_VALID_WEIGHT_ISE_RANGE + i as u32);
        let mut s = Self {
            mode: m(6, false)?,
            solid: [m(256, true)?, m(256, true)?, m(256, true)?, m(256, true)?],
            raw_endpoint: many(TOTAL_ENDPOINT_ISE_RANGES as usize, &ep)?,
            dpcm_endpoint: many(TOTAL_ENDPOINT_ISE_RANGES as usize, &ep)?,
            is_base_ofs: ArithBitModel::default(),
            use_dct: [ArithBitModel::default(); 4],
            use_dpcm_endpoints: ArithBitModel::default(),
            cem: many(8, &|_| 14)?,
            subset: many(OTM_NUM_SUBSETS, &|_| 3)?,
            ccs: many(OTM_NUM_CCS, &|_| 5)?,
            grid_size: many(OTM_NUM_GRID_SIZES, &|_| 2)?,
            grid_aniso: many(OTM_NUM_GRID_ANISOS, &|_| 3)?,
            dct_run_len: ArithDataModel::default(),
            dct_coeff_mag: ArithDataModel::default(),
            weight_mean: vec![ArithDataModel::default(), ArithDataModel::default()],
            raw_weight: (0..TOTAL_WEIGHT_ISE_RANGES).map(|_| ArithDataModel::default()).collect(),
            endpoints_use_bc: [ArithBitModel::default(); 4],
            endpoint_reuse_delta: m(32, false)?,
            config_reuse: many(4, &|_| 4)?,
            run_len: ArithGammaContexts::default(),
            use_part_hash: [ArithBitModel::default(); 4],
            part2_hash_index: m(64, true)?,
            part3_hash_index: m(64, true)?,
            submode_index: vec![SUBMODE_MODEL_UNUSED; NUM_TM_GROUPS],
            submode: Vec::with_capacity(128),
        };
        if !hybrid {
            s.dct_run_len = m(65, false)?;
            s.dct_coeff_mag = m(255, false)?;
            s.weight_mean = vec![m(9, false)?, m(DCT_MEAN_LEVELS1, false)?];
            s.raw_weight = many(TOTAL_WEIGHT_ISE_RANGES as usize, &wl)?;
        }
        if primed {
            let singles = xuastc_ldr_prime_stripe_models(&mut XuastcLdrStripeArrayModels {
                solid_dpcm: &mut s.solid,
                endpoint_dpcm: &mut s.dpcm_endpoint,
                weight_dpcm: &mut s.raw_weight,
                cem: &mut s.cem,
                subset: &mut s.subset,
                ccs: &mut s.ccs,
                grid_size: &mut s.grid_size,
                grid_aniso: &mut s.grid_aniso,
                dct_mean: &mut s.weight_mean,
                config_reuse: &mut s.config_reuse,
                use_dct: &mut s.use_dct,
                use_bc: &mut s.endpoints_use_bc,
                use_part_hash: &mut s.use_part_hash,
            })
            .map_err(XuastcError::Priming)?;
            s.mode = singles.mode;
            s.dct_run_len = singles.dct_run_len;
            s.dct_coeff_mag = singles.dct_coeff_mag;
            s.endpoint_reuse_delta = singles.endpoint_reuse_delta;
            s.is_base_ofs = singles.is_base_ofs;
            s.use_dpcm_endpoints = singles.use_dpcm_endpoints;
        }
        Ok(s)
    }
}

/// `model[i]` (internal index, never data driven out of range).
fn mi<T>(v: &mut [T], i: usize) -> Result<&mut T, XuastcError> {
    v.get_mut(i).ok_or(XuastcError::Internal("model index"))
}

/// Decodes block rows of a full arith (`sides` = `None`) or hybrid (`sides` = the 9 decompressed side stream spans)
/// stripe from its bare arith section (no syntax byte, no legacy header). Returns the level header.
///
/// C++: `astc_ldr_t::xuastc_ldr_decode_arith_rows` (`basisu_transcoder.cpp`).
///
/// # Errors
/// Every rejection of the C++ core (R5-R10, R12-R30, R32) as [`XuastcError`].
#[allow(clippy::too_many_lines)]
#[allow(clippy::many_single_char_names)]
pub(crate) fn decode_arith_rows(
    arith: &[u8],
    sides: Option<&[&[u8]; HYBRID_NUM_SIDE]>,
    args: &RowArgs<'_>,
    sink: &mut dyn BlockSink,
) -> Result<LevelHeader, XuastcError> {
    let hybrid = sides.is_some();
    let empty: [&[u8]; HYBRID_NUM_SIDE] = [&[]; HYBRID_NUM_SIDE];
    let mut sd = sides.unwrap_or(&empty).map(SimplifiedBitwiseDecoder::new);

    if arith.len() < super::arith::ARITH_MIN_EXPECTED_DATA_BUF_SIZE {
        return Err(XuastcError::ArithDataTooSmall);
    }
    let mut dec = ArithDec::init(arith).map_err(|_| XuastcError::ArithDataTooSmall)?;
    let hdr = decode_arith_level_header(&mut dec)?;
    let (nbx, nby) = (hdr.num_blocks_x(), hdr.num_blocks_y());
    let first = args.first_row;
    if first >= nby || args.num_rows == 0 {
        return Err(XuastcError::InvalidRowRange);
    }
    let end = if args.num_rows >= nby - first { nby } else { first + args.num_rows };
    let bsi = hdr.block_size_index;
    let tms = TrialModes::get(bsi).ok_or(XuastcError::Internal("trial modes"))?;
    let gd = grid_dct(bsi)?;
    let use_dct = hdr.use_dct;
    let q = hdr.dct_q;

    let mut md = ArithModels::new(hybrid, args.primed)?;
    let mut log_rows: Ring<Slot, 8> = Ring::new(nbx)?;
    let mut states: Ring<PrevBlockState, 2> = Ring::new(nbx)?;
    let mut part2_hash = [-1i32; PART_HASH_SIZE];
    let mut part3_hash = [-1i32; PART_HASH_SIZE];
    let mut cur_run_len = 0u32;
    let mut coeffs = CoeffBuf { v: Vec::with_capacity(65) };

    // C++: basisu_transcoder.cpp (block row loop; stop flag).
    for by in first..end {
        if args.stop.is_some_and(|s| s.load(Ordering::Relaxed)) {
            return Err(STOPPED);
        }
        for bx in 0..nbx {
            let left = if bx > 0 { Some(*states.get(bx - 1, by)?) } else { None };
            let up = if by > first { Some(*states.get(bx, by - 1)?) } else { None };
            let diag = if bx > 0 && by > first { Some(*states.get(bx - 1, by - 1)?) } else { None };
            let pred_state = left.or(up);
            let mut ns = PrevBlockState::default();

            // C++: basisu_transcoder.cpp (run continuation, mode symbol, cMODE_RUN).
            // A) continuing a run, or B) the RUN command itself: copy the left (column 0: upper) block.
            let mode = if cur_run_len > 0 {
                5
            } else {
                let m = dec.decode_sym(&mut md.mode);
                if m == 5 {
                    if bx == 0 && by == first {
                        return Err(XuastcError::RunAtStripeStart { bx, by });
                    }
                    cur_run_len = dec.decode_gamma(&mut md.run_len);
                    if cur_run_len == 0 {
                        return Err(XuastcError::RunLengthZero { bx, by });
                    }
                    if cur_run_len > nbx - bx {
                        return Err(XuastcError::RunTooLong { bx, by, len: cur_run_len });
                    }
                }
                m
            };
            if mode == 5 {
                let src = if bx > 0 {
                    *log_rows.get(bx - 1, by)?
                } else if by > first {
                    *log_rows.get(bx, by - 1)?
                } else {
                    return Err(XuastcError::Internal("run without a neighbour"));
                };
                let ps = pred_state.ok_or(XuastcError::Internal("run without a neighbour"))?;
                sink.put(bx, by, &src.blk, BlockMeta { coding: BlockCoding::Run, dct: src.dct })?;
                log_rows.set(bx, by, src)?;
                ns = PrevBlockState { reused_full_cfg: true, ..ps };
                states.set(bx, by, ns)?;
                cur_run_len -= 1;
                continue;
            }

            let mut blk = LogAstcBlock::default();
            let coding;
            let tm_index: u32;
            match mode {
                0 => {
                    // SOLID
                    // C++: basisu_transcoder.cpp (cMODE_SOLID).
                    let pred = if bx > 0 {
                        Some(log_rows.get(bx - 1, by)?.blk)
                    } else if by > first {
                        Some(log_rows.get(bx, by - 1)?.blk)
                    } else {
                        None
                    };
                    let p = solid_predictor(pred.as_ref()).ok_or(XuastcError::EndpointPrediction { bx, by })?;
                    let dr = dec.decode_sym(mi(&mut md.solid, 0)?);
                    let dg = dec.decode_sym(mi(&mut md.solid, 1)?);
                    let db = dec.decode_sym(mi(&mut md.solid, 2)?);
                    let da = if hdr.has_alpha { Some(dec.decode_sym(mi(&mut md.solid, 3)?)) } else { None };
                    let sb = make_solid(p, [dr, dg, db], da);
                    sink.put(bx, by, &sb, BlockMeta { coding: BlockCoding::Solid, dct: false })?;
                    log_rows.set(bx, by, Slot { blk: sb, dct: false })?;
                    ns = PrevBlockState {
                        was_solid_color: true,
                        used_weight_dct: use_dct,
                        first_endpoint_uses_bc: true,
                        reused_full_cfg: false,
                        used_part_hash: true,
                        tm_index: -1,
                        base_cem_index: CEM_LDR_RGB_DIRECT,
                        subset_index: 0,
                        ccs_index: 0,
                        grid_size: 0,
                        grid_aniso: 0,
                    };
                    states.set(bx, by, ns)?;
                    continue;
                }
                2..=4 => {
                    // REUSE_CFG_ENDPOINTS_LEFT / UP / DIAG
                    // C++: basisu_transcoder.cpp (reuse a neighbour's config + endpoints).
                    let (dx, dy, st, c) = match mode {
                        2 => (1, 0, left, BlockCoding::ReuseLeft),
                        3 => (0, 1, up, BlockCoding::ReuseUp),
                        _ => (1, 1, diag, BlockCoding::ReuseDiag),
                    };
                    coding = c;
                    let Some(st) = st else { return Err(XuastcError::ReuseNeighborUnavailable { bx, by }) };
                    if st.tm_index < 0 {
                        return Err(XuastcError::ReuseNeighborSolid { bx, by });
                    }
                    let cfg = log_rows.get(bx - dx, by - dy)?.blk;
                    #[allow(clippy::cast_sign_loss)] // >= 0
                    {
                        tm_index = st.tm_index as u32;
                    }
                    let actual_cem = copy_cfg_from(&mut blk, &cfg)?;
                    ns = PrevBlockState {
                        tm_index: st.tm_index,
                        base_cem_index: st.base_cem_index,
                        subset_index: st.subset_index,
                        ccs_index: st.ccs_index,
                        grid_size: st.grid_size,
                        grid_aniso: st.grid_aniso,
                        used_part_hash: st.used_part_hash,
                        reused_full_cfg: true,
                        ..PrevBlockState::default()
                    };
                    if cem_supports_bc(actual_cem) {
                        ns.first_endpoint_uses_bc =
                            used_blue_contraction(actual_cem, &blk.endpoints, u32::from(blk.endpoint_ise_range))
                                .ok_or(XuastcError::EndpointPrediction { bx, by })?;
                    }
                }
                1 => {
                    // RAW
                    // C++: basisu_transcoder.cpp (cMODE_RAW).
                    coding = BlockCoding::Raw;
                    let rcfg = ctx2(left.as_ref(), up.as_ref(), |s| s.reused_full_cfg);
                    let cfg_reuse = dec.decode_sym(mi(&mut md.config_reuse, rcfg)?);
                    let actual_cem_raw;
                    // C++: basisu_transcoder.cpp (config reuse index; reuse from a neighbour).
                    if cfg_reuse < MAX_CONFIG_REUSE_NEIGHBORS {
                        let (dx, dy, st) = match cfg_reuse {
                            0 => (1, 0, left),
                            1 => (0, 1, up),
                            _ => (1, 1, diag),
                        };
                        let Some(st) = st else { return Err(XuastcError::ReuseNeighborUnavailable { bx, by }) };
                        if st.tm_index < 0 {
                            return Err(XuastcError::ReuseNeighborSolid { bx, by });
                        }
                        let cfg = log_rows.get(bx - dx, by - dy)?.blk;
                        #[allow(clippy::cast_sign_loss)]
                        {
                            tm_index = st.tm_index as u32;
                        }
                        blk.partition_id = cfg.partition_id;
                        actual_cem_raw = u32::from(cfg.color_endpoint_modes[0]);
                        ns = PrevBlockState {
                            tm_index: st.tm_index,
                            base_cem_index: st.base_cem_index,
                            subset_index: st.subset_index,
                            ccs_index: st.ccs_index,
                            grid_size: st.grid_size,
                            grid_aniso: st.grid_aniso,
                            used_part_hash: st.used_part_hash,
                            reused_full_cfg: true,
                            ..PrevBlockState::default()
                        };
                    } else {
                        // A new configuration
                        // C++: basisu_transcoder.cpp (decode the full ASTC config; submode models).
                        let (pc, ps, pk, pg, pa) = pred_ctx(pred_state.as_ref());
                        let cem_i = dec.decode_sym(mi(&mut md.cem, cem_to_ldrcem_index(pc))?);
                        let subset_i = dec.decode_sym(mi(&mut md.subset, ps as usize)?);
                        let ccs_i = dec.decode_sym(mi(&mut md.ccs, pk as usize)?);
                        let gs_i = dec.decode_sym(mi(&mut md.grid_size, pg as usize)?);
                        let ga_i = dec.decode_sym(mi(&mut md.grid_aniso, pa as usize)?);
                        let g = group_index(cem_i, subset_i, ccs_i, gs_i, ga_i)
                            .ok_or(XuastcError::Internal("group key"))?;
                        let modes = tms.groups.get(g).map_or(&[][..], Vec::as_slice);
                        let mut sub = 0u32;
                        if modes.len() > 1 {
                            let slot = mi(&mut md.submode_index, g)?;
                            if *slot == SUBMODE_MODEL_UNUSED {
                                md.submode.try_reserve(1).map_err(|_| XuastcError::OutOfMemory)?;
                                #[allow(clippy::cast_possible_truncation)] // <= 1260 models
                                {
                                    *slot = md.submode.len() as u16;
                                }
                                #[allow(clippy::cast_possible_truncation)] // group size <= 10311
                                md.submode.push(
                                    ArithDataModel::new(modes.len() as u32, true)
                                        .map_err(|_| XuastcError::Internal("submode model"))?,
                                );
                            }
                            let k = usize::from(*slot);
                            sub = dec.decode_sym(mi(&mut md.submode, k)?);
                        }
                        let Some(&t) = modes.get(sub as usize) else {
                            return Err(XuastcError::InvalidSubmode { bx, by });
                        };
                        tm_index = t;
                        #[allow(clippy::cast_possible_wrap)] // < 10311
                        {
                            ns.tm_index = t as i32;
                        }
                        ns.base_cem_index = cem_i;
                        ns.subset_index = subset_i;
                        ns.ccs_index = ccs_i;
                        ns.grid_size = gs_i;
                        ns.grid_aniso = ga_i;
                        ns.reused_full_cfg = false;
                        let tm = *tms.modes.get(tm_index as usize).ok_or(XuastcError::InvalidTrialMode {
                            bx,
                            by,
                            tm_index,
                        })?;
                        let mut ac = tm.cem;
                        // C++: basisu_transcoder.cpp (is_base_ofs bit).
                        if (tm.cem == CEM_LDR_RGB_DIRECT || tm.cem == CEM_LDR_RGBA_DIRECT)
                            && dec.decode_bit(&mut md.is_base_ofs) != 0
                        {
                            ac = if tm.cem == CEM_LDR_RGB_DIRECT {
                                CEM_LDR_RGB_BASE_PLUS_OFFSET
                            } else {
                                CEM_LDR_RGBA_BASE_PLUS_OFFSET
                            };
                        }
                        actual_cem_raw = ac;
                        // C++: basisu_transcoder.cpp (partition: hash flag, unique index -> seed).
                        if tm.num_parts > 1 {
                            let total_unique = get_total_unique_patterns(bsi, tm.num_parts);
                            let pctx = ctx2(left.as_ref(), up.as_ref(), |s| s.used_part_hash);
                            let hit = dec.decode_bit(mi(&mut md.use_part_hash, pctx)?) != 0;
                            let table = if tm.num_parts == 2 { &mut part2_hash } else { &mut part3_hash };
                            let u: u32;
                            if hit {
                                let model =
                                    if tm.num_parts == 2 { &mut md.part2_hash_index } else { &mut md.part3_hash_index };
                                let h = dec.decode_sym(model) as usize;
                                let e = *table.get(h).ok_or(XuastcError::Internal("hash index"))?;
                                if e < 0 {
                                    return Err(XuastcError::PartHashEmpty { bx, by });
                                }
                                #[allow(clippy::cast_sign_loss)]
                                {
                                    u = e as u32;
                                }
                                ns.used_part_hash = true;
                            } else {
                                u = dec.decode_truncated_binary(total_unique);
                                // PORTING NOTE: i32 slots (-1 = empty); keep the i32 <-> u32 casts exact.
                                #[allow(clippy::cast_possible_wrap)] // C++ (int) store; compared < 0 only if >= 2^31
                                {
                                    *table.get_mut(part_hash_index(u)).ok_or(XuastcError::Internal("hash"))? = u as i32;
                                }
                                ns.used_part_hash = false;
                            }
                            if u >= total_unique {
                                return Err(XuastcError::InvalidPartitionPattern { bx, by });
                            }
                            blk.partition_id = unique_pat_index_to_part_seed(bsi, tm.num_parts, u)
                                .ok_or(XuastcError::InvalidPartitionPattern { bx, by })?;
                        } else {
                            ns.used_part_hash = true;
                        }
                    }
                    let tm =
                        *tms.modes.get(tm_index as usize).ok_or(XuastcError::InvalidTrialMode { bx, by, tm_index })?;
                    let actual_cem = actual_cem_raw;
                    let bc_ok = cem_supports_bc(actual_cem);
                    let nv = get_num_cem_values(actual_cem) as usize;
                    apply_trial_mode(&mut blk, &tm, actual_cem);

                    // Endpoints
                    // C++: basisu_transcoder.cpp (DPCM flag; raw endpoints, DPCM).
                    let er = u32::from(blk.endpoint_ise_range);
                    let ri = (er - FIRST_VALID_ENDPOINT_ISE_RANGE) as usize;
                    if dec.decode_bit(&mut md.use_dpcm_endpoints) == 0 {
                        let model = mi(&mut md.raw_endpoint, ri)?;
                        for i in 0..(tm.num_parts as usize * nv) {
                            #[allow(clippy::cast_possible_truncation)] // < levels <= 256
                            let v = dec.decode_sym(model) as u8;
                            *blk.endpoints.get_mut(i).ok_or(XuastcError::Internal("endpoint index"))? = v;
                        }
                    } else {
                        // C++: basisu_transcoder.cpp (endpoint DPCM).
                        let idx = dec.decode_sym(&mut md.endpoint_reuse_delta) as usize;
                        let &(ddx, ddy) = G_REUSE_XY_DELTAS.get(idx).ok_or(XuastcError::Internal("reuse delta"))?;
                        #[allow(clippy::cast_possible_wrap)]
                        let (rx, ry) = (bx as i32 + ddx, by as i32 + ddy);
                        #[allow(clippy::cast_possible_wrap)]
                        if rx < 0 || ry < first as i32 || rx >= nbx as i32 || ry >= nby as i32 {
                            return Err(XuastcError::EndpointReuseOutside { bx, by });
                        }
                        #[allow(clippy::cast_sign_loss)]
                        let pred = log_rows.get(rx as u32, ry as u32)?.blk;
                        if pred.solid_color_flag_ldr {
                            return Err(XuastcError::EndpointReuseSolid { bx, by });
                        }
                        let bctx = ctx2(left.as_ref(), up.as_ref(), |s| s.first_endpoint_uses_bc);
                        let mut use_bc = [false; MAX_PARTITIONS as usize];
                        if bc_ok {
                            for u in use_bc.iter_mut().take(usize::from(blk.num_partitions)) {
                                *u = dec.decode_bit(mi(&mut md.endpoints_use_bc, bctx)?) != 0;
                            }
                        }
                        let predicted = predict_endpoints(&pred, &blk, use_bc, (bx, by))?;
                        let model = mi(&mut md.dpcm_endpoint, ri)?;
                        apply_endpoint_dpcm(&mut blk, &predicted, tm.num_parts, nv, || dec.decode_sym(model))?;
                    }
                    if bc_ok {
                        ns.first_endpoint_uses_bc = used_blue_contraction(actual_cem, &blk.endpoints, er)
                            .ok_or(XuastcError::EndpointPrediction { bx, by })?;
                    }
                }
                _ => return Err(XuastcError::InvalidMode { bx, by }),
            }

            // Weights (RAW and REUSE)
            // C++: basisu_transcoder.cpp (decode weights; use_dct context).
            let tm = *tms.modes.get(tm_index as usize).ok_or(XuastcError::InvalidTrialMode { bx, by, tm_index })?;
            let planes: u32 = if tm.ccs_index >= 0 { 2 } else { 1 };
            let total_weights = tm.grid_width * tm.grid_height;
            let dctx = ctx2(left.as_ref(), up.as_ref(), |s| s.used_weight_dct);
            let block_dct = use_dct && dec.decode_bit(mi(&mut md.use_dct, if use_dct { dctx } else { 0 })?) != 0;
            let wr = u32::from(blk.weight_ise_range);
            if block_dct {
                // C++: basisu_transcoder.cpp (hybrid DCT, arith DCT).
                ns.used_weight_dct = true;
                let dc_levels = if wr <= BISE_8_LEVELS { 9 } else { DCT_MEAN_LEVELS1 };
                for plane in 0..planes {
                    coeffs.v.clear();
                    let dc_sym = if hybrid {
                        if dc_levels == DCT_MEAN_LEVELS1 {
                            sd[hs::MEAN1].get_bits8()
                        } else {
                            sd[hs::MEAN0].get_bits4()
                        }
                    } else {
                        dec.decode_sym(mi(&mut md.weight_mean, usize::from(dc_levels == DCT_MEAN_LEVELS1))?)
                    };
                    let mut z = 1u32;
                    while z < total_weights {
                        let run = if hybrid { sd[hs::RUN].get_bits8() } else { dec.decode_sym(&mut md.dct_run_len) };
                        if run == DCT_RUN_LEN_EOB {
                            break;
                        }
                        z += run;
                        if z >= total_weights {
                            return Err(XuastcError::DctRunOverflow { bx, by });
                        }
                        let (sign, mag) = if hybrid {
                            let s = sd[hs::SIGN].get_bits1();
                            (s, sd[hs::COEFF].get_bits8() + 1)
                        } else {
                            let s = dec.get_bit();
                            (s, dec.decode_sym(&mut md.dct_coeff_mag) + 1)
                        };
                        #[allow(clippy::cast_possible_wrap)] // <= 256
                        let c = if sign != 0 { -(mag as i32) } else { mag as i32 };
                        coeffs.push(run, c);
                        z += 1;
                    }
                    decode_dct_plane(gd, q, &mut blk, plane, dc_sym, &coeffs.v, (bx, by))?;
                }
            } else {
                // C++: basisu_transcoder.cpp (hybrid weight DPCM, arith weight DPCM).
                let levels = get_ise_levels(wr).ok_or(XuastcError::Internal("weight range"))?;
                let wtab = G_DEQUANT_TABLES.get_weight_tab(wr).ok_or(XuastcError::Internal("weight range"))?;
                let (side, width) = hybrid_weight_side(levels);
                for plane in 0..planes {
                    let mut prev = levels / 2;
                    for i in 0..total_weights {
                        let r = if hybrid {
                            sget(sdm(&mut sd, side)?, width)
                        } else {
                            dec.decode_sym(mi(&mut md.raw_weight, (wr - FIRST_VALID_WEIGHT_ISE_RANGE) as usize)?)
                        };
                        let w = dpcm_wrap_add(prev, r, levels);
                        prev = w;
                        *blk.weights
                            .get_mut((plane + i * planes) as usize)
                            .ok_or(XuastcError::Internal("weight index"))? =
                            *wtab.rank_to_ise.get(w as usize).ok_or(XuastcError::Internal("rank"))?;
                    }
                }
            }
            sink.put(bx, by, &blk, BlockMeta { coding, dct: block_dct })?;
            log_rows.set(bx, by, Slot { blk, dct: block_dct })?;
            states.set(bx, by, ns)?;
        }
        // C++: basisu_transcoder.cpp (hybrid side stream overrun, checked once per row).
        if sd.iter().any(SimplifiedBitwiseDecoder::overrun) {
            return Err(XuastcError::SideStreamOverrun { by });
        }
    }
    // C++: basisu_transcoder.cpp (final sync marker).
    let sync = dec.get_bits(8);
    if sync != FINAL_SYNC_MARKER {
        return Err(XuastcError::FinalSyncMismatch { value: sync });
    }
    if hybrid && args.exact_side_spans && !sd.iter().all(SimplifiedBitwiseDecoder::at_end) {
        return Err(XuastcError::SpansNotConsumed { stripe: args.stripe_index });
    }
    Ok(hdr)
}

/// Decodes block rows of a full Zstd stripe from its `raw_bits` section and its 19 decompressed side stream spans.
/// Returns the level header.
///
/// C++: `astc_ldr_t::xuastc_ldr_decode_full_zstd_rows` (`basisu_transcoder.cpp`).
///
/// # Errors
/// Every rejection of the C++ core (R6-R10, R13, R15-R17, R19, R21-R26, R29-R32) as [`XuastcError`].
#[allow(clippy::too_many_lines)]
#[allow(clippy::many_single_char_names)]
pub(crate) fn decode_full_zstd_rows(
    raw_bits: &[u8],
    sides: &[&[u8]; FULL_ZSTD_NUM_SIDE],
    args: &RowArgs<'_>,
    sink: &mut dyn BlockSink,
) -> Result<LevelHeader, XuastcError> {
    let mut rb = BitwiseDecoder::new(raw_bits);
    let mut sd = sides.map(SimplifiedBitwiseDecoder::new);
    let hdr = decode_full_zstd_level_header(&mut rb)?;
    let (nbx, nby) = (hdr.num_blocks_x(), hdr.num_blocks_y());
    let first = args.first_row;
    if first >= nby || args.num_rows == 0 {
        return Err(XuastcError::InvalidRowRange);
    }
    let end = if args.num_rows >= nby - first { nby } else { first + args.num_rows };
    let bsi = hdr.block_size_index;
    let tms = TrialModes::get(bsi).ok_or(XuastcError::Internal("trial modes"))?;
    #[allow(clippy::cast_possible_truncation)] // <= 10311
    let num_tms = tms.modes.len() as u32;
    let gd = grid_dct(bsi)?;
    let q = hdr.dct_q;

    let mut log_rows: Ring<Slot, 8> = Ring::new(nbx)?;
    // prev_block_state_full_zstd: just tm_index (-1 = solid)
    let mut states: Ring<i32, 2> = Ring::new(nbx)?;
    let mut part2_hash = [-1i32; PART_HASH_SIZE];
    let mut part3_hash = [-1i32; PART_HASH_SIZE];
    let mut tm_hash = [-1i32; TM_HASH_SIZE];
    let mut cur_run_len = 0u32;
    let mut coeffs = CoeffBuf { v: Vec::with_capacity(65) };

    // C++: basisu_transcoder.cpp (block row loop; stop flag).
    for by in first..end {
        if args.stop.is_some_and(|s| s.load(Ordering::Relaxed)) {
            return Err(STOPPED);
        }
        for bx in 0..nbx {
            let left = if bx > 0 { Some(*states.get(bx - 1, by)?) } else { None };
            let up = if by > first { Some(*states.get(bx, by - 1)?) } else { None };

            // C++: basisu_transcoder.cpp (run continuation, cMODE_RUN).
            let mode_byte = if cur_run_len > 0 { None } else { Some(sd[zs::MODE].get_bits8()) };
            let is_run = match mode_byte {
                None => true,
                Some(m) if (m & 3) == 1 => {
                    cur_run_len = 1 + (m >> 2);
                    if bx == 0 && by == first {
                        return Err(XuastcError::RunAtStripeStart { bx, by });
                    }
                    if cur_run_len > nbx - bx {
                        return Err(XuastcError::RunTooLong { bx, by, len: cur_run_len });
                    }
                    true
                }
                Some(_) => false,
            };
            if is_run {
                let src = if bx > 0 {
                    *log_rows.get(bx - 1, by)?
                } else if by > first {
                    *log_rows.get(bx, by - 1)?
                } else {
                    return Err(XuastcError::Internal("run without a neighbour"));
                };
                let ps = left.or(up).ok_or(XuastcError::Internal("run without a neighbour"))?;
                sink.put(bx, by, &src.blk, BlockMeta { coding: BlockCoding::Run, dct: src.dct })?;
                log_rows.set(bx, by, src)?;
                states.set(bx, by, ps)?;
                cur_run_len -= 1;
                continue;
            }
            let mode_byte = mode_byte.unwrap_or(0);
            let diag = if bx > 0 && by > first { Some(*states.get(bx - 1, by - 1)?) } else { None };

            if (mode_byte & 15) == 0b0011 {
                // SOLID
                // C++: basisu_transcoder.cpp (cMODE_SOLID).
                let pred = if bx > 0 {
                    Some(log_rows.get(bx - 1, by)?.blk)
                } else if by > first {
                    Some(log_rows.get(bx, by - 1)?.blk)
                } else {
                    None
                };
                let p = solid_predictor(pred.as_ref()).ok_or(XuastcError::EndpointPrediction { bx, by })?;
                let s = &mut sd[zs::SOLID];
                let dr = s.get_bits8();
                let dg = s.get_bits8();
                let db = s.get_bits8();
                let da = if hdr.has_alpha { Some(s.get_bits8()) } else { None };
                let sb = make_solid(p, [dr, dg, db], da);
                sink.put(bx, by, &sb, BlockMeta { coding: BlockCoding::Solid, dct: false })?;
                log_rows.set(bx, by, Slot { blk: sb, dct: false })?;
                states.set(bx, by, -1)?;
                continue;
            }

            let mut blk = LogAstcBlock::default();
            let tm_index: u32;
            let coding;
            if (mode_byte & 1) == 0 {
                // RAW
                // C++: basisu_transcoder.cpp (raw; config reuse index).
                coding = BlockCoding::Raw;
                let cfg_reuse = (mode_byte >> 1) & 3;
                let actual_cem;
                if cfg_reuse < 3 {
                    let (dx, dy, st) = match cfg_reuse {
                        0 => (1, 0, left),
                        1 => (0, 1, up),
                        _ => (1, 1, diag),
                    };
                    let Some(st) = st else { return Err(XuastcError::ReuseNeighborUnavailable { bx, by }) };
                    if st < 0 {
                        return Err(XuastcError::ReuseNeighborSolid { bx, by });
                    }
                    let cfg = log_rows.get(bx - dx, by - dy)?.blk;
                    #[allow(clippy::cast_sign_loss)]
                    {
                        tm_index = st as u32;
                    }
                    blk.partition_id = cfg.partition_id;
                    actual_cem = u32::from(cfg.color_endpoint_modes[0]);
                } else {
                    // C++: basisu_transcoder.cpp (new config: TM hash).
                    let t = if mode_byte & mb::TM_HASH_HIT != 0 {
                        let h = rb.get_bits(TM_HASH_BITS) as usize;
                        // PORTING NOTE: i32 slots (-1 = empty); keep the i32 <-> u32 casts exact.
                        // a -1 slot reads as 0xFFFFFFFF and fails the range check (C++ quirk kept)
                        #[allow(clippy::cast_sign_loss)]
                        let v = *tm_hash.get(h).ok_or(XuastcError::Internal("tm hash"))? as u32;
                        v
                    } else {
                        let v = rb.decode_truncated_binary(num_tms);
                        #[allow(clippy::cast_possible_wrap)]
                        {
                            *tm_hash.get_mut(tm_hash_index(v)).ok_or(XuastcError::Internal("tm hash"))? = v as i32;
                        }
                        v
                    };
                    if t >= num_tms {
                        return Err(XuastcError::InvalidTrialMode { bx, by, tm_index: t });
                    }
                    tm_index = t;
                    let tm = *tms.modes.get(t as usize).ok_or(XuastcError::InvalidTrialMode { bx, by, tm_index: t })?;
                    let mut ac = tm.cem;
                    // C++: basisu_transcoder.cpp (is_base_ofs flag).
                    if (tm.cem == CEM_LDR_RGB_DIRECT || tm.cem == CEM_LDR_RGBA_DIRECT)
                        && (mode_byte & mb::IS_BASE_OFS) != 0
                    {
                        ac = if tm.cem == CEM_LDR_RGB_DIRECT {
                            CEM_LDR_RGB_BASE_PLUS_OFFSET
                        } else {
                            CEM_LDR_RGBA_BASE_PLUS_OFFSET
                        };
                    }
                    actual_cem = ac;
                    // C++: basisu_transcoder.cpp (partition: hash hit).
                    if tm.num_parts > 1 {
                        let total_unique = get_total_unique_patterns(bsi, tm.num_parts);
                        let table = if tm.num_parts == 2 { &mut part2_hash } else { &mut part3_hash };
                        let u = if mode_byte & mb::PART_HASH_HIT != 0 {
                            let h = rb.get_bits(PART_HASH_BITS) as usize;
                            // PORTING NOTE: i32 slots (-1 = empty); keep the i32 <-> u32 casts exact.
                            #[allow(clippy::cast_sign_loss)] // -1 -> 0xFFFFFFFF, rejected below
                            let v = *table.get(h).ok_or(XuastcError::Internal("hash"))? as u32;
                            v
                        } else {
                            let v = rb.decode_truncated_binary(total_unique);
                            #[allow(clippy::cast_possible_wrap)]
                            {
                                *table.get_mut(part_hash_index(v)).ok_or(XuastcError::Internal("hash"))? = v as i32;
                            }
                            v
                        };
                        if u >= total_unique {
                            return Err(XuastcError::InvalidPartitionPattern { bx, by });
                        }
                        blk.partition_id = unique_pat_index_to_part_seed(bsi, tm.num_parts, u)
                            .ok_or(XuastcError::InvalidPartitionPattern { bx, by })?;
                    }
                }
                let tm = *tms.modes.get(tm_index as usize).ok_or(XuastcError::InvalidTrialMode { bx, by, tm_index })?;
                let bc_ok = cem_supports_bc(actual_cem);
                let nv = get_num_cem_values(actual_cem) as usize;
                apply_trial_mode(&mut blk, &tm, actual_cem);
                let er = u32::from(blk.endpoint_ise_range);
                // C++: basisu_transcoder.cpp (endpoints: DPCM, raw `decode_values`).
                if mode_byte & mb::DPCM_ENDPOINTS != 0 {
                    let idx = sd[zs::REUSE].get_bits8() as usize;
                    let Some(&(ddx, ddy)) = G_REUSE_XY_DELTAS.get(idx) else {
                        return Err(XuastcError::InvalidEndpointReuseIndex { bx, by });
                    };
                    #[allow(clippy::cast_possible_wrap)]
                    let (rx, ry) = (bx as i32 + ddx, by as i32 + ddy);
                    #[allow(clippy::cast_possible_wrap)]
                    if rx < 0 || ry < first as i32 || rx >= nbx as i32 || ry >= nby as i32 {
                        return Err(XuastcError::EndpointReuseOutside { bx, by });
                    }
                    #[allow(clippy::cast_sign_loss)]
                    let pred = log_rows.get(rx as u32, ry as u32)?.blk;
                    if pred.solid_color_flag_ldr {
                        return Err(XuastcError::EndpointReuseSolid { bx, by });
                    }
                    let mut use_bc = [false; MAX_PARTITIONS as usize];
                    if bc_ok {
                        for u in use_bc.iter_mut().take(usize::from(blk.num_partitions)) {
                            *u = sd[zs::USE_BC].get_bits1() != 0;
                        }
                    }
                    let predicted = predict_endpoints(&pred, &blk, use_bc, (bx, by))?;
                    let levels = get_ise_levels(er).ok_or(XuastcError::Internal("endpoint range"))?;
                    let (side, width) = if levels <= 8 {
                        (zs::EP3, 4)
                    } else if levels <= 16 {
                        (zs::EP4, 4)
                    } else if levels <= 32 {
                        (zs::EP5, 8)
                    } else if levels <= 64 {
                        (zs::EP6, 8)
                    } else if levels <= 128 {
                        (zs::EP7, 8)
                    } else {
                        (zs::EP8, 8)
                    };
                    let s = sdm(&mut sd, side)?;
                    apply_endpoint_dpcm(&mut blk, &predicted, tm.num_parts, nv, || sget(s, width))?;
                } else {
                    decode_values(&mut rb, tm.num_parts as usize * nv, er, &mut blk.endpoints)?;
                }
            } else if (mode_byte & 15) >= 0b0111 {
                // REUSE_CFG_ENDPOINTS_LEFT / UP / DIAG
                // C++: basisu_transcoder.cpp (reuse a neighbour's config + endpoints + partition id).
                let (dx, dy, st, c) = match ((mode_byte >> 2) & 3).wrapping_sub(1) {
                    0 => (1, 0, left, BlockCoding::ReuseLeft),
                    1 => (0, 1, up, BlockCoding::ReuseUp),
                    _ => (1, 1, diag, BlockCoding::ReuseDiag),
                };
                coding = c;
                let Some(st) = st else { return Err(XuastcError::ReuseNeighborUnavailable { bx, by }) };
                if st < 0 {
                    return Err(XuastcError::ReuseNeighborSolid { bx, by });
                }
                let cfg = log_rows.get(bx - dx, by - dy)?.blk;
                #[allow(clippy::cast_sign_loss)]
                {
                    tm_index = st as u32;
                }
                copy_cfg_from(&mut blk, &cfg)?;
            } else {
                return Err(XuastcError::InvalidMode { bx, by });
            }

            // Weights
            // C++: basisu_transcoder.cpp (decode weights; DCT flag).
            let tm = *tms.modes.get(tm_index as usize).ok_or(XuastcError::InvalidTrialMode { bx, by, tm_index })?;
            let planes: u32 = if tm.ccs_index >= 0 { 2 } else { 1 };
            let total_weights = tm.grid_width * tm.grid_height;
            let block_dct = hdr.use_dct && (mode_byte & mb::USE_DCT) != 0;
            let wr = u32::from(blk.weight_ise_range);
            if block_dct {
                // C++: basisu_transcoder.cpp (DCT coefficients; IDCT).
                let dc_levels = if wr <= BISE_8_LEVELS { 9 } else { DCT_MEAN_LEVELS1 };
                for plane in 0..planes {
                    coeffs.v.clear();
                    let dc_sym = if dc_levels == DCT_MEAN_LEVELS1 {
                        sd[zs::MEAN1].get_bits8()
                    } else {
                        sd[zs::MEAN0].get_bits4()
                    };
                    let mut z = 1u32;
                    while z < total_weights {
                        let run = sd[zs::RUN].get_bits8();
                        if run == DCT_RUN_LEN_EOB {
                            break;
                        }
                        z += run;
                        if z >= total_weights {
                            return Err(XuastcError::DctRunOverflow { bx, by });
                        }
                        let sign = sd[zs::SIGN].get_bits1();
                        let mag = sd[zs::COEFF].get_bits8() + 1;
                        #[allow(clippy::cast_possible_wrap)] // <= 256
                        let c = if sign != 0 { -(mag as i32) } else { mag as i32 };
                        coeffs.push(run, c);
                        z += 1;
                    }
                    decode_dct_plane(gd, q, &mut blk, plane, dc_sym, &coeffs.v, (bx, by))?;
                }
            } else {
                // C++: basisu_transcoder.cpp (weight grid DPCM).
                let levels = get_ise_levels(wr).ok_or(XuastcError::Internal("weight range"))?;
                let wtab = G_DEQUANT_TABLES.get_weight_tab(wr).ok_or(XuastcError::Internal("weight range"))?;
                // < 4 and == 4: w2; < 8, == 8: w3 (nibbles); < 16, == 16: w4; else w8 (power-of-2 masks = the wrap)
                let (side, width) = if levels <= 4 {
                    (zs::W2, 2)
                } else if levels <= 8 {
                    (zs::W3, 4)
                } else if levels <= 16 {
                    (zs::W4, 4)
                } else {
                    (zs::W8, 8)
                };
                for plane in 0..planes {
                    let mut prev = levels / 2;
                    for i in 0..total_weights {
                        let r = sget(sdm(&mut sd, side)?, width);
                        let w = dpcm_wrap_add(prev, r, levels);
                        prev = w;
                        *blk.weights
                            .get_mut((plane + i * planes) as usize)
                            .ok_or(XuastcError::Internal("weight index"))? =
                            *wtab.rank_to_ise.get(w as usize).ok_or(XuastcError::Internal("rank"))?;
                    }
                }
            }
            sink.put(bx, by, &blk, BlockMeta { coding, dct: block_dct })?;
            log_rows.set(bx, by, Slot { blk, dct: block_dct })?;
            #[allow(clippy::cast_possible_wrap)]
            states.set(bx, by, tm_index as i32)?;
        }
        // C++: basisu_transcoder.cpp (stream overrun, checked once per row).
        if sd.iter().any(SimplifiedBitwiseDecoder::overrun) {
            return Err(XuastcError::SideStreamOverrun { by });
        }
    }
    // C++: basisu_transcoder.cpp (final sync, mode stream consumed, exact side spans).
    let sync = rb.get_bits(8);
    if sync != FINAL_SYNC_MARKER {
        return Err(XuastcError::FinalSyncMismatch { value: sync });
    }
    if !sd[zs::MODE].at_end() {
        return Err(XuastcError::ModeStreamNotConsumed);
    }
    if args.exact_side_spans && !(rb.at_end() && sd.iter().all(SimplifiedBitwiseDecoder::at_end)) {
        return Err(XuastcError::SpansNotConsumed { stripe: args.stripe_index });
    }
    Ok(hdr)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn wrap_add_matches_cpp() {
        // C++ dpcm_wrap_add: one conditional subtract, then % for anything still out of range
        for levels in 1..=64u32 {
            for a in 0..levels {
                for b in 0..300u32 {
                    let mut s = a + b;
                    if s >= levels {
                        s -= levels;
                    }
                    if s >= levels {
                        s %= levels;
                    }
                    assert_eq!(dpcm_wrap_add(a, b, levels), s);
                }
            }
        }
    }

    #[test]
    fn full_zstd_level_header_rejects_zero_dimensions() {
        // Pack LSB-first: marker(5)=HEADER_MARKER (0x01), bsi(4)=0 (4x4), srgb(1)=0, width(16), height(16), has_alpha(1)=0, use_dct(1)=0.
        let pack_hdr = |width: u32, height: u32| -> [u8; 8] {
            let bits: u64 = u64::from(HEADER_MARKER) | (u64::from(width) << 10) | (u64::from(height) << 26);
            bits.to_le_bytes()
        };
        for &(w, h) in &[(0u32, 4u32), (4, 0), (0, 0)] {
            let buf = pack_hdr(w, h);
            let mut rb = BitwiseDecoder::new(&buf);
            assert_eq!(
                decode_full_zstd_level_header(&mut rb),
                Err(XuastcError::InvalidDimensions { width: w, height: h }),
                "expected InvalidDimensions for {w}x{h}"
            );
        }
        let ok_buf = pack_hdr(4, 4);
        let mut rb = BitwiseDecoder::new(&ok_buf);
        let hdr = decode_full_zstd_level_header(&mut rb).unwrap();
        assert_eq!((hdr.width, hdr.height, hdr.num_blocks_x(), hdr.num_blocks_y()), (4, 4, 1, 1));
    }

    #[test]
    fn decode_values_all_in_range() {
        // every bit pattern of a few bytes decodes to values below the level count, for every endpoint range
        for range in 4..=20u32 {
            let levels = get_ise_levels(range).unwrap();
            for seed in 0..200u32 {
                #[allow(clippy::cast_possible_truncation)]
                let bytes: Vec<u8> = (0..32).map(|i| (seed.wrapping_mul(2_654_435_761) >> (i % 24)) as u8).collect();
                for total in [1usize, 2, 3, 4, 5, 6, 8, 12, 16, 18] {
                    let mut rb = BitwiseDecoder::new(&bytes);
                    let mut out = [0u8; 18];
                    decode_values(&mut rb, total, range, &mut out).unwrap();
                    assert!(out[..total].iter().all(|&v| u32::from(v) < levels), "range {range} total {total}");
                }
            }
        }
    }
}
