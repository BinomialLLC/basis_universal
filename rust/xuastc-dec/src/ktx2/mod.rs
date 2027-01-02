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

//! The KTX2 container layer for XUASTC LDR files: a borrowed, zero-copy, never-panicking parser
//! (Khronos KTX 2.0 specification, cited as "KTX section x").
//!
//! [`Ktx2::parse`] validates everything container-level up front, in the order of the C++
//! `basist::ktx2_transcoder::init()` + `start_transcoding()` + `read_slice_offset_len_global_data()` + the per-image
//! bounds check of `transcode_image_level()` (`transcoder/basisu_transcoder.cpp`, `transcoder/basisu_transcoder.h`).
//! After a successful parse every accessor is infallible except the image
//! lookups, which return [`Ktx2Error::IndexOutOfRange`] for a bad (level, layer, face).
//!
//! Accept/reject parity: the parser accepts exactly the XUASTC LDR files the C++
//! accepts, including per-level image bounds ([`Ktx2Error::ImageOutsideLevel`]) and
//! `levelCount` not exceeding the full mip chain ([`Ktx2Error::TooManyLevels`], KTX section 3.7).
//! The other Khronos rules the C++ does not check are [`Warning`]s ([`Ktx2::warnings`]); they never reject a file
//! (optional strict validation is planned via caller-side warning checks, see [`Warning`]). Legacy v1.6/v2.0 files
//! (scheme 1, 8-byte image table) are supported; schemes 4 and 6 with the XUASTC colour model are rejected
//! ([`Ktx2Error::SchemeModelMismatch`]), matching C++ `check_layout()`.
//!
//! **Provisional constants:** the DFD colour model 169 ([`DFD_MODEL_XUASTC_LDR`]) and the supercompression scheme 5
//! ([`SS_XUASTC_LDR`]) are Basis-private values, not registered with Khronos (`basisu_transcoder.h` "coordinate with
//! Khronos"); they may be renumbered.
//!
//! Not checked here (codec layer): the XUASTC stream header (block size / block counts vs. the container, the stream's
//! sRGB and has-alpha bits vs. the DFD).
//!
//! Every function works on `&[u8]` with checked reads: no `unsafe`, no indexing panics, u64 range arithmetic.

mod dfd;
mod error;
mod kvd;
#[cfg(test)]
mod tests;

pub use dfd::{DFD_SIZE_ONE_SAMPLE, DFD_SIZE_TWO_SAMPLES, Dfd, DfdSample, channel_id_name, color_primaries_name};
pub use error::{DfdField, Ktx2Error, Region, Warning};
pub use kvd::{ANIM_DATA_KEY, AnimData, DEBLOCK_FILTER_ID_KEY, KeyValue, deblock_filter_index_from_value};

/// The 12-byte KTX2 file identifier (KTX section 3.1). C++: `g_ktx2_file_identifier` (`basisu_transcoder.cpp`).
pub const KTX2_IDENTIFIER: [u8; 12] = [0xAB, 0x4B, 0x54, 0x58, 0x20, 0x32, 0x30, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A];
/// Size of the fixed header. C++: `sizeof(ktx2_header)` (`basisu_transcoder.h`).
pub const HEADER_SIZE: usize = 80;
/// Size of one level index entry. C++: `sizeof(ktx2_level_index)` (`basisu_transcoder.h`).
pub const LEVEL_INDEX_ENTRY_SIZE: usize = 24;
/// Largest supported width/height. C++: `BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION` (`basisu_transcoder.h`).
pub const MAX_SUPPORTED_TEXTURE_DIMENSION: u32 = 16384;
/// Largest supported levelCount. C++: `KTX2_MAX_SUPPORTED_LEVEL_COUNT` (`basisu_transcoder.h`).
pub const MAX_SUPPORTED_LEVEL_COUNT: u32 = 16;

/// The most mip levels a `width` x `height` x `depth` base level allows (KTX section 3.7:
/// `floor(log2(max(width, height, depth))) + 1`), in exact integer math: the bit length of the largest dimension
/// (`32 - leading_zeros`). A depth of 0 (a 2D texture) counts as 1, as do a height of 0 (1D) and the dimensions of
/// an array texture's layers; the parser rejects anything but 2D (width, height >= 1, depth 0) before using it.
/// Returns 0 only for an all-zero size.
#[must_use]
pub const fn max_level_count(width: u32, height: u32, depth: u32) -> u32 {
    let mut m = width;
    if height > m {
        m = height;
    }
    if depth > m {
        m = depth;
    }
    32 - m.leading_zeros()
}
/// Largest supported layerCount. C++: `KTX2_MAX_SUPPORTED_LAYER_COUNT` (`basisu_transcoder.h`).
pub const MAX_SUPPORTED_LAYER_COUNT: u32 = 65535;
/// Largest supported number of key/value entries. C++: `BASISU_MAX_KEY_VALUE_ENTRIES` (`basisu_transcoder.h`).
pub const MAX_KEY_VALUE_ENTRIES: u32 = 4096;
/// DFD colour model of XUASTC LDR. **Provisional** (Basis-private). C++: `KTX2_KDF_DF_MODEL_XUASTC_LDR_INTERMEDIATE`
/// (`basisu_transcoder.h`).
pub const DFD_MODEL_XUASTC_LDR: u8 = 169;
/// DFD transfer function: linear. C++: `KTX2_KHR_DF_TRANSFER_LINEAR`.
pub const TRANSFER_LINEAR: u8 = 1;
/// DFD transfer function: sRGB. C++: `KTX2_KHR_DF_TRANSFER_SRGB`.
pub const TRANSFER_SRGB: u8 = 2;
/// DFD channel id RGB (no alpha). C++: `KTX2_DF_CHANNEL_UASTC_RGB` (`basisu_transcoder.h`).
pub const CHANNEL_RGB: u8 = 0;
/// DFD channel id RGBA. C++: `KTX2_DF_CHANNEL_UASTC_RGBA`.
pub const CHANNEL_RGBA: u8 = 3;
/// DFD channel id RRRG. C++: `KTX2_DF_CHANNEL_UASTC_RRRG`.
pub const CHANNEL_RRRG: u8 = 5;
/// Supercompression scheme: none. C++: `KTX2_SS_NONE` (`basisu_transcoder.h`).
pub const SS_NONE: u32 = 0;
/// Supercompression scheme: `BasisLZ`; for XUASTC, the legacy v1.6/v2.0 files (8-byte image table). C++: `KTX2_SS_BASISLZ`.
pub const SS_BASISLZ: u32 = 1;
/// Supercompression scheme: Zstandard. C++: `KTX2_SS_ZSTANDARD`.
pub const SS_ZSTANDARD: u32 = 2;
/// Supercompression scheme: ZLIB (unsupported). C++: `KTX2_SS_DEFLATE`.
pub const SS_DEFLATE: u32 = 3;
/// Supercompression scheme: UASTC HDR 6x6i. C++: `KTX2_SS_UASTC_HDR_6x6I`.
pub const SS_UASTC_HDR_6X6I: u32 = 4;
/// Supercompression scheme: XUASTC LDR (the scheme our encoder writes). **Provisional** (Basis-private).
/// C++: `KTX2_SS_XUASTC_LDR` (`basisu_transcoder.h`).
pub const SS_XUASTC_LDR: u32 = 5;
/// Supercompression scheme: XUBC7. C++: `KTX2_SS_XUBC7`.
pub const SS_XUBC7: u32 = 6;

/// The 14 ASTC 2D block sizes XUASTC LDR supports (`basisu_transcoder.cpp`), width x height.
pub const XUASTC_BLOCK_SIZES: [(u8, u8); 14] = [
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

/// Reads a little-endian u32 at `ofs`, or `None` if it does not fit.
pub(crate) fn le_u32(d: &[u8], ofs: usize) -> Option<u32> {
    let b = d.get(ofs..ofs.checked_add(4)?)?;
    Some(u32::from_le_bytes(b.try_into().ok()?))
}

// PORTING NOTE: u64 offsets / lengths. JS: BigInt, or hi/lo u32 and reject hi >= 2^21 (fails the size checks).
/// Reads a little-endian u64 at `ofs`, or `None` if it does not fit.
pub(crate) fn le_u64(d: &[u8], ofs: usize) -> Option<u64> {
    let b = d.get(ofs..ofs.checked_add(8)?)?;
    Some(u64::from_le_bytes(b.try_into().ok()?))
}

/// Collects warnings during a parse.
pub(crate) struct ParseState {
    warnings: Vec<Warning>,
    /// A warning could not be stored (allocation failure): the parse returns [`Ktx2Error::OutOfMemory`] instead of
    /// accepting the file with an incomplete warning list.
    out_of_memory: bool,
}

impl ParseState {
    /// Records a warning. Fallible: a hostile key/value section can hold millions of entries with up to 2 warnings each,
    /// so a failed allocation is remembered (and turned into [`Ktx2Error::OutOfMemory`] at the end of the parse) instead
    /// of aborting the process.
    pub(crate) fn warn(&mut self, w: Warning) {
        if self.warnings.try_reserve(1).is_err() {
            self.out_of_memory = true;
            return;
        }
        self.warnings.push(w);
    }
}

/// The 80-byte KTX2 header, field for field (all little-endian). C++: `ktx2_header` (`basisu_transcoder.h`).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
pub struct Header {
    /// vkFormat (0 for XUASTC).
    pub vk_format: u32,
    /// typeSize (1).
    pub type_size: u32,
    /// pixelWidth.
    pub pixel_width: u32,
    /// pixelHeight.
    pub pixel_height: u32,
    /// pixelDepth (0).
    pub pixel_depth: u32,
    /// layerCount (0 = not an array).
    pub layer_count: u32,
    /// faceCount (1 or 6).
    pub face_count: u32,
    /// levelCount (1..=16).
    pub level_count: u32,
    /// supercompressionScheme.
    pub supercompression_scheme: u32,
    /// dfdByteOffset.
    pub dfd_byte_offset: u32,
    /// dfdByteLength.
    pub dfd_byte_length: u32,
    /// kvdByteOffset.
    pub kvd_byte_offset: u32,
    /// kvdByteLength.
    pub kvd_byte_length: u32,
    /// sgdByteOffset.
    pub sgd_byte_offset: u64,
    /// sgdByteLength.
    pub sgd_byte_length: u64,
}

impl Header {
    /// Reads the header fields (after the identifier); `None` if `d` is shorter than 80 bytes.
    fn read(d: &[u8]) -> Option<Self> {
        let u = |i: usize| le_u32(d, 12 + 4 * i);
        Some(Self {
            vk_format: u(0)?,
            type_size: u(1)?,
            pixel_width: u(2)?,
            pixel_height: u(3)?,
            pixel_depth: u(4)?,
            layer_count: u(5)?,
            face_count: u(6)?,
            level_count: u(7)?,
            supercompression_scheme: u(8)?,
            dfd_byte_offset: u(9)?,
            dfd_byte_length: u(10)?,
            kvd_byte_offset: u(11)?,
            kvd_byte_length: u(12)?,
            sgd_byte_offset: le_u64(d, 64)?,
            sgd_byte_length: le_u64(d, 72)?,
        })
    }
}

/// One level index entry. C++: `ktx2_level_index` (`basisu_transcoder.h`).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Default)]
// PORTING NOTE: u64 fields (see `le_u64`): JS Number is exact only below 2^53.
pub struct LevelIndex {
    /// Absolute file offset of the level's data.
    pub byte_offset: u64,
    /// The level's byte length (> 0).
    pub byte_length: u64,
    /// uncompressedByteLength (0 for XUASTC).
    pub uncompressed_byte_length: u64,
}

/// The image table layout (the supercompression global data).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum ImageTableKind {
    /// 12-byte `ktx2_slice_offset_len_desc_std` (`basisu_transcoder.h`): offset, length, profile. Scheme 5.
    Std,
    /// 8-byte `ktx2_slice_offset_len_desc_orig` (`basisu_transcoder.h`): offset, length. Legacy v1.6/v2.0 files, scheme 1.
    Legacy,
}

impl ImageTableKind {
    /// Bytes per descriptor (12 or 8).
    #[must_use]
    pub fn desc_size(self) -> usize {
        match self {
            Self::Std => 12,
            Self::Legacy => 8,
        }
    }
}

/// One image descriptor of the XUASTC image table.
///
/// C++: `ktx2_slice_offset_len_desc_std` / `_orig` (`basisu_transcoder.h`); the C++ keeps only offset and length
/// (`get_slice_offset_len_descs`, `basisu_transcoder.h`).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct ImageDesc {
    /// sliceByteOffset, relative to the level's byteOffset.
    pub slice_byte_offset: u32,
    /// sliceByteLength (> 0).
    pub slice_byte_length: u32,
    /// The profile field (12-byte descriptors only): `0x100 | syntax byte` as written by our encoder (`basisu_comp.cpp`).
    pub profile: Option<u32>,
}

/// Per-image level information. C++: `ktx2_image_level_info` (`basisu_transcoder.h`) from `get_image_level_info` (`basisu_transcoder.cpp`).
///
/// The C++ `m_iframe_flag` is omitted: it is always false for XUASTC (only ETC1S image descriptors set it).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct ImageLevelInfo {
    /// Level index.
    pub level_index: u32,
    /// Layer index.
    pub layer_index: u32,
    /// Face index.
    pub face_index: u32,
    /// `max(1, pixelWidth >> level)`.
    pub orig_width: u32,
    /// `max(1, pixelHeight >> level)`.
    pub orig_height: u32,
    /// `num_blocks_x * block_width` (padded to whole blocks).
    pub width: u32,
    /// `num_blocks_y * block_height`.
    pub height: u32,
    /// Block width.
    pub block_width: u32,
    /// Block height.
    pub block_height: u32,
    /// `ceil(orig_width / block_width)`.
    pub num_blocks_x: u32,
    /// `ceil(orig_height / block_height)`.
    pub num_blocks_y: u32,
    /// `num_blocks_x * num_blocks_y`.
    pub total_blocks: u32,
    /// The DFD alpha hint ([`Ktx2::has_alpha`]).
    pub alpha_flag: bool,
}

/// One image (level, layer, face): its XUASTC level stream, handed to the codec, and its dimensions.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Image<'a> {
    /// Image index in the table (level-major: `level * layers * faces + layer * faces + face`).
    pub index: u32,
    /// Level (0 = largest).
    pub level: u32,
    /// Layer (0 for a non-array texture).
    pub layer: u32,
    /// Face (0..6 for cubemaps: +X, -X, +Y, -Y, +Z, -Z).
    pub face: u32,
    /// `max(1, pixelWidth >> level)`.
    pub width: u32,
    /// `max(1, pixelHeight >> level)`.
    pub height: u32,
    /// `ceil(width / block_width)`.
    pub blocks_x: u32,
    /// `ceil(height / block_height)`.
    pub blocks_y: u32,
    /// Block width.
    pub block_width: u32,
    /// Block height.
    pub block_height: u32,
    /// Absolute file offset of the image data (`level byteOffset + sliceByteOffset`).
    pub file_offset: u64,
    /// The image data: one XUASTC level stream; its first byte is the syntax.
    pub data: &'a [u8],
    /// The descriptor's profile (`None` for the legacy 8-byte table).
    pub profile: Option<u32>,
}

/// A parsed, validated XUASTC LDR `.ktx2` file, borrowing the file bytes.
///
/// C++: `basist::ktx2_transcoder` after `init()` + `start_transcoding()` (`basisu_transcoder.h`). Accessor names follow the C++
/// ones without `get_`.
#[derive(Debug, Clone)]
pub struct Ktx2<'a> {
    data: &'a [u8],
    header: Header,
    levels: Vec<LevelIndex>,
    dfd: Dfd<'a>,
    key_values: Vec<KeyValue<'a>>,
    sgd: &'a [u8],
    table_kind: ImageTableKind,
    block_width: u32,
    block_height: u32,
    has_alpha: bool,
    is_video: bool,
    deblocking_filter_index: u32,
    warnings: Vec<Warning>,
}

/// `[ofs, ofs + len)` inside a file of `file_len` bytes (overflow-safe, the C++ "remaining bytes" pattern).
fn range_ok(ofs: u64, len: u64, file_len: u64) -> bool {
    ofs <= file_len && len <= file_len - ofs
}

impl<'a> Ktx2<'a> {
    /// Parses and validates `data` (C++ parity; Khronos rules the C++ does not check are collected as
    /// [`Ktx2::warnings`], they never reject the file).
    ///
    /// # Errors
    /// Any [`Ktx2Error`]: the file is not a valid XUASTC LDR KTX2 file by the C++ rules, or an image lies outside its
    /// level.
    pub fn parse(data: &'a [u8]) -> Result<Self, Ktx2Error> {
        let mut st = ParseState { warnings: Vec::new(), out_of_memory: false };
        Self::parse_inner(data, &mut st)
    }

    #[allow(clippy::too_many_lines)]
    fn parse_inner(data: &'a [u8], st: &mut ParseState) -> Result<Self, Ktx2Error> {
        // basisu_transcoder.cpp init(): `uint32_t data_size`, must be > 80.
        let len = data.len();
        if u32::try_from(len).is_err() {
            return Err(Ktx2Error::FileTooLarge { len });
        }
        let file_len = len as u64;
        if len <= HEADER_SIZE {
            return Err(Ktx2Error::FileTooSmall { len });
        }
        if data.get(..12) != Some(&KTX2_IDENTIFIER[..]) {
            return Err(Ktx2Error::BadIdentifier);
        }
        let h = Header::read(data).ok_or(Ktx2Error::FileTooSmall { len })?;

        // basisu_transcoder.cpp (and 23975 for model 169): vkFormat must be UNDEFINED.
        if h.vk_format != 0 {
            return Err(Ktx2Error::UnsupportedVkFormat { vk_format: h.vk_format });
        }
        if h.type_size != 1 {
            return Err(Ktx2Error::BadTypeSize { type_size: h.type_size });
        }
        if h.pixel_width < 1 || h.pixel_height < 1 || h.pixel_depth > 0 {
            return Err(Ktx2Error::Not2d { width: h.pixel_width, height: h.pixel_height, depth: h.pixel_depth });
        }
        if h.pixel_width > MAX_SUPPORTED_TEXTURE_DIMENSION || h.pixel_height > MAX_SUPPORTED_TEXTURE_DIMENSION {
            return Err(Ktx2Error::TextureTooLarge { width: h.pixel_width, height: h.pixel_height });
        }
        if h.face_count != 1 && h.face_count != 6 {
            return Err(Ktx2Error::BadFaceCount { face_count: h.face_count });
        }
        if h.face_count > 1 && h.pixel_width != h.pixel_height {
            return Err(Ktx2Error::CubemapNotSquare { width: h.pixel_width, height: h.pixel_height });
        }
        if h.level_count < 1 {
            return Err(Ktx2Error::LevelCountZero);
        }
        if h.level_count > MAX_SUPPORTED_LEVEL_COUNT {
            return Err(Ktx2Error::LevelCountTooHigh { level_count: h.level_count });
        }
        // S7 (KTX section 3.7): levelCount <= floor(log2(max(width, height, depth))) + 1. Matches C++ init().
        let max_levels = max_level_count(h.pixel_width, h.pixel_height, h.pixel_depth);
        if h.level_count > max_levels {
            return Err(Ktx2Error::TooManyLevels { level_count: h.level_count, max_levels });
        }
        if h.layer_count > MAX_SUPPORTED_LAYER_COUNT {
            return Err(Ktx2Error::TooManyLayers { layer_count: h.layer_count });
        }
        // basisu_transcoder.cpp: schemes 0-2 and 4-6 pass init().
        let scheme = h.supercompression_scheme;
        if scheme == SS_DEFLATE || scheme > SS_XUBC7 {
            return Err(Ktx2Error::UnsupportedScheme { scheme });
        }
        let has_sgd_scheme = matches!(scheme, SS_BASISLZ | SS_UASTC_HDR_6X6I | SS_XUASTC_LDR | SS_XUBC7);
        // KTX 2.0 section 3.9.5: sgdByteOffset must be 0 when sgdByteLength == 0 (basisu_transcoder.cpp).
        if h.sgd_byte_length == 0 && h.sgd_byte_offset != 0 {
            return Err(Ktx2Error::SgdOffsetWithoutLength { offset: h.sgd_byte_offset });
        }
        // basisu_transcoder.cpp: the SGD range, for the schemes that have one.
        if has_sgd_scheme {
            if h.sgd_byte_offset < HEADER_SIZE as u64 {
                return Err(Ktx2Error::RegionOffsetTooLow { region: Region::Sgd, offset: h.sgd_byte_offset });
            }
            if !range_ok(h.sgd_byte_offset, h.sgd_byte_length, file_len) {
                return Err(Ktx2Error::RegionOutOfBounds {
                    region: Region::Sgd,
                    offset: h.sgd_byte_offset,
                    length: h.sgd_byte_length,
                    file_len,
                });
            }
        }

        // basisu_transcoder.cpp: the level index must fit.
        let level_count = h.level_count as usize; // <= 16
        let level_index_end = HEADER_SIZE + LEVEL_INDEX_ENTRY_SIZE * level_count;
        if level_index_end > len {
            return Err(Ktx2Error::RegionOutOfBounds {
                region: Region::HeaderAndLevelIndex,
                offset: 0,
                length: level_index_end as u64,
                file_len,
            });
        }
        // basisu_transcoder.cpp: per level.
        let mut levels = Vec::with_capacity(level_count);
        for i in 0..h.level_count {
            let base = HEADER_SIZE + LEVEL_INDEX_ENTRY_SIZE * (i as usize);
            let rd = |o: usize| le_u64(data, base + o).ok_or(Ktx2Error::FileTooSmall { len });
            let lv = LevelIndex { byte_offset: rd(0)?, byte_length: rd(8)?, uncompressed_byte_length: rd(16)? };
            if lv.byte_offset < HEADER_SIZE as u64 {
                return Err(Ktx2Error::RegionOffsetTooLow { region: Region::Level(i), offset: lv.byte_offset });
            }
            if lv.byte_length == 0 {
                return Err(Ktx2Error::LevelZeroLength { level: i });
            }
            if !range_ok(lv.byte_offset, lv.byte_length, file_len) {
                return Err(Ktx2Error::RegionOutOfBounds {
                    region: Region::Level(i),
                    offset: lv.byte_offset,
                    length: lv.byte_length,
                    file_len,
                });
            }
            let u = lv.uncompressed_byte_length;
            // basisu_transcoder.cpp: byteLength >= 2 GiB; schemes 1/4/5/6 require uncompressed == 0; Zstd requires != 0.
            if u >= (2048u64 << 20) {
                return Err(Ktx2Error::UncompressedLengthTooLarge { level: i, value: u });
            }
            if has_sgd_scheme && u != 0 {
                return Err(Ktx2Error::UncompressedLengthNotZero { level: i, value: u });
            }
            if scheme == SS_ZSTANDARD && u == 0 {
                return Err(Ktx2Error::UncompressedLengthZero { level: i });
            }
            levels.push(lv);
        }

        // basisu_transcoder.cpp: DFD size, range, total size, DFD/KVD adjacency (KTX 2.0 section 3.10.4: dfdTotalSize == kvdByteOffset - dfdByteOffset).
        if h.dfd_byte_length != DFD_SIZE_ONE_SAMPLE && h.dfd_byte_length != DFD_SIZE_TWO_SAMPLES {
            return Err(Ktx2Error::BadDfdLength { length: h.dfd_byte_length });
        }
        let dfd_ofs = u64::from(h.dfd_byte_offset);
        let dfd_len = u64::from(h.dfd_byte_length);
        if dfd_ofs + dfd_len > file_len || (h.dfd_byte_offset as usize) < HEADER_SIZE {
            return Err(if (h.dfd_byte_offset as usize) < HEADER_SIZE {
                Ktx2Error::RegionOffsetTooLow { region: Region::Dfd, offset: dfd_ofs }
            } else {
                Ktx2Error::RegionOutOfBounds { region: Region::Dfd, offset: dfd_ofs, length: dfd_len, file_len }
            });
        }
        // KTX 2.0 section 2: the DFD directly follows the level index (`80 + 24 * max(1, levelCount)`). basisu_transcoder.cpp.
        let expected_dfd_ofs = u32::try_from(level_index_end).unwrap_or(u32::MAX);
        if h.dfd_byte_offset != expected_dfd_ofs {
            return Err(Ktx2Error::DfdOffsetMismatch { expected: expected_dfd_ofs, actual: h.dfd_byte_offset });
        }
        let dfd_bytes = data
            .get(h.dfd_byte_offset as usize..(h.dfd_byte_offset as usize) + h.dfd_byte_length as usize)
            .ok_or(Ktx2Error::RegionOutOfBounds { region: Region::Dfd, offset: dfd_ofs, length: dfd_len, file_len })?;
        let dfd = Dfd::new(dfd_bytes);
        if dfd.total_size() != h.dfd_byte_length {
            return Err(Ktx2Error::DfdTotalSizeMismatch {
                total_size: dfd.total_size(),
                dfd_byte_length: h.dfd_byte_length,
            });
        }
        if h.kvd_byte_length != 0 {
            // C++ subtracts two uint32 values (wrapping).
            let gap = h.kvd_byte_offset.wrapping_sub(h.dfd_byte_offset);
            if dfd.total_size() != gap {
                return Err(Ktx2Error::DfdKvdGap { total_size: dfd.total_size(), kvd_minus_dfd: gap });
            }
        }
        // KTX 2.0 section 3.10.5: DFD must be one Khronos basic descriptor block. basisu_transcoder.cpp.
        if dfd.vendor_id() != 0
            || dfd.descriptor_type() != 0
            || dfd.version_number() != 2
            || dfd.descriptor_block_size() != dfd.total_size() - 4
        {
            return Err(Ktx2Error::BadDfdHeader {
                vendor_id: dfd.vendor_id(),
                descriptor_type: dfd.descriptor_type(),
                version_number: dfd.version_number(),
                descriptor_block_size: dfd.descriptor_block_size(),
            });
        }
        // basisu_transcoder.cpp: transfer function.
        let transfer = dfd.transfer_function();
        if transfer != TRANSFER_LINEAR && transfer != TRANSFER_SRGB {
            return Err(Ktx2Error::BadTransferFunction { transfer });
        }
        // basisu_transcoder.cpp: XUASTC LDR model (vkFormat 0 was checked above) and one of the 14 block sizes.
        if dfd.color_model() != DFD_MODEL_XUASTC_LDR {
            return Err(Ktx2Error::NotXuastcLdr { color_model: dfd.color_model() });
        }
        let [bw, bh, _, _] = dfd.texel_block_dimensions();
        if !XUASTC_BLOCK_SIZES.iter().any(|&(w, h)| u32::from(w) == bw && u32::from(h) == bh) {
            return Err(Ktx2Error::BadBlockSize { block_width: bw, block_height: bh });
        }
        // basisu_transcoder.cpp: chan0 and the alpha hint (RGBA or RRRG).
        let chan0 = dfd.sample(0).map_or(0, |s| s.channel_id());
        let has_alpha = chan0 == CHANNEL_RGBA || chan0 == CHANNEL_RRRG;

        // basisu_transcoder.cpp: key/value data.
        let key_values = kvd::parse(data, h.kvd_byte_offset, h.kvd_byte_length, st)?;

        // check_layout() (basisu_transcoder.cpp): supercompression scheme must match XUASTC LDR (scheme 5, or legacy 1).
        let table_kind = match scheme {
            SS_BASISLZ => ImageTableKind::Legacy,
            SS_XUASTC_LDR => ImageTableKind::Std,
            SS_UASTC_HDR_6X6I | SS_XUBC7 => return Err(Ktx2Error::SchemeModelMismatch { scheme }),
            _ => return Err(Ktx2Error::NoImageTable { scheme }),
        };

        // check_layout() (basisu_transcoder.cpp): SGD starts at align_up(meta_end, 8) after 0-filled sgdPadding.
        let mut meta_end = dfd_ofs + dfd_len;
        if h.kvd_byte_length != 0 {
            meta_end = u64::from(h.kvd_byte_offset) + u64::from(h.kvd_byte_length);
        }
        if h.sgd_byte_length != 0 {
            let expected_sgd_ofs = (meta_end + 7) & !7;
            if h.sgd_byte_offset != expected_sgd_ofs {
                return Err(Ktx2Error::SgdOffsetMismatch { expected: expected_sgd_ofs, actual: h.sgd_byte_offset });
            }
            let pad_start = usize::try_from(meta_end).map_err(|_| Ktx2Error::FileTooLarge { len })?;
            let pad_end = usize::try_from(h.sgd_byte_offset).map_err(|_| Ktx2Error::FileTooLarge { len })?;
            let sgd_padding = data.get(pad_start..pad_end).unwrap_or(&[]);
            if let Some((i, &value)) = sgd_padding.iter().enumerate().find(|(_, b)| **b != 0) {
                return Err(Ktx2Error::SgdPaddingNotZero { padding_offset: meta_end + i as u64, value });
            }
            meta_end = h.sgd_byte_offset + h.sgd_byte_length;
        }

        // check_layout() (basisu_transcoder.cpp): levels stored smallest-first (level_count - 1 down to 0),
        // contiguous from sgd_byte_offset + sgd_byte_length (no mipPadding for supercompressed schemes).
        // Trailing bytes after level 0 remain accepted.
        let mut prev_end = meta_end;
        for p in (0..h.level_count).rev() {
            let lv = levels.get(p as usize).copied().unwrap_or_default();
            if lv.byte_offset != prev_end {
                return Err(Ktx2Error::LevelOffsetMismatch { level: p, expected: prev_end, actual: lv.byte_offset });
            }
            prev_end = lv.byte_offset + lv.byte_length;
        }

        // basisu_transcoder.cpp: is_video = any KTXanimData key.
        let anim = kvd::find(&key_values, ANIM_DATA_KEY.as_bytes());
        let is_video = anim.is_some();
        if let Some(a) = anim {
            if a.value.len() != 12 {
                st.warn(Warning::AnimDataLength { len: u32::try_from(a.value.len()).unwrap_or(u32::MAX) });
            }
            if h.layer_count == 0 {
                st.warn(Warning::AnimDataNotArray);
            }
        }
        // basisu_transcoder.cpp: deblocking filter index (first key wins).
        let deblocking_filter_index = match kvd::find(&key_values, DEBLOCK_FILTER_ID_KEY.as_bytes()) {
            Some(kv) => {
                let index = deblock_filter_index_from_value(kv.value);
                if !matches!(kv.value, b"0" | b"0\0" | b"1" | b"1\0") {
                    st.warn(Warning::UnusualDeblockFilterId {
                        value_len: u32::try_from(kv.value.len()).unwrap_or(u32::MAX),
                        index,
                    });
                }
                index
            }
            None => 0,
        };

        dfd.warn(st, scheme == SS_BASISLZ);

        // read_slice_offset_len_global_data() (basisu_transcoder.cpp): exact table size, nonzero lengths.
        let images_per_level = h.layer_count.max(1) * h.face_count; // <= 65535 * 6
        let image_count = u64::from(images_per_level) * u64::from(h.level_count);
        let expected = image_count * table_kind.desc_size() as u64;
        if h.sgd_byte_length != expected {
            return Err(Ktx2Error::ImageTableLength { expected, actual: h.sgd_byte_length });
        }
        // In range (checked above) and <= the file length, so the usize conversions are exact.
        let sgd_start = usize::try_from(h.sgd_byte_offset).map_err(|_| Ktx2Error::FileTooLarge { len })?;
        let sgd_end =
            usize::try_from(h.sgd_byte_offset + h.sgd_byte_length).map_err(|_| Ktx2Error::FileTooLarge { len })?;
        let sgd = data.get(sgd_start..sgd_end).ok_or(Ktx2Error::RegionOutOfBounds {
            region: Region::Sgd,
            offset: h.sgd_byte_offset,
            length: h.sgd_byte_length,
            file_len,
        })?;

        let mut k = Self {
            data,
            header: h,
            levels,
            dfd,
            key_values,
            sgd,
            table_kind,
            block_width: bw,
            block_height: bh,
            has_alpha,
            is_video,
            deblocking_filter_index,
            warnings: Vec::new(),
        };
        let image_count = u32::try_from(image_count).unwrap_or(u32::MAX); // <= 16 * 65535 * 6
        for i in 0..image_count {
            let d = k.image_desc(i).ok_or(Ktx2Error::ImageTableLength { expected, actual: h.sgd_byte_length })?;
            if d.slice_byte_length == 0 {
                return Err(Ktx2Error::ImageZeroLength { index: i });
            }
        }
        // Every image must lie inside its own level (matching C++ read_slice_offset_len_global_data()).
        for i in 0..image_count {
            let d = k.image_desc(i).ok_or(Ktx2Error::ImageTableLength { expected, actual: h.sgd_byte_length })?;
            let level = i / images_per_level;
            let lv = k.levels.get(level as usize).copied().unwrap_or_default();
            let end = u64::from(d.slice_byte_offset) + u64::from(d.slice_byte_length);
            if end > lv.byte_length {
                return Err(Ktx2Error::ImageOutsideLevel {
                    index: i,
                    level,
                    slice_byte_offset: d.slice_byte_offset,
                    slice_byte_length: d.slice_byte_length,
                    level_byte_length: lv.byte_length,
                    within_file: lv.byte_offset + end <= file_len,
                });
            }
            // S16 / Q11: profile == 0x100 | syntax.
            if let Some(p) = d.profile {
                let syntax = usize::try_from(lv.byte_offset + u64::from(d.slice_byte_offset))
                    .ok()
                    .and_then(|o| data.get(o))
                    .copied()
                    .unwrap_or(0);
                if p != 0x100 | u32::from(syntax) {
                    st.warn(Warning::ProfileMismatch { index: i, profile: p, syntax });
                }
            }
        }

        k.conformance_warnings(st);
        if st.out_of_memory {
            return Err(Ktx2Error::OutOfMemory);
        }
        k.warnings = core::mem::take(&mut st.warnings);
        Ok(k)
    }

    /// Khronos conformance warnings for layout properties the C++ accepts (trailing bytes after level 0).
    fn conformance_warnings(&self, st: &mut ParseState) {
        // S13: bytes after level 0 (the last level in the file) are accepted by C++ (basisu_transcoder.cpp).
        let end = self.levels.first().map_or(0, |lv| lv.byte_offset + lv.byte_length);
        let file_len = self.data.len() as u64;
        if end < file_len {
            st.warn(Warning::TrailingBytes { count: file_len - end });
        }
    }

    /// Compares the container's DFD labels with what the XUASTC stream header of one image says, for the codec layer.
    /// Call it after reading each image's stream header.
    ///
    /// The C++ decodes with the stream's sRGB profile bit and has-alpha flag and never compares them with the DFD
    /// (`basisu_transcoder.cpp`, and the init callback ignores both), so a disagreement is not an error by default: it returns the
    /// [`Warning::StreamSrgbMismatch`] / [`Warning::StreamAlphaMismatch`] found (empty if both agree), which the caller
    /// adds to its own warning list.
    ///
    /// Rules: the DFD says sRGB iff its transfer function is 2 ([`Ktx2::is_srgb`]); it says alpha iff channel id 0 is
    /// RGBA or RRRG ([`Ktx2::has_alpha`]). Both directions of each disagreement are reported.
    ///
    /// # Errors
    /// [`Ktx2Error::IndexOutOfRange`] for a bad `image_index`.
    pub fn check_stream_header(
        &self,
        image_index: u32,
        stream_srgb: bool,
        stream_has_alpha: bool,
    ) -> Result<Vec<Warning>, Ktx2Error> {
        if image_index >= self.image_count() {
            let ipl = self.images_per_level();
            let rem = image_index % ipl;
            return Err(Ktx2Error::IndexOutOfRange {
                level: image_index / ipl,
                layer: rem / self.header.face_count,
                face: rem % self.header.face_count,
            });
        }
        let mut w = Vec::new();
        if self.is_srgb() != stream_srgb {
            w.push(Warning::StreamSrgbMismatch { index: image_index, dfd_srgb: self.is_srgb(), stream_srgb });
        }
        if self.has_alpha != stream_has_alpha {
            w.push(Warning::StreamAlphaMismatch { index: image_index, dfd_alpha: self.has_alpha, stream_has_alpha });
        }
        Ok(w)
    }

    // ---------------------------------------------------------------------------------------------------------------
    // Accessors (C++ names without `get_`).

    /// The whole file. C++: `get_data` / `get_data_size`.
    #[must_use]
    pub fn data(&self) -> &'a [u8] {
        self.data
    }

    /// The header. C++: `get_header`.
    #[must_use]
    pub fn header(&self) -> &Header {
        &self.header
    }

    /// The warnings found while parsing (empty for every file our encoder writes).
    #[must_use]
    pub fn warnings(&self) -> &[Warning] {
        &self.warnings
    }

    /// pixelWidth. C++: `get_width`.
    #[must_use]
    pub fn width(&self) -> u32 {
        self.header.pixel_width
    }

    /// pixelHeight. C++: `get_height`.
    #[must_use]
    pub fn height(&self) -> u32 {
        self.header.pixel_height
    }

    /// levelCount (>= 1). C++: `get_levels`.
    #[must_use]
    pub fn levels(&self) -> u32 {
        self.header.level_count
    }

    /// layerCount, raw: 0 = not an array. C++: `get_layers`.
    #[must_use]
    pub fn layers(&self) -> u32 {
        self.header.layer_count
    }

    /// faceCount (1 or 6). C++: `get_faces`.
    #[must_use]
    pub fn faces(&self) -> u32 {
        self.header.face_count
    }

    /// vkFormat (always 0). C++: `get_vk_format`.
    #[must_use]
    pub fn vk_format(&self) -> u32 {
        self.header.vk_format
    }

    /// supercompressionScheme (5, or legacy 1; schemes 4 and 6 are rejected with [`Ktx2Error::SchemeModelMismatch`]). C++: `get_header().m_supercompression_scheme`.
    #[must_use]
    pub fn supercompression_scheme(&self) -> u32 {
        self.header.supercompression_scheme
    }

    /// Block width (from the DFD). C++: `get_block_width`.
    #[must_use]
    pub fn block_width(&self) -> u32 {
        self.block_width
    }

    /// Block height (from the DFD). C++: `get_block_height`.
    #[must_use]
    pub fn block_height(&self) -> u32 {
        self.block_height
    }

    /// The level index. C++: `get_level_index`.
    #[must_use]
    pub fn level_index(&self) -> &[LevelIndex] {
        &self.levels
    }

    /// The DFD view. C++: `get_dfd` (raw bytes: [`Dfd::bytes`]).
    #[must_use]
    pub fn dfd(&self) -> Dfd<'a> {
        self.dfd
    }

    /// DFD colour model (169). C++: `get_dfd_color_model`.
    #[must_use]
    pub fn dfd_color_model(&self) -> u8 {
        self.dfd.color_model()
    }

    /// DFD colour primaries, raw ([`color_primaries_name`]). C++: `get_dfd_color_primaries`.
    #[must_use]
    pub fn dfd_color_primaries(&self) -> u8 {
        self.dfd.color_primaries()
    }

    /// DFD transfer function (1 or 2). C++: `get_dfd_transfer_func`.
    #[must_use]
    pub fn dfd_transfer_func(&self) -> u8 {
        self.dfd.transfer_function()
    }

    /// True if the DFD transfer function is sRGB. C++: `is_srgb`.
    #[must_use]
    pub fn is_srgb(&self) -> bool {
        self.dfd.transfer_function() == TRANSFER_SRGB
    }

    /// DFD flags. C++: `get_dfd_flags`.
    #[must_use]
    pub fn dfd_flags(&self) -> u8 {
        self.dfd.flags()
    }

    /// The DFD sample count as the C++ reports it: always 1 for XUASTC, even for a 60-byte DFD
    /// (C++: `get_dfd_total_samples`, `m_dfd_samples = 1`, `basisu_transcoder.cpp`). The parsed samples: [`Dfd::samples`].
    #[must_use]
    pub fn dfd_total_samples(&self) -> u32 {
        1
    }

    /// Sample 0's channel id ([`channel_id_name`]). C++: `get_dfd_channel_id0`.
    #[must_use]
    pub fn dfd_channel_id0(&self) -> u8 {
        self.dfd.sample(0).map_or(0, |s| s.channel_id())
    }

    /// Sample 1's channel id as the C++ reports it: always 0 for XUASTC (the C++ only reads it for ETC1S;
    /// C++: `get_dfd_channel_id1`). A second DFD sample, if any, is in [`Dfd::sample`]`(1)`.
    #[must_use]
    pub fn dfd_channel_id1(&self) -> u8 {
        0
    }

    /// The DFD alpha hint: channel id 0 is RGBA (3) or RRRG (5). The decoder uses the stream header's has-alpha bit
    /// instead. C++: `get_has_alpha` (`basisu_transcoder.cpp`).
    #[must_use]
    pub fn has_alpha(&self) -> bool {
        self.has_alpha
    }

    /// The key/value entries in file order, exact bytes. C++: `get_key_values`.
    #[must_use]
    pub fn key_values(&self) -> &[KeyValue<'a>] {
        &self.key_values
    }

    /// The value of the first entry with this key, exact bytes. C++: `find_key` (which returns the value plus a NUL).
    #[must_use]
    pub fn find_key(&self, key: &str) -> Option<&'a [u8]> {
        kvd::find(&self.key_values, key.as_bytes()).map(|kv| kv.value)
    }

    /// True if a `KTXanimData` key exists. Frames are independent images (array layers). C++: `is_video`.
    #[must_use]
    pub fn is_video(&self) -> bool {
        self.is_video
    }

    /// The typed `KTXanimData` value (first key), or `None` if absent or not 12 bytes ([`Warning::AnimDataLength`]).
    #[must_use]
    pub fn anim_data(&self) -> Option<AnimData> {
        self.find_key(ANIM_DATA_KEY).and_then(AnimData::from_value)
    }

    /// The deblocking filter index: 0 or 1, with the exact C++ rule ([`deblock_filter_index_from_value`]).
    /// C++: `get_deblocking_filter_index` (`basisu_transcoder.cpp`).
    #[must_use]
    pub fn deblocking_filter_index(&self) -> u32 {
        self.deblocking_filter_index
    }

    /// The image table layout (12-byte or legacy 8-byte descriptors).
    #[must_use]
    pub fn image_table_kind(&self) -> ImageTableKind {
        self.table_kind
    }

    /// The raw image table bytes (the supercompression global data).
    #[must_use]
    pub fn image_table_bytes(&self) -> &'a [u8] {
        self.sgd
    }

    /// Images per level: `max(1, layers) * faces`.
    #[must_use]
    pub fn images_per_level(&self) -> u32 {
        self.header.layer_count.max(1) * self.header.face_count
    }

    /// Total number of images: `images_per_level * levels`.
    #[must_use]
    pub fn image_count(&self) -> u32 {
        self.images_per_level() * self.header.level_count
    }

    /// Descriptor `index` (level-major), or `None` past the end. C++: `get_slice_offset_len_descs()[index]`.
    #[must_use]
    pub fn image_desc(&self, index: u32) -> Option<ImageDesc> {
        let size = self.table_kind.desc_size();
        let base = (index as usize).checked_mul(size)?;
        Some(ImageDesc {
            slice_byte_offset: le_u32(self.sgd, base)?,
            slice_byte_length: le_u32(self.sgd, base.checked_add(4)?)?,
            profile: match self.table_kind {
                ImageTableKind::Std => Some(le_u32(self.sgd, base.checked_add(8)?)?),
                ImageTableKind::Legacy => None,
            },
        })
    }

    /// All descriptors, level-major.
    pub fn image_descs(&self) -> impl Iterator<Item = ImageDesc> + '_ {
        (0..self.image_count()).filter_map(|i| self.image_desc(i))
    }

    /// The image index of (level, layer, face): `level * layers * faces + layer * faces + face` (`basisu_transcoder.cpp`).
    ///
    /// # Errors
    /// [`Ktx2Error::IndexOutOfRange`] if level >= levels, layer >= max(1, layers) or face >= faces.
    pub fn image_index(&self, level: u32, layer: u32, face: u32) -> Result<u32, Ktx2Error> {
        if level >= self.header.level_count || layer >= self.header.layer_count.max(1) || face >= self.header.face_count
        {
            return Err(Ktx2Error::IndexOutOfRange { level, layer, face });
        }
        Ok(level * self.images_per_level() + layer * self.header.face_count + face)
    }

    /// Level information for (level, layer, face). C++: `get_image_level_info` (`basisu_transcoder.cpp`).
    ///
    /// # Errors
    /// [`Ktx2Error::IndexOutOfRange`].
    pub fn image_level_info(&self, level: u32, layer: u32, face: u32) -> Result<ImageLevelInfo, Ktx2Error> {
        self.image_index(level, layer, face)?;
        let ow = (self.header.pixel_width >> level).max(1);
        let oh = (self.header.pixel_height >> level).max(1);
        let (bw, bh) = (self.block_width, self.block_height);
        let nbx = ow.div_ceil(bw);
        let nby = oh.div_ceil(bh);
        Ok(ImageLevelInfo {
            level_index: level,
            layer_index: layer,
            face_index: face,
            orig_width: ow,
            orig_height: oh,
            width: nbx * bw,
            height: nby * bh,
            block_width: bw,
            block_height: bh,
            num_blocks_x: nbx,
            num_blocks_y: nby,
            total_blocks: nbx * nby,
            alpha_flag: self.has_alpha,
        })
    }

    /// The image (level, layer, face) with its data span.
    ///
    /// # Errors
    /// [`Ktx2Error::IndexOutOfRange`].
    pub fn image(&self, level: u32, layer: u32, face: u32) -> Result<Image<'a>, Ktx2Error> {
        let index = self.image_index(level, layer, face)?;
        let oob = Ktx2Error::IndexOutOfRange { level, layer, face };
        let info = self.image_level_info(level, layer, face)?;
        let d = self.image_desc(index).ok_or_else(|| oob.clone())?;
        let lv = self.levels.get(level as usize).ok_or_else(|| oob.clone())?;
        // parse() proved offset + length <= level byteLength and the level inside the file.
        let file_offset = lv.byte_offset + u64::from(d.slice_byte_offset);
        let start = usize::try_from(file_offset).map_err(|_| oob.clone())?;
        let end = start.checked_add(d.slice_byte_length as usize).ok_or_else(|| oob.clone())?;
        let data = self.data.get(start..end).ok_or(oob)?;
        Ok(Image {
            index,
            level,
            layer,
            face,
            width: info.orig_width,
            height: info.orig_height,
            blocks_x: info.num_blocks_x,
            blocks_y: info.num_blocks_y,
            block_width: info.block_width,
            block_height: info.block_height,
            file_offset,
            data,
            profile: d.profile,
        })
    }

    /// All images, level-major (level 0 first; within a level by layer, then face).
    pub fn images(&self) -> impl Iterator<Item = Image<'a>> + '_ {
        let ipl = self.images_per_level();
        let faces = self.header.face_count;
        (0..self.image_count()).filter_map(move |i| {
            let rem = i % ipl;
            self.image(i / ipl, rem / faces, rem % faces).ok()
        })
    }
}
