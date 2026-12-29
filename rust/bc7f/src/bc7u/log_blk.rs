// bc7u/log_blk.rs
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

//! The logical BC7 block layer: C++ `bc7u::log_bc7_block` (`basisu_transcoder_internal.h`) and its functions (`basisu_transcoder.cpp`).
//!
//! A logical block holds exactly the fields packed in a physical block; [`unpack_bc7_log`] then [`pack_bc7`] is
//! lossless for every valid physical block (the unpacked anchor weights never have their MSB set, so the packers
//! never swap endpoints).
//!
//! PORTING NOTE (names): the C++ `unpack_bc7` overloads taking a `log_bc7_block` are [`unpack_bc7_log`] (physical ->
//! logical) and [`unpack_bc7_log_to_pixels`] (logical -> pixels); the physical -> pixels one is
//! [`super::unpack_bc7`].
//!
//! PORTING NOTE (caller errors): logical blocks come from callers and may be invalid. Where the C++ only asserts,
//! the Rust has a `debug_assert!` and computes the same result; where an invalid field would make the C++ index
//! out of bounds (UB: more than 3 subsets, a subset index >= 3, `m_mode4_index_selector > 1`,
//! `m_dp_rotation_index > 4`, `m_num_planes > 2`, `m_num_pbits > 6`, a mode outside 0-7 where a table is indexed by
//! it, a pattern index >= 64), the Rust has a `debug_assert!` and returns false / does nothing / clamps the loop
//! count, never panicking in release. [`validate_log_blk`] (like the C++) rejects most of these, but it does not
//! range-check `m_mode4_index_selector` or `m_pbits`.

// The C++ is all `uint32_t` / `int` / `(uint8_t)` casts on small values; the loops mirror the C++ index loops.
#![allow(
    clippy::cast_possible_truncation,
    clippy::cast_lossless,
    clippy::cast_possible_wrap,
    clippy::cast_sign_loss,
    clippy::cast_precision_loss,
    clippy::needless_range_loop,
    clippy::too_many_arguments
)]

use std::sync::OnceLock;

use super::{bc7_dequant, bc7_dequant_pbit, bc7_interp, determine_bc7_mode, shl32};
use crate::bc7f::pack::{
    determine_shared_pbits, determine_unique_pbits, encode_mode0_rgb_block, encode_mode1_rgb_block,
    encode_mode2_rgb_block, encode_mode3_rgb_block, encode_mode4_rgba_block, encode_mode5_rgba_block,
    encode_mode6_rgba_block, encode_mode7_rgba_block, fast_roundf_int,
};
use crate::tables::{
    Bc7Block, ColorRgba, G_BC7_PARTITION2, G_BC7_PARTITION3, G_BC7_TABLE_ANCHOR_INDEX_SECOND_SUBSET,
    G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_1, G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_2, G_BC7_WEIGHTS2, G_BC7_WEIGHTS3,
    G_BC7_WEIGHTS4, optimal_endpoints,
};

/// C++ `basist::g_bc7_num_subsets` (`basisu_transcoder.cpp`).
pub const G_BC7_NUM_SUBSETS: [u8; 8] = [3, 2, 3, 2, 1, 1, 1, 2];
/// C++ `basist::g_bc7_partition_bits` (`basisu_transcoder.cpp`).
pub const G_BC7_PARTITION_BITS: [u8; 8] = [4, 6, 6, 6, 0, 0, 0, 6];
/// C++ `basist::g_bc7_color_index_bitcount` (`basisu_transcoder.cpp`).
pub const G_BC7_COLOR_INDEX_BITCOUNT: [u8; 8] = [3, 3, 2, 2, 2, 2, 4, 2];
/// C++ `basist::g_bc7_alpha_index_bitcount` (`basisu_transcoder.cpp`). Note mode 6 has 4 and mode 7 has 2 (single plane modes;
/// only read for dual plane modes 4 and 5).
pub const G_BC7_ALPHA_INDEX_BITCOUNT: [u8; 8] = [0, 0, 0, 0, 3, 2, 4, 2];

/// C++ `bc7u::log_bc7_block` (`basisu_transcoder_internal.h`): a logical BC7 block, directly corresponding to the data packed into a physical
/// block. Field names are the C++ ones.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct LogBc7Block {
    /// 0-7, -1 = invalid.
    pub m_mode: i8,
    /// 1-3 subsets.
    pub m_num_partitions: u8,
    /// 0, 4 or 6.
    pub m_pattern_bits: u8,
    /// 0-15 (mode 0) or 0-63 (modes 1-3, 7).
    pub m_pattern_index: u8,
    /// 1-2.
    pub m_num_planes: u8,
    /// 0-3 for mode 4/5, 0 for other modes.
    pub m_dp_rotation_index: u8,
    /// 0 or 1 for mode 4 (which weight plane has the RGB weights; the other plane has alpha), otherwise always 0.
    /// This is the vector plane's weight plane (BEFORE the final component rotation / swapping).
    pub m_mode4_index_selector: u8,
    /// `[rgb or a]`, 0 or 4-8. For mode 4/5 (dual plane) this is BEFORE the component rotation / swapping.
    pub m_endpoint_bits: [u8; 2],
    /// `[subset][l or h][component]`.
    pub m_endpoints: [[[u8; 4]; 2]; 3],
    /// `[plane]`, 2-4. Mode 4: always 2, 3 (`m_mode4_index_selector` selects the RGB plane); mode 5: 2, 2.
    pub m_weight_bits: [u8; 2],
    /// `[plane][texel_index]`.
    pub m_weights: [[u8; 16]; 2],
    /// 0-6, total p-bits for all subsets.
    pub m_num_pbits: u8,
    /// true: p-bits shared per endpoint pair, false: a unique p-bit per endpoint.
    pub m_shared_pbits: bool,
    /// The p-bits.
    pub m_pbits: [u8; 6],
}

impl LogBc7Block {
    /// C++ `log_bc7_block::is_valid` (`basisu_transcoder_internal.h`).
    #[must_use]
    pub fn is_valid(&self) -> bool {
        self.m_mode >= 0
    }

    /// C++ `log_bc7_block::is_dual_plane` (`basisu_transcoder_internal.h`).
    #[must_use]
    pub fn is_dual_plane(&self) -> bool {
        self.m_num_planes == 2
    }

    /// C++ `log_bc7_block::get_num_weight_vals` (`basisu_transcoder_internal.h`): `1 << m_weight_bits[plane_index]`.
    ///
    /// PORTING NOTE: a plane index >= 2 (asserted; C++ UB) gives 0; a shift >= 32 (C++ UB) gives 0.
    #[must_use]
    pub fn get_num_weight_vals(&self, plane_index: u32) -> u32 {
        debug_assert!(plane_index < 2);
        self.m_weight_bits.get(plane_index as usize).map_or(0, |&b| shl32(1, u32::from(b)))
    }

    /// C++ `log_bc7_block::get_num_endpoint_vals` (`basisu_transcoder_internal.h`): `1 << m_endpoint_bits[rgb_or_a_index]`.
    #[must_use]
    pub fn get_num_endpoint_vals(&self, rgb_or_a_index: u32) -> u32 {
        debug_assert!(rgb_or_a_index < 2);
        self.m_endpoint_bits.get(rgb_or_a_index as usize).map_or(0, |&b| shl32(1, u32::from(b)))
    }

    /// C++ `log_bc7_block::get_vector_weight_plane_index` (`basisu_transcoder_internal.h`).
    #[must_use]
    pub fn get_vector_weight_plane_index(&self) -> u32 {
        u32::from(self.m_mode4_index_selector)
    }

    /// C++ `log_bc7_block::get_scalar_weight_plane_index` (`basisu_transcoder_internal.h`): `1 - m_mode4_index_selector` (u32 wrap).
    #[must_use]
    pub fn get_scalar_weight_plane_index(&self) -> u32 {
        1u32.wrapping_sub(u32::from(self.m_mode4_index_selector))
    }

    /// C++ `log_bc7_block::get_color_component_selector` (`basisu_transcoder_internal.h`): the color channel separately interpolated on the
    /// scalar plane (not necessarily plane 1!), or -1 if single plane.
    #[must_use]
    pub fn get_color_component_selector(&self) -> i32 {
        if self.is_dual_plane() { ((u32::from(self.m_dp_rotation_index) + 3) & 3) as i32 } else { -1 }
    }

    /// C++ `log_bc7_block::get_endpoint_channel_weight_plane` (`basisu_transcoder_internal.h`): for endpoint channel `c` (NOT decoded texel
    /// channel `c`), which weight plane interpolates it at the endpoint level.
    #[must_use]
    pub fn get_endpoint_channel_weight_plane(&self, c: u32) -> u32 {
        debug_assert!(c <= 3);

        // always 0 in SP
        if !self.is_dual_plane() {
            return 0;
        }

        // the scalar plane is always endpoint channel 3 (alpha), until the final mode 4/5 channel rotation / swap
        if c == 3 {
            return 1u32.wrapping_sub(u32::from(self.m_mode4_index_selector));
        }

        u32::from(self.m_mode4_index_selector) // vector plane index
    }

    /// C++ `log_bc7_block::get_decoded_channel_weight_plane` (`basisu_transcoder_internal.h`): for each fully decoded pixel, the weight plane
    /// used for decoded channel `c`, taking the mode 4/5 channel rotation and the mode 4 index selector into account.
    #[must_use]
    pub fn get_decoded_channel_weight_plane(&self, c: u32) -> u32 {
        debug_assert!(c <= 3);

        // always 0 in SP
        if !self.is_dual_plane() {
            return 0;
        }

        // determine which channel uses the other (scalar) plane
        let ccs_index = (u32::from(self.m_dp_rotation_index) + 3) & 3;

        if c != ccs_index {
            return u32::from(self.m_mode4_index_selector); // vector plane index
        }

        1u32.wrapping_sub(u32::from(self.m_mode4_index_selector)) // scalar plane index
    }

    /// C++ `log_bc7_block::has_alpha` (`basisu_transcoder_internal.h`).
    #[must_use]
    pub fn has_alpha(&self) -> bool {
        self.m_endpoint_bits[1] != 0
    }

    /// C++ `log_bc7_block::get_num_comps` (`basisu_transcoder_internal.h`): the number of endpoint components (3 or 4).
    #[must_use]
    pub fn get_num_comps(&self) -> u32 {
        if self.m_endpoint_bits[1] != 0 { 4 } else { 3 }
    }

    /// C++ `log_bc7_block::get_num_pbits_per_subset` (`basisu_transcoder_internal.h`).
    #[must_use]
    pub fn get_num_pbits_per_subset(&self) -> u32 {
        if self.m_num_pbits != 0 { if self.m_shared_pbits { 1 } else { 2 } } else { 0 }
    }

    /// C++ `log_bc7_block::clear` (`basisu_transcoder_internal.h`): all zero (`m_mode` 0, not -1).
    pub fn clear(&mut self) {
        *self = Self::default();
    }
}

/// C++ `bc7u::phys_bc7_block` (`basisu_transcoder_internal.h`).
pub type PhysBc7Block = Bc7Block;

/// C++ `bc7u::endpoint_format` (`basisu_transcoder_internal.h`).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct EndpointFormat {
    /// RGB endpoint bits.
    pub m_num_rgb_bits: u8,
    /// Alpha endpoint bits (0 = no alpha).
    pub m_num_a_bits: u8,
    /// p-bits per subset: 0, 1 (shared) or 2 (unique).
    pub m_num_pbits: u8,
}

const fn ef(r: u8, a: u8, p: u8) -> EndpointFormat {
    EndpointFormat { m_num_rgb_bits: r, m_num_a_bits: a, m_num_pbits: p }
}

/// C++ `bc7u::g_endpoint_formats` (`basisu_transcoder.cpp`).
pub const G_ENDPOINT_FORMATS: [EndpointFormat; 8] = [
    ef(4, 0, 2), // 0 (unique pbits)
    ef(6, 0, 1), // 1 (shared pbits)
    ef(5, 0, 0), // 2
    ef(7, 0, 2), // 3 (unique pbits)
    ef(5, 6, 0), // 4
    ef(7, 8, 0), // 5
    ef(7, 7, 2), // 6 (unique pbits)
    ef(5, 5, 2), // 7 (unique pbits)
];

/// C++ `bc7u::dequant_weight` (`basisu_transcoder.cpp`): a BC7 weight index -> its normalized [0, 64] weight; 0 for a bit count
/// outside 2-4 (asserted).
///
/// PORTING NOTE: an index past the table (asserted; C++ UB) gives 0.
#[must_use]
pub fn dequant_weight(w: u32, num_weight_bits: u32) -> i32 {
    let tab: &[u32] = match num_weight_bits {
        2 => &G_BC7_WEIGHTS2,
        3 => &G_BC7_WEIGHTS3,
        4 => &G_BC7_WEIGHTS4,
        _ => {
            debug_assert!(false, "dequant_weight: bad bit count {num_weight_bits}");
            return 0;
        }
    };
    debug_assert!((w as usize) < tab.len());
    tab.get(w as usize).map_or(0, |&v| v as i32)
}

/// C++ `bc7u::g_weight_quant[3][65]` (`basisu_transcoder.cpp`), `[2-4][0-64]`: maps a normalized [0, 64] weight to the nearest
/// quantized index (ties to the lower index). Computed on first use with the C++ `init_weight_quant()` algorithm.
pub fn g_weight_quant() -> &'static [[u8; 65]; 3] {
    static T: OnceLock<[[u8; 65]; 3]> = OnceLock::new();
    T.get_or_init(init_weight_quant)
}

/// C++ `bc7u::init_weight_quant` (`basisu_transcoder.cpp`): builds [`g_weight_quant`] (returned instead of written to a global).
#[must_use]
pub fn init_weight_quant() -> [[u8; 65]; 3] {
    let mut t = [[0u8; 65]; 3];
    for num_weight_bits in 2..=4u32 {
        let num_weight_vals = 1u32 << num_weight_bits;

        for de in 0..=64i32 {
            let mut best_idx = 0u32;
            let mut best_err = u32::MAX;

            for idx in 0..num_weight_vals {
                let dequant = dequant_weight(idx, num_weight_bits);
                let err = (de - dequant).unsigned_abs();
                if err < best_err {
                    best_err = err;
                    best_idx = idx;
                }
            }

            t[(num_weight_bits - 2) as usize][de as usize] = best_idx as u8;
        }
    }
    t
}

/// C++ `bc7u::quant_weight` (`basisu_transcoder_internal.h`): quantizes a normalized [0, 64] weight (silently clamped) to the nearest BC7
/// weight index of `num_weight_bits` (2-4) bits.
///
/// PORTING NOTE: a bit count outside 2-4 (asserted; C++ UB) gives 0.
#[must_use]
pub fn quant_weight(val: i32, num_weight_bits: u32) -> u8 {
    debug_assert!((2..=4).contains(&num_weight_bits));
    let val = val.clamp(0, 64) as usize;
    num_weight_bits.checked_sub(2).and_then(|row| g_weight_quant().get(row as usize)).map_or(0, |row| row[val])
}

/// C++ `bc7u::fetch_bits` (`basisu_transcoder.cpp`): reads 0-8 bits LSB-first at `bit_ofs` of the block, advancing it. Returns 0
/// without advancing if the field would cross bit 128 (asserted; unreachable: every mode's fields total 128 bits).
pub fn fetch_bits(p: &Bc7Block, num_bits: u32, bit_ofs: &mut u32) -> u8 {
    if num_bits == 0 {
        return 0;
    }

    debug_assert!((1..=8).contains(&num_bits));

    if bit_ofs.wrapping_add(num_bits) > 128 || *bit_ofs > 128 {
        debug_assert!(false, "fetch_bits: past the block");
        return 0;
    }

    let byte_ofs = (*bit_ofs >> 3) as usize; // <= 15: bit_ofs + num_bits <= 128, num_bits >= 1
    let b0 = u32::from(p[byte_ofs]);
    let b1 = u32::from(p[(byte_ofs + 1).min(15)]);
    let b = (b0 | (b1 << 8)) >> (*bit_ofs & 7);
    let res = b & shl32(1, num_bits).wrapping_sub(1);

    *bit_ofs += num_bits;

    res as u8
}

/// C++ `bc7u::unpack_bc7(const void* pPhys_block, log_bc7_block& log_blk)` (`basisu_transcoder.cpp`): physical -> logical.
/// Returns false (with `m_mode == -1`, all else 0) for an invalid block (byte 0 == 0). Accepts any 16 bytes.
pub fn unpack_bc7_log(phys: &Bc7Block, log_blk: &mut LogBc7Block) -> bool {
    log_blk.clear();

    let mode = determine_bc7_mode(phys);
    log_blk.m_mode = mode as i8;
    if mode < 0 {
        return false;
    }

    let mut bit_ofs = mode as u32 + 1;

    match mode {
        0 | 2 => {
            log_blk.m_num_partitions = 3;
            log_blk.m_pattern_bits = if mode == 0 { 4 } else { 6 };
            log_blk.m_num_planes = 1;
            log_blk.m_endpoint_bits[0] = if mode == 0 { 4 } else { 5 };
            let num_pbits: usize = if mode == 0 { 6 } else { 0 };
            log_blk.m_num_pbits = num_pbits as u8;
            log_blk.m_weight_bits[0] = if mode == 0 { 3 } else { 2 };

            log_blk.m_pattern_index = fetch_bits(phys, u32::from(log_blk.m_pattern_bits), &mut bit_ofs);

            for c in 0..3 {
                for s in 0..3 {
                    for e in 0..2 {
                        log_blk.m_endpoints[s][e][c] =
                            fetch_bits(phys, u32::from(log_blk.m_endpoint_bits[0]), &mut bit_ofs);
                    }
                }
            }

            for p in 0..num_pbits {
                log_blk.m_pbits[p] = fetch_bits(phys, 1, &mut bit_ofs);
            }

            let pi = log_blk.m_pattern_index as usize; // < 64 (4 or 6 bits)
            let a1 = G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_1[pi] as usize;
            let a2 = G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_2[pi] as usize;
            let wb = u32::from(log_blk.m_weight_bits[0]);
            for i in 0..16 {
                let nbits = if i == 0 || i == a1 || i == a2 { wb - 1 } else { wb };
                log_blk.m_weights[0][i] = fetch_bits(phys, nbits, &mut bit_ofs);
            }
        }
        1 | 3 | 7 => {
            log_blk.m_num_partitions = 2;
            log_blk.m_pattern_bits = 6;
            log_blk.m_num_planes = 1;
            log_blk.m_endpoint_bits[0] = if mode == 7 {
                5
            } else if mode == 1 {
                6
            } else {
                7
            };
            log_blk.m_endpoint_bits[1] = if mode == 7 { 5 } else { 0 };
            log_blk.m_num_pbits = if mode == 1 { 2 } else { 4 };
            log_blk.m_shared_pbits = mode == 1;
            log_blk.m_weight_bits[0] = if mode == 1 { 3 } else { 2 };

            log_blk.m_pattern_index = fetch_bits(phys, u32::from(log_blk.m_pattern_bits), &mut bit_ofs);

            let num_comps = if mode == 7 { 4 } else { 3 };

            for c in 0..num_comps {
                for s in 0..2 {
                    for e in 0..2 {
                        log_blk.m_endpoints[s][e][c] =
                            fetch_bits(phys, u32::from(log_blk.m_endpoint_bits[0]), &mut bit_ofs);
                    }
                }
            }

            for p in 0..log_blk.m_num_pbits as usize {
                log_blk.m_pbits[p] = fetch_bits(phys, 1, &mut bit_ofs);
            }

            let anchor = G_BC7_TABLE_ANCHOR_INDEX_SECOND_SUBSET[log_blk.m_pattern_index as usize] as usize; // < 64
            let wb = u32::from(log_blk.m_weight_bits[0]);
            for i in 0..16 {
                let nbits = if i == 0 || i == anchor { wb - 1 } else { wb };
                log_blk.m_weights[0][i] = fetch_bits(phys, nbits, &mut bit_ofs);
            }
        }
        4 | 5 => {
            log_blk.m_num_partitions = 1;
            log_blk.m_num_planes = 2;
            log_blk.m_endpoint_bits[0] = if mode == 4 { 5 } else { 7 };
            log_blk.m_endpoint_bits[1] = if mode == 4 { 6 } else { 8 };
            log_blk.m_weight_bits[0] = 2;
            log_blk.m_weight_bits[1] = if mode == 4 { 3 } else { 2 };

            log_blk.m_dp_rotation_index = fetch_bits(phys, 2, &mut bit_ofs);

            log_blk.m_mode4_index_selector = if mode == 4 { fetch_bits(phys, 1, &mut bit_ofs) } else { 0 };

            for c in 0..4 {
                for e in 0..2 {
                    log_blk.m_endpoints[0][e][c] =
                        fetch_bits(phys, u32::from(log_blk.m_endpoint_bits[usize::from(c == 3)]), &mut bit_ofs);
                }
            }

            for plane_index in 0..2 {
                let wb = u32::from(log_blk.m_weight_bits[plane_index]);
                for i in 0..16 {
                    log_blk.m_weights[plane_index][i] =
                        fetch_bits(phys, if i == 0 { wb - 1 } else { wb }, &mut bit_ofs);
                }
            }
        }
        _ => {
            // mode 6 (determine_bc7_mode() returns 0-7). PORTING NOTE: no bc7_mode_6 struct/union, plain field reads.
            log_blk.m_num_partitions = 1;
            log_blk.m_num_planes = 1;
            log_blk.m_endpoint_bits[0] = 7;
            log_blk.m_endpoint_bits[1] = 7;
            log_blk.m_num_pbits = 2;
            log_blk.m_weight_bits[0] = 4;

            for c in 0..4 {
                log_blk.m_endpoints[0][0][c] = fetch_bits(phys, 7, &mut bit_ofs);
                log_blk.m_endpoints[0][1][c] = fetch_bits(phys, 7, &mut bit_ofs);
            }

            for p in 0..2 {
                log_blk.m_pbits[p] = fetch_bits(phys, 1, &mut bit_ofs);
            }

            for w in 0..16 {
                log_blk.m_weights[0][w] = fetch_bits(phys, if w == 0 { 3 } else { 4 }, &mut bit_ofs);
            }
        }
    }

    debug_assert_eq!(bit_ofs, 128);

    true
}

/// C++ `bc7u::unpack_endpoints` (`basisu_transcoder.cpp`): subset `subset`'s two endpoints dequantized to 8 bits (raw: for dual
/// plane, one component may still be swapped with alpha, which decoding handles). Alpha is 255 for 3-component
/// blocks.
///
/// PORTING NOTE: `subset >= 3` (asserted; C++ UB) leaves `endpoints` untouched.
pub fn unpack_endpoints(log_blk: &LogBc7Block, endpoints: &mut [ColorRgba; 2], subset: u32) {
    debug_assert!(subset < u32::from(log_blk.m_num_partitions));
    let Some(src) = log_blk.m_endpoints.get(subset as usize) else {
        debug_assert!(false, "unpack_endpoints: subset {subset} >= 3");
        return;
    };

    let num_comps = log_blk.get_num_comps() as usize;

    endpoints[0][3] = 255;
    endpoints[1][3] = 255;

    for e in 0..2 {
        for c in 0..num_comps {
            let bits = u32::from(log_blk.m_endpoint_bits[usize::from(c == 3)]);
            let v = u32::from(src[e][c]);
            endpoints[e][c] = if log_blk.m_num_pbits != 0 {
                // index <= 5: subset < 3
                let pi = if log_blk.m_shared_pbits { subset as usize } else { subset as usize * 2 + e };
                bc7_dequant_pbit(v, u32::from(log_blk.m_pbits[pi]), bits) as u8
            } else {
                bc7_dequant(v, bits) as u8
            };
        }
    }
}

/// C++ `bc7u::pack_endpoints` (`basisu_transcoder.cpp`): quantizes two 8-bit RGBA endpoints into mode `mode_index`'s endpoint
/// format, choosing p-bits (shared or unique) by the C++ float search. Does not apply any mode 4/5 channel swap.
/// Uses float math (the C++ operation order; see [`crate::bc7f::pack`]).
///
/// PORTING NOTE: `mode_index >= 8` (asserted; C++ UB) does nothing.
pub fn pack_endpoints(mode_index: u32, src: &[ColorRgba; 2], dst: &mut [ColorRgba; 2], dst_pbits: &mut [u8; 2]) {
    debug_assert!(mode_index < 8);
    let Some(fmt) = G_ENDPOINT_FORMATS.get(mode_index as usize) else {
        return;
    };

    let num_rgb_bits = u32::from(fmt.m_num_rgb_bits);
    let num_a_bits = u32::from(fmt.m_num_a_bits);
    let num_pbits = u32::from(fmt.m_num_pbits);
    let num_comps = if num_a_bits != 0 { 4 } else { 3 };

    let s_scale: f32 = 1.0 / 255.0; // C++ `const float S`

    let mut xl = [0.0f32; 4];
    let mut xh = [0.0f32; 4];
    for c in 0..4 {
        xl[c] = f32::from(src[0][c]) * s_scale;
        xh[c] = f32::from(src[1][c]) * s_scale;
    }

    if num_pbits == 0 {
        let rgb_scale = ((1i32 << num_rgb_bits) - 1) as f32;
        let a_scale = ((1i32 << num_a_bits) - 1) as f32;

        for c in 0..4 {
            let scale = if c == 3 { a_scale } else { rgb_scale };
            dst[0][c] = fast_roundf_int(xl[c] * scale).clamp(0, 255) as u8;
            dst[1][c] = fast_roundf_int(xh[c] * scale).clamp(0, 255) as u8;
        }

        dst_pbits[0] = 0;
        dst_pbits[1] = 0;
    } else if num_pbits == 1 {
        debug_assert_eq!(mode_index, 1);

        let mut best_min_color: ColorRgba = [0; 4];
        let mut best_max_color: ColorRgba = [0; 4];
        let mut best_pbits = [0u32; 2];

        determine_shared_pbits(
            num_comps,
            num_rgb_bits,
            &xl,
            &xh,
            &mut best_min_color,
            &mut best_max_color,
            &mut best_pbits,
        );

        dst[0] = best_min_color;
        dst[1] = best_max_color;
        dst_pbits[0] = best_pbits[0] as u8;
        dst_pbits[1] = best_pbits[0] as u8;
    } else {
        debug_assert_eq!(num_pbits, 2);

        let mut best_min_color: ColorRgba = [0; 4];
        let mut best_max_color: ColorRgba = [0; 4];
        let mut best_pbits = [0u32; 2];

        determine_unique_pbits(
            num_comps,
            num_rgb_bits,
            &xl,
            &xh,
            &mut best_min_color,
            &mut best_max_color,
            &mut best_pbits,
        );

        dst[0] = best_min_color;
        dst[1] = best_max_color;
        dst_pbits[0] = best_pbits[0] as u8;
        dst_pbits[1] = best_pbits[1] as u8;
    }
}

/// C++ `bc7u::quant_endpoint_pbit` (`basisu_transcoder.cpp`): quantizes an 8-bit value to a `comp_bits + 1`-bit BC7 endpoint lattice
/// point with parity `p` (the p-bit), round to nearest. `iscalep = (1 << (comp_bits + 1)) - 1`.
#[inline]
#[must_use]
pub fn quant_endpoint_pbit(v8: u32, p: i32, iscalep: i32) -> i32 {
    let k = (v8 as i32).wrapping_mul(iscalep).wrapping_add(255).wrapping_sub(255 * p) / 510;
    k.wrapping_mul(2).wrapping_add(p).clamp(p, iscalep - 1 + p)
}

/// C++ `bc7u::quant_endpoint` (`basisu_transcoder.cpp`): no-p-bit modes (2, 4, 5): round to nearest into the `num_bits` field range
/// (the exact rational form of `fast_roundf_int(v / 255 * maxv)`).
#[inline]
#[must_use]
pub fn quant_endpoint(v8: u32, num_bits: u32) -> u32 {
    let maxv = shl32(1, num_bits).wrapping_sub(1);
    v8.wrapping_mul(maxv).wrapping_mul(2).wrapping_add(255) / 510
}

/// `(xq << (8 - total_bits)) | ((xq << (8 - total_bits)) >> total_bits)` in the C++ `int` arithmetic.
#[inline]
fn scale_int(xq: i32, total_bits: u32) -> i32 {
    let s = xq.checked_shl(8u32.wrapping_sub(total_bits)).unwrap_or(0);
    s | s.checked_shr(total_bits).unwrap_or(0)
}

/// C++ `bc7u::determine_unique_pbits_int` (`basisu_transcoder.cpp`): the exact integer form of `bc7f::determine_unique_pbits`.
pub fn determine_unique_pbits_int(
    total_comps: u32,
    comp_bits: u32,
    xl: &[u8; 4],
    xh: &[u8; 4],
    best_min_color: &mut ColorRgba,
    best_max_color: &mut ColorRgba,
    best_pbits: &mut [u32; 2],
) {
    debug_assert!(total_comps <= 4 && comp_bits <= 7);
    let total_bits = comp_bits.wrapping_add(1);
    let iscalep = 1i32.checked_shl(total_bits).unwrap_or(0).wrapping_sub(1);

    let mut best_err0 = u64::MAX;
    let mut best_err1 = u64::MAX;

    for p in 0..2i32 {
        let mut x_min = [0i32; 4];
        let mut x_max = [0i32; 4];
        let mut s_l = [0i32; 4];
        let mut s_h = [0i32; 4];

        for c in 0..4 {
            x_min[c] = quant_endpoint_pbit(u32::from(xl[c]), p, iscalep);
            x_max[c] = quant_endpoint_pbit(u32::from(xh[c]), p, iscalep);
            s_l[c] = scale_int(x_min[c], total_bits);
            s_h[c] = scale_int(x_max[c], total_bits);
        }

        let mut err0 = 0u64;
        let mut err1 = 0u64;
        for i in 0..(total_comps.min(4) as usize) {
            let d0 = i64::from(s_l[i]) - i64::from(xl[i]);
            let d1 = i64::from(s_h[i]) - i64::from(xh[i]);
            err0 = err0.wrapping_add(d0.wrapping_mul(d0) as u64);
            err1 = err1.wrapping_add(d1.wrapping_mul(d1) as u64);
        }

        if err0 < best_err0 {
            best_err0 = err0;
            best_pbits[0] = p as u32;
            for j in 0..4 {
                best_min_color[j] = (x_min[j] >> 1) as u8;
            }
        }

        if err1 < best_err1 {
            best_err1 = err1;
            best_pbits[1] = p as u32;
            for j in 0..4 {
                best_max_color[j] = (x_max[j] >> 1) as u8;
            }
        }
    }
}

/// C++ `bc7u::determine_shared_pbits_int` (`basisu_transcoder.cpp`): the exact integer form of `bc7f::determine_shared_pbits`.
pub fn determine_shared_pbits_int(
    total_comps: u32,
    comp_bits: u32,
    xl: &[u8; 4],
    xh: &[u8; 4],
    best_min_color: &mut ColorRgba,
    best_max_color: &mut ColorRgba,
    best_pbits: &mut [u32; 2],
) {
    debug_assert!(total_comps <= 4 && comp_bits <= 7);
    let total_bits = comp_bits.wrapping_add(1);
    let iscalep = 1i32.checked_shl(total_bits).unwrap_or(0).wrapping_sub(1);

    let mut best_err = u64::MAX;

    for p in 0..2i32 {
        let mut x_min = [0i32; 4];
        let mut x_max = [0i32; 4];
        let mut s_l = [0i32; 4];
        let mut s_h = [0i32; 4];

        for c in 0..4 {
            x_min[c] = quant_endpoint_pbit(u32::from(xl[c]), p, iscalep);
            x_max[c] = quant_endpoint_pbit(u32::from(xh[c]), p, iscalep);
            s_l[c] = scale_int(x_min[c], total_bits);
            s_h[c] = scale_int(x_max[c], total_bits);
        }

        let mut err = 0u64;
        for i in 0..(total_comps.min(4) as usize) {
            let d0 = i64::from(s_l[i]) - i64::from(xl[i]);
            let d1 = i64::from(s_h[i]) - i64::from(xh[i]);
            err = err.wrapping_add(d0.wrapping_mul(d0).wrapping_add(d1.wrapping_mul(d1)) as u64);
        }

        if err < best_err {
            best_err = err;
            best_pbits[0] = p as u32;
            best_pbits[1] = p as u32;
            for j in 0..4 {
                best_min_color[j] = (x_min[j] >> 1) as u8;
                best_max_color[j] = (x_max[j] >> 1) as u8;
            }
        }
    }
}

/// C++ `bc7u::pack_endpoints_int` (`basisu_transcoder.cpp`): the all-integer [`pack_endpoints`] (no float math), used to requantize
/// a predictor block's dequantized 8-bit RGBA endpoints into the current block's mode for endpoint DPCM.
///
/// PORTING NOTE: `mode_index >= 8` (asserted; C++ UB) does nothing.
pub fn pack_endpoints_int(mode_index: u32, src: &[ColorRgba; 2], dst: &mut [ColorRgba; 2], dst_pbits: &mut [u8; 2]) {
    debug_assert!(mode_index < 8);
    let Some(fmt) = G_ENDPOINT_FORMATS.get(mode_index as usize) else {
        return;
    };

    let num_comps = if fmt.m_num_a_bits != 0 { 4 } else { 3 };

    dst_pbits[0] = 0;
    dst_pbits[1] = 0;

    if fmt.m_num_pbits == 0 {
        for e in 0..2 {
            for c in 0..4 {
                let nbits = u32::from(if c == 3 { fmt.m_num_a_bits } else { fmt.m_num_rgb_bits });
                dst[e][c] = if nbits != 0 { quant_endpoint(u32::from(src[e][c]), nbits) as u8 } else { 0 };
            }
        }
    } else {
        let l8 = src[0];
        let h8 = src[1];

        let mut pbits = [0u32; 2];
        let [dst_lo, dst_hi] = dst;

        if fmt.m_num_pbits == 1 {
            determine_shared_pbits_int(num_comps, u32::from(fmt.m_num_rgb_bits), &l8, &h8, dst_lo, dst_hi, &mut pbits);
        } else {
            determine_unique_pbits_int(num_comps, u32::from(fmt.m_num_rgb_bits), &l8, &h8, dst_lo, dst_hi, &mut pbits);
        }

        dst_pbits[0] = pbits[0] as u8;
        dst_pbits[1] = pbits[1] as u8;
    }
}

/// C++ `bc7u::endpoint_dpcm` (`basisu_transcoder.cpp`): DPCM-codes (`decode_flag == false`) or decodes (`true`) subset
/// `subset_index`'s endpoints and p-bits of `log_blk` against subset `predictor_subset_index` of `predictor_log_blk`,
/// requantized into `log_blk`'s mode. Residuals are in RR GG BB AA order (`num_residuals` = 6 or 8); `bits` holds
/// the per-subset p-bit deltas (`num_pbits` = 0-2). No float math. Encoding writes `residuals`; decoding reads them
/// and writes `log_blk`.
///
/// PORTING NOTE: an invalid `log_blk` mode or `subset_index >= 3` (asserted; C++ UB) does nothing.
pub fn endpoint_dpcm(
    decode_flag: bool,
    predictor_log_blk: &LogBc7Block,
    predictor_subset_index: u32,
    log_blk: &mut LogBc7Block,
    subset_index: u32,
    residuals: &mut [u8; 8],
    num_residuals: &mut u32,
    bits: &mut [u8; 2],
    num_pbits: &mut u32,
) {
    debug_assert!(predictor_log_blk.is_valid());
    debug_assert!(log_blk.is_valid());

    let mode_index = log_blk.m_mode as u32; // C++: -1 -> 0xFFFFFFFF
    debug_assert!(mode_index < 8);
    let Some(fmt) = G_ENDPOINT_FORMATS.get(mode_index as usize) else {
        return;
    };
    if subset_index >= 3 {
        debug_assert!(false, "endpoint_dpcm: subset_index {subset_index} >= 3");
        return;
    }
    let si = subset_index as usize;

    let mut pred_endpoints: [ColorRgba; 2] = [[0; 4]; 2];
    unpack_endpoints(predictor_log_blk, &mut pred_endpoints, predictor_subset_index);

    if predictor_log_blk.is_dual_plane() {
        // convert to plain RGBA (A = the channel in the 2nd plane, we need to undo that)
        let pred_ccs_index = predictor_log_blk.get_color_component_selector() as usize; // 0-3
        pred_endpoints[0].swap(pred_ccs_index, 3);
        pred_endpoints[1].swap(pred_ccs_index, 3);
    }

    let ccs_index = log_blk.get_color_component_selector();

    if log_blk.is_dual_plane() {
        // convert from plain RGBA: put the channel on the 2nd plane into A
        pred_endpoints[0].swap(ccs_index as usize, 3);
        pred_endpoints[1].swap(ccs_index as usize, 3);
    }

    // Now pack our predicted endpoints into the local block's domain
    let mut packed_endpoints: [ColorRgba; 2] = [[0; 4]; 2];
    let mut packed_pbits = [0u8; 2];
    pack_endpoints_int(mode_index, &pred_endpoints, &mut packed_endpoints, &mut packed_pbits);

    let num_comps = log_blk.get_num_comps() as usize; // 3 or 4

    *num_residuals = num_comps as u32 * 2;
    *num_pbits = u32::from(fmt.m_num_pbits); // num pbits per subset
    debug_assert_eq!(*num_pbits * u32::from(log_blk.m_num_partitions), u32::from(log_blk.m_num_pbits));
    let npb = fmt.m_num_pbits as usize;

    // subtract G from RB to mostly decorrelate (G unmodified), but first determine where G and A actually are,
    // taking dual plane modes into account
    let mut g_channel = 1usize;
    let mut a_channel = 3usize;
    if log_blk.is_dual_plane() {
        debug_assert_eq!(num_comps, 4);
        a_channel = ccs_index as usize;
        if ccs_index == 1 {
            g_channel = 3;
        }
    } else {
        debug_assert!(num_comps >= 3);
    }

    if decode_flag {
        // Don't modify the originals.
        // C++ copies num_comps * 2 bytes into an uninitialised temp[8]; with an invalid dual plane block of 3
        // components and ccs_index == 1 it would read temp[6/7] uninitialised. Here the whole array is copied.
        let mut temp_residuals = *residuals;

        for c in 0..num_comps {
            if c == g_channel || c == a_channel {
                continue;
            }
            temp_residuals[c * 2] = temp_residuals[c * 2].wrapping_add(temp_residuals[g_channel * 2]);
            temp_residuals[c * 2 + 1] = temp_residuals[c * 2 + 1].wrapping_add(temp_residuals[g_channel * 2 + 1]);
        }

        for c in 0..num_comps {
            let nbits = u32::from(log_blk.m_endpoint_bits[usize::from(c == 3)]);
            let mask = shl32(1, nbits).wrapping_sub(1);

            log_blk.m_endpoints[si][0][c] =
                ((u32::from(temp_residuals[c * 2]) + u32::from(packed_endpoints[0][c])) & mask) as u8;
            log_blk.m_endpoints[si][1][c] =
                ((u32::from(temp_residuals[c * 2 + 1]) + u32::from(packed_endpoints[1][c])) & mask) as u8;
        }

        for p in 0..npb {
            log_blk.m_pbits[si * npb + p] = bits[p].wrapping_add(packed_pbits[p]) & 1;
        }
    } else {
        // Compute deltas
        for c in 0..num_comps {
            residuals[c * 2] = log_blk.m_endpoints[si][0][c].wrapping_sub(packed_endpoints[0][c]);
            residuals[c * 2 + 1] = log_blk.m_endpoints[si][1][c].wrapping_sub(packed_endpoints[1][c]);
        }

        for c in 0..num_comps {
            if c == g_channel || c == a_channel {
                continue;
            }
            residuals[c * 2] = residuals[c * 2].wrapping_sub(residuals[g_channel * 2]);
            residuals[c * 2 + 1] = residuals[c * 2 + 1].wrapping_sub(residuals[g_channel * 2 + 1]);
        }

        // Compute delta pbits (index <= 5: si < 3, npb <= 2)
        for p in 0..npb {
            bits[p] = log_blk.m_pbits[si * npb + p].wrapping_sub(packed_pbits[p]) & 1;
        }
    }
}

/// C++ `bc7u::init_log_blk` (`basisu_transcoder.cpp`): clears `log_blk` and sets mode `mode`'s configuration (endpoints, p-bits and
/// weights all 0).
///
/// PORTING NOTE: `mode >= 8` (C++ UB) leaves the block cleared with `m_mode = -1` (asserted).
pub fn init_log_blk(log_blk: &mut LogBc7Block, mode: u32) {
    log_blk.clear();

    let Some(fmt) = G_ENDPOINT_FORMATS.get(mode as usize) else {
        debug_assert!(false, "init_log_blk: bad mode {mode}");
        log_blk.m_mode = -1;
        return;
    };
    let m = mode as usize;

    log_blk.m_mode = mode as i8;

    log_blk.m_num_partitions = G_BC7_NUM_SUBSETS[m];
    log_blk.m_num_planes = if mode == 4 || mode == 5 { 2 } else { 1 };
    log_blk.m_num_pbits = log_blk.m_num_partitions * fmt.m_num_pbits;
    log_blk.m_pattern_bits = G_BC7_PARTITION_BITS[m];
    log_blk.m_endpoint_bits[0] = fmt.m_num_rgb_bits;
    log_blk.m_endpoint_bits[1] = fmt.m_num_a_bits;
    log_blk.m_weight_bits[0] = G_BC7_COLOR_INDEX_BITCOUNT[m];
    log_blk.m_weight_bits[1] = if log_blk.m_num_planes == 2 { G_BC7_ALPHA_INDEX_BITCOUNT[m] } else { 0 };
    log_blk.m_shared_pbits = fmt.m_num_pbits == 1;
}

/// C++ `bc7u::create_solid_blk` (`basisu_transcoder.cpp`): a mode 5 block decoding to the solid color `c`.
pub fn create_solid_blk(log_blk: &mut LogBc7Block, c: &ColorRgba) {
    init_log_blk(log_blk, 5);

    let t = &optimal_endpoints().mode5;
    for ch in 0..3 {
        let e = t[c[ch] as usize];
        log_blk.m_endpoints[0][0][ch] = e.m_lo;
        log_blk.m_endpoints[0][1][ch] = e.m_hi;
    }

    log_blk.m_endpoints[0][0][3] = c[3];
    log_blk.m_endpoints[0][1][3] = c[3];

    log_blk.m_weights[0] = [1; 16];
}

/// C++ `bc7u::is_solid_blk` (`basisu_transcoder.cpp`): true if single subset and every plane's weights are all equal.
///
/// PORTING NOTE: `m_num_planes > 2` (C++ UB) is clamped to 2.
#[must_use]
pub fn is_solid_blk(log_blk: &LogBc7Block) -> bool {
    debug_assert!(log_blk.is_valid());

    // we could check to see if each subset's endpoints are all equal too
    if log_blk.m_num_partitions > 1 {
        return false;
    }

    for p in 0..usize::from(log_blk.m_num_planes).min(2) {
        for w in 1..16 {
            if log_blk.m_weights[p][0] != log_blk.m_weights[p][w] {
                return false;
            }
        }
    }

    true
}

/// C++ `bc7u::validate_log_blk` (`basisu_transcoder.cpp`): true if the block's configuration matches its mode exactly and every
/// pattern index, rotation, endpoint and weight is in range.
#[must_use]
pub fn validate_log_blk(log_blk: &LogBc7Block) -> bool {
    let mode = i32::from(log_blk.m_mode);
    if !(0..=7).contains(&mode) {
        return false;
    }

    let mut temp = LogBc7Block::default();
    init_log_blk(&mut temp, mode as u32);

    if log_blk.m_num_partitions != temp.m_num_partitions
        || log_blk.m_num_planes != temp.m_num_planes
        || log_blk.m_num_pbits != temp.m_num_pbits
        || log_blk.m_pattern_bits != temp.m_pattern_bits
        || log_blk.m_endpoint_bits[0] != temp.m_endpoint_bits[0]
        || log_blk.m_endpoint_bits[1] != temp.m_endpoint_bits[1]
        || log_blk.m_weight_bits[0] != temp.m_weight_bits[0]
        || log_blk.m_weight_bits[1] != temp.m_weight_bits[1]
        || log_blk.m_shared_pbits != temp.m_shared_pbits
    {
        return false;
    }

    if u32::from(log_blk.m_pattern_index) >= (1u32 << log_blk.m_pattern_bits) {
        return false;
    }

    if log_blk.m_num_planes == 2 {
        if log_blk.m_dp_rotation_index >= 4 {
            return false;
        }
    } else if log_blk.m_dp_rotation_index > 0 {
        return false;
    }

    // PORTING NOTE (C++ quirk, ported as is): m_mode4_index_selector and m_pbits[] are not range checked.

    for s in 0..log_blk.m_num_partitions as usize {
        for e in 0..2 {
            for c in 0..4 {
                if u32::from(log_blk.m_endpoints[s][e][c]) >= (1u32 << log_blk.m_endpoint_bits[usize::from(c == 3)]) {
                    return false;
                }
            }
        }
    }

    for p in 0..log_blk.m_num_planes as usize {
        let total_weights = 1u32 << log_blk.m_weight_bits[p];
        for w in 0..16 {
            if u32::from(log_blk.m_weights[p][w]) >= total_weights {
                return false;
            }
        }
    }

    true
}

/// C++ `bc7u::set_endpoints` (`basisu_transcoder.cpp`): stores subset `subset`'s packed endpoints (components without endpoint
/// bits are stored as 0) and its p-bits.
///
/// PORTING NOTE: `subset >= 3` (asserted; C++ UB) does nothing.
pub fn set_endpoints(log_blk: &mut LogBc7Block, subset: u32, endpoints: &[ColorRgba; 2], pbits: &[u8; 2]) {
    debug_assert!(subset < u32::from(log_blk.m_num_partitions));
    if subset >= 3 {
        debug_assert!(false, "set_endpoints: subset {subset} >= 3");
        return;
    }
    let s = subset as usize;

    for e in 0..2 {
        for c in 0..4 {
            let num_endpoint_bits = u32::from(log_blk.m_endpoint_bits[usize::from(c == 3)]);
            if num_endpoint_bits == 0 {
                log_blk.m_endpoints[s][e][c] = 0;
            } else {
                debug_assert!(u32::from(endpoints[e][c]) < shl32(1, num_endpoint_bits));
                log_blk.m_endpoints[s][e][c] = endpoints[e][c];
            }
        }
    }

    if log_blk.m_num_pbits != 0 {
        let num_pbits_per_subset = log_blk.get_num_pbits_per_subset() as usize;
        for p in 0..num_pbits_per_subset {
            debug_assert!(pbits[p] <= 1);
            log_blk.m_pbits[s * num_pbits_per_subset + p] = pbits[p]; // <= 5
        }
    }
}

/// The subset of texel `i` (C++ inline in `unpack_bc7` / `unpack_bc7_texel` / `get_texel_subset`).
///
/// PORTING NOTE: a pattern index >= 64 (C++ UB, an out-of-bounds table read) gives subset 0 (asserted).
#[inline]
fn texel_subset(log_blk: &LogBc7Block, i: usize) -> u32 {
    let idx = usize::from(log_blk.m_pattern_index) * 16 + i;
    let tab: &[u8] = match log_blk.m_num_partitions {
        2 => &G_BC7_PARTITION2,
        3 => &G_BC7_PARTITION3,
        _ => return 0,
    };
    debug_assert!(idx < tab.len());
    tab.get(idx).map_or(0, |&s| u32::from(s))
}

/// The fields the C++ texel decoders use as array indices without checks: the mode 4 index selector (0-1, indexes
/// `m_weights[]` / `m_weight_bits[]` as `sel` and `1 - sel`) and the rotation (0-4, indexes `m_comps[rot - 1]`).
#[inline]
fn texel_decode_indices_ok(log_blk: &LogBc7Block) -> bool {
    log_blk.m_mode4_index_selector <= 1 && log_blk.m_dp_rotation_index <= 4
}

/// Decodes texel `i` given its subset's dequantized endpoints (the shared body of the two C++ texel decoders).
#[inline]
fn decode_texel(log_blk: &LogBc7Block, endpoints: [ColorRgba; 2], i: usize, num_comps: u32) -> ColorRgba {
    let sel = usize::from(log_blk.m_mode4_index_selector); // 0-1 (checked by the callers)
    let mut res: ColorRgba = [0; 4];

    for c in 0..3 {
        res[c] = bc7_interp(
            u32::from(endpoints[0][c]),
            u32::from(endpoints[1][c]),
            u32::from(log_blk.m_weights[sel][i]),
            u32::from(log_blk.m_weight_bits[sel]),
        ) as u8;
    }

    res[3] = 255;

    if num_comps == 4 {
        let plane = if log_blk.m_num_planes == 2 { 1 - sel } else { 0 };
        res[3] = bc7_interp(
            u32::from(endpoints[0][3]),
            u32::from(endpoints[1][3]),
            u32::from(log_blk.m_weights[plane][i]),
            u32::from(log_blk.m_weight_bits[plane]),
        ) as u8;
    }

    if log_blk.m_dp_rotation_index != 0 {
        res.swap(3, usize::from(log_blk.m_dp_rotation_index) - 1); // rotation 1-4 (checked by the callers)
    }

    res
}

/// C++ `bc7u::unpack_bc7(const log_bc7_block& log_blk, color_rgba* pPixels)` (`basisu_transcoder.cpp`): logical -> 4x4 RGBA8 pixels.
/// Returns false with all-zero pixels for an invalid block (`m_mode < 0`, asserted like the C++).
///
/// PORTING NOTE: a block whose fields would make the C++ index out of bounds (`m_num_partitions` outside 1-3, where
/// 0 also reads uninitialised endpoints; `m_mode4_index_selector > 1`; `m_dp_rotation_index > 4`) also returns false
/// with zero pixels (asserted). All other fields decode exactly like the C++, valid or not.
///
/// The C++ `endpoints[3][2]` is only filled for `subset < m_num_partitions`; every texel's subset comes from the
/// 2-subset table (values 0-1) or the 3-subset table (0-2) or is 0, so no unfilled entry is read.
pub fn unpack_bc7_log_to_pixels(log_blk: &LogBc7Block, pixels: &mut [ColorRgba; 16]) -> bool {
    if log_blk.m_mode < 0 {
        debug_assert!(false, "unpack_bc7_log_to_pixels: invalid block");
        *pixels = [[0; 4]; 16];
        return false;
    }

    if !(1..=3).contains(&log_blk.m_num_partitions) || !texel_decode_indices_ok(log_blk) {
        debug_assert!(false, "unpack_bc7_log_to_pixels: out of range block fields");
        *pixels = [[0; 4]; 16];
        return false;
    }

    let num_comps = log_blk.get_num_comps();

    let mut endpoints: [[ColorRgba; 2]; 3] = [[[0; 4]; 2]; 3]; // [subset][color_index]
    for subset in 0..u32::from(log_blk.m_num_partitions) {
        unpack_endpoints(log_blk, &mut endpoints[subset as usize], subset);
    }

    for i in 0..16 {
        let subset = texel_subset(log_blk, i) as usize; // 0-2
        pixels[i] = decode_texel(log_blk, endpoints[subset], i, num_comps);
    }

    true
}

/// C++ `bc7u::unpack_bc7_texel` (`basisu_transcoder.cpp`): decodes the single texel (x, y). Returns false with a zero pixel for an
/// invalid block (`m_mode < 0`, asserted like the C++).
///
/// PORTING NOTE: `x + 4 * y >= 16`, `m_mode4_index_selector > 1` or `m_dp_rotation_index > 4` (C++ UB) also
/// return false with a zero pixel (asserted).
pub fn unpack_bc7_texel(log_blk: &LogBc7Block, pixel: &mut ColorRgba, x: u32, y: u32) -> bool {
    if log_blk.m_mode < 0 {
        debug_assert!(false, "unpack_bc7_texel: invalid block");
        *pixel = [0; 4];
        return false;
    }

    let i = x.wrapping_add(y.wrapping_mul(4));
    if i >= 16 || !texel_decode_indices_ok(log_blk) {
        debug_assert!(false, "unpack_bc7_texel: out of range texel or block fields");
        *pixel = [0; 4];
        return false;
    }
    let i = i as usize;

    let num_comps = log_blk.get_num_comps();

    let subset = texel_subset(log_blk, i);

    let mut endpoints: [ColorRgba; 2] = [[0; 4]; 2];
    unpack_endpoints(log_blk, &mut endpoints, subset);

    *pixel = decode_texel(log_blk, endpoints, i, num_comps);

    true
}

/// C++ `bc7u::get_texel_subset` (`basisu_transcoder.cpp`): the subset of texel (x, y).
///
/// PORTING NOTE: the C++ takes a non-const reference but doesn't modify the block. `x + 4 * y >= 16` (asserted; C++
/// UB) gives 0.
#[must_use]
pub fn get_texel_subset(log_blk: &LogBc7Block, x: u32, y: u32) -> u32 {
    let i = x.wrapping_add(y.wrapping_mul(4));
    if i >= 16 {
        debug_assert!(false, "get_texel_subset: bad texel ({x}, {y})");
        return 0;
    }
    texel_subset(log_blk, i as usize)
}

/// C++ `bc7u::canonicalize_endpoints` (`basisu_transcoder.cpp`): swaps endpoints and inverts weights as needed so that endpoint 0's
/// component sum is <= endpoint 1's, per subset (single plane) or per plane (dual plane). Lossless in pixel space;
/// [`pack_bc7`] does the inverse as needed.
///
/// PORTING NOTE: `m_num_planes > 2` / `m_num_partitions > 3` (C++ UB) are clamped to 2 / 3.
pub fn canonicalize_endpoints(log_blk: &mut LogBc7Block) {
    debug_assert!(log_blk.is_valid());

    if log_blk.m_num_planes > 1 {
        debug_assert_eq!(log_blk.m_num_partitions, 1);
        debug_assert_eq!(log_blk.m_num_pbits, 0);

        let mut e: [ColorRgba; 2] = [[0; 4]; 2];
        unpack_endpoints(log_blk, &mut e, 0);

        for p in 0..u32::from(log_blk.m_num_planes).min(2) {
            let mut l0 = 0u32;
            let mut l1 = 0u32;

            for c in 0..4u32 {
                if log_blk.get_endpoint_channel_weight_plane(c) == p {
                    l0 += u32::from(e[0][c as usize]);
                    l1 += u32::from(e[1][c as usize]);
                }
            }

            if l0 <= l1 {
                continue;
            }

            for c in 0..4u32 {
                if log_blk.get_endpoint_channel_weight_plane(c) == p {
                    let ep = &mut log_blk.m_endpoints[0];
                    let t = ep[0][c as usize];
                    ep[0][c as usize] = ep[1][c as usize];
                    ep[1][c as usize] = t;
                }
            }

            let max_weight_val = log_blk.get_num_weight_vals(p).wrapping_sub(1);
            for w in 0..16 {
                let wv = &mut log_blk.m_weights[p as usize][w];
                *wv = max_weight_val.wrapping_sub(u32::from(*wv)) as u8;
            }
        }
    } else {
        let num_comps = log_blk.get_num_comps() as usize;

        for s in 0..usize::from(log_blk.m_num_partitions).min(3) {
            let mut e: [ColorRgba; 2] = [[0; 4]; 2];
            unpack_endpoints(log_blk, &mut e, s as u32);

            let mut l0 = 0u32;
            let mut l1 = 0u32;
            for c in 0..num_comps {
                l0 += u32::from(e[0][c]);
                l1 += u32::from(e[1][c]);
            }

            if l0 <= l1 {
                continue;
            }

            for c in 0..num_comps {
                let ep = &mut log_blk.m_endpoints[s];
                let t = ep[0][c];
                ep[0][c] = ep[1][c];
                ep[1][c] = t;
            }

            if log_blk.get_num_pbits_per_subset() == 2 {
                log_blk.m_pbits.swap(s * 2, s * 2 + 1);
            }

            let max_weight_val = log_blk.get_num_weight_vals(0).wrapping_sub(1);

            if log_blk.m_num_partitions == 1 {
                for w in 0..16 {
                    let wv = &mut log_blk.m_weights[0][w];
                    *wv = max_weight_val.wrapping_sub(u32::from(*wv)) as u8;
                }
            } else {
                for w in 0..16u32 {
                    let texel_s = get_texel_subset(log_blk, w & 3, w >> 2);
                    if texel_s as usize == s {
                        let wv = &mut log_blk.m_weights[0][w as usize];
                        *wv = max_weight_val.wrapping_sub(u32::from(*wv)) as u8;
                    }
                }
            }
        }
    }
}

/// C++ `bc7u::pack_bc7(const log_bc7_block& log_blk, void* pPhys_block)` (`basisu_transcoder.cpp`): logical -> physical. The
/// packers invert endpoints / weights of a subset whose anchor weight has its MSB set (lossless in pixel space, not
/// in the logical block). Returns false with a zeroed block for an invalid mode (`m_mode < 0` or `m_mode > 7`,
/// asserted like the C++).
///
/// PORTING NOTE: `m_mode4_index_selector > 1` in mode 4 (C++ UB: indexes `m_weights[sel]` / `m_weights[1 - sel]`)
/// also returns false with a zeroed block (asserted). A pattern index >= 64 is masked for the table lookups inside the
/// packers (see [`crate::bc7f::pack`]).
pub fn pack_bc7(log_blk: &LogBc7Block, phys: &mut Bc7Block) -> bool {
    let mode = log_blk.m_mode;

    if mode < 0 {
        debug_assert!(false, "pack_bc7: invalid block");
        *phys = [0; 16];
        return false;
    }

    let ep = &log_blk.m_endpoints;
    let part_id = u32::from(log_blk.m_pattern_index);

    // [component][subset] for the endpoint arrays of the multi-subset packers: (lo, hi)
    let lo = |c: usize, s: usize| u32::from(ep[s][0][c]);
    let hi = |c: usize, s: usize| u32::from(ep[s][1][c]);

    match mode {
        0 | 2 => {
            let mut lr = [lo(0, 0), lo(0, 1), lo(0, 2)];
            let mut lg = [lo(1, 0), lo(1, 1), lo(1, 2)];
            let mut lb = [lo(2, 0), lo(2, 1), lo(2, 2)];
            let mut hr = [hi(0, 0), hi(0, 1), hi(0, 2)];
            let mut hg = [hi(1, 0), hi(1, 1), hi(1, 2)];
            let mut hb = [hi(2, 0), hi(2, 1), hi(2, 2)];

            if mode == 0 {
                let mut pbits = log_blk.m_pbits.map(u32::from);
                encode_mode0_rgb_block(
                    phys,
                    part_id,
                    &mut lr,
                    &mut lg,
                    &mut lb,
                    &mut hr,
                    &mut hg,
                    &mut hb,
                    &mut pbits,
                    &log_blk.m_weights[0],
                );
            } else {
                encode_mode2_rgb_block(
                    phys,
                    part_id,
                    &mut lr,
                    &mut lg,
                    &mut lb,
                    &mut hr,
                    &mut hg,
                    &mut hb,
                    &log_blk.m_weights[0],
                );
            }
        }
        1 | 3 => {
            let mut lr = [lo(0, 0), lo(0, 1)];
            let mut lg = [lo(1, 0), lo(1, 1)];
            let mut lb = [lo(2, 0), lo(2, 1)];
            let mut hr = [hi(0, 0), hi(0, 1)];
            let mut hg = [hi(1, 0), hi(1, 1)];
            let mut hb = [hi(2, 0), hi(2, 1)];

            if mode == 1 {
                encode_mode1_rgb_block(
                    phys,
                    part_id,
                    &mut lr,
                    &mut lg,
                    &mut lb,
                    &mut hr,
                    &mut hg,
                    &mut hb,
                    u32::from(log_blk.m_pbits[0]),
                    u32::from(log_blk.m_pbits[1]),
                    &log_blk.m_weights[0],
                );
            } else {
                let mut pbits = [
                    u32::from(log_blk.m_pbits[0]),
                    u32::from(log_blk.m_pbits[1]),
                    u32::from(log_blk.m_pbits[2]),
                    u32::from(log_blk.m_pbits[3]),
                ];
                encode_mode3_rgb_block(
                    phys,
                    part_id,
                    &mut lr,
                    &mut lg,
                    &mut lb,
                    &mut hr,
                    &mut hg,
                    &mut hb,
                    &mut pbits,
                    &log_blk.m_weights[0],
                );
            }
        }
        4 => {
            let sel = usize::from(log_blk.m_mode4_index_selector);
            if sel > 1 {
                debug_assert!(false, "pack_bc7: mode 4 index selector {sel} > 1");
                *phys = [0; 16];
                return false;
            }
            // it always wants the RGB weights first, then A
            encode_mode4_rgba_block(
                phys,
                lo(0, 0),
                lo(1, 0),
                lo(2, 0),
                lo(3, 0),
                hi(0, 0),
                hi(1, 0),
                hi(2, 0),
                hi(3, 0),
                &log_blk.m_weights[sel],
                &log_blk.m_weights[1 - sel],
                u32::from(log_blk.m_dp_rotation_index),
                u32::from(log_blk.m_mode4_index_selector),
            );
        }
        5 => {
            encode_mode5_rgba_block(
                phys,
                lo(0, 0),
                lo(1, 0),
                lo(2, 0),
                lo(3, 0),
                hi(0, 0),
                hi(1, 0),
                hi(2, 0),
                hi(3, 0),
                &log_blk.m_weights[0],
                &log_blk.m_weights[1],
                u32::from(log_blk.m_dp_rotation_index),
            );
        }
        6 => {
            encode_mode6_rgba_block(
                phys,
                lo(0, 0),
                lo(1, 0),
                lo(2, 0),
                lo(3, 0),
                u32::from(log_blk.m_pbits[0]),
                hi(0, 0),
                hi(1, 0),
                hi(2, 0),
                hi(3, 0),
                u32::from(log_blk.m_pbits[1]),
                &log_blk.m_weights[0],
            );
        }
        7 => {
            let mut lr = [lo(0, 0), lo(0, 1)];
            let mut lg = [lo(1, 0), lo(1, 1)];
            let mut lb = [lo(2, 0), lo(2, 1)];
            let mut la = [lo(3, 0), lo(3, 1)];
            let mut hr = [hi(0, 0), hi(0, 1)];
            let mut hg = [hi(1, 0), hi(1, 1)];
            let mut hb = [hi(2, 0), hi(2, 1)];
            let mut ha = [hi(3, 0), hi(3, 1)];
            let mut pbits = [
                u32::from(log_blk.m_pbits[0]),
                u32::from(log_blk.m_pbits[1]),
                u32::from(log_blk.m_pbits[2]),
                u32::from(log_blk.m_pbits[3]),
            ];
            encode_mode7_rgba_block(
                phys,
                part_id,
                &mut lr,
                &mut lg,
                &mut lb,
                &mut la,
                &mut hr,
                &mut hg,
                &mut hb,
                &mut ha,
                &mut pbits,
                &log_blk.m_weights[0],
            );
        }
        _ => {
            debug_assert!(false, "pack_bc7: bad mode {mode}");
            *phys = [0; 16];
            return false;
        }
    }

    true
}

/// C++ `bc7u::compare_block_configs` (`basisu_transcoder.cpp`): true if `a`'s mode / configuration matches `b`'s (everything except
/// the endpoints, p-bits and weights); the pattern index only if `compare_partition_index` (C++ default: true).
/// False if either block is invalid (asserted like the C++).
#[must_use]
pub fn compare_block_configs(a: &LogBc7Block, b: &LogBc7Block, compare_partition_index: bool) -> bool {
    debug_assert!(a.is_valid() && b.is_valid());

    if !a.is_valid() || !b.is_valid() {
        return false;
    }

    if a.m_mode != b.m_mode {
        return false;
    }

    // The logical blocks may not necessarily be BC7 compliant, so validate the rest of the config.
    if a.m_num_partitions != b.m_num_partitions || a.m_pattern_bits != b.m_pattern_bits {
        return false;
    }

    if compare_partition_index && a.m_pattern_index != b.m_pattern_index {
        return false;
    }

    a.m_num_planes == b.m_num_planes
        && a.m_dp_rotation_index == b.m_dp_rotation_index
        && a.m_mode4_index_selector == b.m_mode4_index_selector
        && a.m_endpoint_bits == b.m_endpoint_bits
        && a.m_weight_bits == b.m_weight_bits
        && a.m_num_pbits == b.m_num_pbits
        && a.m_shared_pbits == b.m_shared_pbits
}

/// C++ `bc7u::compare_block_endpoints` (`basisu_transcoder.cpp`): all 4 components of each subset's endpoints.
///
/// PORTING NOTE: `m_num_partitions > 3` (C++ UB) is clamped to 3.
#[must_use]
pub fn compare_block_endpoints(a: &LogBc7Block, b: &LogBc7Block) -> bool {
    if a.m_num_partitions != b.m_num_partitions || a.m_endpoint_bits != b.m_endpoint_bits {
        return false;
    }

    let n = usize::from(a.m_num_partitions).min(3);
    a.m_endpoints[..n] == b.m_endpoints[..n]
}

/// C++ `bc7u::compare_block_pbits` (`basisu_transcoder.cpp`).
///
/// PORTING NOTE: `m_num_pbits > 6` (C++ UB) is clamped to 6.
#[must_use]
pub fn compare_block_pbits(a: &LogBc7Block, b: &LogBc7Block) -> bool {
    if a.m_num_pbits != b.m_num_pbits || a.m_shared_pbits != b.m_shared_pbits {
        return false;
    }

    let n = usize::from(a.m_num_pbits).min(6);
    a.m_pbits[..n] == b.m_pbits[..n]
}

/// C++ `bc7u::compare_block_weights` (`basisu_transcoder.cpp`).
///
/// PORTING NOTE: `m_num_planes > 2` (C++ UB) is clamped to 2.
#[must_use]
pub fn compare_block_weights(a: &LogBc7Block, b: &LogBc7Block) -> bool {
    if a.m_num_planes != b.m_num_planes || a.m_weight_bits != b.m_weight_bits {
        return false;
    }

    let n = usize::from(a.m_num_planes).min(2);
    a.m_weights[..n] == b.m_weights[..n]
}

/// C++ `bc7u::compare_block_full` (`basisu_transcoder.cpp`): configuration (incl. the pattern index), endpoints, p-bits and weights.
#[must_use]
pub fn compare_block_full(a: &LogBc7Block, b: &LogBc7Block) -> bool {
    compare_block_configs(a, b, true)
        && compare_block_endpoints(a, b)
        && compare_block_pbits(a, b)
        && compare_block_weights(a, b)
}
