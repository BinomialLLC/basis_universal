// dfd.rs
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

//! The data format descriptor (DFD) of an XUASTC LDR file: a borrowed view with the essentials decoded
//! (Khronos Data Format 1.3, basic descriptor block).
//!
//! The decoder itself takes the sRGB/linear profile and has-alpha from the XUASTC stream header, not from the DFD
//! (`basisu_transcoder.cpp`); the DFD is exposed anyway as labels/hints, exactly as the C++ reads them.

use super::error::{DfdField, Warning};
use super::{ParseState, le_u32};

/// DFD size of a one-sample basic descriptor: 4 (dfdTotalSize) + 24 + 16.
/// C++: `KTX2_DFD_MINIMUM_SIZE` (`basisu_transcoder.cpp`).
pub const DFD_SIZE_ONE_SAMPLE: u32 = 44;
/// DFD size of a two-sample basic descriptor, accepted by the C++ for any model.
/// C++: `KTX2_DFD_MAXIMUM_SIZE` (`basisu_transcoder.cpp`).
pub const DFD_SIZE_TWO_SAMPLES: u32 = 60;

/// One sample of the basic descriptor block (16 bytes; DF section 5.6). No C++ equivalent: the C++ only extracts
/// sample 0's channel id (`m_dfd_chan0`, `basisu_transcoder.cpp`).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct DfdSample {
    /// bitOffset (bits 0-15 of the sample's word 0).
    pub bit_offset: u16,
    /// bitLength as stored (bits 16-23), i.e. the number of bits minus 1 (127 for XUASTC: 128 bits).
    pub bit_length_minus_1: u8,
    /// The whole channelType byte (bits 24-31): channel id in the low 4 bits, qualifiers in the high 4 bits.
    pub channel_type: u8,
    /// samplePosition0..3 (word 1).
    pub sample_positions: [u8; 4],
    /// sampleLower (word 2).
    pub sample_lower: u32,
    /// sampleUpper (word 3).
    pub sample_upper: u32,
}

impl DfdSample {
    /// The channel id (low 4 bits of channelType). C++: `(sample_word >> 24) & 15`, `m_dfd_chan0` (`basisu_transcoder.cpp`).
    #[must_use]
    pub fn channel_id(&self) -> u8 {
        self.channel_type & 0x0F
    }

    /// The qualifier bits (high 4 bits of channelType, as stored: 0x10 linear, 0x20 exponent, 0x40 signed, 0x80 float).
    #[must_use]
    pub fn qualifiers(&self) -> u8 {
        self.channel_type & 0xF0
    }

    /// Number of bits (bitLength + 1).
    #[must_use]
    pub fn bit_length(&self) -> u32 {
        u32::from(self.bit_length_minus_1) + 1
    }

    fn read(bytes: &[u8], word: usize) -> Option<Self> {
        let w0 = le_u32(bytes, word.checked_mul(4)?)?;
        let w1 = le_u32(bytes, word.checked_add(1)?.checked_mul(4)?)?;
        let lower = le_u32(bytes, word.checked_add(2)?.checked_mul(4)?)?;
        let upper = le_u32(bytes, word.checked_add(3)?.checked_mul(4)?)?;
        let [b0, b1, b2, b3] = w0.to_le_bytes();
        Some(Self {
            bit_offset: u16::from_le_bytes([b0, b1]),
            bit_length_minus_1: b2,
            channel_type: b3,
            sample_positions: w1.to_le_bytes(),
            sample_lower: lower,
            sample_upper: upper,
        })
    }
}

/// A borrowed view of the DFD bytes (`dfdByteLength` bytes at `dfdByteOffset`). [`Ktx2::parse`](super::Ktx2::parse)
/// guarantees 44 or 60 bytes, so every fixed field below is present.
///
/// C++: `ktx2_transcoder::get_dfd` (raw bytes, `basisu_transcoder.h`) plus the decoded `m_dfd_*` members.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Dfd<'a> {
    bytes: &'a [u8],
}

impl<'a> Dfd<'a> {
    pub(super) fn new(bytes: &'a [u8]) -> Self {
        debug_assert!(bytes.len() == 44 || bytes.len() == 60);
        Self { bytes }
    }

    fn word(&self, i: usize) -> u32 {
        // In range for a 44/60-byte DFD (i <= 10); 0 otherwise (never panics).
        i.checked_mul(4).and_then(|o| le_u32(self.bytes, o)).unwrap_or(0)
    }

    fn byte(&self, ofs: usize) -> u8 {
        self.bytes.get(ofs).copied().unwrap_or(0)
    }

    /// The raw DFD bytes (exact file bytes). C++: `get_dfd`.
    #[must_use]
    pub fn bytes(&self) -> &'a [u8] {
        self.bytes
    }

    /// Word 0: dfdTotalSize (== dfdByteLength, checked by the parser).
    #[must_use]
    pub fn total_size(&self) -> u32 {
        self.word(0)
    }

    /// vendorId (word 1 bits 0-16; 0 = Khronos).
    #[must_use]
    pub fn vendor_id(&self) -> u32 {
        self.word(1) & 0x1FFFF
    }

    /// descriptorType (word 1 bits 17-31; 0 = basic format).
    #[must_use]
    pub fn descriptor_type(&self) -> u32 {
        self.word(1) >> 17
    }

    /// versionNumber (word 2 bits 0-15; 2 = KDF 1.3).
    #[must_use]
    pub fn version_number(&self) -> u32 {
        self.word(2) & 0xFFFF
    }

    /// descriptorBlockSize (word 2 bits 16-31; 24 + 16 * samples).
    #[must_use]
    pub fn descriptor_block_size(&self) -> u32 {
        self.word(2) >> 16
    }

    /// colorModel (169 for XUASTC LDR). C++: `get_dfd_color_model`.
    #[must_use]
    pub fn color_model(&self) -> u8 {
        self.byte(12)
    }

    /// colorPrimaries, raw and unvalidated (1 = BT709/sRGB, 4 = BT2020, ...). C++: `get_dfd_color_primaries`.
    #[must_use]
    pub fn color_primaries(&self) -> u8 {
        self.byte(13)
    }

    /// transferFunction (1 = linear, 2 = sRGB; checked by the parser). C++: `get_dfd_transfer_func`.
    #[must_use]
    pub fn transfer_function(&self) -> u8 {
        self.byte(14)
    }

    /// flags (bit 0 = `KHR_DF_FLAG_ALPHA_PREMULTIPLIED`). C++: `get_dfd_flags`.
    #[must_use]
    pub fn flags(&self) -> u8 {
        self.byte(15)
    }

    /// texelBlockDimension0..3 as stored (minus 1).
    #[must_use]
    pub fn texel_block_dimensions_minus_1(&self) -> [u8; 4] {
        self.word(4).to_le_bytes()
    }

    /// texelBlockDimension0..3 + 1 (the block width, height, depth, 4th dimension).
    #[must_use]
    pub fn texel_block_dimensions(&self) -> [u32; 4] {
        self.texel_block_dimensions_minus_1().map(|d| u32::from(d) + 1)
    }

    /// bytesPlane0..7 (16, 0, ... for XUASTC; legacy v2.0 files have bytesPlane0 0).
    #[must_use]
    pub fn bytes_planes(&self) -> [u8; 8] {
        let mut planes = [0u8; 8];
        let (lo, hi) = planes.split_at_mut(4);
        lo.copy_from_slice(&self.word(5).to_le_bytes());
        hi.copy_from_slice(&self.word(6).to_le_bytes());
        planes
    }

    /// Number of samples the DFD bytes hold: 1 (44 bytes) or 2 (60 bytes). Derived from the length, not from
    /// descriptorBlockSize (a mismatch is a [`Warning::DfdUnusualValue`]). Compare
    /// [`Ktx2::dfd_total_samples`](super::Ktx2::dfd_total_samples), which follows the C++ (always 1 for XUASTC).
    #[must_use]
    pub fn sample_count(&self) -> usize {
        self.bytes.len().saturating_sub(28) / 16
    }

    /// Sample `i` (0-based), or `None` past [`sample_count`](Self::sample_count).
    #[must_use]
    pub fn sample(&self, i: usize) -> Option<DfdSample> {
        if i >= self.sample_count() {
            return None;
        }
        DfdSample::read(self.bytes, i.checked_mul(4)?.checked_add(7)?)
    }

    /// All samples, in order.
    pub fn samples(&self) -> impl Iterator<Item = DfdSample> + '_ {
        (0..self.sample_count()).filter_map(|i| self.sample(i))
    }

    /// Adds the "odd DFD value" warnings. The parser has already validated what the C++
    /// validates (length, total size, basic block header, transfer function, model, block size).
    pub(super) fn warn(&self, st: &mut ParseState, legacy_scheme: bool) {
        let mut unusual = |field: DfdField, value: u32| st.warn(Warning::DfdUnusualValue { field, value });
        if self.flags() & !1 != 0 {
            unusual(DfdField::Flags, u32::from(self.flags()));
        }
        if self.color_primaries() > 11 {
            unusual(DfdField::ColorPrimaries, u32::from(self.color_primaries()));
        }
        let [_, _, d2, d3] = self.texel_block_dimensions_minus_1();
        if d2 != 0 {
            unusual(DfdField::TexelBlockDimension2, u32::from(d2));
        }
        if d3 != 0 {
            unusual(DfdField::TexelBlockDimension3, u32::from(d3));
        }
        let planes = self.bytes_planes();
        if let Some((&p0, rest)) = planes.split_first() {
            if p0 != 16 && !(legacy_scheme && p0 == 0) {
                unusual(DfdField::BytesPlane0, u32::from(p0));
            }
            if let Some(&p) = rest.iter().find(|&&p| p != 0) {
                unusual(DfdField::BytesPlaneOther, u32::from(p));
            }
        }
        if let Some(s) = self.sample(0) {
            if s.bit_offset != 0 {
                unusual(DfdField::SampleBitOffset, u32::from(s.bit_offset));
            }
            if s.bit_length_minus_1 != 127 {
                unusual(DfdField::SampleBitLength, u32::from(s.bit_length_minus_1));
            }
            if s.channel_id() != 0 && s.channel_id() != 3 {
                unusual(DfdField::SampleChannelId, u32::from(s.channel_id()));
            }
            if s.qualifiers() != 0 {
                unusual(DfdField::SampleQualifiers, u32::from(s.qualifiers()));
            }
            if s.sample_positions != [0; 4] {
                unusual(DfdField::SamplePosition, u32::from_le_bytes(s.sample_positions));
            }
            if s.sample_lower != 0 {
                unusual(DfdField::SampleLower, s.sample_lower);
            }
            if s.sample_upper != 0xFFFF_FFFF {
                unusual(DfdField::SampleUpper, s.sample_upper);
            }
        }
        if self.sample_count() > 1 {
            st.warn(Warning::DfdTwoSamples);
        }
    }
}

/// The name of a UASTC/XUASTC DFD channel id, or `"?"`.
///
/// C++: `ktx2_get_uastc_df_channel_id_str` (`basisu_transcoder.h`).
#[must_use]
pub fn channel_id_name(id: u8) -> &'static str {
    match id {
        0 => "RGB",
        3 => "RGBA",
        4 => "RRR",
        5 => "RRRG",
        6 => "RG",
        _ => "?",
    }
}

/// The name of a DFD colorPrimaries value, or `"?"`.
///
/// C++: `ktx2_get_df_color_primaries_str` (`basisu_transcoder.h`).
#[must_use]
pub fn color_primaries_name(p: u8) -> &'static str {
    match p {
        0 => "UNSPECIFIED",
        1 => "BT709",
        2 => "EBU",
        3 => "SMPTE",
        4 => "BT2020",
        5 => "CIEXYZ",
        6 => "ACES",
        7 => "ACESCC",
        8 => "NTSC1953",
        9 => "PAL525",
        10 => "DISPLAYP3",
        11 => "ADOBERGB",
        _ => "?",
    }
}
