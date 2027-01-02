// level.rs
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

//! Whole-level XUASTC LDR decoding: the syntax dispatch (0 full arith, 1 hybrid, 2 full Zstd, 3/4/5 their striped
//! containers), the legacy blob locators, the striped container validator, the Zstd side streams, and the stripe
//! driver (serial, or one thread per stripe with identical output).
//!
//! C++: `astc_ldr_t::xuastc_ldr_decompress_image` (`basisu_transcoder.cpp`), `xuastc_ldr_decompress_image_allow_parallel`
//! (`basisu_transcoder.cpp`), `xuastc_ldr_decompress_block_rows_checked` , `xuastc_ldr_locate_legacy_hybrid_sections`
//! (`basisu_transcoder.cpp`), `xuastc_ldr_locate_legacy_full_zstd_sections` , `xuastc_ldr_open_hybrid_side_sections`
//! (`basisu_transcoder.cpp`), `xuastc_ldr_open_full_zstd_side_sections` , `xuastc_ldr_validate_striped_container`
//! (`basisu_transcoder.cpp`), `xuastc_ldr_decompress_striped_image` .
//!
//! Every container check, every stripe's level header and the Zstd side streams are validated / decompressed before
//! any block is decoded, like the C++ (`basisu_transcoder.cpp`). The API returns a `Result` and never partial output, so the
//! accept/reject set is the C++'s whatever the order of the checks.

use super::arith::{ARITH_MIN_EXPECTED_DATA_BUF_SIZE, ArithDec};
use super::bits::BitwiseDecoder;
use super::block_dec::{
    BlockMeta, BlockSink, FULL_ZSTD_NUM_SIDE, HYBRID_NUM_SIDE, LevelHeader, RowArgs, decode_arith_level_header,
    decode_arith_rows, decode_full_zstd_level_header, decode_full_zstd_rows,
};
use super::error::XuastcError;
use super::zstd::{ZstdError, zstd_declared_size, zstd_decompress};
use crate::astc_helpers::LogAstcBlock;
use std::sync::atomic::AtomicBool;

/// Syntax byte: legacy full arith blob.
pub const SYNTAX_FULL_ARITH: u8 = 0;
/// Syntax byte: legacy hybrid (arith + Zstd side streams) blob.
pub const SYNTAX_HYBRID: u8 = 1;
/// Syntax byte: legacy full Zstd blob.
pub const SYNTAX_FULL_ZSTD: u8 = 2;
/// Syntax byte: striped arith container (`XUASTC_LDR_STRIPED_ARITH_SYNTAX`).
pub const SYNTAX_STRIPED_ARITH: u8 = 3;
/// Syntax byte: striped hybrid container.
pub const SYNTAX_STRIPED_HYBRID: u8 = 4;
/// Syntax byte: striped full Zstd container.
pub const SYNTAX_STRIPED_ZSTD: u8 = 5;
/// `XUASTC_LDR_STRIPES_MAGIC` (`basisu_transcoder_internal.h`).
pub const STRIPES_MAGIC: u8 = 0x54;
/// `XUASTC_LDR_STRIPES_MAGIC_OLD_DEV` (`basisu_transcoder_internal.h`): rejected.
pub const STRIPES_MAGIC_OLD_DEV: u8 = 0x53;
/// `XUASTC_LDR_MAX_STRIPES` (`basisu_transcoder_internal.h`).
pub const MAX_STRIPES: u32 = 16;
/// `XUASTC_LDR_STRIPES_FLAG_PRIMED_MODELS` (`basisu_transcoder_internal.h`).
pub const STRIPES_FLAG_PRIMED_MODELS: u32 = 1;

/// `sizeof(xuastc_ldr_arith_header)` (`basisu_transcoder_internal.h`).
const LEGACY_HYBRID_HEADER_SIZE: usize = 45;
/// `sizeof(xuastc_ldr_full_zstd_header)` (`basisu_transcoder_internal.h`).
const LEGACY_ZSTD_HEADER_SIZE: usize = 85;
/// Largest decompressed size of one side section: `INT32_MAX` (`basisu_transcoder.cpp`).
const MAX_SECTION_SIZE: u64 = 0x7FFF_FFFF;
/// Largest Zstd side section we decompress: [`MAX_SECTION_SIZE`], on 32-bit targets `isize::MAX / 8` (256 MiB - 1) so
/// the buffers fit the address space.
const MAX_ZSTD_SECTION_OUTPUT: u64 = if usize::BITS < 64 { (isize::MAX as u64) / 8 } else { MAX_SECTION_SIZE };
/// Full Zstd profile (syntax 2 and 5): maximum decompressed bytes per block, summed over the Zstd
/// side sections (`basisu_transcoder.cpp`).
const MAX_FULL_ZSTD_BYTES_PER_BLOCK: u32 = 1024;
/// Hybrid profile (syntax 1 and 4): maximum decompressed bytes per block, summed over the Zstd side
/// sections (`basisu_transcoder.cpp`).
const MAX_HYBRID_SIDE_BYTES_PER_BLOCK: u32 = 576;
/// Hybrid: all sides but the raw sign bits (side 4) are Zstd (`basisu_transcoder.cpp`).
const HYBRID_ZSTD_SIDE_MASK: u32 = ((1 << HYBRID_NUM_SIDE) - 1) & !(1 << 4);
/// Full Zstd: all sides but the raw sign bits (side 14) are Zstd (`basisu_transcoder.cpp`).
const FULL_ZSTD_ZSTD_SIDE_MASK: u32 = ((1 << FULL_ZSTD_NUM_SIDE) - 1) & !(1 << 14);

/// Default block budget (`max_blocks` = `None` in [`super::PreparedLevel::new`]): 2^24 blocks, a 16384 x 16384 level of 4x4 blocks, the
/// largest level a KTX2 file the C++ accepts can hold (`BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION`). Raw level streams
/// can claim up to 65535 x 65535 texels (2^28 4x4 blocks); those need an explicit budget.
pub const DEFAULT_MAX_BLOCKS: u64 = 1 << 24;

/// The checks [`plan`] makes as soon as the level header is known, before any side stream is decompressed.
#[derive(Debug, Clone, Copy)]
pub(super) struct Limits<'e> {
    pub(super) expect: Option<&'e ExpectedLayout>,
    pub(super) max_blocks: u64,
}

impl Limits<'_> {
    /// No expected layout, no budget (the side-stream hash helper, which never decompresses).
    #[cfg(feature = "xcheck-internals")]
    const NONE: Limits<'static> = Limits { expect: None, max_blocks: u64::MAX };

    pub(super) fn check(&self, header: &LevelHeader) -> Result<(), XuastcError> {
        let (nbx, nby) = (header.num_blocks_x(), header.num_blocks_y());
        if let Some(e) = self.expect {
            if header.block_width != e.block_width
                || header.block_height != e.block_height
                || nbx != e.num_blocks_x
                || nby != e.num_blocks_y
            {
                return Err(XuastcError::Ktx2Mismatch {
                    stream_block: (header.block_width, header.block_height),
                    ktx2_block: (e.block_width, e.block_height),
                    stream_blocks: (nbx, nby),
                    ktx2_blocks: (e.num_blocks_x, e.num_blocks_y),
                });
            }
        }
        let blocks = u64::from(nbx) * u64::from(nby);
        if blocks > self.max_blocks {
            return Err(XuastcError::TooManyBlocks { blocks, max_blocks: self.max_blocks });
        }
        Ok(())
    }
}

/// What the caller expects the level to be (the KTX2 image's block size and block counts). C++: the transcoder's
/// init callback check (`basisu_transcoder.cpp`), which compares the block COUNTS, not the exact dimensions.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ExpectedLayout {
    /// Block width.
    pub block_width: u32,
    /// Block height.
    pub block_height: u32,
    /// Blocks per row.
    pub num_blocks_x: u32,
    /// Block rows.
    pub num_blocks_y: u32,
}

/// The level's container facts and header.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct LevelInfo {
    /// The syntax byte (0..=5).
    pub syntax: u8,
    /// Stripes (1 for a legacy blob or a compact 1-stripe container).
    pub num_stripes: u32,
    /// The container flags (`STRIPES_FLAG_PRIMED_MODELS`), 0 for legacy blobs and syntax 5.
    pub stripe_flags: u32,
    /// The level header (every stripe's is identical).
    pub header: LevelHeader,
    /// Blocks per row.
    pub num_blocks_x: u32,
    /// Block rows.
    pub num_blocks_y: u32,
}

impl LevelInfo {
    /// The stripes' range-coder models start from the primed state ([`STRIPES_FLAG_PRIMED_MODELS`] in
    /// [`Self::stripe_flags`]).
    #[must_use]
    pub fn primed_models(&self) -> bool {
        self.stripe_flags & STRIPES_FLAG_PRIMED_MODELS != 0
    }
}

/// A decoded level: one logical block (and its [`BlockMeta`]) per block, row-major.
#[derive(Debug, Clone)]
pub struct DecodedLevel {
    /// Container facts and header.
    pub info: LevelInfo,
    /// `num_blocks_x * num_blocks_y` logical blocks, row-major.
    pub blocks: Vec<LogAstcBlock>,
    /// How each block was coded (same order).
    pub meta: Vec<BlockMeta>,
}

/// One stripe's primary section and row range.
#[derive(Debug, Clone, Copy)]
pub(super) struct StripePlan<'a> {
    /// Arith section (syntax 0, 1, 3, 4) or `raw_bits` section (2, 5).
    primary: &'a [u8],
    first_row: u32,
    num_rows: u32,
}

/// A level, validated and ready to decode.
pub(super) struct Plan<'a> {
    syntax: u8,
    flags: u32,
    header: LevelHeader,
    pub(super) stripes: Vec<StripePlan<'a>>,
    /// Hybrid (9) / full Zstd (19) side streams: decompressed (the raw sign section as is); empty for full arith.
    sides: Vec<SideStream<'a>>,
    /// `side_ofs[i][k]`: stripe i's start in side stream k (`num_stripes + 1` rows; last row = the stream size).
    side_ofs: Vec<Vec<usize>>,
    /// Stripes must consume their side spans exactly (striped containers).
    exact: bool,
}

/// A side stream: owned decompressed bytes, or a raw section borrowed from the level.
enum SideStream<'a> {
    Owned(Vec<u8>),
    Raw(&'a [u8]),
}

impl SideStream<'_> {
    fn bytes(&self) -> &[u8] {
        match self {
            Self::Owned(v) => v,
            Self::Raw(r) => r,
        }
    }
}

fn u32_at(d: &[u8], o: usize) -> Option<u32> {
    Some(u32::from_le_bytes(d.get(o..o.checked_add(4)?)?.try_into().ok()?))
}

fn u16_at(d: &[u8], o: usize) -> Option<u32> {
    Some(u32::from(u16::from_le_bytes(d.get(o..o.checked_add(2)?)?.try_into().ok()?)))
}

/// `v[i]` or an internal error (indices in the striped validator are bounded by construction).
fn ix<T>(v: &[T], i: usize) -> Result<&T, XuastcError> {
    v.get(i).ok_or(XuastcError::Internal("striped index"))
}

/// `v[i]` mutably, or an internal error.
fn ixm<T>(v: &mut [T], i: usize) -> Result<&mut T, XuastcError> {
    v.get_mut(i).ok_or(XuastcError::Internal("striped index"))
}

/// Reads the level header of an arith section (for the size bound and the plan), like the C++ helpers do with their
/// own decoder (`basisu_transcoder.cpp`).
fn peek_arith_header(arith: &[u8]) -> Result<LevelHeader, XuastcError> {
    if arith.len() < ARITH_MIN_EXPECTED_DATA_BUF_SIZE {
        return Err(XuastcError::ArithDataTooSmall);
    }
    let mut dec = ArithDec::init(arith).map_err(|_| XuastcError::ArithDataTooSmall)?;
    decode_arith_level_header(&mut dec)
}

fn peek_zstd_header(raw_bits: &[u8]) -> Result<LevelHeader, XuastcError> {
    decode_full_zstd_level_header(&mut BitwiseDecoder::new(raw_bits))
}

/// Splits `data` at `pos` into consecutive sections of the given lengths (already checked to fit).
fn sections<'a>(data: &'a [u8], mut pos: usize, lens: &[u32]) -> Result<Vec<&'a [u8]>, XuastcError> {
    let mut out = Vec::with_capacity(lens.len());
    for &l in lens {
        let end = pos.checked_add(l as usize).ok_or(XuastcError::Internal("section"))?;
        out.push(data.get(pos..end).ok_or(XuastcError::Internal("section"))?);
        pos = end;
    }
    Ok(out)
}

/// Decompressed-size budget of a level's Zstd sides (`basisu_transcoder.cpp`): `num_blocks *
/// per_block` summed over the sides, at most `INT32_MAX` on 32-bit hosts.
fn side_budget(num_blocks: u64, per_block: u32) -> u64 {
    let budget = num_blocks.saturating_mul(u64::from(per_block));
    if usize::BITS < 64 { budget.min(MAX_SECTION_SIZE) } else { budget }
}

/// Decompresses one Zstd side within `budget` bytes (also capped at [`MAX_ZSTD_SECTION_OUTPUT`]).
fn decompress_side(side: usize, src: &[u8], budget: u64) -> Result<Vec<u8>, XuastcError> {
    let cap = usize::try_from(budget.min(MAX_ZSTD_SECTION_OUTPUT)).unwrap_or(usize::MAX);
    #[allow(clippy::cast_possible_truncation)] // side < 19
    zstd_decompress(src, cap).map_err(|err| XuastcError::Zstd { side: side as u32, err })
}

/// Before anything is decompressed: the content sizes the Zstd sides' first frames
/// declare (parsed per RFC 8878 §3.1.1 / §3.1.2, matching C++ `ZSTD_getFrameContentSize()`), summed, must fit the
/// level's budget ([`side_budget`]) and per-section cap ([`MAX_ZSTD_SECTION_OUTPUT`]); a side whose first frame has no
/// declared size or an invalid header fails here. Raw sides and empty sides are skipped.
///
/// C++: `xuastc_ldr_check_side_content_sizes` (`basisu_transcoder.cpp`).
fn check_declared_sizes(raw: &[&[u8]], mask: u32, budget: u64) -> Result<(), XuastcError> {
    let mut total = 0u64;
    for (k, &s) in raw.iter().enumerate() {
        if (mask >> k) & 1 == 0 || s.is_empty() {
            continue;
        }
        #[allow(clippy::cast_possible_truncation)] // side < 19
        let side = k as u32;
        let declared = zstd_declared_size(s).map_err(|err| XuastcError::Zstd { side, err })?;
        if declared > MAX_ZSTD_SECTION_OUTPUT {
            let err = ZstdError::DeclaredSizeTooLarge { declared, room: MAX_ZSTD_SECTION_OUTPUT };
            return Err(XuastcError::Zstd { side, err });
        }
        total = total.saturating_add(declared);
        if total > budget {
            let err = ZstdError::DeclaredSizeTooLarge { declared: total, room: budget };
            return Err(XuastcError::Zstd { side, err });
        }
    }
    Ok(())
}

/// Each Zstd side decompressed once within the level's size budget ([`side_budget`], checked first against the
/// declared sizes: [`check_declared_sizes`]); raw sides used in place.
///
/// C++: `xuastc_ldr_open_hybrid_side_sections` (`basisu_transcoder.cpp`) / `xuastc_ldr_open_full_zstd_side_sections` .
fn open_sides<'a>(
    num_blocks: u64,
    per_block: u32,
    raw: &[&'a [u8]],
    mask: u32,
) -> Result<Vec<SideStream<'a>>, XuastcError> {
    let mut budget = side_budget(num_blocks, per_block);
    check_declared_sizes(raw, mask, budget)?;
    let mut out = Vec::with_capacity(raw.len());
    for (k, &s) in raw.iter().enumerate() {
        if (mask >> k) & 1 == 0 {
            out.push(SideStream::Raw(s));
        } else {
            let v = decompress_side(k, s, budget)?;
            budget -= v.len() as u64;
            out.push(SideStream::Owned(v));
        }
    }
    Ok(out)
}

/// Syntax 1: `xuastc_ldr_locate_legacy_hybrid_sections` (`basisu_transcoder.cpp`): the arith section and the 9 side sections.
fn locate_legacy_hybrid(data: &[u8]) -> Result<(&[u8], Vec<&[u8]>), XuastcError> {
    if data.len() < LEGACY_HYBRID_HEADER_SIZE {
        return Err(XuastcError::LegacyHybridLayout);
    }
    let arith_len = u32_at(data, 1).ok_or(XuastcError::LegacyHybridLayout)?;
    if (arith_len as usize) < ARITH_MIN_EXPECTED_DATA_BUF_SIZE {
        return Err(XuastcError::LegacyHybridLayout);
    }
    let mut lens = [0u32; HYBRID_NUM_SIDE];
    for (k, l) in lens.iter_mut().enumerate() {
        *l = u32_at(data, 5 + 4 * k).ok_or(XuastcError::LegacyHybridLayout)?;
    }
    let total: u64 = u64::from(arith_len) + lens.iter().map(|&l| u64::from(l)).sum::<u64>();
    if LEGACY_HYBRID_HEADER_SIZE as u64 + total > data.len() as u64 {
        return Err(XuastcError::LegacyHybridLayout);
    }
    let arith = data
        .get(LEGACY_HYBRID_HEADER_SIZE..LEGACY_HYBRID_HEADER_SIZE + arith_len as usize)
        .ok_or(XuastcError::LegacyHybridLayout)?;
    let raw = sections(data, LEGACY_HYBRID_HEADER_SIZE + arith_len as usize, &lens)?;
    Ok((arith, raw))
}

/// Syntax 1: the locator + the opener.
fn plan_legacy_hybrid<'a>(data: &'a [u8], lim: &Limits<'_>) -> Result<Plan<'a>, XuastcError> {
    let (arith, raw) = locate_legacy_hybrid(data)?;
    let header = peek_arith_header(arith)?;
    lim.check(&header)?;
    let nb = u64::from(header.num_blocks_x()) * u64::from(header.num_blocks_y());
    let sides = open_sides(nb, MAX_HYBRID_SIDE_BYTES_PER_BLOCK, &raw, HYBRID_ZSTD_SIDE_MASK)?;
    Ok(Plan {
        syntax: SYNTAX_HYBRID,
        flags: 0,
        header,
        stripes: vec![StripePlan { primary: arith, first_row: 0, num_rows: u32::MAX }],
        side_ofs: vec![vec![0; HYBRID_NUM_SIDE], sides.iter().map(|s| s.bytes().len()).collect()],
        sides,
        exact: false,
    })
}

/// Syntax 2: `xuastc_ldr_locate_legacy_full_zstd_sections` (`basisu_transcoder.cpp`): `raw_bits` and the 19 side sections.
fn locate_legacy_zstd(data: &[u8]) -> Result<(&[u8], Vec<&[u8]>), XuastcError> {
    if data.len() < LEGACY_ZSTD_HEADER_SIZE {
        return Err(XuastcError::LegacyZstdLayout);
    }
    let raw_len = u32_at(data, 1).ok_or(XuastcError::LegacyZstdLayout)?;
    let mut lens = [0u32; FULL_ZSTD_NUM_SIDE];
    for (k, l) in lens.iter_mut().enumerate() {
        *l = u32_at(data, 5 + 4 * k).ok_or(XuastcError::LegacyZstdLayout)?;
    }
    if raw_len == 0 || lens[0] == 0 {
        return Err(XuastcError::LegacyZstdLayout);
    }
    let total: u64 = u64::from(raw_len) + lens.iter().map(|&l| u64::from(l)).sum::<u64>();
    if (data.len() as u64) < LEGACY_ZSTD_HEADER_SIZE as u64 + total {
        return Err(XuastcError::LegacyZstdLayout);
    }
    let raw_bits = data
        .get(LEGACY_ZSTD_HEADER_SIZE..LEGACY_ZSTD_HEADER_SIZE + raw_len as usize)
        .ok_or(XuastcError::LegacyZstdLayout)?;
    let raw = sections(data, LEGACY_ZSTD_HEADER_SIZE + raw_len as usize, &lens)?;
    Ok((raw_bits, raw))
}

/// Syntax 2: the locator + the opener.
fn plan_legacy_zstd<'a>(data: &'a [u8], lim: &Limits<'_>) -> Result<Plan<'a>, XuastcError> {
    let (raw_bits, raw) = locate_legacy_zstd(data)?;
    let header = peek_zstd_header(raw_bits)?;
    lim.check(&header)?;
    let nb = u64::from(header.num_blocks_x()) * u64::from(header.num_blocks_y());
    let sides = open_sides(nb, MAX_FULL_ZSTD_BYTES_PER_BLOCK, &raw, FULL_ZSTD_ZSTD_SIDE_MASK)?;
    Ok(Plan {
        syntax: SYNTAX_FULL_ZSTD,
        flags: 0,
        header,
        stripes: vec![StripePlan { primary: raw_bits, first_row: 0, num_rows: u32::MAX }],
        side_ofs: vec![vec![0; FULL_ZSTD_NUM_SIDE], sides.iter().map(|s| s.bytes().len()).collect()],
        sides,
        exact: false,
    })
}

/// `xuastc_ldr_stripe_row_granularity` (`basisu_transcoder_internal.h`): 4 for odd block heights, 2 for heights = 2 (mod 4), else 1.
#[must_use]
pub fn stripe_row_granularity(block_height: u32) -> u32 {
    if block_height & 1 != 0 {
        4
    } else if block_height & 2 != 0 {
        2
    } else {
        1
    }
}

/// One stripe table entry while validating.
#[derive(Debug, Clone, Copy, Default)]
struct StripeDesc {
    /// Offset of the primary section (relative to the end of the tables until those are known).
    ofs: usize,
    size: u32,
    first_row: u32,
    rows: u32,
}

/// Syntax 3/4/5: `xuastc_ldr_validate_striped_container` (`basisu_transcoder.cpp`) + the side stream opener and size check
/// (`basisu_transcoder.cpp`).
#[allow(clippy::too_many_lines)]
#[allow(clippy::many_single_char_names)]
fn plan_striped<'a>(data: &'a [u8], decompress: bool, lim: &Limits<'_>) -> Result<Plan<'a>, XuastcError> {
    let n = data.len();
    let (Some(&syntax), Some(&magic), Some(&count)) = (data.first(), data.get(1), data.get(2)) else {
        return Err(XuastcError::StripedHeader);
    };
    if syntax == SYNTAX_STRIPED_ARITH && magic == STRIPES_MAGIC_OLD_DEV {
        return Err(XuastcError::StripedHeader);
    }
    if !(SYNTAX_STRIPED_ARITH..=SYNTAX_STRIPED_ZSTD).contains(&syntax) || magic != STRIPES_MAGIC {
        return Err(XuastcError::StripedHeader);
    }
    // the syntax table (basisu_transcoder.cpp): (num_side, primary prefix, allowed flags, has flags, varint offsets, zstd primary)
    let (num_side, prefix, allowed, has_flags, varint, zstd, zmask): (usize, usize, u32, bool, bool, bool, u32) =
        match syntax {
            SYNTAX_STRIPED_ARITH => (0, 1, STRIPES_FLAG_PRIMED_MODELS, true, false, false, 0),
            SYNTAX_STRIPED_HYBRID => {
                (HYBRID_NUM_SIDE, 0, STRIPES_FLAG_PRIMED_MODELS, true, false, false, HYBRID_ZSTD_SIDE_MASK)
            }
            _ => (FULL_ZSTD_NUM_SIDE, 0, 0, false, true, true, FULL_ZSTD_ZSTD_SIDE_MASK),
        };
    let hdr_size = if has_flags { 4 } else { 3 };
    let flags = if has_flags { u32::from(*data.get(3).ok_or(XuastcError::StripedHeader)?) } else { 0 };
    if flags & !allowed != 0 {
        return Err(XuastcError::StripedHeader);
    }
    let num_stripes = u32::from(count);
    let min_stripes = if flags & STRIPES_FLAG_PRIMED_MODELS != 0 { 1 } else { 2 };
    if num_stripes < min_stripes || num_stripes > MAX_STRIPES {
        return Err(XuastcError::StripedHeader);
    }
    let ns = num_stripes as usize;
    let compact = num_stripes == 1 && flags & STRIPES_FLAG_PRIMED_MODELS != 0;

    let stripe_descs_ofs = hdr_size + 4 * num_side;
    let side_ofs_table_ofs = stripe_descs_ofs + if compact { 0 } else { 6 * ns };
    let mut table_size = side_ofs_table_ofs + if compact || varint { 0 } else { 4 * num_side * (ns - 1) };
    if n < table_size {
        return Err(XuastcError::StripedTables);
    }
    let mut side_len = Vec::with_capacity(num_side);
    for k in 0..num_side {
        side_len.push(u32_at(data, hdr_size + 4 * k).ok_or(XuastcError::StripedTables)?);
    }
    let total_side: u64 = side_len.iter().map(|&l| u64::from(l)).sum();
    let mut sd = vec![StripeDesc::default(); ns];
    let mut total_stripe: u64 = 0;
    let mut total_rows: u32 = 0;
    if compact {
        let after = (n - table_size) as u64;
        let byte_len = after.saturating_sub(total_side);
        let size = u32::try_from(byte_len).ok().filter(|&v| v != 0).ok_or(XuastcError::StripedTables)?;
        ixm(&mut sd, 0)?.size = size;
        total_stripe = byte_len;
    } else {
        for (i, d) in sd.iter_mut().enumerate() {
            let byte_len = u32_at(data, stripe_descs_ofs + 6 * i).ok_or(XuastcError::StripedTables)?;
            let rows = u16_at(data, stripe_descs_ofs + 6 * i + 4).ok_or(XuastcError::StripedTables)?;
            if byte_len == 0 || rows == 0 {
                return Err(XuastcError::StripedTables);
            }
            *d = StripeDesc {
                ofs: usize::try_from(total_stripe).map_err(|_| XuastcError::StripedTables)?,
                size: byte_len,
                first_row: total_rows,
                rows,
            };
            total_stripe += u64::from(byte_len);
            total_rows += rows; // <= 16 * 65535
        }
    }
    // side_ofs[i][k]: stripe i's start in decompressed side stream k (syntax 5: first each stripe's byte count).
    let mut side_ofs: Vec<[u64; FULL_ZSTD_NUM_SIDE]> = vec![[0; FULL_ZSTD_NUM_SIDE]; ns + 1];
    if varint {
        for i in 0..ns - 1 {
            for (k, &len) in side_len.iter().enumerate() {
                if len == 0 {
                    continue;
                }
                let mut count: u64 = 0;
                let mut nb = 0u32;
                let mut c: u8;
                loop {
                    if nb == 5 {
                        return Err(XuastcError::StripedVarint);
                    }
                    c = *data.get(table_size).ok_or(XuastcError::StripedVarint)?;
                    table_size += 1;
                    // PORTING NOTE: up to 35 bits. JS: `count += (c & 0x7F) * 2 ** (7 * nb)` (exact), not `<<`.
                    count |= u64::from(c & 0x7F) << (7 * nb);
                    nb += 1;
                    if c & 0x80 == 0 {
                        break;
                    }
                }
                // <= u32::MAX, and minimal (no trailing zero group)
                if count > u64::from(u32::MAX) || (nb > 1 && c == 0) {
                    return Err(XuastcError::StripedVarint);
                }
                *ixm(ixm(&mut side_ofs, i + 1)?, k)? = count;
            }
        }
    }
    if total_stripe + total_side != (n - table_size) as u64 {
        return Err(XuastcError::StripedSizeMismatch);
    }
    for d in &mut sd {
        d.ofs += table_size;
    }
    let mut side_pos = table_size + usize::try_from(total_stripe).map_err(|_| XuastcError::StripedSizeMismatch)?;
    let mut raw_sides: Vec<&[u8]> = Vec::with_capacity(num_side);
    for &l in &side_len {
        let end = side_pos + l as usize;
        raw_sides.push(data.get(side_pos..end).ok_or(XuastcError::Internal("side section"))?);
        side_pos = end;
    }

    // Every stripe's primary section and level header, before any decoding.
    let mut level_hdr: Option<LevelHeader> = None;
    let mut primaries = Vec::with_capacity(ns);
    for (i, d) in sd.iter().enumerate() {
        #[allow(clippy::cast_possible_truncation)] // < 16
        let stripe = i as u32;
        let s = data.get(d.ofs..d.ofs + d.size as usize).ok_or(XuastcError::Internal("stripe section"))?;
        let hdr = if zstd {
            if s.len() < 7 {
                return Err(XuastcError::StripeSection { stripe });
            }
            let h = peek_zstd_header(s)?;
            if h.use_dct && s.len() < 8 {
                return Err(XuastcError::StripeSection { stripe });
            }
            primaries.push(s);
            h
        } else {
            if prefix != 0 && s.first() != Some(&SYNTAX_FULL_ARITH) {
                return Err(XuastcError::StripeSection { stripe });
            }
            if s.len() < prefix + ARITH_MIN_EXPECTED_DATA_BUF_SIZE {
                return Err(XuastcError::StripeSection { stripe });
            }
            let a = s.get(prefix..).ok_or(XuastcError::StripeSection { stripe })?;
            primaries.push(a);
            peek_arith_header(a)?
        };
        match &level_hdr {
            None => level_hdr = Some(hdr),
            Some(h0) if !h0.same_as(&hdr) => return Err(XuastcError::StripeHeaderMismatch { stripe }),
            Some(_) => {}
        }
    }
    let header = level_hdr.ok_or(XuastcError::Internal("no stripes"))?;
    let (nbx, nby) = (header.num_blocks_x(), header.num_blocks_y());
    if compact {
        ixm(&mut sd, 0)?.rows = nby;
        total_rows = nby;
    }
    if total_rows != nby {
        return Err(XuastcError::StripeRows);
    }
    let r = stripe_row_granularity(header.block_height);
    if sd.iter().take(ns - 1).any(|d| d.rows % r != 0) {
        return Err(XuastcError::StripeRows); // the seam rule
    }
    // Expected layout and budget before any side stream work. Every check above rejects on its own, so
    // moving these earlier than the C++ does (after the side streams) cannot change the accept/reject set.
    lim.check(&header)?;

    let mut sides = Vec::new();
    let mut side_ofs_out = vec![vec![0usize; num_side]; ns + 1];
    if num_side != 0 {
        let per_block = if zstd { MAX_FULL_ZSTD_BYTES_PER_BLOCK } else { MAX_HYBRID_SIDE_BYTES_PER_BLOCK };
        let nb = u64::from(nbx) * u64::from(nby);
        // Decompress each Zstd side once (debug_side_stream_hashes(): the raw sections only), then the side offsets
        // must fit the decompressed lengths (basisu_transcoder.cpp; the C++ reads those lengths from the frame headers first).
        sides = if decompress {
            open_sides(nb, per_block, &raw_sides, zmask)?
        } else {
            raw_sides.iter().map(|&r| SideStream::Raw(r)).collect()
        };
        for (k, &len) in side_len.iter().enumerate() {
            #[allow(clippy::cast_possible_truncation)] // < 19
            let side = k as u32;
            // unknown without decompressing (debug path, non-empty Zstd side)
            let known = decompress || (zmask >> k) & 1 == 0 || len == 0;
            let ul = if known { Some(ix(&sides, k)?.bytes().len() as u64) } else { None };
            if ul.is_some_and(|v| v > MAX_SECTION_SIZE) {
                return Err(XuastcError::StripedSideOffsets { side });
            }
            for i in 1..ns {
                let prev = *ix(ix(&side_ofs, i - 1)?, k)?;
                let ofs = if varint {
                    prev + *ix(ix(&side_ofs, i)?, k)?
                } else {
                    let o = u64::from(
                        u32_at(data, side_ofs_table_ofs + 4 * ((i - 1) * num_side + k))
                            .ok_or(XuastcError::StripedTables)?,
                    );
                    if o < prev {
                        return Err(XuastcError::StripedSideOffsets { side });
                    }
                    o
                };
                if ul.is_some_and(|v| ofs > v) {
                    return Err(XuastcError::StripedSideOffsets { side });
                }
                *ixm(ixm(&mut side_ofs, i)?, k)? = ofs;
            }
            *ixm(ixm(&mut side_ofs, ns)?, k)? = ul.unwrap_or(0);
        }
        if !decompress {
            return Ok(Plan { syntax, flags, header, stripes: Vec::new(), sides, side_ofs: Vec::new(), exact: true });
        }
        for (o, i) in side_ofs_out.iter_mut().zip(&side_ofs) {
            for (d, &s) in o.iter_mut().zip(i) {
                *d = usize::try_from(s).map_err(|_| XuastcError::Internal("side offset"))?;
            }
        }
    }
    let stripes = sd
        .iter()
        .zip(primaries)
        .map(|(d, primary)| StripePlan { primary, first_row: d.first_row, num_rows: d.rows })
        .collect();
    Ok(Plan { syntax, flags, header, stripes, sides, side_ofs: side_ofs_out, exact: true })
}

/// Validates the level's container (and decompresses its side streams) without decoding any block.
pub(super) fn plan<'a>(data: &'a [u8], lim: &Limits<'_>) -> Result<Plan<'a>, XuastcError> {
    let Some(&syntax) = data.first() else { return Err(XuastcError::Empty) };
    match syntax {
        SYNTAX_FULL_ARITH => {
            let arith = data.get(1..).unwrap_or(&[]);
            let header = peek_arith_header(arith)?;
            lim.check(&header)?;
            Ok(Plan {
                syntax,
                flags: 0,
                header,
                stripes: vec![StripePlan { primary: arith, first_row: 0, num_rows: u32::MAX }],
                sides: Vec::new(),
                side_ofs: Vec::new(),
                exact: false,
            })
        }
        SYNTAX_HYBRID => plan_legacy_hybrid(data, lim),
        SYNTAX_FULL_ZSTD => plan_legacy_zstd(data, lim),
        SYNTAX_STRIPED_ARITH..=SYNTAX_STRIPED_ZSTD => plan_striped(data, true, lim),
        _ => Err(XuastcError::InvalidSyntax { syntax }),
    }
}

impl Plan<'_> {
    pub(super) fn info(&self) -> LevelInfo {
        #[allow(clippy::cast_possible_truncation)] // <= 16
        LevelInfo {
            syntax: self.syntax,
            num_stripes: self.stripes.len() as u32,
            stripe_flags: self.flags,
            header: self.header,
            num_blocks_x: self.header.num_blocks_x(),
            num_blocks_y: self.header.num_blocks_y(),
        }
    }

    /// Decodes stripe `i` into `sink`.
    pub(super) fn decode_stripe(
        &self,
        i: usize,
        stop: Option<&AtomicBool>,
        sink: &mut dyn BlockSink,
    ) -> Result<(), XuastcError> {
        let sp = self.stripes.get(i).ok_or(XuastcError::Internal("stripe index"))?;
        #[allow(clippy::cast_possible_truncation)]
        let args = RowArgs {
            first_row: sp.first_row,
            num_rows: sp.num_rows,
            stripe_index: i as u32,
            primed: self.flags & STRIPES_FLAG_PRIMED_MODELS != 0,
            exact_side_spans: self.exact,
            stop,
        };
        let span = |k: usize| -> Result<&[u8], XuastcError> {
            let s = self.sides.get(k).ok_or(XuastcError::Internal("side"))?.bytes();
            let a = *self.side_ofs.get(i).and_then(|r| r.get(k)).ok_or(XuastcError::Internal("side ofs"))?;
            let b = *self.side_ofs.get(i + 1).and_then(|r| r.get(k)).ok_or(XuastcError::Internal("side ofs"))?;
            s.get(a..b).ok_or(XuastcError::Internal("side span"))
        };
        let hdr = match self.syntax {
            SYNTAX_FULL_ARITH | SYNTAX_STRIPED_ARITH => decode_arith_rows(sp.primary, None, &args, sink)?,
            SYNTAX_HYBRID | SYNTAX_STRIPED_HYBRID => {
                let mut spans: [&[u8]; HYBRID_NUM_SIDE] = [&[]; HYBRID_NUM_SIDE];
                for (k, s) in spans.iter_mut().enumerate() {
                    *s = span(k)?;
                }
                decode_arith_rows(sp.primary, Some(&spans), &args, sink)?
            }
            _ => {
                let mut spans: [&[u8]; FULL_ZSTD_NUM_SIDE] = [&[]; FULL_ZSTD_NUM_SIDE];
                for (k, s) in spans.iter_mut().enumerate() {
                    *s = span(k)?;
                }
                decode_full_zstd_rows(sp.primary, &spans, &args, sink)?
            }
        };
        // Belt and braces (basisu_transcoder.cpp): the stripe decoded with the level's header.
        if !hdr.same_as(&self.header) {
            #[allow(clippy::cast_possible_truncation)]
            return Err(XuastcError::StripeHeaderMismatch { stripe: i as u32 });
        }
        Ok(())
    }

    /// The output rows of stripe `i`: `[first, end)`.
    pub(super) fn stripe_rows(&self, i: usize) -> (u32, u32) {
        let nby = self.header.num_blocks_y();
        self.stripes.get(i).map_or((0, 0), |s| {
            let end = if s.num_rows >= nby.saturating_sub(s.first_row) { nby } else { s.first_row + s.num_rows };
            (s.first_row, end)
        })
    }
}

/// The sink of one stripe in [`collect_blocks`]: appends the stripe's blocks (they arrive in raster order), so memory
/// grows with the blocks actually decoded instead of being reserved from the header up front.
struct GrowSink {
    first_row: u32,
    nbx: u32,
    /// Blocks of the stripe (the most this sink can receive).
    total: usize,
    blocks: Vec<LogAstcBlock>,
    meta: Vec<BlockMeta>,
}

/// Room for one more element: capped geometric growth ([`crate::grow::reserve_grow`]), fallibly.
fn grow<T>(v: &mut Vec<T>, step: usize, total: usize) -> Result<(), XuastcError> {
    crate::grow::reserve_grow(v, 1, step, total).map_err(|_| XuastcError::OutOfMemory)
}

impl BlockSink for GrowSink {
    fn put(&mut self, bx: u32, by: u32, blk: &LogAstcBlock, meta: BlockMeta) -> Result<(), XuastcError> {
        let row = by.checked_sub(self.first_row).ok_or(XuastcError::Internal("sink row"))?;
        let i = row as usize * self.nbx as usize + bx as usize;
        // A repeat of an earlier position (a serial redo after a refused thread) or out of order: never expected.
        if i != self.blocks.len() || i >= self.total {
            return Err(XuastcError::Internal("sink order"));
        }
        grow(&mut self.blocks, self.nbx as usize, self.total)?;
        self.blocks.push(*blk);
        grow(&mut self.meta, self.nbx as usize, self.total)?;
        self.meta.push(meta);
        Ok(())
    }
}

/// [`super::PreparedLevel::decode_blocks`]: every logical block and its [`BlockMeta`], row-major, on up to `threads`
/// threads (identical output). The output grows as blocks are decoded (no up-front reservation from the header).
pub(super) fn collect_blocks(p: &Plan<'_>, threads: u32) -> Result<DecodedLevel, XuastcError> {
    let info = p.info();
    let nbx = info.num_blocks_x as usize;
    let total = nbx.checked_mul(info.num_blocks_y as usize).ok_or(XuastcError::OutOfMemory)?;
    let mut sinks: Vec<GrowSink> = (0..p.stripes.len())
        .map(|i| {
            let (a, b) = p.stripe_rows(i);
            GrowSink {
                first_row: a,
                nbx: info.num_blocks_x,
                total: (b - a) as usize * nbx,
                blocks: Vec::new(),
                meta: Vec::new(),
            }
        })
        .collect();
    super::prepared::run_stripes(p, threads, &mut sinks)?;
    let mut it = sinks.into_iter();
    let (mut blocks, mut meta) = it.next().map(|s| (s.blocks, s.meta)).ok_or(XuastcError::Internal("no stripes"))?;
    // One reservation each for the whole level (at most one reallocation of the first stripe's vectors).
    blocks.try_reserve_exact(total.saturating_sub(blocks.len())).map_err(|_| XuastcError::OutOfMemory)?;
    meta.try_reserve_exact(total.saturating_sub(meta.len())).map_err(|_| XuastcError::OutOfMemory)?;
    for mut s in it {
        blocks.append(&mut s.blocks);
        meta.append(&mut s.meta);
    }
    if blocks.len() != total {
        return Err(XuastcError::Internal("stripes did not cover the level"));
    }
    Ok(DecodedLevel { info, blocks, meta })
}

/// One side stream as seen by [`debug_side_stream_hashes`].
#[cfg(feature = "xcheck-internals")]
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct DebugSideHash {
    /// The side is a Zstd section (else raw bytes).
    pub zstd: bool,
    /// FNV-1a 64 of the section as stored in the level (compressed).
    pub compressed: u64,
    /// FNV-1a 64 of the decompressed stream (a raw side: its bytes), `u64::MAX` if decompression failed.
    pub decompressed: u64,
    /// The decompression error, if any.
    pub error: Option<ZstdError>,
    /// Byte offset of the stored section within the level data passed in (the harness aims its Zstd-section mutations
    /// with it).
    pub offset: usize,
    /// Length of the stored section in bytes.
    pub len: usize,
}

/// Test support for the C++ cross-check harness only (feature `xcheck-internals`, off by default; not part of the
/// decoding API): the side streams of a hybrid or full Zstd level (syntax 1, 2, 4, 5), located like the decoder does
/// (legacy blobs: the locator and the level header; striped: the container validation up to the side streams), then
/// each Zstd side decompressed on its own, capped at the level's Zstd decompressed-size budget. Empty for syntax 0 /
/// 3 or when any of those checks fails. The C++ harness computes the same list with C zstd, so differing decompressed
/// hashes of identical compressed Zstd sections show where C zstd and `ruzstd` disagree.
#[cfg(feature = "xcheck-internals")]
#[doc(hidden)]
#[must_use]
pub fn debug_side_stream_hashes(data: &[u8]) -> Vec<DebugSideHash> {
    type Located<'a> = (Vec<&'a [u8]>, u32, u64);
    fn budget(header: &LevelHeader, per_block: u32) -> u64 {
        side_budget(u64::from(header.num_blocks_x()) * u64::from(header.num_blocks_y()), per_block)
    }
    fn legacy<'a>(r: Result<(&'a [u8], Vec<&'a [u8]>), XuastcError>, zstd: bool) -> Option<Located<'a>> {
        let (primary, raw) = r.ok()?;
        Some(if zstd {
            let header = peek_zstd_header(primary).ok()?;
            (raw, FULL_ZSTD_ZSTD_SIDE_MASK, budget(&header, MAX_FULL_ZSTD_BYTES_PER_BLOCK))
        } else {
            let header = peek_arith_header(primary).ok()?;
            (raw, HYBRID_ZSTD_SIDE_MASK, budget(&header, MAX_HYBRID_SIDE_BYTES_PER_BLOCK))
        })
    }
    let fnv = |b: &[u8]| {
        b.iter().fold(0xCBF2_9CE4_8422_2325u64, |h, &x| (h ^ u64::from(x)).wrapping_mul(0x0000_0100_0000_01B3))
    };
    let located = match data.first() {
        Some(&SYNTAX_HYBRID) => legacy(locate_legacy_hybrid(data), false),
        Some(&SYNTAX_FULL_ZSTD) => legacy(locate_legacy_zstd(data), true),
        Some(&(SYNTAX_STRIPED_HYBRID | SYNTAX_STRIPED_ZSTD)) => {
            plan_striped(data, false, &Limits::NONE).ok().map(|p| {
                let (m, per_block) = if p.syntax == SYNTAX_STRIPED_HYBRID {
                    (HYBRID_ZSTD_SIDE_MASK, MAX_HYBRID_SIDE_BYTES_PER_BLOCK)
                } else {
                    (FULL_ZSTD_ZSTD_SIDE_MASK, MAX_FULL_ZSTD_BYTES_PER_BLOCK)
                };
                let r: Vec<&[u8]> = p
                    .sides
                    .iter()
                    .filter_map(|s| match s {
                        SideStream::Raw(r) => Some(*r),
                        SideStream::Owned(_) => None,
                    })
                    .collect();
                (r, m, budget(&p.header, per_block))
            })
        }
        _ => None,
    };
    let Some((raw, mask, budget)) = located else { return Vec::new() };
    let cap = usize::try_from(budget.min(MAX_ZSTD_SECTION_OUTPUT)).unwrap_or(usize::MAX);
    raw.iter()
        .enumerate()
        .map(|(k, s)| {
            let zstd = (mask >> k) & 1 != 0;
            let (decompressed, error) = if zstd {
                match zstd_decompress(s, cap) {
                    Ok(v) => (fnv(&v), None),
                    Err(e) => (u64::MAX, Some(e)),
                }
            } else {
                (fnv(s), None)
            };
            // The sides are sub-slices of `data` (located, never copied): their offset is the address difference.
            let offset = s.as_ptr().addr().wrapping_sub(data.as_ptr().addr());
            DebugSideHash { zstd, compressed: fnv(s), decompressed, error, offset, len: s.len() }
        })
        .collect()
}
