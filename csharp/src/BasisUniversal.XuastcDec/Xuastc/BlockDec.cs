// BlockDec.cs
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

// C++: transcoder/basisu_transcoder.cpp (xuastc_ldr_decode_arith_rows,
//      xuastc_ldr_decode_full_zstd_rows, decode_values)
// Rust: rust/xuastc-dec/src/xuastc/block_dec.rs

using System;
using System.Collections.Generic;
using System.Runtime.CompilerServices;
using System.Threading;
using BasisUniversal.AstcHelpers;
using BasisUniversal.Bc7f;
using BasisUniversal.Bc7fAstc;

namespace BasisUniversal.XuastcDec.Xuastc
{
    /// <summary>
    /// The level header every arith section and every full Zstd <c>raw_bits</c> section starts with.
    /// C++: <c>astc_ldr_t::xuastc_ldr_arith_level_header</c> (basisu_transcoder.cpp) | Rust: <c>LevelHeader</c>
    /// </summary>
    public readonly struct LevelHeader : IEquatable<LevelHeader>
    {
        /// <summary>Block size index (<see cref="AstcTables.G_ASTC_BLOCK_SIZES"/> order).</summary>
        public readonly uint BlockSizeIndex;
        /// <summary>Block width.</summary>
        public readonly uint BlockWidth;
        /// <summary>Block height.</summary>
        public readonly uint BlockHeight;
        /// <summary>The ASTC decode profile: sRGB8 (<c>true</c>) or LDR8. The RGBA8 output uses this, not the KTX2 DFD.</summary>
        public readonly bool SrgbDecodeProfile;
        /// <summary>Image width in texels (<c>1..=65535</c>).</summary>
        public readonly uint Width;
        /// <summary>Image height in texels (<c>1..=65535</c>).</summary>
        public readonly uint Height;
        /// <summary>The stream codes alpha.</summary>
        public readonly bool HasAlpha;
        /// <summary>DCT weight coding is enabled.</summary>
        public readonly bool UseDct;
        /// <summary>The 8-bit DCT quality field (0 when DCT is off).</summary>
        public readonly uint IntQ;
        /// <summary><c>IntQ / 2.0f</c> (binary32 <see cref="float"/>).</summary>
        public readonly float DctQ;

        /// <summary>Constructs a <see cref="LevelHeader"/>.</summary>
        public LevelHeader(
            uint blockSizeIndex,
            uint blockWidth,
            uint blockHeight,
            bool srgbDecodeProfile,
            uint width,
            uint height,
            bool hasAlpha,
            bool useDct,
            uint intQ,
            float dctQ)
        {
            BlockSizeIndex = blockSizeIndex;
            BlockWidth = blockWidth;
            BlockHeight = blockHeight;
            SrgbDecodeProfile = srgbDecodeProfile;
            Width = width;
            Height = height;
            HasAlpha = hasAlpha;
            UseDct = useDct;
            IntQ = intQ;
            DctQ = dctQ;
        }

        /// <summary><c>ceil(Width / BlockWidth)</c>.</summary>
        public uint NumBlocksX => DivCeil(Width, BlockWidth > 1u ? BlockWidth : 1u);

        /// <summary><c>ceil(Height / BlockHeight)</c>.</summary>
        public uint NumBlocksY => DivCeil(Height, BlockHeight > 1u ? BlockHeight : 1u);

        /// <summary>
        /// The fields the striped validator compares between stripes (basisu_transcoder.cpp): everything except the derived <see cref="DctQ"/>.
        /// </summary>
        public bool SameAs(in LevelHeader other) =>
            BlockSizeIndex == other.BlockSizeIndex
            && SrgbDecodeProfile == other.SrgbDecodeProfile
            && Width == other.Width
            && Height == other.Height
            && HasAlpha == other.HasAlpha
            && UseDct == other.UseDct
            && IntQ == other.IntQ;

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        internal static uint DivCeil(uint a, uint b)
        {
            if (a == 0u)
                return 0u;
            return (uint)(((ulong)a + (ulong)b - 1ul) / (ulong)b);
        }

        /// <inheritdoc />
        public bool Equals(LevelHeader other) =>
            SameAs(in other)
            && BlockWidth == other.BlockWidth
            && BlockHeight == other.BlockHeight
            && DctQ.Equals(other.DctQ);

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is LevelHeader other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode()
        {
            var hc = new HashCode();
            hc.Add(BlockSizeIndex);
            hc.Add(BlockWidth);
            hc.Add(BlockHeight);
            hc.Add(SrgbDecodeProfile);
            hc.Add(Width);
            hc.Add(Height);
            hc.Add(HasAlpha);
            hc.Add(UseDct);
            hc.Add(IntQ);
            hc.Add(DctQ);
            return hc.ToHashCode();
        }

        /// <summary>Value equality.</summary>
        public static bool operator ==(LevelHeader left, LevelHeader right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(LevelHeader left, LevelHeader right) => !left.Equals(right);
    }

    /// <summary>
    /// How a block was coded (the stream command that produced it).
    /// Rust: <c>xuastc::BlockCoding</c>
    /// </summary>
    public enum BlockCoding : byte
    {
        /// <summary>A solid colour (LDR void extent) block.</summary>
        Solid = 0,
        /// <summary>A new configuration or a configuration reused from a neighbour, with its own endpoints and weights.</summary>
        Raw = 1,
        /// <summary>Configuration, partition and endpoints copied from the left block; own weights.</summary>
        ReuseLeft = 2,
        /// <summary>Configuration, partition and endpoints copied from the upper block; own weights.</summary>
        ReuseUp = 3,
        /// <summary>Configuration, partition and endpoints copied from the upper left block; own weights.</summary>
        ReuseDiag = 4,
        /// <summary>A copy of the left (or, in column 0, the upper) block, as part of a run.</summary>
        Run = 5,
    }

    /// <summary>
    /// Side information about one decoded block (not part of the logical block).
    /// Rust: <c>xuastc::BlockMeta</c>
    /// </summary>
    public readonly struct BlockMeta : IEquatable<BlockMeta>
    {
        /// <summary>How the block was coded.</summary>
        public readonly BlockCoding Coding;
        /// <summary>Its weights came from the DCT path (for a run copy: the copied block's).</summary>
        public readonly bool Dct;

        /// <summary>Constructs a <see cref="BlockMeta"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public BlockMeta(BlockCoding coding, bool dct)
        {
            Coding = coding;
            Dct = dct;
        }

        /// <inheritdoc />
        public bool Equals(BlockMeta other) => Coding == other.Coding && Dct == other.Dct;

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is BlockMeta other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode() => HashCode.Combine(Coding, Dct);

        /// <summary>Value equality.</summary>
        public static bool operator ==(BlockMeta left, BlockMeta right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(BlockMeta left, BlockMeta right) => !left.Equals(right);
    }

    /// <summary>
    /// Receives the decoded blocks of one stripe, in raster order.
    /// <para>
    /// Note: <paramref name="blk"/> is reused across calls by the decoder. Implementations that need to store
    /// the block past <see cref="Put"/> must call <see cref="LogAstcBlock.Clone"/> or <see cref="LogAstcBlock.CopyFrom"/>.
    /// </para>
    /// Rust: <c>xuastc::BlockSink</c>
    /// </summary>
    public interface IBlockSink
    {
        /// <summary>
        /// One decoded block at block coordinates <c>(bx, by)</c> of the level.
        /// Return <see cref="XuastcError.Ok"/> to continue, or any error to stop the decode.
        /// </summary>
        XuastcError Put(uint bx, uint by, LogAstcBlock blk, BlockMeta meta);
    }

    /// <summary>
    /// Shared cancellation flag for cooperative multi-stripe early abort.
    /// </summary>
    internal sealed class StopFlag
    {
        private int _stopped;

        public bool IsStopped
        {
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            get => Volatile.Read(ref _stopped) != 0;
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public void Stop() => Volatile.Write(ref _stopped, 1);
    }

    /// <summary>
    /// Per-stripe arguments of a row decoder call.
    /// C++: <c>astc_ldr_t::xuastc_ldr_row_decode_args</c> (basisu_transcoder.cpp) | Rust: <c>RowArgs</c>
    /// </summary>
    internal readonly struct RowArgs
    {
        public readonly uint FirstRow;
        public readonly uint NumRows;
        public readonly uint StripeIndex;
        public readonly bool Primed;
        public readonly bool ExactSideSpans;
        public readonly StopFlag? Stop;

        public RowArgs(
            uint firstRow,
            uint numRows,
            uint stripeIndex,
            bool primed,
            bool exactSideSpans,
            StopFlag? stop)
        {
            FirstRow = firstRow;
            NumRows = numRows;
            StripeIndex = stripeIndex;
            Primed = primed;
            ExactSideSpans = exactSideSpans;
            Stop = stop;
        }
    }

    /// <summary>
    /// XUASTC LDR row decoder cores (full arith, hybrid, and full Zstd).
    /// C++: <c>xuastc_ldr_decode_arith_rows</c> &amp; <c>xuastc_ldr_decode_full_zstd_rows</c> | Rust: <c>xuastc::block_dec</c>
    /// </summary>
    public static class BlockDec
    {
        /// <summary><c>ARITH_HEADER_MARKER</c> / <c>FULL_ZSTD_HEADER_MARKER</c> (basisu_transcoder_internal.h): the 5-bit level header marker.</summary>
        public const uint HEADER_MARKER = 1u;
        /// <summary><c>FINAL_SYNC_MARKER</c> (basisu_transcoder_internal.h): the 8-bit marker after the last block.</summary>
        public const uint FINAL_SYNC_MARKER = 0xAFu;
        /// <summary>The hybrid profile's side streams (C++ <c>xuastc_ldr_hybrid_side</c>, basisu_transcoder.cpp), in section order.</summary>
        public const int HYBRID_NUM_SIDE = 9;
        /// <summary>The full Zstd profile's side streams (C++ <c>xuastc_ldr_full_zstd_side</c>, basisu_transcoder.cpp), in section order.</summary>
        public const int FULL_ZSTD_NUM_SIDE = 19;

        private const uint DCT_RUN_LEN_EOB = 64u;
        private const uint DCT_MEAN_LEVELS1 = 33u;
        private const uint MAX_CONFIG_REUSE_NEIGHBORS = 3u;
        private const ushort SUBMODE_MODEL_UNUSED = 0xFFFF;

        // Hybrid side indices (C++ cHybridSide*)
        private const int HS_MEAN0 = 0;
        private const int HS_MEAN1 = 1;
        private const int HS_RUN = 2;
        private const int HS_COEFF = 3;
        private const int HS_SIGN = 4;
        private const int HS_W2 = 5;
        private const int HS_W3 = 6;
        private const int HS_W4 = 7;
        private const int HS_W8 = 8;

        // Full Zstd side indices (C++ cZstdSide*)
        private const int ZS_MODE = 0;
        private const int ZS_SOLID = 1;
        private const int ZS_REUSE = 2;
        private const int ZS_USE_BC = 3;
        private const int ZS_EP3 = 4;
        private const int ZS_EP4 = 5;
        private const int ZS_EP5 = 6;
        private const int ZS_EP6 = 7;
        private const int ZS_EP7 = 8;
        private const int ZS_EP8 = 9;
        private const int ZS_MEAN0 = 10;
        private const int ZS_MEAN1 = 11;
        private const int ZS_RUN = 12;
        private const int ZS_COEFF = 13;
        private const int ZS_SIGN = 14;
        private const int ZS_W2 = 15;
        private const int ZS_W3 = 16;
        private const int ZS_W4 = 17;
        private const int ZS_W8 = 18;

        // Full Zstd mode byte flags (basisu_transcoder_internal.h)
        private const uint MB_IS_BASE_OFS = 1u << 3;
        private const uint MB_PART_HASH_HIT = 1u << 4;
        private const uint MB_DPCM_ENDPOINTS = 1u << 5;
        private const uint MB_TM_HASH_HIT = 1u << 6;
        private const uint MB_USE_DCT = 1u << 7;

        /// <summary>Error sentinel used to stop a stripe because another one failed (the driver discards it).</summary>
        internal static readonly XuastcError Stopped = XuastcError.Internal("stripe stopped: another stripe failed");

        private static readonly Lazy<GridWeightDct?>[] s_gridDcts = CreateGridDctTables();

        private static Lazy<GridWeightDct?>[] CreateGridDctTables()
        {
            var arr = new Lazy<GridWeightDct?>[AstcConstants.NUM_ASTC_BLOCK_SIZES];
            for (uint i = 0u; i < AstcConstants.NUM_ASTC_BLOCK_SIZES; i++)
            {
                uint captured = i;
                arr[i] = new Lazy<GridWeightDct?>(() =>
                {
                    var bs = AstcTables.G_ASTC_BLOCK_SIZES[(int)captured];
                    uint bw = bs.Width;
                    uint bh = bs.Height;
                    return GridWeightDct.TryCreate(bw, bh, out GridWeightDct? gd) == DctError.None ? gd : null;
                }, LazyThreadSafetyMode.ExecutionAndPublication);
            }
            return arr;
        }

        private static XuastcError TryGetGridDct(uint blockSizeIndex, out GridWeightDct? gd)
        {
            if (blockSizeIndex >= (uint)s_gridDcts.Length)
            {
                gd = null;
                return XuastcError.Internal("block size index");
            }
            gd = s_gridDcts[blockSizeIndex].Value;
            return gd is not null ? XuastcError.Ok : XuastcError.Internal("DCT tables");
        }

        /// <summary>
        /// <c>(a + b) % levels</c> with 32-bit wrapping addition.
        /// C++: <c>dpcm_wrap_add</c> (basisu_transcoder.cpp) | Rust: <c>block_dec::dpcm_wrap_add</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        internal static uint DpcmWrapAdd(uint a, uint b, uint levels)
        {
            unchecked
            {
                uint denom = levels > 1u ? levels : 1u;
                return (a + b) % denom;
            }
        }

        private static XuastcError FinishHeader(
            uint blockSizeIndex,
            bool srgb,
            uint width,
            uint height,
            bool hasAlpha,
            bool useDct,
            uint intQ,
            out LevelHeader header)
        {
            if (blockSizeIndex >= AstcConstants.NUM_ASTC_BLOCK_SIZES)
            {
                header = default;
                return XuastcError.InvalidBlockSizeIndex(blockSizeIndex);
            }
            var bs = AstcTables.G_ASTC_BLOCK_SIZES[(int)blockSizeIndex];
            uint bw = bs.Width;
            uint bh = bs.Height;
            float dctQ = (float)((float)intQ / 2.0f);
            if (useDct && (dctQ <= 0.0f || dctQ > 100.0f))
            {
                header = default;
                return XuastcError.InvalidDctQuality(intQ);
            }
            header = new LevelHeader(blockSizeIndex, bw, bh, srgb, width, height, hasAlpha, useDct, intQ, dctQ);
            return XuastcError.Ok;
        }

        /// <summary>
        /// Reads and validates the level header from a fresh range decoder.
        /// C++: <c>xuastc_ldr_decode_arith_level_header</c> (basisu_transcoder.cpp) | Rust: <c>decode_arith_level_header</c>
        /// </summary>
        internal static XuastcError DecodeArithLevelHeader(ref ArithDecoder dec, out LevelHeader header)
        {
            header = default;
            uint marker = dec.GetBits(5u);
            if (marker != HEADER_MARKER)
                return XuastcError.BadHeaderMarker(marker);
            uint bsi = dec.GetBits(4u);
            if (bsi >= AstcConstants.NUM_ASTC_BLOCK_SIZES)
                return XuastcError.InvalidBlockSizeIndex(bsi);
            bool srgb = dec.GetBit() != 0u;
            uint width = dec.GetBits(16u);
            uint height = dec.GetBits(16u);
            if (width < 1u || height < 1u)
                return XuastcError.InvalidDimensions(width, height);
            bool hasAlpha = dec.GetBit() != 0u;
            bool useDct = dec.GetBits(1u) != 0u;
            uint intQ = useDct ? dec.GetBits(8u) : 0u;
            return FinishHeader(bsi, srgb, width, height, hasAlpha, useDct, intQ, out header);
        }

        /// <summary>
        /// Reads and validates the level header at the start of a full Zstd <c>raw_bits</c> section.
        /// C++: <c>xuastc_ldr_decode_full_zstd_level_header</c> | Rust: <c>decode_full_zstd_level_header</c>
        /// </summary>
        internal static XuastcError DecodeFullZstdLevelHeader(ref BitwiseDecoder rb, out LevelHeader header)
        {
            header = default;
            uint marker = rb.GetBits(5u);
            if (marker != HEADER_MARKER)
                return XuastcError.BadHeaderMarker(marker);
            uint bsi = rb.GetBits(4u);
            if (bsi >= AstcConstants.NUM_ASTC_BLOCK_SIZES)
                return XuastcError.InvalidBlockSizeIndex(bsi);
            bool srgb = rb.GetBits(1u) != 0u;
            uint width = rb.GetBits(16u);
            uint height = rb.GetBits(16u);
            if (width < 1u || height < 1u)
                return XuastcError.InvalidDimensions(width, height);
            bool hasAlpha = rb.GetBits(1u) != 0u;
            bool useDct = rb.GetBits(1u) != 0u;
            uint intQ = useDct ? rb.GetBits(8u) : 0u;
            return FinishHeader(bsi, srgb, width, height, hasAlpha, useDct, intQ, out header);
        }

        // ---------------------------------------------------------------------
        // Ring buffers & per-block coding state

        private struct BlockSlot
        {
            public LogAstcBlock Blk;
            public bool Dct;
        }

        private sealed class BlockRing8
        {
            private readonly int _nbx;
            private readonly BlockSlot[] _slots;

            private BlockRing8(int nbx, BlockSlot[] slots)
            {
                _nbx = nbx;
                _slots = slots;
            }

            public static XuastcError TryCreate(uint nbxU32, out BlockRing8? ring)
            {
                ring = null;
                ulong countU64 = (ulong)nbxU32 * 8ul;
                if (countU64 > (ulong)int.MaxValue)
                    return XuastcError.OutOfMemory();
                int count = (int)countU64;
                try
                {
                    var slots = new BlockSlot[count];
                    for (int i = 0; i < count; i++)
                        slots[i].Blk = new LogAstcBlock();
                    ring = new BlockRing8((int)nbxU32, slots);
                    return XuastcError.Ok;
                }
                catch (OutOfMemoryException)
                {
                    return XuastcError.OutOfMemory();
                }
            }

            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            private int Idx(uint x, uint y) => (int)((y & 7u) * (uint)_nbx + x);

            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            public ref BlockSlot GetRef(uint x, uint y) => ref _slots[Idx(x, y)];

            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            public void Set(uint x, uint y, LogAstcBlock blk, bool dct)
            {
                ref BlockSlot slot = ref _slots[Idx(x, y)];
                slot.Blk.CopyFrom(blk);
                slot.Dct = dct;
            }
        }

        private sealed class ValueRing2<T> where T : struct
        {
            private readonly int _nbx;
            private readonly T[] _slots;

            private ValueRing2(int nbx, T[] slots)
            {
                _nbx = nbx;
                _slots = slots;
            }

            public static XuastcError TryCreate(uint nbxU32, out ValueRing2<T>? ring)
            {
                ring = null;
                ulong countU64 = (ulong)nbxU32 * 2ul;
                if (countU64 > (ulong)int.MaxValue)
                    return XuastcError.OutOfMemory();
                try
                {
                    var slots = new T[(int)countU64];
                    ring = new ValueRing2<T>((int)nbxU32, slots);
                    return XuastcError.Ok;
                }
                catch (OutOfMemoryException)
                {
                    return XuastcError.OutOfMemory();
                }
            }

            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            public T Get(uint x, uint y) => _slots[(int)((y & 1u) * (uint)_nbx + x)];

            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            public void Set(uint x, uint y, in T value) => _slots[(int)((y & 1u) * (uint)_nbx + x)] = value;
        }

        private struct PrevBlockState
        {
            public bool WasSolidColor;
            public bool UsedWeightDct;
            public bool FirstEndpointUsesBc;
            public bool ReusedFullCfg;
            public bool UsedPartHash;
            public int TmIndex;
            public uint BaseCemIndex;
            public uint SubsetIndex;
            public uint CcsIndex;
            public uint GridSize;
            public uint GridAniso;
        }

        // ---------------------------------------------------------------------
        // Shared block-decoding helpers

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static float SqDiff(byte a, byte b)
        {
            float d = (float)((float)b - (float)a);
            return (float)(d * d);
        }

        /// <summary>
        /// DCT span length of a plane in exact binary32 <see cref="float"/> order (no FMA, <see cref="MathF.Sqrt"/>).
        /// C++: <c>grid_weight_dct::get_max_span_len</c> (basisu_transcoder.cpp) | Rust: <c>get_max_span_len</c>
        /// </summary>
        private static bool TryGetMaxSpanLen(LogAstcBlock blk, uint plane, out float spanLen)
        {
            spanLen = 0.0f;
            uint cem = blk.ColorEndpointModes[0];
            uint range = blk.EndpointIseRange;
            if (blk.DualPlane)
            {
                if (!XuastcEndpoints.DecodeEndpoints(cem, blk.Endpoints, range, out ColorRgba l, out ColorRgba h))
                    return false;
                int ccs = blk.ColorComponentSelector;
                float s = 0.0f;
                bool wantCcs = plane == 1u;
                if (wantCcs == (0 == ccs)) s = (float)(s + SqDiff(l.R, h.R));
                if (wantCcs == (1 == ccs)) s = (float)(s + SqDiff(l.G, h.G));
                if (wantCcs == (2 == ccs)) s = (float)(s + SqDiff(l.B, h.B));
                if (wantCcs == (3 == ccs)) s = (float)(s + SqDiff(l.A, h.A));
                spanLen = (float)MathF.Sqrt(s);
                return true;
            }
            else
            {
                int nv = (int)AstcConstants.GetNumCemValues(cem);
                float span = 0.0f;
                int numParts = blk.NumPartitions;
                for (int i = 0; i < numParts; i++)
                {
                    int ofs = nv * i;
                    if (ofs > blk.Endpoints.Length)
                        return false;
                    if (!XuastcEndpoints.DecodeEndpoints(cem, blk.Endpoints.AsSpan(ofs), range, out ColorRgba l, out ColorRgba h))
                        return false;
                    float sum = (float)(((float)(((float)(SqDiff(l.R, h.R) + SqDiff(l.G, h.G))) + SqDiff(l.B, h.B))) + SqDiff(l.A, h.A));
                    float part = (float)MathF.Sqrt(sum);
                    if (part > span)
                        span = part;
                }
                spanLen = span;
                return true;
            }
        }

        private static XuastcError DecodeDctPlane(
            GridWeightDct gd,
            float q,
            LogAstcBlock blk,
            uint plane,
            uint dcSym,
            ReadOnlySpan<DctCoeff> coeffs,
            uint bx,
            uint by)
        {
            if (!TryGetMaxSpanLen(blk, plane, out float spanLen))
                return XuastcError.EndpointPrediction(bx, by);

            var planeParams = new DctPlaneParams
            {
                GridWidth = blk.GridWidth,
                GridHeight = blk.GridHeight,
                DualPlane = blk.DualPlane,
                PlaneIndex = plane,
                WeightIseRange = blk.WeightIseRange,
                SpanLen = spanLen,
            };
            var syms = new DctSyms(dcSym, coeffs);
            DctError derr = gd.DecodeBlockWeights(q, in planeParams, in syms, blk.Weights);
            if (derr != DctError.None)
                return XuastcError.Dct(bx, by, derr);

            DequantTable? tab = AstcTables.G_DEQUANT_TABLES.GetWeightTab(blk.WeightIseRange);
            if (tab is null)
                return XuastcError.Internal("weight range");
            ReadOnlySpan<byte> valToIse = tab.ValToIse;
            int planes = blk.DualPlane ? 2 : 1;
            int total = blk.GridWidth * blk.GridHeight;
            int planeInt = (int)plane;
            for (int i = 0; i < total; i++)
            {
                int idx = planeInt + i * planes;
                if ((uint)idx < (uint)blk.Weights.Length)
                {
                    byte wv = blk.Weights[idx];
                    if (wv >= valToIse.Length)
                        return XuastcError.Internal("weight value");
                    blk.Weights[idx] = valToIse[wv];
                }
            }
            return XuastcError.Ok;
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static void ApplyTrialMode(LogAstcBlock blk, in TrialMode tm, uint actualCem)
        {
            int parts = tm.NumParts < AstcConstants.MAX_PARTITIONS ? (int)tm.NumParts : (int)AstcConstants.MAX_PARTITIONS;
            byte cemByte = unchecked((byte)actualCem);
            for (int p = 0; p < parts; p++)
                blk.ColorEndpointModes[p] = cemByte;
            blk.NumPartitions = unchecked((byte)tm.NumParts);
            blk.DualPlane = tm.CcsIndex >= 0;
            if (blk.DualPlane)
                blk.ColorComponentSelector = unchecked((byte)tm.CcsIndex);
            blk.WeightIseRange = unchecked((byte)tm.WeightIseRange);
            blk.EndpointIseRange = unchecked((byte)tm.EndpointIseRange);
            blk.GridWidth = unchecked((byte)tm.GridWidth);
            blk.GridHeight = unchecked((byte)tm.GridHeight);
        }

        private static XuastcError CopyCfgFrom(LogAstcBlock blk, LogAstcBlock cfg, out uint actualCem)
        {
            byte cem0 = cfg.ColorEndpointModes[0];
            actualCem = cem0;
            int parts = cfg.NumPartitions < AstcConstants.MAX_PARTITIONS ? cfg.NumPartitions : (int)AstcConstants.MAX_PARTITIONS;
            for (int p = 0; p < parts; p++)
                blk.ColorEndpointModes[p] = cem0;
            blk.DualPlane = cfg.DualPlane;
            blk.ColorComponentSelector = cfg.ColorComponentSelector;
            blk.NumPartitions = cfg.NumPartitions;
            blk.PartitionId = cfg.PartitionId;
            blk.EndpointIseRange = cfg.EndpointIseRange;
            blk.WeightIseRange = cfg.WeightIseRange;
            blk.GridWidth = cfg.GridWidth;
            blk.GridHeight = cfg.GridHeight;
            int n = (int)AstcConstants.GetNumCemValues(actualCem) * cfg.NumPartitions;
            if (n > blk.Endpoints.Length || n > cfg.Endpoints.Length)
                return XuastcError.Internal("endpoint count");
            Buffer.BlockCopy(cfg.Endpoints, 0, blk.Endpoints, 0, n);
            return XuastcError.Ok;
        }

        private static bool TrySolidPredictor(LogAstcBlock? pred, out uint p0, out uint p1, out uint p2, out uint p3)
        {
            if (pred is null)
            {
                p0 = p1 = p2 = p3 = 0u;
                return true;
            }
            if (pred.SolidColorFlagLdr)
            {
                p0 = (uint)(pred.SolidColor[0] >> 8);
                p1 = (uint)(pred.SolidColor[1] >> 8);
                p2 = (uint)(pred.SolidColor[2] >> 8);
                p3 = (uint)(pred.SolidColor[3] >> 8);
                return true;
            }
            if (!XuastcEndpoints.DecodeEndpoints(pred.ColorEndpointModes[0], pred.Endpoints, pred.EndpointIseRange, out ColorRgba l, out ColorRgba h))
            {
                p0 = p1 = p2 = p3 = 0u;
                return false;
            }
            p0 = ((uint)l.R + (uint)h.R + 1u) >> 1;
            p1 = ((uint)l.G + (uint)h.G + 1u) >> 1;
            p2 = ((uint)l.B + (uint)h.B + 1u) >> 1;
            p3 = ((uint)l.A + (uint)h.A + 1u) >> 1;
            return true;
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static void SetSolid(
            LogAstcBlock blk,
            uint p0,
            uint p1,
            uint p2,
            uint p3,
            uint dr,
            uint dg,
            uint db,
            bool hasAlpha,
            uint da)
        {
            blk.Clear();
            blk.SolidColorFlagLdr = true;
            unchecked
            {
                uint r = (p0 + dr) & 0xFFu;
                uint g = (p1 + dg) & 0xFFu;
                uint b = (p2 + db) & 0xFFu;
                uint a = hasAlpha ? ((p3 + da) & 0xFFu) : 255u;
                blk.SolidColor[0] = (ushort)(r | (r << 8));
                blk.SolidColor[1] = (ushort)(g | (g << 8));
                blk.SolidColor[2] = (ushort)(b | (b << 8));
                blk.SolidColor[3] = (ushort)(a | (a << 8));
            }
        }

        private static XuastcError PredictEndpoints(
            LogAstcBlock pred,
            LogAstcBlock blk,
            ReadOnlySpan<bool> useBc,
            Span<byte> predictedOut,
            uint bx,
            uint by)
        {
            int numParts = blk.NumPartitions;
            uint prevCem = pred.ColorEndpointModes[0];
            uint prevRange = pred.EndpointIseRange;
            uint dstCem = blk.ColorEndpointModes[0];
            uint dstRange = blk.EndpointIseRange;
            for (int p = 0; p < numParts; p++)
            {
                bool bc = p < useBc.Length && useBc[p];
                if (!XuastcEndpoints.ConvertEndpointsAcrossCems(
                    prevCem,
                    prevRange,
                    pred.Endpoints,
                    dstCem,
                    dstRange,
                    predictedOut.Slice(p * 8, 8),
                    alwaysRepack: false,
                    useBc: bc,
                    autoDisableBcIfClamped: false))
                {
                    return XuastcError.EndpointPrediction(bx, by);
                }
            }
            return XuastcError.Ok;
        }

        /// <summary>
        /// Decodes <paramref name="total"/> raw endpoint values in XUASTC's own BISE layout.
        /// C++: <c>astc_6x6_hdr::decode_values</c> (basisu_transcoder.cpp) | Rust: <c>block_dec::decode_values</c>
        /// </summary>
        internal static XuastcError DecodeValues(ref BitwiseDecoder rb, int total, uint range, Span<byte> output)
        {
            if (range >= (uint)AstcTables.G_ISE_RANGE_TABLE.Length)
                return XuastcError.Internal("range");

            var row = AstcTables.G_ISE_RANGE_TABLE[(int)range];
            uint bits = unchecked((uint)row.Bits);
            bool trits = row.Trits != 0;
            bool quints = row.Quints != 0;

            int bundle;
            uint mul;
            if (trits)
            {
                bundle = 5;
                mul = 3u;
            }
            else if (quints)
            {
                bundle = 3;
                mul = 5u;
            }
            else
            {
                bundle = 0;
                mul = 0u;
            }

            Span<uint> tq = stackalloc uint[32];
            int totalTqs = bundle != 0 ? (total + bundle - 1) / bundle : 0;
            if (totalTqs > tq.Length)
                return XuastcError.Internal("tq count");

            for (int i = 0; i < totalTqs; i++)
            {
                uint nbits = trits ? 8u : 7u;
                if (i == totalTqs - 1)
                {
                    int rem = total - (totalTqs - 1) * bundle;
                    if (trits)
                    {
                        nbits = rem switch
                        {
                            1 => 2u,
                            2 => 4u,
                            3 => 5u,
                            4 => 7u,
                            _ => nbits,
                        };
                    }
                    else
                    {
                        nbits = rem switch
                        {
                            1 => 3u,
                            2 => 5u,
                            _ => nbits,
                        };
                    }
                }
                tq[i] = rb.GetBits(nbits);
            }

            uint accum = 0u;
            int left = 0;
            int next = 0;
            for (int i = 0; i < total; i++)
            {
                uint value = rb.GetBits(bits);
                if (totalTqs != 0)
                {
                    if (left == 0)
                    {
                        if (next >= tq.Length)
                            return XuastcError.Internal("tq index");
                        accum = tq[next++];
                        left = bundle;
                    }
                    uint v = accum % mul;
                    accum /= mul;
                    left--;
                    value |= unchecked(v << (int)bits);
                }
                output[i] = unchecked((byte)value);
            }
            return XuastcError.Ok;
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static (int Side, uint Width) HybridWeightSide(uint levels)
        {
            if (levels <= 4u) return (HS_W2, 2u);
            if (levels <= 8u) return (HS_W3, 4u);
            if (levels <= 16u) return (HS_W4, 4u);
            return (HS_W8, 8u);
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static uint SGet(ref SimplifiedBitwiseDecoder d, uint width) =>
            width == 8u ? d.GetBits8() : d.GetBits(width);

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static int Ctx2(bool hasLeft, in PrevBlockState left, bool hasUp, in PrevBlockState up, Func<PrevBlockState, bool> pred)
        {
            int l = (!hasLeft || pred(left)) ? 1 : 0;
            int u = (!hasUp || pred(up)) ? 1 : 0;
            return l | (u << 1);
        }

        // ---------------------------------------------------------------------
        // Arith models for one stripe

        private sealed class ArithModels
        {
            public ArithDataModel Mode = null!;
            public ArithDataModel[] Solid = null!;
            public ArithDataModel[] RawEndpoint = null!;
            public ArithDataModel[] DpcmEndpoint = null!;
            public ArithBitModel IsBaseOfs;
            public ArithBitModel[] UseDct = null!;
            public ArithBitModel UseDpcmEndpoints;
            public ArithDataModel[] Cem = null!;
            public ArithDataModel[] Subset = null!;
            public ArithDataModel[] Ccs = null!;
            public ArithDataModel[] GridSize = null!;
            public ArithDataModel[] GridAniso = null!;
            public ArithDataModel DctRunLen = null!;
            public ArithDataModel DctCoeffMag = null!;
            public ArithDataModel[] WeightMean = null!;
            public ArithDataModel[] RawWeight = null!;
            public ArithBitModel[] EndpointsUseBc = null!;
            public ArithDataModel EndpointReuseDelta = null!;
            public ArithDataModel[] ConfigReuse = null!;
            public ArithGammaContexts RunLen = null!;
            public ArithBitModel[] UsePartHash = null!;
            public ArithDataModel Part2HashIndex = null!;
            public ArithDataModel Part3HashIndex = null!;
            public ushort[] SubmodeIndex = null!;
            public List<ArithDataModel> Submode = null!;

            private static bool TryNewModel(uint numSyms, bool fasterUpdate, out ArithDataModel model) =>
                ArithDataModel.TryCreate(numSyms, fasterUpdate, out model) == ArithError.None;

            private static bool TryNewArray(int count, Func<int, uint> syms, out ArithDataModel[] arr)
            {
                arr = new ArithDataModel[count];
                for (int i = 0; i < count; i++)
                {
                    if (!TryNewModel(syms(i), false, out arr[i]))
                        return false;
                }
                return true;
            }

            public static XuastcError TryCreate(bool hybrid, bool primed, out ArithModels? result)
            {
                result = null;
                try
                {
                    var s = new ArithModels();
                    if (!TryNewModel(6u, false, out s.Mode)) return XuastcError.Internal("model init");
                    s.Solid = new ArithDataModel[4];
                    for (int i = 0; i < 4; i++)
                    {
                        if (!TryNewModel(256u, true, out s.Solid[i]))
                            return XuastcError.Internal("model init");
                    }

                    if (!TryNewArray(
                        (int)AstcConstants.TOTAL_ENDPOINT_ISE_RANGES,
                        i => AstcConstants.GetIseLevels(AstcConstants.FIRST_VALID_ENDPOINT_ISE_RANGE + (uint)i) ?? 0u,
                        out s.RawEndpoint))
                        return XuastcError.Internal("model init");

                    if (!TryNewArray(
                        (int)AstcConstants.TOTAL_ENDPOINT_ISE_RANGES,
                        i => AstcConstants.GetIseLevels(AstcConstants.FIRST_VALID_ENDPOINT_ISE_RANGE + (uint)i) ?? 0u,
                        out s.DpcmEndpoint))
                        return XuastcError.Internal("model init");

                    s.IsBaseOfs = ArithBitModel.Create();
                    s.UseDct = ArithBitModel.CreateArray(4);
                    s.UseDpcmEndpoints = ArithBitModel.Create();

                    if (!TryNewArray(8, _ => 14u, out s.Cem)) return XuastcError.Internal("model init");
                    if (!TryNewArray(TrialModes.OTM_NUM_SUBSETS, _ => 3u, out s.Subset)) return XuastcError.Internal("model init");
                    if (!TryNewArray(TrialModes.OTM_NUM_CCS, _ => 5u, out s.Ccs)) return XuastcError.Internal("model init");
                    if (!TryNewArray(TrialModes.OTM_NUM_GRID_SIZES, _ => 2u, out s.GridSize)) return XuastcError.Internal("model init");
                    if (!TryNewArray(TrialModes.OTM_NUM_GRID_ANISOS, _ => 3u, out s.GridAniso)) return XuastcError.Internal("model init");

                    s.DctRunLen = new ArithDataModel();
                    s.DctCoeffMag = new ArithDataModel();
                    s.WeightMean = new ArithDataModel[] { new ArithDataModel(), new ArithDataModel() };
                    s.RawWeight = new ArithDataModel[AstcConstants.TOTAL_WEIGHT_ISE_RANGES];
                    for (int i = 0; i < s.RawWeight.Length; i++)
                        s.RawWeight[i] = new ArithDataModel();

                    s.EndpointsUseBc = ArithBitModel.CreateArray(4);
                    if (!TryNewModel(32u, false, out s.EndpointReuseDelta)) return XuastcError.Internal("model init");
                    if (!TryNewArray(4, _ => 4u, out s.ConfigReuse)) return XuastcError.Internal("model init");
                    s.RunLen = new ArithGammaContexts();
                    s.UsePartHash = ArithBitModel.CreateArray(4);
                    if (!TryNewModel(64u, true, out s.Part2HashIndex)) return XuastcError.Internal("model init");
                    if (!TryNewModel(64u, true, out s.Part3HashIndex)) return XuastcError.Internal("model init");

                    s.SubmodeIndex = new ushort[TrialModes.NUM_TM_GROUPS];
                    Array.Fill(s.SubmodeIndex, SUBMODE_MODEL_UNUSED);
                    s.Submode = new List<ArithDataModel>(128);

                    if (!hybrid)
                    {
                        if (!TryNewModel(65u, false, out s.DctRunLen)) return XuastcError.Internal("model init");
                        if (!TryNewModel(255u, false, out s.DctCoeffMag)) return XuastcError.Internal("model init");
                        if (!TryNewModel(9u, false, out s.WeightMean[0])) return XuastcError.Internal("model init");
                        if (!TryNewModel(DCT_MEAN_LEVELS1, false, out s.WeightMean[1])) return XuastcError.Internal("model init");
                        if (!TryNewArray(
                            (int)AstcConstants.TOTAL_WEIGHT_ISE_RANGES,
                            i => AstcConstants.GetIseLevels(AstcConstants.FIRST_VALID_WEIGHT_ISE_RANGE + (uint)i) ?? 0u,
                            out s.RawWeight))
                            return XuastcError.Internal("model init");
                    }

                    if (primed)
                    {
                        var arrayModels = new XuastcLdrStripeArrayModels
                        {
                            SolidDpcm = s.Solid,
                            EndpointDpcm = s.DpcmEndpoint,
                            WeightDpcm = s.RawWeight,
                            Cem = s.Cem,
                            Subset = s.Subset,
                            Ccs = s.Ccs,
                            GridSize = s.GridSize,
                            GridAniso = s.GridAniso,
                            DctMean = s.WeightMean,
                            ConfigReuse = s.ConfigReuse,
                            UseDct = s.UseDct,
                            UseBc = s.EndpointsUseBc,
                            UsePartHash = s.UsePartHash,
                        };
                        ArithError perr = Prime.XuastcLdrPrimeStripeModels(ref arrayModels, out XuastcLdrPrimedSingleModels singles);
                        if (perr != ArithError.None)
                            return XuastcError.Priming(perr);
                        s.Mode = singles.Mode;
                        s.DctRunLen = singles.DctRunLen;
                        s.DctCoeffMag = singles.DctCoeffMag;
                        s.EndpointReuseDelta = singles.EndpointReuseDelta;
                        s.IsBaseOfs = singles.IsBaseOfs;
                        s.UseDpcmEndpoints = singles.UseDpcmEndpoints;
                    }

                    result = s;
                    return XuastcError.Ok;
                }
                catch (OutOfMemoryException)
                {
                    return XuastcError.OutOfMemory();
                }
            }
        }

        // ---------------------------------------------------------------------
        // Full arith & hybrid row decoder core (C++ basisu_transcoder.cpp)

        internal static XuastcError DecodeArithRows(
            ReadOnlySpan<byte> arith,
            ReadOnlyMemory<byte>[]? sides,
            in RowArgs args,
            IBlockSink sink,
            out LevelHeader header)
        {
            DetOps.EnsureFpEnvironmentChecked();
            header = default;

            bool hybrid = sides is not null;
            var sd = new SimplifiedBitwiseDecoder[HYBRID_NUM_SIDE];
            if (hybrid)
            {
                if (sides!.Length != HYBRID_NUM_SIDE)
                    return XuastcError.Internal("hybrid side count");
                for (int k = 0; k < HYBRID_NUM_SIDE; k++)
                    sd[k] = new SimplifiedBitwiseDecoder(sides[k]);
            }
            else
            {
                for (int k = 0; k < HYBRID_NUM_SIDE; k++)
                    sd[k] = new SimplifiedBitwiseDecoder(ReadOnlyMemory<byte>.Empty);
            }

            if (arith.Length < Arith.ARITH_MIN_EXPECTED_DATA_BUF_SIZE)
                return XuastcError.ArithDataTooSmall();
            if (ArithDecoder.TryInit(arith, out ArithDecoder dec) != ArithError.None)
                return XuastcError.ArithDataTooSmall();

            XuastcError err = DecodeArithLevelHeader(ref dec, out LevelHeader hdr);
            if (!err.IsOk)
                return err;

            uint nbx = hdr.NumBlocksX;
            uint nby = hdr.NumBlocksY;
            uint first = args.FirstRow;
            if (first >= nby || args.NumRows == 0u)
                return XuastcError.InvalidRowRange();
            uint end = args.NumRows >= nby - first ? nby : first + args.NumRows;

            uint bsi = hdr.BlockSizeIndex;
            TrialModes? tms = TrialModes.Get(bsi);
            if (tms is null)
                return XuastcError.Internal("trial modes");
            err = TryGetGridDct(bsi, out GridWeightDct? gd);
            if (!err.IsOk || gd is null)
                return !err.IsOk ? err : XuastcError.Internal("DCT tables");

            bool useDct = hdr.UseDct;
            float q = hdr.DctQ;

            err = ArithModels.TryCreate(hybrid, args.Primed, out ArithModels? md);
            if (!err.IsOk || md is null)
                return err;
            err = BlockRing8.TryCreate(nbx, out BlockRing8? logRows);
            if (!err.IsOk || logRows is null)
                return err;
            err = ValueRing2<PrevBlockState>.TryCreate(nbx, out ValueRing2<PrevBlockState>? states);
            if (!err.IsOk || states is null)
                return err;

            Span<int> part2Hash = stackalloc int[TrialModes.PART_HASH_SIZE];
            Span<int> part3Hash = stackalloc int[TrialModes.PART_HASH_SIZE];
            part2Hash.Fill(-1);
            part3Hash.Fill(-1);

            uint curRunLen = 0u;
            var coeffsBuf = new DctCoeff[65];
            var blk = new LogAstcBlock();
            Span<bool> useBcBuf = stackalloc bool[(int)AstcConstants.MAX_PARTITIONS];
            Span<byte> predictedBuf = stackalloc byte[(int)AstcConstants.MAX_PARTITIONS * 8];

            for (uint by = first; by < end; by++)
            {
                if (args.Stop is not null && args.Stop.IsStopped)
                    return Stopped;

                for (uint bx = 0u; bx < nbx; bx++)
                {
                    bool hasLeft = bx > 0u;
                    bool hasUp = by > first;
                    bool hasDiag = hasLeft && hasUp;
                    PrevBlockState left = hasLeft ? states.Get(bx - 1u, by) : default;
                    PrevBlockState up = hasUp ? states.Get(bx, by - 1u) : default;
                    PrevBlockState diag = hasDiag ? states.Get(bx - 1u, by - 1u) : default;
                    bool hasPredState = hasLeft || hasUp;
                    PrevBlockState predState = hasLeft ? left : up;
                    PrevBlockState ns = default;

                    uint mode;
                    if (curRunLen > 0u)
                    {
                        mode = 5u;
                    }
                    else
                    {
                        uint m = dec.DecodeSym(md.Mode);
                        if (m == 5u)
                        {
                            if (bx == 0u && by == first)
                                return XuastcError.RunAtStripeStart(bx, by);
                            curRunLen = dec.DecodeGamma(md.RunLen);
                            if (curRunLen == 0u)
                                return XuastcError.RunLengthZero(bx, by);
                            if (curRunLen > nbx - bx)
                                return XuastcError.RunTooLong(bx, by, curRunLen);
                        }
                        mode = m;
                    }

                    if (mode == 5u)
                    {
                        if (!hasLeft && !hasUp)
                            return XuastcError.Internal("run without a neighbour");
                        ref BlockSlot src = ref (hasLeft ? ref logRows.GetRef(bx - 1u, by) : ref logRows.GetRef(bx, by - 1u));
                        blk.CopyFrom(src.Blk);
                        bool srcDct = src.Dct;
                        err = sink.Put(bx, by, blk, new BlockMeta(BlockCoding.Run, srcDct));
                        if (!err.IsOk)
                            return err;
                        logRows.Set(bx, by, blk, srcDct);
                        ns = predState;
                        ns.ReusedFullCfg = true;
                        states.Set(bx, by, in ns);
                        curRunLen--;
                        continue;
                    }

                    if (mode == 0u)
                    {
                        // SOLID
                        LogAstcBlock? predBlk = hasLeft
                            ? logRows.GetRef(bx - 1u, by).Blk
                            : (hasUp ? logRows.GetRef(bx, by - 1u).Blk : null);
                        if (!TrySolidPredictor(predBlk, out uint p0, out uint p1, out uint p2, out uint p3))
                            return XuastcError.EndpointPrediction(bx, by);
                        uint dr = dec.DecodeSym(md.Solid[0]);
                        uint dg = dec.DecodeSym(md.Solid[1]);
                        uint db = dec.DecodeSym(md.Solid[2]);
                        uint da = hdr.HasAlpha ? dec.DecodeSym(md.Solid[3]) : 0u;
                        SetSolid(blk, p0, p1, p2, p3, dr, dg, db, hdr.HasAlpha, da);
                        err = sink.Put(bx, by, blk, new BlockMeta(BlockCoding.Solid, false));
                        if (!err.IsOk)
                            return err;
                        logRows.Set(bx, by, blk, false);
                        ns = new PrevBlockState
                        {
                            WasSolidColor = true,
                            UsedWeightDct = useDct,
                            FirstEndpointUsesBc = true,
                            ReusedFullCfg = false,
                            UsedPartHash = true,
                            TmIndex = -1,
                            BaseCemIndex = AstcConstants.CEM_LDR_RGB_DIRECT,
                            SubsetIndex = 0u,
                            CcsIndex = 0u,
                            GridSize = 0u,
                            GridAniso = 0u,
                        };
                        states.Set(bx, by, in ns);
                        continue;
                    }

                    blk.Clear();
                    BlockCoding coding;
                    uint tmIndex;

                    if (mode >= 2u && mode <= 4u)
                    {
                        // REUSE_CFG_ENDPOINTS_LEFT / UP / DIAG
                        uint dx;
                        uint dy;
                        bool hasSt;
                        PrevBlockState st;
                        if (mode == 2u)
                        {
                            dx = 1u; dy = 0u; hasSt = hasLeft; st = left; coding = BlockCoding.ReuseLeft;
                        }
                        else if (mode == 3u)
                        {
                            dx = 0u; dy = 1u; hasSt = hasUp; st = up; coding = BlockCoding.ReuseUp;
                        }
                        else
                        {
                            dx = 1u; dy = 1u; hasSt = hasDiag; st = diag; coding = BlockCoding.ReuseDiag;
                        }

                        if (!hasSt)
                            return XuastcError.ReuseNeighborUnavailable(bx, by);
                        if (st.TmIndex < 0)
                            return XuastcError.ReuseNeighborSolid(bx, by);

                        LogAstcBlock cfg = logRows.GetRef(bx - dx, by - dy).Blk;
                        tmIndex = unchecked((uint)st.TmIndex);
                        err = CopyCfgFrom(blk, cfg, out uint actualCem);
                        if (!err.IsOk)
                            return err;

                        ns = new PrevBlockState
                        {
                            TmIndex = st.TmIndex,
                            BaseCemIndex = st.BaseCemIndex,
                            SubsetIndex = st.SubsetIndex,
                            CcsIndex = st.CcsIndex,
                            GridSize = st.GridSize,
                            GridAniso = st.GridAniso,
                            UsedPartHash = st.UsedPartHash,
                            ReusedFullCfg = true,
                        };
                        if (XuastcEndpoints.CemSupportsBc(actualCem))
                        {
                            bool? bcOpt = XuastcEndpoints.UsedBlueContraction(actualCem, blk.Endpoints, blk.EndpointIseRange);
                            if (!bcOpt.HasValue)
                                return XuastcError.EndpointPrediction(bx, by);
                            ns.FirstEndpointUsesBc = bcOpt.Value;
                        }
                    }
                    else if (mode == 1u)
                    {
                        // RAW
                        coding = BlockCoding.Raw;
                        int rcfg = ((!hasLeft || left.ReusedFullCfg) ? 1 : 0) | (((!hasUp || up.ReusedFullCfg) ? 1 : 0) << 1);
                        uint cfgReuse = dec.DecodeSym(md.ConfigReuse[rcfg]);
                        uint actualCemRaw;

                        if (cfgReuse < MAX_CONFIG_REUSE_NEIGHBORS)
                        {
                            uint dx;
                            uint dy;
                            bool hasSt;
                            PrevBlockState st;
                            if (cfgReuse == 0u)
                            {
                                dx = 1u; dy = 0u; hasSt = hasLeft; st = left;
                            }
                            else if (cfgReuse == 1u)
                            {
                                dx = 0u; dy = 1u; hasSt = hasUp; st = up;
                            }
                            else
                            {
                                dx = 1u; dy = 1u; hasSt = hasDiag; st = diag;
                            }

                            if (!hasSt)
                                return XuastcError.ReuseNeighborUnavailable(bx, by);
                            if (st.TmIndex < 0)
                                return XuastcError.ReuseNeighborSolid(bx, by);

                            LogAstcBlock cfg = logRows.GetRef(bx - dx, by - dy).Blk;
                            tmIndex = unchecked((uint)st.TmIndex);
                            blk.PartitionId = cfg.PartitionId;
                            actualCemRaw = cfg.ColorEndpointModes[0];
                            ns = new PrevBlockState
                            {
                                TmIndex = st.TmIndex,
                                BaseCemIndex = st.BaseCemIndex,
                                SubsetIndex = st.SubsetIndex,
                                CcsIndex = st.CcsIndex,
                                GridSize = st.GridSize,
                                GridAniso = st.GridAniso,
                                UsedPartHash = st.UsedPartHash,
                                ReusedFullCfg = true,
                            };
                        }
                        else
                        {
                            // A new configuration
                            uint pc = hasPredState ? predState.BaseCemIndex : AstcConstants.CEM_LDR_RGB_DIRECT;
                            uint ps = hasPredState ? predState.SubsetIndex : 0u;
                            uint pk = hasPredState ? predState.CcsIndex : 0u;
                            uint pg = hasPredState ? predState.GridSize : 0u;
                            uint pa = hasPredState ? predState.GridAniso : 0u;

                            uint cemI = dec.DecodeSym(md.Cem[TrialModes.CemToLdrCemIndex(pc)]);
                            uint subsetI = dec.DecodeSym(md.Subset[(int)ps]);
                            uint ccsI = dec.DecodeSym(md.Ccs[(int)pk]);
                            uint gsI = dec.DecodeSym(md.GridSize[(int)pg]);
                            uint gaI = dec.DecodeSym(md.GridAniso[(int)pa]);

                            int? gOpt = TrialModes.GroupIndex(cemI, subsetI, ccsI, gsI, gaI);
                            if (!gOpt.HasValue)
                                return XuastcError.Internal("group key");
                            int g = gOpt.Value;
                            uint[] modes = tms.Groups[g];
                            uint sub = 0u;
                            if (modes.Length > 1)
                            {
                                ushort slot = md.SubmodeIndex[g];
                                if (slot == SUBMODE_MODEL_UNUSED)
                                {
                                    slot = unchecked((ushort)md.Submode.Count);
                                    md.SubmodeIndex[g] = slot;
                                    try
                                    {
                                        if (ArithDataModel.TryCreate((uint)modes.Length, true, out ArithDataModel sm) != ArithError.None)
                                            return XuastcError.Internal("submode model");
                                        md.Submode.Add(sm);
                                    }
                                    catch (OutOfMemoryException)
                                    {
                                        return XuastcError.OutOfMemory();
                                    }
                                }
                                sub = dec.DecodeSym(md.Submode[slot]);
                            }
                            if (sub >= (uint)modes.Length)
                                return XuastcError.InvalidSubmode(bx, by);

                            tmIndex = modes[(int)sub];
                            ns.TmIndex = unchecked((int)tmIndex);
                            ns.BaseCemIndex = cemI;
                            ns.SubsetIndex = subsetI;
                            ns.CcsIndex = ccsI;
                            ns.GridSize = gsI;
                            ns.GridAniso = gaI;
                            ns.ReusedFullCfg = false;

                            if (tmIndex >= (uint)tms.Modes.Length)
                                return XuastcError.InvalidTrialMode(bx, by, tmIndex);
                            TrialMode tmNew = tms.Modes[(int)tmIndex];
                            uint ac = tmNew.Cem;
                            if ((tmNew.Cem == AstcConstants.CEM_LDR_RGB_DIRECT || tmNew.Cem == AstcConstants.CEM_LDR_RGBA_DIRECT)
                                && dec.DecodeBit(ref md.IsBaseOfs) != 0u)
                            {
                                ac = tmNew.Cem == AstcConstants.CEM_LDR_RGB_DIRECT
                                    ? AstcConstants.CEM_LDR_RGB_BASE_PLUS_OFFSET
                                    : AstcConstants.CEM_LDR_RGBA_BASE_PLUS_OFFSET;
                            }
                            actualCemRaw = ac;

                            if (tmNew.NumParts > 1u)
                            {
                                uint totalUnique = TrialModes.GetTotalUniquePatterns(bsi, tmNew.NumParts);
                                int pctx = ((!hasLeft || left.UsedPartHash) ? 1 : 0) | (((!hasUp || up.UsedPartHash) ? 1 : 0) << 1);
                                bool hit = dec.DecodeBit(ref md.UsePartHash[pctx]) != 0u;
                                Span<int> table = tmNew.NumParts == 2u ? part2Hash : part3Hash;
                                uint u;
                                if (hit)
                                {
                                    ArithDataModel pmodel = tmNew.NumParts == 2u ? md.Part2HashIndex : md.Part3HashIndex;
                                    int h = (int)dec.DecodeSym(pmodel);
                                    if ((uint)h >= (uint)table.Length)
                                        return XuastcError.Internal("hash index");
                                    int e = table[h];
                                    if (e < 0)
                                        return XuastcError.PartHashEmpty(bx, by);
                                    u = unchecked((uint)e);
                                    ns.UsedPartHash = true;
                                }
                                else
                                {
                                    u = dec.DecodeTruncatedBinary(totalUnique);
                                    table[TrialModes.PartHashIndex(u)] = unchecked((int)u);
                                    ns.UsedPartHash = false;
                                }
                                if (u >= totalUnique)
                                    return XuastcError.InvalidPartitionPattern(bx, by);
                                ushort? seedOpt = TrialModes.UniquePatIndexToPartSeed(bsi, tmNew.NumParts, u);
                                if (!seedOpt.HasValue)
                                    return XuastcError.InvalidPartitionPattern(bx, by);
                                blk.PartitionId = seedOpt.Value;
                            }
                            else
                            {
                                ns.UsedPartHash = true;
                            }
                        }

                        if (tmIndex >= (uint)tms.Modes.Length)
                            return XuastcError.InvalidTrialMode(bx, by, tmIndex);
                        TrialMode tmRaw = tms.Modes[(int)tmIndex];
                        uint actualCem = actualCemRaw;
                        bool bcOk = XuastcEndpoints.CemSupportsBc(actualCem);
                        int nv = (int)AstcConstants.GetNumCemValues(actualCem);
                        ApplyTrialMode(blk, in tmRaw, actualCem);

                        // Endpoints
                        uint er = blk.EndpointIseRange;
                        int ri = (int)(er - AstcConstants.FIRST_VALID_ENDPOINT_ISE_RANGE);
                        if (dec.DecodeBit(ref md.UseDpcmEndpoints) == 0u)
                        {
                            ArithDataModel model = md.RawEndpoint[ri];
                            int totalEp = (int)tmRaw.NumParts * nv;
                            for (int i = 0; i < totalEp; i++)
                                blk.Endpoints[i] = unchecked((byte)dec.DecodeSym(model));
                        }
                        else
                        {
                            int idx = (int)dec.DecodeSym(md.EndpointReuseDelta);
                            if ((uint)idx >= (uint)TrialModes.G_REUSE_XY_DELTAS.Length)
                                return XuastcError.Internal("reuse delta");
                            (int ddx, int ddy) = TrialModes.G_REUSE_XY_DELTAS[idx];
                            int rx = unchecked((int)bx) + ddx;
                            int ry = unchecked((int)by) + ddy;
                            if (rx < 0 || ry < unchecked((int)first) || rx >= unchecked((int)nbx) || ry >= unchecked((int)nby))
                                return XuastcError.EndpointReuseOutside(bx, by);

                            LogAstcBlock predBlk = logRows.GetRef((uint)rx, (uint)ry).Blk;
                            if (predBlk.SolidColorFlagLdr)
                                return XuastcError.EndpointReuseSolid(bx, by);

                            int bctx = ((!hasLeft || left.FirstEndpointUsesBc) ? 1 : 0)
                                | (((!hasUp || up.FirstEndpointUsesBc) ? 1 : 0) << 1);
                            useBcBuf.Clear();
                            if (bcOk)
                            {
                                for (int p = 0; p < blk.NumPartitions; p++)
                                    useBcBuf[p] = dec.DecodeBit(ref md.EndpointsUseBc[bctx]) != 0u;
                            }

                            predictedBuf.Clear();
                            err = PredictEndpoints(predBlk, blk, useBcBuf, predictedBuf, bx, by);
                            if (!err.IsOk)
                                return err;

                            DequantTable? etab = AstcTables.G_DEQUANT_TABLES.GetEndpointTab(er);
                            uint? eLevelsOpt = AstcConstants.GetIseLevels(er);
                            if (etab is null || !eLevelsOpt.HasValue)
                                return XuastcError.Internal("endpoint range");
                            uint eLevels = eLevelsOpt.Value;
                            ReadOnlySpan<byte> iseToRank = etab.IseToRank;
                            ReadOnlySpan<byte> rankToIse = etab.RankToIse;
                            ArithDataModel dpcmModel = md.DpcmEndpoint[ri];

                            for (int p = 0; p < (int)tmRaw.NumParts; p++)
                            {
                                for (int v = 0; v < nv; v++)
                                {
                                    byte pv = predictedBuf[p * 8 + v];
                                    uint rank = iseToRank[pv];
                                    uint e = DpcmWrapAdd(rank, dec.DecodeSym(dpcmModel), eLevels);
                                    blk.Endpoints[p * nv + v] = rankToIse[(int)e];
                                }
                            }
                        }

                        if (bcOk)
                        {
                            bool? bcOpt = XuastcEndpoints.UsedBlueContraction(actualCem, blk.Endpoints, er);
                            if (!bcOpt.HasValue)
                                return XuastcError.EndpointPrediction(bx, by);
                            ns.FirstEndpointUsesBc = bcOpt.Value;
                        }
                    }
                    else
                    {
                        return XuastcError.InvalidMode(bx, by);
                    }

                    // Weights (RAW and REUSE)
                    if (tmIndex >= (uint)tms.Modes.Length)
                        return XuastcError.InvalidTrialMode(bx, by, tmIndex);
                    TrialMode tmW = tms.Modes[(int)tmIndex];
                    uint planes = tmW.CcsIndex >= 0 ? 2u : 1u;
                    uint totalWeights = tmW.GridWidth * tmW.GridHeight;
                    int dctx = ((!hasLeft || left.UsedWeightDct) ? 1 : 0) | (((!hasUp || up.UsedWeightDct) ? 1 : 0) << 1);
                    bool blockDct = useDct && dec.DecodeBit(ref md.UseDct[useDct ? dctx : 0]) != 0u;
                    uint wr = blk.WeightIseRange;

                    if (blockDct)
                    {
                        ns.UsedWeightDct = true;
                        uint dcLevels = wr <= AstcConstants.BISE_8_LEVELS ? 9u : DCT_MEAN_LEVELS1;
                        for (uint plane = 0u; plane < planes; plane++)
                        {
                            int coeffCount = 0;
                            uint dcSym;
                            if (hybrid)
                            {
                                dcSym = dcLevels == DCT_MEAN_LEVELS1
                                    ? sd[HS_MEAN1].GetBits8()
                                    : sd[HS_MEAN0].GetBits4();
                            }
                            else
                            {
                                dcSym = dec.DecodeSym(md.WeightMean[dcLevels == DCT_MEAN_LEVELS1 ? 1 : 0]);
                            }

                            uint z = 1u;
                            while (z < totalWeights)
                            {
                                uint run = hybrid ? sd[HS_RUN].GetBits8() : dec.DecodeSym(md.DctRunLen);
                                if (run == DCT_RUN_LEN_EOB)
                                    break;
                                z += run;
                                if (z >= totalWeights)
                                    return XuastcError.DctRunOverflow(bx, by);

                                uint sign;
                                uint mag;
                                if (hybrid)
                                {
                                    sign = sd[HS_SIGN].GetBits1();
                                    mag = sd[HS_COEFF].GetBits8() + 1u;
                                }
                                else
                                {
                                    sign = dec.GetBit();
                                    mag = dec.DecodeSym(md.DctCoeffMag) + 1u;
                                }
                                int c = sign != 0u ? -unchecked((int)mag) : unchecked((int)mag);
                                coeffsBuf[coeffCount++] = new DctCoeff(unchecked((ushort)run), unchecked((short)c));
                                z++;
                            }

                            err = DecodeDctPlane(gd, q, blk, plane, dcSym, coeffsBuf.AsSpan(0, coeffCount), bx, by);
                            if (!err.IsOk)
                                return err;
                        }
                    }
                    else
                    {
                        uint? wLevelsOpt = AstcConstants.GetIseLevels(wr);
                        DequantTable? wtab = AstcTables.G_DEQUANT_TABLES.GetWeightTab(wr);
                        if (!wLevelsOpt.HasValue || wtab is null)
                            return XuastcError.Internal("weight range");
                        uint levels = wLevelsOpt.Value;
                        ReadOnlySpan<byte> rankToIse = wtab.RankToIse;
                        (int side, uint width) = HybridWeightSide(levels);
                        ArithDataModel? rwModel = hybrid ? null : md.RawWeight[(int)(wr - AstcConstants.FIRST_VALID_WEIGHT_ISE_RANGE)];

                        for (uint plane = 0u; plane < planes; plane++)
                        {
                            uint prev = levels / 2u;
                            for (uint i = 0u; i < totalWeights; i++)
                            {
                                uint r = hybrid
                                    ? SGet(ref sd[side], width)
                                    : dec.DecodeSym(rwModel!);
                                uint w = DpcmWrapAdd(prev, r, levels);
                                prev = w;
                                blk.Weights[(int)(plane + i * planes)] = rankToIse[(int)w];
                            }
                        }
                    }

                    err = sink.Put(bx, by, blk, new BlockMeta(coding, blockDct));
                    if (!err.IsOk)
                        return err;
                    logRows.Set(bx, by, blk, blockDct);
                    states.Set(bx, by, in ns);
                }

                for (int k = 0; k < sd.Length; k++)
                {
                    if (sd[k].Overrun)
                        return XuastcError.SideStreamOverrun(by);
                }
            }

            uint sync = dec.GetBits(8u);
            if (sync != FINAL_SYNC_MARKER)
                return XuastcError.FinalSyncMismatch(sync);

            if (hybrid && args.ExactSideSpans)
            {
                for (int k = 0; k < sd.Length; k++)
                {
                    if (!sd[k].AtEnd)
                        return XuastcError.SpansNotConsumed(args.StripeIndex);
                }
            }

            header = hdr;
            return XuastcError.Ok;
        }

        // ---------------------------------------------------------------------
        // Full Zstd row decoder core (C++ basisu_transcoder.cpp)

        internal static XuastcError DecodeFullZstdRows(
            ReadOnlySpan<byte> rawBits,
            ReadOnlyMemory<byte>[] sides,
            in RowArgs args,
            IBlockSink sink,
            out LevelHeader header)
        {
            DetOps.EnsureFpEnvironmentChecked();
            header = default;

            if (sides.Length != FULL_ZSTD_NUM_SIDE)
                return XuastcError.Internal("full zstd side count");

            var rb = new BitwiseDecoder(rawBits);
            var sd = new SimplifiedBitwiseDecoder[FULL_ZSTD_NUM_SIDE];
            for (int k = 0; k < FULL_ZSTD_NUM_SIDE; k++)
                sd[k] = new SimplifiedBitwiseDecoder(sides[k]);

            XuastcError err = DecodeFullZstdLevelHeader(ref rb, out LevelHeader hdr);
            if (!err.IsOk)
                return err;

            uint nbx = hdr.NumBlocksX;
            uint nby = hdr.NumBlocksY;
            uint first = args.FirstRow;
            if (first >= nby || args.NumRows == 0u)
                return XuastcError.InvalidRowRange();
            uint end = args.NumRows >= nby - first ? nby : first + args.NumRows;

            uint bsi = hdr.BlockSizeIndex;
            TrialModes? tms = TrialModes.Get(bsi);
            if (tms is null)
                return XuastcError.Internal("trial modes");
            uint numTms = (uint)tms.Modes.Length;
            err = TryGetGridDct(bsi, out GridWeightDct? gd);
            if (!err.IsOk || gd is null)
                return !err.IsOk ? err : XuastcError.Internal("DCT tables");
            float q = hdr.DctQ;

            err = BlockRing8.TryCreate(nbx, out BlockRing8? logRows);
            if (!err.IsOk || logRows is null)
                return err;
            err = ValueRing2<int>.TryCreate(nbx, out ValueRing2<int>? states);
            if (!err.IsOk || states is null)
                return err;

            Span<int> part2Hash = stackalloc int[TrialModes.PART_HASH_SIZE];
            Span<int> part3Hash = stackalloc int[TrialModes.PART_HASH_SIZE];
            Span<int> tmHash = stackalloc int[TrialModes.TM_HASH_SIZE];
            part2Hash.Fill(-1);
            part3Hash.Fill(-1);
            tmHash.Fill(-1);

            uint curRunLen = 0u;
            var coeffsBuf = new DctCoeff[65];
            var blk = new LogAstcBlock();
            Span<bool> useBcBuf = stackalloc bool[(int)AstcConstants.MAX_PARTITIONS];
            Span<byte> predictedBuf = stackalloc byte[(int)AstcConstants.MAX_PARTITIONS * 8];

            for (uint by = first; by < end; by++)
            {
                if (args.Stop is not null && args.Stop.IsStopped)
                    return Stopped;

                for (uint bx = 0u; bx < nbx; bx++)
                {
                    bool hasLeft = bx > 0u;
                    bool hasUp = by > first;
                    int left = hasLeft ? states.Get(bx - 1u, by) : 0;
                    int up = hasUp ? states.Get(bx, by - 1u) : 0;

                    uint modeByte = 0u;
                    bool isRun;
                    if (curRunLen > 0u)
                    {
                        isRun = true;
                    }
                    else
                    {
                        modeByte = sd[ZS_MODE].GetBits8();
                        if ((modeByte & 3u) == 1u)
                        {
                            curRunLen = 1u + (modeByte >> 2);
                            if (bx == 0u && by == first)
                                return XuastcError.RunAtStripeStart(bx, by);
                            if (curRunLen > nbx - bx)
                                return XuastcError.RunTooLong(bx, by, curRunLen);
                            isRun = true;
                        }
                        else
                        {
                            isRun = false;
                        }
                    }

                    if (isRun)
                    {
                        if (!hasLeft && !hasUp)
                            return XuastcError.Internal("run without a neighbour");
                        ref BlockSlot src = ref (hasLeft ? ref logRows.GetRef(bx - 1u, by) : ref logRows.GetRef(bx, by - 1u));
                        int ps = hasLeft ? left : up;
                        blk.CopyFrom(src.Blk);
                        bool srcDct = src.Dct;
                        err = sink.Put(bx, by, blk, new BlockMeta(BlockCoding.Run, srcDct));
                        if (!err.IsOk)
                            return err;
                        logRows.Set(bx, by, blk, srcDct);
                        states.Set(bx, by, in ps);
                        curRunLen--;
                        continue;
                    }

                    bool hasDiag = hasLeft && hasUp;
                    int diag = hasDiag ? states.Get(bx - 1u, by - 1u) : 0;

                    if ((modeByte & 15u) == 0b0011u)
                    {
                        // SOLID
                        LogAstcBlock? predBlk = hasLeft
                            ? logRows.GetRef(bx - 1u, by).Blk
                            : (hasUp ? logRows.GetRef(bx, by - 1u).Blk : null);
                        if (!TrySolidPredictor(predBlk, out uint p0, out uint p1, out uint p2, out uint p3))
                            return XuastcError.EndpointPrediction(bx, by);
                        uint dr = sd[ZS_SOLID].GetBits8();
                        uint dg = sd[ZS_SOLID].GetBits8();
                        uint db = sd[ZS_SOLID].GetBits8();
                        uint da = hdr.HasAlpha ? sd[ZS_SOLID].GetBits8() : 0u;
                        SetSolid(blk, p0, p1, p2, p3, dr, dg, db, hdr.HasAlpha, da);
                        err = sink.Put(bx, by, blk, new BlockMeta(BlockCoding.Solid, false));
                        if (!err.IsOk)
                            return err;
                        logRows.Set(bx, by, blk, false);
                        int negOne = -1;
                        states.Set(bx, by, in negOne);
                        continue;
                    }

                    blk.Clear();
                    uint tmIndex;
                    BlockCoding coding;

                    if ((modeByte & 1u) == 0u)
                    {
                        // RAW
                        coding = BlockCoding.Raw;
                        uint cfgReuse = (modeByte >> 1) & 3u;
                        uint actualCem;

                        if (cfgReuse < 3u)
                        {
                            uint dx;
                            uint dy;
                            bool hasSt;
                            int st;
                            if (cfgReuse == 0u)
                            {
                                dx = 1u; dy = 0u; hasSt = hasLeft; st = left;
                            }
                            else if (cfgReuse == 1u)
                            {
                                dx = 0u; dy = 1u; hasSt = hasUp; st = up;
                            }
                            else
                            {
                                dx = 1u; dy = 1u; hasSt = hasDiag; st = diag;
                            }

                            if (!hasSt)
                                return XuastcError.ReuseNeighborUnavailable(bx, by);
                            if (st < 0)
                                return XuastcError.ReuseNeighborSolid(bx, by);

                            LogAstcBlock cfg = logRows.GetRef(bx - dx, by - dy).Blk;
                            tmIndex = unchecked((uint)st);
                            blk.PartitionId = cfg.PartitionId;
                            actualCem = cfg.ColorEndpointModes[0];
                        }
                        else
                        {
                            uint t;
                            if ((modeByte & MB_TM_HASH_HIT) != 0u)
                            {
                                int h = (int)rb.GetBits(TrialModes.TM_HASH_BITS);
                                t = unchecked((uint)tmHash[h]);
                            }
                            else
                            {
                                uint v = rb.DecodeTruncatedBinary(numTms);
                                tmHash[TrialModes.TmHashIndex(v)] = unchecked((int)v);
                                t = v;
                            }
                            if (t >= numTms)
                                return XuastcError.InvalidTrialMode(bx, by, t);
                            tmIndex = t;
                            TrialMode tmNew = tms.Modes[(int)t];
                            uint ac = tmNew.Cem;
                            if ((tmNew.Cem == AstcConstants.CEM_LDR_RGB_DIRECT || tmNew.Cem == AstcConstants.CEM_LDR_RGBA_DIRECT)
                                && (modeByte & MB_IS_BASE_OFS) != 0u)
                            {
                                ac = tmNew.Cem == AstcConstants.CEM_LDR_RGB_DIRECT
                                    ? AstcConstants.CEM_LDR_RGB_BASE_PLUS_OFFSET
                                    : AstcConstants.CEM_LDR_RGBA_BASE_PLUS_OFFSET;
                            }
                            actualCem = ac;

                            if (tmNew.NumParts > 1u)
                            {
                                uint totalUnique = TrialModes.GetTotalUniquePatterns(bsi, tmNew.NumParts);
                                Span<int> table = tmNew.NumParts == 2u ? part2Hash : part3Hash;
                                uint u;
                                if ((modeByte & MB_PART_HASH_HIT) != 0u)
                                {
                                    int h = (int)rb.GetBits(TrialModes.PART_HASH_BITS);
                                    u = unchecked((uint)table[h]);
                                }
                                else
                                {
                                    uint v = rb.DecodeTruncatedBinary(totalUnique);
                                    table[TrialModes.PartHashIndex(v)] = unchecked((int)v);
                                    u = v;
                                }
                                if (u >= totalUnique)
                                    return XuastcError.InvalidPartitionPattern(bx, by);
                                ushort? seedOpt = TrialModes.UniquePatIndexToPartSeed(bsi, tmNew.NumParts, u);
                                if (!seedOpt.HasValue)
                                    return XuastcError.InvalidPartitionPattern(bx, by);
                                blk.PartitionId = seedOpt.Value;
                            }
                        }

                        if (tmIndex >= numTms)
                            return XuastcError.InvalidTrialMode(bx, by, tmIndex);
                        TrialMode tmRaw = tms.Modes[(int)tmIndex];
                        bool bcOk = XuastcEndpoints.CemSupportsBc(actualCem);
                        int nv = (int)AstcConstants.GetNumCemValues(actualCem);
                        ApplyTrialMode(blk, in tmRaw, actualCem);
                        uint er = blk.EndpointIseRange;

                        if ((modeByte & MB_DPCM_ENDPOINTS) != 0u)
                        {
                            int idx = (int)sd[ZS_REUSE].GetBits8();
                            if ((uint)idx >= (uint)TrialModes.G_REUSE_XY_DELTAS.Length)
                                return XuastcError.InvalidEndpointReuseIndex(bx, by);
                            (int ddx, int ddy) = TrialModes.G_REUSE_XY_DELTAS[idx];
                            int rx = unchecked((int)bx) + ddx;
                            int ry = unchecked((int)by) + ddy;
                            if (rx < 0 || ry < unchecked((int)first) || rx >= unchecked((int)nbx) || ry >= unchecked((int)nby))
                                return XuastcError.EndpointReuseOutside(bx, by);

                            LogAstcBlock predBlk = logRows.GetRef((uint)rx, (uint)ry).Blk;
                            if (predBlk.SolidColorFlagLdr)
                                return XuastcError.EndpointReuseSolid(bx, by);

                            useBcBuf.Clear();
                            if (bcOk)
                            {
                                for (int p = 0; p < blk.NumPartitions; p++)
                                    useBcBuf[p] = sd[ZS_USE_BC].GetBits1() != 0u;
                            }

                            predictedBuf.Clear();
                            err = PredictEndpoints(predBlk, blk, useBcBuf, predictedBuf, bx, by);
                            if (!err.IsOk)
                                return err;

                            DequantTable? etab = AstcTables.G_DEQUANT_TABLES.GetEndpointTab(er);
                            uint? eLevelsOpt = AstcConstants.GetIseLevels(er);
                            if (etab is null || !eLevelsOpt.HasValue)
                                return XuastcError.Internal("endpoint range");
                            uint levels = eLevelsOpt.Value;
                            int side;
                            uint width;
                            if (levels <= 8u) { side = ZS_EP3; width = 4u; }
                            else if (levels <= 16u) { side = ZS_EP4; width = 4u; }
                            else if (levels <= 32u) { side = ZS_EP5; width = 8u; }
                            else if (levels <= 64u) { side = ZS_EP6; width = 8u; }
                            else if (levels <= 128u) { side = ZS_EP7; width = 8u; }
                            else { side = ZS_EP8; width = 8u; }

                            ReadOnlySpan<byte> iseToRank = etab.IseToRank;
                            ReadOnlySpan<byte> rankToIse = etab.RankToIse;
                            for (int p = 0; p < (int)tmRaw.NumParts; p++)
                            {
                                for (int v = 0; v < nv; v++)
                                {
                                    byte pv = predictedBuf[p * 8 + v];
                                    uint rank = iseToRank[pv];
                                    uint e = DpcmWrapAdd(rank, SGet(ref sd[side], width), levels);
                                    blk.Endpoints[p * nv + v] = rankToIse[(int)e];
                                }
                            }
                        }
                        else
                        {
                            err = DecodeValues(ref rb, (int)tmRaw.NumParts * nv, er, blk.Endpoints);
                            if (!err.IsOk)
                                return err;
                        }
                    }
                    else if ((modeByte & 15u) >= 0b0111u)
                    {
                        // REUSE_CFG_ENDPOINTS_LEFT / UP / DIAG
                        uint sel = unchecked(((modeByte >> 2) & 3u) - 1u);
                        uint dx;
                        uint dy;
                        bool hasSt;
                        int st;
                        if (sel == 0u)
                        {
                            dx = 1u; dy = 0u; hasSt = hasLeft; st = left; coding = BlockCoding.ReuseLeft;
                        }
                        else if (sel == 1u)
                        {
                            dx = 0u; dy = 1u; hasSt = hasUp; st = up; coding = BlockCoding.ReuseUp;
                        }
                        else
                        {
                            dx = 1u; dy = 1u; hasSt = hasDiag; st = diag; coding = BlockCoding.ReuseDiag;
                        }

                        if (!hasSt)
                            return XuastcError.ReuseNeighborUnavailable(bx, by);
                        if (st < 0)
                            return XuastcError.ReuseNeighborSolid(bx, by);

                        LogAstcBlock cfg = logRows.GetRef(bx - dx, by - dy).Blk;
                        tmIndex = unchecked((uint)st);
                        err = CopyCfgFrom(blk, cfg, out _);
                        if (!err.IsOk)
                            return err;
                    }
                    else
                    {
                        return XuastcError.InvalidMode(bx, by);
                    }

                    // Weights
                    if (tmIndex >= numTms)
                        return XuastcError.InvalidTrialMode(bx, by, tmIndex);
                    TrialMode tmW = tms.Modes[(int)tmIndex];
                    uint planes = tmW.CcsIndex >= 0 ? 2u : 1u;
                    uint totalWeights = tmW.GridWidth * tmW.GridHeight;
                    bool blockDct = hdr.UseDct && (modeByte & MB_USE_DCT) != 0u;
                    uint wr = blk.WeightIseRange;

                    if (blockDct)
                    {
                        uint dcLevels = wr <= AstcConstants.BISE_8_LEVELS ? 9u : DCT_MEAN_LEVELS1;
                        for (uint plane = 0u; plane < planes; plane++)
                        {
                            int coeffCount = 0;
                            uint dcSym = dcLevels == DCT_MEAN_LEVELS1
                                ? sd[ZS_MEAN1].GetBits8()
                                : sd[ZS_MEAN0].GetBits4();
                            uint z = 1u;
                            while (z < totalWeights)
                            {
                                uint run = sd[ZS_RUN].GetBits8();
                                if (run == DCT_RUN_LEN_EOB)
                                    break;
                                z += run;
                                if (z >= totalWeights)
                                    return XuastcError.DctRunOverflow(bx, by);
                                uint sign = sd[ZS_SIGN].GetBits1();
                                uint mag = sd[ZS_COEFF].GetBits8() + 1u;
                                int c = sign != 0u ? -unchecked((int)mag) : unchecked((int)mag);
                                coeffsBuf[coeffCount++] = new DctCoeff(unchecked((ushort)run), unchecked((short)c));
                                z++;
                            }
                            err = DecodeDctPlane(gd, q, blk, plane, dcSym, coeffsBuf.AsSpan(0, coeffCount), bx, by);
                            if (!err.IsOk)
                                return err;
                        }
                    }
                    else
                    {
                        uint? wLevelsOpt = AstcConstants.GetIseLevels(wr);
                        DequantTable? wtab = AstcTables.G_DEQUANT_TABLES.GetWeightTab(wr);
                        if (!wLevelsOpt.HasValue || wtab is null)
                            return XuastcError.Internal("weight range");
                        uint levels = wLevelsOpt.Value;
                        ReadOnlySpan<byte> rankToIse = wtab.RankToIse;
                        int side;
                        uint width;
                        if (levels <= 4u) { side = ZS_W2; width = 2u; }
                        else if (levels <= 8u) { side = ZS_W3; width = 4u; }
                        else if (levels <= 16u) { side = ZS_W4; width = 4u; }
                        else { side = ZS_W8; width = 8u; }

                        for (uint plane = 0u; plane < planes; plane++)
                        {
                            uint prev = levels / 2u;
                            for (uint i = 0u; i < totalWeights; i++)
                            {
                                uint r = SGet(ref sd[side], width);
                                uint w = DpcmWrapAdd(prev, r, levels);
                                prev = w;
                                blk.Weights[(int)(plane + i * planes)] = rankToIse[(int)w];
                            }
                        }
                    }

                    err = sink.Put(bx, by, blk, new BlockMeta(coding, blockDct));
                    if (!err.IsOk)
                        return err;
                    logRows.Set(bx, by, blk, blockDct);
                    int tmInt = unchecked((int)tmIndex);
                    states.Set(bx, by, in tmInt);
                }

                for (int k = 0; k < sd.Length; k++)
                {
                    if (sd[k].Overrun)
                        return XuastcError.SideStreamOverrun(by);
                }
            }

            uint sync = rb.GetBits(8u);
            if (sync != FINAL_SYNC_MARKER)
                return XuastcError.FinalSyncMismatch(sync);
            if (!sd[ZS_MODE].AtEnd)
                return XuastcError.ModeStreamNotConsumed();
            if (args.ExactSideSpans)
            {
                if (!rb.AtEnd)
                    return XuastcError.SpansNotConsumed(args.StripeIndex);
                for (int k = 0; k < sd.Length; k++)
                {
                    if (!sd[k].AtEnd)
                        return XuastcError.SpansNotConsumed(args.StripeIndex);
                }
            }

            header = hdr;
            return XuastcError.Ok;
        }
    }
}
