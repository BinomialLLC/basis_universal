// PngWriter.cs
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

// Rust: rust/xuastc-dec-cli/src/png.rs (zero-dependency stored-DEFLATE PNG writer, CRC-32, Adler-32)

using System;
using System.Buffers.Binary;
using System.Diagnostics;

namespace BasisUniversal.TexFiles
{
    /// <summary>
    /// Incremental CRC-32 (IEEE 802.3, reflected polynomial <c>0xEDB88320</c>), as used by PNG chunks.
    /// Rust: <c>png::Crc32</c>
    /// </summary>
    public struct Crc32
    {
        private static readonly uint[] s_table = MakeCrcTable();

        private uint _state;

        private Crc32(uint state)
        {
            _state = state;
        }

        private static uint[] MakeCrcTable()
        {
            uint[] table = new uint[256];
            unchecked
            {
                for (uint n = 0u; n < 256u; n++)
                {
                    uint c = n;
                    for (int k = 0; k < 8; k++)
                        c = (c & 1u) != 0u ? (0xEDB8_8320u ^ (c >> 1)) : (c >> 1);
                    table[n] = c;
                }
            }
            return table;
        }

        /// <summary>Exposes the 256-entry lookup table for verification tests.</summary>
        internal static uint TableEntry(int index) => s_table[index];

        /// <summary>Creates a fresh CRC-32 state (<c>0xFFFFFFFF</c>).</summary>
        public static Crc32 Create() => new Crc32(0xFFFF_FFFFu);

        /// <summary>Feeds bytes into the CRC.</summary>
        public void Update(ReadOnlySpan<byte> data)
        {
            uint c = _state;
            uint[] table = s_table;
            unchecked
            {
                for (int i = 0; i < data.Length; i++)
                    c = table[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
            }
            _state = c;
        }

        /// <summary>Finalizes and returns the CRC-32 value.</summary>
        public readonly uint Finish() => unchecked(_state ^ 0xFFFF_FFFFu);

        /// <summary>Computes the CRC-32 of <paramref name="data"/> in one shot.</summary>
        public static uint Compute(ReadOnlySpan<byte> data)
        {
            Crc32 c = Create();
            c.Update(data);
            return c.Finish();
        }
    }

    /// <summary>
    /// Incremental Adler-32 (RFC 1950), the zlib stream checksum.
    /// Rust: <c>png::Adler32</c>
    /// </summary>
    public struct Adler32
    {
        private const uint ADLER_MOD = 65521u;
        private const int ADLER_NMAX = 5552;

        private uint _a;
        private uint _b;

        private Adler32(uint a, uint b)
        {
            _a = a;
            _b = b;
        }

        /// <summary>Creates a fresh Adler-32 state (value 1).</summary>
        public static Adler32 Create() => new Adler32(1u, 0u);

        /// <summary>Feeds bytes into the checksum.</summary>
        public void Update(ReadOnlySpan<byte> data)
        {
            uint a = _a;
            uint b = _b;
            int pos = 0;
            while (pos < data.Length)
            {
                int count = data.Length - pos;
                if (count > ADLER_NMAX)
                    count = ADLER_NMAX;
                int end = pos + count;
                for (int i = pos; i < end; i++)
                {
                    a += data[i];
                    b += a;
                }
                a %= ADLER_MOD;
                b %= ADLER_MOD;
                pos = end;
            }
            _a = a;
            _b = b;
        }

        /// <summary>Finalizes and returns the Adler-32 value.</summary>
        public readonly uint Finish() => unchecked((_b << 16) | _a);

        /// <summary>Computes the Adler-32 of <paramref name="data"/> in one shot.</summary>
        public static uint Compute(ReadOnlySpan<byte> data)
        {
            Adler32 a = Create();
            a.Update(data);
            return a.Finish();
        }
    }

    /// <summary>
    /// Pixel layout of the input buffer (8 bits per channel, tightly packed rows, top row first).
    /// Rust: <c>png::PngColor</c>
    /// </summary>
    public enum PngColor
    {
        /// <summary>R, G, B (PNG colour type 2).</summary>
        Rgb8 = 2,
        /// <summary>R, G, B, A, straight alpha (PNG colour type 6).</summary>
        Rgba8 = 6,
    }

    /// <summary>
    /// Why a PNG could not be written.
    /// Rust: <c>png::PngError</c>
    /// </summary>
    public enum PngErrorKind
    {
        /// <summary>No error.</summary>
        None = 0,
        /// <summary>Width or height is zero.</summary>
        ZeroDimension = 1,
        /// <summary>Width or height exceeds <c>2^31 - 1</c>.</summary>
        DimensionTooLarge = 2,
        /// <summary>The pixel buffer length is not <c>width * height * channels</c>.</summary>
        PixelLength = 3,
        /// <summary>The image is too large to encode in memory.</summary>
        TooLarge = 4,
        /// <summary>The PNG file's buffer could not be allocated.</summary>
        OutOfMemory = 5,
        /// <summary>Writing the file failed.</summary>
        Io = 6,
    }

    /// <summary>
    /// Structured error returned by <see cref="PngWriter"/>.
    /// Rust: <c>png::PngError</c>
    /// </summary>
    public readonly struct PngError : IEquatable<PngError>
    {
        /// <summary>No error sentinel.</summary>
        public static readonly PngError Ok = default;

        /// <summary>The error variant.</summary>
        public PngErrorKind Kind { get; }

        /// <summary>Requested width (for dimension errors).</summary>
        public uint Width { get; }

        /// <summary>Requested height (for dimension errors).</summary>
        public uint Height { get; }

        /// <summary>Expected pixel buffer length (for <see cref="PngErrorKind.PixelLength"/>).</summary>
        public ulong Expected { get; }

        /// <summary>Actual pixel buffer length (for <see cref="PngErrorKind.PixelLength"/>).</summary>
        public ulong Actual { get; }

        /// <summary>I/O error message (for <see cref="PngErrorKind.Io"/>).</summary>
        public string? Detail { get; }

        private PngError(
            PngErrorKind kind,
            uint width = 0u,
            uint height = 0u,
            ulong expected = 0ul,
            ulong actual = 0ul,
            string? detail = null)
        {
            Kind = kind;
            Width = width;
            Height = height;
            Expected = expected;
            Actual = actual;
            Detail = detail;
        }

        /// <summary>True when <see cref="Kind"/> is <see cref="PngErrorKind.None"/>.</summary>
        public bool IsOk => Kind == PngErrorKind.None;

        /// <summary>Creates a <see cref="PngErrorKind.ZeroDimension"/> error.</summary>
        public static PngError ZeroDimension(uint width, uint height) =>
            new PngError(PngErrorKind.ZeroDimension, width: width, height: height);

        /// <summary>Creates a <see cref="PngErrorKind.DimensionTooLarge"/> error.</summary>
        public static PngError DimensionTooLarge(uint width, uint height) =>
            new PngError(PngErrorKind.DimensionTooLarge, width: width, height: height);

        /// <summary>Creates a <see cref="PngErrorKind.PixelLength"/> error.</summary>
        public static PngError PixelLength(ulong expected, ulong actual) =>
            new PngError(PngErrorKind.PixelLength, expected: expected, actual: actual);

        /// <summary>Creates a <see cref="PngErrorKind.TooLarge"/> error.</summary>
        public static PngError TooLarge() =>
            new PngError(PngErrorKind.TooLarge);

        /// <summary>Creates a <see cref="PngErrorKind.OutOfMemory"/> error.</summary>
        public static PngError OutOfMemory() =>
            new PngError(PngErrorKind.OutOfMemory);

        /// <summary>Creates an <see cref="PngErrorKind.Io"/> error.</summary>
        public static PngError Io(string message) =>
            new PngError(PngErrorKind.Io, detail: message ?? string.Empty);

        /// <inheritdoc />
        public override string ToString()
        {
            switch (Kind)
            {
                case PngErrorKind.None:
                    return "ok";
                case PngErrorKind.ZeroDimension:
                    return FormattableString.Invariant($"cannot write a {Width}x{Height} PNG (zero dimension)");
                case PngErrorKind.DimensionTooLarge:
                    return FormattableString.Invariant($"cannot write a {Width}x{Height} PNG (dimensions are limited to 2^31-1)");
                case PngErrorKind.PixelLength:
                    return FormattableString.Invariant($"pixel buffer is {Actual} bytes, expected {Expected}");
                case PngErrorKind.TooLarge:
                    return "image too large to encode as PNG on this target";
                case PngErrorKind.OutOfMemory:
                    return "out of memory";
                case PngErrorKind.Io:
                    return FormattableString.Invariant($"I/O error: {Detail}");
                default:
                    return "unknown PNG error";
            }
        }

        /// <inheritdoc />
        public bool Equals(PngError other) =>
            Kind == other.Kind
            && Width == other.Width
            && Height == other.Height
            && Expected == other.Expected
            && Actual == other.Actual
            && string.Equals(Detail, other.Detail, StringComparison.Ordinal);

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is PngError other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode() => HashCode.Combine(Kind, Width, Height, Expected, Actual, Detail);

        /// <summary>Value equality.</summary>
        public static bool operator ==(PngError left, PngError right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(PngError left, PngError right) => !left.Equals(right);
    }

    /// <summary>
    /// Zero-dependency pure managed stored-DEFLATE PNG writer (mirrors Rust <c>xuastc-dec-cli/src/png.rs</c> byte-for-byte).
    /// Writes PNG signature, <c>IHDR</c> (8-bit RGB or RGBA, no interlace), one or more <c>IDAT</c> chunks carrying
    /// RFC 1950 zlib / RFC 1951 stored-DEFLATE blocks with filter type 0 (None), and <c>IEND</c>.
    /// </summary>
    public static class PngWriter
    {
        private static readonly byte[] s_signature = { 0x89, (byte)'P', (byte)'N', (byte)'G', 0x0D, 0x0A, 0x1A, 0x0A };
        private static readonly byte[] s_chunkIhdr = { (byte)'I', (byte)'H', (byte)'D', (byte)'R' };
        private static readonly byte[] s_chunkIdat = { (byte)'I', (byte)'D', (byte)'A', (byte)'T' };
        private static readonly byte[] s_chunkIend = { (byte)'I', (byte)'E', (byte)'N', (byte)'D' };

        /// <summary>The 8-byte PNG file signature.</summary>
        public static ReadOnlySpan<byte> Signature => s_signature;

        /// <summary>Largest payload of one stored deflate block (LEN is a 16-bit field).</summary>
        public const int MAX_STORED_BLOCK = 65535;

        /// <summary>Largest <c>IDAT</c> chunk payload written (1 MiB).</summary>
        public const int MAX_IDAT_LEN = 1 << 20;

        /// <summary>Largest PNG width/height (<c>2^31 - 1</c>).</summary>
        public const uint PNG_MAX_DIM = 0x7FFF_FFFFu;

        /// <summary>Returns the number of bytes per pixel (3 for <see cref="PngColor.Rgb8"/>, 4 for <see cref="PngColor.Rgba8"/>).</summary>
        public static int Channels(PngColor color)
        {
            switch (color)
            {
                case PngColor.Rgb8: return 3;
                case PngColor.Rgba8: return 4;
                default: throw new ArgumentOutOfRangeException(nameof(color), color, "Unsupported PNG color type");
            }
        }

        private static byte ColorType(PngColor color)
        {
            switch (color)
            {
                case PngColor.Rgb8: return 2;
                case PngColor.Rgba8: return 6;
                default: throw new ArgumentOutOfRangeException(nameof(color), color, "Unsupported PNG color type");
            }
        }

        private static void WriteChunk(byte[] outBuf, ref int outPos, ReadOnlySpan<byte> kind, ReadOnlySpan<byte> data)
        {
            Debug.Assert(kind.Length == 4);
            Debug.Assert(data.Length <= MAX_IDAT_LEN);

            BinaryPrimitives.WriteUInt32BigEndian(outBuf.AsSpan(outPos, 4), (uint)data.Length);
            outPos += 4;
            kind.CopyTo(outBuf.AsSpan(outPos, 4));
            outPos += 4;
            if (!data.IsEmpty)
            {
                data.CopyTo(outBuf.AsSpan(outPos, data.Length));
                outPos += data.Length;
            }
            Crc32 crc = Crc32.Create();
            crc.Update(kind);
            crc.Update(data);
            BinaryPrimitives.WriteUInt32BigEndian(outBuf.AsSpan(outPos, 4), crc.Finish());
            outPos += 4;
        }

        private struct IdatWriter
        {
            private readonly byte[] _out;
            private readonly int _limit;
            private int _pos;
            private int _openStart; // -1 when no chunk is open

            public IdatWriter(byte[] outBuf, int startPos, int limit)
            {
                _out = outBuf;
                _pos = startPos;
                _limit = limit;
                _openStart = -1;
            }

            public readonly int Position => _pos;

            public void Write(ReadOnlySpan<byte> data)
            {
                while (!data.IsEmpty)
                {
                    if (_openStart < 0)
                    {
                        _openStart = _pos;
                        _out[_pos] = 0;
                        _out[_pos + 1] = 0;
                        _out[_pos + 2] = 0;
                        _out[_pos + 3] = 0;
                        s_chunkIdat.CopyTo(_out.AsSpan(_pos + 4, 4));
                        _pos += 8;
                    }

                    int used = _pos - _openStart - 8;
                    int n = Math.Min(_limit - used, data.Length);
                    data.Slice(0, n).CopyTo(_out.AsSpan(_pos, n));
                    _pos += n;
                    data = data.Slice(n);

                    if (used + n == _limit)
                        Close();
                }
            }

            public void Close()
            {
                if (_openStart < 0)
                    return;

                int start = _openStart;
                _openStart = -1;
                int payload = _pos - start - 8;
                Debug.Assert(payload <= MAX_IDAT_LEN);

                BinaryPrimitives.WriteUInt32BigEndian(_out.AsSpan(start, 4), (uint)payload);
                uint crc = Crc32.Compute(_out.AsSpan(start + 4, 4 + payload));
                BinaryPrimitives.WriteUInt32BigEndian(_out.AsSpan(_pos, 4), crc);
                _pos += 4;
            }
        }

        private static long DivCeil(long a, long b) => (a + b - 1L) / b;

        /// <summary>
        /// Encodes an 8-bit RGB or RGBA image as PNG bytes with a custom maximum <c>IDAT</c> chunk length.
        /// Exposed internally for unit tests exercising multi-IDAT chunk splitting.
        /// </summary>
        internal static bool TryEncodeWithIdatLen(
            uint width,
            uint height,
            PngColor color,
            ReadOnlySpan<byte> pixels,
            int idatLen,
            out byte[] png,
            out PngError error)
        {
            png = Array.Empty<byte>();
            error = PngError.Ok;

            if (width == 0u || height == 0u)
            {
                error = PngError.ZeroDimension(width, height);
                return false;
            }
            if (width > PNG_MAX_DIM || height > PNG_MAX_DIM)
            {
                error = PngError.DimensionTooLarge(width, height);
                return false;
            }

            int channels = Channels(color);
            ulong expectedU64 = (ulong)width * (ulong)height * (ulong)channels;
            if (expectedU64 != (ulong)pixels.Length)
            {
                error = PngError.PixelLength(expectedU64, (ulong)pixels.Length);
                return false;
            }

            long w = width;
            long h = height;
            long rowBytesL = w * channels;
            long rawLenL = (rowBytesL + 1L) * h;
            if (rowBytesL > int.MaxValue - 1 || rawLenL > int.MaxValue)
            {
                error = PngError.TooLarge();
                return false;
            }

            int limit = idatLen < 1 ? 1 : (idatLen > MAX_IDAT_LEN ? MAX_IDAT_LEN : idatLen);
            long blocks = DivCeil(rawLenL, MAX_STORED_BLOCK);
            long zLen = blocks * 5L + rawLenL + 6L;
            long idatChunks = DivCeil(zLen, limit);
            long fileLenL = idatChunks * 12L + zLen + 45L;
            if (fileLenL > int.MaxValue)
            {
                error = PngError.TooLarge();
                return false;
            }

            byte[] outBuf;
            try
            {
                outBuf = new byte[(int)fileLenL];
            }
            catch (OutOfMemoryException)
            {
                error = PngError.OutOfMemory();
                return false;
            }

            int outPos = 0;
            s_signature.CopyTo(outBuf.AsSpan(outPos, 8));
            outPos += 8;

            Span<byte> ihdr = stackalloc byte[13];
            ihdr.Clear();
            BinaryPrimitives.WriteUInt32BigEndian(ihdr.Slice(0, 4), width);
            BinaryPrimitives.WriteUInt32BigEndian(ihdr.Slice(4, 4), height);
            ihdr[8] = 8; // bit depth
            ihdr[9] = ColorType(color);
            // ihdr[10..13] = 0 (deflate, filter method 0, no interlace)
            WriteChunk(outBuf, ref outPos, s_chunkIhdr, ihdr);

            var idat = new IdatWriter(outBuf, outPos, limit);
            Span<byte> zlibHeader = stackalloc byte[2];
            zlibHeader[0] = 0x78;
            zlibHeader[1] = 0x01;
            idat.Write(zlibHeader);

            Adler32 adler = Adler32.Create();
            int rawLen = (int)rawLenL;
            int rowBytes = (int)rowBytesL;
            int stride = rowBytes + 1;
            Span<byte> blockHdr = stackalloc byte[5];
            Span<byte> zeroByte = stackalloc byte[1];
            zeroByte[0] = 0;

            int pos = 0;
            while (pos < rawLen)
            {
                int n = Math.Min(rawLen - pos, MAX_STORED_BLOCK);
                ushort len = (ushort)n;
                ushort nlen = unchecked((ushort)~len);
                blockHdr[0] = (pos + n == rawLen) ? (byte)1 : (byte)0;
                BinaryPrimitives.WriteUInt16LittleEndian(blockHdr.Slice(1, 2), len);
                BinaryPrimitives.WriteUInt16LittleEndian(blockHdr.Slice(3, 2), nlen);
                idat.Write(blockHdr);

                int p = pos;
                int end = pos + n;
                while (p < end)
                {
                    int row = p / stride;
                    int col = p % stride;
                    if (col == 0)
                    {
                        adler.Update(zeroByte);
                        idat.Write(zeroByte);
                        p += 1;
                    }
                    else
                    {
                        int segLen = Math.Min(stride - col, end - p);
                        int off = row * rowBytes + col - 1;
                        ReadOnlySpan<byte> seg = pixels.Slice(off, segLen);
                        adler.Update(seg);
                        idat.Write(seg);
                        p += segLen;
                    }
                }

                pos += n;
            }

            Span<byte> adlerBytes = stackalloc byte[4];
            BinaryPrimitives.WriteUInt32BigEndian(adlerBytes, adler.Finish());
            idat.Write(adlerBytes);
            idat.Close();

            outPos = idat.Position;
            WriteChunk(outBuf, ref outPos, s_chunkIend, ReadOnlySpan<byte>.Empty);
            Debug.Assert(outPos == outBuf.Length);

            png = outBuf;
            return true;
        }

        /// <summary>Encodes an 8-bit RGB or RGBA image (tightly packed rows, top row first) as PNG bytes.</summary>
        public static bool TryEncodePng(
            uint width,
            uint height,
            PngColor color,
            ReadOnlySpan<byte> pixels,
            out byte[] png,
            out PngError error)
        {
            return TryEncodeWithIdatLen(width, height, color, pixels, MAX_IDAT_LEN, out png, out error);
        }

        /// <summary>Encodes an image and writes it to <paramref name="path"/> atomically.</summary>
        public static bool TryWritePngFile(
            string path,
            uint width,
            uint height,
            PngColor color,
            ReadOnlySpan<byte> pixels,
            out PngError error)
        {
            if (!TryEncodePng(width, height, color, pixels, out byte[] bytes, out error))
                return false;

            if (!AtomicFile.TryWriteAllBytes(path, bytes, out string? ioErr))
            {
                error = PngError.Io(ioErr ?? "I/O error");
                return false;
            }

            error = PngError.Ok;
            return true;
        }
    }
}
