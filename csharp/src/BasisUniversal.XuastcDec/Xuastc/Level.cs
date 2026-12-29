// Level.cs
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

// C++: transcoder/basisu_transcoder.cpp (xuastc_ldr_decompress_image,
//      xuastc_ldr_validate_striped_container, xuastc_ldr_decompress_striped_image,
//      xuastc_ldr_locate_legacy_hybrid_sections, xuastc_ldr_locate_legacy_full_zstd_sections)
// Rust: rust/xuastc-dec/src/xuastc/level.rs

using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.Runtime.CompilerServices;
using BasisUniversal.AstcHelpers;

namespace BasisUniversal.XuastcDec.Xuastc
{
    /// <summary>
    /// What the caller expects the level to be (the KTX2 image's block size and block counts).
    /// C++: the transcoder's init callback check (basisu_transcoder.cpp) | Rust: <c>xuastc::ExpectedLayout</c>
    /// </summary>
    public readonly struct ExpectedLayout : IEquatable<ExpectedLayout>
    {
        /// <summary>Block width.</summary>
        public readonly uint BlockWidth;
        /// <summary>Block height.</summary>
        public readonly uint BlockHeight;
        /// <summary>Blocks per row.</summary>
        public readonly uint NumBlocksX;
        /// <summary>Block rows.</summary>
        public readonly uint NumBlocksY;

        /// <summary>Constructs an <see cref="ExpectedLayout"/>.</summary>
        public ExpectedLayout(uint blockWidth, uint blockHeight, uint numBlocksX, uint numBlocksY)
        {
            BlockWidth = blockWidth;
            BlockHeight = blockHeight;
            NumBlocksX = numBlocksX;
            NumBlocksY = numBlocksY;
        }

        /// <inheritdoc />
        public bool Equals(ExpectedLayout other) =>
            BlockWidth == other.BlockWidth
            && BlockHeight == other.BlockHeight
            && NumBlocksX == other.NumBlocksX
            && NumBlocksY == other.NumBlocksY;

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is ExpectedLayout other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode() => HashCode.Combine(BlockWidth, BlockHeight, NumBlocksX, NumBlocksY);

        /// <summary>Value equality.</summary>
        public static bool operator ==(ExpectedLayout left, ExpectedLayout right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(ExpectedLayout left, ExpectedLayout right) => !left.Equals(right);
    }

    /// <summary>
    /// The level's container facts and header.
    /// Rust: <c>xuastc::LevelInfo</c>
    /// </summary>
    public readonly struct LevelInfo : IEquatable<LevelInfo>
    {
        /// <summary>The syntax byte (0..=5).</summary>
        public readonly byte Syntax;
        /// <summary>Stripes (1 for a legacy blob or a compact 1-stripe container).</summary>
        public readonly uint NumStripes;
        /// <summary>The container flags (<see cref="Level.STRIPES_FLAG_PRIMED_MODELS"/>), 0 for legacy blobs and syntax 5.</summary>
        public readonly uint StripeFlags;
        /// <summary>The level header (every stripe's is identical).</summary>
        public readonly LevelHeader Header;
        /// <summary>Blocks per row.</summary>
        public readonly uint NumBlocksX;
        /// <summary>Block rows.</summary>
        public readonly uint NumBlocksY;

        /// <summary>Constructs a <see cref="LevelInfo"/>.</summary>
        public LevelInfo(
            byte syntax,
            uint numStripes,
            uint stripeFlags,
            LevelHeader header,
            uint numBlocksX,
            uint numBlocksY)
        {
            Syntax = syntax;
            NumStripes = numStripes;
            StripeFlags = stripeFlags;
            Header = header;
            NumBlocksX = numBlocksX;
            NumBlocksY = numBlocksY;
        }

        /// <summary>
        /// True when the stripes' range-coder models start from the primed state
        /// (<see cref="Level.STRIPES_FLAG_PRIMED_MODELS"/> in <see cref="StripeFlags"/>).
        /// </summary>
        public bool PrimedModels => (StripeFlags & Level.STRIPES_FLAG_PRIMED_MODELS) != 0u;

        /// <inheritdoc />
        public bool Equals(LevelInfo other) =>
            Syntax == other.Syntax
            && NumStripes == other.NumStripes
            && StripeFlags == other.StripeFlags
            && Header.Equals(other.Header)
            && NumBlocksX == other.NumBlocksX
            && NumBlocksY == other.NumBlocksY;

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is LevelInfo other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode() =>
            HashCode.Combine(Syntax, NumStripes, StripeFlags, Header, NumBlocksX, NumBlocksY);

        /// <summary>Value equality.</summary>
        public static bool operator ==(LevelInfo left, LevelInfo right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(LevelInfo left, LevelInfo right) => !left.Equals(right);
    }

    /// <summary>
    /// A decoded level: one logical block (and its <see cref="BlockMeta"/>) per block, row-major.
    /// Rust: <c>xuastc::DecodedLevel</c>
    /// </summary>
    public sealed class DecodedLevel
    {
        /// <summary>Container facts and header.</summary>
        public readonly LevelInfo Info;
        /// <summary><c>NumBlocksX * NumBlocksY</c> logical blocks, row-major.</summary>
        public readonly LogAstcBlock[] Blocks;
        /// <summary>How each block was coded (same order).</summary>
        public readonly BlockMeta[] Meta;

        internal DecodedLevel(LevelInfo info, LogAstcBlock[] blocks, BlockMeta[] meta)
        {
            Info = info;
            Blocks = blocks;
            Meta = meta;
        }
    }

    /// <summary>
    /// One side stream's hash diagnostics, for cross-checking against C++.
    /// Rust: <c>xuastc::level::DebugSideHash</c>
    /// </summary>
    public readonly struct DebugSideHash : IEquatable<DebugSideHash>
    {
        /// <summary>True when the side is a Zstd section (else raw bytes).</summary>
        public readonly bool Zstd;
        /// <summary>FNV-1a 64 of the stored section (compressed).</summary>
        public readonly ulong Compressed;
        /// <summary>FNV-1a 64 of the decompressed stream (or <c>ulong.MaxValue</c> on decompression error).</summary>
        public readonly ulong Decompressed;
        /// <summary>Decompression error, if any (<see cref="ZstdError.Ok"/> when none).</summary>
        public readonly ZstdError Error;
        /// <summary>Byte offset of the stored section within the level data passed in.</summary>
        public readonly int Offset;
        /// <summary>Length of the stored section in bytes.</summary>
        public readonly int Len;

        internal DebugSideHash(bool zstd, ulong compressed, ulong decompressed, ZstdError error, int offset, int len)
        {
            Zstd = zstd;
            Compressed = compressed;
            Decompressed = decompressed;
            Error = error;
            Offset = offset;
            Len = len;
        }

        /// <inheritdoc />
        public bool Equals(DebugSideHash other) =>
            Zstd == other.Zstd
            && Compressed == other.Compressed
            && Decompressed == other.Decompressed
            && Error.Equals(other.Error)
            && Offset == other.Offset
            && Len == other.Len;

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is DebugSideHash other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode() => HashCode.Combine(Zstd, Compressed, Decompressed, Error, Offset, Len);

        /// <summary>Value equality.</summary>
        public static bool operator ==(DebugSideHash left, DebugSideHash right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(DebugSideHash left, DebugSideHash right) => !left.Equals(right);
    }

    /// <summary>
    /// XUASTC LDR level container constants, validators, and planning routines.
    /// <para>
    /// On 32-bit processes (<see cref="IntPtr.Size"/> &lt; 8, including Unity WebGL / wasm32), each decompressed
    /// Zstd side section is capped at <c>int.MaxValue / 8</c> bytes (~256 MiB) and aggregate side budgets are
    /// capped at 2 GiB (<c>0x7FFF_FFFF</c>), whereas 64-bit processes allow up to <c>Array.MaxLength</c>
    /// (<c>0x7FFF_FFC7</c> bytes) per decompressed Zstd section.
    /// </para>
    /// Rust: <c>xuastc::level</c>
    /// </summary>
    public static class Level
    {
        /// <summary>Syntax byte: legacy full arith blob.</summary>
        public const byte SYNTAX_FULL_ARITH = 0;
        /// <summary>Syntax byte: legacy hybrid (arith + Zstd side streams) blob.</summary>
        public const byte SYNTAX_HYBRID = 1;
        /// <summary>Syntax byte: legacy full Zstd blob.</summary>
        public const byte SYNTAX_FULL_ZSTD = 2;
        /// <summary>Syntax byte: striped arith container (<c>XUASTC_LDR_STRIPED_ARITH_SYNTAX</c>).</summary>
        public const byte SYNTAX_STRIPED_ARITH = 3;
        /// <summary>Syntax byte: striped hybrid container.</summary>
        public const byte SYNTAX_STRIPED_HYBRID = 4;
        /// <summary>Syntax byte: striped full Zstd container.</summary>
        public const byte SYNTAX_STRIPED_ZSTD = 5;

        /// <summary><c>XUASTC_LDR_STRIPES_MAGIC</c> (basisu_transcoder_internal.h).</summary>
        public const byte STRIPES_MAGIC = 0x54;
        /// <summary><c>XUASTC_LDR_STRIPES_MAGIC_OLD_DEV</c> (basisu_transcoder_internal.h): rejected.</summary>
        public const byte STRIPES_MAGIC_OLD_DEV = 0x53;
        /// <summary><c>XUASTC_LDR_MAX_STRIPES</c> (basisu_transcoder_internal.h).</summary>
        public const uint MAX_STRIPES = 16u;
        /// <summary><c>XUASTC_LDR_STRIPES_FLAG_PRIMED_MODELS</c> (basisu_transcoder_internal.h).</summary>
        public const uint STRIPES_FLAG_PRIMED_MODELS = 1u;

        /// <summary>
        /// Default block budget (<c>maxBlocks = null</c> in <see cref="PreparedLevel"/>): 2^24 blocks
        /// (a 16384 x 16384 level of 4x4 blocks).
        /// </summary>
        public const ulong DEFAULT_MAX_BLOCKS = 1ul << 24;

        private const int LEGACY_HYBRID_HEADER_SIZE = 45;
        private const int LEGACY_ZSTD_HEADER_SIZE = 85;
        private const ulong MAX_SECTION_SIZE = 0x7FFF_FFFFul;
        // On .NET, single byte[] max length is Array.MaxLength (0x7FFFFFC7); on 32-bit cap at int.MaxValue / 8.
        private static readonly ulong MAX_ZSTD_SECTION_OUTPUT =
            IntPtr.Size < 8 ? ((ulong)int.MaxValue / 8ul) : 0x7FFF_FFC7ul;

        private const uint MAX_FULL_ZSTD_BYTES_PER_BLOCK = 1024u;
        private const uint MAX_HYBRID_SIDE_BYTES_PER_BLOCK = 576u;
        private const uint HYBRID_ZSTD_SIDE_MASK = ((1u << BlockDec.HYBRID_NUM_SIDE) - 1u) & ~(1u << 4);
        private const uint FULL_ZSTD_ZSTD_SIDE_MASK = ((1u << BlockDec.FULL_ZSTD_NUM_SIDE) - 1u) & ~(1u << 14);

        /// <summary>
        /// <c>xuastc_ldr_stripe_row_granularity</c> (basisu_transcoder_internal.h): 4 for odd block heights, 2 for heights = 2 (mod 4), else 1.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint StripeRowGranularity(uint blockHeight)
        {
            if ((blockHeight & 1u) != 0u) return 4u;
            if ((blockHeight & 2u) != 0u) return 2u;
            return 1u;
        }

        internal readonly struct Limits
        {
            public readonly ExpectedLayout? Expect;
            public readonly ulong MaxBlocks;

            public static readonly Limits None = new Limits(null, ulong.MaxValue);

            public Limits(ExpectedLayout? expect, ulong maxBlocks)
            {
                Expect = expect;
                MaxBlocks = maxBlocks;
            }

            public XuastcError Check(in LevelHeader header)
            {
                uint nbx = header.NumBlocksX;
                uint nby = header.NumBlocksY;
                if (Expect.HasValue)
                {
                    ExpectedLayout e = Expect.Value;
                    if (header.BlockWidth != e.BlockWidth
                        || header.BlockHeight != e.BlockHeight
                        || nbx != e.NumBlocksX
                        || nby != e.NumBlocksY)
                    {
                        return XuastcError.Ktx2Mismatch(
                            (header.BlockWidth, header.BlockHeight),
                            (e.BlockWidth, e.BlockHeight),
                            (nbx, nby),
                            (e.NumBlocksX, e.NumBlocksY));
                    }
                }
                ulong blocks = (ulong)nbx * (ulong)nby;
                if (blocks > MaxBlocks)
                    return XuastcError.TooManyBlocks(blocks, MaxBlocks);
                return XuastcError.Ok;
            }
        }

        internal readonly struct StripePlan
        {
            public readonly ReadOnlyMemory<byte> Primary;
            public readonly uint FirstRow;
            public readonly uint NumRows;

            public StripePlan(ReadOnlyMemory<byte> primary, uint firstRow, uint numRows)
            {
                Primary = primary;
                FirstRow = firstRow;
                NumRows = numRows;
            }
        }

        internal sealed class LevelPlan
        {
            public readonly byte Syntax;
            public readonly uint Flags;
            public readonly LevelHeader Header;
            public readonly StripePlan[] Stripes;
            public readonly ReadOnlyMemory<byte>[] Sides;
            public readonly int[][] SideOfs;
            public readonly bool Exact;

            public LevelPlan(
                byte syntax,
                uint flags,
                LevelHeader header,
                StripePlan[] stripes,
                ReadOnlyMemory<byte>[] sides,
                int[][] sideOfs,
                bool exact)
            {
                Syntax = syntax;
                Flags = flags;
                Header = header;
                Stripes = stripes;
                Sides = sides;
                SideOfs = sideOfs;
                Exact = exact;
            }

            public LevelInfo GetInfo() => new LevelInfo(
                Syntax,
                (uint)Stripes.Length,
                Flags,
                Header,
                Header.NumBlocksX,
                Header.NumBlocksY);

            public (uint FirstRow, uint EndRow) GetStripeRows(int i)
            {
                uint nby = Header.NumBlocksY;
                if ((uint)i >= (uint)Stripes.Length)
                    return (0u, 0u);
                StripePlan s = Stripes[i];
                uint rem = nby > s.FirstRow ? nby - s.FirstRow : 0u;
                uint end = s.NumRows >= rem ? nby : s.FirstRow + s.NumRows;
                return (s.FirstRow, end);
            }

            public XuastcError DecodeStripe(int i, StopFlag? stop, IBlockSink sink)
            {
                if ((uint)i >= (uint)Stripes.Length)
                    return XuastcError.Internal("stripe index");

                StripePlan sp = Stripes[i];
                var args = new RowArgs(
                    sp.FirstRow,
                    sp.NumRows,
                    (uint)i,
                    (Flags & STRIPES_FLAG_PRIMED_MODELS) != 0u,
                    Exact,
                    stop);

                XuastcError err;
                LevelHeader hdr;
                if (Syntax == SYNTAX_FULL_ARITH || Syntax == SYNTAX_STRIPED_ARITH)
                {
                    err = BlockDec.DecodeArithRows(sp.Primary.Span, null, in args, sink, out hdr);
                }
                else if (Syntax == SYNTAX_HYBRID || Syntax == SYNTAX_STRIPED_HYBRID)
                {
                    var spans = new ReadOnlyMemory<byte>[BlockDec.HYBRID_NUM_SIDE];
                    err = SliceStripeSides(i, spans);
                    if (!err.IsOk)
                        return err;
                    err = BlockDec.DecodeArithRows(sp.Primary.Span, spans, in args, sink, out hdr);
                }
                else
                {
                    var spans = new ReadOnlyMemory<byte>[BlockDec.FULL_ZSTD_NUM_SIDE];
                    err = SliceStripeSides(i, spans);
                    if (!err.IsOk)
                        return err;
                    err = BlockDec.DecodeFullZstdRows(sp.Primary.Span, spans, in args, sink, out hdr);
                }

                if (!err.IsOk)
                    return err;

                if (!hdr.SameAs(in Header))
                    return XuastcError.StripeHeaderMismatch((uint)i);

                return XuastcError.Ok;
            }

            private XuastcError SliceStripeSides(int i, ReadOnlyMemory<byte>[] dst)
            {
                if ((uint)(i + 1) >= (uint)SideOfs.Length)
                    return XuastcError.Internal("side ofs");
                int[] rowA = SideOfs[i];
                int[] rowB = SideOfs[i + 1];
                for (int k = 0; k < dst.Length; k++)
                {
                    if ((uint)k >= (uint)Sides.Length || (uint)k >= (uint)rowA.Length || (uint)k >= (uint)rowB.Length)
                        return XuastcError.Internal("side");
                    int a = rowA[k];
                    int b = rowB[k];
                    ReadOnlyMemory<byte> s = Sides[k];
                    if (a < 0 || b < a || b > s.Length)
                        return XuastcError.Internal("side span");
                    dst[k] = s.Slice(a, b - a);
                }
                return XuastcError.Ok;
            }
        }

        private static bool TryReadU32(ReadOnlySpan<byte> d, int offset, out uint value)
        {
            if (offset < 0 || offset + 4 > d.Length)
            {
                value = 0u;
                return false;
            }
            value = BinaryPrimitives.ReadUInt32LittleEndian(d.Slice(offset, 4));
            return true;
        }

        private static bool TryReadU16(ReadOnlySpan<byte> d, int offset, out uint value)
        {
            if (offset < 0 || offset + 2 > d.Length)
            {
                value = 0u;
                return false;
            }
            value = BinaryPrimitives.ReadUInt16LittleEndian(d.Slice(offset, 2));
            return true;
        }

        private static XuastcError PeekArithHeader(ReadOnlySpan<byte> arith, out LevelHeader header)
        {
            header = default;
            if (arith.Length < Arith.ARITH_MIN_EXPECTED_DATA_BUF_SIZE)
                return XuastcError.ArithDataTooSmall();
            if (ArithDecoder.TryInit(arith, out ArithDecoder dec) != ArithError.None)
                return XuastcError.ArithDataTooSmall();
            return BlockDec.DecodeArithLevelHeader(ref dec, out header);
        }

        private static XuastcError PeekZstdHeader(ReadOnlySpan<byte> rawBits, out LevelHeader header)
        {
            var rb = new BitwiseDecoder(rawBits);
            return BlockDec.DecodeFullZstdLevelHeader(ref rb, out header);
        }

        private static XuastcError SplitSections(
            ReadOnlyMemory<byte> data,
            int pos,
            uint[] lens,
            out ReadOnlyMemory<byte>[] raw,
            out int[] offsets)
        {
            raw = new ReadOnlyMemory<byte>[lens.Length];
            offsets = new int[lens.Length];
            long cur = pos;
            for (int k = 0; k < lens.Length; k++)
            {
                long end = cur + lens[k];
                if (end > data.Length)
                    return XuastcError.Internal("section");
                offsets[k] = (int)cur;
                raw[k] = data.Slice((int)cur, (int)lens[k]);
                cur = end;
            }
            return XuastcError.Ok;
        }

        private static ulong SideBudget(ulong numBlocks, uint perBlock)
        {
            ulong pb = perBlock;
            ulong budget = (pb != 0ul && numBlocks > ulong.MaxValue / pb)
                ? ulong.MaxValue
                : numBlocks * pb;
            if (IntPtr.Size < 8 && budget > MAX_SECTION_SIZE)
                budget = MAX_SECTION_SIZE;
            return budget;
        }

        private static bool SafeTryGetDeclaredSize(
            IZstdDecompressor zstd,
            ReadOnlySpan<byte> src,
            out ulong declared,
            out ZstdError error)
        {
            try
            {
                if (!zstd.TryGetDeclaredSize(src, out declared, out error))
                {
                    if (error.IsOk)
                        error = ZstdError.Decode("Zstd provider failed without an error");
                    return false;
                }
                return true;
            }
            catch (OutOfMemoryException)
            {
                declared = 0ul;
                error = ZstdError.OutOfMemory();
                return false;
            }
            catch (Exception ex)
            {
                declared = 0ul;
                error = ZstdError.Decode(string.IsNullOrEmpty(ex.Message) ? ex.GetType().Name : ex.Message);
                return false;
            }
        }

        private static bool SafeTryDecompress(
            IZstdDecompressor zstd,
            ReadOnlySpan<byte> src,
            int maxOutput,
            out byte[] decompressed,
            out ZstdError error)
        {
            try
            {
                if (!zstd.TryDecompress(src, maxOutput, out byte[]? output, out error))
                {
                    decompressed = Array.Empty<byte>();
                    if (error.IsOk)
                        error = ZstdError.Decode("Zstd provider failed without an error");
                    return false;
                }
                if (output is null)
                {
                    decompressed = Array.Empty<byte>();
                    error = ZstdError.Decode("Zstd provider returned a null buffer");
                    return false;
                }
                if (output.Length > maxOutput)
                {
                    decompressed = Array.Empty<byte>();
                    error = ZstdError.OutputTooLarge(maxOutput);
                    return false;
                }
                decompressed = output;
                return true;
            }
            catch (OutOfMemoryException)
            {
                decompressed = Array.Empty<byte>();
                error = ZstdError.OutOfMemory();
                return false;
            }
            catch (Exception ex)
            {
                decompressed = Array.Empty<byte>();
                error = ZstdError.Decode(string.IsNullOrEmpty(ex.Message) ? ex.GetType().Name : ex.Message);
                return false;
            }
        }

        private static XuastcError CheckDeclaredSizes(
            ReadOnlyMemory<byte>[] raw,
            uint mask,
            ulong budget,
            IZstdDecompressor? zstd)
        {
            ulong total = 0ul;
            for (int k = 0; k < raw.Length; k++)
            {
                if (((mask >> k) & 1u) == 0u || raw[k].IsEmpty)
                    continue;
                uint side = (uint)k;
                if (zstd is null)
                    return XuastcError.Zstd(side, ZstdError.MissingProvider());
                if (!SafeTryGetDeclaredSize(zstd, raw[k].Span, out ulong declared, out ZstdError zerr))
                    return XuastcError.Zstd(side, zerr);
                if (declared > MAX_ZSTD_SECTION_OUTPUT)
                    return XuastcError.Zstd(side, ZstdError.DeclaredSizeTooLarge(declared, MAX_ZSTD_SECTION_OUTPUT));
                total = declared > ulong.MaxValue - total ? ulong.MaxValue : total + declared;
                if (total > budget)
                    return XuastcError.Zstd(side, ZstdError.DeclaredSizeTooLarge(total, budget));
            }
            return XuastcError.Ok;
        }

        private static XuastcError OpenSides(
            ulong numBlocks,
            uint perBlock,
            ReadOnlyMemory<byte>[] raw,
            uint mask,
            IZstdDecompressor? zstd,
            out ReadOnlyMemory<byte>[] sides)
        {
            sides = Array.Empty<ReadOnlyMemory<byte>>();
            ulong budget = SideBudget(numBlocks, perBlock);
            XuastcError err = CheckDeclaredSizes(raw, mask, budget, zstd);
            if (!err.IsOk)
                return err;

            if (zstd is null)
            {
                // Even if every Zstd side happened to be 0 bytes, syntax 1/2/4/5 requires an IZstdDecompressor.
                uint firstZstdSide = 0u;
                for (int k = 0; k < raw.Length; k++)
                {
                    if (((mask >> k) & 1u) != 0u)
                    {
                        firstZstdSide = (uint)k;
                        break;
                    }
                }
                return XuastcError.Zstd(firstZstdSide, ZstdError.MissingProvider());
            }

            var result = new ReadOnlyMemory<byte>[raw.Length];
            for (int k = 0; k < raw.Length; k++)
            {
                if (((mask >> k) & 1u) == 0u)
                {
                    result[k] = raw[k];
                }
                else
                {
                    ulong capU64 = budget < MAX_ZSTD_SECTION_OUTPUT ? budget : MAX_ZSTD_SECTION_OUTPUT;
                    int cap = capU64 > (ulong)int.MaxValue ? int.MaxValue : (int)capU64;
                    if (!SafeTryDecompress(zstd, raw[k].Span, cap, out byte[] decompressed, out ZstdError zerr))
                        return XuastcError.Zstd((uint)k, zerr);
                    ulong produced = (ulong)(uint)decompressed.Length;
                    if (produced > budget)
                        return XuastcError.Zstd((uint)k, ZstdError.OutputTooLarge(cap));
                    budget -= produced;
                    result[k] = decompressed;
                }
            }
            sides = result;
            return XuastcError.Ok;
        }

        private static XuastcError LocateLegacyHybrid(
            ReadOnlyMemory<byte> data,
            out ReadOnlyMemory<byte> arith,
            out ReadOnlyMemory<byte>[] raw,
            out int[] offsets)
        {
            arith = ReadOnlyMemory<byte>.Empty;
            raw = Array.Empty<ReadOnlyMemory<byte>>();
            offsets = Array.Empty<int>();

            ReadOnlySpan<byte> span = data.Span;
            if (span.Length < LEGACY_HYBRID_HEADER_SIZE)
                return XuastcError.LegacyHybridLayout();
            if (!TryReadU32(span, 1, out uint arithLen))
                return XuastcError.LegacyHybridLayout();
            if (arithLen < (uint)Arith.ARITH_MIN_EXPECTED_DATA_BUF_SIZE)
                return XuastcError.LegacyHybridLayout();

            var lens = new uint[BlockDec.HYBRID_NUM_SIDE];
            ulong total = arithLen;
            for (int k = 0; k < BlockDec.HYBRID_NUM_SIDE; k++)
            {
                if (!TryReadU32(span, 5 + 4 * k, out uint l))
                    return XuastcError.LegacyHybridLayout();
                lens[k] = l;
                total += l;
            }
            if ((ulong)LEGACY_HYBRID_HEADER_SIZE + total > (ulong)(uint)span.Length)
                return XuastcError.LegacyHybridLayout();

            arith = data.Slice(LEGACY_HYBRID_HEADER_SIZE, (int)arithLen);
            return SplitSections(data, LEGACY_HYBRID_HEADER_SIZE + (int)arithLen, lens, out raw, out offsets);
        }

        private static XuastcError PlanLegacyHybrid(
            ReadOnlyMemory<byte> data,
            in Limits lim,
            IZstdDecompressor? zstd,
            out LevelPlan? plan)
        {
            plan = null;
            XuastcError err = LocateLegacyHybrid(data, out ReadOnlyMemory<byte> arith, out ReadOnlyMemory<byte>[] raw, out _);
            if (!err.IsOk) return err;
            err = PeekArithHeader(arith.Span, out LevelHeader header);
            if (!err.IsOk) return err;
            err = lim.Check(in header);
            if (!err.IsOk) return err;

            ulong nb = (ulong)header.NumBlocksX * (ulong)header.NumBlocksY;
            err = OpenSides(nb, MAX_HYBRID_SIDE_BYTES_PER_BLOCK, raw, HYBRID_ZSTD_SIDE_MASK, zstd, out ReadOnlyMemory<byte>[] sides);
            if (!err.IsOk) return err;

            var endOfs = new int[BlockDec.HYBRID_NUM_SIDE];
            for (int k = 0; k < BlockDec.HYBRID_NUM_SIDE; k++)
                endOfs[k] = sides[k].Length;

            plan = new LevelPlan(
                SYNTAX_HYBRID,
                0u,
                header,
                new[] { new StripePlan(arith, 0u, uint.MaxValue) },
                sides,
                new[] { new int[BlockDec.HYBRID_NUM_SIDE], endOfs },
                exact: false);
            return XuastcError.Ok;
        }

        private static XuastcError LocateLegacyZstd(
            ReadOnlyMemory<byte> data,
            out ReadOnlyMemory<byte> rawBits,
            out ReadOnlyMemory<byte>[] raw,
            out int[] offsets)
        {
            rawBits = ReadOnlyMemory<byte>.Empty;
            raw = Array.Empty<ReadOnlyMemory<byte>>();
            offsets = Array.Empty<int>();

            ReadOnlySpan<byte> span = data.Span;
            if (span.Length < LEGACY_ZSTD_HEADER_SIZE)
                return XuastcError.LegacyZstdLayout();
            if (!TryReadU32(span, 1, out uint rawLen))
                return XuastcError.LegacyZstdLayout();

            var lens = new uint[BlockDec.FULL_ZSTD_NUM_SIDE];
            ulong total = rawLen;
            for (int k = 0; k < BlockDec.FULL_ZSTD_NUM_SIDE; k++)
            {
                if (!TryReadU32(span, 5 + 4 * k, out uint l))
                    return XuastcError.LegacyZstdLayout();
                lens[k] = l;
                total += l;
            }
            if (rawLen == 0u || lens[0] == 0u)
                return XuastcError.LegacyZstdLayout();
            if ((ulong)(uint)span.Length < (ulong)LEGACY_ZSTD_HEADER_SIZE + total)
                return XuastcError.LegacyZstdLayout();

            rawBits = data.Slice(LEGACY_ZSTD_HEADER_SIZE, (int)rawLen);
            return SplitSections(data, LEGACY_ZSTD_HEADER_SIZE + (int)rawLen, lens, out raw, out offsets);
        }

        private static XuastcError PlanLegacyZstd(
            ReadOnlyMemory<byte> data,
            in Limits lim,
            IZstdDecompressor? zstd,
            out LevelPlan? plan)
        {
            plan = null;
            XuastcError err = LocateLegacyZstd(data, out ReadOnlyMemory<byte> rawBits, out ReadOnlyMemory<byte>[] raw, out _);
            if (!err.IsOk) return err;
            err = PeekZstdHeader(rawBits.Span, out LevelHeader header);
            if (!err.IsOk) return err;
            err = lim.Check(in header);
            if (!err.IsOk) return err;

            ulong nb = (ulong)header.NumBlocksX * (ulong)header.NumBlocksY;
            err = OpenSides(nb, MAX_FULL_ZSTD_BYTES_PER_BLOCK, raw, FULL_ZSTD_ZSTD_SIDE_MASK, zstd, out ReadOnlyMemory<byte>[] sides);
            if (!err.IsOk) return err;

            var endOfs = new int[BlockDec.FULL_ZSTD_NUM_SIDE];
            for (int k = 0; k < BlockDec.FULL_ZSTD_NUM_SIDE; k++)
                endOfs[k] = sides[k].Length;

            plan = new LevelPlan(
                SYNTAX_FULL_ZSTD,
                0u,
                header,
                new[] { new StripePlan(rawBits, 0u, uint.MaxValue) },
                sides,
                new[] { new int[BlockDec.FULL_ZSTD_NUM_SIDE], endOfs },
                exact: false);
            return XuastcError.Ok;
        }

        private struct StripeDesc
        {
            public int Ofs;
            public uint Size;
            public uint FirstRow;
            public uint Rows;
        }

        private static XuastcError PlanStriped(
            ReadOnlyMemory<byte> data,
            bool decompress,
            in Limits lim,
            IZstdDecompressor? zstd,
            out LevelPlan? plan,
            out int[]? rawSideOffsets)
        {
            plan = null;
            rawSideOffsets = null;

            ReadOnlySpan<byte> span = data.Span;
            int n = span.Length;
            if (n < 3)
                return XuastcError.StripedHeader();
            byte syntax = span[0];
            byte magic = span[1];
            byte count = span[2];

            if (syntax == SYNTAX_STRIPED_ARITH && magic == STRIPES_MAGIC_OLD_DEV)
                return XuastcError.StripedHeader();
            if (syntax < SYNTAX_STRIPED_ARITH || syntax > SYNTAX_STRIPED_ZSTD || magic != STRIPES_MAGIC)
                return XuastcError.StripedHeader();

            int numSide;
            int prefix;
            uint allowed;
            bool hasFlags;
            bool varint;
            bool isZstd;
            uint zmask;

            if (syntax == SYNTAX_STRIPED_ARITH)
            {
                numSide = 0; prefix = 1; allowed = STRIPES_FLAG_PRIMED_MODELS; hasFlags = true; varint = false; isZstd = false; zmask = 0u;
            }
            else if (syntax == SYNTAX_STRIPED_HYBRID)
            {
                numSide = BlockDec.HYBRID_NUM_SIDE; prefix = 0; allowed = STRIPES_FLAG_PRIMED_MODELS; hasFlags = true; varint = false; isZstd = false; zmask = HYBRID_ZSTD_SIDE_MASK;
            }
            else
            {
                numSide = BlockDec.FULL_ZSTD_NUM_SIDE; prefix = 0; allowed = 0u; hasFlags = false; varint = true; isZstd = true; zmask = FULL_ZSTD_ZSTD_SIDE_MASK;
            }

            int hdrSize = hasFlags ? 4 : 3;
            uint flags = 0u;
            if (hasFlags)
            {
                if (n < 4)
                    return XuastcError.StripedHeader();
                flags = span[3];
            }
            if ((flags & ~allowed) != 0u)
                return XuastcError.StripedHeader();

            uint numStripes = count;
            uint minStripes = (flags & STRIPES_FLAG_PRIMED_MODELS) != 0u ? 1u : 2u;
            if (numStripes < minStripes || numStripes > MAX_STRIPES)
                return XuastcError.StripedHeader();
            int ns = (int)numStripes;
            bool compact = numStripes == 1u && (flags & STRIPES_FLAG_PRIMED_MODELS) != 0u;

            int stripeDescsOfs = hdrSize + 4 * numSide;
            int sideOfsTableOfs = stripeDescsOfs + (compact ? 0 : 6 * ns);
            int tableSize = sideOfsTableOfs + ((compact || varint) ? 0 : 4 * numSide * (ns - 1));
            if (n < tableSize)
                return XuastcError.StripedTables();

            var sideLen = new uint[numSide];
            ulong totalSide = 0ul;
            for (int k = 0; k < numSide; k++)
            {
                if (!TryReadU32(span, hdrSize + 4 * k, out uint l))
                    return XuastcError.StripedTables();
                sideLen[k] = l;
                totalSide += l;
            }

            var sd = new StripeDesc[ns];
            ulong totalStripe = 0ul;
            uint totalRows = 0u;
            if (compact)
            {
                ulong after = (ulong)(uint)(n - tableSize);
                ulong byteLen = after > totalSide ? after - totalSide : 0ul;
                if (byteLen == 0ul || byteLen > uint.MaxValue)
                    return XuastcError.StripedTables();
                sd[0].Size = (uint)byteLen;
                totalStripe = byteLen;
            }
            else
            {
                for (int i = 0; i < ns; i++)
                {
                    if (!TryReadU32(span, stripeDescsOfs + 6 * i, out uint byteLen)
                        || !TryReadU16(span, stripeDescsOfs + 6 * i + 4, out uint rows))
                    {
                        return XuastcError.StripedTables();
                    }
                    if (byteLen == 0u || rows == 0u || totalStripe > (ulong)int.MaxValue)
                        return XuastcError.StripedTables();
                    sd[i] = new StripeDesc
                    {
                        Ofs = (int)totalStripe,
                        Size = byteLen,
                        FirstRow = totalRows,
                        Rows = rows,
                    };
                    totalStripe += byteLen;
                    totalRows += rows; // <= 16 * 65535
                }
            }

            var sideOfs = new ulong[ns + 1][];
            for (int i = 0; i <= ns; i++)
                sideOfs[i] = new ulong[BlockDec.FULL_ZSTD_NUM_SIDE];

            if (varint)
            {
                for (int i = 0; i < ns - 1; i++)
                {
                    for (int k = 0; k < numSide; k++)
                    {
                        if (sideLen[k] == 0u)
                            continue;
                        ulong vcount = 0ul;
                        uint nb = 0u;
                        byte c;
                        while (true)
                        {
                            if (nb == 5u)
                                return XuastcError.StripedVarint();
                            if (tableSize >= n)
                                return XuastcError.StripedVarint();
                            c = span[tableSize++];
                            vcount |= (ulong)(c & 0x7Fu) << (int)(7u * nb);
                            nb++;
                            if ((c & 0x80) == 0)
                                break;
                        }
                        if (vcount > uint.MaxValue || (nb > 1u && c == 0))
                            return XuastcError.StripedVarint();
                        sideOfs[i + 1][k] = vcount;
                    }
                }
            }

            if (totalStripe + totalSide != (ulong)(uint)(n - tableSize))
                return XuastcError.StripedSizeMismatch();

            if (totalStripe > (ulong)(int.MaxValue - tableSize))
                return XuastcError.StripedSizeMismatch();

            for (int i = 0; i < ns; i++)
                sd[i].Ofs += tableSize;

            int sidePos = tableSize + (int)totalStripe;

            var rawSides = new ReadOnlyMemory<byte>[numSide];
            var sideOffsetsOut = new int[numSide];
            for (int k = 0; k < numSide; k++)
            {
                int l = (int)sideLen[k];
                if (sidePos + l > n)
                    return XuastcError.Internal("side section");
                sideOffsetsOut[k] = sidePos;
                rawSides[k] = data.Slice(sidePos, l);
                sidePos += l;
            }
            rawSideOffsets = sideOffsetsOut;

            bool hasHeader = false;
            LevelHeader levelHdr = default;
            var primaries = new ReadOnlyMemory<byte>[ns];
            for (int i = 0; i < ns; i++)
            {
                uint stripe = (uint)i;
                if (sd[i].Ofs + (long)sd[i].Size > n)
                    return XuastcError.Internal("stripe section");
                ReadOnlyMemory<byte> s = data.Slice(sd[i].Ofs, (int)sd[i].Size);
                LevelHeader hdr;
                XuastcError err;
                if (isZstd)
                {
                    if (s.Length < 7)
                        return XuastcError.StripeSection(stripe);
                    err = PeekZstdHeader(s.Span, out hdr);
                    if (!err.IsOk)
                        return err;
                    if (hdr.UseDct && s.Length < 8)
                        return XuastcError.StripeSection(stripe);
                    primaries[i] = s;
                }
                else
                {
                    if (prefix != 0 && (s.Length == 0 || s.Span[0] != SYNTAX_FULL_ARITH))
                        return XuastcError.StripeSection(stripe);
                    if (s.Length < prefix + Arith.ARITH_MIN_EXPECTED_DATA_BUF_SIZE)
                        return XuastcError.StripeSection(stripe);
                    ReadOnlyMemory<byte> a = s.Slice(prefix);
                    primaries[i] = a;
                    err = PeekArithHeader(a.Span, out hdr);
                    if (!err.IsOk)
                        return err;
                }

                if (!hasHeader)
                {
                    levelHdr = hdr;
                    hasHeader = true;
                }
                else if (!levelHdr.SameAs(in hdr))
                {
                    return XuastcError.StripeHeaderMismatch(stripe);
                }
            }

            if (!hasHeader)
                return XuastcError.Internal("no stripes");

            uint nbx = levelHdr.NumBlocksX;
            uint nby = levelHdr.NumBlocksY;
            if (compact)
            {
                sd[0].Rows = nby;
                totalRows = nby;
            }
            if (totalRows != nby)
                return XuastcError.StripeRows();

            uint r = StripeRowGranularity(levelHdr.BlockHeight);
            for (int i = 0; i < ns - 1; i++)
            {
                if ((sd[i].Rows % r) != 0u)
                    return XuastcError.StripeRows();
            }

            XuastcError limErr = lim.Check(in levelHdr);
            if (!limErr.IsOk)
                return limErr;

            ReadOnlyMemory<byte>[] sides = Array.Empty<ReadOnlyMemory<byte>>();
            var sideOfsInt = new int[ns + 1][];
            for (int i = 0; i <= ns; i++)
                sideOfsInt[i] = numSide == 0 ? Array.Empty<int>() : new int[numSide];

            if (numSide != 0)
            {
                uint perBlock = isZstd ? MAX_FULL_ZSTD_BYTES_PER_BLOCK : MAX_HYBRID_SIDE_BYTES_PER_BLOCK;
                ulong nb = (ulong)nbx * (ulong)nby;
                if (decompress)
                {
                    XuastcError oerr = OpenSides(nb, perBlock, rawSides, zmask, zstd, out sides);
                    if (!oerr.IsOk)
                        return oerr;
                }
                else
                {
                    sides = rawSides;
                }

                for (int k = 0; k < numSide; k++)
                {
                    uint side = (uint)k;
                    bool known = decompress || ((zmask >> k) & 1u) == 0u || sideLen[k] == 0u;
                    ulong? ul = known ? (ulong)(uint)sides[k].Length : (ulong?)null;
                    if (ul.HasValue && ul.Value > MAX_SECTION_SIZE)
                        return XuastcError.StripedSideOffsets(side);

                    for (int i = 1; i < ns; i++)
                    {
                        ulong prev = sideOfs[i - 1][k];
                        ulong ofs;
                        if (varint)
                        {
                            ofs = prev + sideOfs[i][k];
                        }
                        else
                        {
                            if (!TryReadU32(span, sideOfsTableOfs + 4 * ((i - 1) * numSide + k), out uint o))
                                return XuastcError.StripedTables();
                            if (o < prev)
                                return XuastcError.StripedSideOffsets(side);
                            ofs = o;
                        }
                        if (ul.HasValue && ofs > ul.Value)
                            return XuastcError.StripedSideOffsets(side);
                        sideOfs[i][k] = ofs;
                    }
                    sideOfs[ns][k] = ul ?? 0ul;
                }

                if (!decompress)
                {
                    plan = new LevelPlan(syntax, flags, levelHdr, Array.Empty<StripePlan>(), sides, Array.Empty<int[]>(), exact: true);
                    return XuastcError.Ok;
                }

                for (int i = 0; i <= ns; i++)
                {
                    for (int k = 0; k < numSide; k++)
                    {
                        ulong v = sideOfs[i][k];
                        if (v > (ulong)int.MaxValue)
                            return XuastcError.Internal("side offset");
                        sideOfsInt[i][k] = (int)v;
                    }
                }
            }

            var stripes = new StripePlan[ns];
            for (int i = 0; i < ns; i++)
                stripes[i] = new StripePlan(primaries[i], sd[i].FirstRow, sd[i].Rows);

            plan = new LevelPlan(syntax, flags, levelHdr, stripes, sides, sideOfsInt, exact: true);
            return XuastcError.Ok;
        }

        internal static XuastcError CreatePlan(
            ReadOnlyMemory<byte> data,
            in Limits lim,
            IZstdDecompressor? zstd,
            out LevelPlan? plan)
        {
            DetOps.EnsureFpEnvironmentChecked();
            plan = null;
            if (data.IsEmpty)
                return XuastcError.Empty();

            byte syntax = data.Span[0];
            switch (syntax)
            {
                case SYNTAX_FULL_ARITH:
                {
                    ReadOnlyMemory<byte> arith = data.Slice(1);
                    XuastcError err = PeekArithHeader(arith.Span, out LevelHeader header);
                    if (!err.IsOk) return err;
                    err = lim.Check(in header);
                    if (!err.IsOk) return err;
                    plan = new LevelPlan(
                        syntax,
                        0u,
                        header,
                        new[] { new StripePlan(arith, 0u, uint.MaxValue) },
                        Array.Empty<ReadOnlyMemory<byte>>(),
                        Array.Empty<int[]>(),
                        exact: false);
                    return XuastcError.Ok;
                }
                case SYNTAX_HYBRID:
                    return PlanLegacyHybrid(data, in lim, zstd, out plan);
                case SYNTAX_FULL_ZSTD:
                    return PlanLegacyZstd(data, in lim, zstd, out plan);
                case SYNTAX_STRIPED_ARITH:
                case SYNTAX_STRIPED_HYBRID:
                case SYNTAX_STRIPED_ZSTD:
                    return PlanStriped(data, decompress: true, in lim, zstd, out plan, out _);
                default:
                    return XuastcError.InvalidSyntax(syntax);
            }
        }

        private sealed class GrowSink : IBlockSink
        {
            private readonly uint _firstRow;
            private readonly uint _nbx;
            private readonly int _total;
            public readonly List<LogAstcBlock> Blocks = new List<LogAstcBlock>();
            public readonly List<BlockMeta> Meta = new List<BlockMeta>();

            public GrowSink(uint firstRow, uint nbx, int total)
            {
                _firstRow = firstRow;
                _nbx = nbx;
                _total = total;
            }

            public XuastcError Put(uint bx, uint by, LogAstcBlock blk, BlockMeta meta)
            {
                if (by < _firstRow)
                    return XuastcError.Internal("sink row");
                ulong idxU64 = (ulong)(by - _firstRow) * (ulong)_nbx + (ulong)bx;
                if (idxU64 != (ulong)(uint)Blocks.Count || idxU64 >= (ulong)(uint)_total)
                    return XuastcError.Internal("sink order");
                try
                {
                    Blocks.Add(blk.Clone());
                    Meta.Add(meta);
                    return XuastcError.Ok;
                }
                catch (OutOfMemoryException)
                {
                    return XuastcError.OutOfMemory();
                }
            }
        }

        internal static XuastcError CollectBlocks(
            LevelPlan plan,
            in LevelDecodeParams decodeParams,
            out DecodedLevel? decoded)
        {
            decoded = null;
            LevelInfo info = plan.GetInfo();
            ulong totalU64 = (ulong)info.NumBlocksX * (ulong)info.NumBlocksY;
            if (totalU64 > (ulong)int.MaxValue)
                return XuastcError.OutOfMemory();
            int total = (int)totalU64;

            var sinks = new GrowSink[plan.Stripes.Length];
            for (int i = 0; i < plan.Stripes.Length; i++)
            {
                (uint a, uint b) = plan.GetStripeRows(i);
                int stripeTotal = (int)((ulong)(b - a) * (ulong)info.NumBlocksX);
                sinks[i] = new GrowSink(a, info.NumBlocksX, stripeTotal);
            }

            XuastcError err = PreparedLevel.RunStripes(plan, in decodeParams, sinks);
            if (!err.IsOk)
                return err;

            try
            {
                var blocks = new LogAstcBlock[total];
                var meta = new BlockMeta[total];
                int pos = 0;
                for (int i = 0; i < sinks.Length; i++)
                {
                    int cnt = sinks[i].Blocks.Count;
                    if (pos + cnt > total)
                        return XuastcError.Internal("stripes did not cover the level");
                    sinks[i].Blocks.CopyTo(blocks, pos);
                    sinks[i].Meta.CopyTo(meta, pos);
                    pos += cnt;
                }
                if (pos != total)
                    return XuastcError.Internal("stripes did not cover the level");

                decoded = new DecodedLevel(info, blocks, meta);
                return XuastcError.Ok;
            }
            catch (OutOfMemoryException)
            {
                return XuastcError.OutOfMemory();
            }
        }

        /// <summary>
        /// Diagnostic helper matching Rust <c>debug_side_stream_hashes</c> for cross-check tooling:
        /// locates hybrid/full-Zstd side sections and hashes both compressed and decompressed bytes.
        /// </summary>
        public static DebugSideHash[] DebugSideStreamHashes(ReadOnlyMemory<byte> data, IZstdDecompressor? zstd = null)
        {
            if (data.IsEmpty)
                return Array.Empty<DebugSideHash>();

            ReadOnlyMemory<byte>[] raw;
            int[] offsets;
            uint mask;
            ulong budget;

            byte syntax = data.Span[0];
            if (syntax == SYNTAX_HYBRID)
            {
                if (!LocateLegacyHybrid(data, out ReadOnlyMemory<byte> arith, out raw, out offsets).IsOk)
                    return Array.Empty<DebugSideHash>();
                if (!PeekArithHeader(arith.Span, out LevelHeader hdr).IsOk)
                    return Array.Empty<DebugSideHash>();
                mask = HYBRID_ZSTD_SIDE_MASK;
                budget = SideBudget((ulong)hdr.NumBlocksX * (ulong)hdr.NumBlocksY, MAX_HYBRID_SIDE_BYTES_PER_BLOCK);
            }
            else if (syntax == SYNTAX_FULL_ZSTD)
            {
                if (!LocateLegacyZstd(data, out ReadOnlyMemory<byte> rb, out raw, out offsets).IsOk)
                    return Array.Empty<DebugSideHash>();
                if (!PeekZstdHeader(rb.Span, out LevelHeader hdr).IsOk)
                    return Array.Empty<DebugSideHash>();
                mask = FULL_ZSTD_ZSTD_SIDE_MASK;
                budget = SideBudget((ulong)hdr.NumBlocksX * (ulong)hdr.NumBlocksY, MAX_FULL_ZSTD_BYTES_PER_BLOCK);
            }
            else if (syntax == SYNTAX_STRIPED_HYBRID || syntax == SYNTAX_STRIPED_ZSTD)
            {
                if (!PlanStriped(data, decompress: false, in Limits.None, zstd: null, out LevelPlan? p, out int[]? sideOfs).IsOk
                    || p is null || sideOfs is null)
                {
                    return Array.Empty<DebugSideHash>();
                }
                raw = p.Sides;
                offsets = sideOfs;
                bool isHybrid = p.Syntax == SYNTAX_STRIPED_HYBRID;
                mask = isHybrid ? HYBRID_ZSTD_SIDE_MASK : FULL_ZSTD_ZSTD_SIDE_MASK;
                budget = SideBudget(
                    (ulong)p.Header.NumBlocksX * (ulong)p.Header.NumBlocksY,
                    isHybrid ? MAX_HYBRID_SIDE_BYTES_PER_BLOCK : MAX_FULL_ZSTD_BYTES_PER_BLOCK);
            }
            else
            {
                return Array.Empty<DebugSideHash>();
            }

            var result = new DebugSideHash[raw.Length];
            for (int k = 0; k < raw.Length; k++)
            {
                bool isZstdSide = ((mask >> k) & 1u) != 0u;
                ReadOnlySpan<byte> s = raw[k].Span;
                ulong compHash = Fnv1a64(s);
                ulong decHash;
                ZstdError zerr = ZstdError.Ok;
                if (isZstdSide)
                {
                    if (zstd is null)
                    {
                        decHash = ulong.MaxValue;
                        zerr = ZstdError.MissingProvider();
                    }
                    else
                    {
                        ulong capU64 = budget < MAX_ZSTD_SECTION_OUTPUT ? budget : MAX_ZSTD_SECTION_OUTPUT;
                        int cap = capU64 > (ulong)int.MaxValue ? int.MaxValue : (int)capU64;
                        if (SafeTryDecompress(zstd, s, cap, out byte[] decBytes, out zerr))
                        {
                            ulong produced = (ulong)(uint)decBytes.Length;
                            if (produced > budget)
                            {
                                decHash = ulong.MaxValue;
                                zerr = ZstdError.OutputTooLarge(cap);
                            }
                            else
                            {
                                budget -= produced;
                                decHash = Fnv1a64(decBytes);
                            }
                        }
                        else
                        {
                            decHash = ulong.MaxValue;
                        }
                    }
                }
                else
                {
                    decHash = compHash;
                }
                result[k] = new DebugSideHash(isZstdSide, compHash, decHash, zerr, offsets[k], s.Length);
            }
            return result;
        }

        private static ulong Fnv1a64(ReadOnlySpan<byte> bytes)
        {
            unchecked
            {
                ulong h = 0xCBF2_9CE4_8422_2325ul;
                for (int i = 0; i < bytes.Length; i++)
                    h = (h ^ bytes[i]) * 0x0000_0100_0000_01B3ul;
                return h;
            }
        }
    }
}
