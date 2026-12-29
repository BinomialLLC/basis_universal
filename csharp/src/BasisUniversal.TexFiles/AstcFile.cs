// AstcFile.cs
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

// Rust: rust/tex-files/src/astc_file.rs

using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Runtime.CompilerServices;

[assembly: InternalsVisibleTo("BasisUniversal.Tests")]

namespace BasisUniversal.TexFiles
{
    /// <summary>
    /// Why an <c>.astc</c> file (or an <see cref="AstcFile.TryCreate"/> request) was rejected.
    /// Rust: <c>tex_files::astc_file::AstcFileError</c>
    /// </summary>
    public enum AstcFileErrorKind
    {
        /// <summary>No error.</summary>
        None = 0,
        /// <summary>The file is shorter than the 16-byte header.</summary>
        TooShort = 1,
        /// <summary>The first four bytes are not the <c>.astc</c> magic.</summary>
        BadMagic = 2,
        /// <summary>The block size is not one of the 14 2D ASTC block sizes (or block depth != 1).</summary>
        InvalidBlockSize = 3,
        /// <summary>The image width or height is zero.</summary>
        ZeroDimension = 4,
        /// <summary>The image depth is not 1 (0 is invalid, &gt;1 is 3D).</summary>
        UnsupportedDepth = 5,
        /// <summary>A dimension does not fit the 24-bit header field.</summary>
        DimensionTooLarge = 6,
        /// <summary>The block data length does not match the header.</summary>
        DataLength = 7,
        /// <summary>Reading or writing the file failed.</summary>
        Io = 8,
        /// <summary>Buffer allocation ran out of memory.</summary>
        OutOfMemory = 9,
    }

    /// <summary>
    /// Structured error returned by <see cref="AstcFile"/> operations.
    /// Rust: <c>tex_files::astc_file::AstcFileError</c>
    /// </summary>
    public readonly struct AstcFileError : IEquatable<AstcFileError>
    {
        /// <summary>No error sentinel.</summary>
        public static readonly AstcFileError Ok = default;

        /// <summary>The error variant.</summary>
        public AstcFileErrorKind Kind { get; }

        /// <summary>Actual file length (for <see cref="AstcFileErrorKind.TooShort"/>).</summary>
        public int Len { get; }

        /// <summary>First 4 bytes found (for <see cref="AstcFileErrorKind.BadMagic"/>), packed little-endian.</summary>
        public uint FoundMagic { get; }

        /// <summary>Block width (for <see cref="AstcFileErrorKind.InvalidBlockSize"/>).</summary>
        public byte BlockWidth { get; }

        /// <summary>Block height (for <see cref="AstcFileErrorKind.InvalidBlockSize"/>).</summary>
        public byte BlockHeight { get; }

        /// <summary>Block depth (for <see cref="AstcFileErrorKind.InvalidBlockSize"/>).</summary>
        public byte BlockDepth { get; }

        /// <summary>Image width (for <see cref="AstcFileErrorKind.ZeroDimension"/> / <see cref="AstcFileErrorKind.DimensionTooLarge"/>).</summary>
        public uint Width { get; }

        /// <summary>Image height (for <see cref="AstcFileErrorKind.ZeroDimension"/> / <see cref="AstcFileErrorKind.DimensionTooLarge"/>).</summary>
        public uint Height { get; }

        /// <summary>Image depth (for <see cref="AstcFileErrorKind.UnsupportedDepth"/>).</summary>
        public uint Depth { get; }

        /// <summary>Expected block data length in bytes (for <see cref="AstcFileErrorKind.DataLength"/>).</summary>
        public ulong Expected { get; }

        /// <summary>Actual block data length in bytes (for <see cref="AstcFileErrorKind.DataLength"/>).</summary>
        public ulong Actual { get; }

        /// <summary>I/O error message (for <see cref="AstcFileErrorKind.Io"/>).</summary>
        public string? Detail { get; }

        private AstcFileError(
            AstcFileErrorKind kind,
            int len = 0,
            uint foundMagic = 0u,
            byte blockWidth = 0,
            byte blockHeight = 0,
            byte blockDepth = 0,
            uint width = 0u,
            uint height = 0u,
            uint depth = 0u,
            ulong expected = 0ul,
            ulong actual = 0ul,
            string? detail = null)
        {
            Kind = kind;
            Len = len;
            FoundMagic = foundMagic;
            BlockWidth = blockWidth;
            BlockHeight = blockHeight;
            BlockDepth = blockDepth;
            Width = width;
            Height = height;
            Depth = depth;
            Expected = expected;
            Actual = actual;
            Detail = detail;
        }

        /// <summary>True when <see cref="Kind"/> is <see cref="AstcFileErrorKind.None"/>.</summary>
        public bool IsOk => Kind == AstcFileErrorKind.None;

        /// <summary>Creates a <see cref="AstcFileErrorKind.TooShort"/> error.</summary>
        public static AstcFileError TooShort(int len) => new AstcFileError(AstcFileErrorKind.TooShort, len: len);

        /// <summary>Creates a <see cref="AstcFileErrorKind.BadMagic"/> error.</summary>
        public static AstcFileError BadMagic(byte m0, byte m1, byte m2, byte m3)
        {
            uint packed = unchecked((uint)m0 | ((uint)m1 << 8) | ((uint)m2 << 16) | ((uint)m3 << 24));
            return new AstcFileError(AstcFileErrorKind.BadMagic, foundMagic: packed);
        }

        /// <summary>Creates an <see cref="AstcFileErrorKind.InvalidBlockSize"/> error.</summary>
        public static AstcFileError InvalidBlockSize(byte width, byte height, byte depth) =>
            new AstcFileError(AstcFileErrorKind.InvalidBlockSize, blockWidth: width, blockHeight: height, blockDepth: depth);

        /// <summary>Creates a <see cref="AstcFileErrorKind.ZeroDimension"/> error.</summary>
        public static AstcFileError ZeroDimension(uint width, uint height) =>
            new AstcFileError(AstcFileErrorKind.ZeroDimension, width: width, height: height);

        /// <summary>Creates an <see cref="AstcFileErrorKind.UnsupportedDepth"/> error.</summary>
        public static AstcFileError UnsupportedDepth(uint depth) =>
            new AstcFileError(AstcFileErrorKind.UnsupportedDepth, depth: depth);

        /// <summary>Creates a <see cref="AstcFileErrorKind.DimensionTooLarge"/> error.</summary>
        public static AstcFileError DimensionTooLarge(uint width, uint height) =>
            new AstcFileError(AstcFileErrorKind.DimensionTooLarge, width: width, height: height);

        /// <summary>Creates a <see cref="AstcFileErrorKind.DataLength"/> error.</summary>
        public static AstcFileError DataLength(ulong expected, ulong actual) =>
            new AstcFileError(AstcFileErrorKind.DataLength, expected: expected, actual: actual);

        /// <summary>Creates an <see cref="AstcFileErrorKind.Io"/> error.</summary>
        public static AstcFileError Io(string message) =>
            new AstcFileError(AstcFileErrorKind.Io, detail: message ?? string.Empty);

        /// <summary>Creates an <see cref="AstcFileErrorKind.OutOfMemory"/> error.</summary>
        public static AstcFileError OutOfMemory() =>
            new AstcFileError(AstcFileErrorKind.OutOfMemory);

        /// <inheritdoc />
        public override string ToString()
        {
            switch (Kind)
            {
                case AstcFileErrorKind.None:
                    return "ok";
                case AstcFileErrorKind.TooShort:
                    return FormattableString.Invariant($"file is {Len} bytes, shorter than the {AstcFile.ASTC_HEADER_SIZE}-byte .astc header");
                case AstcFileErrorKind.BadMagic:
                    return FormattableString.Invariant(
                        $"bad .astc magic {FoundMagic & 0xFFu:X2} {(FoundMagic >> 8) & 0xFFu:X2} {(FoundMagic >> 16) & 0xFFu:X2} {(FoundMagic >> 24) & 0xFFu:X2} (expected 13 AB A1 5C)");
                case AstcFileErrorKind.InvalidBlockSize:
                    return FormattableString.Invariant(
                        $"unsupported ASTC block size {BlockWidth}x{BlockHeight}x{BlockDepth} (only the 14 2D sizes, depth 1, are supported)");
                case AstcFileErrorKind.ZeroDimension:
                    return FormattableString.Invariant($"invalid image size {Width}x{Height} (zero dimension)");
                case AstcFileErrorKind.UnsupportedDepth:
                    return FormattableString.Invariant($"unsupported image depth {Depth} (only 2D images, depth 1, are supported)");
                case AstcFileErrorKind.DimensionTooLarge:
                    return FormattableString.Invariant($"image size {Width}x{Height} does not fit the 24-bit .astc header fields");
                case AstcFileErrorKind.DataLength:
                    return Actual < Expected
                        ? FormattableString.Invariant($"truncated .astc block data: {Actual} bytes, expected {Expected}")
                        : FormattableString.Invariant($".astc block data is {Actual} bytes, expected {Expected} (trailing or wrong-size data)");
                case AstcFileErrorKind.Io:
                    return FormattableString.Invariant($"I/O error: {Detail}");
                case AstcFileErrorKind.OutOfMemory:
                    return "out of memory";
                default:
                    return "unknown .astc error";
            }
        }

        /// <inheritdoc />
        public bool Equals(AstcFileError other) =>
            Kind == other.Kind
            && Len == other.Len
            && FoundMagic == other.FoundMagic
            && BlockWidth == other.BlockWidth
            && BlockHeight == other.BlockHeight
            && BlockDepth == other.BlockDepth
            && Width == other.Width
            && Height == other.Height
            && Depth == other.Depth
            && Expected == other.Expected
            && Actual == other.Actual
            && string.Equals(Detail, other.Detail, StringComparison.Ordinal);

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is AstcFileError other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode()
        {
            var h = new HashCode();
            h.Add(Kind);
            h.Add(Len);
            h.Add(FoundMagic);
            h.Add(BlockWidth);
            h.Add(BlockHeight);
            h.Add(BlockDepth);
            h.Add(Width);
            h.Add(Height);
            h.Add(Depth);
            h.Add(Expected);
            h.Add(Actual);
            h.Add(Detail, StringComparer.Ordinal);
            return h.ToHashCode();
        }

        /// <summary>Value equality.</summary>
        public static bool operator ==(AstcFileError left, AstcFileError right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(AstcFileError left, AstcFileError right) => !left.Equals(right);
    }

    /// <summary>
    /// Validated 2D <c>.astc</c> image (ARM / <c>astcenc</c> container: 16-byte header + raw 16-byte physical ASTC blocks).
    /// Rust: <c>tex_files::astc_file::AstcFile</c>
    /// </summary>
    public sealed class AstcFile : IEquatable<AstcFile>
    {
        private static readonly byte[] s_magic = { 0x13, 0xAB, 0xA1, 0x5C };

        /// <summary>The 4-byte <c>.astc</c> file magic (<c>0x5CA1AB13</c> little-endian).</summary>
        public static ReadOnlySpan<byte> Magic => s_magic;

        /// <summary>Size of the <c>.astc</c> header in bytes.</summary>
        public const int ASTC_HEADER_SIZE = 16;

        /// <summary>Size of one physical ASTC block in bytes.</summary>
        public const int ASTC_BLOCK_SIZE = 16;

        /// <summary>Largest value a 24-bit header dimension field can hold (<c>2^24 - 1</c>).</summary>
        public const uint ASTC_MAX_DIM = 0x00FF_FFFFu;

        private static readonly (byte Width, byte Height)[] s_astc2dBlockSizes =
        {
            (4, 4),
            (5, 4),
            (5, 5),
            (6, 5),
            (6, 6),
            (8, 5),
            (8, 6),
            (8, 8),
            (10, 5),
            (10, 6),
            (10, 8),
            (10, 10),
            (12, 10),
            (12, 12),
        };

        /// <summary>The 14 valid 2D ASTC block sizes <c>(Width, Height)</c> per the ASTC specification.</summary>
        public static ReadOnlySpan<(byte Width, byte Height)> ASTC_2D_BLOCK_SIZES => s_astc2dBlockSizes;

        private readonly byte[] _blocks;

        /// <summary>Block width in texels (one of the 14 valid 2D ASTC sizes).</summary>
        public byte BlockWidth { get; }

        /// <summary>Block height in texels.</summary>
        public byte BlockHeight { get; }

        /// <summary>Image width in texels (<c>1..=ASTC_MAX_DIM</c>).</summary>
        public uint Width { get; }

        /// <summary>Image height in texels (<c>1..=ASTC_MAX_DIM</c>).</summary>
        public uint Height { get; }

        /// <summary>Number of block columns (<c>ceil(Width / BlockWidth)</c>).</summary>
        public uint BlocksX => BlocksFor(Width, BlockWidth);

        /// <summary>Number of block rows (<c>ceil(Height / BlockHeight)</c>).</summary>
        public uint BlocksY => BlocksFor(Height, BlockHeight);

        /// <summary>The raw physical block data (<c>BlocksX * BlocksY * 16</c> bytes, raster order).</summary>
        public ReadOnlySpan<byte> Blocks => _blocks;

        /// <summary>The raw physical block data as <see cref="ReadOnlyMemory{T}"/>.</summary>
        public ReadOnlyMemory<byte> BlocksMemory => _blocks;

        private AstcFile(byte blockWidth, byte blockHeight, uint width, uint height, byte[] blocks)
        {
            BlockWidth = blockWidth;
            BlockHeight = blockHeight;
            Width = width;
            Height = height;
            _blocks = blocks;
        }

        /// <summary>Returns <c>true</c> if <c>(w, h)</c> is one of the 14 valid 2D ASTC block sizes.</summary>
        public static bool IsValid2DBlockSize(byte w, byte h)
        {
            for (int i = 0; i < s_astc2dBlockSizes.Length; i++)
            {
                if (s_astc2dBlockSizes[i].Width == w && s_astc2dBlockSizes[i].Height == h)
                    return true;
            }
            return false;
        }

        /// <summary>Number of blocks needed to cover <paramref name="dim"/> texels with blocks of <paramref name="block"/> texels (<paramref name="block"/> &gt;= 1).</summary>
        public static uint BlocksFor(uint dim, byte block)
        {
            Debug.Assert(block >= 1);
            if (dim == 0u)
                return 0u;
            return (uint)(((ulong)dim + (ulong)block - 1ul) / (ulong)block);
        }

        /// <summary>
        /// Expected block data size in bytes for the given validated sizes.
        /// Uses <see cref="ulong"/> so 24-bit dimensions cannot overflow (at most <c>2^52</c>).
        /// </summary>
        public static ulong ExpectedDataLength(byte blockWidth, byte blockHeight, uint width, uint height)
        {
            return (ulong)BlocksFor(width, blockWidth) * (ulong)BlocksFor(height, blockHeight) * (ulong)ASTC_BLOCK_SIZE;
        }

        private static uint ReadU24(byte b0, byte b1, byte b2)
        {
            return (uint)b0 | ((uint)b1 << 8) | ((uint)b2 << 16);
        }

        private static bool ValidateDims(byte blockWidth, byte blockHeight, uint width, uint height, out AstcFileError error)
        {
            if (!IsValid2DBlockSize(blockWidth, blockHeight))
            {
                error = AstcFileError.InvalidBlockSize(blockWidth, blockHeight, 1);
                return false;
            }
            if (width == 0u || height == 0u)
            {
                error = AstcFileError.ZeroDimension(width, height);
                return false;
            }
            if (width > ASTC_MAX_DIM || height > ASTC_MAX_DIM)
            {
                error = AstcFileError.DimensionTooLarge(width, height);
                return false;
            }
            error = AstcFileError.Ok;
            return true;
        }

        /// <summary>
        /// Builds an <see cref="AstcFile"/> from its parts, validating block size, image dimensions (<c>1..=2^24-1</c>),
        /// and exact block data length (<c>BlocksX * BlocksY * 16</c>). Copies <paramref name="blocks"/>.
        /// </summary>
        public static bool TryCreate(
            byte blockWidth,
            byte blockHeight,
            uint width,
            uint height,
            ReadOnlySpan<byte> blocks,
            out AstcFile? file,
            out AstcFileError error)
        {
            file = null;
            if (!ValidateDims(blockWidth, blockHeight, width, height, out error))
                return false;

            ulong expected = ExpectedDataLength(blockWidth, blockHeight, width, height);
            ulong actual = (ulong)blocks.Length;
            if (actual != expected)
            {
                error = AstcFileError.DataLength(expected, actual);
                return false;
            }

            byte[] copy;
            try
            {
                copy = blocks.ToArray();
            }
            catch (OutOfMemoryException)
            {
                error = AstcFileError.OutOfMemory();
                return false;
            }

            file = new AstcFile(blockWidth, blockHeight, width, height, copy);
            error = AstcFileError.Ok;
            return true;
        }

        /// <summary>
        /// Parses an in-memory <c>.astc</c> file, validating header length, magic, 2D block size, depth == 1,
        /// non-zero width/height, and exact block data length before allocating.
        /// </summary>
        public static bool TryParse(ReadOnlySpan<byte> bytes, out AstcFile? file, out AstcFileError error)
        {
            file = null;
            if (bytes.Length < ASTC_HEADER_SIZE)
            {
                error = AstcFileError.TooShort(bytes.Length);
                return false;
            }

            if (bytes[0] != s_magic[0] || bytes[1] != s_magic[1] || bytes[2] != s_magic[2] || bytes[3] != s_magic[3])
            {
                error = AstcFileError.BadMagic(bytes[0], bytes[1], bytes[2], bytes[3]);
                return false;
            }

            byte bw = bytes[4];
            byte bh = bytes[5];
            byte bd = bytes[6];
            if (bd != 1 || !IsValid2DBlockSize(bw, bh))
            {
                error = AstcFileError.InvalidBlockSize(bw, bh, bd);
                return false;
            }

            uint width = ReadU24(bytes[7], bytes[8], bytes[9]);
            uint height = ReadU24(bytes[10], bytes[11], bytes[12]);
            uint depth = ReadU24(bytes[13], bytes[14], bytes[15]);
            if (depth != 1u)
            {
                error = AstcFileError.UnsupportedDepth(depth);
                return false;
            }

            if (!ValidateDims(bw, bh, width, height, out error))
                return false;

            ReadOnlySpan<byte> data = bytes.Slice(ASTC_HEADER_SIZE);
            ulong expected = ExpectedDataLength(bw, bh, width, height);
            ulong actual = (ulong)data.Length;
            if (actual != expected)
            {
                error = AstcFileError.DataLength(expected, actual);
                return false;
            }

            // Allocation happens only after the real input length is verified.
            byte[] copy;
            try
            {
                copy = data.ToArray();
            }
            catch (OutOfMemoryException)
            {
                error = AstcFileError.OutOfMemory();
                return false;
            }

            file = new AstcFile(bw, bh, width, height, copy);
            error = AstcFileError.Ok;
            return true;
        }

        /// <summary>Reads and parses an <c>.astc</c> file from disk.</summary>
        public static bool TryReadFile(string path, out AstcFile? file, out AstcFileError error)
        {
            file = null;
            if (string.IsNullOrEmpty(path))
            {
                error = AstcFileError.Io("path is null or empty");
                return false;
            }

            byte[] bytes;
            try
            {
                bytes = File.ReadAllBytes(path);
            }
            catch (OutOfMemoryException)
            {
                error = AstcFileError.OutOfMemory();
                return false;
            }
            catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException || ex is ArgumentException || ex is NotSupportedException)
            {
                error = AstcFileError.Io(ex.Message);
                return false;
            }

            return TryParse(bytes, out file, out error);
        }

        /// <summary>Serializes the image to <c>.astc</c> bytes (16-byte header + raw blocks).</summary>
        public byte[] ToBytes()
        {
            byte[] outBuf = new byte[ASTC_HEADER_SIZE + _blocks.Length];
            outBuf[0] = s_magic[0];
            outBuf[1] = s_magic[1];
            outBuf[2] = s_magic[2];
            outBuf[3] = s_magic[3];
            outBuf[4] = BlockWidth;
            outBuf[5] = BlockHeight;
            outBuf[6] = 1;
            outBuf[7] = unchecked((byte)Width);
            outBuf[8] = unchecked((byte)(Width >> 8));
            outBuf[9] = unchecked((byte)(Width >> 16));
            outBuf[10] = unchecked((byte)Height);
            outBuf[11] = unchecked((byte)(Height >> 8));
            outBuf[12] = unchecked((byte)(Height >> 16));
            outBuf[13] = 1;
            outBuf[14] = 0;
            outBuf[15] = 0;
            Buffer.BlockCopy(_blocks, 0, outBuf, ASTC_HEADER_SIZE, _blocks.Length);
            return outBuf;
        }

        /// <summary>Writes the image to disk as an <c>.astc</c> file atomically.</summary>
        public bool TryWriteFile(string path, out AstcFileError error)
        {
            byte[] bytes;
            try
            {
                bytes = ToBytes();
            }
            catch (OutOfMemoryException)
            {
                error = AstcFileError.OutOfMemory();
                return false;
            }

            if (!AtomicFile.TryWriteAllBytes(path, bytes, out string? ioErr))
            {
                error = AstcFileError.Io(ioErr ?? "I/O error");
                return false;
            }

            error = AstcFileError.Ok;
            return true;
        }

        /// <summary>Returns a fresh copy of the raw block bytes.</summary>
        public byte[] ToBlocksArray()
        {
            byte[] copy = new byte[_blocks.Length];
            Buffer.BlockCopy(_blocks, 0, copy, 0, _blocks.Length);
            return copy;
        }

        /// <summary>
        /// Gets the 16-byte physical block at block coordinates <c>(bx, by)</c>, or returns <c>false</c> if out of range.
        /// </summary>
        public bool TryGetBlock(uint bx, uint by, out ReadOnlySpan<byte> block)
        {
            uint blocksX = BlocksX;
            if (bx >= blocksX || by >= BlocksY)
            {
                block = default;
                return false;
            }

            ulong index = (ulong)by * (ulong)blocksX + (ulong)bx;
            ulong start = index * (ulong)ASTC_BLOCK_SIZE;
            if (start + (ulong)ASTC_BLOCK_SIZE > (ulong)_blocks.Length)
            {
                block = default;
                return false;
            }

            block = _blocks.AsSpan((int)start, ASTC_BLOCK_SIZE);
            return true;
        }

        /// <summary>Iterates over all blocks in raster order (x fastest), yielding <c>(Bx, By, Block)</c>.</summary>
        public IEnumerable<(uint Bx, uint By, ReadOnlyMemory<byte> Block)> EnumerateBlocks()
        {
            uint blocksX = BlocksX;
            int totalBlocks = _blocks.Length / ASTC_BLOCK_SIZE;
            for (int i = 0; i < totalBlocks; i++)
            {
                uint bx = (uint)((ulong)i % blocksX);
                uint by = (uint)((ulong)i / blocksX);
                yield return (bx, by, new ReadOnlyMemory<byte>(_blocks, i * ASTC_BLOCK_SIZE, ASTC_BLOCK_SIZE));
            }
        }

        /// <inheritdoc />
        public bool Equals(AstcFile? other)
        {
            if (ReferenceEquals(this, other))
                return true;
            if (other is null)
                return false;
            return BlockWidth == other.BlockWidth
                && BlockHeight == other.BlockHeight
                && Width == other.Width
                && Height == other.Height
                && _blocks.AsSpan().SequenceEqual(other._blocks);
        }

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is AstcFile other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode()
        {
            var h = new HashCode();
            h.Add(BlockWidth);
            h.Add(BlockHeight);
            h.Add(Width);
            h.Add(Height);
            h.Add(_blocks.Length);
            if (_blocks.Length > 0)
            {
                h.Add(_blocks[0]);
                h.Add(_blocks[_blocks.Length - 1]);
            }
            return h.ToHashCode();
        }
    }
}
