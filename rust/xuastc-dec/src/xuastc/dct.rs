// dct.rs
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

//! XUASTC LDR DCT weight-grid reconstruction (wiki `XUASTC-LDR-Weight-Grid-DCT.md`).
//!
//! Given one weight plane's decoded DCT symbols (the DC symbol and the `(zero run, coefficient)` pairs), the global DCT
//! quality `q` and the plane's endpoint span, [`GridWeightDct::decode_block_weights`] rebuilds the plane's weight grid
//! as values in `0..=64`.
//!
//! C++: `basist::astc_ldr_t::grid_weight_dct` (`basisu_transcoder.cpp`, `basisu_transcoder_internal.h`).
//!
//! # What is exact and what is not
//! The integer parts follow the C++ exactly: the grid-dimension and plane checks, the zigzag order, the replay of the
//! zero runs (coefficient placement, the run overflow rejection and the "run reaches the end" stop), the JPEG quant
//! table's bilinear sampling indices, and the final `int(w + 0.5)` clamped to `[0, 64]` (applied to the f32 value).
//!
//! The floating point math of the DCT path is NOT required to be bit-exact by the spec ("like JPEG"), but this module
//! follows C++ `basisu_idct_scalar.h` (`idct_2d_scalar` / `idct_weight_index_scalar`) operation for operation, matching
//! both the C++ scalar and SIMD (SSE 4.1 / NEON / WASM SIMD) paths bit-for-bit (0 ULP):
//! * IEEE f32 everywhere, the reference code's constants, operation order and parenthesisation, never a fused
//!   multiply-add (Rust never contracts `a * b + c` by itself);
//! * [`compute_level_scale`] and the quant step `L` ([`GridWeightDct::sample_quant_table_precomputed`]);
//! * the dead-zone dequantization `(float)c * (float)L` / `0.5f * L + |c| * L` and the DC mean, an f32 division
//!   `(float)dc / scale` (exact for every symbol a stream can hold);
//! * the sparse outer-product IDCT of `basisu_idct_scalar.h`: AC coefficients are accumulated in zigzag decode order
//!   as outer products `cb[x] * (cy[y] * val)` with `0.0f32 + (s0 * cb)` signed-zero canonicalization, using the C++
//!   compiled-in f32 constants (`dct_basis.rs`);
//! * the final `(int)((mean + idct) + 0.5f)` clamped to `[0, 64]`.
//!
//! PORTING NOTE: every `+ - * /` here is one f32 operation. Python: round to f32 after EACH op (`struct` `f`,
//! `array("f")` or numpy `float32`); JS: `Math.fround` after each op; Go: `float32(...)` around every product so
//! it is not fused into an FMA; C#: `float` does not contract under CoreCLR/Mono JITs, **but** Unity IL2CPP compiles
//! generated C++ with Clang (`-ffp-contract=on` by default) and Unity Burst `FloatMode.Fast` permits FMA contraction,
//! so C# ports targeting Unity must run a runtime FP-contraction check (or guard) and avoid `FloatMode.Fast`.
//! `sqrtf`: the f32-rounded, correctly rounded square root. The constants are f32: port their bit patterns (`dct_basis.rs`).
//!
//! Because C++ scalar and SIMD (SSE 4.1 / NEON / WASM SIMD) both use the same outer-product summation order with FP
//! contraction disabled, all three agree bit-for-bit across all 87 weight-grid dimensions; only x87 or FMA-contracting
//! C++ builds can differ. Inputs whose f32 sums overflow or lose all precision (coefficient magnitudes far beyond the
//! streams' 256) give unspecified but clamped weights on both sides; real streams never come close (every dequantized
//! value is below 2^24).
//!
//! The run replay's reject ([`DctError::RunOverflow`]) and its silent stop when a run reaches the end are kept for
//! parity with the C++ function, but they cannot be reached from a valid stream: the block decoder (C++
//! `basisu_transcoder.cpp`, Zstd and arithmetic paths) rejects `position + run >= weights` and stops at the EOB symbol itself,
//! before this function runs. The Rust block decoder must implement those checks.
//!
//! The span input (endpoint path, not this module) reproduces the C++ `get_max_span_len` quirk: every partition is
//! decoded with partition 0's CEM (`m_color_endpoint_modes[0]`) and its value count (`basisu_transcoder.cpp`). It is implemented in
//! `block_dec.rs`, `get_max_span_len`.
//!
//! No `unsafe`, no panics on any input (all array accesses are checked or bounded by construction), no allocation.

use super::dct_basis::basis;
use crate::astc_helpers::{self, BISE_8_LEVELS, MAX_BLOCK_DIM, MIN_BLOCK_DIM, MIN_GRID_DIM};
use core::fmt;

/// Largest number of weights in an ASTC weight grid (all planes together).
///
/// C++: `astc_helpers::MAX_GRID_WEIGHTS` (`basisu_astc_helpers.h`)
pub const MAX_GRID_WEIGHTS: usize = astc_helpers::MAX_GRID_WEIGHTS as usize;

/// The largest final weight value (weights are reconstructed in `0..=64`, then mapped to ISE symbols by the caller).
pub const MAX_WEIGHT_VALUE: u8 = 64;

/// [`MAX_GRID_WEIGHTS`] as a `u32`.
const MAX_GRID_WEIGHTS_U32: u32 = astc_helpers::MAX_GRID_WEIGHTS;

/// Dead-zone width (fraction of the quant step).
///
/// C++: `DEADZONE_ALPHA` (`basisu_transcoder_internal.h`)
const DEADZONE_ALPHA: f32 = 0.5;

/// Number of grid slots in [`GridWeightDct`]'s zigzag table: `(w - 2) + (h - 2) * 11` for `w, h` in `2..=12`.
const NUM_GRID_SLOTS: usize = 11 * 11;

/// Weight quant compensation per weight ISE range (the C++ precomputed `scale_quant_steps()` results, f32 literals).
///
/// C++: `g_scale_quant_steps` (`basisu_transcoder.cpp`)
// PORTING NOTE: f32 literals. Python/JS parse decimals as f64: embed the f32 bit patterns (no double rounding).
const G_SCALE_QUANT_STEPS: [f32; 12] = [
    1.513_331_4,
    1.411_988_1,
    1.355_882_2,
    1.317_431_6,
    1.288_359_5,
    1.245_731,
    1.214_814_1,
    1.190_679_2,
    1.154_316_5,
    1.127_349_9,
    1.106_015_7,
    1.073_489_7,
];

/// The JPEG baseline luma quant table (DC entry modified from 16 to 4), `[row j][column i]`.
///
/// C++: `g_baseline_jpeg_y` (`basisu_transcoder.cpp`)
const G_BASELINE_JPEG_Y: [[u8; 8]; 8] = [
    [4, 11, 10, 16, 24, 40, 51, 61],
    [12, 12, 14, 19, 26, 58, 60, 55],
    [14, 13, 16, 24, 40, 57, 69, 56],
    [14, 17, 22, 29, 51, 87, 80, 62],
    [18, 22, 37, 56, 68, 109, 103, 77],
    [24, 35, 55, 64, 81, 104, 113, 92],
    [49, 64, 78, 87, 103, 121, 120, 101],
    [72, 92, 95, 98, 112, 100, 103, 99],
];

/// Why a plane could not be reconstructed.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum DctError {
    /// The block size is not 4..=12 x 4..=12 ([`GridWeightDct::new`]).
    InvalidBlockSize,
    /// The grid is not in the block size's DCT table: a dimension outside `2..=block dimension`, or more than 64
    /// weights. C++: `decode_block_weights` returns false after `BASIST_ASSERT(0)` (`basisu_transcoder.cpp`).
    InvalidGridDims,
    /// `plane_index` is not below the plane count, or the planes' weights exceed 64. C++: returns false after
    /// `BASIST_ASSERT(0)` (`basisu_transcoder.cpp`).
    InvalidPlane,
    /// The weight ISE range is not 0..=11. C++: `BASIST_ASSERT` only, then an out-of-bounds table read (UB): Rust is
    /// stricter here.
    InvalidWeightRange,
    /// A zero run moves past the last coefficient (`run + position > grid weights`). C++: returns false (`basisu_transcoder.cpp`).
    RunOverflow,
    /// The output slice is shorter than `grid weights * planes`. Rust only (the C++ writes into a fixed 64-entry array).
    OutputTooSmall,
}

impl fmt::Display for DctError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(match self {
            Self::InvalidBlockSize => "DCT: block size is not 4..12 x 4..12",
            Self::InvalidGridDims => "DCT: weight grid dimensions not supported for this block size",
            Self::InvalidPlane => "DCT: invalid weight plane index or plane count",
            Self::InvalidWeightRange => "DCT: weight ISE range is not 0..11",
            Self::RunOverflow => "DCT: coefficient zero run moves past the last coefficient",
            Self::OutputTooSmall => "DCT: output weight slice is too small",
        })
    }
}

impl core::error::Error for DctError {}

/// One decoded AC coefficient symbol: a zero run, then a nonzero coefficient.
///
/// C++: `dct_syms::coeff` (`basisu_transcoder_internal.h`)
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct DctCoeff {
    /// Zero coefficients skipped (in zigzag order) before this one.
    pub num_zeros: u16,
    /// The quantized coefficient (the streams produce `+-1..=256`; any `i16` is accepted).
    pub coeff: i16,
}

/// One weight plane's decoded DCT symbols.
///
/// C++: `dct_syms` (`basisu_transcoder_internal.h`; only `m_dc_sym` and `m_coeffs` are read by the decoder)
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct DctSyms<'a> {
    /// The DC (mean) symbol. Nominally `0..get_num_weight_dc_levels(range)`; the Zstd profiles do not check this, so
    /// any value is accepted (the weights clamp), matching the C++.
    pub dc_sym: u32,
    /// The AC coefficients in decode order (at most `grid weights - 1` are used; the replay stops at the end). The
    /// block decoder has already rejected runs that reach or pass the end (see the module docs).
    pub coeffs: &'a [DctCoeff],
}

/// The block-level inputs of one plane's reconstruction (the C++ reads them from the logical block).
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct DctPlaneParams {
    /// Weight grid width (`2..=block width`).
    pub grid_width: u32,
    /// Weight grid height (`2..=block height`).
    pub grid_height: u32,
    /// Dual plane block (2 weight planes, interleaved in the output).
    pub dual_plane: bool,
    /// The plane to reconstruct (0, or 1 for a dual plane block).
    pub plane_index: u32,
    /// The weight ISE range (`0..=11`, `BISE_2_LEVELS..=BISE_32_LEVELS`).
    pub weight_ise_range: u32,
    /// The plane's endpoint span length, as computed by the endpoint path (C++: `get_max_span_len`,
    /// `basisu_transcoder.cpp`): an input here.
    pub span_len: f32,
}

/// Optional details of one reconstruction, for tests and cross-checks.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct DctTrace {
    /// [`compute_level_scale`] for this plane.
    pub level_scale: f32,
    /// The DC mean weight (`dc_sym / scale`, f32).
    pub mean_weight: f32,
    /// Coefficients placed.
    pub num_coeffs: usize,
    /// Raster index (`x + y * grid_width`) of each placed coefficient, in decode order.
    pub coeff_idx: [u8; MAX_GRID_WEIGHTS],
    /// Quant step `L` of each placed coefficient.
    pub quant: [i32; MAX_GRID_WEIGHTS],
    /// Largest `|coefficient|` placed (C++: `block_stats::m_max_ac_coeff`; `num_coeffs` is `m_total_coded_acs`).
    pub max_ac_coeff: u32,
    /// The IDCT output before the mean is added, raster order (`grid weights` entries used).
    pub idct: [f32; MAX_GRID_WEIGHTS],
}

impl Default for DctTrace {
    fn default() -> Self {
        Self {
            level_scale: 0.0,
            mean_weight: 0.0,
            num_coeffs: 0,
            coeff_idx: [0; MAX_GRID_WEIGHTS],
            quant: [0; MAX_GRID_WEIGHTS],
            max_ac_coeff: 0,
            idct: [0.0; MAX_GRID_WEIGHTS],
        }
    }
}

/// Number of DC (mean) levels for a weight ISE range: 9 for ranges `0..=5` (up to 8 levels), else 33.
///
/// C++: `grid_weight_dct::get_num_weight_dc_levels` (`basisu_transcoder_internal.h`)
#[must_use]
pub fn get_num_weight_dc_levels(weight_ise_range: u32) -> u32 {
    if weight_ise_range <= BISE_8_LEVELS { 9 } else { 33 }
}

/// The adaptive quantization scale of one plane (all f32, the reference code's order; see the module docs).
///
/// `q` is the header's `int_q / 2` (clamped to `[1, 100]` here), `span_len` the plane's endpoint span. Returns `None`
/// for a weight ISE range outside `0..=11`.
///
/// C++: `grid_weight_dct::compute_level_scale` (`basisu_transcoder.cpp`; its unused grid dimension parameters
/// are dropped)
#[must_use]
pub fn compute_level_scale(q: f32, span_len: f32, weight_ise_range: u32) -> Option<f32> {
    let steps = *G_SCALE_QUANT_STEPS.get(usize::try_from(weight_ise_range).ok()?)?;
    // basisu::clamp(q, 1.0f, 100.0f): (v < lo) ? lo : ((v > hi) ? hi : v)
    // (A NaN q stays NaN in both; it then gives quant steps of 1.)
    let q = q.clamp(1.0, 100.0);
    let mut level_scale = if q < 50.0 { 5000.0 / q } else { 200.0 - 2.0 * q };
    level_scale *= 1.0 / 100.0; // the f32 constant 0.01f, a multiply (not a divide by 100)
    // basisu::maximum(span_len, 14.0f): (a > b) ? a : b
    let span = if span_len > 14.0 { span_len } else { 14.0 };
    let mut adaptive_factor = 64.0 / span;
    adaptive_factor *= steps;
    level_scale *= adaptive_factor;
    Some(level_scale)
}

/// The zigzag scan of a `width x height` grid: for each anti-diagonal `s = x + y` (ascending), the raster indices
/// `x + y * width` with `x` ascending, reversed on odd diagonals. Writes `width * height` entries to `out` and returns
/// that count, or `None` if a dimension is 0 or the grid exceeds 64 entries.
///
/// C++: `generate_zigzag_order` (`basisu_transcoder.cpp`)
#[must_use]
pub fn generate_zigzag_order(width: u32, height: u32, out: &mut [u8; MAX_GRID_WEIGHTS]) -> Option<usize> {
    let total = width.checked_mul(height)?;
    if width == 0 || height == 0 || total > MAX_GRID_WEIGHTS_U32 {
        return None;
    }
    let mut idx = 0usize;
    for s in 0..(width + height - 1) {
        let x_start = if s < height { 0 } else { s - height + 1 };
        let x_end = if s < width { s } else { width - 1 };
        let mut push = |x: u32| {
            // x + (s - x) * width < 64, so the u8 conversion and the slot exist (idx < total <= 64).
            let v = x + (s - x) * width;
            if let (Some(slot), Ok(v)) = (out.get_mut(idx), u8::try_from(v)) {
                *slot = v;
            }
            idx += 1;
        };
        if s & 1 == 1 {
            for x in (x_start..=x_end).rev() {
                push(x);
            }
        } else {
            for x in x_start..=x_end {
                push(x);
            }
        }
    }
    debug_assert_eq!(idx, total as usize);
    Some(total as usize)
}

/// Per block size DCT state: the bilinearly sampled JPEG quant table and the zigzag orders of every supported grid.
///
/// C++: `grid_weight_dct` (`basisu_transcoder_internal.h`; `init` at `basisu_transcoder.cpp`). The
/// per-grid `dct2f` objects are replaced by the shared basis tables (`dct_basis.rs`).
#[derive(Clone)]
pub struct GridWeightDct {
    block_width: u32,
    block_height: u32,
    /// `base` of the bilinear JPEG table sample for each coefficient position, `[x + y * 12]` (f32, the C++ math).
    quant_base_tab: [f32; (MAX_BLOCK_DIM * MAX_BLOCK_DIM) as usize],
    /// Zigzag order of every supported grid, slot `(w - 2) + (h - 2) * 11` (C++: `grid_dim_value::m_zigzag`).
    zigzag: [[u8; MAX_GRID_WEIGHTS]; NUM_GRID_SLOTS],
}

impl fmt::Debug for GridWeightDct {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        // The tables are derived from the block size: print only that.
        f.debug_struct("GridWeightDct")
            .field("block_width", &self.block_width)
            .field("block_height", &self.block_height)
            .finish_non_exhaustive()
    }
}

/// The zigzag table slot of a `w x h` grid (`2..=12` each).
fn grid_slot(w: u32, h: u32) -> usize {
    ((w - MIN_GRID_DIM) + (h - MIN_GRID_DIM) * 11) as usize
}

impl GridWeightDct {
    /// The DCT state for a `block_width x block_height` block (each `4..=12`).
    ///
    /// # Errors
    /// [`DctError::InvalidBlockSize`].
    ///
    /// C++: `grid_weight_dct::init` (`basisu_transcoder.cpp`)
    pub fn new(block_width: u32, block_height: u32) -> Result<Self, DctError> {
        let dims = MIN_BLOCK_DIM..=MAX_BLOCK_DIM;
        if !dims.contains(&block_width) || !dims.contains(&block_height) {
            return Err(DctError::InvalidBlockSize);
        }
        // sample_quant_table_state::init: m_sx = 8.0f / (float)Bx (f32).
        let sx = 8.0f32 / small_f32(block_width);
        let sy = 8.0f32 / small_f32(block_height);
        let mut quant_base_tab = [0.0f32; (MAX_BLOCK_DIM * MAX_BLOCK_DIM) as usize];
        for (pos, slot) in quant_base_tab.iter_mut().enumerate() {
            // pos < 144, so x, y < 12.
            let x = small_f32(u32::try_from(pos).unwrap_or(0) % MAX_BLOCK_DIM);
            let y = small_f32(u32::try_from(pos).unwrap_or(0) / MAX_BLOCK_DIM);
            *slot = sample_jpeg_base(x * sx, y * sy);
        }
        let mut d = Self { block_width, block_height, quant_base_tab, zigzag: [[0; MAX_GRID_WEIGHTS]; NUM_GRID_SLOTS] };
        for h in MIN_GRID_DIM..=block_height {
            for w in MIN_GRID_DIM..=block_width {
                if d.is_supported_grid(w, h) {
                    if let Some(z) = d.zigzag.get_mut(grid_slot(w, h)) {
                        let _ = generate_zigzag_order(w, h, z);
                    }
                }
            }
        }
        Ok(d)
    }

    /// The block width this state was built for.
    #[must_use]
    pub fn block_width(&self) -> u32 {
        self.block_width
    }

    /// The block height this state was built for.
    #[must_use]
    pub fn block_height(&self) -> u32 {
        self.block_height
    }

    /// True if the DCT supports a `grid_width x grid_height` weight grid in this block size (the C++ map's keys:
    /// `2..=block dims`, at most 64 weights).
    #[must_use]
    pub fn is_supported_grid(&self, grid_width: u32, grid_height: u32) -> bool {
        (MIN_GRID_DIM..=self.block_width).contains(&grid_width)
            && (MIN_GRID_DIM..=self.block_height).contains(&grid_height)
            && grid_width * grid_height <= MAX_GRID_WEIGHTS_U32
    }

    /// The quant step `L` of coefficient `(x, y)` (meant for AC positions, `x, y < 12`): 1 when `q >= 100`, else
    /// `max(1, int(base(x, y) * level_scale + 0.5))` in f32 (the float to int conversion saturates, the C++'s is
    /// undefined outside `i32`, which valid inputs never reach). Out-of-range `x` / `y` (a C++ assert) return 1.
    ///
    /// C++: `grid_weight_dct::sample_quant_table_precomputed` (`basisu_transcoder_internal.h`)
    #[must_use]
    pub fn sample_quant_table_precomputed(&self, q: f32, level_scale: f32, x: u32, y: u32) -> i32 {
        if q >= 100.0 || x >= MAX_BLOCK_DIM || y >= MAX_BLOCK_DIM {
            return 1;
        }
        let pos = (x + y * MAX_BLOCK_DIM) as usize; // < 144
        let base = self.quant_base_tab.get(pos).copied().unwrap_or(0.0);
        // (int)(base * level_scale + 0.5f): f32 multiply, f32 add, truncation toward zero.
        #[allow(clippy::cast_possible_truncation)]
        // PORTING NOTE: saturating f32 -> i32 (Rust `as`: NaN -> 0); implement explicitly, not via the language cast.
        let quant = (base * level_scale + 0.5) as i32;
        quant.max(1)
    }

    /// Reconstructs one weight plane from its DCT symbols.
    ///
    /// Writes the plane's `grid_width * grid_height` weight VALUES (`0..=64`, raster order) to
    /// `weights[plane_index + i * planes]` and nothing else. The C++ stores `m_val_to_ise[value]` of the weight range
    /// there: the caller maps the values to ISE symbols with that 65-entry table.
    ///
    /// # Errors
    /// [`DctError::InvalidGridDims`], [`DctError::InvalidPlane`], [`DctError::InvalidWeightRange`],
    /// [`DctError::RunOverflow`], [`DctError::OutputTooSmall`]. Every check happens before the first write, so on an
    /// error `weights` is untouched.
    ///
    /// C++: `grid_weight_dct::decode_block_weights` from symbols (`basisu_transcoder.cpp`) and its SSE 4.1 twin
    /// `decode_block_weights_sse41` (`basisu_transcoder.cpp`)
    pub fn decode_block_weights(
        &self,
        q: f32,
        params: &DctPlaneParams,
        syms: &DctSyms<'_>,
        weights: &mut [u8],
    ) -> Result<(), DctError> {
        self.decode_block_weights_traced(q, params, syms, weights, None)
    }

    /// [`Self::decode_block_weights`], optionally filling `trace` with the intermediate values.
    ///
    /// # Errors
    /// As [`Self::decode_block_weights`].
    pub fn decode_block_weights_traced(
        &self,
        q: f32,
        params: &DctPlaneParams,
        syms: &DctSyms<'_>,
        weights: &mut [u8],
        trace: Option<&mut DctTrace>,
    ) -> Result<(), DctError> {
        let (gw, gh) = (params.grid_width, params.grid_height);
        // Same order of checks as the C++: grid in the map, then the plane, then (Rust) the range and the output.
        if !self.is_supported_grid(gw, gh) {
            return Err(DctError::InvalidGridDims);
        }
        let total = (gw * gh) as usize; // <= 64
        let num_planes: usize = if params.dual_plane { 2 } else { 1 };
        let plane = params.plane_index as usize;
        if plane >= num_planes || total * num_planes > MAX_GRID_WEIGHTS {
            return Err(DctError::InvalidPlane);
        }
        let level_scale =
            compute_level_scale(q, params.span_len, params.weight_ise_range).ok_or(DctError::InvalidWeightRange)?;
        if weights.len() < total * num_planes {
            return Err(DctError::OutputTooSmall);
        }
        let (Some(basis_h), Some(basis_w)) = (basis(gh), basis(gw)) else {
            return Err(DctError::InvalidGridDims); // unreachable: 2 <= gw, gh <= 12
        };

        // DC mean: (float)dc_sym / (float)scale, scale = 1/8 (ranges up to 8 levels) or 1/2.
        let scale: f32 = if params.weight_ise_range <= BISE_8_LEVELS { 0.125 } else { 0.5 };
        #[allow(clippy::cast_precision_loss)]
        let mean_weight = syms.dc_sym as f32 / scale;

        let Some(zigzag) = self.zigzag.get(grid_slot(gw, gh)) else {
            return Err(DctError::InvalidGridDims); // unreachable: the grid was checked above
        };

        // Replay the (run, coefficient) pairs in zigzag order (position 0 is DC, never coded) and dequantize into the
        // sparse coefficient list (decode order, matching C++ `decode_block_weights_scalar` / `basisu_idct_scalar.h`).
        let n_h = gh as usize;
        let n_w = gw as usize;
        let mut coeff_vals = [0.0f32; MAX_GRID_WEIGHTS];
        let mut row_ofs = [0usize; MAX_GRID_WEIGHTS];
        let mut col_ofs = [0usize; MAX_GRID_WEIGHTS];
        let mut coeff_idx = [0u8; MAX_GRID_WEIGHTS];
        let mut quant_of = [0i32; MAX_GRID_WEIGHTS];
        let mut num_coeffs = 0usize;
        let mut max_ac_coeff = 0u32;
        let mut zig_idx = 1usize;
        for c in syms.coeffs {
            let run_len = usize::from(c.num_zeros);
            if run_len + zig_idx > total {
                return Err(DctError::RunOverflow);
            }
            zig_idx += run_len;
            if zig_idx >= total {
                break; // the run reached the end: the C++ stops here without an error
            }
            let dct_idx = zigzag.get(zig_idx).copied().unwrap_or(0);
            let x = u32::from(dct_idx) % gw;
            let y = u32::from(dct_idx) / gw;
            let quant = self.sample_quant_table_precomputed(q, level_scale, x, y);
            let val = dequant_deadzone(c.coeff, quant, x, y);
            if let Some(slot) = coeff_vals.get_mut(num_coeffs) {
                *slot = val;
            }
            if let Some(slot) = row_ofs.get_mut(num_coeffs) {
                *slot = (y as usize) * n_h;
            }
            if let Some(slot) = col_ofs.get_mut(num_coeffs) {
                *slot = (x as usize) * n_w;
            }
            if let (Some(i), Some(l)) = (coeff_idx.get_mut(num_coeffs), quant_of.get_mut(num_coeffs)) {
                *i = dct_idx;
                *l = quant;
            }
            max_ac_coeff = max_ac_coeff.max(u32::from(c.coeff.unsigned_abs()));
            num_coeffs += 1; // <= total - 1 < 64: each placed coefficient advances zig_idx by at least 1
            zig_idx += 1;
        }

        // Sparse outer-product 2D IDCT in decode order, bit-for-bit identical to C++ `basisu_idct_scalar.h`
        // (and SSE4.1 / ARM64 NEON / WASM SIMD128).
        let mut idct = [0.0f32; MAX_GRID_WEIGHTS];
        idct_2d_outer_product(
            basis_h,
            basis_w,
            n_h,
            n_w,
            &coeff_vals,
            &row_ofs,
            &col_ofs,
            num_coeffs,
            mean_weight,
            plane,
            num_planes,
            &mut idct,
            weights,
        );

        if let Some(t) = trace {
            t.level_scale = level_scale;
            t.mean_weight = mean_weight;
            t.num_coeffs = num_coeffs;
            t.coeff_idx = coeff_idx;
            t.quant = quant_of;
            t.max_ac_coeff = max_ac_coeff;
            t.idct = idct;
        }
        Ok(())
    }
}

/// The bilinear sample of [`G_BASELINE_JPEG_Y`] at `(rx, ry)` (both `>= 0`), f32 exactly as the C++ (indices by
/// truncation; `(1 - t) * a + t * b` without fused multiply-add).
///
/// C++: the body of `grid_weight_dct::init`'s table loop (`basisu_transcoder.cpp`)
#[allow(clippy::many_single_char_names)] // the C++ names
fn sample_jpeg_base(rx: f32, ry: f32) -> f32 {
    // basisu::minimum(v, 7.0f): (a < b) ? a : b
    let i = if rx < 7.0 { rx } else { 7.0 };
    let j = if ry < 7.0 { ry } else { 7.0 };
    // (int)(i): 0 <= i <= 7, so truncation gives 0..=7.
    #[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss)]
    let (i0, j0) = (i as u8, j as u8);
    let ti = i - f32::from(i0);
    let tj = j - f32::from(j0);
    let (i0, j0) = (usize::from(i0), usize::from(j0));
    let i1 = (i0 + 1).min(7);
    let j1 = (j0 + 1).min(7);
    let q = |row: usize, col: usize| -> f32 {
        f32::from(G_BASELINE_JPEG_Y.get(row).and_then(|r| r.get(col)).copied().unwrap_or(0))
    };
    let a = (1.0 - ti) * q(j0, i0) + ti * q(j0, i1);
    let b = (1.0 - ti) * q(j1, i0) + ti * q(j1, i1);
    (1.0 - tj) * a + tj * b
}

/// `v as f32` for the small integers (block and table coordinates, at most 12) this module converts: exact.
fn small_f32(v: u32) -> f32 {
    debug_assert!(v <= 1 << 24);
    #[allow(clippy::cast_precision_loss)]
    let f = v as f32;
    f
}

/// Dead-zone dequantization, f32 as the C++ (`(float)q * (float)L`; `tau = 0.5f * L`, `tau + (float)|q| * L`).
///
/// C++: `grid_weight_dct::dequant_deadzone` (`basisu_transcoder_internal.h`)
fn dequant_deadzone(coeff: i16, quant: i32, x: u32, y: u32) -> f32 {
    let c = f32::from(coeff);
    // (float)L: round to nearest, like the C++ int to float conversion (exact below 2^24, the only real case).
    #[allow(clippy::cast_precision_loss)]
    let l = quant as f32;
    if (x == 1 && y == 0) || (x == 0 && y == 1) {
        return c * l;
    }
    if coeff == 0 || quant <= 0 {
        return 0.0;
    }
    let tau = DEADZONE_ALPHA * l;
    let mag = tau + f32::from(coeff.unsigned_abs()) * l;
    if coeff < 0 { -mag } else { mag }
}

/// Fused sparse outer-product 2D IDCT in decode order, bit-for-bit identical to C++ `basisu_idct_scalar.h`
/// (and SSE4.1 / ARM64 NEON / WASM SIMD128). `0.0f32 + (...)` canonicalizes `-0.0f` to `+0.0f`.
#[allow(clippy::too_many_arguments)]
fn idct_2d_outer_product(
    basis_h: &[f32],
    basis_w: &[f32],
    n_h: usize,
    n_w: usize,
    coeff_vals: &[f32; MAX_GRID_WEIGHTS],
    row_ofs: &[usize; MAX_GRID_WEIGHTS],
    col_ofs: &[usize; MAX_GRID_WEIGHTS],
    num_coeffs: usize,
    mean_weight: f32,
    plane: usize,
    num_planes: usize,
    idct: &mut [f32; MAX_GRID_WEIGHTS],
    weights: &mut [u8],
) {
    let total = n_h * n_w;
    if num_coeffs == 0 {
        let sym = final_weight(0.0, mean_weight);
        for i in 0..total {
            if let Some(dst) = weights.get_mut(plane + i * num_planes) {
                *dst = sym;
            }
        }
        return;
    }
    let [val0, ..] = *coeff_vals;
    let [ro0, ..] = *row_ofs;
    let [co0, ..] = *col_ofs;
    let row0 = basis_h.get(ro0..ro0 + n_h).unwrap_or(&[]);
    let col0 = basis_w.get(co0..co0 + n_w).unwrap_or(&[]);
    if num_coeffs == 1 {
        for (r, &rb) in row0.iter().enumerate() {
            let s = rb * val0;
            let row_base = r * n_w;
            for (c, &cb) in col0.iter().enumerate() {
                let v = 0.0f32 + (s * cb);
                if let Some(o) = idct.get_mut(row_base + c) {
                    *o = v;
                }
                if let Some(dst) = weights.get_mut(plane + (row_base + c) * num_planes) {
                    *dst = final_weight(v, mean_weight);
                }
            }
        }
        return;
    }
    for (r, &rb0) in row0.iter().enumerate() {
        let mut acc = [0.0f32; MAX_BLOCK_DIM as usize];
        let s0 = rb0 * val0;
        for (a, &cb) in acc.iter_mut().zip(col0.iter()) {
            *a = 0.0f32 + (s0 * cb);
        }
        for i in 1..num_coeffs {
            let val = coeff_vals.get(i).copied().unwrap_or(0.0);
            let ro = row_ofs.get(i).copied().unwrap_or(0);
            let co = col_ofs.get(i).copied().unwrap_or(0);
            let rb = basis_h.get(ro + r).copied().unwrap_or(0.0);
            let s = rb * val;
            let col = basis_w.get(co..co + n_w).unwrap_or(&[]);
            for (a, &cb) in acc.iter_mut().zip(col.iter()) {
                *a += s * cb;
            }
        }
        let row_base = r * n_w;
        for (c, &v) in acc.iter().take(n_w).enumerate() {
            if let Some(o) = idct.get_mut(row_base + c) {
                *o = v;
            }
            if let Some(dst) = weights.get_mut(plane + (row_base + c) * num_planes) {
                *dst = final_weight(v, mean_weight);
            }
        }
    }
}

/// `clamp((int)((v + mean_weight) + 0.5f), 0, 64)` in f32, truncating toward zero, matching C++
/// `idct_weight_index_scalar()` (`transcoder/basisu_idct_scalar.h`). Clamping in float before casting to `u8` also
/// maps NaN and out-of-range values cleanly to `0..=64`.
fn final_weight(v: f32, mean_weight: f32) -> u8 {
    let t = (v + mean_weight) + 0.5;
    let t = if t > 0.0 { t } else { 0.0 };
    let max_w = f32::from(MAX_WEIGHT_VALUE);
    let t = if t < max_w { t } else { max_w };
    #[allow(clippy::cast_possible_truncation, clippy::cast_sign_loss)]
    let idx = t as u8;
    idx
}

#[cfg(test)]
#[allow(
    clippy::cast_possible_truncation,
    clippy::cast_possible_wrap,
    clippy::cast_precision_loss,
    clippy::cast_lossless,
    clippy::cast_sign_loss,
    clippy::many_single_char_names,
    clippy::doc_markdown,
    clippy::float_cmp,
    clippy::needless_range_loop,
    clippy::unreadable_literal,
    clippy::excessive_precision
)]
mod tests {
    use super::*;

    /// The 14 ASTC block sizes.
    const BLOCK_SIZES: [(u32, u32); 14] = [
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

    /// Minimal xorshift for test inputs (tests only).
    struct Rng(u64);
    impl Rng {
        fn next(&mut self) -> u32 {
            self.0 ^= self.0 << 13;
            self.0 ^= self.0 >> 7;
            self.0 ^= self.0 << 17;
            (self.0 >> 32) as u32
        }
        fn below(&mut self, n: u32) -> u32 {
            self.next() % n
        }
    }

    fn params(gw: u32, gh: u32) -> DctPlaneParams {
        DctPlaneParams {
            grid_width: gw,
            grid_height: gh,
            dual_plane: false,
            plane_index: 0,
            weight_ise_range: 11,
            span_len: 100.0,
        }
    }

    #[test]
    fn dc_levels() {
        assert_eq!((0..=5).map(get_num_weight_dc_levels).collect::<Vec<_>>(), [9; 6]);
        assert_eq!((6..=11).map(get_num_weight_dc_levels).collect::<Vec<_>>(), [33; 6]);
    }

    #[test]
    fn scale_quant_steps_match_the_formula() {
        // scale_quant_steps(levels) = clamp(powf(63 / (levels - 1), 0.1), 1, 2); the C++ asserts |table - formula| < 1.25e-4.
        let levels = [2.0f64, 3.0, 4.0, 5.0, 6.0, 8.0, 10.0, 12.0, 16.0, 20.0, 24.0, 32.0];
        for (l, &t) in levels.iter().zip(&G_SCALE_QUANT_STEPS) {
            let f = (63.0 / (l - 1.0)).powf(0.1).clamp(1.0, 2.0);
            assert!((f - f64::from(t)).abs() < 1.25e-4, "{l} {t} {f}");
        }
    }

    #[test]
    fn level_scale_values() {
        // q clamps to [1, 100]; span floors at 14.
        let ls = |q, s, r| compute_level_scale(q, s, r).unwrap();
        assert_eq!(ls(0.5, 0.0, 0), ls(1.0, 14.0, 0));
        assert_eq!(ls(150.0, 3.0, 4), ls(100.0, 14.0, 4));
        assert_eq!(ls(100.0, 50.0, 11), 0.0);
        // q = 50: (200 - 100) * 0.01 = 1 (f32), * 64 / 64 * steps[11].
        assert_eq!(ls(50.0, 64.0, 11), G_SCALE_QUANT_STEPS[11]);
        assert!(compute_level_scale(50.0, 1.0, 12).is_none());
        // NaN q / span never panic.
        let _ = ls(f32::NAN, f32::NAN, 3);
        let _ = ls(f32::INFINITY, f32::NEG_INFINITY, 3);
    }

    #[test]
    fn zigzag_4x4_and_permutations() {
        let mut z = [0u8; MAX_GRID_WEIGHTS];
        assert_eq!(generate_zigzag_order(4, 4, &mut z), Some(16));
        // s=0: 0; s=1 (reversed): x=1,0 -> 1, 4; s=2: x=0..2 -> 8, 5, 2; s=3 (rev): x=3..0 -> 3, 6, 9, 12; ...
        assert_eq!(&z[..16], &[0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15]);
        assert_eq!(generate_zigzag_order(3, 2, &mut z), Some(6));
        assert_eq!(&z[..6], &[0, 1, 3, 4, 2, 5]);
        for gh in 1..=12 {
            for gw in 1..=12 {
                let r = generate_zigzag_order(gw, gh, &mut z);
                if gw * gh > 64 {
                    assert_eq!(r, None);
                    continue;
                }
                let n = r.unwrap();
                let mut seen = [false; 64];
                for &v in &z[..n] {
                    assert!(!seen[v as usize]);
                    seen[v as usize] = true;
                }
                assert_eq!(z[0], 0);
            }
        }
        assert_eq!(generate_zigzag_order(0, 4, &mut z), None);
    }

    #[test]
    fn basis_is_orthonormal_and_matches_cos() {
        for n in 2..=12u32 {
            let b = basis(n).unwrap();
            let nn = n as usize;
            assert_eq!(b.len(), nn * nn);
            for k in 0..nn {
                for k2 in 0..nn {
                    let dot: f64 = (0..nn).map(|x| f64::from(b[k * nn + x]) * f64::from(b[k2 * nn + x])).sum();
                    let want = if k == k2 { 1.0 } else { 0.0 };
                    assert!((dot - want).abs() < 1e-6, "n {n} k {k} k2 {k2} {dot}");
                }
                let alpha = if k == 0 { (1.0 / f64::from(n)).sqrt() } else { (2.0 / f64::from(n)).sqrt() };
                for x in 0..nn {
                    let c = alpha * (core::f64::consts::PI * ((2 * x + 1) * k) as f64 / (2.0 * f64::from(n))).cos();
                    // The C++ constants are f32(alpha) * cosf(f32 angle): within a few f32 ulps of the exact value.
                    assert!((c - f64::from(b[k * nn + x])).abs() < 1e-6, "n {n} k {k} x {x}");
                    assert_eq!(c.abs() < 1e-12, b[k * nn + x] == 0.0, "zero pattern n {n} k {k} x {x}");
                }
            }
        }
        assert!(basis(1).is_none() && basis(13).is_none());
        // Spot values copied from basisu_idct.h (idct_1d_4, k = 1) and the 27 exact zeros.
        assert_eq!(&basis(4).unwrap()[4..8], &[6.532814503e-01, 2.705980539e-01, -2.705981135e-01, -6.532815099e-01]);
        let zeros: usize = (2..=12).map(|n| basis(n).unwrap().iter().filter(|&&v| v == 0.0).count()).sum();
        assert_eq!(zeros, 27);
    }

    #[test]
    fn quant_base_table_spot_values() {
        // 8x8 block: sx = sy = 1, so the table is the JPEG table itself at integer positions.
        let d = GridWeightDct::new(8, 8).unwrap();
        for y in 0..8 {
            for x in 0..8 {
                assert_eq!(d.quant_base_tab[x + y * 12], f32::from(G_BASELINE_JPEG_Y[y][x]));
            }
        }
        // 4x4: (1, 0) samples at rx = 2: Q[0][2] = 10; (3, 3) at (6, 6): 120.
        let d = GridWeightDct::new(4, 4).unwrap();
        assert_eq!(d.quant_base_tab[1], 10.0);
        assert_eq!(d.quant_base_tab[3 + 3 * 12], 120.0);
        // q >= 100 -> L = 1; small level_scale -> clamps to 1.
        assert_eq!(d.sample_quant_table_precomputed(100.0, 5.0, 1, 0), 1);
        assert_eq!(d.sample_quant_table_precomputed(50.0, 0.0, 1, 0), 1);
        assert_eq!(d.sample_quant_table_precomputed(50.0, 1.0, 3, 3), 120);
        // Out-of-range positions (a C++ assert) never panic, even in Debug: 1.
        assert_eq!(d.sample_quant_table_precomputed(50.0, 1.0, 12, 0), 1);
        assert_eq!(d.sample_quant_table_precomputed(50.0, 1.0, u32::MAX, u32::MAX), 1);
        assert!(format!("{d:?}").len() < 80);
    }

    #[test]
    fn block_size_and_grid_checks() {
        assert_eq!(GridWeightDct::new(3, 4).unwrap_err(), DctError::InvalidBlockSize);
        assert_eq!(GridWeightDct::new(4, 13).unwrap_err(), DctError::InvalidBlockSize);
        let d = GridWeightDct::new(6, 5).unwrap();
        let mut w = [0u8; 64];
        let s = DctSyms { dc_sym: 0, coeffs: &[] };
        for (gw, gh) in [(1, 2), (2, 1), (7, 5), (6, 6)] {
            assert_eq!(d.decode_block_weights(50.0, &params(gw, gh), &s, &mut w), Err(DctError::InvalidGridDims));
        }
        let d = GridWeightDct::new(12, 12).unwrap();
        assert!(!d.is_supported_grid(9, 8) && d.is_supported_grid(8, 8) && d.is_supported_grid(12, 5));
        let mut p = params(8, 8);
        p.dual_plane = true;
        assert_eq!(d.decode_block_weights(50.0, &p, &s, &mut w), Err(DctError::InvalidPlane));
        let mut p = params(4, 4);
        p.plane_index = 1;
        assert_eq!(d.decode_block_weights(50.0, &p, &s, &mut w), Err(DctError::InvalidPlane));
        p.dual_plane = true;
        assert_eq!(d.decode_block_weights(50.0, &p, &s, &mut w), Ok(()));
        p.weight_ise_range = 12;
        assert_eq!(d.decode_block_weights(50.0, &p, &s, &mut w), Err(DctError::InvalidWeightRange));
        p.weight_ise_range = 3;
        assert_eq!(d.decode_block_weights(50.0, &p, &s, &mut w[..31]), Err(DctError::OutputTooSmall));
    }

    #[test]
    fn run_overflow_and_end_stop() {
        let d = GridWeightDct::new(4, 4).unwrap();
        let mut w = [0xEEu8; 64];
        let p = params(4, 4);
        // positions 1..15 exist: a run of 15 from position 1 reaches 16 = total -> stop (Ok), 16 -> overflow.
        let stop = [DctCoeff { num_zeros: 15, coeff: 5 }, DctCoeff { num_zeros: 60_000, coeff: 1 }];
        let mut t = DctTrace::default();
        assert_eq!(
            d.decode_block_weights_traced(50.0, &p, &DctSyms { dc_sym: 16, coeffs: &stop }, &mut w, Some(&mut t)),
            Ok(())
        );
        assert_eq!(t.num_coeffs, 0);
        assert!(w[..16].iter().all(|&v| v == 32));
        let over = [DctCoeff { num_zeros: 16, coeff: 5 }];
        let mut w2 = [0xEEu8; 64];
        assert_eq!(
            d.decode_block_weights(50.0, &p, &DctSyms { dc_sym: 16, coeffs: &over }, &mut w2),
            Err(DctError::RunOverflow)
        );
        // 15 coefficients fill the block. A 16th with run 0 reaches position 16 = total: the C++ stops without an
        // error (`run + 16 > 16` is false); with run 1 it overflows.
        let mut full = [DctCoeff { num_zeros: 0, coeff: 1 }; 16];
        assert_eq!(d.decode_block_weights(50.0, &p, &DctSyms { dc_sym: 16, coeffs: &full }, &mut w2), Ok(()));
        full[15].num_zeros = 1;
        assert_eq!(
            d.decode_block_weights(50.0, &p, &DctSyms { dc_sym: 16, coeffs: &full }, &mut w2),
            Err(DctError::RunOverflow)
        );
        assert_eq!(
            d.decode_block_weights_traced(
                50.0,
                &p,
                &DctSyms { dc_sym: 16, coeffs: &full[..15] },
                &mut w2,
                Some(&mut t)
            ),
            Ok(())
        );
        assert_eq!(t.num_coeffs, 15);
        let mut z = [0u8; 64];
        let _ = generate_zigzag_order(4, 4, &mut z);
        assert_eq!(&t.coeff_idx[..15], &z[1..16]);
    }

    #[test]
    fn dc_only_and_clamping() {
        let d = GridWeightDct::new(5, 5).unwrap();
        let mut w = [0u8; 64];
        let mut p = params(5, 5);
        for (range, dc, want) in
            [(11, 0, 0u8), (11, 17, 34), (11, 32, 64), (11, 255, 64), (5, 3, 24), (0, 8, 64), (2, 15, 64)]
        {
            p.weight_ise_range = range;
            d.decode_block_weights(50.0, &p, &DctSyms { dc_sym: dc, coeffs: &[] }, &mut w).unwrap();
            assert!(w[..25].iter().all(|&v| v == want), "range {range} dc {dc}");
        }
        // Huge negative / positive coefficients clamp to 0 / 64.
        let neg = [DctCoeff { num_zeros: 0, coeff: i16::MIN }];
        d.decode_block_weights(1.0, &p, &DctSyms { dc_sym: 0, coeffs: &neg }, &mut w).unwrap();
        assert!(w[..25].iter().all(|&v| v <= 64));
    }

    #[test]
    fn dual_plane_writes_only_its_plane() {
        let d = GridWeightDct::new(6, 6).unwrap();
        let mut p = params(4, 4);
        p.dual_plane = true;
        let coeffs = [DctCoeff { num_zeros: 0, coeff: 3 }, DctCoeff { num_zeros: 2, coeff: -2 }];
        for plane in 0..2 {
            p.plane_index = plane;
            let mut w = [0xEEu8; 64];
            d.decode_block_weights(20.0, &p, &DctSyms { dc_sym: 16, coeffs: &coeffs }, &mut w).unwrap();
            for (i, &v) in w.iter().enumerate() {
                if i < 32 && i % 2 == plane as usize {
                    assert!(v <= 64);
                } else {
                    assert_eq!(v, 0xEE, "plane {plane} index {i}");
                }
            }
        }
    }

    /// The f32 IDCT against a direct f64 evaluation of the spec formula with f64::cos (dense, every coefficient):
    /// equal except within the f32 rounding error of a rounding boundary.
    #[test]
    fn idct_matches_direct_formula() {
        let mut rng = Rng(0x1234_5678_9abc_def1);
        for &(bw, bh) in &BLOCK_SIZES {
            let d = GridWeightDct::new(bw, bh).unwrap();
            for gh in 2..=bh {
                for gw in 2..=bw {
                    if gw * gh > 64 {
                        continue;
                    }
                    let total = (gw * gh) as usize;
                    let coeffs: Vec<DctCoeff> =
                        (1..total).map(|_| DctCoeff { num_zeros: 0, coeff: (rng.below(9) as i16) - 4 }).collect();
                    let p = DctPlaneParams {
                        weight_ise_range: rng.below(12),
                        span_len: rng.below(400) as f32,
                        ..params(gw, gh)
                    };
                    let q = (rng.below(200) + 1) as f32 / 2.0;
                    let mut w = [0u8; 64];
                    let mut t = DctTrace::default();
                    let s = DctSyms { dc_sym: rng.below(9), coeffs: &coeffs };
                    d.decode_block_weights_traced(q, &p, &s, &mut w, Some(&mut t)).unwrap();
                    // Dense dequantized block from the trace.
                    let mut block = vec![0.0f64; total];
                    for i in 0..t.num_coeffs {
                        let idx = t.coeff_idx[i] as u32;
                        block[idx as usize] =
                            f64::from(dequant_deadzone(coeffs[i].coeff, t.quant[i], idx % gw, idx / gw));
                    }
                    let tol = 1e-5 * (block.iter().map(|v| v.abs()).sum::<f64>() + 64.0);
                    let pi = core::f64::consts::PI;
                    let alpha =
                        |k: u32, n: u32| if k == 0 { (1.0 / f64::from(n)).sqrt() } else { (2.0 / f64::from(n)).sqrt() };
                    for r in 0..gh {
                        for c in 0..gw {
                            let mut s = 0.0;
                            for u in 0..gh {
                                for v in 0..gw {
                                    s += alpha(u, gh)
                                        * (pi * f64::from((2 * r + 1) * u) / f64::from(2 * gh)).cos()
                                        * alpha(v, gw)
                                        * (pi * f64::from((2 * c + 1) * v) / f64::from(2 * gw)).cos()
                                        * block[(u * gw + v) as usize];
                                }
                            }
                            let exact = f64::from(t.mean_weight) + s + 0.5;
                            let want = exact.floor().clamp(0.0, 64.0) as u8;
                            let got = w[(r * gw + c) as usize];
                            let frac = exact - exact.floor();
                            if frac > tol && frac < 1.0 - tol {
                                assert_eq!(got, want, "{bw}x{bh} grid {gw}x{gh} ({r},{c})");
                            }
                        }
                    }
                }
            }
        }
    }

    /// FNV-1a 64 over the little-endian bits of all 649 basis constants (N = 2..12, `k * N + x` order). Pins the
    /// tables to the C++ `basisu_idct.h` literals (hash computed independently from the C++ header text).
    #[test]
    fn basis_bits_golden_hash() {
        let mut h: u64 = 0xcbf2_9ce4_8422_2325;
        let mut n_vals = 0;
        for n in 2..=12 {
            for v in basis(n).unwrap() {
                n_vals += 1;
                for b in v.to_bits().to_le_bytes() {
                    h ^= u64::from(b);
                    h = h.wrapping_mul(0x0000_0100_0000_01b3);
                }
            }
        }
        assert_eq!(n_vals, 649);
        assert_eq!(h, 0x9584_b56e_5c46_b7d1);
    }

    /// One plane dumped from C++ (`basisu_idct_scalar.h` / `basisu_idct_sse41.h` / `basisu_idct_neon.h`, which all
    /// agree bit-for-bit): inputs, the IDCT output bits and the final values.
    struct Golden {
        bw: u32,
        bh: u32,
        gw: u32,
        gh: u32,
        dual: bool,
        plane: u32,
        range: u32,
        int_q: u32,
        dc: u32,
        span_bits: u32,
        coeffs: &'static [(u16, i16)],
        idct_bits: &'static [u32],
        vals: &'static [u8],
    }

    /// The Rust IDCT output is bit-identical to C++-dumped scalar-path vectors.
    #[test]
    fn idct_matches_cpp_golden_vectors() {
        let golden = [
            Golden {
                bw: 8,
                bh: 8,
                gw: 5,
                gh: 5,
                dual: false,
                plane: 0,
                range: 11,
                int_q: 96,
                dc: 119,
                span_bits: 0x4380bdf3,
                coeffs: &[
                    (0, 1),
                    (0, -1),
                    (0, 2),
                    (0, -1),
                    (0, 1),
                    (0, -2),
                    (0, 2),
                    (0, -2),
                    (0, -1),
                    (0, -2),
                    (0, 1),
                    (0, 2),
                    (0, 2),
                    (0, 1),
                    (0, 2),
                    (0, -1),
                    (0, -2),
                    (0, -2),
                    (0, -1),
                    (0, -2),
                ],
                idct_bits: &[
                    0xc03803d8, 0xc0bca64a, 0x40c2c1f0, 0xc14b6354, 0x4145a24b, 0x41bf902b, 0xc156d540, 0xc030cbd8,
                    0x3e28da80, 0x40f2c718, 0xc14cbad2, 0xc100d0ff, 0x40aaa8b6, 0xc082d50b, 0xc1437bf5, 0x3f966878,
                    0x41a51e5c, 0x40392778, 0xc1716ad0, 0xc0a87413, 0xc07f5af8, 0x410b28ae, 0xc0442228, 0x3fe671bc,
                    0x4138ecb1,
                ],
                vals: &[
                    64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64,
                ],
            },
            Golden {
                bw: 8,
                bh: 5,
                gw: 6,
                gh: 4,
                dual: false,
                plane: 0,
                range: 1,
                int_q: 38,
                dc: 5,
                span_bits: 0x00000000,
                coeffs: &[
                    (0, 1),
                    (0, 4),
                    (0, -6),
                    (0, 5),
                    (0, -2),
                    (0, 1),
                    (0, -4),
                    (0, -8),
                    (0, 8),
                    (0, -3),
                    (0, -8),
                    (0, 6),
                    (0, 4),
                    (0, 6),
                    (0, -5),
                    (0, 1),
                    (0, -1),
                    (0, 8),
                    (0, -5),
                    (0, 7),
                    (0, -1),
                    (0, -2),
                    (0, 4),
                ],
                idct_bits: &[
                    0xc2835e1c, 0xc523db68, 0x4535c4e4, 0xc4ee5b26, 0x4604c797, 0xc5a25fd6, 0x44b400a9, 0x434aca10,
                    0x452237f3, 0xc5335eec, 0xc5ce1ec8, 0x451fba99, 0x45a2217e, 0xc59ad33a, 0x45319f40, 0xc3d665d0,
                    0x45929adf, 0xc4278964, 0xc57e2cbd, 0x44b7a7d8, 0xc50a75de, 0x44ffa6e6, 0xc59a0b19, 0x45024c3b,
                ],
                vals: &[0, 0, 64, 0, 64, 0, 64, 64, 64, 0, 0, 64, 64, 0, 64, 0, 64, 0, 0, 64, 0, 64, 0, 64],
            },
            Golden {
                bw: 10,
                bh: 10,
                gw: 3,
                gh: 7,
                dual: true,
                plane: 0,
                range: 4,
                int_q: 120,
                dc: 6,
                span_bits: 0x43052397,
                coeffs: &[(4, -1), (8, 1), (0, 2), (3, -2), (1, 2)],
                idct_bits: &[
                    0xbf1d779c, 0x40c0574e, 0x40b62b2c, 0xbfd62c98, 0xc0e13bc1, 0xc19ac7b2, 0xc0418624, 0x41537d1f,
                    0x41b4214c, 0x4090f35e, 0xc0c5821e, 0xc1be8a81, 0xc1189cfe, 0x40d68354, 0x41800390, 0x40ce685b,
                    0x3f8adec4, 0xc13395b0, 0xc0875f6d, 0x40194df8, 0x4004f600,
                ],
                vals: &[47, 54, 54, 46, 41, 29, 45, 61, 64, 53, 42, 24, 38, 55, 64, 54, 49, 37, 44, 50, 50],
            },
            Golden {
                bw: 8,
                bh: 5,
                gw: 4,
                gh: 2,
                dual: false,
                plane: 0,
                range: 6,
                int_q: 115,
                dc: 23,
                span_bits: 0x43372243,
                coeffs: &[(2, 1), (2, -1), (0, -2)],
                idct_bits: &[
                    0xc040e456, 0x41553548, 0xc1005af7, 0xc01284e2, 0x4040e456, 0xc1553548, 0x41005af7, 0x401284e2,
                ],
                vals: &[43, 59, 38, 44, 49, 33, 54, 48],
            },
            Golden {
                bw: 10,
                bh: 8,
                gw: 8,
                gh: 8,
                dual: false,
                plane: 0,
                range: 4,
                int_q: 138,
                dc: 8,
                span_bits: 0x437cb30e,
                coeffs: &[(7, -7), (5, -2), (0, 6), (11, -4), (8, 5), (5, -6), (11, 6), (3, 8), (2, -5), (1, 8)],
                idct_bits: &[
                    0x409ea91c, 0xc117fdf4, 0xbe5fbe60, 0x41473f2c, 0xc12b0e60, 0xc0f24303, 0x41b24f3a, 0xc13b8570,
                    0xc21686c3, 0x4205ac10, 0xc236dc3a, 0x415f5da6, 0xc1432cd0, 0x4217b41b, 0xc1a507f4, 0x41f6f53a,
                    0x421c9c48, 0xc08e5638, 0xc0b92c70, 0x428f5e84, 0xc28bd86c, 0xc00028e0, 0x4189e5bc, 0xc237a87b,
                    0xc23e90cd, 0x4217ada8, 0xc1fdb91a, 0xc1da8682, 0x41e89ef4, 0x41bf68da, 0xc1c90b16, 0x422384a4,
                    0x428f9971, 0xc289343e, 0x42ba239c, 0xc1fb8fde, 0x4204d423, 0xc2c9b7ae, 0x42a2c85a, 0xc29d1f9f,
                    0xc2627a12, 0x428c788d, 0xc2b06414, 0x423e6ef5, 0xc23762c0, 0x42a0d007, 0xc265c912, 0x42476e00,
                    0x420e0c1c, 0xc22a2be9, 0x42416526, 0xc17f4bf6, 0x418dbe63, 0xc2608d48, 0x425d5417, 0xc2291867,
                    0xc130aebc, 0xc126715e, 0x41005d27, 0xc1cdce18, 0x41dbe685, 0xc17cfda6, 0x41b988fe, 0x4088fb98,
                ],
                vals: &[
                    64, 55, 64, 64, 53, 56, 64, 52, 26, 64, 18, 64, 52, 64, 43, 64, 64, 60, 58, 64, 0, 62, 64, 18, 16,
                    64, 32, 37, 64, 64, 39, 64, 64, 0, 64, 33, 64, 0, 64, 0, 7, 64, 0, 64, 18, 64, 7, 64, 64, 21, 64,
                    48, 64, 8, 64, 22, 53, 54, 64, 38, 64, 48, 64, 64,
                ],
            },
        ];
        for g in &golden {
            let d = GridWeightDct::new(g.bw, g.bh).unwrap();
            let coeffs: Vec<DctCoeff> = g.coeffs.iter().map(|&(r, c)| DctCoeff { num_zeros: r, coeff: c }).collect();
            let p = DctPlaneParams {
                grid_width: g.gw,
                grid_height: g.gh,
                dual_plane: g.dual,
                plane_index: g.plane,
                weight_ise_range: g.range,
                span_len: f32::from_bits(g.span_bits),
            };
            let mut w = [0u8; 64];
            let mut t = DctTrace::default();
            let s = DctSyms { dc_sym: g.dc, coeffs: &coeffs };
            d.decode_block_weights_traced(g.int_q as f32 / 2.0, &p, &s, &mut w, Some(&mut t)).unwrap();
            let total = (g.gw * g.gh) as usize;
            let bits: Vec<u32> = t.idct[..total].iter().map(|v| v.to_bits()).collect();
            assert_eq!(bits, g.idct_bits, "{}x{} grid {}x{}", g.bw, g.bh, g.gw, g.gh);
            let planes = if g.dual { 2 } else { 1 };
            let vals: Vec<u8> = (0..total).map(|i| w[g.plane as usize + i * planes]).collect();
            assert_eq!(vals, g.vals);
        }
    }

    /// 5,220-plane sweep across all 87 valid 2x2..12x12 (<= 64 samples) grids covering nc = 0, 1, 2, sparse, and dense
    /// coefficient lists. Both FNV-1a 64 hashes are pinned directly against C++ `idct_2d_scalar` / `idct_2d_sse41`
    /// (`transcoder/basisu_idct_scalar.h` and `basisu_idct_sse41.h`, which agree bit-for-bit).
    #[test]
    fn idct_all_87_grids_matches_cpp_scalar_and_simd() {
        let mut s: u64 = 0x51a7_c0de_1234_5678;
        let mut next = || {
            s ^= s << 13;
            s ^= s >> 7;
            s ^= s << 17;
            s
        };
        let mut h_bits: u64 = 0xcbf2_9ce4_8422_2325;
        let mut h_w: u64 = 0xcbf2_9ce4_8422_2325;
        let mut planes = 0u32;

        for gh in 2u32..=12 {
            for gw in 2u32..=12 {
                let total = gw * gh;
                if total > 64 {
                    continue;
                }
                let n_h = gh as usize;
                let n_w = gw as usize;
                let bh = basis(gh).unwrap();
                let bw = basis(gw).unwrap();
                for t in 0..60 {
                    let nc = if t == 0 {
                        0
                    } else if t <= 3 {
                        1
                    } else if t <= 6 {
                        2
                    } else {
                        ((next() % u64::from(total - 1)) as usize) + 1
                    };
                    let mut coeff_vals = [0.0f32; MAX_GRID_WEIGHTS];
                    let mut row_ofs = [0usize; MAX_GRID_WEIGHTS];
                    let mut col_ofs = [0usize; MAX_GRID_WEIGHTS];
                    for i in 0..nc {
                        let idx = ((next() % u64::from(total - 1)) as u32) + 1;
                        let iv = ((next() % 2001) as i32) - 1000;
                        coeff_vals[i] = (iv as f32) * 0.25;
                        row_ofs[i] = ((idx / gw) as usize) * n_h;
                        col_ofs[i] = ((idx % gw) as usize) * n_w;
                    }
                    let mean_weight = (next() % 65) as f32;
                    let mut idct = [0.0f32; MAX_GRID_WEIGHTS];
                    let mut weights = [0u8; MAX_GRID_WEIGHTS];
                    idct_2d_outer_product(
                        bh,
                        bw,
                        n_h,
                        n_w,
                        &coeff_vals,
                        &row_ofs,
                        &col_ofs,
                        nc,
                        mean_weight,
                        0,
                        1,
                        &mut idct,
                        &mut weights,
                    );
                    for i in 0..(total as usize) {
                        for b in idct[i].to_bits().to_le_bytes() {
                            h_bits ^= u64::from(b);
                            h_bits = h_bits.wrapping_mul(0x0000_0100_0000_01b3);
                        }
                        h_w ^= u64::from(weights[i]);
                        h_w = h_w.wrapping_mul(0x0000_0100_0000_01b3);
                    }
                    planes += 1;
                }
            }
        }
        assert_eq!(planes, 5220);
        assert_eq!(h_bits, 0x4043_4b1e_a1da_4315);
        assert_eq!(h_w, 0x8291_c456_95b2_9e1a);
    }

    #[test]
    fn never_panics_on_random_inputs() {
        let mut rng = Rng(42);
        let blocks: Vec<GridWeightDct> = BLOCK_SIZES.iter().map(|&(w, h)| GridWeightDct::new(w, h).unwrap()).collect();
        let mut coeffs = [DctCoeff::default(); 80];
        let mut w = [0u8; 64];
        for _ in 0..20_000 {
            let d = &blocks[rng.below(14) as usize];
            let n = rng.below(80) as usize;
            for c in coeffs.iter_mut().take(n) {
                *c = DctCoeff { num_zeros: (rng.below(5) as u16) * (rng.below(3) as u16), coeff: rng.next() as i16 };
            }
            let p = DctPlaneParams {
                grid_width: rng.below(14),
                grid_height: rng.below(14),
                dual_plane: rng.below(2) == 1,
                plane_index: rng.below(3),
                weight_ise_range: rng.below(13),
                span_len: f32::from_bits(rng.next()),
            };
            let q = if rng.below(4) == 0 { f32::from_bits(rng.next()) } else { (rng.below(200) + 1) as f32 / 2.0 };
            let s = DctSyms { dc_sym: rng.next(), coeffs: &coeffs[..n] };
            if d.decode_block_weights(q, &p, &s, &mut w).is_ok() {
                assert!(w.iter().all(|&v| v <= 64));
            }
        }
    }

    #[test]
    fn errors_display() {
        assert!(DctError::RunOverflow.to_string().contains("run"));
    }
}
