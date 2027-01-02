// Ktx2.cs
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

// Rust: rust/xuastc-dec/src/ktx2/mod.rs

using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.Text;

namespace BasisUniversal.XuastcDec.Ktx2
{
    /// <summary>Collects warnings during a parse.</summary>
    internal sealed class ParseState
    {
        public readonly List<Ktx2Warning> Warnings = new List<Ktx2Warning>();
        public bool OutOfMemory;

        public void Warn(Ktx2Warning warning)
        {
            if (OutOfMemory)
            {
                return;
            }
            try
            {
                Warnings.Add(warning);
            }
            catch (OutOfMemoryException)
            {
                OutOfMemory = true;
            }
        }
    }

    /// <summary>
    /// The 80-byte KTX2 header, field for field (all little-endian).
    /// C++: <c>ktx2_header</c>. Rust: <c>xuastc_dec::ktx2::Header</c>.
    /// </summary>
    public readonly struct Ktx2Header : IEquatable<Ktx2Header>
    {
        /// <summary><c>vkFormat</c> (0 for XUASTC).</summary>
        public uint VkFormat { get; }
        /// <summary><c>typeSize</c> (1).</summary>
        public uint TypeSize { get; }
        /// <summary><c>pixelWidth</c>.</summary>
        public uint PixelWidth { get; }
        /// <summary><c>pixelHeight</c>.</summary>
        public uint PixelHeight { get; }
        /// <summary><c>pixelDepth</c> (0).</summary>
        public uint PixelDepth { get; }
        /// <summary><c>layerCount</c> (0 = not an array).</summary>
        public uint LayerCount { get; }
        /// <summary><c>faceCount</c> (1 or 6).</summary>
        public uint FaceCount { get; }
        /// <summary><c>levelCount</c> (1..=16).</summary>
        public uint LevelCount { get; }
        /// <summary><c>supercompressionScheme</c>.</summary>
        public uint SupercompressionScheme { get; }
        /// <summary><c>dfdByteOffset</c>.</summary>
        public uint DfdByteOffset { get; }
        /// <summary><c>dfdByteLength</c>.</summary>
        public uint DfdByteLength { get; }
        /// <summary><c>kvdByteOffset</c>.</summary>
        public uint KvdByteOffset { get; }
        /// <summary><c>kvdByteLength</c>.</summary>
        public uint KvdByteLength { get; }
        /// <summary><c>sgdByteOffset</c>.</summary>
        public ulong SgdByteOffset { get; }
        /// <summary><c>sgdByteLength</c>.</summary>
        public ulong SgdByteLength { get; }

        /// <summary>Initializes a <see cref="Ktx2Header"/>.</summary>
        public Ktx2Header(
            uint vkFormat,
            uint typeSize,
            uint pixelWidth,
            uint pixelHeight,
            uint pixelDepth,
            uint layerCount,
            uint faceCount,
            uint levelCount,
            uint supercompressionScheme,
            uint dfdByteOffset,
            uint dfdByteLength,
            uint kvdByteOffset,
            uint kvdByteLength,
            ulong sgdByteOffset,
            ulong sgdByteLength)
        {
            VkFormat = vkFormat;
            TypeSize = typeSize;
            PixelWidth = pixelWidth;
            PixelHeight = pixelHeight;
            PixelDepth = pixelDepth;
            LayerCount = layerCount;
            FaceCount = faceCount;
            LevelCount = levelCount;
            SupercompressionScheme = supercompressionScheme;
            DfdByteOffset = dfdByteOffset;
            DfdByteLength = dfdByteLength;
            KvdByteOffset = kvdByteOffset;
            KvdByteLength = kvdByteLength;
            SgdByteOffset = sgdByteOffset;
            SgdByteLength = sgdByteLength;
        }

        internal static bool TryRead(ReadOnlySpan<byte> d, out Ktx2Header header)
        {
            if (d.Length < Ktx2.HeaderSize)
            {
                header = default;
                return false;
            }
            header = new Ktx2Header(
                vkFormat: BinaryPrimitives.ReadUInt32LittleEndian(d.Slice(12, 4)),
                typeSize: BinaryPrimitives.ReadUInt32LittleEndian(d.Slice(16, 4)),
                pixelWidth: BinaryPrimitives.ReadUInt32LittleEndian(d.Slice(20, 4)),
                pixelHeight: BinaryPrimitives.ReadUInt32LittleEndian(d.Slice(24, 4)),
                pixelDepth: BinaryPrimitives.ReadUInt32LittleEndian(d.Slice(28, 4)),
                layerCount: BinaryPrimitives.ReadUInt32LittleEndian(d.Slice(32, 4)),
                faceCount: BinaryPrimitives.ReadUInt32LittleEndian(d.Slice(36, 4)),
                levelCount: BinaryPrimitives.ReadUInt32LittleEndian(d.Slice(40, 4)),
                supercompressionScheme: BinaryPrimitives.ReadUInt32LittleEndian(d.Slice(44, 4)),
                dfdByteOffset: BinaryPrimitives.ReadUInt32LittleEndian(d.Slice(48, 4)),
                dfdByteLength: BinaryPrimitives.ReadUInt32LittleEndian(d.Slice(52, 4)),
                kvdByteOffset: BinaryPrimitives.ReadUInt32LittleEndian(d.Slice(56, 4)),
                kvdByteLength: BinaryPrimitives.ReadUInt32LittleEndian(d.Slice(60, 4)),
                sgdByteOffset: BinaryPrimitives.ReadUInt64LittleEndian(d.Slice(64, 8)),
                sgdByteLength: BinaryPrimitives.ReadUInt64LittleEndian(d.Slice(72, 8)));
            return true;
        }

        /// <inheritdoc />
        public bool Equals(Ktx2Header other) =>
            VkFormat == other.VkFormat
            && TypeSize == other.TypeSize
            && PixelWidth == other.PixelWidth
            && PixelHeight == other.PixelHeight
            && PixelDepth == other.PixelDepth
            && LayerCount == other.LayerCount
            && FaceCount == other.FaceCount
            && LevelCount == other.LevelCount
            && SupercompressionScheme == other.SupercompressionScheme
            && DfdByteOffset == other.DfdByteOffset
            && DfdByteLength == other.DfdByteLength
            && KvdByteOffset == other.KvdByteOffset
            && KvdByteLength == other.KvdByteLength
            && SgdByteOffset == other.SgdByteOffset
            && SgdByteLength == other.SgdByteLength;

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is Ktx2Header other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode()
        {
            var hc = new HashCode();
            hc.Add(VkFormat);
            hc.Add(TypeSize);
            hc.Add(PixelWidth);
            hc.Add(PixelHeight);
            hc.Add(PixelDepth);
            hc.Add(LayerCount);
            hc.Add(FaceCount);
            hc.Add(LevelCount);
            hc.Add(SupercompressionScheme);
            hc.Add(DfdByteOffset);
            hc.Add(DfdByteLength);
            hc.Add(KvdByteOffset);
            hc.Add(KvdByteLength);
            hc.Add(SgdByteOffset);
            hc.Add(SgdByteLength);
            return hc.ToHashCode();
        }

        /// <summary>Value equality.</summary>
        public static bool operator ==(Ktx2Header left, Ktx2Header right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(Ktx2Header left, Ktx2Header right) => !left.Equals(right);
    }

    /// <summary>
    /// One level index entry. C++: <c>ktx2_level_index</c>. Rust: <c>xuastc_dec::ktx2::LevelIndex</c>.
    /// </summary>
    public readonly struct LevelIndex : IEquatable<LevelIndex>
    {
        /// <summary>Absolute file offset of the level's data.</summary>
        public ulong ByteOffset { get; }

        /// <summary>The level's byte length (&gt; 0).</summary>
        public ulong ByteLength { get; }

        /// <summary><c>uncompressedByteLength</c> (0 for XUASTC).</summary>
        public ulong UncompressedByteLength { get; }

        /// <summary>Initializes a <see cref="LevelIndex"/>.</summary>
        public LevelIndex(ulong byteOffset, ulong byteLength, ulong uncompressedByteLength)
        {
            ByteOffset = byteOffset;
            ByteLength = byteLength;
            UncompressedByteLength = uncompressedByteLength;
        }

        /// <inheritdoc />
        public bool Equals(LevelIndex other) =>
            ByteOffset == other.ByteOffset
            && ByteLength == other.ByteLength
            && UncompressedByteLength == other.UncompressedByteLength;

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is LevelIndex other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode() => HashCode.Combine(ByteOffset, ByteLength, UncompressedByteLength);

        /// <summary>Value equality.</summary>
        public static bool operator ==(LevelIndex left, LevelIndex right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(LevelIndex left, LevelIndex right) => !left.Equals(right);
    }

    /// <summary>
    /// The image table layout (the supercompression global data).
    /// Rust: <c>xuastc_dec::ktx2::ImageTableKind</c>.
    /// </summary>
    public enum ImageTableKind
    {
        /// <summary>12-byte <c>ktx2_slice_offset_len_desc_std</c>: offset, length, profile. Scheme 5.</summary>
        Std = 0,
        /// <summary>8-byte <c>ktx2_slice_offset_len_desc_orig</c>: offset, length. Legacy v1.6/v2.0 files, scheme 1.</summary>
        Legacy = 1,
    }

    /// <summary>Extension helpers for <see cref="ImageTableKind"/>.</summary>
    public static class ImageTableKindExtensions
    {
        /// <summary>Bytes per descriptor (12 or 8).</summary>
        public static int DescSize(this ImageTableKind kind) => kind == ImageTableKind.Legacy ? 8 : 12;
    }

    /// <summary>
    /// One image descriptor of the XUASTC image table.
    /// Rust: <c>xuastc_dec::ktx2::ImageDesc</c>.
    /// </summary>
    public readonly struct ImageDesc : IEquatable<ImageDesc>
    {
        /// <summary><c>sliceByteOffset</c>, relative to the level's <c>byteOffset</c>.</summary>
        public uint SliceByteOffset { get; }

        /// <summary><c>sliceByteLength</c> (&gt; 0).</summary>
        public uint SliceByteLength { get; }

        /// <summary>The profile field (12-byte descriptors only): <c>0x100 | syntax byte</c> as written by our encoder.</summary>
        public uint? Profile { get; }

        /// <summary>Initializes an <see cref="ImageDesc"/>.</summary>
        public ImageDesc(uint sliceByteOffset, uint sliceByteLength, uint? profile)
        {
            SliceByteOffset = sliceByteOffset;
            SliceByteLength = sliceByteLength;
            Profile = profile;
        }

        /// <inheritdoc />
        public bool Equals(ImageDesc other) =>
            SliceByteOffset == other.SliceByteOffset
            && SliceByteLength == other.SliceByteLength
            && Profile == other.Profile;

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is ImageDesc other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode() => HashCode.Combine(SliceByteOffset, SliceByteLength, Profile);

        /// <summary>Value equality.</summary>
        public static bool operator ==(ImageDesc left, ImageDesc right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(ImageDesc left, ImageDesc right) => !left.Equals(right);
    }

    /// <summary>
    /// Per-image level information. C++: <c>ktx2_image_level_info</c>. Rust: <c>xuastc_dec::ktx2::ImageLevelInfo</c>.
    /// </summary>
    public readonly struct ImageLevelInfo : IEquatable<ImageLevelInfo>
    {
        /// <summary>Level index.</summary>
        public uint LevelIndex { get; }
        /// <summary>Layer index.</summary>
        public uint LayerIndex { get; }
        /// <summary>Face index.</summary>
        public uint FaceIndex { get; }
        /// <summary><c>max(1, pixelWidth &gt;&gt; level)</c>.</summary>
        public uint OrigWidth { get; }
        /// <summary><c>max(1, pixelHeight &gt;&gt; level)</c>.</summary>
        public uint OrigHeight { get; }
        /// <summary><c>NumBlocksX * BlockWidth</c> (padded to whole blocks).</summary>
        public uint Width { get; }
        /// <summary><c>NumBlocksY * BlockHeight</c>.</summary>
        public uint Height { get; }
        /// <summary>Block width.</summary>
        public uint BlockWidth { get; }
        /// <summary>Block height.</summary>
        public uint BlockHeight { get; }
        /// <summary><c>ceil(OrigWidth / BlockWidth)</c>.</summary>
        public uint NumBlocksX { get; }
        /// <summary><c>ceil(OrigHeight / BlockHeight)</c>.</summary>
        public uint NumBlocksY { get; }
        /// <summary><c>NumBlocksX * NumBlocksY</c>.</summary>
        public uint TotalBlocks { get; }
        /// <summary>The DFD alpha hint (<see cref="Ktx2.HasAlpha"/>).</summary>
        public bool AlphaFlag { get; }

        /// <summary>Initializes an <see cref="ImageLevelInfo"/>.</summary>
        public ImageLevelInfo(
            uint levelIndex,
            uint layerIndex,
            uint faceIndex,
            uint origWidth,
            uint origHeight,
            uint width,
            uint height,
            uint blockWidth,
            uint blockHeight,
            uint numBlocksX,
            uint numBlocksY,
            uint totalBlocks,
            bool alphaFlag)
        {
            LevelIndex = levelIndex;
            LayerIndex = layerIndex;
            FaceIndex = faceIndex;
            OrigWidth = origWidth;
            OrigHeight = origHeight;
            Width = width;
            Height = height;
            BlockWidth = blockWidth;
            BlockHeight = blockHeight;
            NumBlocksX = numBlocksX;
            NumBlocksY = numBlocksY;
            TotalBlocks = totalBlocks;
            AlphaFlag = alphaFlag;
        }

        /// <inheritdoc />
        public bool Equals(ImageLevelInfo other) =>
            LevelIndex == other.LevelIndex
            && LayerIndex == other.LayerIndex
            && FaceIndex == other.FaceIndex
            && OrigWidth == other.OrigWidth
            && OrigHeight == other.OrigHeight
            && Width == other.Width
            && Height == other.Height
            && BlockWidth == other.BlockWidth
            && BlockHeight == other.BlockHeight
            && NumBlocksX == other.NumBlocksX
            && NumBlocksY == other.NumBlocksY
            && TotalBlocks == other.TotalBlocks
            && AlphaFlag == other.AlphaFlag;

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is ImageLevelInfo other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode()
        {
            var hc = new HashCode();
            hc.Add(LevelIndex);
            hc.Add(LayerIndex);
            hc.Add(FaceIndex);
            hc.Add(OrigWidth);
            hc.Add(OrigHeight);
            hc.Add(Width);
            hc.Add(Height);
            hc.Add(BlockWidth);
            hc.Add(BlockHeight);
            hc.Add(NumBlocksX);
            hc.Add(NumBlocksY);
            hc.Add(TotalBlocks);
            hc.Add(AlphaFlag);
            return hc.ToHashCode();
        }

        /// <summary>Value equality.</summary>
        public static bool operator ==(ImageLevelInfo left, ImageLevelInfo right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(ImageLevelInfo left, ImageLevelInfo right) => !left.Equals(right);
    }

    /// <summary>
    /// One image (level, layer, face): its zero-copy XUASTC level stream slice and its dimensions.
    /// Rust: <c>xuastc_dec::ktx2::Image</c>.
    /// </summary>
    public readonly struct Ktx2Image : IEquatable<Ktx2Image>
    {
        /// <summary>Image index in the table (level-major: <c>level * layers * faces + layer * faces + face</c>).</summary>
        public uint Index { get; }
        /// <summary>Level (0 = largest).</summary>
        public uint Level { get; }
        /// <summary>Layer (0 for a non-array texture).</summary>
        public uint Layer { get; }
        /// <summary>Face (0..6 for cubemaps: +X, -X, +Y, -Y, +Z, -Z).</summary>
        public uint Face { get; }
        /// <summary><c>max(1, pixelWidth &gt;&gt; level)</c>.</summary>
        public uint Width { get; }
        /// <summary><c>max(1, pixelHeight &gt;&gt; level)</c>.</summary>
        public uint Height { get; }
        /// <summary><c>ceil(Width / BlockWidth)</c>.</summary>
        public uint BlocksX { get; }
        /// <summary><c>ceil(Height / BlockHeight)</c>.</summary>
        public uint BlocksY { get; }
        /// <summary>Block width.</summary>
        public uint BlockWidth { get; }
        /// <summary>Block height.</summary>
        public uint BlockHeight { get; }
        /// <summary>Absolute file offset of the image data (<c>level byteOffset + sliceByteOffset</c>).</summary>
        public ulong FileOffset { get; }
        /// <summary>The image data: one XUASTC level stream; its first byte is the syntax.</summary>
        public ReadOnlyMemory<byte> Data { get; }
        /// <summary>Zero-copy span over <see cref="Data"/>.</summary>
        public ReadOnlySpan<byte> Span => Data.Span;
        /// <summary>The descriptor's profile (<c>null</c> for the legacy 8-byte table).</summary>
        public uint? Profile { get; }

        /// <summary>Initializes a <see cref="Ktx2Image"/>.</summary>
        public Ktx2Image(
            uint index,
            uint level,
            uint layer,
            uint face,
            uint width,
            uint height,
            uint blocksX,
            uint blocksY,
            uint blockWidth,
            uint blockHeight,
            ulong fileOffset,
            ReadOnlyMemory<byte> data,
            uint? profile)
        {
            Index = index;
            Level = level;
            Layer = layer;
            Face = face;
            Width = width;
            Height = height;
            BlocksX = blocksX;
            BlocksY = blocksY;
            BlockWidth = blockWidth;
            BlockHeight = blockHeight;
            FileOffset = fileOffset;
            Data = data;
            Profile = profile;
        }

        /// <inheritdoc />
        public bool Equals(Ktx2Image other) =>
            Index == other.Index
            && Level == other.Level
            && Layer == other.Layer
            && Face == other.Face
            && Width == other.Width
            && Height == other.Height
            && BlocksX == other.BlocksX
            && BlocksY == other.BlocksY
            && BlockWidth == other.BlockWidth
            && BlockHeight == other.BlockHeight
            && FileOffset == other.FileOffset
            && Profile == other.Profile
            && Data.Span.SequenceEqual(other.Data.Span);

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is Ktx2Image other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode()
        {
            var hc = new HashCode();
            hc.Add(Index);
            hc.Add(Level);
            hc.Add(Layer);
            hc.Add(Face);
            hc.Add(Width);
            hc.Add(Height);
            hc.Add(BlocksX);
            hc.Add(BlocksY);
            hc.Add(BlockWidth);
            hc.Add(BlockHeight);
            hc.Add(FileOffset);
            hc.Add(Profile);
            hc.Add(ReadOnlyMemoryByteComparer.Instance.GetHashCode(Data));
            return hc.ToHashCode();
        }

        /// <summary>Value equality.</summary>
        public static bool operator ==(Ktx2Image left, Ktx2Image right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(Ktx2Image left, Ktx2Image right) => !left.Equals(right);
    }

    /// <summary>
    /// A parsed, validated XUASTC LDR <c>.ktx2</c> container, zero-copy slicing the input bytes.
    /// C++: <c>basist::ktx2_transcoder</c> after <c>init()</c> + <c>start_transcoding()</c>.
    /// Rust: <c>xuastc_dec::ktx2::Ktx2</c>.
    /// </summary>
    public sealed class Ktx2
    {
        private static readonly byte[] s_identifier =
        {
            0xAB, 0x4B, 0x54, 0x58, 0x20, 0x32, 0x30, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A,
        };

        private static readonly (byte Width, byte Height)[] s_xuastcBlockSizes =
        {
            (4, 4),
            (5, 4),
            (5, 5),
            (6, 5),
            (6, 6),
            (8, 5),
            (8, 6),
            (10, 5),
            (10, 6),
            (8, 8),
            (10, 8),
            (10, 10),
            (12, 10),
            (12, 12),
        };

        /// <summary>The 12-byte KTX2 file identifier (KTX section 3.1). C++: <c>g_ktx2_file_identifier</c>.</summary>
        public static ReadOnlySpan<byte> Identifier => s_identifier;

        /// <summary>The 12-byte KTX2 file identifier as <see cref="ReadOnlyMemory{T}"/>.</summary>
        public static ReadOnlyMemory<byte> IdentifierMemory => s_identifier;

        /// <summary>Size of the fixed header. C++: <c>sizeof(ktx2_header)</c>.</summary>
        public const int HeaderSize = 80;

        /// <summary>Size of one level index entry. C++: <c>sizeof(ktx2_level_index)</c>.</summary>
        public const int LevelIndexEntrySize = 24;

        /// <summary>Largest supported width/height. C++: <c>BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION</c>.</summary>
        public const uint MaxSupportedTextureDimension = 16384u;

        /// <summary>Largest supported <c>levelCount</c>. C++: <c>KTX2_MAX_SUPPORTED_LEVEL_COUNT</c>.</summary>
        public const uint MaxSupportedLevelCount = 16u;

        /// <summary>Largest supported <c>layerCount</c>. C++: <c>KTX2_MAX_SUPPORTED_LAYER_COUNT</c>.</summary>
        public const uint MaxSupportedLayerCount = 65535u;

        /// <summary>Largest supported number of key/value entries. C++: <c>BASISU_MAX_KEY_VALUE_ENTRIES</c>.</summary>
        public const uint MaxKeyValueEntries = 4096u;

        /// <summary>DFD colour model of XUASTC LDR. Provisional (Basis-private). C++: <c>KTX2_KDF_DF_MODEL_XUASTC_LDR_INTERMEDIATE</c>.</summary>
        public const byte DfdModelXuastcLdr = 169;

        /// <summary>DFD transfer function: linear. C++: <c>KTX2_KHR_DF_TRANSFER_LINEAR</c>.</summary>
        public const byte TransferLinear = 1;

        /// <summary>DFD transfer function: sRGB. C++: <c>KTX2_KHR_DF_TRANSFER_SRGB</c>.</summary>
        public const byte TransferSrgb = 2;

        /// <summary>DFD channel id RGB (no alpha). C++: <c>KTX2_DF_CHANNEL_UASTC_RGB</c>.</summary>
        public const byte ChannelRgb = 0;

        /// <summary>DFD channel id RGBA. C++: <c>KTX2_DF_CHANNEL_UASTC_RGBA</c>.</summary>
        public const byte ChannelRgba = 3;

        /// <summary>DFD channel id RRRG. C++: <c>KTX2_DF_CHANNEL_UASTC_RRRG</c>.</summary>
        public const byte ChannelRrrg = 5;

        /// <summary>Supercompression scheme: none. C++: <c>KTX2_SS_NONE</c>.</summary>
        public const uint SsNone = 0u;

        /// <summary>Supercompression scheme: BasisLZ; for XUASTC, legacy v1.6/v2.0 files (8-byte image table). C++: <c>KTX2_SS_BASISLZ</c>.</summary>
        public const uint SsBasisLz = 1u;

        /// <summary>Supercompression scheme: Zstandard. C++: <c>KTX2_SS_ZSTANDARD</c>.</summary>
        public const uint SsZstandard = 2u;

        /// <summary>Supercompression scheme: ZLIB (unsupported). C++: <c>KTX2_SS_DEFLATE</c>.</summary>
        public const uint SsDeflate = 3u;

        /// <summary>Supercompression scheme: UASTC HDR 6x6i. C++: <c>KTX2_SS_UASTC_HDR_6x6I</c>.</summary>
        public const uint SsUastcHdr6x6i = 4u;

        /// <summary>Supercompression scheme: XUASTC LDR. Provisional (Basis-private). C++: <c>KTX2_SS_XUASTC_LDR</c>.</summary>
        public const uint SsXuastcLdr = 5u;

        /// <summary>Supercompression scheme: XUBC7. C++: <c>KTX2_SS_XUBC7</c>.</summary>
        public const uint SsXubc7 = 6u;

        /// <summary>DFD size of a one-sample basic descriptor (44 bytes).</summary>
        public const uint DfdSizeOneSample = Dfd.SizeOneSample;

        /// <summary>DFD size of a two-sample basic descriptor (60 bytes).</summary>
        public const uint DfdSizeTwoSamples = Dfd.SizeTwoSamples;

        /// <summary>The 14 ASTC 2D block sizes XUASTC LDR supports (width x height).</summary>
        public static ReadOnlySpan<(byte Width, byte Height)> XuastcBlockSizes => s_xuastcBlockSizes;

        /// <summary>
        /// The most mip levels a <paramref name="width"/> x <paramref name="height"/> x <paramref name="depth"/> base level allows
        /// (KTX section 3.7: <c>floor(log2(max(width, height, depth))) + 1</c>), in exact integer math: the bit length of
        /// the largest dimension (<c>32 - leading_zeros</c>). Returns 0 only for an all-zero size.
        /// Rust: <c>xuastc_dec::ktx2::max_level_count</c>.
        /// </summary>
        public static uint MaxLevelCount(uint width, uint height, uint depth)
        {
            uint m = width;
            if (height > m)
            {
                m = height;
            }
            if (depth > m)
            {
                m = depth;
            }
            return 32u - LeadingZeros(m);
        }

        private static uint LeadingZeros(uint x)
        {
            if (x == 0u)
            {
                return 32u;
            }
            unchecked
            {
                uint n = 0u;
                if ((x & 0xFFFF_0000u) == 0u)
                {
                    n += 16u;
                    x <<= 16;
                }
                if ((x & 0xFF00_0000u) == 0u)
                {
                    n += 8u;
                    x <<= 8;
                }
                if ((x & 0xF000_0000u) == 0u)
                {
                    n += 4u;
                    x <<= 4;
                }
                if ((x & 0xC000_0000u) == 0u)
                {
                    n += 2u;
                    x <<= 2;
                }
                if ((x & 0x8000_0000u) == 0u)
                {
                    n += 1u;
                }
                return n;
            }
        }

        private static bool RangeOk(ulong ofs, ulong len, ulong fileLen) => ofs <= fileLen && len <= fileLen - ofs;

        private readonly ReadOnlyMemory<byte> _data;
        private readonly Ktx2Header _header;
        private readonly LevelIndex[] _levels;
        private readonly Dfd _dfd;
        private readonly List<Ktx2KeyValue> _keyValues;
        private readonly ReadOnlyMemory<byte> _sgd;
        private readonly ImageTableKind _tableKind;
        private readonly uint _blockWidth;
        private readonly uint _blockHeight;
        private readonly bool _hasAlpha;
        private readonly bool _isVideo;
        private readonly uint _deblockingFilterIndex;
        private List<Ktx2Warning> _warnings;

        private Ktx2(
            ReadOnlyMemory<byte> data,
            Ktx2Header header,
            LevelIndex[] levels,
            Dfd dfd,
            List<Ktx2KeyValue> keyValues,
            ReadOnlyMemory<byte> sgd,
            ImageTableKind tableKind,
            uint blockWidth,
            uint blockHeight,
            bool hasAlpha,
            bool isVideo,
            uint deblockingFilterIndex)
        {
            _data = data;
            _header = header;
            _levels = levels;
            _dfd = dfd;
            _keyValues = keyValues;
            _sgd = sgd;
            _tableKind = tableKind;
            _blockWidth = blockWidth;
            _blockHeight = blockHeight;
            _hasAlpha = hasAlpha;
            _isVideo = isVideo;
            _deblockingFilterIndex = deblockingFilterIndex;
            _warnings = new List<Ktx2Warning>();
        }

        /// <summary>
        /// Parses and validates <paramref name="data"/> without throwing (C++ parity; Khronos rules the C++ does not
        /// check are collected in <see cref="Warnings"/> and never reject the file).
        /// </summary>
        public static bool TryParse(byte[]? data, out Ktx2? ktx2, out Ktx2Error error) =>
            TryParse(data != null ? new ReadOnlyMemory<byte>(data) : ReadOnlyMemory<byte>.Empty, out ktx2, out error);

        /// <summary>
        /// Parses and validates <paramref name="data"/> without throwing (C++ parity; Khronos rules the C++ does not
        /// check are collected in <see cref="Warnings"/> and never reject the file).
        /// </summary>
        public static bool TryParse(ReadOnlyMemory<byte> data, out Ktx2? ktx2, out Ktx2Error error)
        {
            var st = new ParseState();
            return TryParseInner(data, st, out ktx2, out error);
        }

        /// <summary>
        /// Parses and validates <paramref name="data"/>, throwing <see cref="Ktx2Exception"/> on error.
        /// </summary>
        public static Ktx2 Parse(byte[]? data) =>
            Parse(data != null ? new ReadOnlyMemory<byte>(data) : ReadOnlyMemory<byte>.Empty);

        /// <summary>
        /// Parses and validates <paramref name="data"/>, throwing <see cref="Ktx2Exception"/> on error.
        /// </summary>
        public static Ktx2 Parse(ReadOnlyMemory<byte> data)
        {
            if (!TryParse(data, out Ktx2? ktx2, out Ktx2Error error) || ktx2 == null)
            {
                throw new Ktx2Exception(error);
            }
            return ktx2;
        }

        private static bool TryParseInner(ReadOnlyMemory<byte> data, ParseState st, out Ktx2? ktx2, out Ktx2Error error)
        {
            ktx2 = null;
            error = Ktx2Error.Ok;

            int len = data.Length;
            ulong fileLen = (ulong)(uint)len;
            if (len <= HeaderSize)
            {
                error = Ktx2Error.FileTooSmall(fileLen);
                return false;
            }

            ReadOnlySpan<byte> span = data.Span;
            if (!span.Slice(0, 12).SequenceEqual(s_identifier))
            {
                error = Ktx2Error.BadIdentifier();
                return false;
            }
            if (!Ktx2Header.TryRead(span, out Ktx2Header h))
            {
                error = Ktx2Error.FileTooSmall(fileLen);
                return false;
            }

            // basisu_transcoder.cpp (and 23975 for model 169): vkFormat must be UNDEFINED.
            if (h.VkFormat != 0u)
            {
                error = Ktx2Error.UnsupportedVkFormat(h.VkFormat);
                return false;
            }
            if (h.TypeSize != 1u)
            {
                error = Ktx2Error.BadTypeSize(h.TypeSize);
                return false;
            }
            if (h.PixelWidth < 1u || h.PixelHeight < 1u || h.PixelDepth > 0u)
            {
                error = Ktx2Error.Not2d(h.PixelWidth, h.PixelHeight, h.PixelDepth);
                return false;
            }
            if (h.PixelWidth > MaxSupportedTextureDimension || h.PixelHeight > MaxSupportedTextureDimension)
            {
                error = Ktx2Error.TextureTooLarge(h.PixelWidth, h.PixelHeight);
                return false;
            }
            if (h.FaceCount != 1u && h.FaceCount != 6u)
            {
                error = Ktx2Error.BadFaceCount(h.FaceCount);
                return false;
            }
            if (h.FaceCount > 1u && h.PixelWidth != h.PixelHeight)
            {
                error = Ktx2Error.CubemapNotSquare(h.PixelWidth, h.PixelHeight);
                return false;
            }
            if (h.LevelCount < 1u)
            {
                error = Ktx2Error.LevelCountZero();
                return false;
            }
            if (h.LevelCount > MaxSupportedLevelCount)
            {
                error = Ktx2Error.LevelCountTooHigh(h.LevelCount);
                return false;
            }
            // S7 (KTX section 3.7): levelCount <= floor(log2(max(width, height, depth))) + 1.
            uint maxLevels = MaxLevelCount(h.PixelWidth, h.PixelHeight, h.PixelDepth);
            if (h.LevelCount > maxLevels)
            {
                error = Ktx2Error.TooManyLevels(h.LevelCount, maxLevels);
                return false;
            }
            if (h.LayerCount > MaxSupportedLayerCount)
            {
                error = Ktx2Error.TooManyLayers(h.LayerCount);
                return false;
            }

            // basisu_transcoder.cpp: schemes 0-2 and 4-6 pass init().
            uint scheme = h.SupercompressionScheme;
            if (scheme == SsDeflate || scheme > SsXubc7)
            {
                error = Ktx2Error.UnsupportedScheme(scheme);
                return false;
            }
            bool hasSgdScheme = scheme == SsBasisLz || scheme == SsUastcHdr6x6i || scheme == SsXuastcLdr || scheme == SsXubc7;
            // KTX 2.0 section 3.9.5: sgdByteOffset must be 0 when sgdByteLength == 0 (basisu_transcoder.cpp).
            if (h.SgdByteLength == 0ul && h.SgdByteOffset != 0ul)
            {
                error = Ktx2Error.SgdOffsetWithoutLength(h.SgdByteOffset);
                return false;
            }
            // basisu_transcoder.cpp: the SGD range, for the schemes that have one.
            if (hasSgdScheme)
            {
                if (h.SgdByteOffset < (ulong)HeaderSize)
                {
                    error = Ktx2Error.RegionOffsetTooLow(Ktx2Region.Sgd, h.SgdByteOffset);
                    return false;
                }
                if (!RangeOk(h.SgdByteOffset, h.SgdByteLength, fileLen))
                {
                    error = Ktx2Error.RegionOutOfBounds(Ktx2Region.Sgd, h.SgdByteOffset, h.SgdByteLength, fileLen);
                    return false;
                }
            }

            // basisu_transcoder.cpp: the level index must fit.
            int levelCount = (int)h.LevelCount; // <= 16
            int levelIndexEnd = HeaderSize + LevelIndexEntrySize * levelCount;
            if (levelIndexEnd > len)
            {
                error = Ktx2Error.RegionOutOfBounds(Ktx2Region.HeaderAndLevelIndex, 0ul, (ulong)(uint)levelIndexEnd, fileLen);
                return false;
            }

            // basisu_transcoder.cpp: per level.
            var levels = new LevelIndex[levelCount];
            for (uint i = 0u; i < h.LevelCount; i++)
            {
                int b = HeaderSize + LevelIndexEntrySize * (int)i;
                var lv = new LevelIndex(
                    byteOffset: BinaryPrimitives.ReadUInt64LittleEndian(span.Slice(b, 8)),
                    byteLength: BinaryPrimitives.ReadUInt64LittleEndian(span.Slice(b + 8, 8)),
                    uncompressedByteLength: BinaryPrimitives.ReadUInt64LittleEndian(span.Slice(b + 16, 8)));

                if (lv.ByteOffset < (ulong)HeaderSize)
                {
                    error = Ktx2Error.RegionOffsetTooLow(Ktx2Region.Level(i), lv.ByteOffset);
                    return false;
                }
                if (lv.ByteLength == 0ul)
                {
                    error = Ktx2Error.LevelZeroLength(i);
                    return false;
                }
                if (!RangeOk(lv.ByteOffset, lv.ByteLength, fileLen))
                {
                    error = Ktx2Error.RegionOutOfBounds(Ktx2Region.Level(i), lv.ByteOffset, lv.ByteLength, fileLen);
                    return false;
                }
                ulong u = lv.UncompressedByteLength;
                // basisu_transcoder.cpp: byteLength >= 2 GiB; schemes 1/4/5/6 require uncompressed == 0; Zstd requires != 0.
                if (u >= (2048ul << 20))
                {
                    error = Ktx2Error.UncompressedLengthTooLarge(i, u);
                    return false;
                }
                if (hasSgdScheme && u != 0ul)
                {
                    error = Ktx2Error.UncompressedLengthNotZero(i, u);
                    return false;
                }
                if (scheme == SsZstandard && u == 0ul)
                {
                    error = Ktx2Error.UncompressedLengthZero(i);
                    return false;
                }
                levels[(int)i] = lv;
            }

            // basisu_transcoder.cpp: DFD size, range, total size, DFD/KVD adjacency.
            if (h.DfdByteLength != Dfd.SizeOneSample && h.DfdByteLength != Dfd.SizeTwoSamples)
            {
                error = Ktx2Error.BadDfdLength(h.DfdByteLength);
                return false;
            }
            ulong dfdOfs = h.DfdByteOffset;
            ulong dfdLen = h.DfdByteLength;
            if (dfdOfs + dfdLen > fileLen || h.DfdByteOffset < (uint)HeaderSize)
            {
                error = h.DfdByteOffset < (uint)HeaderSize
                    ? Ktx2Error.RegionOffsetTooLow(Ktx2Region.Dfd, dfdOfs)
                    : Ktx2Error.RegionOutOfBounds(Ktx2Region.Dfd, dfdOfs, dfdLen, fileLen);
                return false;
            }
            // KTX 2.0 section 2: the DFD directly follows the level index (`80 + 24 * max(1, levelCount)`). basisu_transcoder.cpp.
            uint expectedDfdOfs = (uint)levelIndexEnd;
            if (h.DfdByteOffset != expectedDfdOfs)
            {
                error = Ktx2Error.DfdOffsetMismatch(expectedDfdOfs, h.DfdByteOffset);
                return false;
            }
            var dfd = new Dfd(data.Slice((int)h.DfdByteOffset, (int)h.DfdByteLength));
            if (dfd.TotalSize != h.DfdByteLength)
            {
                error = Ktx2Error.DfdTotalSizeMismatch(dfd.TotalSize, h.DfdByteLength);
                return false;
            }
            if (h.KvdByteLength != 0u)
            {
                // C++ subtracts two uint32 values (wrapping). Explicit unchecked for CheckForOverflowUnderflow=true.
                uint gap = unchecked(h.KvdByteOffset - h.DfdByteOffset);
                if (dfd.TotalSize != gap)
                {
                    error = Ktx2Error.DfdKvdGap(dfd.TotalSize, gap);
                    return false;
                }
            }
            // KTX 2.0 section 3.10.5: DFD must be one Khronos basic descriptor block. basisu_transcoder.cpp.
            if (dfd.VendorId != 0u
                || dfd.DescriptorType != 0u
                || dfd.VersionNumber != 2u
                || dfd.DescriptorBlockSize != dfd.TotalSize - 4u)
            {
                error = Ktx2Error.BadDfdHeader(
                    dfd.VendorId,
                    dfd.DescriptorType,
                    dfd.VersionNumber,
                    dfd.DescriptorBlockSize);
                return false;
            }
            // basisu_transcoder.cpp: transfer function.
            byte transfer = dfd.TransferFunction;
            if (transfer != TransferLinear && transfer != TransferSrgb)
            {
                error = Ktx2Error.BadTransferFunction(transfer);
                return false;
            }
            // basisu_transcoder.cpp: XUASTC LDR model and one of the 14 block sizes.
            if (dfd.ColorModel != DfdModelXuastcLdr)
            {
                error = Ktx2Error.NotXuastcLdr(dfd.ColorModel);
                return false;
            }
            (uint bw, uint bh) = dfd.BlockDimensions2D;
            bool validBlock = false;
            for (int i = 0; i < s_xuastcBlockSizes.Length; i++)
            {
                if (s_xuastcBlockSizes[i].Width == bw && s_xuastcBlockSizes[i].Height == bh)
                {
                    validBlock = true;
                    break;
                }
            }
            if (!validBlock)
            {
                error = Ktx2Error.BadBlockSize(bw, bh);
                return false;
            }

            // basisu_transcoder.cpp: chan0 and the alpha hint (RGBA or RRRG).
            byte chan0 = dfd.TryGetSample(0, out DfdSample sample0) ? sample0.ChannelId : (byte)0;
            bool hasAlpha = chan0 == ChannelRgba || chan0 == ChannelRrrg;

            // basisu_transcoder.cpp: key/value data.
            if (!Kvd.TryParse(data, h.KvdByteOffset, h.KvdByteLength, st, out List<Ktx2KeyValue> keyValues, out error))
            {
                return false;
            }

            // check_layout() (basisu_transcoder.cpp): supercompression scheme must match XUASTC LDR (scheme 5, or legacy 1).
            ImageTableKind tableKind;
            if (scheme == SsBasisLz)
            {
                tableKind = ImageTableKind.Legacy;
            }
            else if (scheme == SsXuastcLdr)
            {
                tableKind = ImageTableKind.Std;
            }
            else if (scheme == SsUastcHdr6x6i || scheme == SsXubc7)
            {
                error = Ktx2Error.SchemeModelMismatch(scheme);
                return false;
            }
            else
            {
                error = Ktx2Error.NoImageTable(scheme);
                return false;
            }

            // check_layout() (basisu_transcoder.cpp): SGD starts at align_up(meta_end, 8) after 0-filled sgdPadding.
            ulong metaEnd = dfdOfs + dfdLen;
            if (h.KvdByteLength != 0u)
            {
                metaEnd = (ulong)h.KvdByteOffset + (ulong)h.KvdByteLength;
            }
            if (h.SgdByteLength != 0ul)
            {
                ulong expectedSgdOfs = (metaEnd + 7ul) & ~7ul;
                if (h.SgdByteOffset != expectedSgdOfs)
                {
                    error = Ktx2Error.SgdOffsetMismatch(expectedSgdOfs, h.SgdByteOffset);
                    return false;
                }
                for (ulong padPos = metaEnd; padPos < h.SgdByteOffset; padPos++)
                {
                    byte pv = span[(int)padPos];
                    if (pv != 0)
                    {
                        error = Ktx2Error.SgdPaddingNotZero(padPos, pv);
                        return false;
                    }
                }
                metaEnd = h.SgdByteOffset + h.SgdByteLength;
            }

            // check_layout() (basisu_transcoder.cpp): levels stored smallest-first (level_count - 1 down to 0),
            // contiguous from sgd_byte_offset + sgd_byte_length (no mipPadding for supercompressed schemes).
            // Trailing bytes after level 0 remain accepted.
            ulong prevEnd = metaEnd;
            for (int p = levelCount - 1; p >= 0; p--)
            {
                LevelIndex lv = levels[p];
                if (lv.ByteOffset != prevEnd)
                {
                    error = Ktx2Error.LevelOffsetMismatch((uint)p, prevEnd, lv.ByteOffset);
                    return false;
                }
                prevEnd = lv.ByteOffset + lv.ByteLength;
            }

            // basisu_transcoder.cpp: is_video = any KTXanimData key.
            int animIdx = Kvd.FindIndex(keyValues, Kvd.AnimDataKeyBytes);
            bool isVideo = animIdx >= 0;
            if (isVideo)
            {
                int animLen = keyValues[animIdx].Value.Length;
                if (animLen != 12)
                {
                    st.Warn(Ktx2Warning.AnimDataLength((uint)animLen));
                }
                if (h.LayerCount == 0u)
                {
                    st.Warn(Ktx2Warning.AnimDataNotArray());
                }
            }

            // basisu_transcoder.cpp: deblocking filter index (first key wins).
            uint deblockingFilterIndex = 0u;
            int deblockIdx = Kvd.FindIndex(keyValues, Kvd.DeblockFilterIdKeyBytes);
            if (deblockIdx >= 0)
            {
                ReadOnlySpan<byte> val = keyValues[deblockIdx].Value.Span;
                deblockingFilterIndex = Kvd.DeblockFilterIndexFromValue(val);
                bool isStandardVal =
                    (val.Length == 1 && (val[0] == (byte)'0' || val[0] == (byte)'1'))
                    || (val.Length == 2 && (val[0] == (byte)'0' || val[0] == (byte)'1') && val[1] == 0);
                if (!isStandardVal)
                {
                    st.Warn(Ktx2Warning.UnusualDeblockFilterId((uint)val.Length, deblockingFilterIndex));
                }
            }

            dfd.CollectWarnings(st, scheme == SsBasisLz);

            // read_slice_offset_len_global_data() (basisu_transcoder.cpp): exact table size, nonzero lengths.
            uint effectiveLayers = h.LayerCount > 0u ? h.LayerCount : 1u;
            uint imagesPerLevel = effectiveLayers * h.FaceCount; // <= 65535 * 6
            ulong imageCount64 = (ulong)imagesPerLevel * (ulong)h.LevelCount;
            ulong expected = imageCount64 * (ulong)(uint)tableKind.DescSize();
            if (h.SgdByteLength != expected)
            {
                error = Ktx2Error.ImageTableLength(expected, h.SgdByteLength);
                return false;
            }
            ReadOnlyMemory<byte> sgd = data.Slice((int)h.SgdByteOffset, (int)h.SgdByteLength);

            var k = new Ktx2(
                data,
                h,
                levels,
                dfd,
                keyValues,
                sgd,
                tableKind,
                bw,
                bh,
                hasAlpha,
                isVideo,
                deblockingFilterIndex);

            uint imageCount = (uint)imageCount64; // <= 16 * 65535 * 6
            for (uint i = 0u; i < imageCount; i++)
            {
                if (!k.TryGetImageDesc(i, out ImageDesc d))
                {
                    error = Ktx2Error.ImageTableLength(expected, h.SgdByteLength);
                    return false;
                }
                if (d.SliceByteLength == 0u)
                {
                    error = Ktx2Error.ImageZeroLength(i);
                    return false;
                }
            }

            // Every image must lie inside its own level (matching C++ read_slice_offset_len_global_data()).
            for (uint i = 0u; i < imageCount; i++)
            {
                if (!k.TryGetImageDesc(i, out ImageDesc d))
                {
                    error = Ktx2Error.ImageTableLength(expected, h.SgdByteLength);
                    return false;
                }
                uint level = i / imagesPerLevel;
                LevelIndex lv = levels[(int)level];
                ulong end = (ulong)d.SliceByteOffset + (ulong)d.SliceByteLength;
                if (end > lv.ByteLength)
                {
                    bool withinFile = lv.ByteOffset <= fileLen && end <= fileLen - lv.ByteOffset;
                    error = Ktx2Error.ImageOutsideLevel(
                        i,
                        level,
                        d.SliceByteOffset,
                        d.SliceByteLength,
                        lv.ByteLength,
                        withinFile);
                    return false;
                }
                // S16 / Q11: profile == 0x100 | syntax.
                if (d.Profile.HasValue)
                {
                    uint p = d.Profile.Value;
                    ulong imgOffset = lv.ByteOffset + (ulong)d.SliceByteOffset;
                    byte syntax = imgOffset < fileLen ? span[(int)imgOffset] : (byte)0;
                    if (p != (0x100u | (uint)syntax))
                    {
                        st.Warn(Ktx2Warning.ProfileMismatch(i, p, syntax));
                    }
                }
            }

            k.CollectConformanceWarnings(st);
            if (st.OutOfMemory)
            {
                error = Ktx2Error.OutOfMemory();
                return false;
            }
            k._warnings = st.Warnings;
            ktx2 = k;
            return true;
        }

        /// <summary>Khronos conformance warnings for layout properties the C++ accepts (trailing bytes after level 0).</summary>
        private void CollectConformanceWarnings(ParseState st)
        {
            // S13: bytes after level 0 (the last level in the file) are accepted by C++ (basisu_transcoder.cpp).
            ulong end = _levels.Length > 0 ? _levels[0].ByteOffset + _levels[0].ByteLength : 0ul;
            ulong fileLen = (ulong)(uint)_data.Length;
            if (end < fileLen)
            {
                st.Warn(Ktx2Warning.TrailingBytes(fileLen - end));
            }
        }

        /// <summary>
        /// Compares the container's DFD labels with what the XUASTC stream header of one image says (Q7 / S14).
        /// Rust: <c>Ktx2::check_stream_header</c>.
        /// </summary>
        public bool TryCheckStreamHeader(
            uint imageIndex,
            bool streamSrgb,
            bool streamHasAlpha,
            out List<Ktx2Warning> warnings,
            out Ktx2Error error)
        {
            if (imageIndex >= ImageCount)
            {
                uint ipl = ImagesPerLevel;
                uint rem = imageIndex % ipl;
                warnings = new List<Ktx2Warning>(0);
                error = Ktx2Error.IndexOutOfRange(imageIndex / ipl, rem / _header.FaceCount, rem % _header.FaceCount);
                return false;
            }
            warnings = new List<Ktx2Warning>();
            error = Ktx2Error.Ok;
            if (IsSrgb != streamSrgb)
            {
                warnings.Add(Ktx2Warning.StreamSrgbMismatch(imageIndex, IsSrgb, streamSrgb));
            }
            if (_hasAlpha != streamHasAlpha)
            {
                warnings.Add(Ktx2Warning.StreamAlphaMismatch(imageIndex, _hasAlpha, streamHasAlpha));
            }
            return true;
        }

        // ---------------------------------------------------------------------------------------------------------
        // Accessors (1-to-1 with Rust Ktx2 accessors)

        /// <summary>The whole file. C++: <c>get_data</c> / <c>get_data_size</c>.</summary>
        public ReadOnlyMemory<byte> Data => _data;

        /// <summary>Zero-copy span over the whole file.</summary>
        public ReadOnlySpan<byte> DataSpan => _data.Span;

        /// <summary>The header. C++: <c>get_header</c>.</summary>
        public Ktx2Header Header => _header;

        /// <summary>The warnings found while parsing (empty for every file our encoder writes).</summary>
        public IReadOnlyList<Ktx2Warning> Warnings => _warnings;

        /// <summary><c>pixelWidth</c>. C++: <c>get_width</c>.</summary>
        public uint Width => _header.PixelWidth;

        /// <summary><c>pixelHeight</c>. C++: <c>get_height</c>.</summary>
        public uint Height => _header.PixelHeight;

        /// <summary><c>levelCount</c> (&gt;= 1). C++: <c>get_levels</c>.</summary>
        public uint Levels => _header.LevelCount;

        /// <summary><c>layerCount</c>, raw: 0 = not an array. C++: <c>get_layers</c>.</summary>
        public uint Layers => _header.LayerCount;

        /// <summary><c>faceCount</c> (1 or 6). C++: <c>get_faces</c>.</summary>
        public uint Faces => _header.FaceCount;

        /// <summary><c>vkFormat</c> (always 0). C++: <c>get_vk_format</c>.</summary>
        public uint VkFormat => _header.VkFormat;

        /// <summary><c>supercompressionScheme</c> (5, or legacy 1; schemes 4 and 6 are rejected with <see cref="Ktx2ErrorKind.SchemeModelMismatch"/>).</summary>
        public uint SupercompressionScheme => _header.SupercompressionScheme;

        /// <summary>Block width (from the DFD). C++: <c>get_block_width</c>.</summary>
        public uint BlockWidth => _blockWidth;

        /// <summary>Block height (from the DFD). C++: <c>get_block_height</c>.</summary>
        public uint BlockHeight => _blockHeight;

        /// <summary>The level index entries. C++: <c>get_level_index</c>.</summary>
        public IReadOnlyList<LevelIndex> LevelIndices => _levels;

        /// <summary>The DFD view. C++: <c>get_dfd</c>.</summary>
        public Dfd Dfd => _dfd;

        /// <summary>DFD colour model (169). C++: <c>get_dfd_color_model</c>.</summary>
        public byte DfdColorModel => _dfd.ColorModel;

        /// <summary>DFD colour primaries, raw (<see cref="Dfd.ColorPrimariesName"/>). C++: <c>get_dfd_color_primaries</c>.</summary>
        public byte DfdColorPrimaries => _dfd.ColorPrimaries;

        /// <summary>DFD transfer function (1 or 2). C++: <c>get_dfd_transfer_func</c>.</summary>
        public byte DfdTransferFunc => _dfd.TransferFunction;

        /// <summary>True if the DFD transfer function is sRGB. C++: <c>is_srgb</c>.</summary>
        public bool IsSrgb => _dfd.TransferFunction == TransferSrgb;

        /// <summary>DFD flags. C++: <c>get_dfd_flags</c>.</summary>
        public byte DfdFlags => _dfd.Flags;

        /// <summary>The DFD sample count as the C++ reports it: always 1 for XUASTC, even for a 60-byte DFD.</summary>
        public uint DfdTotalSamples => 1u;

        /// <summary>Sample 0's channel id (<see cref="Dfd.ChannelIdName"/>). C++: <c>get_dfd_channel_id0</c>.</summary>
        public byte DfdChannelId0 => _dfd.TryGetSample(0, out DfdSample s) ? s.ChannelId : (byte)0;

        /// <summary>Sample 1's channel id as the C++ reports it: always 0 for XUASTC. C++: <c>get_dfd_channel_id1</c>.</summary>
        public byte DfdChannelId1 => 0;

        /// <summary>The DFD alpha hint: channel id 0 is RGBA (3) or RRRG (5). C++: <c>get_has_alpha</c>.</summary>
        public bool HasAlpha => _hasAlpha;

        /// <summary>The key/value entries in file order, exact bytes. C++: <c>get_key_values</c>.</summary>
        public IReadOnlyList<Ktx2KeyValue> KeyValues => _keyValues;

        /// <summary>Finds the value of the first entry with this UTF-8 key, exact bytes.</summary>
        public bool TryFindKey(string key, out ReadOnlyMemory<byte> value)
        {
            if (key == null)
            {
                value = ReadOnlyMemory<byte>.Empty;
                return false;
            }
            return TryFindKey(Encoding.UTF8.GetBytes(key), out value);
        }

        /// <summary>Finds the value of the first entry with this raw byte key, exact bytes.</summary>
        public bool TryFindKey(ReadOnlySpan<byte> key, out ReadOnlyMemory<byte> value)
        {
            int idx = Kvd.FindIndex(_keyValues, key);
            if (idx < 0)
            {
                value = ReadOnlyMemory<byte>.Empty;
                return false;
            }
            value = _keyValues[idx].Value;
            return true;
        }

        /// <summary>The value of the first entry with this UTF-8 key, exact bytes, or <c>null</c> if absent.</summary>
        public ReadOnlyMemory<byte>? FindKey(string key) =>
            TryFindKey(key, out ReadOnlyMemory<byte> value) ? value : (ReadOnlyMemory<byte>?)null;

        /// <summary>True if a <c>KTXanimData</c> key exists. C++: <c>is_video</c>.</summary>
        public bool IsVideo => _isVideo;

        /// <summary>The typed <c>KTXanimData</c> value (first key), or <c>null</c> if absent or not 12 bytes.</summary>
        public AnimData? AnimData =>
            TryFindKey(Kvd.AnimDataKeyBytes, out ReadOnlyMemory<byte> value)
                ? BasisUniversal.XuastcDec.Ktx2.AnimData.FromValue(value.Span)
                : null;

        /// <summary>The deblocking filter index: 0 or 1, with the exact C++ rule. C++: <c>get_deblocking_filter_index</c>.</summary>
        public uint DeblockingFilterIndex => _deblockingFilterIndex;

        /// <summary>The image table layout (12-byte or legacy 8-byte descriptors).</summary>
        public ImageTableKind ImageTableKind => _tableKind;

        /// <summary>The raw image table bytes (the supercompression global data).</summary>
        public ReadOnlyMemory<byte> ImageTableBytes => _sgd;

        /// <summary>Images per level: <c>max(1, Layers) * Faces</c>.</summary>
        public uint ImagesPerLevel => (_header.LayerCount > 0u ? _header.LayerCount : 1u) * _header.FaceCount;

        /// <summary>Total number of images: <c>ImagesPerLevel * Levels</c>.</summary>
        public uint ImageCount => ImagesPerLevel * _header.LevelCount;

        /// <summary>Reads descriptor <paramref name="index"/> (level-major).</summary>
        public bool TryGetImageDesc(uint index, out ImageDesc desc)
        {
            int size = _tableKind.DescSize();
            ulong byteOffset64 = (ulong)index * (ulong)(uint)size;
            if (byteOffset64 > (ulong)(uint)_sgd.Length || (ulong)(uint)size > (ulong)(uint)_sgd.Length - byteOffset64)
            {
                desc = default;
                return false;
            }
            int b = (int)byteOffset64;
            ReadOnlySpan<byte> s = _sgd.Span;
            uint sliceOffset = BinaryPrimitives.ReadUInt32LittleEndian(s.Slice(b, 4));
            uint sliceLength = BinaryPrimitives.ReadUInt32LittleEndian(s.Slice(b + 4, 4));
            uint? profile = _tableKind == ImageTableKind.Std
                ? BinaryPrimitives.ReadUInt32LittleEndian(s.Slice(b + 8, 4))
                : (uint?)null;
            desc = new ImageDesc(sliceOffset, sliceLength, profile);
            return true;
        }

        /// <summary>Descriptor <paramref name="index"/> (level-major), or <c>null</c> past the end.</summary>
        public ImageDesc? GetImageDesc(uint index) =>
            TryGetImageDesc(index, out ImageDesc d) ? d : (ImageDesc?)null;

        /// <summary>All descriptors, level-major.</summary>
        public IEnumerable<ImageDesc> GetImageDescs()
        {
            uint count = ImageCount;
            for (uint i = 0u; i < count; i++)
            {
                if (TryGetImageDesc(i, out ImageDesc d))
                {
                    yield return d;
                }
            }
        }

        /// <summary>
        /// The image index of (<paramref name="level"/>, <paramref name="layer"/>, <paramref name="face"/>):
        /// <c>level * layers * faces + layer * faces + face</c>.
        /// </summary>
        public bool TryGetImageIndex(uint level, uint layer, uint face, out uint index, out Ktx2Error error)
        {
            uint effectiveLayers = _header.LayerCount > 0u ? _header.LayerCount : 1u;
            if (level >= _header.LevelCount || layer >= effectiveLayers || face >= _header.FaceCount)
            {
                index = 0u;
                error = Ktx2Error.IndexOutOfRange(level, layer, face);
                return false;
            }
            index = level * ImagesPerLevel + layer * _header.FaceCount + face;
            error = Ktx2Error.Ok;
            return true;
        }

        /// <summary>
        /// Level information for (<paramref name="level"/>, <paramref name="layer"/>, <paramref name="face"/>).
        /// C++: <c>get_image_level_info</c>.
        /// </summary>
        public bool TryGetImageLevelInfo(uint level, uint layer, uint face, out ImageLevelInfo info, out Ktx2Error error)
        {
            if (!TryGetImageIndex(level, layer, face, out _, out error))
            {
                info = default;
                return false;
            }
            uint ow = _header.PixelWidth >> (int)level;
            if (ow < 1u)
            {
                ow = 1u;
            }
            uint oh = _header.PixelHeight >> (int)level;
            if (oh < 1u)
            {
                oh = 1u;
            }
            uint bw = _blockWidth;
            uint bh = _blockHeight;
            uint nbx = (ow + bw - 1u) / bw;
            uint nby = (oh + bh - 1u) / bh;
            info = new ImageLevelInfo(
                levelIndex: level,
                layerIndex: layer,
                faceIndex: face,
                origWidth: ow,
                origHeight: oh,
                width: nbx * bw,
                height: nby * bh,
                blockWidth: bw,
                blockHeight: bh,
                numBlocksX: nbx,
                numBlocksY: nby,
                totalBlocks: nbx * nby,
                alphaFlag: _hasAlpha);
            return true;
        }

        /// <summary>
        /// The image (<paramref name="level"/>, <paramref name="layer"/>, <paramref name="face"/>) with its zero-copy data slice.
        /// Rust: <c>Ktx2::image</c>.
        /// </summary>
        public bool TryGetImage(uint level, uint layer, uint face, out Ktx2Image image, out Ktx2Error error)
        {
            if (!TryGetImageIndex(level, layer, face, out uint index, out error)
                || !TryGetImageLevelInfo(level, layer, face, out ImageLevelInfo info, out error))
            {
                image = default;
                return false;
            }
            if (!TryGetImageDesc(index, out ImageDesc d) || level >= (uint)_levels.Length)
            {
                image = default;
                error = Ktx2Error.IndexOutOfRange(level, layer, face);
                return false;
            }
            LevelIndex lv = _levels[(int)level];
            ulong fileOffset = lv.ByteOffset + (ulong)d.SliceByteOffset;
            ulong fileLen = (ulong)(uint)_data.Length;
            if (!RangeOk(fileOffset, d.SliceByteLength, fileLen))
            {
                image = default;
                error = Ktx2Error.IndexOutOfRange(level, layer, face);
                return false;
            }
            ReadOnlyMemory<byte> slice = _data.Slice((int)fileOffset, (int)d.SliceByteLength);
            image = new Ktx2Image(
                index: index,
                level: level,
                layer: layer,
                face: face,
                width: info.OrigWidth,
                height: info.OrigHeight,
                blocksX: info.NumBlocksX,
                blocksY: info.NumBlocksY,
                blockWidth: info.BlockWidth,
                blockHeight: info.BlockHeight,
                fileOffset: fileOffset,
                data: slice,
                profile: d.Profile);
            error = Ktx2Error.Ok;
            return true;
        }

        /// <summary>All images, level-major (level 0 first; within a level by layer, then face).</summary>
        public IEnumerable<Ktx2Image> GetImages()
        {
            uint ipl = ImagesPerLevel;
            uint faces = _header.FaceCount;
            uint count = ImageCount;
            for (uint i = 0u; i < count; i++)
            {
                uint rem = i % ipl;
                if (TryGetImage(i / ipl, rem / faces, rem % faces, out Ktx2Image img, out _))
                {
                    yield return img;
                }
            }
        }
    }
}
