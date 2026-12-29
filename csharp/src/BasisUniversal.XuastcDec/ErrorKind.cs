// ErrorKind.cs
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

// Rust: rust/xuastc-dec/src/error_kind.rs

using System.Runtime.CompilerServices;

[assembly: InternalsVisibleTo("BasisUniversal.Tests")]
[assembly: InternalsVisibleTo("BasisUniversal.Xcheck")]

namespace BasisUniversal.XuastcDec
{
    /// <summary>
    /// Stable high-level category of every decoding error across KTX2 parsing, XUASTC decoding,
    /// Zstd decompression, and deblocking.
    /// Rust: <c>xuastc_dec::ErrorKind</c>
    /// </summary>
    public enum DecodeErrorKind
    {
        /// <summary>No error.</summary>
        None = 0,

        /// <summary>The input is not a valid KTX2 container (magic, header, level index, DFD, KVD, or SGD table).</summary>
        InvalidContainer = 1,

        /// <summary>A valid KTX2 file this decoder does not support (non-XUASTC format, non-2D texture, etc.).</summary>
        Unsupported = 2,

        /// <summary>The XUASTC LDR bitstream or Zstd side section inside the container is corrupt.</summary>
        CorruptData = 3,

        /// <summary>The input or output exceeds a format or caller-configured size/pixel/block budget.</summary>
        LimitExceeded = 4,

        /// <summary>Memory could not be allocated.</summary>
        OutOfMemory = 5,

        /// <summary>Caller API misuse (out-of-range image index, wrongly sized buffer, invalid argument, or missing Zstd provider).</summary>
        InvalidArgument = 6,

        /// <summary>An internal invariant failed (decoder bug; never expected).</summary>
        Internal = 7,
    }

    /// <summary>Formatting helpers for <see cref="DecodeErrorKind"/>.</summary>
    public static class DecodeErrorKindExtensions
    {
        /// <summary>Short lowercase description matching Rust <c>ErrorKind::as_str()</c>.</summary>
        public static string AsStr(this DecodeErrorKind kind)
        {
            return kind switch
            {
                DecodeErrorKind.None => "ok",
                DecodeErrorKind.InvalidContainer => "invalid container",
                DecodeErrorKind.Unsupported => "unsupported format",
                DecodeErrorKind.CorruptData => "corrupt data",
                DecodeErrorKind.LimitExceeded => "size limit exceeded",
                DecodeErrorKind.OutOfMemory => "out of memory",
                DecodeErrorKind.InvalidArgument => "invalid argument",
                DecodeErrorKind.Internal => "internal error",
                _ => "unknown error",
            };
        }
    }
}
