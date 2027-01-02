// XuastcError.cs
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

// Rust: rust/xuastc-dec/src/xuastc/error.rs

using System;
using BasisUniversal.AstcHelpers;

namespace BasisUniversal.XuastcDec.Xuastc
{
    /// <summary>
    /// Every rejection variant of the XUASTC LDR level decoder (R1-R49 plus memory/budget/API checks).
    /// Rust: <c>xuastc_dec::xuastc::XuastcError</c>
    /// </summary>
    public enum XuastcErrorKind
    {
        /// <summary>No error.</summary>
        None = 0,
        /// <summary>R1: the level data is empty (basisu_transcoder.cpp).</summary>
        Empty = 1,
        /// <summary>R2: the syntax byte is not 0..=5 (basisu_transcoder.cpp).</summary>
        InvalidSyntax = 2,
        /// <summary>R4: stripe flags with unknown bits, or primed models requested for a non-arith blob (basisu_transcoder.cpp).</summary>
        InvalidStripeFlags = 3,
        /// <summary>R5 / R42: an arith section shorter than 5 bytes (basisu_transcoder.cpp), or the range decoder refused it.</summary>
        ArithDataTooSmall = 4,
        /// <summary>R6: the level header marker is not 1 (basisu_transcoder.cpp).</summary>
        BadHeaderMarker = 5,
        /// <summary>R7: block size index &gt;= 14 (basisu_transcoder.cpp).</summary>
        InvalidBlockSizeIndex = 6,
        /// <summary>R8 / R41: image width or height 0 in a level header (arith or full Zstd).</summary>
        InvalidDimensions = 7,
        /// <summary>R9: DCT on with a quality field of 0 or &gt; 200 (basisu_transcoder.cpp).</summary>
        InvalidDctQuality = 8,
        /// <summary>R10: the block row range is empty or starts below the image (basisu_transcoder.cpp).</summary>
        InvalidRowRange = 9,
        /// <summary>R11: the level's block size or block counts disagree with the KTX2 image (basisu_transcoder.cpp).</summary>
        Ktx2Mismatch = 10,
        /// <summary>R12: model priming failed (basisu_transcoder.cpp).</summary>
        Priming = 11,
        /// <summary>R13: a RUN command at the stripe's first block (basisu_transcoder.cpp).</summary>
        RunAtStripeStart = 12,
        /// <summary>R14: arith RUN length 0 (gamma prefix &gt; 16, basisu_transcoder.cpp).</summary>
        RunLengthZero = 13,
        /// <summary>R15: a run longer than the blocks left in the row (basisu_transcoder.cpp).</summary>
        RunTooLong = 14,
        /// <summary>R16: a REUSE / config-reuse neighbour outside the stripe or image.</summary>
        ReuseNeighborUnavailable = 15,
        /// <summary>R17: a REUSE / config-reuse neighbour is a solid block.</summary>
        ReuseNeighborSolid = 16,
        /// <summary>R18: the submode index is not below the group size (incl. an empty group, basisu_transcoder.cpp).</summary>
        InvalidSubmode = 17,
        /// <summary>R19: the trial mode index is not below the number of trial modes.</summary>
        InvalidTrialMode = 18,
        /// <summary>R20: a partition hash hit on an empty slot (arith, basisu_transcoder.cpp).</summary>
        PartHashEmpty = 19,
        /// <summary>R21: the unique partition pattern index is not below the total (basisu_transcoder.cpp).</summary>
        InvalidPartitionPattern = 20,
        /// <summary>R22: full Zstd endpoint reuse index &gt;= 32 (basisu_transcoder.cpp).</summary>
        InvalidEndpointReuseIndex = 21,
        /// <summary>R23: the endpoint DPCM predictor block is outside the stripe or image (basisu_transcoder.cpp).</summary>
        EndpointReuseOutside = 22,
        /// <summary>R24: the endpoint DPCM predictor block is solid (basisu_transcoder.cpp).</summary>
        EndpointReuseSolid = 23,
        /// <summary>R25: <c>convert_endpoints_across_cems</c> failed (basisu_transcoder.cpp).</summary>
        EndpointPrediction = 24,
        /// <summary>R26: a DCT zero run reaches or passes the last coefficient.</summary>
        DctRunOverflow = 25,
        /// <summary>R27: the DCT reconstruction failed.</summary>
        Dct = 26,
        /// <summary>R28: invalid mode.</summary>
        InvalidMode = 27,
        /// <summary>R29: a side stream was read past its end (checked per block row).</summary>
        SideStreamOverrun = 28,
        /// <summary>R30: the final sync marker is not 0xAF.</summary>
        FinalSyncMismatch = 29,
        /// <summary>R31: a full Zstd mode stream was not consumed exactly (basisu_transcoder.cpp).</summary>
        ModeStreamNotConsumed = 30,
        /// <summary>R32: a stripe did not consume its spans (or <c>raw_bits</c>) exactly.</summary>
        SpansNotConsumed = 31,
        /// <summary>R33: invalid legacy hybrid layout.</summary>
        LegacyHybridLayout = 32,
        /// <summary>R34: invalid legacy full Zstd layout.</summary>
        LegacyZstdLayout = 33,
        /// <summary>R35 / R36 / R46: a Zstd side section failed to decompress, exceeded its budget, or lacked a provider.</summary>
        Zstd = 34,
        /// <summary>R37: invalid striped container header.</summary>
        StripedHeader = 35,
        /// <summary>R38: invalid striped container tables.</summary>
        StripedTables = 36,
        /// <summary>R39: invalid syntax 5 varint.</summary>
        StripedVarint = 37,
        /// <summary>R40: striped container sizes do not fill the data.</summary>
        StripedSizeMismatch = 38,
        /// <summary>R41 / R42: invalid stripe primary section.</summary>
        StripeSection = 39,
        /// <summary>R43: a stripe's level header differs from stripe 0's.</summary>
        StripeHeaderMismatch = 40,
        /// <summary>R44: stripe row counts do not sum to the block rows, or break the seam rule.</summary>
        StripeRows = 41,
        /// <summary>R45: invalid side stream offsets.</summary>
        StripedSideOffsets = 42,
        /// <summary>Reserved: out-of-range trit / quint digit in a full Zstd raw endpoint.</summary>
        InvalidBiseDigit = 43,
        /// <summary>R48: the ASTC packer failed on a decoded block.</summary>
        Pack = 44,
        /// <summary>Memory could not be allocated.</summary>
        OutOfMemory = 45,
        /// <summary>The level header claims more blocks than the caller's budget.</summary>
        TooManyBlocks = 46,
        /// <summary>Caller API misuse.</summary>
        InvalidArgument = 47,
        /// <summary>Internal invariant failed (decoder bug; never expected).</summary>
        Internal = 48,
    }

    /// <summary>
    /// Structured XUASTC LDR level decoder error, matching every variant, category, and message of Rust
    /// <c>xuastc_dec::xuastc::XuastcError</c>.
    /// </summary>
    public readonly struct XuastcError : IEquatable<XuastcError>
    {
        /// <summary>No error sentinel.</summary>
        public static readonly XuastcError Ok = default;

        private readonly uint _a;
        private readonly uint _b;
        private readonly uint _c;
        private readonly uint _d;
        private readonly uint _e;
        private readonly uint _f;
        private readonly uint _g;
        private readonly uint _h;
        private readonly ulong _u64A;
        private readonly ulong _u64B;
        private readonly ZstdError _zstdError;
        private readonly string? _message;

        /// <summary>The specific XUASTC error variant.</summary>
        public XuastcErrorKind Kind { get; }

        private XuastcError(
            XuastcErrorKind kind,
            uint a = 0u,
            uint b = 0u,
            uint c = 0u,
            uint d = 0u,
            uint e = 0u,
            uint f = 0u,
            uint g = 0u,
            uint h = 0u,
            ulong u64A = 0ul,
            ulong u64B = 0ul,
            ZstdError zstdError = default,
            string? message = null)
        {
            Kind = kind;
            _a = a;
            _b = b;
            _c = c;
            _d = d;
            _e = e;
            _f = f;
            _g = g;
            _h = h;
            _u64A = u64A;
            _u64B = u64B;
            _zstdError = zstdError;
            _message = message;
        }

        /// <summary>True when <see cref="Kind"/> is <see cref="XuastcErrorKind.None"/>.</summary>
        public bool IsOk => Kind == XuastcErrorKind.None;

        /// <summary>
        /// High-level error category matching Rust <c>XuastcError::kind()</c>.
        /// </summary>
        public DecodeErrorKind ErrorKind => Kind switch
        {
            XuastcErrorKind.None => DecodeErrorKind.None,
            XuastcErrorKind.Zstd => _zstdError.ErrorKind,
            XuastcErrorKind.TooManyBlocks => DecodeErrorKind.LimitExceeded,
            XuastcErrorKind.OutOfMemory => DecodeErrorKind.OutOfMemory,
            XuastcErrorKind.InvalidArgument => DecodeErrorKind.InvalidArgument,
            XuastcErrorKind.Internal => DecodeErrorKind.Internal,
            _ => DecodeErrorKind.CorruptData,
        };

        /// <summary>
        /// Short stable variant name matching Rust <c>XuastcError::name()</c>.
        /// </summary>
        public string Name => Kind switch
        {
            XuastcErrorKind.None => "Ok",
            XuastcErrorKind.Empty => "Empty",
            XuastcErrorKind.InvalidSyntax => "InvalidSyntax",
            XuastcErrorKind.InvalidStripeFlags => "InvalidStripeFlags",
            XuastcErrorKind.ArithDataTooSmall => "ArithDataTooSmall",
            XuastcErrorKind.BadHeaderMarker => "BadHeaderMarker",
            XuastcErrorKind.InvalidBlockSizeIndex => "InvalidBlockSizeIndex",
            XuastcErrorKind.InvalidDimensions => "InvalidDimensions",
            XuastcErrorKind.InvalidDctQuality => "InvalidDctQuality",
            XuastcErrorKind.InvalidRowRange => "InvalidRowRange",
            XuastcErrorKind.Ktx2Mismatch => "Ktx2Mismatch",
            XuastcErrorKind.Priming => "Priming",
            XuastcErrorKind.RunAtStripeStart => "RunAtStripeStart",
            XuastcErrorKind.RunLengthZero => "RunLengthZero",
            XuastcErrorKind.RunTooLong => "RunTooLong",
            XuastcErrorKind.ReuseNeighborUnavailable => "ReuseNeighborUnavailable",
            XuastcErrorKind.ReuseNeighborSolid => "ReuseNeighborSolid",
            XuastcErrorKind.InvalidSubmode => "InvalidSubmode",
            XuastcErrorKind.InvalidTrialMode => "InvalidTrialMode",
            XuastcErrorKind.PartHashEmpty => "PartHashEmpty",
            XuastcErrorKind.InvalidPartitionPattern => "InvalidPartitionPattern",
            XuastcErrorKind.InvalidEndpointReuseIndex => "InvalidEndpointReuseIndex",
            XuastcErrorKind.EndpointReuseOutside => "EndpointReuseOutside",
            XuastcErrorKind.EndpointReuseSolid => "EndpointReuseSolid",
            XuastcErrorKind.EndpointPrediction => "EndpointPrediction",
            XuastcErrorKind.DctRunOverflow => "DctRunOverflow",
            XuastcErrorKind.Dct => "Dct",
            XuastcErrorKind.InvalidMode => "InvalidMode",
            XuastcErrorKind.SideStreamOverrun => "SideStreamOverrun",
            XuastcErrorKind.FinalSyncMismatch => "FinalSyncMismatch",
            XuastcErrorKind.ModeStreamNotConsumed => "ModeStreamNotConsumed",
            XuastcErrorKind.SpansNotConsumed => "SpansNotConsumed",
            XuastcErrorKind.LegacyHybridLayout => "LegacyHybridLayout",
            XuastcErrorKind.LegacyZstdLayout => "LegacyZstdLayout",
            XuastcErrorKind.Zstd => "Zstd",
            XuastcErrorKind.StripedHeader => "StripedHeader",
            XuastcErrorKind.StripedTables => "StripedTables",
            XuastcErrorKind.StripedVarint => "StripedVarint",
            XuastcErrorKind.StripedSizeMismatch => "StripedSizeMismatch",
            XuastcErrorKind.StripeSection => "StripeSection",
            XuastcErrorKind.StripeHeaderMismatch => "StripeHeaderMismatch",
            XuastcErrorKind.StripeRows => "StripeRows",
            XuastcErrorKind.StripedSideOffsets => "StripedSideOffsets",
            XuastcErrorKind.InvalidBiseDigit => "InvalidBiseDigit",
            XuastcErrorKind.Pack => "Pack",
            XuastcErrorKind.OutOfMemory => "OutOfMemory",
            XuastcErrorKind.TooManyBlocks => "TooManyBlocks",
            XuastcErrorKind.InvalidArgument => "InvalidArgument",
            XuastcErrorKind.Internal => "Internal",
            _ => "Unknown",
        };

        // ---------------------------------------------------------------------
        // Payload accessors

        /// <summary>Syntax byte for <see cref="XuastcErrorKind.InvalidSyntax"/>.</summary>
        public byte Syntax => Kind == XuastcErrorKind.InvalidSyntax ? unchecked((byte)_a) : (byte)0;

        /// <summary>Stripe flags for <see cref="XuastcErrorKind.InvalidStripeFlags"/>.</summary>
        public uint Flags => Kind == XuastcErrorKind.InvalidStripeFlags ? _a : 0u;

        /// <summary>Header marker for <see cref="XuastcErrorKind.BadHeaderMarker"/>.</summary>
        public uint Marker => Kind == XuastcErrorKind.BadHeaderMarker ? _a : 0u;

        /// <summary>Block size index for <see cref="XuastcErrorKind.InvalidBlockSizeIndex"/>.</summary>
        public uint Index => Kind == XuastcErrorKind.InvalidBlockSizeIndex ? _a : 0u;

        /// <summary>Width for <see cref="XuastcErrorKind.InvalidDimensions"/>.</summary>
        public uint Width => Kind == XuastcErrorKind.InvalidDimensions ? _a : 0u;

        /// <summary>Height for <see cref="XuastcErrorKind.InvalidDimensions"/>.</summary>
        public uint Height => Kind == XuastcErrorKind.InvalidDimensions ? _b : 0u;

        /// <summary>DCT quality field for <see cref="XuastcErrorKind.InvalidDctQuality"/>.</summary>
        public uint IntQ => Kind == XuastcErrorKind.InvalidDctQuality ? _a : 0u;

        /// <summary>Stream block dimensions for <see cref="XuastcErrorKind.Ktx2Mismatch"/>.</summary>
        public (uint Width, uint Height) StreamBlock => Kind == XuastcErrorKind.Ktx2Mismatch ? (_a, _b) : (0u, 0u);

        /// <summary>KTX2 block dimensions for <see cref="XuastcErrorKind.Ktx2Mismatch"/>.</summary>
        public (uint Width, uint Height) Ktx2Block => Kind == XuastcErrorKind.Ktx2Mismatch ? (_c, _d) : (0u, 0u);

        /// <summary>Stream block counts for <see cref="XuastcErrorKind.Ktx2Mismatch"/>.</summary>
        public (uint X, uint Y) StreamBlocks => Kind == XuastcErrorKind.Ktx2Mismatch ? (_e, _f) : (0u, 0u);

        /// <summary>KTX2 block counts for <see cref="XuastcErrorKind.Ktx2Mismatch"/>.</summary>
        public (uint X, uint Y) Ktx2Blocks => Kind == XuastcErrorKind.Ktx2Mismatch ? (_g, _h) : (0u, 0u);

        /// <summary>Priming error for <see cref="XuastcErrorKind.Priming"/>.</summary>
        public ArithError PrimingError => Kind == XuastcErrorKind.Priming ? (ArithError)_a : ArithError.None;

        /// <summary>Block column for per-block errors.</summary>
        public uint Bx => HasBlockCoords(Kind) ? _a : 0u;

        /// <summary>Block row for per-block errors and <see cref="XuastcErrorKind.SideStreamOverrun"/>.</summary>
        public uint By => Kind == XuastcErrorKind.SideStreamOverrun ? _a : (HasBlockCoords(Kind) ? _b : 0u);

        /// <summary>Run length for <see cref="XuastcErrorKind.RunTooLong"/>.</summary>
        public uint RunLen => Kind == XuastcErrorKind.RunTooLong ? _c : 0u;

        /// <summary>Trial mode index for <see cref="XuastcErrorKind.InvalidTrialMode"/>.</summary>
        public uint TmIndex => Kind == XuastcErrorKind.InvalidTrialMode ? _c : 0u;

        /// <summary>DCT error for <see cref="XuastcErrorKind.Dct"/>.</summary>
        public DctError DctError => Kind == XuastcErrorKind.Dct ? (DctError)_c : DctError.None;

        /// <summary>Final sync marker value for <see cref="XuastcErrorKind.FinalSyncMismatch"/>.</summary>
        public uint SyncValue => Kind == XuastcErrorKind.FinalSyncMismatch ? _a : 0u;

        /// <summary>Stripe index for stripe errors.</summary>
        public uint Stripe => (Kind == XuastcErrorKind.SpansNotConsumed
            || Kind == XuastcErrorKind.StripeSection
            || Kind == XuastcErrorKind.StripeHeaderMismatch) ? _a : 0u;

        /// <summary>Side section index for <see cref="XuastcErrorKind.Zstd"/> and <see cref="XuastcErrorKind.StripedSideOffsets"/>.</summary>
        public uint Side => (Kind == XuastcErrorKind.Zstd || Kind == XuastcErrorKind.StripedSideOffsets) ? _a : 0u;

        /// <summary>Underlying Zstd error for <see cref="XuastcErrorKind.Zstd"/>.</summary>
        public ZstdError ZstdError => Kind == XuastcErrorKind.Zstd ? _zstdError : ZstdError.Ok;

        /// <summary>Underlying ASTC error for <see cref="XuastcErrorKind.Pack"/>.</summary>
        public AstcError PackError => Kind == XuastcErrorKind.Pack ? (AstcError)_c : AstcError.None;

        /// <summary>Claimed block count for <see cref="XuastcErrorKind.TooManyBlocks"/>.</summary>
        public ulong Blocks => Kind == XuastcErrorKind.TooManyBlocks ? _u64A : 0ul;

        /// <summary>Maximum allowed blocks for <see cref="XuastcErrorKind.TooManyBlocks"/>.</summary>
        public ulong MaxBlocks => Kind == XuastcErrorKind.TooManyBlocks ? _u64B : 0ul;

        /// <summary>Diagnostic message for <see cref="XuastcErrorKind.InvalidArgument"/> and <see cref="XuastcErrorKind.Internal"/>.</summary>
        public string? Detail => _message;

        private static bool HasBlockCoords(XuastcErrorKind k) => k switch
        {
            XuastcErrorKind.RunAtStripeStart => true,
            XuastcErrorKind.RunLengthZero => true,
            XuastcErrorKind.RunTooLong => true,
            XuastcErrorKind.ReuseNeighborUnavailable => true,
            XuastcErrorKind.ReuseNeighborSolid => true,
            XuastcErrorKind.InvalidSubmode => true,
            XuastcErrorKind.InvalidTrialMode => true,
            XuastcErrorKind.PartHashEmpty => true,
            XuastcErrorKind.InvalidPartitionPattern => true,
            XuastcErrorKind.InvalidEndpointReuseIndex => true,
            XuastcErrorKind.EndpointReuseOutside => true,
            XuastcErrorKind.EndpointReuseSolid => true,
            XuastcErrorKind.EndpointPrediction => true,
            XuastcErrorKind.DctRunOverflow => true,
            XuastcErrorKind.Dct => true,
            XuastcErrorKind.InvalidMode => true,
            XuastcErrorKind.InvalidBiseDigit => true,
            XuastcErrorKind.Pack => true,
            _ => false,
        };

        // ---------------------------------------------------------------------
        // Factory methods (1-to-1 with Rust XuastcError variants)

        /// <summary>R1: empty level data.</summary>
        public static XuastcError Empty() => new XuastcError(XuastcErrorKind.Empty);

        /// <summary>R2: syntax byte not in 0..=5.</summary>
        public static XuastcError InvalidSyntax(byte syntax) => new XuastcError(XuastcErrorKind.InvalidSyntax, a: syntax);

        /// <summary>R4: invalid stripe flags.</summary>
        public static XuastcError InvalidStripeFlags(uint flags) => new XuastcError(XuastcErrorKind.InvalidStripeFlags, a: flags);

        /// <summary>R5 / R42: arith section shorter than 5 bytes.</summary>
        public static XuastcError ArithDataTooSmall() => new XuastcError(XuastcErrorKind.ArithDataTooSmall);

        /// <summary>R6: bad header marker.</summary>
        public static XuastcError BadHeaderMarker(uint marker) => new XuastcError(XuastcErrorKind.BadHeaderMarker, a: marker);

        /// <summary>R7: invalid block size index.</summary>
        public static XuastcError InvalidBlockSizeIndex(uint index) => new XuastcError(XuastcErrorKind.InvalidBlockSizeIndex, a: index);

        /// <summary>R8 / R41: zero image dimension.</summary>
        public static XuastcError InvalidDimensions(uint width, uint height) => new XuastcError(XuastcErrorKind.InvalidDimensions, a: width, b: height);

        /// <summary>R9: invalid DCT quality field.</summary>
        public static XuastcError InvalidDctQuality(uint intQ) => new XuastcError(XuastcErrorKind.InvalidDctQuality, a: intQ);

        /// <summary>R10: invalid block row range.</summary>
        public static XuastcError InvalidRowRange() => new XuastcError(XuastcErrorKind.InvalidRowRange);

        /// <summary>R11: stream layout disagrees with KTX2 image.</summary>
        public static XuastcError Ktx2Mismatch(
            (uint Width, uint Height) streamBlock,
            (uint Width, uint Height) ktx2Block,
            (uint X, uint Y) streamBlocks,
            (uint X, uint Y) ktx2Blocks) =>
            new XuastcError(
                XuastcErrorKind.Ktx2Mismatch,
                a: streamBlock.Width,
                b: streamBlock.Height,
                c: ktx2Block.Width,
                d: ktx2Block.Height,
                e: streamBlocks.X,
                f: streamBlocks.Y,
                g: ktx2Blocks.X,
                h: ktx2Blocks.Y);

        /// <summary>R12: model priming failed.</summary>
        public static XuastcError Priming(ArithError err) => new XuastcError(XuastcErrorKind.Priming, a: (uint)err);

        /// <summary>R13: RUN command at stripe start.</summary>
        public static XuastcError RunAtStripeStart(uint bx, uint by) => new XuastcError(XuastcErrorKind.RunAtStripeStart, a: bx, b: by);

        /// <summary>R14: arith RUN length 0.</summary>
        public static XuastcError RunLengthZero(uint bx, uint by) => new XuastcError(XuastcErrorKind.RunLengthZero, a: bx, b: by);

        /// <summary>R15: run longer than remaining blocks in row.</summary>
        public static XuastcError RunTooLong(uint bx, uint by, uint len) => new XuastcError(XuastcErrorKind.RunTooLong, a: bx, b: by, c: len);

        /// <summary>R16: reuse neighbour unavailable.</summary>
        public static XuastcError ReuseNeighborUnavailable(uint bx, uint by) => new XuastcError(XuastcErrorKind.ReuseNeighborUnavailable, a: bx, b: by);

        /// <summary>R17: reuse neighbour is solid.</summary>
        public static XuastcError ReuseNeighborSolid(uint bx, uint by) => new XuastcError(XuastcErrorKind.ReuseNeighborSolid, a: bx, b: by);

        /// <summary>R18: invalid submode index.</summary>
        public static XuastcError InvalidSubmode(uint bx, uint by) => new XuastcError(XuastcErrorKind.InvalidSubmode, a: bx, b: by);

        /// <summary>R19: invalid trial mode index.</summary>
        public static XuastcError InvalidTrialMode(uint bx, uint by, uint tmIndex) => new XuastcError(XuastcErrorKind.InvalidTrialMode, a: bx, b: by, c: tmIndex);

        /// <summary>R20: partition hash hit on empty slot.</summary>
        public static XuastcError PartHashEmpty(uint bx, uint by) => new XuastcError(XuastcErrorKind.PartHashEmpty, a: bx, b: by);

        /// <summary>R21: invalid unique partition pattern.</summary>
        public static XuastcError InvalidPartitionPattern(uint bx, uint by) => new XuastcError(XuastcErrorKind.InvalidPartitionPattern, a: bx, b: by);

        /// <summary>R22: invalid full Zstd endpoint reuse index.</summary>
        public static XuastcError InvalidEndpointReuseIndex(uint bx, uint by) => new XuastcError(XuastcErrorKind.InvalidEndpointReuseIndex, a: bx, b: by);

        /// <summary>R23: endpoint predictor outside stripe.</summary>
        public static XuastcError EndpointReuseOutside(uint bx, uint by) => new XuastcError(XuastcErrorKind.EndpointReuseOutside, a: bx, b: by);

        /// <summary>R24: endpoint predictor is solid.</summary>
        public static XuastcError EndpointReuseSolid(uint bx, uint by) => new XuastcError(XuastcErrorKind.EndpointReuseSolid, a: bx, b: by);

        /// <summary>R25: endpoint prediction failed.</summary>
        public static XuastcError EndpointPrediction(uint bx, uint by) => new XuastcError(XuastcErrorKind.EndpointPrediction, a: bx, b: by);

        /// <summary>R26: DCT run overflow.</summary>
        public static XuastcError DctRunOverflow(uint bx, uint by) => new XuastcError(XuastcErrorKind.DctRunOverflow, a: bx, b: by);

        /// <summary>R27: DCT reconstruction failed.</summary>
        public static XuastcError Dct(uint bx, uint by, DctError err) => new XuastcError(XuastcErrorKind.Dct, a: bx, b: by, c: (uint)err);

        /// <summary>R28: invalid mode.</summary>
        public static XuastcError InvalidMode(uint bx, uint by) => new XuastcError(XuastcErrorKind.InvalidMode, a: bx, b: by);

        /// <summary>R29: side stream overrun in block row.</summary>
        public static XuastcError SideStreamOverrun(uint by) => new XuastcError(XuastcErrorKind.SideStreamOverrun, a: by);

        /// <summary>R30: final sync marker != 0xAF.</summary>
        public static XuastcError FinalSyncMismatch(uint value) => new XuastcError(XuastcErrorKind.FinalSyncMismatch, a: value);

        /// <summary>R31: full Zstd mode stream not consumed exactly.</summary>
        public static XuastcError ModeStreamNotConsumed() => new XuastcError(XuastcErrorKind.ModeStreamNotConsumed);

        /// <summary>R32: stripe did not consume its streams exactly.</summary>
        public static XuastcError SpansNotConsumed(uint stripe) => new XuastcError(XuastcErrorKind.SpansNotConsumed, a: stripe);

        /// <summary>R33: invalid legacy hybrid layout.</summary>
        public static XuastcError LegacyHybridLayout() => new XuastcError(XuastcErrorKind.LegacyHybridLayout);

        /// <summary>R34: invalid legacy full Zstd layout.</summary>
        public static XuastcError LegacyZstdLayout() => new XuastcError(XuastcErrorKind.LegacyZstdLayout);

        /// <summary>R35 / R36 / R46: Zstd side section error.</summary>
        public static XuastcError Zstd(uint side, ZstdError err) => new XuastcError(XuastcErrorKind.Zstd, a: side, zstdError: err);

        /// <summary>R37: invalid striped container header.</summary>
        public static XuastcError StripedHeader() => new XuastcError(XuastcErrorKind.StripedHeader);

        /// <summary>R38: invalid striped container tables.</summary>
        public static XuastcError StripedTables() => new XuastcError(XuastcErrorKind.StripedTables);

        /// <summary>R39: invalid syntax 5 varint.</summary>
        public static XuastcError StripedVarint() => new XuastcError(XuastcErrorKind.StripedVarint);

        /// <summary>R40: striped container sizes mismatch.</summary>
        public static XuastcError StripedSizeMismatch() => new XuastcError(XuastcErrorKind.StripedSizeMismatch);

        /// <summary>R41 / R42: invalid stripe primary section.</summary>
        public static XuastcError StripeSection(uint stripe) => new XuastcError(XuastcErrorKind.StripeSection, a: stripe);

        /// <summary>R43: stripe level header differs from stripe 0.</summary>
        public static XuastcError StripeHeaderMismatch(uint stripe) => new XuastcError(XuastcErrorKind.StripeHeaderMismatch, a: stripe);

        /// <summary>R44: invalid stripe row counts or seam violation.</summary>
        public static XuastcError StripeRows() => new XuastcError(XuastcErrorKind.StripeRows);

        /// <summary>R45: invalid side stream offsets.</summary>
        public static XuastcError StripedSideOffsets(uint side) => new XuastcError(XuastcErrorKind.StripedSideOffsets, a: side);

        /// <summary>Reserved: invalid raw endpoint digit.</summary>
        public static XuastcError InvalidBiseDigit(uint bx, uint by) => new XuastcError(XuastcErrorKind.InvalidBiseDigit, a: bx, b: by);

        /// <summary>R48: block conversion/pack failed.</summary>
        public static XuastcError Pack(uint bx, uint by, AstcError err) => new XuastcError(XuastcErrorKind.Pack, a: bx, b: by, c: (uint)err);

        /// <summary>Out of memory.</summary>
        public static XuastcError OutOfMemory() => new XuastcError(XuastcErrorKind.OutOfMemory);

        /// <summary>Header claims more blocks than caller budget.</summary>
        public static XuastcError TooManyBlocks(ulong blocks, ulong maxBlocks) =>
            new XuastcError(XuastcErrorKind.TooManyBlocks, u64A: blocks, u64B: maxBlocks);

        /// <summary>Caller API misuse.</summary>
        public static XuastcError InvalidArgument(string message) =>
            new XuastcError(XuastcErrorKind.InvalidArgument, message: message ?? string.Empty);

        /// <summary>Internal invariant failure.</summary>
        public static XuastcError Internal(string message) =>
            new XuastcError(XuastcErrorKind.Internal, message: message ?? string.Empty);

        /// <inheritdoc />
        public override string ToString()
        {
            return Kind switch
            {
                XuastcErrorKind.None => "ok",
                XuastcErrorKind.Empty => "XUASTC LDR: empty level data",
                XuastcErrorKind.InvalidSyntax => FormattableString.Invariant($"XUASTC LDR: invalid syntax byte {_a}"),
                XuastcErrorKind.InvalidStripeFlags => FormattableString.Invariant($"XUASTC LDR: invalid stripe flags 0x{_a:X}"),
                XuastcErrorKind.ArithDataTooSmall => "XUASTC LDR: arith section too small",
                XuastcErrorKind.BadHeaderMarker => FormattableString.Invariant($"XUASTC LDR: bad level header marker {_a}"),
                XuastcErrorKind.InvalidBlockSizeIndex => FormattableString.Invariant($"XUASTC LDR: invalid block size index {_a}"),
                XuastcErrorKind.InvalidDimensions => FormattableString.Invariant($"XUASTC LDR: invalid image dimensions {_a}x{_b}"),
                XuastcErrorKind.InvalidDctQuality => FormattableString.Invariant($"XUASTC LDR: invalid DCT quality field {_a}"),
                XuastcErrorKind.InvalidRowRange => "XUASTC LDR: invalid block row range",
                XuastcErrorKind.Ktx2Mismatch => FormattableString.Invariant(
                    $"XUASTC LDR: stream block size {_a}x{_b} / blocks {_e}x{_f} differ from the KTX2 image's {_c}x{_d} / {_g}x{_h}"),
                XuastcErrorKind.Priming => FormattableString.Invariant($"XUASTC LDR: model priming failed: {((ArithError)_a).Describe()}"),
                XuastcErrorKind.RunAtStripeStart => FormattableString.Invariant($"XUASTC LDR: run at the stripe start ({_a}, {_b})"),
                XuastcErrorKind.RunLengthZero => FormattableString.Invariant($"XUASTC LDR: invalid run length at ({_a}, {_b})"),
                XuastcErrorKind.RunTooLong => FormattableString.Invariant($"XUASTC LDR: run of {_c} too long at ({_a}, {_b})"),
                XuastcErrorKind.ReuseNeighborUnavailable => FormattableString.Invariant($"XUASTC LDR: reuse neighbour unavailable at ({_a}, {_b})"),
                XuastcErrorKind.ReuseNeighborSolid => FormattableString.Invariant($"XUASTC LDR: reuse neighbour is solid at ({_a}, {_b})"),
                XuastcErrorKind.InvalidSubmode => FormattableString.Invariant($"XUASTC LDR: invalid submode at ({_a}, {_b})"),
                XuastcErrorKind.InvalidTrialMode => FormattableString.Invariant($"XUASTC LDR: invalid trial mode {_c} at ({_a}, {_b})"),
                XuastcErrorKind.PartHashEmpty => FormattableString.Invariant($"XUASTC LDR: empty partition hash slot at ({_a}, {_b})"),
                XuastcErrorKind.InvalidPartitionPattern => FormattableString.Invariant($"XUASTC LDR: invalid partition pattern at ({_a}, {_b})"),
                XuastcErrorKind.InvalidEndpointReuseIndex => FormattableString.Invariant($"XUASTC LDR: invalid endpoint reuse index at ({_a}, {_b})"),
                XuastcErrorKind.EndpointReuseOutside => FormattableString.Invariant($"XUASTC LDR: endpoint predictor outside the stripe at ({_a}, {_b})"),
                XuastcErrorKind.EndpointReuseSolid => FormattableString.Invariant($"XUASTC LDR: endpoint predictor is solid at ({_a}, {_b})"),
                XuastcErrorKind.EndpointPrediction => FormattableString.Invariant($"XUASTC LDR: endpoint prediction failed at ({_a}, {_b})"),
                XuastcErrorKind.DctRunOverflow => FormattableString.Invariant($"XUASTC LDR: DCT run overflow at ({_a}, {_b})"),
                XuastcErrorKind.Dct => FormattableString.Invariant($"XUASTC LDR: DCT reconstruction failed at ({_a}, {_b}): {((DctError)_c).Describe()}"),
                XuastcErrorKind.InvalidMode => FormattableString.Invariant($"XUASTC LDR: invalid mode at ({_a}, {_b})"),
                XuastcErrorKind.SideStreamOverrun => FormattableString.Invariant($"XUASTC LDR: side stream overrun in block row {_a}"),
                XuastcErrorKind.FinalSyncMismatch => FormattableString.Invariant($"XUASTC LDR: final sync marker 0x{_a:X} != 0xAF"),
                XuastcErrorKind.ModeStreamNotConsumed => "XUASTC LDR: mode stream not fully consumed",
                XuastcErrorKind.SpansNotConsumed => FormattableString.Invariant($"XUASTC LDR: stripe {_a} did not consume its streams"),
                XuastcErrorKind.LegacyHybridLayout => "XUASTC LDR: invalid legacy hybrid layout",
                XuastcErrorKind.LegacyZstdLayout => "XUASTC LDR: invalid legacy full Zstd layout",
                XuastcErrorKind.Zstd => FormattableString.Invariant($"XUASTC LDR: Zstd side section {_a}: {_zstdError}"),
                XuastcErrorKind.StripedHeader => "XUASTC LDR: invalid striped container header",
                XuastcErrorKind.StripedTables => "XUASTC LDR: invalid striped container tables",
                XuastcErrorKind.StripedVarint => "XUASTC LDR: invalid striped container varint",
                XuastcErrorKind.StripedSizeMismatch => "XUASTC LDR: striped container sizes do not fill the data",
                XuastcErrorKind.StripeSection => FormattableString.Invariant($"XUASTC LDR: invalid stripe {_a} section"),
                XuastcErrorKind.StripeHeaderMismatch => FormattableString.Invariant($"XUASTC LDR: stripe {_a} level header mismatch"),
                XuastcErrorKind.StripeRows => "XUASTC LDR: invalid stripe row counts",
                XuastcErrorKind.StripedSideOffsets => FormattableString.Invariant($"XUASTC LDR: invalid side stream {_a} offsets"),
                XuastcErrorKind.InvalidBiseDigit => FormattableString.Invariant($"XUASTC LDR: invalid raw endpoint digit at ({_a}, {_b})"),
                XuastcErrorKind.Pack => FormattableString.Invariant($"XUASTC LDR: block ({_a}, {_b}) conversion failed: {(AstcError)_c}"),
                XuastcErrorKind.OutOfMemory => "XUASTC LDR: out of memory",
                XuastcErrorKind.TooManyBlocks => FormattableString.Invariant($"XUASTC LDR: level claims {_u64A} blocks, over the budget of {_u64B}"),
                XuastcErrorKind.InvalidArgument => FormattableString.Invariant($"XUASTC LDR: invalid argument: {_message}"),
                XuastcErrorKind.Internal => FormattableString.Invariant($"XUASTC LDR: internal error: {_message}"),
                _ => "XUASTC LDR: unknown error",
            };
        }

        /// <inheritdoc />
        public bool Equals(XuastcError other) =>
            Kind == other.Kind
            && _a == other._a
            && _b == other._b
            && _c == other._c
            && _d == other._d
            && _e == other._e
            && _f == other._f
            && _g == other._g
            && _h == other._h
            && _u64A == other._u64A
            && _u64B == other._u64B
            && _zstdError.Equals(other._zstdError)
            && string.Equals(_message, other._message, StringComparison.Ordinal);

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is XuastcError other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode()
        {
            var hc = new HashCode();
            hc.Add(Kind);
            hc.Add(_a);
            hc.Add(_b);
            hc.Add(_c);
            hc.Add(_d);
            hc.Add(_e);
            hc.Add(_f);
            hc.Add(_g);
            hc.Add(_h);
            hc.Add(_u64A);
            hc.Add(_u64B);
            hc.Add(_zstdError);
            hc.Add(_message);
            return hc.ToHashCode();
        }

        /// <summary>Value equality.</summary>
        public static bool operator ==(XuastcError left, XuastcError right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(XuastcError left, XuastcError right) => !left.Equals(right);
    }

    /// <summary>
    /// Exception wrapper thrown by throwing overloads of <see cref="PreparedLevel"/>.
    /// </summary>
    public sealed class XuastcException : Exception
    {
        /// <summary>The structured <see cref="XuastcError"/>.</summary>
        public XuastcError Error { get; }

        /// <summary>Initializes a new instance of <see cref="XuastcException"/>.</summary>
        public XuastcException()
            : base("XUASTC LDR error")
        {
            Error = XuastcError.Internal("XUASTC LDR error");
        }

        /// <summary>Initializes a new instance of <see cref="XuastcException"/> with a message.</summary>
        public XuastcException(string message)
            : base(message)
        {
            Error = XuastcError.Internal(message ?? "XUASTC LDR error");
        }

        /// <summary>Initializes a new instance of <see cref="XuastcException"/> with a message and inner exception.</summary>
        public XuastcException(string message, Exception innerException)
            : base(message, innerException)
        {
            Error = XuastcError.Internal(message ?? "XUASTC LDR error");
        }

        /// <summary>Initializes a new instance of <see cref="XuastcException"/> from an <see cref="XuastcError"/>.</summary>
        public XuastcException(XuastcError error)
            : base(error.ToString())
        {
            Error = error;
        }
    }
}
