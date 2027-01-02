// IZstdDecompressor.cs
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

// Rust: rust/xuastc-dec/src/xuastc/zstd.rs (pluggable seam so core library stays zero-dependency)

using System;

namespace BasisUniversal.XuastcDec
{
    /// <summary>
    /// Why a Zstd operation failed.
    /// Rust: <c>xuastc_dec::xuastc::zstd::ZstdError</c>
    /// </summary>
    public enum ZstdErrorKind
    {
        /// <summary>No error.</summary>
        None = 0,
        /// <summary>The Zstd library rejected the frame header or compressed data.</summary>
        Decode = 1,
        /// <summary>A frame's content checksum did not match its decompressed data.</summary>
        ChecksumMismatch = 2,
        /// <summary>The section decompressed to more than the caller's <c>maxOutput</c> cap.</summary>
        OutputTooLarge = 3,
        /// <summary>A frame header (or sum of a level's sections) declared more bytes than allowed.</summary>
        DeclaredSizeTooLarge = 4,
        /// <summary>A frame decompressed to a different size than its header declared.</summary>
        ContentSizeMismatch = 5,
        /// <summary>The output buffer could not be allocated.</summary>
        OutOfMemory = 6,
        /// <summary>A Zstd-compressed XUASTC stream was decoded without providing an <see cref="IZstdDecompressor"/>.</summary>
        MissingProvider = 7,
    }

    /// <summary>
    /// Structured Zstd decompression error.
    /// Rust: <c>xuastc_dec::xuastc::zstd::ZstdError</c>
    /// </summary>
    public readonly struct ZstdError : IEquatable<ZstdError>
    {
        /// <summary>No error sentinel.</summary>
        public static readonly ZstdError Ok = default;

        /// <summary>The specific Zstd error variant.</summary>
        public ZstdErrorKind Kind { get; }

        /// <summary>Optional diagnostic message (used for <see cref="ZstdErrorKind.Decode"/>).</summary>
        public string? Detail { get; }

        /// <summary>Declared content size (for <see cref="ZstdErrorKind.DeclaredSizeTooLarge"/> and <see cref="ZstdErrorKind.ContentSizeMismatch"/>).</summary>
        public ulong Declared { get; }

        /// <summary>Remaining room (for <see cref="ZstdErrorKind.DeclaredSizeTooLarge"/>) or actual bytes produced (for <see cref="ZstdErrorKind.ContentSizeMismatch"/>).</summary>
        public ulong RoomOrActual { get; }

        /// <summary>The caller's cap (for <see cref="ZstdErrorKind.OutputTooLarge"/>).</summary>
        public int MaxOutput { get; }

        private ZstdError(ZstdErrorKind kind, string? detail, ulong declared, ulong roomOrActual, int maxOutput)
        {
            Kind = kind;
            Detail = detail;
            Declared = declared;
            RoomOrActual = roomOrActual;
            MaxOutput = maxOutput;
        }

        /// <summary>True when <see cref="Kind"/> is <see cref="ZstdErrorKind.None"/>.</summary>
        public bool IsOk => Kind == ZstdErrorKind.None;

        /// <summary>Maps to the stable top-level <see cref="DecodeErrorKind"/>.</summary>
        public DecodeErrorKind ErrorKind => Kind switch
        {
            ZstdErrorKind.None => DecodeErrorKind.None,
            ZstdErrorKind.Decode => DecodeErrorKind.CorruptData,
            ZstdErrorKind.ChecksumMismatch => DecodeErrorKind.CorruptData,
            ZstdErrorKind.ContentSizeMismatch => DecodeErrorKind.CorruptData,
            ZstdErrorKind.OutputTooLarge => DecodeErrorKind.LimitExceeded,
            ZstdErrorKind.DeclaredSizeTooLarge => DecodeErrorKind.LimitExceeded,
            ZstdErrorKind.OutOfMemory => DecodeErrorKind.OutOfMemory,
            ZstdErrorKind.MissingProvider => DecodeErrorKind.Unsupported,
            _ => DecodeErrorKind.CorruptData,
        };

        /// <summary>Creates a <see cref="ZstdErrorKind.Decode"/> error.</summary>
        public static ZstdError Decode(string message) =>
            new ZstdError(ZstdErrorKind.Decode, message ?? string.Empty, 0ul, 0ul, 0);

        /// <summary>Creates a <see cref="ZstdErrorKind.ChecksumMismatch"/> error.</summary>
        public static ZstdError ChecksumMismatch() =>
            new ZstdError(ZstdErrorKind.ChecksumMismatch, null, 0ul, 0ul, 0);

        /// <summary>Creates a <see cref="ZstdErrorKind.OutputTooLarge"/> error.</summary>
        public static ZstdError OutputTooLarge(int maxOutput) =>
            new ZstdError(ZstdErrorKind.OutputTooLarge, null, 0ul, 0ul, maxOutput);

        /// <summary>Creates a <see cref="ZstdErrorKind.DeclaredSizeTooLarge"/> error.</summary>
        public static ZstdError DeclaredSizeTooLarge(ulong declared, ulong room) =>
            new ZstdError(ZstdErrorKind.DeclaredSizeTooLarge, null, declared, room, 0);

        /// <summary>Creates a <see cref="ZstdErrorKind.ContentSizeMismatch"/> error.</summary>
        public static ZstdError ContentSizeMismatch(ulong declared, ulong actual) =>
            new ZstdError(ZstdErrorKind.ContentSizeMismatch, null, declared, actual, 0);

        /// <summary>Creates a <see cref="ZstdErrorKind.OutOfMemory"/> error.</summary>
        public static ZstdError OutOfMemory() =>
            new ZstdError(ZstdErrorKind.OutOfMemory, null, 0ul, 0ul, 0);

        /// <summary>Creates a <see cref="ZstdErrorKind.MissingProvider"/> error.</summary>
        public static ZstdError MissingProvider() =>
            new ZstdError(ZstdErrorKind.MissingProvider, null, 0ul, 0ul, 0);

        /// <inheritdoc />
        public override string ToString()
        {
            return Kind switch
            {
                ZstdErrorKind.None => "ok",
                ZstdErrorKind.Decode => FormattableString.Invariant($"Zstd decode error: {Detail}"),
                ZstdErrorKind.ChecksumMismatch => "Zstd content checksum mismatch",
                ZstdErrorKind.OutputTooLarge => FormattableString.Invariant($"Zstd data decompresses to more than {MaxOutput} bytes"),
                ZstdErrorKind.DeclaredSizeTooLarge => FormattableString.Invariant($"Zstd data declares {Declared} bytes, more than the {RoomOrActual} bytes allowed"),
                ZstdErrorKind.ContentSizeMismatch => FormattableString.Invariant($"Zstd frame declares {Declared} bytes but decompresses to {RoomOrActual}"),
                ZstdErrorKind.OutOfMemory => "Zstd output: out of memory",
                ZstdErrorKind.MissingProvider => "Zstd stream requires an IZstdDecompressor provider (e.g. BasisUniversal.XuastcDec.ZstdSharp)",
                _ => "Zstd decode error",
            };
        }

        /// <inheritdoc />
        public bool Equals(ZstdError other) =>
            Kind == other.Kind
            && string.Equals(Detail, other.Detail, StringComparison.Ordinal)
            && Declared == other.Declared
            && RoomOrActual == other.RoomOrActual
            && MaxOutput == other.MaxOutput;

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is ZstdError other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode() => HashCode.Combine(Kind, Detail, Declared, RoomOrActual, MaxOutput);

        /// <summary>Value equality.</summary>
        public static bool operator ==(ZstdError left, ZstdError right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(ZstdError left, ZstdError right) => !left.Equals(right);
    }

    /// <summary>
    /// Pluggable Zstd decompression seam for XUASTC LDR Zstd side sections (stream syntaxes 1, 2, 4, 5).
    /// Arithmetic-only streams (syntaxes 0 and 3) never invoke this interface and decode with <c>null</c>.
    /// <para>
    /// Implementations must be thread-safe if shared across concurrent decodes (or create lightweight
    /// per-call/pooled decoder instances). Use <c>BasisUniversal.XuastcDec.ZstdSharp.ZstdSharpDecompressor</c>
    /// for pure-IL managed decompression (MIT-licensed <c>ZstdSharp.Port</c>), or wrap a native <c>libzstd</c>.
    /// </para>
    /// <para>
    /// <b>Error-handling and non-null contract:</b> Implementations should never throw on corrupt or hostile inputs
    /// (return <c>false</c> with a non-<see cref="ZstdErrorKind.None"/> <see cref="ZstdError"/> instead), and when
    /// <see cref="TryDecompress"/> returns <c>true</c> it must assign a non-<c>null</c> <c>byte[]</c> (empty array for
    /// 0-byte output). As defense-in-depth, <c>BasisUniversal.XuastcDec</c> wraps every provider invocation so any
    /// unexpected exception is mapped to <see cref="ZstdErrorKind.Decode"/> (or <see cref="ZstdErrorKind.OutOfMemory"/>
    /// for <see cref="OutOfMemoryException"/>) and a <c>null</c> buffer on a <c>true</c> return is rejected as
    /// <see cref="ZstdErrorKind.Decode"/> (<see cref="DecodeErrorKind.CorruptData"/>) rather than throwing.
    /// </para>
    /// </summary>
    public interface IZstdDecompressor
    {
        /// <summary>
        /// Reads only the first Zstd frame header (without decompressing) and outputs its declared content size:
        /// <c>0</c> for empty input, a skippable first frame, or a frame declaring 0 bytes; returns <c>false</c>
        /// with a populated <paramref name="error"/> when the first frame is a standard Zstd frame without a declared
        /// content size (<c>ZSTD_CONTENTSIZE_UNKNOWN</c>) or has an invalid header.
        /// Must not throw; any unexpected exception is mapped by the decoder to <see cref="ZstdErrorKind.Decode"/>
        /// (or <see cref="ZstdErrorKind.OutOfMemory"/>).
        /// Mirrors C++ <c>ZSTD_getFrameContentSize()</c> and Rust <c>zstd::zstd_declared_size()</c>.
        /// </summary>
        bool TryGetDeclaredSize(ReadOnlySpan<byte> src, out ulong declaredSize, out ZstdError error);

        /// <summary>
        /// Decompresses all Zstd frames in <paramref name="src"/> (empty input yields an empty array), requiring
        /// frame 0 to declare the exact total decompressed size (or be skippable for 0 bytes), enforcing
        /// <paramref name="maxOutput"/>, declared content size bounds/exactness, and content checksums.
        /// When returning <c>true</c>, <paramref name="decompressed"/> must be non-<c>null</c>; when returning
        /// <c>false</c>, <paramref name="error"/> must be non-<see cref="ZstdErrorKind.None"/>. Must not throw;
        /// unexpected exceptions or <c>null</c> buffers are mapped by the decoder to <see cref="ZstdErrorKind.Decode"/>
        /// (or <see cref="ZstdErrorKind.OutOfMemory"/>).
        /// Mirrors C++ <c>ZSTD_getFrameContentSize()</c> + <c>ZSTD_decompress()</c> and Rust <c>zstd::zstd_decompress()</c>.
        /// </summary>
        bool TryDecompress(ReadOnlySpan<byte> src, int maxOutput, out byte[] decompressed, out ZstdError error);
    }
}
