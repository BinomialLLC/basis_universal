// DdsFile.cs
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

// Rust: rust/tex-files/src/dds.rs & rust/tex-files/src/lib.rs (WriteError, check_blocks)

using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.Diagnostics;

namespace BasisUniversal.TexFiles
{
    /// <summary>
    /// Why a container writer (<see cref="DdsFile"/>, <see cref="Ktx2File"/>) could not build a file from its arguments.
    /// Rust: <c>tex_files::WriteError</c>
    /// </summary>
    public enum TexWriteErrorKind
    {
        /// <summary>No error.</summary>
        None = 0,
        /// <summary>The width or height is 0.</summary>
        ZeroDimension = 1,
        /// <summary>The block data does not have the size the dimensions require.</summary>
        BlockDataLength = 2,
        /// <summary>A size or offset does not fit the container's header fields.</summary>
        TooLarge = 3,
        /// <summary>The <c>KTXwriter</c> string contains a NUL byte.</summary>
        WriterContainsNul = 4,
        /// <summary>The images of a <c>.dds</c> file are inconsistent.</summary>
        Inconsistent = 5,
        /// <summary>The output buffer could not be allocated.</summary>
        OutOfMemory = 6,
    }

    /// <summary>
    /// Structured error returned by <see cref="DdsFile"/> and <see cref="Ktx2File"/> writers.
    /// Rust: <c>tex_files::WriteError</c>
    /// </summary>
    public readonly struct TexWriteError : IEquatable<TexWriteError>
    {
        /// <summary>No error sentinel.</summary>
        public static readonly TexWriteError Ok = default;

        /// <summary>The error variant.</summary>
        public TexWriteErrorKind Kind { get; }

        /// <summary>Image width (for <see cref="TexWriteErrorKind.ZeroDimension"/>).</summary>
        public uint Width { get; }

        /// <summary>Image height (for <see cref="TexWriteErrorKind.ZeroDimension"/>).</summary>
        public uint Height { get; }

        /// <summary>Expected block data length (for <see cref="TexWriteErrorKind.BlockDataLength"/>).</summary>
        public ulong Expected { get; }

        /// <summary>Actual block data length (for <see cref="TexWriteErrorKind.BlockDataLength"/>).</summary>
        public ulong Actual { get; }

        /// <summary>Detail message (for <see cref="TexWriteErrorKind.Inconsistent"/>).</summary>
        public string? Detail { get; }

        private TexWriteError(
            TexWriteErrorKind kind,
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

        /// <summary>True when <see cref="Kind"/> is <see cref="TexWriteErrorKind.None"/>.</summary>
        public bool IsOk => Kind == TexWriteErrorKind.None;

        /// <summary>Creates a <see cref="TexWriteErrorKind.ZeroDimension"/> error.</summary>
        public static TexWriteError ZeroDimension(uint width, uint height) =>
            new TexWriteError(TexWriteErrorKind.ZeroDimension, width: width, height: height);

        /// <summary>Creates a <see cref="TexWriteErrorKind.BlockDataLength"/> error.</summary>
        public static TexWriteError BlockDataLength(ulong expected, ulong actual) =>
            new TexWriteError(TexWriteErrorKind.BlockDataLength, expected: expected, actual: actual);

        /// <summary>Creates a <see cref="TexWriteErrorKind.TooLarge"/> error.</summary>
        public static TexWriteError TooLarge() =>
            new TexWriteError(TexWriteErrorKind.TooLarge);

        /// <summary>Creates a <see cref="TexWriteErrorKind.WriterContainsNul"/> error.</summary>
        public static TexWriteError WriterContainsNul() =>
            new TexWriteError(TexWriteErrorKind.WriterContainsNul);

        /// <summary>Creates an <see cref="TexWriteErrorKind.Inconsistent"/> error.</summary>
        public static TexWriteError Inconsistent(string what) =>
            new TexWriteError(TexWriteErrorKind.Inconsistent, detail: what ?? string.Empty);

        /// <summary>Creates an <see cref="TexWriteErrorKind.OutOfMemory"/> error.</summary>
        public static TexWriteError OutOfMemory() =>
            new TexWriteError(TexWriteErrorKind.OutOfMemory);

        /// <inheritdoc />
        public override string ToString()
        {
            switch (Kind)
            {
                case TexWriteErrorKind.None:
                    return "ok";
                case TexWriteErrorKind.ZeroDimension:
                    return FormattableString.Invariant($"invalid image size {Width}x{Height}");
                case TexWriteErrorKind.BlockDataLength:
                    return FormattableString.Invariant($"block data is {Actual} bytes, the image needs {Expected}");
                case TexWriteErrorKind.TooLarge:
                    return "the image is too large for the container's header fields";
                case TexWriteErrorKind.WriterContainsNul:
                    return "the KTXwriter string contains a NUL byte";
                case TexWriteErrorKind.Inconsistent:
                    return FormattableString.Invariant($"inconsistent images: {Detail}");
                case TexWriteErrorKind.OutOfMemory:
                    return "out of memory";
                default:
                    return "unknown texture write error";
            }
        }

        /// <inheritdoc />
        public bool Equals(TexWriteError other) =>
            Kind == other.Kind
            && Width == other.Width
            && Height == other.Height
            && Expected == other.Expected
            && Actual == other.Actual
            && string.Equals(Detail, other.Detail, StringComparison.Ordinal);

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is TexWriteError other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode() => HashCode.Combine(Kind, Width, Height, Expected, Actual, Detail);

        /// <summary>Value equality.</summary>
        public static bool operator ==(TexWriteError left, TexWriteError right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(TexWriteError left, TexWriteError right) => !left.Equals(right);
    }

    /// <summary>
    /// One mip level of a <c>.dds</c> array element: <c>(Width, Height, Blocks)</c>.
    /// Rust: element entry of <c>tex_files::dds::DdsElement</c>
    /// </summary>
    public readonly struct DdsLevel
    {
        /// <summary>Mip width in pixels.</summary>
        public uint Width { get; }

        /// <summary>Mip height in pixels.</summary>
        public uint Height { get; }

        /// <summary>Raw 16-byte BC7 blocks for this mip level in raster order.</summary>
        public ReadOnlyMemory<byte> Blocks { get; }

        /// <summary>Creates a new <see cref="DdsLevel"/>.</summary>
        public DdsLevel(uint width, uint height, ReadOnlyMemory<byte> blocks)
        {
            Width = width;
            Height = height;
            Blocks = blocks;
        }
    }

    /// <summary>
    /// BC7 <c>.dds</c> writers in two header flavours:
    /// <list type="bullet">
    /// <item><description><c>basisu -unpack</c> flavour (<see cref="BuildHeader"/>, <see cref="TryWriteDds"/>)</description></item>
    /// <item><description><c>basisu_pack</c> flavour (<see cref="TryBuildPackHeader"/>, <see cref="TryWritePackDds"/>)</description></item>
    /// </list>
    /// Rust: <c>tex_files::dds</c>
    /// </summary>
    public static class DdsFile
    {
        /// <summary>Total header size in bytes (4-byte magic + 124-byte DDS_HEADER + 20-byte DDS_HEADER_DXT10).</summary>
        public const int DDS_DX10_HEADER_SIZE = 148;

        /// <summary><c>DXGI_FORMAT_BC7_UNORM</c> (98).</summary>
        public const uint DXGI_BC7_UNORM = 98u;

        /// <summary><c>DXGI_FORMAT_BC7_UNORM_SRGB</c> (99).</summary>
        public const uint DXGI_BC7_UNORM_SRGB = 99u;

        private const uint DDS_MAGIC = 0x20534444u; // "DDS " little-endian
        private const uint DX10_FOURCC = 0x30315844u; // "DX10" little-endian
        private const uint DDSD_CAPS = 0x1u;
        private const uint DDSD_HEIGHT = 0x2u;
        private const uint DDSD_WIDTH = 0x4u;
        private const uint DDSD_PIXELFORMAT = 0x1000u;
        private const uint DDSD_MIPMAPCOUNT = 0x2_0000u;
        private const uint DDSD_LINEARSIZE = 0x8_0000u;
        private const uint DDSCAPS_COMPLEX = 0x8u;
        private const uint DDSCAPS_TEXTURE = 0x1000u;
        private const uint DDSCAPS_MIPMAP = 0x40_0000u;
        private const uint DDSCAPS2_CUBEMAP = 0x200u;
        // Matches basisu's tinydds.h TINYDDS_DDSCAPS2_CUBEMAP_ALL (0xFC000) for byte-compatibility with basisu -unpack.
        private const uint DDSCAPS2_CUBEMAP_ALL = 0xF_C000u;
        private const uint DDPF_FOURCC = 0x4u;
        private const uint RESOURCE_DIMENSION_TEXTURE2D = 3u;
        private const uint RESOURCE_MISC_TEXTURECUBE = 0x4u;

        private struct HeaderFields
        {
            public uint Flags;
            public uint Width;
            public uint Height;
            public uint PitchOrLinearSize;
            public uint Levels;
            public uint Caps;
            public uint Caps2;
            public uint Dxgi;
            public uint Misc;
            public uint ArraySize;
        }

        internal static uint DivCeil4(uint v) => (uint)(((ulong)v + 3ul) >> 2);

        /// <summary>
        /// Validates that <paramref name="actualLength"/> equals <c>ceil(width / 4) * ceil(height / 4) * 16</c>
        /// for non-zero <paramref name="width"/> and <paramref name="height"/>.
        /// Rust: <c>tex_files::check_blocks</c>
        /// </summary>
        internal static bool CheckBlocks4x4(uint width, uint height, int actualLength, out TexWriteError error)
        {
            if (width == 0u || height == 0u)
            {
                error = TexWriteError.ZeroDimension(width, height);
                return false;
            }

            ulong bx = DivCeil4(width);
            ulong by = DivCeil4(height);
            // bx <= 2^30, by <= 2^30 -> bx * by <= 2^60, * 16 <= 2^64 (check overflow explicitly).
            ulong blocks = bx * by;
            if (blocks > ulong.MaxValue / 16ul)
            {
                error = TexWriteError.TooLarge();
                return false;
            }

            ulong expected = blocks * 16ul;
            ulong actual = (ulong)actualLength;
            if (expected != actual)
            {
                error = TexWriteError.BlockDataLength(expected, actual);
                return false;
            }

            error = TexWriteError.Ok;
            return true;
        }

        private static uint Bc7Dxgi(bool srgb) => srgb ? DXGI_BC7_UNORM_SRGB : DXGI_BC7_UNORM;

        private static void WriteHeader(Span<byte> dst, in HeaderFields f)
        {
            Debug.Assert(dst.Length >= DDS_DX10_HEADER_SIZE);
            dst.Slice(0, DDS_DX10_HEADER_SIZE).Clear();

            BinaryPrimitives.WriteUInt32LittleEndian(dst.Slice(0, 4), DDS_MAGIC);
            BinaryPrimitives.WriteUInt32LittleEndian(dst.Slice(4, 4), 124u);
            BinaryPrimitives.WriteUInt32LittleEndian(dst.Slice(8, 4), f.Flags);
            BinaryPrimitives.WriteUInt32LittleEndian(dst.Slice(12, 4), f.Height);
            BinaryPrimitives.WriteUInt32LittleEndian(dst.Slice(16, 4), f.Width);
            BinaryPrimitives.WriteUInt32LittleEndian(dst.Slice(20, 4), f.PitchOrLinearSize);
            // offset 24: dwDepth = 0
            BinaryPrimitives.WriteUInt32LittleEndian(dst.Slice(28, 4), f.Levels);
            // offsets 32..75: dwReserved1[11] = 0
            BinaryPrimitives.WriteUInt32LittleEndian(dst.Slice(76, 4), 32u);
            BinaryPrimitives.WriteUInt32LittleEndian(dst.Slice(80, 4), DDPF_FOURCC);
            BinaryPrimitives.WriteUInt32LittleEndian(dst.Slice(84, 4), DX10_FOURCC);
            // offsets 88..107: RGBBitCount + masks = 0
            BinaryPrimitives.WriteUInt32LittleEndian(dst.Slice(108, 4), f.Caps);
            BinaryPrimitives.WriteUInt32LittleEndian(dst.Slice(112, 4), f.Caps2);
            // offsets 116..127: dwCaps3, dwCaps4, dwReserved2 = 0
            BinaryPrimitives.WriteUInt32LittleEndian(dst.Slice(128, 4), f.Dxgi);
            BinaryPrimitives.WriteUInt32LittleEndian(dst.Slice(132, 4), RESOURCE_DIMENSION_TEXTURE2D);
            BinaryPrimitives.WriteUInt32LittleEndian(dst.Slice(136, 4), f.Misc);
            BinaryPrimitives.WriteUInt32LittleEndian(dst.Slice(140, 4), f.ArraySize);
            // offset 144: miscFlags2 = 0
        }

        /// <summary>
        /// Builds the 148-byte DDS + DX10 header of a BC7 texture, <c>basisu -unpack</c> flavour.
        /// Rust: <c>tex_files::dds::dds_header</c>
        /// </summary>
        public static byte[] BuildHeader(uint width, uint height, uint levels, uint arraySize, bool cubemap, bool srgb)
        {
            var fields = new HeaderFields
            {
                Flags = DDSD_CAPS | DDSD_PIXELFORMAT | DDSD_MIPMAPCOUNT | DDSD_WIDTH | DDSD_HEIGHT,
                Width = width,
                Height = height,
                PitchOrLinearSize = 0u,
                Levels = levels,
                Caps = DDSCAPS_TEXTURE | DDSCAPS_COMPLEX | DDSCAPS_MIPMAP,
                Caps2 = cubemap ? (DDSCAPS2_CUBEMAP | DDSCAPS2_CUBEMAP_ALL) : 0u,
                Dxgi = Bc7Dxgi(srgb),
                Misc = cubemap ? RESOURCE_MISC_TEXTURECUBE : 0u,
                ArraySize = arraySize < 1u ? 1u : arraySize,
            };

            byte[] header = new byte[DDS_DX10_HEADER_SIZE];
            WriteHeader(header, in fields);
            return header;
        }

        /// <summary>
        /// Builds a complete BC7 <c>.dds</c> file, <c>basisu -unpack</c> flavour.
        /// <paramref name="elements"/> are the array elements (6 per cube for a cubemap), all with matching level count and mip dimensions.
        /// Rust: <c>tex_files::dds::dds_file</c>
        /// </summary>
        public static bool TryWriteDds(
            IReadOnlyList<IReadOnlyList<DdsLevel>> elements,
            bool cubemap,
            bool srgb,
            out byte[] dds,
            out TexWriteError error)
        {
            dds = Array.Empty<byte>();
            error = TexWriteError.Ok;

            if (elements is null || elements.Count == 0)
            {
                error = TexWriteError.Inconsistent("no images");
                return false;
            }

            IReadOnlyList<DdsLevel> first = elements[0];
            if (first is null || first.Count == 0)
            {
                error = TexWriteError.Inconsistent("no levels");
                return false;
            }

            uint w = first[0].Width;
            uint h = first[0].Height;
            uint levels = (uint)first.Count;

            for (int eIdx = 0; eIdx < elements.Count; eIdx++)
            {
                IReadOnlyList<DdsLevel> e = elements[eIdx];
                if (e is null || e.Count != first.Count || e[0].Width != w || e[0].Height != h)
                {
                    error = TexWriteError.Inconsistent("the array elements differ in size or level count");
                    return false;
                }
            }

            uint n = (uint)elements.Count;
            uint slices;
            if (cubemap)
            {
                if (n % 6u != 0u)
                {
                    error = TexWriteError.Inconsistent("a cubemap needs 6 faces per cube");
                    return false;
                }
                slices = n / 6u;
            }
            else
            {
                slices = n;
            }

            long payload = 0L;
            for (int eIdx = 0; eIdx < elements.Count; eIdx++)
            {
                IReadOnlyList<DdsLevel> e = elements[eIdx];
                for (int i = 0; i < e.Count; i++)
                {
                    DdsLevel lvl = e[i];
                    uint ew = i >= 32 ? 0u : (w >> i);
                    uint eh = i >= 32 ? 0u : (h >> i);
                    if (ew == 0u) ew = 1u;
                    if (eh == 0u) eh = 1u;
                    ulong expectedBytes = (ulong)DivCeil4(ew) * (ulong)DivCeil4(eh) * 16ul;
                    if (lvl.Width != ew || lvl.Height != eh || (ulong)lvl.Blocks.Length != expectedBytes)
                    {
                        error = TexWriteError.Inconsistent("a level's size or block count doesn't match its mip level");
                        return false;
                    }

                    payload += lvl.Blocks.Length;
                    if (payload > int.MaxValue - DDS_DX10_HEADER_SIZE)
                    {
                        error = TexWriteError.OutOfMemory();
                        return false;
                    }
                }
            }

            byte[] outBuf;
            try
            {
                outBuf = new byte[DDS_DX10_HEADER_SIZE + (int)payload];
            }
            catch (OutOfMemoryException)
            {
                error = TexWriteError.OutOfMemory();
                return false;
            }

            var fields = new HeaderFields
            {
                Flags = DDSD_CAPS | DDSD_PIXELFORMAT | DDSD_MIPMAPCOUNT | DDSD_WIDTH | DDSD_HEIGHT,
                Width = w,
                Height = h,
                PitchOrLinearSize = 0u,
                Levels = levels,
                Caps = DDSCAPS_TEXTURE | DDSCAPS_COMPLEX | DDSCAPS_MIPMAP,
                Caps2 = cubemap ? (DDSCAPS2_CUBEMAP | DDSCAPS2_CUBEMAP_ALL) : 0u,
                Dxgi = Bc7Dxgi(srgb),
                Misc = cubemap ? RESOURCE_MISC_TEXTURECUBE : 0u,
                ArraySize = slices < 1u ? 1u : slices,
            };
            WriteHeader(outBuf, in fields);

            int pos = DDS_DX10_HEADER_SIZE;
            for (int eIdx = 0; eIdx < elements.Count; eIdx++)
            {
                IReadOnlyList<DdsLevel> e = elements[eIdx];
                for (int i = 0; i < e.Count; i++)
                {
                    ReadOnlySpan<byte> blk = e[i].Blocks.Span;
                    blk.CopyTo(outBuf.AsSpan(pos));
                    pos += blk.Length;
                }
            }

            dds = outBuf;
            return true;
        }

        /// <summary>
        /// Builds the 148-byte DDS + DX10 header of a one-level 2D BC7 texture, <c>basisu_pack</c> flavour.
        /// Rust: <c>tex_files::dds::pack_dds_header</c>
        /// </summary>
        public static bool TryBuildPackHeader(uint width, uint height, bool srgb, out byte[] header, out TexWriteError error)
        {
            header = Array.Empty<byte>();
            error = TexWriteError.Ok;

            if (width == 0u || height == 0u)
            {
                error = TexWriteError.ZeroDimension(width, height);
                return false;
            }

            ulong bx = DivCeil4(width);
            ulong by = DivCeil4(height);
            ulong blocks = bx * by;
            if (blocks > uint.MaxValue / 16u)
            {
                error = TexWriteError.TooLarge();
                return false;
            }

            uint linearSize = (uint)(blocks * 16ul);
            var fields = new HeaderFields
            {
                Flags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT | DDSD_LINEARSIZE,
                Width = width,
                Height = height,
                PitchOrLinearSize = linearSize,
                Levels = 1u,
                Caps = DDSCAPS_TEXTURE,
                Caps2 = 0u,
                Dxgi = Bc7Dxgi(srgb),
                Misc = 0u,
                ArraySize = 1u,
            };

            header = new byte[DDS_DX10_HEADER_SIZE];
            WriteHeader(header, in fields);
            return true;
        }

        /// <summary>
        /// Builds a complete one-level 2D BC7 <c>.dds</c> file, <c>basisu_pack</c> flavour.
        /// Rust: <c>tex_files::dds::pack_dds_file</c>
        /// </summary>
        public static bool TryWritePackDds(
            uint width,
            uint height,
            bool srgb,
            ReadOnlySpan<byte> blocks,
            out byte[] dds,
            out TexWriteError error)
        {
            dds = Array.Empty<byte>();
            if (!CheckBlocks4x4(width, height, blocks.Length, out error))
                return false;

            if (!TryBuildPackHeader(width, height, srgb, out byte[] header, out error))
                return false;

            if (blocks.Length > int.MaxValue - DDS_DX10_HEADER_SIZE)
            {
                error = TexWriteError.OutOfMemory();
                return false;
            }

            byte[] outBuf;
            try
            {
                outBuf = new byte[DDS_DX10_HEADER_SIZE + blocks.Length];
            }
            catch (OutOfMemoryException)
            {
                error = TexWriteError.OutOfMemory();
                return false;
            }

            Buffer.BlockCopy(header, 0, outBuf, 0, DDS_DX10_HEADER_SIZE);
            blocks.CopyTo(outBuf.AsSpan(DDS_DX10_HEADER_SIZE));
            dds = outBuf;
            error = TexWriteError.Ok;
            return true;
        }
    }
}
