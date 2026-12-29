// Ktx2Error.cs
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

// Rust: rust/xuastc-dec/src/ktx2/error.rs

using System;
using BasisUniversal.XuastcDec;

namespace BasisUniversal.XuastcDec.Ktx2
{
    /// <summary>
    /// Kind of a KTX2 file region named in <see cref="Ktx2ErrorKind.RegionOutOfBounds"/>,
    /// <see cref="Ktx2ErrorKind.RegionOffsetTooLow"/>, and <see cref="Ktx2WarningKind.RegionOverlap"/>.
    /// Rust: <c>xuastc_dec::ktx2::Region</c>
    /// </summary>
    public enum Ktx2RegionKind
    {
        /// <summary>The 80-byte header plus the level index (<c>80 + 24 * levelCount</c> bytes).</summary>
        HeaderAndLevelIndex = 0,
        /// <summary>The data format descriptor (<c>dfdByteOffset</c>, <c>dfdByteLength</c>).</summary>
        Dfd = 1,
        /// <summary>The key/value data (<c>kvdByteOffset</c>, <c>kvdByteLength</c>).</summary>
        Kvd = 2,
        /// <summary>The supercompression global data, i.e. the XUASTC image table (<c>sgdByteOffset</c>, <c>sgdByteLength</c>).</summary>
        Sgd = 3,
        /// <summary>The data of one mipmap level (level index entry <c>byteOffset</c>, <c>byteLength</c>).</summary>
        Level = 4,
    }

    /// <summary>
    /// A region of a KTX2 file named in errors and overlap warnings.
    /// Rust: <c>xuastc_dec::ktx2::Region</c>
    /// </summary>
    public readonly struct Ktx2Region : IEquatable<Ktx2Region>
    {
        /// <summary>The region kind.</summary>
        public Ktx2RegionKind Kind { get; }

        /// <summary>Mipmap level index (only meaningful when <see cref="Kind"/> is <see cref="Ktx2RegionKind.Level"/>).</summary>
        public uint LevelIndex { get; }

        private Ktx2Region(Ktx2RegionKind kind, uint levelIndex)
        {
            Kind = kind;
            LevelIndex = levelIndex;
        }

        /// <summary>The header + level index region.</summary>
        public static Ktx2Region HeaderAndLevelIndex => new Ktx2Region(Ktx2RegionKind.HeaderAndLevelIndex, 0u);

        /// <summary>The DFD region.</summary>
        public static Ktx2Region Dfd => new Ktx2Region(Ktx2RegionKind.Dfd, 0u);

        /// <summary>The key/value data region.</summary>
        public static Ktx2Region Kvd => new Ktx2Region(Ktx2RegionKind.Kvd, 0u);

        /// <summary>The supercompression global data region.</summary>
        public static Ktx2Region Sgd => new Ktx2Region(Ktx2RegionKind.Sgd, 0u);

        /// <summary>Mipmap level <paramref name="level"/> region.</summary>
        public static Ktx2Region Level(uint level) => new Ktx2Region(Ktx2RegionKind.Level, level);

        /// <inheritdoc />
        public override string ToString()
        {
            return Kind switch
            {
                Ktx2RegionKind.HeaderAndLevelIndex => "header + level index",
                Ktx2RegionKind.Dfd => "DFD",
                Ktx2RegionKind.Kvd => "key/value data",
                Ktx2RegionKind.Sgd => "supercompression global data",
                Ktx2RegionKind.Level => FormattableString.Invariant($"level {LevelIndex}"),
                _ => "unknown region",
            };
        }

        /// <inheritdoc />
        public bool Equals(Ktx2Region other) => Kind == other.Kind && LevelIndex == other.LevelIndex;

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is Ktx2Region other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode() => HashCode.Combine(Kind, LevelIndex);

        /// <summary>Value equality.</summary>
        public static bool operator ==(Ktx2Region left, Ktx2Region right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(Ktx2Region left, Ktx2Region right) => !left.Equals(right);
    }

    /// <summary>
    /// Every rejection variant of <see cref="Ktx2.TryParse(ReadOnlyMemory{byte}, out Ktx2?, out Ktx2Error)"/>
    /// and caller errors of image accessors.
    /// Rust: <c>xuastc_dec::ktx2::Ktx2Error</c>
    /// </summary>
    public enum Ktx2ErrorKind
    {
        /// <summary>No error.</summary>
        None = 0,
        /// <summary>File is not larger than the 80-byte header.</summary>
        FileTooSmall = 1,
        /// <summary>File is larger than <c>u32::MAX</c> bytes.</summary>
        FileTooLarge = 2,
        /// <summary>The 12-byte KTX2 identifier is missing.</summary>
        BadIdentifier = 3,
        /// <summary><c>vkFormat</c> is not 0 (<c>VK_FORMAT_UNDEFINED</c>).</summary>
        UnsupportedVkFormat = 4,
        /// <summary><c>typeSize</c> is not 1.</summary>
        BadTypeSize = 5,
        /// <summary>Not a 2D texture: width or height 0, or depth &gt; 0.</summary>
        Not2d = 6,
        /// <summary>Width or height exceeds <see cref="Ktx2.MaxSupportedTextureDimension"/> (16384).</summary>
        TextureTooLarge = 7,
        /// <summary><c>faceCount</c> is not 1 or 6.</summary>
        BadFaceCount = 8,
        /// <summary>A cubemap (6 faces) whose width and height differ.</summary>
        CubemapNotSquare = 9,
        /// <summary><c>levelCount</c> is 0.</summary>
        LevelCountZero = 10,
        /// <summary><c>levelCount</c> exceeds <see cref="Ktx2.MaxSupportedLevelCount"/> (16).</summary>
        LevelCountTooHigh = 11,
        /// <summary><c>levelCount</c> exceeds <c>floor(log2(max(width, height, depth))) + 1</c> (KTX 3.7).</summary>
        TooManyLevels = 12,
        /// <summary><c>layerCount</c> exceeds <see cref="Ktx2.MaxSupportedLayerCount"/> (65535).</summary>
        TooManyLayers = 13,
        /// <summary><c>supercompressionScheme</c> is 3 (ZLIB) or above 6.</summary>
        UnsupportedScheme = 14,
        /// <summary><c>supercompressionScheme</c> 0 (none) or 2 (Zstd) has no XUASTC image table.</summary>
        NoImageTable = 15,
        /// <summary>A region's offset is below 80 (inside the header).</summary>
        RegionOffsetTooLow = 16,
        /// <summary>A region does not lie inside the file.</summary>
        RegionOutOfBounds = 17,
        /// <summary>A level index entry has <c>byteLength</c> 0.</summary>
        LevelZeroLength = 18,
        /// <summary>A level's <c>uncompressedByteLength</c> is &gt;= 2 GiB.</summary>
        UncompressedLengthTooLarge = 19,
        /// <summary>A level's <c>uncompressedByteLength</c> is not 0 with scheme 1, 4, 5, or 6.</summary>
        UncompressedLengthNotZero = 20,
        /// <summary>A level's <c>uncompressedByteLength</c> is 0 with scheme 2 (Zstd).</summary>
        UncompressedLengthZero = 21,
        /// <summary><c>dfdByteLength</c> is neither 44 nor 60.</summary>
        BadDfdLength = 22,
        /// <summary>DFD word 0 (<c>dfdTotalSize</c>) differs from <c>dfdByteLength</c>.</summary>
        DfdTotalSizeMismatch = 23,
        /// <summary>With key/value data present, <c>dfdTotalSize</c> differs from wrapping <c>kvdByteOffset - dfdByteOffset</c>.</summary>
        DfdKvdGap = 24,
        /// <summary>The DFD transfer function is neither 1 (linear) nor 2 (sRGB).</summary>
        BadTransferFunction = 25,
        /// <summary>The DFD colour model is not 169 (XUASTC LDR intermediate).</summary>
        NotXuastcLdr = 26,
        /// <summary>The DFD texel block dimensions (+1) are not one of the 14 ASTC 2D block sizes.</summary>
        BadBlockSize = 27,
        /// <summary><c>kvdByteLength</c> is 0 but <c>kvdByteOffset</c> is not.</summary>
        KvdOffsetWithoutLength = 28,
        /// <summary>A key/value entry's <c>keyAndValueByteLength</c> is below 2.</summary>
        KvdEntryTooShort = 29,
        /// <summary>A key/value entry is longer than the key/value bytes left.</summary>
        KvdEntryTruncated = 30,
        /// <summary>A key has no NUL terminator inside its entry.</summary>
        KvdKeyNotTerminated = 31,
        /// <summary>A key is empty (its NUL comes first).</summary>
        KvdEmptyKey = 32,
        /// <summary>The 0-3 alignment padding bytes after an entry do not fit in the key/value data.</summary>
        KvdPaddingTruncated = 33,
        /// <summary>A <c>valuePadding</c> byte is not 0x00.</summary>
        KvdPaddingNotZero = 34,
        /// <summary>1-4 stray bytes are left over after the last key/value entry and its padding.</summary>
        KvdTrailingBytes = 35,
        /// <summary>A key appears more than once (KTX section 3.11: keys are unique).</summary>
        KvdDuplicateKey = 36,
        /// <summary><c>kvdByteLength</c> does not match section 3.11's length formula (unaligned KVD start).</summary>
        KvdLengthMismatch = 37,
        /// <summary><c>sgdByteLength</c> is not <c>images * descriptor size</c>.</summary>
        ImageTableLength = 38,
        /// <summary>An image descriptor has <c>sliceByteLength</c> 0.</summary>
        ImageZeroLength = 39,
        /// <summary>An image does not lie inside its own mipmap level.</summary>
        ImageOutsideLevel = 40,
        /// <summary>Memory for the parse could not be allocated.</summary>
        OutOfMemory = 41,
        /// <summary>Caller error: a level, layer, or face index is out of range.</summary>
        IndexOutOfRange = 42,
        /// <summary><c>supercompressionScheme</c> does not match the XUASTC LDR texture format (e.g. scheme 4 or 6; expected 5, or legacy 1).</summary>
        SchemeModelMismatch = 43,
        /// <summary><c>sgdByteLength</c> is 0 but <c>sgdByteOffset</c> is not (KTX 2.0 section 3.9.5).</summary>
        SgdOffsetWithoutLength = 44,
        /// <summary><c>dfdByteOffset</c> does not immediately follow the level index (<c>80 + 24 * max(1, levelCount)</c>, KTX 2.0 section 2).</summary>
        DfdOffsetMismatch = 45,
        /// <summary>The DFD is not one Khronos basic descriptor block (<c>vendorId</c> != 0, <c>descriptorType</c> != 0, <c>versionNumber</c> != 2, or <c>descriptorBlockSize</c> != <c>dfdTotalSize - 4</c>).</summary>
        BadDfdHeader = 46,
        /// <summary>More than <see cref="Ktx2.MaxKeyValueEntries"/> (4096) key/value entries.</summary>
        KvdTooManyEntries = 47,
        /// <summary><c>sgdByteOffset</c> is not the next 8-byte boundary after the DFD/KVD (KTX 2.0 section 3.12.1).</summary>
        SgdOffsetMismatch = 48,
        /// <summary>A byte in <c>sgdPadding</c> (<c>[meta_end, sgdByteOffset)</c>) is not 0x00 (KTX 2.0 section 2).</summary>
        SgdPaddingNotZero = 49,
        /// <summary>A level does not start immediately after the SGD or the next smaller level (gap, overlap, or wrong level order; KTX 2.0 sections 2, 3.13).</summary>
        LevelOffsetMismatch = 50,
        /// <summary>An internal error (sentinel for parameterless/message <see cref="Ktx2Exception"/> constructors).</summary>
        Internal = 51,
    }

    /// <summary>
    /// Structured KTX2 container error, matching every variant and <see cref="DecodeErrorKind"/> mapping of Rust
    /// <c>xuastc_dec::ktx2::Ktx2Error</c>.
    /// </summary>
    public readonly struct Ktx2Error : IEquatable<Ktx2Error>
    {
        /// <summary>No error sentinel.</summary>
        public static readonly Ktx2Error Ok = default;

        private readonly ulong _u64A;
        private readonly ulong _u64B;
        private readonly ulong _u64C;
        private readonly uint _u32A;
        private readonly uint _u32B;
        private readonly uint _u32C;
        private readonly uint _u32D;
        private readonly Ktx2Region _region;
        private readonly bool _flag;

        /// <summary>The specific KTX2 error variant.</summary>
        public Ktx2ErrorKind Kind { get; }

        private Ktx2Error(
            Ktx2ErrorKind kind,
            Ktx2Region region = default,
            ulong u64A = 0ul,
            ulong u64B = 0ul,
            ulong u64C = 0ul,
            uint u32A = 0u,
            uint u32B = 0u,
            uint u32C = 0u,
            uint u32D = 0u,
            bool flag = false)
        {
            Kind = kind;
            _region = region;
            _u64A = u64A;
            _u64B = u64B;
            _u64C = u64C;
            _u32A = u32A;
            _u32B = u32B;
            _u32C = u32C;
            _u32D = u32D;
            _flag = flag;
        }

        /// <summary>True when <see cref="Kind"/> is <see cref="Ktx2ErrorKind.None"/>.</summary>
        public bool IsOk => Kind == Ktx2ErrorKind.None;

        /// <summary>
        /// Maps to the stable top-level <see cref="DecodeErrorKind"/>.
        /// Rust: <c>Ktx2Error::kind()</c>.
        /// </summary>
        public DecodeErrorKind ErrorKind => Kind switch
        {
            Ktx2ErrorKind.None => DecodeErrorKind.None,
            Ktx2ErrorKind.UnsupportedVkFormat => DecodeErrorKind.Unsupported,
            Ktx2ErrorKind.Not2d => DecodeErrorKind.Unsupported,
            Ktx2ErrorKind.UnsupportedScheme => DecodeErrorKind.Unsupported,
            Ktx2ErrorKind.NoImageTable => DecodeErrorKind.Unsupported,
            Ktx2ErrorKind.NotXuastcLdr => DecodeErrorKind.Unsupported,
            Ktx2ErrorKind.FileTooLarge => DecodeErrorKind.LimitExceeded,
            Ktx2ErrorKind.TextureTooLarge => DecodeErrorKind.LimitExceeded,
            Ktx2ErrorKind.LevelCountTooHigh => DecodeErrorKind.LimitExceeded,
            Ktx2ErrorKind.TooManyLayers => DecodeErrorKind.LimitExceeded,
            Ktx2ErrorKind.UncompressedLengthTooLarge => DecodeErrorKind.LimitExceeded,
            Ktx2ErrorKind.KvdTooManyEntries => DecodeErrorKind.LimitExceeded,
            Ktx2ErrorKind.IndexOutOfRange => DecodeErrorKind.InvalidArgument,
            Ktx2ErrorKind.OutOfMemory => DecodeErrorKind.OutOfMemory,
            Ktx2ErrorKind.Internal => DecodeErrorKind.Internal,
            _ => DecodeErrorKind.InvalidContainer,
        };

        // ---------------------------------------------------------------------------------------------------------
        // Variant-specific payload accessors (return 0/default when not applicable to the active variant)

        /// <summary>Region for <see cref="Ktx2ErrorKind.RegionOffsetTooLow"/> and <see cref="Ktx2ErrorKind.RegionOutOfBounds"/>.</summary>
        public Ktx2Region Region => _region;

        /// <summary>File length (<see cref="Ktx2ErrorKind.FileTooSmall"/>, <see cref="Ktx2ErrorKind.FileTooLarge"/>), region length (<see cref="Ktx2ErrorKind.RegionOutOfBounds"/>), or level/entry length.</summary>
        public ulong Length => Kind switch
        {
            Ktx2ErrorKind.FileTooSmall => _u64A,
            Ktx2ErrorKind.FileTooLarge => _u64A,
            Ktx2ErrorKind.RegionOutOfBounds => _u64B,
            Ktx2ErrorKind.BadDfdLength => _u32A,
            Ktx2ErrorKind.KvdEntryTooShort => _u32B,
            Ktx2ErrorKind.KvdEntryTruncated => _u32B,
            _ => 0ul,
        };

        /// <summary>Region offset (<see cref="Ktx2ErrorKind.RegionOffsetTooLow"/>, <see cref="Ktx2ErrorKind.RegionOutOfBounds"/>) or KVD entry/offset.</summary>
        public ulong Offset => Kind switch
        {
            Ktx2ErrorKind.RegionOffsetTooLow => _u64A,
            Ktx2ErrorKind.RegionOutOfBounds => _u64A,
            Ktx2ErrorKind.KvdOffsetWithoutLength => _u32A,
            Ktx2ErrorKind.KvdEntryTooShort => _u32A,
            Ktx2ErrorKind.KvdEntryTruncated => _u32A,
            Ktx2ErrorKind.KvdKeyNotTerminated => _u32A,
            Ktx2ErrorKind.KvdEmptyKey => _u32A,
            Ktx2ErrorKind.KvdPaddingTruncated => _u32A,
            Ktx2ErrorKind.KvdPaddingNotZero => _u32A,
            Ktx2ErrorKind.KvdTrailingBytes => _u32A,
            Ktx2ErrorKind.KvdDuplicateKey => _u32A,
            Ktx2ErrorKind.KvdLengthMismatch => _u32A,
            Ktx2ErrorKind.SgdOffsetWithoutLength => _u64A,
            _ => 0ul,
        };

        /// <summary>File length in bytes for <see cref="Ktx2ErrorKind.RegionOutOfBounds"/>.</summary>
        public ulong FileLen => Kind == Ktx2ErrorKind.RegionOutOfBounds ? _u64C : 0ul;

        /// <summary><c>vkFormat</c> for <see cref="Ktx2ErrorKind.UnsupportedVkFormat"/>.</summary>
        public uint VkFormat => Kind == Ktx2ErrorKind.UnsupportedVkFormat ? _u32A : 0u;

        /// <summary><c>typeSize</c> for <see cref="Ktx2ErrorKind.BadTypeSize"/>.</summary>
        public uint TypeSize => Kind == Ktx2ErrorKind.BadTypeSize ? _u32A : 0u;

        /// <summary>Texture width for <see cref="Ktx2ErrorKind.Not2d"/>, <see cref="Ktx2ErrorKind.TextureTooLarge"/>, <see cref="Ktx2ErrorKind.CubemapNotSquare"/>.</summary>
        public uint Width => (Kind == Ktx2ErrorKind.Not2d || Kind == Ktx2ErrorKind.TextureTooLarge || Kind == Ktx2ErrorKind.CubemapNotSquare) ? _u32A : 0u;

        /// <summary>Texture height for <see cref="Ktx2ErrorKind.Not2d"/>, <see cref="Ktx2ErrorKind.TextureTooLarge"/>, <see cref="Ktx2ErrorKind.CubemapNotSquare"/>.</summary>
        public uint Height => (Kind == Ktx2ErrorKind.Not2d || Kind == Ktx2ErrorKind.TextureTooLarge || Kind == Ktx2ErrorKind.CubemapNotSquare) ? _u32B : 0u;

        /// <summary>Texture depth for <see cref="Ktx2ErrorKind.Not2d"/>.</summary>
        public uint Depth => Kind == Ktx2ErrorKind.Not2d ? _u32C : 0u;

        /// <summary><c>faceCount</c> for <see cref="Ktx2ErrorKind.BadFaceCount"/>.</summary>
        public uint FaceCount => Kind == Ktx2ErrorKind.BadFaceCount ? _u32A : 0u;

        /// <summary><c>levelCount</c> for <see cref="Ktx2ErrorKind.LevelCountTooHigh"/> and <see cref="Ktx2ErrorKind.TooManyLevels"/>.</summary>
        public uint LevelCount => (Kind == Ktx2ErrorKind.LevelCountTooHigh || Kind == Ktx2ErrorKind.TooManyLevels) ? _u32A : 0u;

        /// <summary>Maximum allowed level count for <see cref="Ktx2ErrorKind.TooManyLevels"/>.</summary>
        public uint MaxLevels => Kind == Ktx2ErrorKind.TooManyLevels ? _u32B : 0u;

        /// <summary><c>layerCount</c> for <see cref="Ktx2ErrorKind.TooManyLayers"/>.</summary>
        public uint LayerCount => Kind == Ktx2ErrorKind.TooManyLayers ? _u32A : 0u;

        /// <summary><c>supercompressionScheme</c> for <see cref="Ktx2ErrorKind.UnsupportedScheme"/>, <see cref="Ktx2ErrorKind.SchemeModelMismatch"/>, and <see cref="Ktx2ErrorKind.NoImageTable"/>.</summary>
        public uint Scheme => (Kind == Ktx2ErrorKind.UnsupportedScheme || Kind == Ktx2ErrorKind.SchemeModelMismatch || Kind == Ktx2ErrorKind.NoImageTable) ? _u32A : 0u;

        /// <summary>Level index for level/image/index errors.</summary>
        public uint Level => Kind switch
        {
            Ktx2ErrorKind.LevelZeroLength => _u32A,
            Ktx2ErrorKind.UncompressedLengthTooLarge => _u32A,
            Ktx2ErrorKind.UncompressedLengthNotZero => _u32A,
            Ktx2ErrorKind.UncompressedLengthZero => _u32A,
            Ktx2ErrorKind.LevelOffsetMismatch => _u32A,
            Ktx2ErrorKind.ImageOutsideLevel => _u32B,
            Ktx2ErrorKind.IndexOutOfRange => _u32A,
            _ => 0u,
        };

        /// <summary>Layer index for <see cref="Ktx2ErrorKind.IndexOutOfRange"/>.</summary>
        public uint Layer => Kind == Ktx2ErrorKind.IndexOutOfRange ? _u32B : 0u;

        /// <summary>Face index for <see cref="Ktx2ErrorKind.IndexOutOfRange"/>.</summary>
        public uint Face => Kind == Ktx2ErrorKind.IndexOutOfRange ? _u32C : 0u;

        /// <summary><c>uncompressedByteLength</c> for <see cref="Ktx2ErrorKind.UncompressedLengthTooLarge"/> and <see cref="Ktx2ErrorKind.UncompressedLengthNotZero"/>.</summary>
        public ulong UncompressedByteLength =>
            (Kind == Ktx2ErrorKind.UncompressedLengthTooLarge || Kind == Ktx2ErrorKind.UncompressedLengthNotZero) ? _u64A : 0ul;

        /// <summary>DFD word 0 (<c>dfdTotalSize</c>) for <see cref="Ktx2ErrorKind.DfdTotalSizeMismatch"/> and <see cref="Ktx2ErrorKind.DfdKvdGap"/>.</summary>
        public uint TotalSize => (Kind == Ktx2ErrorKind.DfdTotalSizeMismatch || Kind == Ktx2ErrorKind.DfdKvdGap) ? _u32A : 0u;

        /// <summary><c>dfdByteLength</c> for <see cref="Ktx2ErrorKind.DfdTotalSizeMismatch"/>.</summary>
        public uint DfdByteLength => Kind == Ktx2ErrorKind.DfdTotalSizeMismatch ? _u32B : 0u;

        /// <summary>Wrapping <c>kvdByteOffset - dfdByteOffset</c> for <see cref="Ktx2ErrorKind.DfdKvdGap"/>.</summary>
        public uint KvdMinusDfd => Kind == Ktx2ErrorKind.DfdKvdGap ? _u32B : 0u;

        /// <summary>DFD <c>transferFunction</c> byte for <see cref="Ktx2ErrorKind.BadTransferFunction"/>.</summary>
        public byte Transfer => Kind == Ktx2ErrorKind.BadTransferFunction ? unchecked((byte)_u32A) : (byte)0;

        /// <summary>DFD <c>colorModel</c> byte for <see cref="Ktx2ErrorKind.NotXuastcLdr"/>.</summary>
        public byte ColorModel => Kind == Ktx2ErrorKind.NotXuastcLdr ? unchecked((byte)_u32A) : (byte)0;

        /// <summary>DFD block width for <see cref="Ktx2ErrorKind.BadBlockSize"/>.</summary>
        public uint BlockWidth => Kind == Ktx2ErrorKind.BadBlockSize ? _u32A : 0u;

        /// <summary>DFD block height for <see cref="Ktx2ErrorKind.BadBlockSize"/>.</summary>
        public uint BlockHeight => Kind == Ktx2ErrorKind.BadBlockSize ? _u32B : 0u;

        /// <summary>Remaining KVD bytes for <see cref="Ktx2ErrorKind.KvdEntryTruncated"/>.</summary>
        public uint Remaining => Kind == Ktx2ErrorKind.KvdEntryTruncated ? _u32C : 0u;

        /// <summary>File offset of the first non-zero padding byte for <see cref="Ktx2ErrorKind.KvdPaddingNotZero"/> or <see cref="Ktx2ErrorKind.SgdPaddingNotZero"/>.</summary>
        public uint PaddingOffset => Kind switch
        {
            Ktx2ErrorKind.KvdPaddingNotZero => _u32B,
            Ktx2ErrorKind.SgdPaddingNotZero => unchecked((uint)_u64A),
            _ => 0u,
        };

        /// <summary>64-bit file offset of the first non-zero padding byte for <see cref="Ktx2ErrorKind.SgdPaddingNotZero"/> or <see cref="Ktx2ErrorKind.KvdPaddingNotZero"/>.</summary>
        public ulong SgdPaddingOffset => Kind switch
        {
            Ktx2ErrorKind.SgdPaddingNotZero => _u64A,
            Ktx2ErrorKind.KvdPaddingNotZero => _u32B,
            _ => 0ul,
        };

        /// <summary>Value of the non-zero padding byte for <see cref="Ktx2ErrorKind.KvdPaddingNotZero"/> or <see cref="Ktx2ErrorKind.SgdPaddingNotZero"/>.</summary>
        public byte PaddingValue => Kind switch
        {
            Ktx2ErrorKind.KvdPaddingNotZero => unchecked((byte)_u32C),
            Ktx2ErrorKind.SgdPaddingNotZero => unchecked((byte)_u32A),
            _ => (byte)0,
        };

        /// <summary>DFD <c>vendorId</c> for <see cref="Ktx2ErrorKind.BadDfdHeader"/>.</summary>
        public uint VendorId => Kind == Ktx2ErrorKind.BadDfdHeader ? _u32A : 0u;

        /// <summary>DFD <c>descriptorType</c> for <see cref="Ktx2ErrorKind.BadDfdHeader"/>.</summary>
        public uint DescriptorType => Kind == Ktx2ErrorKind.BadDfdHeader ? _u32B : 0u;

        /// <summary>DFD <c>versionNumber</c> for <see cref="Ktx2ErrorKind.BadDfdHeader"/>.</summary>
        public uint VersionNumber => Kind == Ktx2ErrorKind.BadDfdHeader ? _u32C : 0u;

        /// <summary>DFD <c>descriptorBlockSize</c> for <see cref="Ktx2ErrorKind.BadDfdHeader"/>.</summary>
        public uint DescriptorBlockSize => Kind == Ktx2ErrorKind.BadDfdHeader ? _u32D : 0u;

        /// <summary>Maximum allowed KVD entry count for <see cref="Ktx2ErrorKind.KvdTooManyEntries"/>.</summary>
        public uint MaxEntries => Kind == Ktx2ErrorKind.KvdTooManyEntries ? _u32A : 0u;

        /// <summary>Number of stray trailing KVD bytes (1-4) for <see cref="Ktx2ErrorKind.KvdTrailingBytes"/>.</summary>
        public uint Count => Kind == Ktx2ErrorKind.KvdTrailingBytes ? _u32B : 0u;

        /// <summary>Entry or image index for <see cref="Ktx2ErrorKind.KvdDuplicateKey"/>, <see cref="Ktx2ErrorKind.ImageZeroLength"/>, <see cref="Ktx2ErrorKind.ImageOutsideLevel"/>.</summary>
        public uint Index => Kind switch
        {
            Ktx2ErrorKind.KvdDuplicateKey => _u32B,
            Ktx2ErrorKind.ImageZeroLength => _u32A,
            Ktx2ErrorKind.ImageOutsideLevel => _u32A,
            _ => 0u,
        };

        /// <summary><c>kvdByteOffset</c> for <see cref="Ktx2ErrorKind.KvdLengthMismatch"/>.</summary>
        public uint KvdByteOffset => Kind == Ktx2ErrorKind.KvdLengthMismatch ? _u32A : 0u;

        /// <summary><c>kvdByteLength</c> for <see cref="Ktx2ErrorKind.KvdLengthMismatch"/>.</summary>
        public uint KvdByteLength => Kind == Ktx2ErrorKind.KvdLengthMismatch ? _u32B : 0u;

        /// <summary>Expected size or offset for <see cref="Ktx2ErrorKind.KvdLengthMismatch"/>, <see cref="Ktx2ErrorKind.ImageTableLength"/>, <see cref="Ktx2ErrorKind.DfdOffsetMismatch"/>, <see cref="Ktx2ErrorKind.SgdOffsetMismatch"/>, or <see cref="Ktx2ErrorKind.LevelOffsetMismatch"/>.</summary>
        public ulong Expected => Kind switch
        {
            Ktx2ErrorKind.KvdLengthMismatch => _u64A,
            Ktx2ErrorKind.ImageTableLength => _u64A,
            Ktx2ErrorKind.DfdOffsetMismatch => _u32A,
            Ktx2ErrorKind.SgdOffsetMismatch => _u64A,
            Ktx2ErrorKind.LevelOffsetMismatch => _u64A,
            _ => 0ul,
        };

        /// <summary>Actual size or offset for <see cref="Ktx2ErrorKind.ImageTableLength"/>, <see cref="Ktx2ErrorKind.DfdOffsetMismatch"/>, <see cref="Ktx2ErrorKind.SgdOffsetMismatch"/>, or <see cref="Ktx2ErrorKind.LevelOffsetMismatch"/>.</summary>
        public ulong Actual => Kind switch
        {
            Ktx2ErrorKind.ImageTableLength => _u64B,
            Ktx2ErrorKind.DfdOffsetMismatch => _u32B,
            Ktx2ErrorKind.SgdOffsetMismatch => _u64B,
            Ktx2ErrorKind.LevelOffsetMismatch => _u64B,
            _ => 0ul,
        };

        /// <summary><c>sliceByteOffset</c> for <see cref="Ktx2ErrorKind.ImageOutsideLevel"/>.</summary>
        public uint SliceByteOffset => Kind == Ktx2ErrorKind.ImageOutsideLevel ? _u32C : 0u;

        /// <summary><c>sliceByteLength</c> for <see cref="Ktx2ErrorKind.ImageOutsideLevel"/>.</summary>
        public uint SliceByteLength => Kind == Ktx2ErrorKind.ImageOutsideLevel ? _u32D : 0u;

        /// <summary>The level's <c>byteLength</c> for <see cref="Ktx2ErrorKind.ImageOutsideLevel"/>.</summary>
        public ulong LevelByteLength => Kind == Ktx2ErrorKind.ImageOutsideLevel ? _u64A : 0ul;

        /// <summary>True if the image still lies inside the file for <see cref="Ktx2ErrorKind.ImageOutsideLevel"/>.</summary>
        public bool WithinFile => Kind == Ktx2ErrorKind.ImageOutsideLevel && _flag;

        // ---------------------------------------------------------------------------------------------------------
        // Factory methods (1-to-1 with Rust Ktx2Error variants)

        /// <summary>Creates a <see cref="Ktx2ErrorKind.FileTooSmall"/> error.</summary>
        public static Ktx2Error FileTooSmall(ulong len) => new Ktx2Error(Ktx2ErrorKind.FileTooSmall, u64A: len);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.FileTooLarge"/> error.</summary>
        public static Ktx2Error FileTooLarge(ulong len) => new Ktx2Error(Ktx2ErrorKind.FileTooLarge, u64A: len);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.BadIdentifier"/> error.</summary>
        public static Ktx2Error BadIdentifier() => new Ktx2Error(Ktx2ErrorKind.BadIdentifier);

        /// <summary>Creates an <see cref="Ktx2ErrorKind.UnsupportedVkFormat"/> error.</summary>
        public static Ktx2Error UnsupportedVkFormat(uint vkFormat) => new Ktx2Error(Ktx2ErrorKind.UnsupportedVkFormat, u32A: vkFormat);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.BadTypeSize"/> error.</summary>
        public static Ktx2Error BadTypeSize(uint typeSize) => new Ktx2Error(Ktx2ErrorKind.BadTypeSize, u32A: typeSize);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.Not2d"/> error.</summary>
        public static Ktx2Error Not2d(uint width, uint height, uint depth) =>
            new Ktx2Error(Ktx2ErrorKind.Not2d, u32A: width, u32B: height, u32C: depth);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.TextureTooLarge"/> error.</summary>
        public static Ktx2Error TextureTooLarge(uint width, uint height) =>
            new Ktx2Error(Ktx2ErrorKind.TextureTooLarge, u32A: width, u32B: height);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.BadFaceCount"/> error.</summary>
        public static Ktx2Error BadFaceCount(uint faceCount) => new Ktx2Error(Ktx2ErrorKind.BadFaceCount, u32A: faceCount);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.CubemapNotSquare"/> error.</summary>
        public static Ktx2Error CubemapNotSquare(uint width, uint height) =>
            new Ktx2Error(Ktx2ErrorKind.CubemapNotSquare, u32A: width, u32B: height);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.LevelCountZero"/> error.</summary>
        public static Ktx2Error LevelCountZero() => new Ktx2Error(Ktx2ErrorKind.LevelCountZero);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.LevelCountTooHigh"/> error.</summary>
        public static Ktx2Error LevelCountTooHigh(uint levelCount) => new Ktx2Error(Ktx2ErrorKind.LevelCountTooHigh, u32A: levelCount);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.TooManyLevels"/> error.</summary>
        public static Ktx2Error TooManyLevels(uint levelCount, uint maxLevels) =>
            new Ktx2Error(Ktx2ErrorKind.TooManyLevels, u32A: levelCount, u32B: maxLevels);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.TooManyLayers"/> error.</summary>
        public static Ktx2Error TooManyLayers(uint layerCount) => new Ktx2Error(Ktx2ErrorKind.TooManyLayers, u32A: layerCount);

        /// <summary>Creates an <see cref="Ktx2ErrorKind.UnsupportedScheme"/> error.</summary>
        public static Ktx2Error UnsupportedScheme(uint scheme) => new Ktx2Error(Ktx2ErrorKind.UnsupportedScheme, u32A: scheme);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.NoImageTable"/> error.</summary>
        public static Ktx2Error NoImageTable(uint scheme) => new Ktx2Error(Ktx2ErrorKind.NoImageTable, u32A: scheme);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.RegionOffsetTooLow"/> error.</summary>
        public static Ktx2Error RegionOffsetTooLow(Ktx2Region region, ulong offset) =>
            new Ktx2Error(Ktx2ErrorKind.RegionOffsetTooLow, region: region, u64A: offset);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.RegionOutOfBounds"/> error.</summary>
        public static Ktx2Error RegionOutOfBounds(Ktx2Region region, ulong offset, ulong length, ulong fileLen) =>
            new Ktx2Error(Ktx2ErrorKind.RegionOutOfBounds, region: region, u64A: offset, u64B: length, u64C: fileLen);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.LevelZeroLength"/> error.</summary>
        public static Ktx2Error LevelZeroLength(uint level) => new Ktx2Error(Ktx2ErrorKind.LevelZeroLength, u32A: level);

        /// <summary>Creates an <see cref="Ktx2ErrorKind.UncompressedLengthTooLarge"/> error.</summary>
        public static Ktx2Error UncompressedLengthTooLarge(uint level, ulong value) =>
            new Ktx2Error(Ktx2ErrorKind.UncompressedLengthTooLarge, u64A: value, u32A: level);

        /// <summary>Creates an <see cref="Ktx2ErrorKind.UncompressedLengthNotZero"/> error.</summary>
        public static Ktx2Error UncompressedLengthNotZero(uint level, ulong value) =>
            new Ktx2Error(Ktx2ErrorKind.UncompressedLengthNotZero, u64A: value, u32A: level);

        /// <summary>Creates an <see cref="Ktx2ErrorKind.UncompressedLengthZero"/> error.</summary>
        public static Ktx2Error UncompressedLengthZero(uint level) => new Ktx2Error(Ktx2ErrorKind.UncompressedLengthZero, u32A: level);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.BadDfdLength"/> error.</summary>
        public static Ktx2Error BadDfdLength(uint length) => new Ktx2Error(Ktx2ErrorKind.BadDfdLength, u32A: length);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.DfdTotalSizeMismatch"/> error.</summary>
        public static Ktx2Error DfdTotalSizeMismatch(uint totalSize, uint dfdByteLength) =>
            new Ktx2Error(Ktx2ErrorKind.DfdTotalSizeMismatch, u32A: totalSize, u32B: dfdByteLength);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.DfdKvdGap"/> error.</summary>
        public static Ktx2Error DfdKvdGap(uint totalSize, uint kvdMinusDfd) =>
            new Ktx2Error(Ktx2ErrorKind.DfdKvdGap, u32A: totalSize, u32B: kvdMinusDfd);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.BadTransferFunction"/> error.</summary>
        public static Ktx2Error BadTransferFunction(byte transfer) => new Ktx2Error(Ktx2ErrorKind.BadTransferFunction, u32A: transfer);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.NotXuastcLdr"/> error.</summary>
        public static Ktx2Error NotXuastcLdr(byte colorModel) => new Ktx2Error(Ktx2ErrorKind.NotXuastcLdr, u32A: colorModel);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.BadBlockSize"/> error.</summary>
        public static Ktx2Error BadBlockSize(uint blockWidth, uint blockHeight) =>
            new Ktx2Error(Ktx2ErrorKind.BadBlockSize, u32A: blockWidth, u32B: blockHeight);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.KvdOffsetWithoutLength"/> error.</summary>
        public static Ktx2Error KvdOffsetWithoutLength(uint offset) => new Ktx2Error(Ktx2ErrorKind.KvdOffsetWithoutLength, u32A: offset);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.KvdEntryTooShort"/> error.</summary>
        public static Ktx2Error KvdEntryTooShort(uint offset, uint length) =>
            new Ktx2Error(Ktx2ErrorKind.KvdEntryTooShort, u32A: offset, u32B: length);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.KvdEntryTruncated"/> error.</summary>
        public static Ktx2Error KvdEntryTruncated(uint offset, uint length, uint remaining) =>
            new Ktx2Error(Ktx2ErrorKind.KvdEntryTruncated, u32A: offset, u32B: length, u32C: remaining);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.KvdKeyNotTerminated"/> error.</summary>
        public static Ktx2Error KvdKeyNotTerminated(uint offset) => new Ktx2Error(Ktx2ErrorKind.KvdKeyNotTerminated, u32A: offset);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.KvdEmptyKey"/> error.</summary>
        public static Ktx2Error KvdEmptyKey(uint offset) => new Ktx2Error(Ktx2ErrorKind.KvdEmptyKey, u32A: offset);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.KvdPaddingTruncated"/> error.</summary>
        public static Ktx2Error KvdPaddingTruncated(uint offset) => new Ktx2Error(Ktx2ErrorKind.KvdPaddingTruncated, u32A: offset);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.KvdPaddingNotZero"/> error.</summary>
        public static Ktx2Error KvdPaddingNotZero(uint offset, uint paddingOffset, byte value) =>
            new Ktx2Error(Ktx2ErrorKind.KvdPaddingNotZero, u32A: offset, u32B: paddingOffset, u32C: value);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.KvdTrailingBytes"/> error.</summary>
        public static Ktx2Error KvdTrailingBytes(uint offset, uint count) =>
            new Ktx2Error(Ktx2ErrorKind.KvdTrailingBytes, u32A: offset, u32B: count);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.KvdDuplicateKey"/> error.</summary>
        public static Ktx2Error KvdDuplicateKey(uint offset, uint index) =>
            new Ktx2Error(Ktx2ErrorKind.KvdDuplicateKey, u32A: offset, u32B: index);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.KvdLengthMismatch"/> error.</summary>
        public static Ktx2Error KvdLengthMismatch(uint kvdByteOffset, uint kvdByteLength, ulong expected) =>
            new Ktx2Error(Ktx2ErrorKind.KvdLengthMismatch, u64A: expected, u32A: kvdByteOffset, u32B: kvdByteLength);

        /// <summary>Creates an <see cref="Ktx2ErrorKind.ImageTableLength"/> error.</summary>
        public static Ktx2Error ImageTableLength(ulong expected, ulong actual) =>
            new Ktx2Error(Ktx2ErrorKind.ImageTableLength, u64A: expected, u64B: actual);

        /// <summary>Creates an <see cref="Ktx2ErrorKind.ImageZeroLength"/> error.</summary>
        public static Ktx2Error ImageZeroLength(uint index) => new Ktx2Error(Ktx2ErrorKind.ImageZeroLength, u32A: index);

        /// <summary>Creates an <see cref="Ktx2ErrorKind.ImageOutsideLevel"/> error.</summary>
        public static Ktx2Error ImageOutsideLevel(
            uint index,
            uint level,
            uint sliceByteOffset,
            uint sliceByteLength,
            ulong levelByteLength,
            bool withinFile) =>
            new Ktx2Error(
                Ktx2ErrorKind.ImageOutsideLevel,
                u64A: levelByteLength,
                u32A: index,
                u32B: level,
                u32C: sliceByteOffset,
                u32D: sliceByteLength,
                flag: withinFile);

        /// <summary>Creates an <see cref="Ktx2ErrorKind.OutOfMemory"/> error.</summary>
        public static Ktx2Error OutOfMemory() => new Ktx2Error(Ktx2ErrorKind.OutOfMemory);

        /// <summary>Creates an <see cref="Ktx2ErrorKind.IndexOutOfRange"/> error.</summary>
        public static Ktx2Error IndexOutOfRange(uint level, uint layer, uint face) =>
            new Ktx2Error(Ktx2ErrorKind.IndexOutOfRange, u32A: level, u32B: layer, u32C: face);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.SchemeModelMismatch"/> error.</summary>
        public static Ktx2Error SchemeModelMismatch(uint scheme) =>
            new Ktx2Error(Ktx2ErrorKind.SchemeModelMismatch, u32A: scheme);

        /// <summary>Creates an <see cref="Ktx2ErrorKind.SgdOffsetWithoutLength"/> error.</summary>
        public static Ktx2Error SgdOffsetWithoutLength(ulong offset) =>
            new Ktx2Error(Ktx2ErrorKind.SgdOffsetWithoutLength, u64A: offset);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.DfdOffsetMismatch"/> error.</summary>
        public static Ktx2Error DfdOffsetMismatch(uint expected, uint actual) =>
            new Ktx2Error(Ktx2ErrorKind.DfdOffsetMismatch, u32A: expected, u32B: actual);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.BadDfdHeader"/> error.</summary>
        public static Ktx2Error BadDfdHeader(uint vendorId, uint descriptorType, uint versionNumber, uint descriptorBlockSize) =>
            new Ktx2Error(Ktx2ErrorKind.BadDfdHeader, u32A: vendorId, u32B: descriptorType, u32C: versionNumber, u32D: descriptorBlockSize);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.KvdTooManyEntries"/> error.</summary>
        public static Ktx2Error KvdTooManyEntries(uint maxEntries) =>
            new Ktx2Error(Ktx2ErrorKind.KvdTooManyEntries, u32A: maxEntries);

        /// <summary>Creates an <see cref="Ktx2ErrorKind.SgdOffsetMismatch"/> error.</summary>
        public static Ktx2Error SgdOffsetMismatch(ulong expected, ulong actual) =>
            new Ktx2Error(Ktx2ErrorKind.SgdOffsetMismatch, u64A: expected, u64B: actual);

        /// <summary>Creates an <see cref="Ktx2ErrorKind.SgdPaddingNotZero"/> error.</summary>
        public static Ktx2Error SgdPaddingNotZero(ulong paddingOffset, byte value) =>
            new Ktx2Error(Ktx2ErrorKind.SgdPaddingNotZero, u64A: paddingOffset, u32A: value);

        /// <summary>Creates a <see cref="Ktx2ErrorKind.LevelOffsetMismatch"/> error.</summary>
        public static Ktx2Error LevelOffsetMismatch(uint level, ulong expected, ulong actual) =>
            new Ktx2Error(Ktx2ErrorKind.LevelOffsetMismatch, u64A: expected, u64B: actual, u32A: level);

        /// <summary>Creates an <see cref="Ktx2ErrorKind.Internal"/> error.</summary>
        public static Ktx2Error Internal() => new Ktx2Error(Ktx2ErrorKind.Internal);

        /// <inheritdoc />
        public override string ToString()
        {
            return Kind switch
            {
                Ktx2ErrorKind.None => "ok",
                Ktx2ErrorKind.FileTooSmall => FormattableString.Invariant($"file too small for a KTX2 file ({_u64A} bytes)"),
                Ktx2ErrorKind.FileTooLarge => FormattableString.Invariant($"file too large ({_u64A} bytes, max 4 GiB - 1)"),
                Ktx2ErrorKind.BadIdentifier => "KTX2 file identifier not present",
                Ktx2ErrorKind.UnsupportedVkFormat => FormattableString.Invariant($"vkFormat {_u32A} is not VK_FORMAT_UNDEFINED (0), not an XUASTC LDR file"),
                Ktx2ErrorKind.BadTypeSize => FormattableString.Invariant($"typeSize {_u32A} is not 1"),
                Ktx2ErrorKind.Not2d => FormattableString.Invariant($"not a 2D texture ({_u32A}x{_u32B}, depth {_u32C})"),
                Ktx2ErrorKind.TextureTooLarge => FormattableString.Invariant($"texture too large ({_u32A}x{_u32B}, max {Ktx2.MaxSupportedTextureDimension})"),
                Ktx2ErrorKind.BadFaceCount => FormattableString.Invariant($"faceCount {_u32A} is not 1 or 6"),
                Ktx2ErrorKind.CubemapNotSquare => FormattableString.Invariant($"cubemap is not square ({_u32A}x{_u32B})"),
                Ktx2ErrorKind.LevelCountZero => "levelCount is 0",
                Ktx2ErrorKind.LevelCountTooHigh => FormattableString.Invariant($"levelCount {_u32A} is above {Ktx2.MaxSupportedLevelCount}"),
                Ktx2ErrorKind.TooManyLevels => FormattableString.Invariant($"levelCount {_u32A} exceeds {_u32B}, the most the base size allows (KTX 3.7)"),
                Ktx2ErrorKind.TooManyLayers => FormattableString.Invariant($"layerCount {_u32A} is above {Ktx2.MaxSupportedLayerCount}"),
                Ktx2ErrorKind.UnsupportedScheme => FormattableString.Invariant($"unsupported supercompressionScheme {_u32A}"),
                Ktx2ErrorKind.NoImageTable => FormattableString.Invariant($"supercompressionScheme {_u32A} has no XUASTC image table (expected 5, or legacy 1)"),
                Ktx2ErrorKind.RegionOffsetTooLow => FormattableString.Invariant($"{_region} offset {_u64A} is inside the header"),
                Ktx2ErrorKind.RegionOutOfBounds => FormattableString.Invariant($"{_region} (offset {_u64A}, length {_u64B}) does not fit in the file ({_u64C} bytes)"),
                Ktx2ErrorKind.LevelZeroLength => FormattableString.Invariant($"level {_u32A} has byteLength 0"),
                Ktx2ErrorKind.UncompressedLengthTooLarge => FormattableString.Invariant($"level {_u32A} has uncompressedByteLength {_u64A} (2 GiB or more)"),
                Ktx2ErrorKind.UncompressedLengthNotZero => FormattableString.Invariant($"level {_u32A} has uncompressedByteLength {_u64A} (must be 0 for this scheme)"),
                Ktx2ErrorKind.UncompressedLengthZero => FormattableString.Invariant($"level {_u32A} has uncompressedByteLength 0 (must be nonzero for Zstd)"),
                Ktx2ErrorKind.BadDfdLength => FormattableString.Invariant($"dfdByteLength {_u32A} is not 44 or 60"),
                Ktx2ErrorKind.DfdTotalSizeMismatch => FormattableString.Invariant($"DFD total size {_u32A} differs from dfdByteLength {_u32B}"),
                Ktx2ErrorKind.DfdKvdGap => FormattableString.Invariant($"DFD total size {_u32A} differs from kvdByteOffset - dfdByteOffset ({_u32B})"),
                Ktx2ErrorKind.BadTransferFunction => FormattableString.Invariant($"DFD transfer function {_u32A} is not 1 or 2"),
                Ktx2ErrorKind.NotXuastcLdr => FormattableString.Invariant($"DFD colour model {_u32A} is not XUASTC LDR ({Ktx2.DfdModelXuastcLdr})"),
                Ktx2ErrorKind.BadBlockSize => FormattableString.Invariant($"DFD block size {_u32A}x{_u32B} is not an ASTC 2D block size"),
                Ktx2ErrorKind.KvdOffsetWithoutLength => FormattableString.Invariant($"kvdByteOffset {_u32A} is not 0 although kvdByteLength is 0"),
                Ktx2ErrorKind.KvdEntryTooShort => FormattableString.Invariant($"key/value entry at {_u32A}: keyAndValueByteLength {_u32B} is below 2"),
                Ktx2ErrorKind.KvdEntryTruncated => FormattableString.Invariant($"key/value entry at {_u32A}: keyAndValueByteLength {_u32B} exceeds the {_u32C} bytes left"),
                Ktx2ErrorKind.KvdKeyNotTerminated => FormattableString.Invariant($"key/value entry at {_u32A}: key is not NUL-terminated"),
                Ktx2ErrorKind.KvdEmptyKey => FormattableString.Invariant($"key/value entry at {_u32A}: empty key"),
                Ktx2ErrorKind.KvdPaddingTruncated => FormattableString.Invariant($"key/value entry at {_u32A}: alignment padding exceeds the key/value data"),
                Ktx2ErrorKind.KvdPaddingNotZero => FormattableString.Invariant($"key/value entry at {_u32A}: padding byte at {_u32B} is 0x{_u32C:X2}, not 0x00"),
                Ktx2ErrorKind.KvdTrailingBytes => FormattableString.Invariant($"{_u32B} stray byte{(_u32B == 1u ? string.Empty : "s")} at {_u32A}, after the last key/value entry"),
                Ktx2ErrorKind.KvdDuplicateKey => FormattableString.Invariant($"key/value entry {_u32B} at {_u32A}: its key appears earlier too"),
                Ktx2ErrorKind.KvdLengthMismatch => FormattableString.Invariant(
                    $"kvdByteLength {_u32B} does not match its entries ({_u64A} bytes by KTX section 3.11): the key/value data starts at offset {_u32A}, not a multiple of 4"),
                Ktx2ErrorKind.ImageTableLength => FormattableString.Invariant($"sgdByteLength {_u64B} is not the image table size {_u64A}"),
                Ktx2ErrorKind.ImageZeroLength => FormattableString.Invariant($"image {_u32A} has sliceByteLength 0"),
                Ktx2ErrorKind.ImageOutsideLevel => FormattableString.Invariant(
                    $"image {_u32A} (offset {_u32C}, length {_u32D}) does not lie inside level {_u32B} ({_u64A} bytes){(_flag ? string.Empty : " nor inside the file")}"),
                Ktx2ErrorKind.OutOfMemory => "KTX2: out of memory",
                Ktx2ErrorKind.IndexOutOfRange => FormattableString.Invariant($"image index out of range (level {_u32A}, layer {_u32B}, face {_u32C})"),
                Ktx2ErrorKind.SchemeModelMismatch => FormattableString.Invariant($"supercompressionScheme {_u32A} does not match the XUASTC LDR texture format (expected 5, or legacy 1)"),
                Ktx2ErrorKind.SgdOffsetWithoutLength => FormattableString.Invariant($"sgdByteOffset {_u64A} is not 0 although sgdByteLength is 0"),
                Ktx2ErrorKind.DfdOffsetMismatch => FormattableString.Invariant($"dfdByteOffset {_u32B} does not directly follow the level index (expected {_u32A}, KTX 2.0 section 2)"),
                Ktx2ErrorKind.BadDfdHeader => FormattableString.Invariant($"DFD basic descriptor header invalid (vendorId {_u32A}, descriptorType {_u32B}, versionNumber {_u32C}, descriptorBlockSize {_u32D})"),
                Ktx2ErrorKind.KvdTooManyEntries => FormattableString.Invariant($"key/value data exceeds maximum of {_u32A} entries"),
                Ktx2ErrorKind.SgdOffsetMismatch => FormattableString.Invariant($"sgdByteOffset {_u64B} does not start on the next 8-byte boundary after the DFD/KVD (expected {_u64A}, KTX 2.0 section 3.12.1)"),
                Ktx2ErrorKind.SgdPaddingNotZero => FormattableString.Invariant($"sgdPadding byte at {_u64A} is 0x{_u32A:X2}, not 0x00"),
                Ktx2ErrorKind.LevelOffsetMismatch => FormattableString.Invariant($"level {_u32A} byteOffset {_u64B} does not match expected contiguous offset {_u64A} (KTX 2.0 sections 2, 3.13)"),
                Ktx2ErrorKind.Internal => "KTX2: internal error",
                _ => "unknown KTX2 error",
            };
        }

        /// <inheritdoc />
        public bool Equals(Ktx2Error other) =>
            Kind == other.Kind
            && _region.Equals(other._region)
            && _u64A == other._u64A
            && _u64B == other._u64B
            && _u64C == other._u64C
            && _u32A == other._u32A
            && _u32B == other._u32B
            && _u32C == other._u32C
            && _u32D == other._u32D
            && _flag == other._flag;

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is Ktx2Error other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode()
        {
            var hc = new HashCode();
            hc.Add(Kind);
            hc.Add(_region);
            hc.Add(_u64A);
            hc.Add(_u64B);
            hc.Add(_u64C);
            hc.Add(_u32A);
            hc.Add(_u32B);
            hc.Add(_u32C);
            hc.Add(_u32D);
            hc.Add(_flag);
            return hc.ToHashCode();
        }

        /// <summary>Value equality.</summary>
        public static bool operator ==(Ktx2Error left, Ktx2Error right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(Ktx2Error left, Ktx2Error right) => !left.Equals(right);
    }

    /// <summary>
    /// Exception wrapper thrown by throwing overloads such as <see cref="Ktx2.Parse(ReadOnlyMemory{byte})"/>.
    /// </summary>
    public sealed class Ktx2Exception : Exception
    {
        /// <summary>The structured <see cref="Ktx2Error"/>.</summary>
        public Ktx2Error Error { get; }

        /// <summary>Initializes a new instance of <see cref="Ktx2Exception"/>.</summary>
        public Ktx2Exception()
            : base("KTX2 error")
        {
            Error = Ktx2Error.Internal();
        }

        /// <summary>Initializes a new instance of <see cref="Ktx2Exception"/> with a message.</summary>
        public Ktx2Exception(string message)
            : base(message)
        {
            Error = Ktx2Error.Internal();
        }

        /// <summary>Initializes a new instance of <see cref="Ktx2Exception"/> with a message and inner exception.</summary>
        public Ktx2Exception(string message, Exception innerException)
            : base(message, innerException)
        {
            Error = Ktx2Error.Internal();
        }

        /// <summary>Initializes a new instance of <see cref="Ktx2Exception"/> from a <see cref="Ktx2Error"/>.</summary>
        public Ktx2Exception(Ktx2Error error)
            : base(error.IsOk ? "KTX2 error" : error.ToString())
        {
            Error = error.IsOk ? Ktx2Error.Internal() : error;
        }
    }

    /// <summary>
    /// A DFD field named in <see cref="Ktx2WarningKind.DfdUnusualValue"/>.
    /// Rust: <c>xuastc_dec::ktx2::DfdField</c>
    /// </summary>
    public enum DfdField
    {
        /// <summary>Word 1 bits 0-16: vendorId (expected 0, Khronos).</summary>
        VendorId = 0,
        /// <summary>Word 1 bits 17-31: descriptorType (expected 0, basic format).</summary>
        DescriptorType = 1,
        /// <summary>Word 2 bits 0-15: versionNumber (expected 2, KDF 1.3).</summary>
        VersionNumber = 2,
        /// <summary>Word 2 bits 16-31: descriptorBlockSize (expected 24 + 16 * samples).</summary>
        DescriptorBlockSize = 3,
        /// <summary>Word 3 bits 24-31: flags (only bit 0, alpha premultiplied, is defined).</summary>
        Flags = 4,
        /// <summary>texelBlockDimension2 (stored minus 1; expected 0 for a 2D format, KTX section 3.10.3.1).</summary>
        TexelBlockDimension2 = 5,
        /// <summary>texelBlockDimension3 (stored minus 1; expected 0).</summary>
        TexelBlockDimension3 = 6,
        /// <summary>bytesPlane0 (expected 16; 0 in legacy v2.0 files, accepted without a warning for scheme 1).</summary>
        BytesPlane0 = 7,
        /// <summary>bytesPlane1..7 (expected 0).</summary>
        BytesPlaneOther = 8,
        /// <summary>Sample 0 bitOffset (expected 0).</summary>
        SampleBitOffset = 9,
        /// <summary>Sample 0 bitLength, stored minus 1 (expected 127: 128 bits).</summary>
        SampleBitLength = 10,
        /// <summary>Sample 0 channelId (expected 0 RGB or 3 RGBA, the values our writer uses).</summary>
        SampleChannelId = 11,
        /// <summary>Sample 0 qualifier bits (expected 0).</summary>
        SampleQualifiers = 12,
        /// <summary>Sample 0 samplePosition0..3 (expected 0).</summary>
        SamplePosition = 13,
        /// <summary>Sample 0 sampleLower (expected 0).</summary>
        SampleLower = 14,
        /// <summary>Sample 0 sampleUpper (expected 0xFFFFFFFF).</summary>
        SampleUpper = 15,
        /// <summary>colorPrimaries (expected one of the KDF values 0-11 the C++ names).</summary>
        ColorPrimaries = 16,
    }

    /// <summary>Formatting helpers for <see cref="DfdField"/>.</summary>
    public static class DfdFieldExtensions
    {
        /// <summary>Human-readable field name matching Rust <c>Display for DfdField</c>.</summary>
        public static string AsStr(this DfdField field)
        {
            return field switch
            {
                DfdField.VendorId => "vendorId",
                DfdField.DescriptorType => "descriptorType",
                DfdField.VersionNumber => "versionNumber",
                DfdField.DescriptorBlockSize => "descriptorBlockSize",
                DfdField.Flags => "flags",
                DfdField.TexelBlockDimension2 => "texelBlockDimension2",
                DfdField.TexelBlockDimension3 => "texelBlockDimension3",
                DfdField.BytesPlane0 => "bytesPlane0",
                DfdField.BytesPlaneOther => "bytesPlane1..7",
                DfdField.SampleBitOffset => "sample bitOffset",
                DfdField.SampleBitLength => "sample bitLength",
                DfdField.SampleChannelId => "sample channelId",
                DfdField.SampleQualifiers => "sample qualifiers",
                DfdField.SamplePosition => "sample position",
                DfdField.SampleLower => "sampleLower",
                DfdField.SampleUpper => "sampleUpper",
                DfdField.ColorPrimaries => "colorPrimaries",
                _ => "unknown",
            };
        }
    }

    /// <summary>
    /// Kind of a non-fatal KTX2 conformance warning.
    /// Rust: <c>xuastc_dec::ktx2::Warning</c>
    /// </summary>
    public enum Ktx2WarningKind
    {
        /// <summary>supercompressionScheme 4 or 6 with the XUASTC LDR colour model.</summary>
        SchemeModelMismatch = 0,
        /// <summary>A DFD field has a value our writer never produces.</summary>
        DfdUnusualValue = 1,
        /// <summary>A 60-byte (two-sample) DFD on an XUASTC file; sample 1 is ignored.</summary>
        DfdTwoSamples = 2,
        /// <summary>Key <c>index</c> sorts before the previous key.</summary>
        KvdKeyOrder = 3,
        /// <summary>Key <c>index</c> is not valid UTF-8.</summary>
        KvdKeyNotUtf8 = 4,
        /// <summary>The first <c>DeblockFilterID</c> value is not one of <c>"0"</c>, <c>"0\0"</c>, <c>"1"</c>, <c>"1\0"</c>.</summary>
        UnusualDeblockFilterId = 5,
        /// <summary>The <c>KTXanimData</c> value is not 12 bytes.</summary>
        AnimDataLength = 6,
        /// <summary><c>KTXanimData</c> on a file that is not an array texture (<c>layerCount == 0</c>).</summary>
        AnimDataNotArray = 7,
        /// <summary>The supercompression global data does not start at an 8-byte aligned offset.</summary>
        SgdNotAligned = 8,
        /// <summary>Two regions of the file overlap.</summary>
        RegionOverlap = 9,
        /// <summary>Bytes after the end of the last region.</summary>
        TrailingBytes = 10,
        /// <summary>An image descriptor's profile is not <c>0x100 | syntax</c>.</summary>
        ProfileMismatch = 11,
        /// <summary>The DFD transfer function and the image's XUASTC stream header disagree on sRGB.</summary>
        StreamSrgbMismatch = 12,
        /// <summary>The DFD alpha hint and the stream header's has-alpha flag disagree.</summary>
        StreamAlphaMismatch = 13,
    }

    /// <summary>
    /// A non-fatal finding: a Khronos conformance rule (or a value our writer never produces) that the C++ does not check.
    /// Warnings never reject a file.
    /// Rust: <c>xuastc_dec::ktx2::Warning</c>
    /// </summary>
    public readonly struct Ktx2Warning : IEquatable<Ktx2Warning>
    {
        private readonly ulong _u64A;
        private readonly uint _u32A;
        private readonly uint _u32B;
        private readonly byte _u8A;
        private readonly DfdField _dfdField;
        private readonly Ktx2Region _regionA;
        private readonly Ktx2Region _regionB;
        private readonly bool _flagA;
        private readonly bool _flagB;

        /// <summary>The warning variant.</summary>
        public Ktx2WarningKind Kind { get; }

        private Ktx2Warning(
            Ktx2WarningKind kind,
            ulong u64A = 0ul,
            uint u32A = 0u,
            uint u32B = 0u,
            byte u8A = 0,
            DfdField dfdField = default,
            Ktx2Region regionA = default,
            Ktx2Region regionB = default,
            bool flagA = false,
            bool flagB = false)
        {
            Kind = kind;
            _u64A = u64A;
            _u32A = u32A;
            _u32B = u32B;
            _u8A = u8A;
            _dfdField = dfdField;
            _regionA = regionA;
            _regionB = regionB;
            _flagA = flagA;
            _flagB = flagB;
        }

        // Payload accessors

        /// <summary><c>supercompressionScheme</c> for <see cref="Ktx2WarningKind.SchemeModelMismatch"/>.</summary>
        public uint Scheme => Kind == Ktx2WarningKind.SchemeModelMismatch ? _u32A : 0u;

        /// <summary>DFD field for <see cref="Ktx2WarningKind.DfdUnusualValue"/>.</summary>
        public DfdField Field => Kind == Ktx2WarningKind.DfdUnusualValue ? _dfdField : default;

        /// <summary>Unusual field value for <see cref="Ktx2WarningKind.DfdUnusualValue"/>.</summary>
        public uint Value => Kind == Ktx2WarningKind.DfdUnusualValue ? _u32A : 0u;

        /// <summary>Key, filter, or image index.</summary>
        public uint Index => Kind switch
        {
            Ktx2WarningKind.KvdKeyOrder => _u32A,
            Ktx2WarningKind.KvdKeyNotUtf8 => _u32A,
            Ktx2WarningKind.UnusualDeblockFilterId => _u32B,
            Ktx2WarningKind.ProfileMismatch => _u32A,
            Ktx2WarningKind.StreamSrgbMismatch => _u32A,
            Ktx2WarningKind.StreamAlphaMismatch => _u32A,
            _ => 0u,
        };

        /// <summary>Value length in bytes for <see cref="Ktx2WarningKind.UnusualDeblockFilterId"/> and <see cref="Ktx2WarningKind.AnimDataLength"/>.</summary>
        public uint ValueLen => (Kind == Ktx2WarningKind.UnusualDeblockFilterId || Kind == Ktx2WarningKind.AnimDataLength) ? _u32A : 0u;

        /// <summary><c>sgdByteOffset</c> for <see cref="Ktx2WarningKind.SgdNotAligned"/>.</summary>
        public ulong Offset => Kind == Ktx2WarningKind.SgdNotAligned ? _u64A : 0ul;

        /// <summary>First region for <see cref="Ktx2WarningKind.RegionOverlap"/>.</summary>
        public Ktx2Region RegionA => Kind == Ktx2WarningKind.RegionOverlap ? _regionA : default;

        /// <summary>Second region for <see cref="Ktx2WarningKind.RegionOverlap"/>.</summary>
        public Ktx2Region RegionB => Kind == Ktx2WarningKind.RegionOverlap ? _regionB : default;

        /// <summary>Number of trailing bytes for <see cref="Ktx2WarningKind.TrailingBytes"/>.</summary>
        public ulong Count => Kind == Ktx2WarningKind.TrailingBytes ? _u64A : 0ul;

        /// <summary>Descriptor profile field for <see cref="Ktx2WarningKind.ProfileMismatch"/>.</summary>
        public uint Profile => Kind == Ktx2WarningKind.ProfileMismatch ? _u32B : 0u;

        /// <summary>Image data first byte (syntax) for <see cref="Ktx2WarningKind.ProfileMismatch"/>.</summary>
        public byte Syntax => Kind == Ktx2WarningKind.ProfileMismatch ? _u8A : (byte)0;

        /// <summary>DFD sRGB flag for <see cref="Ktx2WarningKind.StreamSrgbMismatch"/>.</summary>
        public bool DfdSrgb => Kind == Ktx2WarningKind.StreamSrgbMismatch && _flagA;

        /// <summary>Stream header sRGB flag for <see cref="Ktx2WarningKind.StreamSrgbMismatch"/>.</summary>
        public bool StreamSrgb => Kind == Ktx2WarningKind.StreamSrgbMismatch && _flagB;

        /// <summary>DFD alpha hint for <see cref="Ktx2WarningKind.StreamAlphaMismatch"/>.</summary>
        public bool DfdAlpha => Kind == Ktx2WarningKind.StreamAlphaMismatch && _flagA;

        /// <summary>Stream header has-alpha flag for <see cref="Ktx2WarningKind.StreamAlphaMismatch"/>.</summary>
        public bool StreamHasAlpha => Kind == Ktx2WarningKind.StreamAlphaMismatch && _flagB;

        // Factory methods

        /// <summary>Creates a <see cref="Ktx2WarningKind.SchemeModelMismatch"/> warning.</summary>
        public static Ktx2Warning SchemeModelMismatch(uint scheme) =>
            new Ktx2Warning(Ktx2WarningKind.SchemeModelMismatch, u32A: scheme);

        /// <summary>Creates a <see cref="Ktx2WarningKind.DfdUnusualValue"/> warning.</summary>
        public static Ktx2Warning DfdUnusualValue(DfdField field, uint value) =>
            new Ktx2Warning(Ktx2WarningKind.DfdUnusualValue, u32A: value, dfdField: field);

        /// <summary>Creates a <see cref="Ktx2WarningKind.DfdTwoSamples"/> warning.</summary>
        public static Ktx2Warning DfdTwoSamples() => new Ktx2Warning(Ktx2WarningKind.DfdTwoSamples);

        /// <summary>Creates a <see cref="Ktx2WarningKind.KvdKeyOrder"/> warning.</summary>
        public static Ktx2Warning KvdKeyOrder(uint index) => new Ktx2Warning(Ktx2WarningKind.KvdKeyOrder, u32A: index);

        /// <summary>Creates a <see cref="Ktx2WarningKind.KvdKeyNotUtf8"/> warning.</summary>
        public static Ktx2Warning KvdKeyNotUtf8(uint index) => new Ktx2Warning(Ktx2WarningKind.KvdKeyNotUtf8, u32A: index);

        /// <summary>Creates an <see cref="Ktx2WarningKind.UnusualDeblockFilterId"/> warning.</summary>
        public static Ktx2Warning UnusualDeblockFilterId(uint valueLen, uint index) =>
            new Ktx2Warning(Ktx2WarningKind.UnusualDeblockFilterId, u32A: valueLen, u32B: index);

        /// <summary>Creates an <see cref="Ktx2WarningKind.AnimDataLength"/> warning.</summary>
        public static Ktx2Warning AnimDataLength(uint len) => new Ktx2Warning(Ktx2WarningKind.AnimDataLength, u32A: len);

        /// <summary>Creates an <see cref="Ktx2WarningKind.AnimDataNotArray"/> warning.</summary>
        public static Ktx2Warning AnimDataNotArray() => new Ktx2Warning(Ktx2WarningKind.AnimDataNotArray);

        /// <summary>Creates an <see cref="Ktx2WarningKind.SgdNotAligned"/> warning.</summary>
        public static Ktx2Warning SgdNotAligned(ulong offset) => new Ktx2Warning(Ktx2WarningKind.SgdNotAligned, u64A: offset);

        /// <summary>Creates a <see cref="Ktx2WarningKind.RegionOverlap"/> warning.</summary>
        public static Ktx2Warning RegionOverlap(Ktx2Region a, Ktx2Region b) =>
            new Ktx2Warning(Ktx2WarningKind.RegionOverlap, regionA: a, regionB: b);

        /// <summary>Creates a <see cref="Ktx2WarningKind.TrailingBytes"/> warning.</summary>
        public static Ktx2Warning TrailingBytes(ulong count) => new Ktx2Warning(Ktx2WarningKind.TrailingBytes, u64A: count);

        /// <summary>Creates a <see cref="Ktx2WarningKind.ProfileMismatch"/> warning.</summary>
        public static Ktx2Warning ProfileMismatch(uint index, uint profile, byte syntax) =>
            new Ktx2Warning(Ktx2WarningKind.ProfileMismatch, u32A: index, u32B: profile, u8A: syntax);

        /// <summary>Creates a <see cref="Ktx2WarningKind.StreamSrgbMismatch"/> warning.</summary>
        public static Ktx2Warning StreamSrgbMismatch(uint index, bool dfdSrgb, bool streamSrgb) =>
            new Ktx2Warning(Ktx2WarningKind.StreamSrgbMismatch, u32A: index, flagA: dfdSrgb, flagB: streamSrgb);

        /// <summary>Creates a <see cref="Ktx2WarningKind.StreamAlphaMismatch"/> warning.</summary>
        public static Ktx2Warning StreamAlphaMismatch(uint index, bool dfdAlpha, bool streamHasAlpha) =>
            new Ktx2Warning(Ktx2WarningKind.StreamAlphaMismatch, u32A: index, flagA: dfdAlpha, flagB: streamHasAlpha);

        /// <inheritdoc />
        public override string ToString()
        {
            return Kind switch
            {
                Ktx2WarningKind.SchemeModelMismatch => FormattableString.Invariant(
                    $"supercompressionScheme {_u32A} with the XUASTC LDR colour model (decoded as XUASTC LDR)"),
                Ktx2WarningKind.DfdUnusualValue => FormattableString.Invariant(
                    $"DFD {_dfdField.AsStr()} has the unusual value {_u32A}"),
                Ktx2WarningKind.DfdTwoSamples => "60-byte (two-sample) DFD; sample 1 is ignored",
                Ktx2WarningKind.KvdKeyOrder => FormattableString.Invariant($"key {_u32A} is not sorted after the previous key"),
                Ktx2WarningKind.KvdKeyNotUtf8 => FormattableString.Invariant($"key {_u32A} is not valid UTF-8"),
                Ktx2WarningKind.UnusualDeblockFilterId => FormattableString.Invariant(
                    $"unusual DeblockFilterID value ({_u32A} bytes), deblocking filter index {_u32B}"),
                Ktx2WarningKind.AnimDataLength => FormattableString.Invariant($"KTXanimData value is {_u32A} bytes, expected 12"),
                Ktx2WarningKind.AnimDataNotArray => "KTXanimData on a texture that is not an array (layerCount 0)",
                Ktx2WarningKind.SgdNotAligned => FormattableString.Invariant($"sgdByteOffset {_u64A} is not 8-byte aligned"),
                Ktx2WarningKind.RegionOverlap => FormattableString.Invariant($"{_regionA} overlaps {_regionB}"),
                Ktx2WarningKind.TrailingBytes => FormattableString.Invariant($"{_u64A} bytes after the last region of the file"),
                Ktx2WarningKind.ProfileMismatch => FormattableString.Invariant(
                    $"image {_u32A}: profile 0x{_u32B:X} is not 0x100 | syntax byte 0x{_u8A:X2} (codec variant {_u32B >> 8})"),
                Ktx2WarningKind.StreamSrgbMismatch => FormattableString.Invariant(
                    $"image {_u32A}: DFD says sRGB {(_flagA ? "true" : "false")}, the stream header says sRGB {(_flagB ? "true" : "false")} (the stream wins)"),
                Ktx2WarningKind.StreamAlphaMismatch => FormattableString.Invariant(
                    $"image {_u32A}: DFD says alpha {(_flagA ? "true" : "false")}, the stream header says alpha {(_flagB ? "true" : "false")} (the stream wins)"),
                _ => "unknown KTX2 warning",
            };
        }

        /// <inheritdoc />
        public bool Equals(Ktx2Warning other) =>
            Kind == other.Kind
            && _u64A == other._u64A
            && _u32A == other._u32A
            && _u32B == other._u32B
            && _u8A == other._u8A
            && _dfdField == other._dfdField
            && _regionA.Equals(other._regionA)
            && _regionB.Equals(other._regionB)
            && _flagA == other._flagA
            && _flagB == other._flagB;

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is Ktx2Warning other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode()
        {
            var hc = new HashCode();
            hc.Add(Kind);
            hc.Add(_u64A);
            hc.Add(_u32A);
            hc.Add(_u32B);
            hc.Add(_u8A);
            hc.Add(_dfdField);
            hc.Add(_regionA);
            hc.Add(_regionB);
            hc.Add(_flagA);
            hc.Add(_flagB);
            return hc.ToHashCode();
        }

        /// <summary>Value equality.</summary>
        public static bool operator ==(Ktx2Warning left, Ktx2Warning right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(Ktx2Warning left, Ktx2Warning right) => !left.Equals(right);
    }
}
