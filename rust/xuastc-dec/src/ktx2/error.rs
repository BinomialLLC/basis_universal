// error.rs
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

//! Errors and warnings of the KTX2 container parser.
//!
//! Parity rule: [`Ktx2::parse`](super::Ktx2::parse) rejects exactly the files the
//! C++ `ktx2_transcoder` rejects for XUASTC LDR (`init()` + `check_layout()` + `start_transcoding()` +
//! `read_slice_offset_len_global_data()`). Everything else the Khronos spec requires but the C++ does not
//! check is a [`Warning`] ([`Ktx2::warnings`](super::Ktx2::warnings)); warnings never reject a file.
//! Optional strict validation (rejecting files with warnings) can be layered on the warnings list rather than
//! maintaining a second parse mode.
//!
//! The C++ only returns `false`, so it has no error codes: the variants below name the C++ check they mirror
//! (`transcoder/basisu_transcoder.cpp`).

use crate::ErrorKind;
use core::fmt;

/// A region of the file named in [`Ktx2Error::RegionOutOfBounds`], [`Ktx2Error::RegionOffsetTooLow`] and
/// [`Warning::RegionOverlap`].
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum Region {
    /// The 80-byte header plus the level index (`80 + 24 * levelCount` bytes).
    HeaderAndLevelIndex,
    /// The data format descriptor (`dfdByteOffset`, `dfdByteLength`).
    Dfd,
    /// The key/value data (`kvdByteOffset`, `kvdByteLength`).
    Kvd,
    /// The supercompression global data, i.e. the XUASTC image table (`sgdByteOffset`, `sgdByteLength`).
    Sgd,
    /// The data of one mipmap level (level index entry `byteOffset`, `byteLength`).
    Level(u32),
}

impl fmt::Display for Region {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::HeaderAndLevelIndex => f.write_str("header + level index"),
            Self::Dfd => f.write_str("DFD"),
            Self::Kvd => f.write_str("key/value data"),
            Self::Sgd => f.write_str("supercompression global data"),
            Self::Level(l) => write!(f, "level {l}"),
        }
    }
}

/// Every rejection of [`Ktx2::parse`](super::Ktx2::parse) and the caller errors of the image accessors.
///
/// Each variant names the C++ check it mirrors. All of them are a plain `false` in C++ except where noted.
#[derive(Debug, Clone, PartialEq, Eq, Hash)]
#[non_exhaustive]
pub enum Ktx2Error {
    /// The file is not larger than the 80-byte header. C++: `data_size <= sizeof(ktx2_header)` (`basisu_transcoder.cpp`).
    FileTooSmall {
        /// File length in bytes.
        len: usize,
    },
    /// The file is larger than `u32::MAX` bytes. C++: `init()` takes a `uint32_t` size, so no such file can be passed.
    FileTooLarge {
        /// File length in bytes.
        len: usize,
    },
    /// The 12-byte KTX2 identifier is missing. C++: `basisu_transcoder.cpp`.
    BadIdentifier,
    /// `vkFormat` is not 0 (`VK_FORMAT_UNDEFINED`). C++: `basisu_transcoder.cpp` rejects vkFormats outside its supported set;
    /// the ASTC LDR / ASTC HDR / BC vkFormats it does support select other formats, never XUASTC (`basisu_transcoder.cpp`,
    /// and `basisu_transcoder.cpp`: model 169 requires 0).
    ///
    /// Order difference (documented, verdict unchanged): Rust rejects every nonzero vkFormat here, first; for a
    /// supported ASTC/BC vkFormat the C++ runs its other header checks first and rejects later (or accepts the file as
    /// a non-XUASTC format), so for a file that is invalid in several ways the reported cause can differ.
    UnsupportedVkFormat {
        /// The header's vkFormat.
        vk_format: u32,
    },
    /// `typeSize` is not 1. C++: `basisu_transcoder.cpp`.
    BadTypeSize {
        /// The header's typeSize.
        type_size: u32,
    },
    /// Not a 2D texture: width or height 0, or depth > 0. C++: `basisu_transcoder.cpp`.
    Not2d {
        /// pixelWidth.
        width: u32,
        /// pixelHeight.
        height: u32,
        /// pixelDepth.
        depth: u32,
    },
    /// Width or height above [`MAX_SUPPORTED_TEXTURE_DIMENSION`](super::MAX_SUPPORTED_TEXTURE_DIMENSION) (16384).
    /// C++: `BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION`, `basisu_transcoder.cpp`.
    TextureTooLarge {
        /// pixelWidth.
        width: u32,
        /// pixelHeight.
        height: u32,
    },
    /// faceCount is not 1 or 6. C++: `basisu_transcoder.cpp`.
    BadFaceCount {
        /// The header's faceCount.
        face_count: u32,
    },
    /// A cubemap (6 faces) whose width and height differ. C++: `basisu_transcoder.cpp`.
    CubemapNotSquare {
        /// pixelWidth.
        width: u32,
        /// pixelHeight.
        height: u32,
    },
    /// levelCount is 0 (KTX section 3.7: not allowed for block-compressed formats). C++: `basisu_transcoder.cpp`.
    LevelCountZero,
    /// levelCount above [`MAX_SUPPORTED_LEVEL_COUNT`](super::MAX_SUPPORTED_LEVEL_COUNT) (16). C++: `basisu_transcoder.cpp`.
    LevelCountTooHigh {
        /// The header's levelCount.
        level_count: u32,
    },
    /// S7: levelCount exceeds `floor(log2(max(width, height, depth))) + 1` (KTX section 3.7,
    /// [`max_level_count`](super::max_level_count)). Matches C++ `ktx2_transcoder::init()` (`basisu_transcoder.cpp`).
    TooManyLevels {
        /// The header's levelCount.
        level_count: u32,
        /// The largest levelCount the base size allows.
        max_levels: u32,
    },
    /// layerCount above [`MAX_SUPPORTED_LAYER_COUNT`](super::MAX_SUPPORTED_LAYER_COUNT) (65535). C++: `basisu_transcoder.cpp`.
    TooManyLayers {
        /// The header's layerCount.
        layer_count: u32,
    },
    /// supercompressionScheme is 3 (ZLIB) or above 6. C++: `basisu_transcoder.cpp`.
    UnsupportedScheme {
        /// The header's supercompressionScheme.
        scheme: u32,
    },
    /// `supercompressionScheme` does not match the XUASTC LDR texture format (e.g. scheme 4 or 6;
    /// expected 5, or legacy 1; KTX 2.0 sections 3.8.1, 3.10.3). C++: `ktx2_transcoder::check_layout`, `basisu_transcoder.cpp`.
    SchemeModelMismatch {
        /// The header's `supercompressionScheme`.
        scheme: u32,
    },
    /// `sgdByteLength` is 0 but `sgdByteOffset` is not (KTX 2.0 section 3.9.5). C++: `init_internal`, `basisu_transcoder.cpp`.
    SgdOffsetWithoutLength {
        /// The header's `sgdByteOffset`.
        offset: u64,
    },
    /// `sgdByteOffset` is not the next 8-byte boundary after the DFD/KVD (KTX 2.0 section 3.12.1).
    /// C++: `ktx2_transcoder::check_layout`, `basisu_transcoder.cpp`.
    SgdOffsetMismatch {
        /// Expected offset (`align_up(meta_end, 8)`).
        expected: u64,
        /// The header's `sgdByteOffset`.
        actual: u64,
    },
    /// A byte in `sgdPadding` (`[meta_end, sgdByteOffset)`) is not `0x00` (KTX 2.0 section 2).
    /// C++: `ktx2_transcoder::check_layout`, `basisu_transcoder.cpp`.
    SgdPaddingNotZero {
        /// File offset of the first non-zero `sgdPadding` byte.
        padding_offset: u64,
        /// Its value.
        value: u8,
    },
    /// Level `level` does not start immediately after the SGD or the next smaller level
    /// (gap before/between levels, overlap, or levels not stored smallest-first; KTX 2.0 sections 2, 3.13).
    /// C++: `ktx2_transcoder::check_layout`, `basisu_transcoder.cpp`.
    LevelOffsetMismatch {
        /// The level whose `byteOffset` did not match.
        level: u32,
        /// Expected `byteOffset` (`prev_end`).
        expected: u64,
        /// Actual `byteOffset`.
        actual: u64,
    },
    /// supercompressionScheme 0 (none) or 2 (Zstd): such a file has no XUASTC image table. C++: `check_layout` rejects.
    NoImageTable {
        /// The header's supercompressionScheme.
        scheme: u32,
    },
    /// A region's offset is below 80 (inside the header). C++: SGD, levels, DFD, KVD checks in `basisu_transcoder.cpp`.
    RegionOffsetTooLow {
        /// Which region.
        region: Region,
        /// Its byte offset.
        offset: u64,
    },
    /// A region does not lie inside the file (overflow-safe check). C++: SGD, level index, levels, DFD, KVD checks in
    /// `basisu_transcoder.cpp`.
    RegionOutOfBounds {
        /// Which region.
        region: Region,
        /// Its byte offset.
        offset: u64,
        /// Its byte length.
        length: u64,
        /// The file length.
        file_len: u64,
    },
    /// A level index entry has byteLength 0. C++: `basisu_transcoder.cpp`.
    LevelZeroLength {
        /// The level.
        level: u32,
    },
    /// A level's uncompressedByteLength is >= 2 GiB. C++: `basisu_transcoder.cpp`.
    UncompressedLengthTooLarge {
        /// The level.
        level: u32,
        /// Its uncompressedByteLength.
        value: u64,
    },
    /// A level's uncompressedByteLength is not 0 with scheme 1, 4, 5 or 6. C++: `basisu_transcoder.cpp`.
    UncompressedLengthNotZero {
        /// The level.
        level: u32,
        /// Its uncompressedByteLength.
        value: u64,
    },
    /// A level's uncompressedByteLength is 0 with scheme 2 (Zstd). C++: `basisu_transcoder.cpp`.
    UncompressedLengthZero {
        /// The level.
        level: u32,
    },
    /// dfdByteLength is neither 44 nor 60. C++: `basisu_transcoder.cpp`.
    BadDfdLength {
        /// The header's dfdByteLength.
        length: u32,
    },
    /// `dfdByteOffset` does not immediately follow the level index (`80 + 24 * max(1, levelCount)`, KTX 2.0 section 2).
    /// C++: `ktx2_transcoder::init_internal`, `basisu_transcoder.cpp`.
    DfdOffsetMismatch {
        /// Expected offset (`80 + 24 * max(1, levelCount)`).
        expected: u32,
        /// The header's `dfdByteOffset`.
        actual: u32,
    },
    /// DFD word 0 (dfdTotalSize) differs from dfdByteLength. C++: `basisu_transcoder.cpp`.
    DfdTotalSizeMismatch {
        /// DFD word 0.
        total_size: u32,
        /// The header's dfdByteLength.
        dfd_byte_length: u32,
    },
    /// With key/value data present, dfdTotalSize differs from `kvdByteOffset - dfdByteOffset` (u32 wrapping, as in
    /// C++; KTX section 3.10.4). C++: `basisu_transcoder.cpp`.
    DfdKvdGap {
        /// DFD word 0.
        total_size: u32,
        /// `kvdByteOffset - dfdByteOffset` (wrapping u32 subtraction).
        kvd_minus_dfd: u32,
    },
    /// The DFD is not one Khronos basic descriptor block: `vendorId` != 0, `descriptorType` != 0,
    /// `versionNumber` != 2, or `descriptorBlockSize` != `dfdTotalSize - 4` (KTX 2.0 section 3.10.5).
    /// C++: `ktx2_transcoder::init_internal`, `basisu_transcoder.cpp`.
    BadDfdHeader {
        /// `vendorId` (expected 0).
        vendor_id: u32,
        /// `descriptorType` (expected 0).
        descriptor_type: u32,
        /// `versionNumber` (expected 2).
        version_number: u32,
        /// `descriptorBlockSize` (expected `dfdTotalSize - 4`).
        descriptor_block_size: u32,
    },
    /// The DFD transfer function is neither 1 (linear) nor 2 (sRGB). C++: `basisu_transcoder.cpp`.
    BadTransferFunction {
        /// The DFD transferFunction byte.
        transfer: u8,
    },
    /// The DFD colour model is not 169 (XUASTC LDR intermediate). The C++ accepts other models as other formats
    /// (ETC1S, UASTC, ...), which this XUASTC-only parser does not read.
    NotXuastcLdr {
        /// The DFD colorModel byte.
        color_model: u8,
    },
    /// The DFD texel block dimensions (+1) are not one of the 14 ASTC 2D block sizes. C++: `basisu_transcoder.cpp`.
    BadBlockSize {
        /// texelBlockDimension0 + 1.
        block_width: u32,
        /// texelBlockDimension1 + 1.
        block_height: u32,
    },
    /// kvdByteLength is 0 but kvdByteOffset is not. C++: `read_key_values`, `basisu_transcoder.cpp`.
    KvdOffsetWithoutLength {
        /// The header's kvdByteOffset.
        offset: u32,
    },
    /// A key/value entry's keyAndValueByteLength is below 2 (KTX section 3.11.1). C++: `basisu_transcoder.cpp`.
    KvdEntryTooShort {
        /// File offset of the entry's length field.
        offset: u32,
        /// keyAndValueByteLength.
        length: u32,
    },
    /// A key/value entry is longer than the key/value bytes left. C++: `basisu_transcoder.cpp`.
    KvdEntryTruncated {
        /// File offset of the entry's length field.
        offset: u32,
        /// keyAndValueByteLength.
        length: u32,
        /// Key/value bytes left after the length field.
        remaining: u32,
    },
    /// More than [`MAX_KEY_VALUE_ENTRIES`](super::MAX_KEY_VALUE_ENTRIES) (4096) key/value entries.
    /// C++: `ktx2_transcoder::read_key_values` (`BASISU_MAX_KEY_VALUE_ENTRIES`), `basisu_transcoder.cpp`.
    KvdTooManyEntries {
        /// Maximum allowed number of key/value entries (4096).
        max_entries: u32,
    },
    /// A key has no NUL terminator inside its entry. C++: `basisu_transcoder.cpp`.
    KvdKeyNotTerminated {
        /// File offset of the entry's length field.
        offset: u32,
    },
    /// A key is empty (its NUL comes first), whatever follows it: KTX section 3.11.1 requires "a 1 byte key plus its NUL
    /// terminator". C++: `basisu_transcoder.cpp`.
    KvdEmptyKey {
        /// File offset of the entry's length field.
        offset: u32,
    },
    /// The 0-3 padding bytes after an entry (to a 4-byte file offset, KTX section 3.11.3) do not fit in the key/value
    /// data. C++: `basisu_transcoder.cpp`.
    KvdPaddingTruncated {
        /// File offset of the entry's length field.
        offset: u32,
    },
    /// A valuePadding byte is not 0x00 (KTX section 3.11.3: "Contains between 0 and 3 bytes of value 0x00"). C++:
    /// `read_key_values`, `basisu_transcoder.cpp`.
    KvdPaddingNotZero {
        /// File offset of the entry's length field.
        offset: u32,
        /// File offset of the first non-zero padding byte.
        padding_offset: u32,
        /// Its value.
        value: u8,
    },
    /// 1-4 bytes are left over after the last entry and its padding (stray bytes, or a lone 4-byte length): the entries
    /// do not cover kvdByteLength exactly (KTX section 3.11). C++: `read_key_values`, `basisu_transcoder.cpp`.
    KvdTrailingBytes {
        /// File offset of the first left-over byte.
        offset: u32,
        /// Number of left-over bytes (1-4).
        count: u32,
    },
    /// A key appears more than once (KTX section 3.11: keys are unique). C++: `read_key_values`, the sorted-keys check
    /// (`basisu_transcoder.cpp`).
    KvdDuplicateKey {
        /// File offset of the repeated entry's length field (the first repeat in file order).
        offset: u32,
        /// Index of that entry in file order.
        index: u32,
    },
    /// kvdByteLength is not the sum over the entries of 4 + keyAndValueByteLength rounded up to a multiple of 4 (KTX section
    /// 3.11: "Any file that does not meet the above condition is invalid"), although the entries, padded to 4-byte FILE
    /// offsets (section 3.11.3), cover it exactly. Both rules only hold when the entries start at 4-byte aligned file
    /// offsets (section 3.10.5), so this means the key/value data starts at an unaligned offset. C++: `basisu_transcoder.cpp`.
    KvdLengthMismatch {
        /// The header's kvdByteOffset.
        kvd_byte_offset: u32,
        /// The header's kvdByteLength.
        kvd_byte_length: u32,
        /// The length section 3.11's formula gives for the entries.
        expected: u64,
    },
    /// sgdByteLength is not `images * descriptor size` (12 bytes, or 8 for legacy scheme 1). C++: `basisu_transcoder.cpp`.
    ImageTableLength {
        /// `images * descriptor size`.
        expected: u64,
        /// The header's sgdByteLength.
        actual: u64,
    },
    /// An image descriptor has sliceByteLength 0. C++: `basisu_transcoder.cpp`.
    ImageZeroLength {
        /// Image index (level-major).
        index: u32,
    },
    /// An image does not lie inside its own level: `sliceByteOffset + sliceByteLength > level byteLength`.
    /// C++: `ktx2_transcoder::read_slice_offset_len_global_data` enforces the same per-level bound.
    ImageOutsideLevel {
        /// Image index (level-major).
        index: u32,
        /// The image's level.
        level: u32,
        /// sliceByteOffset (relative to the level).
        slice_byte_offset: u32,
        /// sliceByteLength.
        slice_byte_length: u32,
        /// The level's byteLength.
        level_byte_length: u64,
        /// True if the image still lies inside the file.
        within_file: bool,
    },
    /// Memory for the parse (the key/value entries, the duplicate-key set or the warnings) could not be allocated. No C++
    /// counterpart (C++ `std::vector` growth throws `std::bad_alloc`); never returned for a file that fits in memory.
    OutOfMemory,
    /// Caller error: a level, layer or face index is out of range. C++: `get_image_level_info` / `transcode_image_level`
    /// return false (and Debug-assert, `BASIST_ASSERT_CALLER_ERROR`), `basisu_transcoder.cpp`.
    IndexOutOfRange {
        /// Requested level.
        level: u32,
        /// Requested layer.
        layer: u32,
        /// Requested face.
        face: u32,
    },
}

impl fmt::Display for Ktx2Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::FileTooSmall { len } => write!(f, "file too small for a KTX2 file ({len} bytes)"),
            Self::FileTooLarge { len } => write!(f, "file too large ({len} bytes, max 4 GiB - 1)"),
            Self::BadIdentifier => f.write_str("KTX2 file identifier not present"),
            Self::UnsupportedVkFormat { vk_format } => {
                write!(f, "vkFormat {vk_format} is not VK_FORMAT_UNDEFINED (0), not an XUASTC LDR file")
            }
            Self::BadTypeSize { type_size } => write!(f, "typeSize {type_size} is not 1"),
            Self::Not2d { width, height, depth } => {
                write!(f, "not a 2D texture ({width}x{height}, depth {depth})")
            }
            Self::TextureTooLarge { width, height } => {
                write!(f, "texture too large ({width}x{height}, max {})", super::MAX_SUPPORTED_TEXTURE_DIMENSION)
            }
            Self::BadFaceCount { face_count } => write!(f, "faceCount {face_count} is not 1 or 6"),
            Self::CubemapNotSquare { width, height } => write!(f, "cubemap is not square ({width}x{height})"),
            Self::LevelCountZero => f.write_str("levelCount is 0"),
            Self::LevelCountTooHigh { level_count } => {
                write!(f, "levelCount {level_count} is above {}", super::MAX_SUPPORTED_LEVEL_COUNT)
            }
            Self::TooManyLevels { level_count, max_levels } => {
                write!(f, "levelCount {level_count} exceeds {max_levels}, the most the base size allows (KTX 3.7)")
            }
            Self::TooManyLayers { layer_count } => {
                write!(f, "layerCount {layer_count} is above {}", super::MAX_SUPPORTED_LAYER_COUNT)
            }
            Self::UnsupportedScheme { scheme } => write!(f, "unsupported supercompressionScheme {scheme}"),
            Self::SchemeModelMismatch { scheme } => write!(
                f,
                "supercompressionScheme {scheme} does not match the XUASTC LDR texture format (expected 5, or legacy 1)"
            ),
            Self::SgdOffsetWithoutLength { offset } => {
                write!(f, "sgdByteOffset {offset} is not 0 although sgdByteLength is 0")
            }
            Self::SgdOffsetMismatch { expected, actual } => write!(
                f,
                "sgdByteOffset {actual} does not start on the next 8-byte boundary after the DFD/KVD (expected {expected}, KTX 2.0 section 3.12.1)"
            ),
            Self::SgdPaddingNotZero { padding_offset, value } => {
                write!(f, "sgdPadding byte at {padding_offset} is 0x{value:02X}, not 0x00")
            }
            Self::LevelOffsetMismatch { level, expected, actual } => write!(
                f,
                "level {level} byteOffset {actual} does not match expected contiguous offset {expected} (KTX 2.0 sections 2, 3.13)"
            ),
            Self::NoImageTable { scheme } => {
                write!(f, "supercompressionScheme {scheme} has no XUASTC image table (expected 5, or legacy 1)")
            }
            Self::RegionOffsetTooLow { region, offset } => write!(f, "{region} offset {offset} is inside the header"),
            Self::RegionOutOfBounds { region, offset, length, file_len } => {
                write!(f, "{region} (offset {offset}, length {length}) does not fit in the file ({file_len} bytes)")
            }
            Self::LevelZeroLength { level } => write!(f, "level {level} has byteLength 0"),
            Self::UncompressedLengthTooLarge { level, value } => {
                write!(f, "level {level} has uncompressedByteLength {value} (2 GiB or more)")
            }
            Self::UncompressedLengthNotZero { level, value } => {
                write!(f, "level {level} has uncompressedByteLength {value} (must be 0 for this scheme)")
            }
            Self::UncompressedLengthZero { level } => {
                write!(f, "level {level} has uncompressedByteLength 0 (must be nonzero for Zstd)")
            }
            Self::BadDfdLength { length } => write!(f, "dfdByteLength {length} is not 44 or 60"),
            Self::DfdOffsetMismatch { expected, actual } => write!(
                f,
                "dfdByteOffset {actual} does not directly follow the level index (expected {expected}, KTX 2.0 section 2)"
            ),
            Self::DfdTotalSizeMismatch { total_size, dfd_byte_length } => {
                write!(f, "DFD total size {total_size} differs from dfdByteLength {dfd_byte_length}")
            }
            Self::DfdKvdGap { total_size, kvd_minus_dfd } => {
                write!(f, "DFD total size {total_size} differs from kvdByteOffset - dfdByteOffset ({kvd_minus_dfd})")
            }
            Self::BadDfdHeader { vendor_id, descriptor_type, version_number, descriptor_block_size } => write!(
                f,
                "DFD basic descriptor header invalid (vendorId {vendor_id}, descriptorType {descriptor_type}, versionNumber {version_number}, descriptorBlockSize {descriptor_block_size})"
            ),
            Self::BadTransferFunction { transfer } => write!(f, "DFD transfer function {transfer} is not 1 or 2"),
            Self::NotXuastcLdr { color_model } => {
                write!(f, "DFD colour model {color_model} is not XUASTC LDR ({})", super::DFD_MODEL_XUASTC_LDR)
            }
            Self::BadBlockSize { block_width, block_height } => {
                write!(f, "DFD block size {block_width}x{block_height} is not an ASTC 2D block size")
            }
            Self::KvdOffsetWithoutLength { offset } => {
                write!(f, "kvdByteOffset {offset} is not 0 although kvdByteLength is 0")
            }
            Self::KvdEntryTooShort { offset, length } => {
                write!(f, "key/value entry at {offset}: keyAndValueByteLength {length} is below 2")
            }
            Self::KvdEntryTruncated { offset, length, remaining } => write!(
                f,
                "key/value entry at {offset}: keyAndValueByteLength {length} exceeds the {remaining} bytes left"
            ),
            Self::KvdTooManyEntries { max_entries } => {
                write!(f, "key/value data exceeds maximum of {max_entries} entries")
            }
            Self::KvdKeyNotTerminated { offset } => write!(f, "key/value entry at {offset}: key is not NUL-terminated"),
            Self::KvdEmptyKey { offset } => write!(f, "key/value entry at {offset}: empty key"),
            Self::KvdPaddingTruncated { offset } => {
                write!(f, "key/value entry at {offset}: alignment padding exceeds the key/value data")
            }
            Self::KvdPaddingNotZero { offset, padding_offset, value } => {
                write!(f, "key/value entry at {offset}: padding byte at {padding_offset} is 0x{value:02X}, not 0x00")
            }
            Self::KvdTrailingBytes { offset, count } => {
                let s = if *count == 1 { "" } else { "s" };
                write!(f, "{count} stray byte{s} at {offset}, after the last key/value entry")
            }
            Self::KvdDuplicateKey { offset, index } => {
                write!(f, "key/value entry {index} at {offset}: its key appears earlier too")
            }
            Self::KvdLengthMismatch { kvd_byte_offset, kvd_byte_length, expected } => write!(
                f,
                "kvdByteLength {kvd_byte_length} does not match its entries ({expected} bytes by KTX section 3.11): the key/value \
                 data starts at offset {kvd_byte_offset}, not a multiple of 4"
            ),
            Self::ImageTableLength { expected, actual } => {
                write!(f, "sgdByteLength {actual} is not the image table size {expected}")
            }
            Self::ImageZeroLength { index } => write!(f, "image {index} has sliceByteLength 0"),
            Self::ImageOutsideLevel {
                index,
                level,
                slice_byte_offset,
                slice_byte_length,
                level_byte_length,
                within_file,
            } => write!(
                f,
                "image {index} (offset {slice_byte_offset}, length {slice_byte_length}) does not lie inside level {level} \
                 ({level_byte_length} bytes){}",
                if *within_file { "" } else { " nor inside the file" }
            ),
            Self::OutOfMemory => write!(f, "KTX2: out of memory"),
            Self::IndexOutOfRange { level, layer, face } => {
                write!(f, "image index out of range (level {level}, layer {layer}, face {face})")
            }
        }
    }
}

impl std::error::Error for Ktx2Error {}

impl Ktx2Error {
    /// The error's category ([`ErrorKind`]): [`ErrorKind::Unsupported`] for a KTX2 file of another format (vkFormat,
    /// DFD colour model, supercompression scheme, not 2D), [`ErrorKind::LimitExceeded`] for the C++ transcoder's size
    /// limits (file size, dimensions, level and layer counts, a 2 GiB level), [`ErrorKind::InvalidArgument`] for
    /// [`Ktx2Error::IndexOutOfRange`], [`ErrorKind::OutOfMemory`] for [`Ktx2Error::OutOfMemory`], else
    /// [`ErrorKind::InvalidContainer`].
    #[must_use]
    pub fn kind(&self) -> ErrorKind {
        match self {
            Self::UnsupportedVkFormat { .. }
            | Self::Not2d { .. }
            | Self::UnsupportedScheme { .. }
            | Self::NoImageTable { .. }
            | Self::NotXuastcLdr { .. } => ErrorKind::Unsupported,
            Self::FileTooLarge { .. }
            | Self::TextureTooLarge { .. }
            | Self::LevelCountTooHigh { .. }
            | Self::TooManyLayers { .. }
            | Self::UncompressedLengthTooLarge { .. }
            | Self::KvdTooManyEntries { .. } => ErrorKind::LimitExceeded,
            Self::IndexOutOfRange { .. } => ErrorKind::InvalidArgument,
            Self::OutOfMemory => ErrorKind::OutOfMemory,
            Self::FileTooSmall { .. }
            | Self::BadIdentifier
            | Self::BadTypeSize { .. }
            | Self::BadFaceCount { .. }
            | Self::CubemapNotSquare { .. }
            | Self::LevelCountZero
            | Self::TooManyLevels { .. }
            | Self::SchemeModelMismatch { .. }
            | Self::SgdOffsetWithoutLength { .. }
            | Self::SgdOffsetMismatch { .. }
            | Self::SgdPaddingNotZero { .. }
            | Self::LevelOffsetMismatch { .. }
            | Self::RegionOffsetTooLow { .. }
            | Self::RegionOutOfBounds { .. }
            | Self::LevelZeroLength { .. }
            | Self::UncompressedLengthNotZero { .. }
            | Self::UncompressedLengthZero { .. }
            | Self::BadDfdLength { .. }
            | Self::DfdOffsetMismatch { .. }
            | Self::DfdTotalSizeMismatch { .. }
            | Self::DfdKvdGap { .. }
            | Self::BadDfdHeader { .. }
            | Self::BadTransferFunction { .. }
            | Self::BadBlockSize { .. }
            | Self::KvdOffsetWithoutLength { .. }
            | Self::KvdEntryTooShort { .. }
            | Self::KvdEntryTruncated { .. }
            | Self::KvdKeyNotTerminated { .. }
            | Self::KvdEmptyKey { .. }
            | Self::KvdPaddingTruncated { .. }
            | Self::KvdPaddingNotZero { .. }
            | Self::KvdTrailingBytes { .. }
            | Self::KvdDuplicateKey { .. }
            | Self::KvdLengthMismatch { .. }
            | Self::ImageTableLength { .. }
            | Self::ImageZeroLength { .. }
            | Self::ImageOutsideLevel { .. } => ErrorKind::InvalidContainer,
        }
    }
}

/// A DFD field named in [`Warning::DfdUnusualValue`].
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub enum DfdField {
    /// Word 1 bits 0-16: vendorId (expected 0, Khronos).
    VendorId,
    /// Word 1 bits 17-31: descriptorType (expected 0, basic format).
    DescriptorType,
    /// Word 2 bits 0-15: versionNumber (expected 2, KDF 1.3).
    VersionNumber,
    /// Word 2 bits 16-31: descriptorBlockSize (expected 24 + 16 * samples).
    DescriptorBlockSize,
    /// Word 3 bits 24-31: flags (only bit 0, alpha premultiplied, is defined).
    Flags,
    /// texelBlockDimension2 (stored minus 1; expected 0 for a 2D format, KTX section 3.10.3.1).
    TexelBlockDimension2,
    /// texelBlockDimension3 (stored minus 1; expected 0).
    TexelBlockDimension3,
    /// bytesPlane0 (expected 16; 0 in legacy v2.0 files, accepted without a warning for scheme 1).
    BytesPlane0,
    /// bytesPlane1..7 (expected 0).
    BytesPlaneOther,
    /// Sample 0 bitOffset (expected 0).
    SampleBitOffset,
    /// Sample 0 bitLength, stored minus 1 (expected 127: 128 bits).
    SampleBitLength,
    /// Sample 0 channelId (expected 0 RGB or 3 RGBA, the values our writer uses).
    SampleChannelId,
    /// Sample 0 qualifier bits (expected 0).
    SampleQualifiers,
    /// Sample 0 samplePosition0..3 (expected 0).
    SamplePosition,
    /// Sample 0 sampleLower (expected 0).
    SampleLower,
    /// Sample 0 sampleUpper (expected 0xFFFFFFFF).
    SampleUpper,
    /// colorPrimaries (expected one of the KDF values 0-11 the C++ names).
    ColorPrimaries,
}

impl fmt::Display for DfdField {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(match self {
            Self::VendorId => "vendorId",
            Self::DescriptorType => "descriptorType",
            Self::VersionNumber => "versionNumber",
            Self::DescriptorBlockSize => "descriptorBlockSize",
            Self::Flags => "flags",
            Self::TexelBlockDimension2 => "texelBlockDimension2",
            Self::TexelBlockDimension3 => "texelBlockDimension3",
            Self::BytesPlane0 => "bytesPlane0",
            Self::BytesPlaneOther => "bytesPlane1..7",
            Self::SampleBitOffset => "sample bitOffset",
            Self::SampleBitLength => "sample bitLength",
            Self::SampleChannelId => "sample channelId",
            Self::SampleQualifiers => "sample qualifiers",
            Self::SamplePosition => "sample position",
            Self::SampleLower => "sampleLower",
            Self::SampleUpper => "sampleUpper",
            Self::ColorPrimaries => "colorPrimaries",
        })
    }
}

/// A non-fatal finding: a Khronos conformance rule (or a value our writer never produces) that the C++ does not check.
/// The file is still accepted, exactly as the C++ accepts it.
///
/// Callers wanting strict validation can check [`Ktx2::warnings`](super::Ktx2::warnings) after parsing.
#[derive(Debug, Clone, PartialEq, Eq, Hash)]
#[non_exhaustive]
pub enum Warning {
    /// S15 / Q1: legacy warning variant retained for enum compatibility; schemes 4 and 6 with the XUASTC LDR colour
    /// model are now rejected with [`Ktx2Error::SchemeModelMismatch`], matching C++ `check_layout()`.
    SchemeModelMismatch {
        /// The header's supercompressionScheme.
        scheme: u32,
    },
    /// S8-S11 / Q4: a DFD field has a value our writer never produces (the C++ ignores it).
    DfdUnusualValue {
        /// Which field.
        field: DfdField,
        /// Its value.
        value: u32,
    },
    /// S10: a 60-byte (two-sample) DFD on an XUASTC file. The C++ accepts it and ignores sample 1.
    DfdTwoSamples,
    /// Key `index` sorts before the previous key (KTX section 3.11: writers must sort the keys by code point).
    /// Readers accept unsorted keys (the C++ ones silently), and Rust only warns. (Left-over bytes and duplicate keys
    /// are errors: [`Ktx2Error::KvdTrailingBytes`], [`Ktx2Error::KvdDuplicateKey`].)
    KvdKeyOrder {
        /// Index of the key in file order.
        index: u32,
    },
    /// S4: key `index` is not valid UTF-8 (KTX section 3.11.2).
    KvdKeyNotUtf8 {
        /// Index of the key in file order.
        index: u32,
    },
    /// Q5: the first `DeblockFilterID` value is not one of `"0"`, `"0\0"`, `"1"`, `"1\0"`. The C++ rule
    /// ([`Ktx2::deblocking_filter_index`](super::Ktx2::deblocking_filter_index)) still decides the index.
    UnusualDeblockFilterId {
        /// Length of the value in bytes.
        value_len: u32,
        /// The resulting deblocking filter index (C++ rule).
        index: u32,
    },
    /// S12 / Q9: the `KTXanimData` value is not 12 bytes (three u32). [`Ktx2::anim_data`](super::Ktx2::anim_data) is
    /// `None`; [`Ktx2::is_video`](super::Ktx2::is_video) is still true, as in C++.
    AnimDataLength {
        /// Length of the value in bytes.
        len: u32,
    },
    /// S12: `KTXanimData` on a file that is not an array texture (layerCount 0; KTX section 5.8).
    AnimDataNotArray,
    /// S6: the supercompression global data does not start at an 8-byte aligned offset (KTX section 3.12.1).
    SgdNotAligned {
        /// sgdByteOffset.
        offset: u64,
    },
    /// S13: two regions of the file overlap.
    RegionOverlap {
        /// First region.
        a: Region,
        /// Second region.
        b: Region,
    },
    /// S13: bytes after the end of the last region.
    TrailingBytes {
        /// Number of bytes after the last region.
        count: u64,
    },
    /// S16 / Q11: an image descriptor's profile is not `0x100 | first byte of the image data` (the syntax byte). The
    /// C++ ignores the profile (`basisu_transcoder.cpp`).
    ProfileMismatch {
        /// Image index (level-major).
        index: u32,
        /// The descriptor's profile field.
        profile: u32,
        /// The image data's first byte (the XUASTC syntax).
        syntax: u8,
    },
    /// S14 / Q7 (codec layer, from [`Ktx2::check_stream_header`](super::Ktx2::check_stream_header)): the DFD transfer
    /// function and the image's XUASTC stream header disagree on sRGB. The decoder uses the stream's bit, like the C++.
    StreamSrgbMismatch {
        /// Image index (level-major).
        index: u32,
        /// The DFD says sRGB (transfer function 2).
        dfd_srgb: bool,
        /// The stream header's sRGB decode-profile bit.
        stream_srgb: bool,
    },
    /// S14 / Q7 (codec layer): the DFD alpha hint (channel id 0 RGBA/RRRG) and the stream header's has-alpha flag
    /// disagree. The decoder uses the stream's flag, like the C++.
    StreamAlphaMismatch {
        /// Image index (level-major).
        index: u32,
        /// The DFD alpha hint ([`Ktx2::has_alpha`](super::Ktx2::has_alpha)).
        dfd_alpha: bool,
        /// The stream header's has-alpha flag.
        stream_has_alpha: bool,
    },
}

impl fmt::Display for Warning {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::SchemeModelMismatch { scheme } => {
                write!(f, "supercompressionScheme {scheme} with the XUASTC LDR colour model (decoded as XUASTC LDR)")
            }
            Self::DfdUnusualValue { field, value } => write!(f, "DFD {field} has the unusual value {value}"),
            Self::DfdTwoSamples => f.write_str("60-byte (two-sample) DFD; sample 1 is ignored"),
            Self::KvdKeyOrder { index } => write!(f, "key {index} is not sorted after the previous key"),
            Self::KvdKeyNotUtf8 { index } => write!(f, "key {index} is not valid UTF-8"),
            Self::UnusualDeblockFilterId { value_len, index } => {
                write!(f, "unusual DeblockFilterID value ({value_len} bytes), deblocking filter index {index}")
            }
            Self::AnimDataLength { len } => write!(f, "KTXanimData value is {len} bytes, expected 12"),
            Self::AnimDataNotArray => f.write_str("KTXanimData on a texture that is not an array (layerCount 0)"),
            Self::SgdNotAligned { offset } => write!(f, "sgdByteOffset {offset} is not 8-byte aligned"),
            Self::RegionOverlap { a, b } => write!(f, "{a} overlaps {b}"),
            Self::TrailingBytes { count } => write!(f, "{count} bytes after the last region of the file"),
            Self::StreamSrgbMismatch { index, dfd_srgb, stream_srgb } => write!(
                f,
                "image {index}: DFD says sRGB {dfd_srgb}, the stream header says sRGB {stream_srgb} (the stream wins)"
            ),
            Self::StreamAlphaMismatch { index, dfd_alpha, stream_has_alpha } => write!(
                f,
                "image {index}: DFD says alpha {dfd_alpha}, the stream header says alpha {stream_has_alpha} (the stream wins)"
            ),
            Self::ProfileMismatch { index, profile, syntax } => write!(
                f,
                "image {index}: profile 0x{profile:X} is not 0x100 | syntax byte 0x{syntax:02X} (codec variant {})",
                profile >> 8
            ),
        }
    }
}
