// zstd.rs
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

//! Zstd decompression of XUASTC LDR side sections: a thin wrapper over `ruzstd`'s standard streaming decoder with
//! RFC 8878 §3.1.1 / §3.1.2 first-frame declared-size validation matching the C++ transcoder.
//!
//! [`zstd_decompress`] mirrors the C++ `xuastc_ldr_check_side_content_sizes()` (`ZSTD_getFrameContentSize()` on
//! frame 0) and `zstd_decompress_into()` (`ZSTD_decompress()` into an exact-sized buffer) in
//! `transcoder/basisu_transcoder.cpp`:
//! * **Frame-0 declared size required (RFC 8878 §3.1.1 / §3.1.2).** `zstd_declared_size` parses frame 0's header
//!   directly per RFC 8878 before anything is decompressed:
//!   - A standard Zstd frame (`0xFD2FB528`, RFC 8878 §3.1.1) must clear the reserved bit (`Frame_Header_Descriptor`
//!     bit 3, `0x08`) and carry a `Frame_Content_Size` field (`Frame_Content_Size_Flag != 0 || Single_Segment_Flag`).
//!     A first frame without a declared size (C++: `ZSTD_CONTENTSIZE_UNKNOWN`) is rejected.
//!   - A skippable frame (`0x184D2A50..=0x184D2A5F`, RFC 8878 §3.1.2) must fit within `src` (`8 + Frame_Size <=
//!     src.len()`) and declares `expected_total = 0` (matching C++ `ZSTD_getFrameContentSize()`).
//!   - Unknown magic or truncated headers are rejected.
//! * **Declared size checked against caller cap first.** `expected_total <= max_output` is enforced before
//!   decompressing anything ([`ZstdError::DeclaredSizeTooLarge`]). The caller ([`super::level`]) also sums all Zstd
//!   sides' frame-0 declared sizes against the level's budget before decompressing any side.
//! * **Exact total output and per-frame content size.** All frames in `src` (standard and skippable) are decoded,
//!   trailing junk is rejected, every frame's content checksum is verified when present, each frame with an explicit
//!   `Frame_Content_Size` (including an explicit 4- or 8-byte 0) must produce exactly its declared length, and the
//!   total output across all frames must equal frame 0's `expected_total` ([`ZstdError::ContentSizeMismatch`]). Thus
//!   data followed by an empty or skippable frame succeeds, while a skippable or empty first frame followed by data
//!   is rejected, matching the C++.
//!
//! `ruzstd` keeps its own window buffer (at most 128 MiB per frame by its default limit, the same as libzstd's).
//! Everything else about the Zstd format (blocks, windows, corrupt data) is left to `ruzstd` (pure Rust, default
//! features).

use crate::ErrorKind;
use core::fmt;
use ruzstd::decoding::StreamingDecoder;
use std::io::Read;

/// Standard Zstd frame magic number (RFC 8878 §3.1.1).
const ZSTD_MAGIC: u32 = 0xFD2F_B528;
/// Skippable frame magic range mask and base (`0x184D2A50..=0x184D2A5F`, RFC 8878 §3.1.2).
const ZSTD_SKIPPABLE_MAGIC_MASK: u32 = 0xFFFF_FFF0;
const ZSTD_SKIPPABLE_MAGIC_BASE: u32 = 0x184D_2A50;
/// Cap upfront output reservation to 1 MiB (matching C# `ZstdSharpDecompressor`) so an untrusted frame header
/// declaring up to 2 GiB cannot force a giant allocation before decompression validates the payload.
const MAX_INITIAL_CAPACITY: usize = 1 << 20;

/// Parsed header of one Zstd frame per RFC 8878 §3.1.1 (standard) or §3.1.2 (skippable).
enum FrameHeader {
    /// Standard Zstd frame with its optional `Frame_Content_Size` field.
    Standard { content_size: Option<u64> },
    /// Skippable frame verified to fit in `src`, with total byte length `8 + Frame_Size`.
    Skippable { total_len: usize },
}

/// Parses the header of the next frame at the start of `src` per RFC 8878 §3.1.1 / §3.1.2.
fn parse_frame_header(src: &[u8]) -> Result<FrameHeader, ZstdError> {
    let magic_bytes: [u8; 4] = src
        .get(0..4)
        .and_then(|b| b.try_into().ok())
        .ok_or_else(|| ZstdError::Decode("truncated Zstd frame magic".into()))?;
    let magic = u32::from_le_bytes(magic_bytes);

    if magic == ZSTD_MAGIC {
        // RFC 8878 §3.1.1.1.1: Frame_Header_Descriptor
        //   bits 7..6: Frame_Content_Size_Flag
        //   bit  5:    Single_Segment_Flag
        //   bit  4:    Unused_bit (decoders SHALL NOT interpret)
        //   bit  3:    Reserved_bit (MUST be 0; decoders MUST ensure it is not set)
        //   bit  2:    Content_Checksum_Flag (verified via ruzstd)
        //   bits 1..0: Dictionary_ID_Flag
        let fhd = *src.get(4).ok_or_else(|| ZstdError::Decode("truncated Zstd frame header".into()))?;
        let fcs_flag = fhd >> 6;
        let single_segment = (fhd & 0x20) != 0;
        let reserved_bit = (fhd & 0x08) != 0;
        let dict_id_flag = fhd & 0x03;

        if reserved_bit {
            return Err(ZstdError::Decode("Zstd frame header reserved bit is set".into()));
        }

        // RFC 8878 §3.1.1.1: Window_Descriptor (omitted iff Single_Segment_Flag),
        // Dictionary_ID ([0, 1, 2, 4] bytes), Frame_Content_Size ([0/1, 2, 4, 8] bytes).
        let window_desc_len = usize::from(!single_segment);
        let dict_id_len: usize = match dict_id_flag {
            0 => 0,
            1 => 1,
            2 => 2,
            _ => 4,
        };
        let fcs_offset = 5 + window_desc_len + dict_id_len;
        let fcs_len: usize = match fcs_flag {
            0 => usize::from(single_segment),
            1 => 2,
            2 => 4,
            _ => 8,
        };
        let fcs_bytes = src
            .get(fcs_offset..fcs_offset + fcs_len)
            .ok_or_else(|| ZstdError::Decode("truncated Zstd frame header".into()))?;

        // RFC 8878 §3.1.1.1.4: Frame_Content_Size value rules.
        let content_size = match fcs_flag {
            0 if !single_segment => None,
            0 => {
                let b0 = *fcs_bytes.first().ok_or_else(|| ZstdError::Decode("truncated Zstd frame header".into()))?;
                Some(u64::from(b0))
            }
            1 => {
                let arr: [u8; 2] =
                    fcs_bytes.try_into().map_err(|_| ZstdError::Decode("truncated Zstd frame header".into()))?;
                Some(u64::from(u16::from_le_bytes(arr)) + 256)
            }
            2 => {
                let arr: [u8; 4] =
                    fcs_bytes.try_into().map_err(|_| ZstdError::Decode("truncated Zstd frame header".into()))?;
                Some(u64::from(u32::from_le_bytes(arr)))
            }
            _ => {
                let arr: [u8; 8] =
                    fcs_bytes.try_into().map_err(|_| ZstdError::Decode("truncated Zstd frame header".into()))?;
                Some(u64::from_le_bytes(arr))
            }
        };
        return Ok(FrameHeader::Standard { content_size });
    }

    if (magic & ZSTD_SKIPPABLE_MAGIC_MASK) == ZSTD_SKIPPABLE_MAGIC_BASE {
        // RFC 8878 §3.1.2: 4-byte magic + 4-byte LE Frame_Size + Frame_Size payload bytes.
        let len_bytes: [u8; 4] = src
            .get(4..8)
            .and_then(|b| b.try_into().ok())
            .ok_or_else(|| ZstdError::Decode("truncated Zstd skippable frame header".into()))?;
        let skip_len = u32::from_le_bytes(len_bytes);
        let total_len = usize::try_from(skip_len)
            .ok()
            .and_then(|n| 8usize.checked_add(n))
            .filter(|&end| end <= src.len())
            .ok_or_else(|| ZstdError::Decode("truncated Zstd skippable frame".into()))?;
        return Ok(FrameHeader::Skippable { total_len });
    }

    Err(ZstdError::Decode("invalid Zstd frame magic".into()))
}

/// Why [`zstd_decompress`] failed.
#[derive(Debug, Clone, PartialEq, Eq, Hash)]
#[non_exhaustive]
pub enum ZstdError {
    /// `ruzstd` rejected the data (its message).
    Decode(String),
    /// A frame's content checksum does not match its decompressed data.
    ChecksumMismatch,
    /// The section decompresses to more than the caller's cap.
    OutputTooLarge {
        /// The cap.
        max_output: usize,
    },
    /// A frame header declares more bytes than the room left under the caller's cap (checked before the frame is
    /// decompressed), or a level's sections declare more than the level's budget in total ([`super::level`]).
    DeclaredSizeTooLarge {
        /// The declared content size (for a level: the running total of its sections' declared sizes).
        declared: u64,
        /// The room left under the cap when the frame header was read (for a level: its budget).
        room: u64,
    },
    /// A frame decompressed to a different size than its header declares.
    ContentSizeMismatch {
        /// The frame's declared content size.
        declared: u64,
        /// What it decompressed to (at most `declared + 1`: decoding stops there).
        actual: u64,
    },
    /// The output buffer could not be allocated.
    OutOfMemory,
}

impl fmt::Display for ZstdError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::Decode(msg) => write!(f, "Zstd decode error: {msg}"),
            Self::ChecksumMismatch => write!(f, "Zstd content checksum mismatch"),
            Self::OutputTooLarge { max_output } => write!(f, "Zstd data decompresses to more than {max_output} bytes"),
            Self::DeclaredSizeTooLarge { declared, room } => {
                write!(f, "Zstd data declares {declared} bytes, more than the {room} bytes allowed")
            }
            Self::ContentSizeMismatch { declared, actual } => {
                write!(f, "Zstd frame declares {declared} bytes but decompresses to {actual}")
            }
            Self::OutOfMemory => write!(f, "Zstd output: out of memory"),
        }
    }
}

impl std::error::Error for ZstdError {}

impl ZstdError {
    /// The error's category: [`ErrorKind::CorruptData`] (decode errors, checksum and size mismatches),
    /// [`ErrorKind::LimitExceeded`] (more output than the cap, actual or declared) or [`ErrorKind::OutOfMemory`].
    #[must_use]
    pub fn kind(&self) -> ErrorKind {
        match self {
            Self::Decode(_) | Self::ChecksumMismatch | Self::ContentSizeMismatch { .. } => ErrorKind::CorruptData,
            Self::OutputTooLarge { .. } | Self::DeclaredSizeTooLarge { .. } => ErrorKind::LimitExceeded,
            Self::OutOfMemory => ErrorKind::OutOfMemory,
        }
    }
}

/// The content size the first frame of `src` declares, read from its header only per RFC 8878 §3.1.1 / §3.1.2
/// (nothing is decompressed): `0` for empty input or a skippable first frame (matching C++
/// `ZSTD_getFrameContentSize()`), or the exact `Frame_Content_Size` of a standard first frame.
///
/// C++: `ZSTD_getFrameContentSize()` in `xuastc_ldr_check_side_content_sizes()`.
///
/// # Errors
/// [`ZstdError::Decode`] if the first frame header is invalid, truncated, has the reserved bit set, or is a standard
/// frame without a `Frame_Content_Size` field (C++: `ZSTD_CONTENTSIZE_UNKNOWN`).
pub(crate) fn zstd_declared_size(src: &[u8]) -> Result<u64, ZstdError> {
    if src.is_empty() {
        return Ok(0);
    }
    match parse_frame_header(src)? {
        FrameHeader::Standard { content_size: Some(size) } => Ok(size),
        FrameHeader::Standard { content_size: None } => {
            Err(ZstdError::Decode("Zstd first frame has no declared content size".into()))
        }
        FrameHeader::Skippable { .. } => Ok(0),
    }
}

/// Decompresses all Zstd frames in `src` (empty input is empty output), enforcing C++ parity with
/// `ZSTD_getFrameContentSize()` on frame 0 and `ZSTD_decompress()` into an exact-sized buffer (see module docs).
///
/// # Errors
/// [`ZstdError::Decode`] if frame 0 has no declared content size or a frame header / payload is invalid,
/// [`ZstdError::ChecksumMismatch`] if a frame's content checksum is wrong, [`ZstdError::DeclaredSizeTooLarge`] if
/// frame 0's declared content size exceeds `max_output` (before anything is decompressed),
/// [`ZstdError::ContentSizeMismatch`] if a frame's output differs from its declared size or the total output across
/// all frames differs from frame 0's declared size, [`ZstdError::OutOfMemory`] if the output buffer cannot be
/// allocated.
pub fn zstd_decompress(mut src: &[u8], max_output: usize) -> Result<Vec<u8>, ZstdError> {
    if src.is_empty() {
        return Ok(Vec::new());
    }
    let expected_total = zstd_declared_size(src)?;
    let max_out_u64 = max_output as u64;
    if expected_total > max_out_u64 {
        return Err(ZstdError::DeclaredSizeTooLarge { declared: expected_total, room: max_out_u64 });
    }

    let mut out = Vec::new();
    if expected_total > 0 {
        // expected_total <= max_output (a usize), so the cast never truncates, also on 32-bit targets.
        #[allow(clippy::cast_possible_truncation)]
        let expected_len = expected_total as usize;
        out.try_reserve(expected_len.min(MAX_INITIAL_CAPACITY)).map_err(|_| ZstdError::OutOfMemory)?;
    }

    let mut buf = [0u8; 16384];
    while !src.is_empty() {
        let frame_fcs = match parse_frame_header(src)? {
            // Skippable frames are valid Zstd (RFC 8878 §3.1.2; libzstd skips them).
            FrameHeader::Skippable { total_len } => {
                src = src.get(total_len..).ok_or_else(|| ZstdError::Decode("truncated Zstd skippable frame".into()))?;
                continue;
            }
            FrameHeader::Standard { content_size } => content_size,
        };

        let mut decoder = StreamingDecoder::new(&mut src).map_err(|e| ZstdError::Decode(e.to_string()))?;

        let start = out.len() as u64;
        let remaining = expected_total - start;
        if let Some(fcs) = frame_fcs {
            if fcs > remaining {
                return Err(ZstdError::ContentSizeMismatch {
                    declared: expected_total,
                    actual: start.saturating_add(fcs),
                });
            }
        }

        // Read at most one byte past the frame's cap so an overrun is detected immediately without decoding further.
        let frame_cap = frame_fcs.map_or(remaining, |fcs| fcs.min(remaining));
        let limit = frame_cap.saturating_add(1);
        let mut frame = (&mut decoder).take(limit);
        let mut frame_produced: u64 = 0;
        loop {
            // Like `read_to_end`: retry on `Interrupted`, every other read error is a decode error.
            let n = match frame.read(&mut buf) {
                Ok(n) => n,
                Err(e) if e.kind() == std::io::ErrorKind::Interrupted => continue,
                Err(e) => return Err(ZstdError::Decode(e.to_string())),
            };
            if n == 0 {
                break;
            }
            frame_produced = frame_produced.saturating_add(n as u64);
            if frame_produced > frame_cap {
                let (declared, actual) = match frame_fcs {
                    Some(fcs) => (fcs, frame_produced),
                    None => (expected_total, start.saturating_add(frame_produced)),
                };
                return Err(ZstdError::ContentSizeMismatch { declared, actual });
            }
            let chunk = buf.get(..n).ok_or_else(|| ZstdError::Decode("reader returned more than its buffer".into()))?;
            out.try_reserve(n).map_err(|_| ZstdError::OutOfMemory)?;
            out.extend_from_slice(chunk);
        }

        if let Some(fcs) = frame_fcs {
            if frame_produced != fcs {
                return Err(ZstdError::ContentSizeMismatch { declared: fcs, actual: frame_produced });
            }
        }

        // The only ruzstd-specific step: its decoder reads a frame's checksum but does not compare it, so compare the
        // stored and calculated checksums (public getters) like libzstd does.
        let stored = decoder.decoder.get_checksum_from_data();
        if stored.is_some() && decoder.decoder.get_calculated_checksum() != stored {
            return Err(ZstdError::ChecksumMismatch);
        }
    }

    let total_out = out.len() as u64;
    if total_out != expected_total {
        return Err(ZstdError::ContentSizeMismatch { declared: expected_total, actual: total_out });
    }
    Ok(out)
}

#[cfg(test)]
#[path = "zstd_tests.rs"]
mod tests;
