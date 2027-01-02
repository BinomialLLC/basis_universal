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

//! The XUASTC LDR level decoder's error type: one variant per C++ rejection class (R1-R49), plus the few Rust-only
//! rejections (each documented as such).
//!
//! The C++ decoder only returns `false`; every variant names the check it mirrors (`transcoder/basisu_transcoder.cpp`,
//! `transcoder/basisu_transcoder_internal.h`). Block positions are block coordinates
//! in the level (`bx`, `by`).

use super::arith::ArithError;
use super::dct::DctError;
use super::zstd::ZstdError;
use crate::ErrorKind;
use crate::astc_helpers::AstcError;
use core::fmt;

/// Why a XUASTC LDR level could not be decoded.
#[derive(Debug, Clone, PartialEq, Eq)]
#[non_exhaustive]
pub enum XuastcError {
    /// R1: the level data is empty (`basisu_transcoder.cpp`).
    Empty,
    /// R2: the syntax byte is not 0..=5 (`basisu_transcoder.cpp`).
    InvalidSyntax {
        /// The syntax byte.
        syntax: u8,
    },
    /// R4: stripe flags with unknown bits, or primed models requested for a non-arith blob (`basisu_transcoder.cpp`). Only reachable
    /// through the row-range API.
    InvalidStripeFlags {
        /// The flags.
        flags: u32,
    },
    /// R5 / R42: an arith section shorter than 5 bytes (`basisu_transcoder.cpp`), or the range decoder refused it.
    ArithDataTooSmall,
    /// R6: the level header marker is not 1 (`basisu_transcoder.cpp`).
    BadHeaderMarker {
        /// The 5-bit value read.
        marker: u32,
    },
    /// R7: block size index >= 14 (`basisu_transcoder.cpp`).
    InvalidBlockSizeIndex {
        /// The index read.
        index: u32,
    },
    /// R8 / R41: image width or height 0 in a level header (arith or full Zstd).
    InvalidDimensions {
        /// Width.
        width: u32,
        /// Height.
        height: u32,
    },
    /// R9: DCT on with a quality field of 0 or > 200 (`basisu_transcoder.cpp`).
    InvalidDctQuality {
        /// The 8-bit field.
        int_q: u32,
    },
    /// R10: the block row range is empty or starts below the image (`basisu_transcoder.cpp`).
    InvalidRowRange,
    /// R11: the level's block size or block counts disagree with the KTX2 image (`basisu_transcoder.cpp`).
    Ktx2Mismatch {
        /// Stream block width x height.
        stream_block: (u32, u32),
        /// KTX2 block width x height.
        ktx2_block: (u32, u32),
        /// Stream blocks x, y.
        stream_blocks: (u32, u32),
        /// KTX2 blocks x, y.
        ktx2_blocks: (u32, u32),
    },
    /// R12: model priming failed (`basisu_transcoder.cpp`).
    Priming(ArithError),
    /// R13: a RUN command at the stripe's first block (`basisu_transcoder.cpp`).
    RunAtStripeStart {
        /// Block x.
        bx: u32,
        /// Block y.
        by: u32,
    },
    /// R14: arith RUN length 0 (gamma prefix > 16, `basisu_transcoder.cpp`).
    RunLengthZero {
        /// Block x.
        bx: u32,
        /// Block y.
        by: u32,
    },
    /// R15: a run longer than the blocks left in the row (`basisu_transcoder.cpp`).
    RunTooLong {
        /// Block x.
        bx: u32,
        /// Block y.
        by: u32,
        /// Run length.
        len: u32,
    },
    /// R16: a REUSE / config-reuse neighbour outside the stripe or image (`basisu_transcoder.cpp`).
    ReuseNeighborUnavailable {
        /// Block x.
        bx: u32,
        /// Block y.
        by: u32,
    },
    /// R17: a REUSE / config-reuse neighbour is a solid block (`basisu_transcoder.cpp`).
    ReuseNeighborSolid {
        /// Block x.
        bx: u32,
        /// Block y.
        by: u32,
    },
    /// R18: the submode index is not below the group size (incl. an empty group, `basisu_transcoder.cpp`).
    InvalidSubmode {
        /// Block x.
        bx: u32,
        /// Block y.
        by: u32,
    },
    /// R19: the trial mode index is not below the number of trial modes (`basisu_transcoder.cpp`, ...).
    InvalidTrialMode {
        /// Block x.
        bx: u32,
        /// Block y.
        by: u32,
        /// The index (a missed TM hash slot reads as `u32::MAX`).
        tm_index: u32,
    },
    /// R20: a partition hash hit on an empty slot (arith, `basisu_transcoder.cpp`).
    PartHashEmpty {
        /// Block x.
        bx: u32,
        /// Block y.
        by: u32,
    },
    /// R21: the unique partition pattern index is not below the total (`basisu_transcoder.cpp`).
    InvalidPartitionPattern {
        /// Block x.
        bx: u32,
        /// Block y.
        by: u32,
    },
    /// R22: full Zstd endpoint reuse index >= 32 (`basisu_transcoder.cpp`).
    InvalidEndpointReuseIndex {
        /// Block x.
        bx: u32,
        /// Block y.
        by: u32,
    },
    /// R23: the endpoint DPCM predictor block is outside the stripe or image (`basisu_transcoder.cpp`).
    EndpointReuseOutside {
        /// Block x.
        bx: u32,
        /// Block y.
        by: u32,
    },
    /// R24: the endpoint DPCM predictor block is solid (`basisu_transcoder.cpp`).
    EndpointReuseSolid {
        /// Block x.
        bx: u32,
        /// Block y.
        by: u32,
    },
    /// R25: `convert_endpoints_across_cems` failed (`basisu_transcoder.cpp`; unreachable with decoded predictors).
    EndpointPrediction {
        /// Block x.
        bx: u32,
        /// Block y.
        by: u32,
    },
    /// R26: a DCT zero run reaches or passes the last coefficient (`basisu_transcoder.cpp`).
    DctRunOverflow {
        /// Block x.
        bx: u32,
        /// Block y.
        by: u32,
    },
    /// R27: the DCT reconstruction failed (internal checks, `basisu_transcoder.cpp`).
    Dct {
        /// Block x.
        bx: u32,
        /// Block y.
        by: u32,
        /// Why.
        err: DctError,
    },
    /// R28: invalid mode (unreachable from a 6-symbol model, `basisu_transcoder.cpp`).
    InvalidMode {
        /// Block x.
        bx: u32,
        /// Block y.
        by: u32,
    },
    /// R29: a side stream was read past its end (checked per block row, `basisu_transcoder.cpp`).
    SideStreamOverrun {
        /// The block row.
        by: u32,
    },
    /// R30: the final sync marker is not 0xAF (`basisu_transcoder.cpp`).
    FinalSyncMismatch {
        /// The 8-bit value read.
        value: u32,
    },
    /// R31: a full Zstd mode stream was not consumed exactly (`basisu_transcoder.cpp`).
    ModeStreamNotConsumed,
    /// R32: a stripe did not consume its spans (or `raw_bits`) exactly (`basisu_transcoder.cpp`).
    SpansNotConsumed {
        /// The stripe.
        stripe: u32,
    },
    /// R33: a legacy hybrid blob's header is too short, its arith length < 5, or its sections overrun the level
    /// (`basisu_transcoder.cpp`).
    LegacyHybridLayout,
    /// R34: a legacy full Zstd blob's header is too short, `raw_bits` or mode length is 0, or its sections overrun the
    /// level (`basisu_transcoder.cpp`).
    LegacyZstdLayout,
    /// R35 / R36 / R46: a Zstd side section failed to decompress or decompressed past the level's size budget
    /// (`ruzstd` decides what is valid Zstd; on corrupt data the verdict can differ from C zstd).
    Zstd {
        /// The side section index (profile order).
        side: u32,
        /// Why.
        err: ZstdError,
    },
    /// R37: a striped container that is too short, has a bad magic (incl. the obsolete 0x53), bad flags, or a bad
    /// stripe count (`basisu_transcoder.cpp`).
    StripedHeader,
    /// R38: a striped container's tables are cut short, its compact stripe size is invalid, or a stripe has size or
    /// row count 0 (`basisu_transcoder.cpp`).
    StripedTables,
    /// R39: a syntax 5 varint is longer than 5 bytes, runs past the data, exceeds `u32::MAX` or is not minimal
    /// (`basisu_transcoder.cpp`).
    StripedVarint,
    /// R40: the stripes and side sections do not exactly fill the data after the tables (`basisu_transcoder.cpp`).
    StripedSizeMismatch,
    /// R41 / R42: a stripe's primary section is too short, or a syntax 3 stripe's syntax byte is not 0
    /// (`basisu_transcoder.cpp`).
    StripeSection {
        /// The stripe.
        stripe: u32,
    },
    /// R43: a stripe's level header differs from stripe 0's (`basisu_transcoder.cpp`).
    StripeHeaderMismatch {
        /// The stripe.
        stripe: u32,
    },
    /// R44: the stripe row counts do not sum to the block rows, or break the seam rule (`basisu_transcoder.cpp`).
    StripeRows,
    /// R45: a side stream start offset decreases or passes the decompressed size, or a side size exceeds `INT32_MAX`
    /// (`basisu_transcoder.cpp`).
    StripedSideOffsets {
        /// The side section.
        side: u32,
    },
    /// Reserved (currently unused): out-of-range trit / quint digit in a full Zstd raw endpoint (`decode_values`).
    /// Full Zstd endpoint decoding currently validates every decoded ISE value against its range's level count.
    InvalidBiseDigit {
        /// Block x.
        bx: u32,
        /// Block y.
        by: u32,
    },
    /// R48: the ASTC packer failed on a decoded block (TC ~52084), or another block conversion failed.
    Pack {
        /// Block x.
        bx: u32,
        /// Block y.
        by: u32,
        /// Why.
        err: AstcError,
    },
    /// Memory for the output or the side streams could not be reserved (C++: `try_resize` failure).
    OutOfMemory,
    /// The level header claims more blocks than the caller's budget (`max_blocks` of [`super::PreparedLevel::new`]),
    /// checked before any side stream is decompressed or output allocated. Not a check the C++ makes (a Rust-only denial-of-service guard; the
    /// default budget accepts every level a valid KTX2 file can hold).
    TooManyBlocks {
        /// Blocks the header claims.
        blocks: u64,
        /// The budget.
        max_blocks: u64,
    },
    /// The caller passed invalid arguments (API misuse, not data).
    InvalidArgument(&'static str),
    /// An internal invariant failed (a decoder bug; never expected).
    Internal(&'static str),
}

impl fmt::Display for XuastcError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::Empty => write!(f, "XUASTC LDR: empty level data"),
            Self::InvalidSyntax { syntax } => write!(f, "XUASTC LDR: invalid syntax byte {syntax}"),
            Self::InvalidStripeFlags { flags } => write!(f, "XUASTC LDR: invalid stripe flags 0x{flags:X}"),
            Self::ArithDataTooSmall => write!(f, "XUASTC LDR: arith section too small"),
            Self::BadHeaderMarker { marker } => write!(f, "XUASTC LDR: bad level header marker {marker}"),
            Self::InvalidBlockSizeIndex { index } => write!(f, "XUASTC LDR: invalid block size index {index}"),
            Self::InvalidDimensions { width, height } => {
                write!(f, "XUASTC LDR: invalid image dimensions {width}x{height}")
            }
            Self::InvalidDctQuality { int_q } => write!(f, "XUASTC LDR: invalid DCT quality field {int_q}"),
            Self::InvalidRowRange => write!(f, "XUASTC LDR: invalid block row range"),
            Self::Ktx2Mismatch { stream_block, ktx2_block, stream_blocks, ktx2_blocks } => write!(
                f,
                "XUASTC LDR: stream block size {}x{} / blocks {}x{} differ from the KTX2 image's {}x{} / {}x{}",
                stream_block.0,
                stream_block.1,
                stream_blocks.0,
                stream_blocks.1,
                ktx2_block.0,
                ktx2_block.1,
                ktx2_blocks.0,
                ktx2_blocks.1
            ),
            Self::Priming(e) => write!(f, "XUASTC LDR: model priming failed: {e}"),
            Self::RunAtStripeStart { bx, by } => write!(f, "XUASTC LDR: run at the stripe start ({bx}, {by})"),
            Self::RunLengthZero { bx, by } => write!(f, "XUASTC LDR: invalid run length at ({bx}, {by})"),
            Self::RunTooLong { bx, by, len } => write!(f, "XUASTC LDR: run of {len} too long at ({bx}, {by})"),
            Self::ReuseNeighborUnavailable { bx, by } => {
                write!(f, "XUASTC LDR: reuse neighbour unavailable at ({bx}, {by})")
            }
            Self::ReuseNeighborSolid { bx, by } => write!(f, "XUASTC LDR: reuse neighbour is solid at ({bx}, {by})"),
            Self::InvalidSubmode { bx, by } => write!(f, "XUASTC LDR: invalid submode at ({bx}, {by})"),
            Self::InvalidTrialMode { bx, by, tm_index } => {
                write!(f, "XUASTC LDR: invalid trial mode {tm_index} at ({bx}, {by})")
            }
            Self::PartHashEmpty { bx, by } => write!(f, "XUASTC LDR: empty partition hash slot at ({bx}, {by})"),
            Self::InvalidPartitionPattern { bx, by } => {
                write!(f, "XUASTC LDR: invalid partition pattern at ({bx}, {by})")
            }
            Self::InvalidEndpointReuseIndex { bx, by } => {
                write!(f, "XUASTC LDR: invalid endpoint reuse index at ({bx}, {by})")
            }
            Self::EndpointReuseOutside { bx, by } => {
                write!(f, "XUASTC LDR: endpoint predictor outside the stripe at ({bx}, {by})")
            }
            Self::EndpointReuseSolid { bx, by } => write!(f, "XUASTC LDR: endpoint predictor is solid at ({bx}, {by})"),
            Self::EndpointPrediction { bx, by } => write!(f, "XUASTC LDR: endpoint prediction failed at ({bx}, {by})"),
            Self::DctRunOverflow { bx, by } => write!(f, "XUASTC LDR: DCT run overflow at ({bx}, {by})"),
            Self::Dct { bx, by, err } => write!(f, "XUASTC LDR: DCT reconstruction failed at ({bx}, {by}): {err}"),
            Self::InvalidMode { bx, by } => write!(f, "XUASTC LDR: invalid mode at ({bx}, {by})"),
            Self::SideStreamOverrun { by } => write!(f, "XUASTC LDR: side stream overrun in block row {by}"),
            Self::FinalSyncMismatch { value } => write!(f, "XUASTC LDR: final sync marker 0x{value:X} != 0xAF"),
            Self::ModeStreamNotConsumed => write!(f, "XUASTC LDR: mode stream not fully consumed"),
            Self::SpansNotConsumed { stripe } => write!(f, "XUASTC LDR: stripe {stripe} did not consume its streams"),
            Self::LegacyHybridLayout => write!(f, "XUASTC LDR: invalid legacy hybrid layout"),
            Self::LegacyZstdLayout => write!(f, "XUASTC LDR: invalid legacy full Zstd layout"),
            Self::Zstd { side, err } => write!(f, "XUASTC LDR: Zstd side section {side}: {err}"),
            Self::StripedHeader => write!(f, "XUASTC LDR: invalid striped container header"),
            Self::StripedTables => write!(f, "XUASTC LDR: invalid striped container tables"),
            Self::StripedVarint => write!(f, "XUASTC LDR: invalid striped container varint"),
            Self::StripedSizeMismatch => write!(f, "XUASTC LDR: striped container sizes do not fill the data"),
            Self::StripeSection { stripe } => write!(f, "XUASTC LDR: invalid stripe {stripe} section"),
            Self::StripeHeaderMismatch { stripe } => write!(f, "XUASTC LDR: stripe {stripe} level header mismatch"),
            Self::StripeRows => write!(f, "XUASTC LDR: invalid stripe row counts"),
            Self::StripedSideOffsets { side } => write!(f, "XUASTC LDR: invalid side stream {side} offsets"),
            Self::InvalidBiseDigit { bx, by } => write!(f, "XUASTC LDR: invalid raw endpoint digit at ({bx}, {by})"),
            Self::Pack { bx, by, err } => write!(f, "XUASTC LDR: block ({bx}, {by}) conversion failed: {err}"),
            Self::OutOfMemory => write!(f, "XUASTC LDR: out of memory"),
            Self::TooManyBlocks { blocks, max_blocks } => {
                write!(f, "XUASTC LDR: level claims {blocks} blocks, over the budget of {max_blocks}")
            }
            Self::InvalidArgument(s) => write!(f, "XUASTC LDR: invalid argument: {s}"),
            Self::Internal(s) => write!(f, "XUASTC LDR: internal error: {s}"),
        }
    }
}

impl std::error::Error for XuastcError {}

impl XuastcError {
    /// The error's category ([`ErrorKind`]): [`ErrorKind::LimitExceeded`] for [`XuastcError::TooManyBlocks`] and Zstd
    /// sections over their size bound ([`XuastcError::Zstd`] takes its Zstd error's kind),
    /// [`ErrorKind::OutOfMemory`], [`ErrorKind::InvalidArgument`], [`ErrorKind::Internal`] for the variants of those
    /// names, else [`ErrorKind::CorruptData`] (the stream is rejected, incl. a stream that disagrees with its KTX2
    /// container, [`XuastcError::Ktx2Mismatch`]).
    #[must_use]
    pub fn kind(&self) -> ErrorKind {
        match self {
            Self::Zstd { err, .. } => err.kind(),
            Self::TooManyBlocks { .. } => ErrorKind::LimitExceeded,
            Self::OutOfMemory => ErrorKind::OutOfMemory,
            Self::InvalidArgument(_) => ErrorKind::InvalidArgument,
            Self::Internal(_) => ErrorKind::Internal,
            _ => ErrorKind::CorruptData,
        }
    }

    /// A short stable name of the variant (for histograms and cross-check reports).
    #[must_use]
    pub fn name(&self) -> &'static str {
        match self {
            Self::Empty => "Empty",
            Self::InvalidSyntax { .. } => "InvalidSyntax",
            Self::InvalidStripeFlags { .. } => "InvalidStripeFlags",
            Self::ArithDataTooSmall => "ArithDataTooSmall",
            Self::BadHeaderMarker { .. } => "BadHeaderMarker",
            Self::InvalidBlockSizeIndex { .. } => "InvalidBlockSizeIndex",
            Self::InvalidDimensions { .. } => "InvalidDimensions",
            Self::InvalidDctQuality { .. } => "InvalidDctQuality",
            Self::InvalidRowRange => "InvalidRowRange",
            Self::Ktx2Mismatch { .. } => "Ktx2Mismatch",
            Self::Priming(_) => "Priming",
            Self::RunAtStripeStart { .. } => "RunAtStripeStart",
            Self::RunLengthZero { .. } => "RunLengthZero",
            Self::RunTooLong { .. } => "RunTooLong",
            Self::ReuseNeighborUnavailable { .. } => "ReuseNeighborUnavailable",
            Self::ReuseNeighborSolid { .. } => "ReuseNeighborSolid",
            Self::InvalidSubmode { .. } => "InvalidSubmode",
            Self::InvalidTrialMode { .. } => "InvalidTrialMode",
            Self::PartHashEmpty { .. } => "PartHashEmpty",
            Self::InvalidPartitionPattern { .. } => "InvalidPartitionPattern",
            Self::InvalidEndpointReuseIndex { .. } => "InvalidEndpointReuseIndex",
            Self::EndpointReuseOutside { .. } => "EndpointReuseOutside",
            Self::EndpointReuseSolid { .. } => "EndpointReuseSolid",
            Self::EndpointPrediction { .. } => "EndpointPrediction",
            Self::DctRunOverflow { .. } => "DctRunOverflow",
            Self::Dct { .. } => "Dct",
            Self::InvalidMode { .. } => "InvalidMode",
            Self::SideStreamOverrun { .. } => "SideStreamOverrun",
            Self::FinalSyncMismatch { .. } => "FinalSyncMismatch",
            Self::ModeStreamNotConsumed => "ModeStreamNotConsumed",
            Self::SpansNotConsumed { .. } => "SpansNotConsumed",
            Self::LegacyHybridLayout => "LegacyHybridLayout",
            Self::LegacyZstdLayout => "LegacyZstdLayout",
            Self::Zstd { .. } => "Zstd",
            Self::StripedHeader => "StripedHeader",
            Self::StripedTables => "StripedTables",
            Self::StripedVarint => "StripedVarint",
            Self::StripedSizeMismatch => "StripedSizeMismatch",
            Self::StripeSection { .. } => "StripeSection",
            Self::StripeHeaderMismatch { .. } => "StripeHeaderMismatch",
            Self::StripeRows => "StripeRows",
            Self::StripedSideOffsets { .. } => "StripedSideOffsets",
            Self::InvalidBiseDigit { .. } => "InvalidBiseDigit",
            Self::Pack { .. } => "Pack",
            Self::OutOfMemory => "OutOfMemory",
            Self::TooManyBlocks { .. } => "TooManyBlocks",
            Self::InvalidArgument(_) => "InvalidArgument",
            Self::Internal(_) => "Internal",
        }
    }
}
