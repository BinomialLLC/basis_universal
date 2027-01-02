// error_kind.rs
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

//! [`ErrorKind`]: the few stable categories every error of this crate falls into.

use core::fmt;

/// The category of an error, for callers that react to the kind of failure rather than to its details.
///
/// Every error type of the decoding path has a `kind()` accessor: [`crate::DecodeError::kind`],
/// [`crate::ktx2::Ktx2Error::kind`], [`crate::xuastc::XuastcError::kind`], [`crate::xuastc::zstd::ZstdError::kind`]
/// and [`crate::xuastc::deblock::DeblockError::kind`]. The detailed variants (and their messages) stay available on
/// the error itself; the categories are stable, while new detailed variants may be added in any release. New
/// categories may be added too (`#[non_exhaustive]`), so a `match` needs a catch-all arm.
///
/// The library does no I/O, so there is no I/O category: reading the file is the caller's job (the CLI reports I/O
/// errors as its own kind, with exit code 2).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
#[non_exhaustive]
pub enum ErrorKind {
    /// The input is not a valid KTX2 file: no KTX2 identifier, or a header, level index, DFD, key/value data or image
    /// table that breaks the KTX2 rules the C++ transcoder checks.
    InvalidContainer,
    /// A valid KTX2 file this crate does not decode: another texture format (ETC1S, UASTC, XUBC7, ASTC, ...), a
    /// supercompression scheme without an XUASTC image table, or a texture that is not 2D.
    Unsupported,
    /// The XUASTC LDR data inside the container is corrupt: a level stream, a Zstd section or a block that the decoder
    /// rejects, or a stream that disagrees with its container.
    CorruptData,
    /// The data exceeds a size limit: the caller's budget (`DecodeParams::max_pixels`, a block budget), a size bound of
    /// the format (e.g. the decompressed size of a level's Zstd sections, declared or actual), or a limit of the C++
    /// transcoder (texture dimension, level and layer counts, file size).
    LimitExceeded,
    /// Memory could not be allocated.
    OutOfMemory,
    /// Caller error (API misuse, not data): an image index out of range, a wrongly sized buffer, an invalid argument.
    InvalidArgument,
    /// An internal invariant failed (a bug in this crate; never expected).
    Internal,
}

impl ErrorKind {
    /// A short lowercase description (e.g. `"corrupt data"`).
    #[must_use]
    pub fn as_str(self) -> &'static str {
        match self {
            Self::InvalidContainer => "invalid container",
            Self::Unsupported => "unsupported format",
            Self::CorruptData => "corrupt data",
            Self::LimitExceeded => "size limit exceeded",
            Self::OutOfMemory => "out of memory",
            Self::InvalidArgument => "invalid argument",
            Self::Internal => "internal error",
        }
    }
}

impl fmt::Display for ErrorKind {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(self.as_str())
    }
}
