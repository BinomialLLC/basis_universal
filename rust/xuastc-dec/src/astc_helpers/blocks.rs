// blocks.rs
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

//! The block structs of `astc_helpers` (SPEC A.1.4-A.1.6, A.15.3): the physical block [`AstcBlock`], the logical block
//! [`LogAstcBlock`], the packer statistics [`PackStats`], the half-float typedef and the inline `set_ldr_solid_block`.

use super::{MAX_ENDPOINT_VALS, MAX_GRID_WEIGHTS, MAX_PARTITIONS};

/// An IEEE 754 binary16 value, as its raw bits.
///
/// C++: `astc_helpers::half_float` (`basisu_astc_helpers.h`)
pub type HalfFloat = u16;

/// A 16-byte physical ASTC block. Bit `k` is bit `k & 7` of byte `k >> 3` (the C++ `uint32_t m_vals[4]` on a
/// little-endian host: `[u8; 16]`).
///
/// C++: `astc_helpers::astc_block` (`basisu_astc_helpers.h`)
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Hash)]
pub struct AstcBlock {
    /// The 16 bytes. C++: `m_vals` (`basisu_astc_helpers.h`), as its little-endian byte image.
    pub vals: [u8; 16],
}

/// A logical (unpacked) ASTC block.
///
/// The C++ union of `m_weights` and `m_solid_color` (`basisu_astc_helpers.h`) is represented as two separate fields
/// here. Equality compares the active member only: `solid_color` when either solid flag is set, else `weights`; all
/// other fields always.
///
/// C++: `astc_helpers::log_astc_block` (`basisu_astc_helpers.h`)
#[derive(Debug, Clone, Copy)]
#[allow(clippy::struct_excessive_bools)] // the C++ fields
pub struct LogAstcBlock {
    /// C++: `m_error_flag` (`basisu_astc_helpers.h`).
    pub error_flag: bool,
    /// LDR void-extent block. C++: `m_solid_color_flag_ldr` (`basisu_astc_helpers.h`).
    pub solid_color_flag_ldr: bool,
    /// HDR void-extent block. C++: `m_solid_color_flag_hdr` (`basisu_astc_helpers.h`).
    pub solid_color_flag_hdr: bool,
    /// User-defined value, not used by this module. C++: `m_user_mode` (`basisu_astc_helpers.h`).
    pub user_mode: u8,
    /// Weight-grid width. C++: `m_grid_width` (`basisu_astc_helpers.h`).
    pub grid_width: u8,
    /// Weight-grid height. C++: `m_grid_height` (`basisu_astc_helpers.h`).
    pub grid_height: u8,
    /// Two weight planes. C++: `m_dual_plane` (`basisu_astc_helpers.h`).
    pub dual_plane: bool,
    /// Weight ISE range (0..=11). C++: `m_weight_ise_range` (`basisu_astc_helpers.h`).
    pub weight_ise_range: u8,
    /// Endpoint ISE range (4..=20). C++: `m_endpoint_ise_range` (`basisu_astc_helpers.h`).
    pub endpoint_ise_range: u8,
    /// Channel of weight plane 1 (dual plane only). C++: `m_color_component_selector` (`basisu_astc_helpers.h`).
    pub color_component_selector: u8,
    /// Partitions (subsets), 1..=4. C++: `m_num_partitions` (`basisu_astc_helpers.h`).
    pub num_partitions: u8,
    /// Multi-partition CEM encoding used although all CEMs are equal. C++: `m_uses_suboptimal_cem_encoding` (`basisu_astc_helpers.h`).
    pub uses_suboptimal_cem_encoding: bool,
    /// Partition seed (10 bits). C++: `m_partition_id` (`basisu_astc_helpers.h`).
    pub partition_id: u16,
    /// Each partition's CEM. C++: `m_color_endpoint_modes` (`basisu_astc_helpers.h`).
    pub color_endpoint_modes: [u8; MAX_PARTITIONS as usize],
    /// Weight-grid ISE symbols (dual plane: interleaved p0, p1). C++: union member `m_weights` (`basisu_astc_helpers.h`).
    pub weights: [u8; MAX_GRID_WEIGHTS as usize],
    /// Void-extent colour (UNORM16 for LDR, FP16 bits for HDR). C++: union member `m_solid_color` (`basisu_astc_helpers.h`).
    pub solid_color: [u16; 4],
    /// Endpoint ISE symbols, partition-major. C++: `m_endpoints` (`basisu_astc_helpers.h`).
    pub endpoints: [u8; MAX_ENDPOINT_VALS as usize],
}

impl Default for LogAstcBlock {
    /// All zero (C++ `clear()`, `memset` 0).
    fn default() -> Self {
        Self {
            error_flag: false,
            solid_color_flag_ldr: false,
            solid_color_flag_hdr: false,
            user_mode: 0,
            grid_width: 0,
            grid_height: 0,
            dual_plane: false,
            weight_ise_range: 0,
            endpoint_ise_range: 0,
            color_component_selector: 0,
            num_partitions: 0,
            uses_suboptimal_cem_encoding: false,
            partition_id: 0,
            color_endpoint_modes: [0; MAX_PARTITIONS as usize],
            weights: [0; MAX_GRID_WEIGHTS as usize],
            solid_color: [0; 4],
            endpoints: [0; MAX_ENDPOINT_VALS as usize],
        }
    }
}

impl LogAstcBlock {
    /// Resets every field to zero.
    ///
    /// C++: `astc_helpers::log_astc_block::clear` (`basisu_astc_helpers.h`)
    pub fn clear(&mut self) {
        *self = Self::default();
    }

    /// True if either solid flag is set, i.e. `solid_color` is the active union member.
    #[must_use]
    pub fn is_solid(&self) -> bool {
        self.solid_color_flag_ldr || self.solid_color_flag_hdr
    }
}

impl PartialEq for LogAstcBlock {
    /// Active-member equality (struct docs).
    fn eq(&self, o: &Self) -> bool {
        let active =
            if self.is_solid() || o.is_solid() { self.solid_color == o.solid_color } else { self.weights == o.weights };
        active
            && self.error_flag == o.error_flag
            && self.solid_color_flag_ldr == o.solid_color_flag_ldr
            && self.solid_color_flag_hdr == o.solid_color_flag_hdr
            && self.user_mode == o.user_mode
            && self.grid_width == o.grid_width
            && self.grid_height == o.grid_height
            && self.dual_plane == o.dual_plane
            && self.weight_ise_range == o.weight_ise_range
            && self.endpoint_ise_range == o.endpoint_ise_range
            && self.color_component_selector == o.color_component_selector
            && self.num_partitions == o.num_partitions
            && self.uses_suboptimal_cem_encoding == o.uses_suboptimal_cem_encoding
            && self.partition_id == o.partition_id
            && self.color_endpoint_modes == o.color_endpoint_modes
            && self.endpoints == o.endpoints
    }
}

impl Eq for LogAstcBlock {}

/// Bit counts accumulated by the packers.
///
/// C++: `astc_helpers::pack_stats` (`basisu_astc_helpers.h`)
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Hash)]
pub struct PackStats {
    /// C++: `m_header_bits` (`basisu_astc_helpers.h`).
    pub header_bits: u32,
    /// C++: `m_endpoint_bits` (`basisu_astc_helpers.h`).
    pub endpoint_bits: u32,
    /// C++: `m_weight_bits` (`basisu_astc_helpers.h`).
    pub weight_bits: u32,
}

impl PackStats {
    /// All zero.
    ///
    /// C++: `astc_helpers::pack_stats::pack_stats` (`basisu_astc_helpers.h`)
    #[must_use]
    pub fn new() -> Self {
        Self::default()
    }

    /// Resets all counts to zero.
    ///
    /// C++: `astc_helpers::pack_stats::clear` (`basisu_astc_helpers.h`)
    pub fn clear(&mut self) {
        *self = Self::default();
    }
}

/// Makes `blk` an LDR void-extent block of the 8-bit colour `(r, g, b, a)`: clears it, sets the LDR solid flag and
/// stores each component as `v | (v << 8)`. C++ Debug-asserts the components are <= 255; release truncates the result
/// to 16 bits, and so does Rust (never panics).
///
/// C++: `astc_helpers::set_ldr_solid_block` (`basisu_astc_helpers.h`)
#[allow(clippy::cast_possible_truncation)] // the C++ (uint16_t) casts
pub fn set_ldr_solid_block(blk: &mut LogAstcBlock, r: u32, g: u32, b: u32, a: u32) {
    blk.clear();
    blk.solid_color_flag_ldr = true;
    blk.solid_color = [r, g, b, a].map(|v| (v | v.wrapping_shl(8)) as u16);
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn active_member_equality_and_clear() {
        let mut a = LogAstcBlock::default();
        let mut b = a;
        a.weights[3] = 7;
        assert_ne!(a, b);
        a.solid_color_flag_ldr = true;
        b.solid_color_flag_ldr = true;
        assert_eq!(a, b, "weights are inactive in a solid block");
        a.solid_color[1] = 1;
        assert_ne!(a, b);
        a.clear();
        assert_eq!(a, LogAstcBlock::default());
        set_ldr_solid_block(&mut b, 0x12, 0xFF, 0, 0x1_0001);
        assert_eq!((b.solid_color, b.solid_color_flag_ldr), ([0x1212, 0xFFFF, 0, 0x0101], true));
        let mut s = PackStats::new();
        s.header_bits = 5;
        s.clear();
        assert_eq!(s, PackStats::default());
    }
}
