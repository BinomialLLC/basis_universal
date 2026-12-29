// Pack.cs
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

// C++: transcoder/basisu_astc_helpers.h (pack_astc_block, pack_astc_block_xuastc_ldr*, pack_void_extent_*)
//      & transcoder/basisu_astc_pack.inl
// Rust: rust/xuastc-dec/src/astc_helpers/pack.rs

using System;
using System.Runtime.CompilerServices;

namespace BasisUniversal.AstcHelpers
{
    /// <summary>
    /// Logical -&gt; physical ASTC block packers: reference packer (<see cref="PackAstcBlock(LogAstcBlock, out AstcBlock, PackFlags)"/>),
    /// streamlined XUASTC LDR packer (<see cref="PackAstcBlockXuastcLdr"/>), and void-extent packers
    /// (<see cref="PackVoidExtentLdr(ushort, ushort, ushort, ushort, out AstcBlock)"/> / <see cref="PackVoidExtentHdr(ushort, ushort, ushort, ushort, out AstcBlock)"/>).
    /// C++: <c>transcoder/basisu_astc_helpers.h</c> &amp; <c>basisu_astc_pack.inl</c> | Rust: <c>astc_helpers/pack.rs</c>
    /// </summary>
    public static class Pack
    {
        /// <summary>
        /// Shared layout of both void-extent packers: block mode <c>0x1FC</c>, bit 9 = <paramref name="hdr"/>,
        /// reserved bits and all four extents set to ones, and the colour as four little-endian <c>ushort</c>s in bytes 8..15.
        /// Rust: <c>pack::pack_void_extent</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static AstcBlock PackVoidExtent(bool hdr, ushort r, ushort g, ushort b, ushort a)
        {
            unchecked
            {
                // Byte 0 = 0xFC (0b1111_1100); byte 1 = 0xFF (HDR) or 0xFD (LDR); bytes 2..7 = 0xFF.
                ulong lo = hdr ? 0xFFFFFFFFFFFFFFFCul : 0xFFFFFFFFFFFFFDFCul;
                ulong hi = (ulong)r | ((ulong)g << 16) | ((ulong)b << 32) | ((ulong)a << 48);
                return new AstcBlock(lo, hi);
            }
        }

        /// <summary>
        /// Packs an LDR void-extent (solid colour) block; pass <c>(ushort)(v | (v &lt;&lt; 8))</c> for 8-bit components.
        /// C++: <c>astc_helpers::pack_void_extent_ldr</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>pack::pack_void_extent_ldr</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void PackVoidExtentLdr(ushort r, ushort g, ushort b, ushort a, out AstcBlock blk)
        {
            blk = PackVoidExtent(false, r, g, b, a);
        }

        /// <summary>
        /// Packs an LDR void-extent block and accumulates <c>stats.HeaderBits += 16 + 64</c> (wrapping, verbatim C++).
        /// C++: <c>astc_helpers::pack_void_extent_ldr</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>pack::pack_void_extent_ldr</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void PackVoidExtentLdr(ushort r, ushort g, ushort b, ushort a, out AstcBlock blk, ref PackStats stats)
        {
            stats.HeaderBits = unchecked(stats.HeaderBits + (16u + 64u));
            blk = PackVoidExtent(false, r, g, b, a);
        }

        /// <summary>
        /// Packs an HDR void-extent block of binary16 half floats (no NaN/Inf check: packed as given).
        /// C++: <c>astc_helpers::pack_void_extent_hdr</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>pack::pack_void_extent_hdr</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void PackVoidExtentHdr(ushort r, ushort g, ushort b, ushort a, out AstcBlock blk)
        {
            blk = PackVoidExtent(true, r, g, b, a);
        }

        /// <summary>
        /// Packs an HDR void-extent block and accumulates <c>stats.HeaderBits += 8 + 64</c> (wrapping, verbatim C++).
        /// C++: <c>astc_helpers::pack_void_extent_hdr</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>pack::pack_void_extent_hdr</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void PackVoidExtentHdr(ushort r, ushort g, ushort b, ushort a, out AstcBlock blk, ref PackStats stats)
        {
            stats.HeaderBits = unchecked(stats.HeaderBits + (8u + 64u));
            blk = PackVoidExtent(true, r, g, b, a);
        }

        /// <summary>
        /// True if every value of <paramref name="vals"/> is below the level count of ISE range <paramref name="range"/>.
        /// Rust: <c>pack::values_in_range</c>
        /// </summary>
        private static bool ValuesInRange(ReadOnlySpan<byte> vals, uint range)
        {
            uint? levelsOpt = AstcConstants.GetIseLevels(range);
            if (!levelsOpt.HasValue)
                return false;
            uint levels = levelsOpt.Value;
            for (int i = 0; i < vals.Length; i++)
            {
                if (vals[i] >= levels)
                    return false;
            }
            return true;
        }

        private static bool IsPackCallerError(AstcError e) =>
            e == AstcError.InvalidCcs
            || e == AstcError.SinglePlaneCcs
            || e == AstcError.ConflictingSolidFlags
            || e == AstcError.ErrorFlagSet
            || e == AstcError.ValueOutOfRange;

        /// <summary>
        /// Reference packer: packs <paramref name="logBlk"/> into a 16-byte physical ASTC block.
        /// Debug builds assert on caller parameter errors (<see cref="AstcError.SinglePlaneCcs"/>,
        /// <see cref="AstcError.InvalidCcs"/>, <see cref="AstcError.ConflictingSolidFlags"/>,
        /// <see cref="AstcError.ErrorFlagSet"/>, <see cref="AstcError.ValueOutOfRange"/>).
        /// C++: <c>astc_helpers::pack_astc_block</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>pack::pack_astc_block</c>
        /// </summary>
        public static AstcError PackAstcBlock(LogAstcBlock logBlk, out AstcBlock blk, PackFlags flags = PackFlags.None)
        {
            PackStats dummy = default;
            AstcError r = PackAstcBlockInternal(logBlk, out blk, flags, ref dummy, false, out _);
            AstcConstants.AssertNoCallerError(r, nameof(PackAstcBlock), IsPackCallerError);
            return r;
        }

        /// <summary>Reference packer accumulating bit counts into <paramref name="stats"/> (with default flags).</summary>
        public static AstcError PackAstcBlock(LogAstcBlock logBlk, out AstcBlock blk, ref PackStats stats)
        {
            AstcError r = PackAstcBlockInternal(logBlk, out blk, PackFlags.None, ref stats, true, out _);
            AstcConstants.AssertNoCallerError(r, nameof(PackAstcBlock), IsPackCallerError);
            return r;
        }

        /// <summary>Reference packer with explicit <paramref name="flags"/> and <paramref name="stats"/>.</summary>
        public static AstcError PackAstcBlock(LogAstcBlock logBlk, out AstcBlock blk, PackFlags flags, ref PackStats stats)
        {
            AstcError r = PackAstcBlockInternal(logBlk, out blk, flags, ref stats, true, out _);
            AstcConstants.AssertNoCallerError(r, nameof(PackAstcBlock), IsPackCallerError);
            return r;
        }

        /// <summary>Reference packer reporting <paramref name="expectedEndpointRange"/> on <see cref="AstcError.EndpointRangeMismatch"/>.</summary>
        public static AstcError PackAstcBlock(
            LogAstcBlock logBlk,
            out AstcBlock blk,
            PackFlags flags,
            out byte expectedEndpointRange)
        {
            PackStats dummy = default;
            AstcError r = PackAstcBlockInternal(logBlk, out blk, flags, ref dummy, false, out expectedEndpointRange);
            AstcConstants.AssertNoCallerError(r, nameof(PackAstcBlock), IsPackCallerError);
            return r;
        }

        /// <summary>Reference packer with <paramref name="stats"/> and <paramref name="expectedEndpointRange"/>.</summary>
        public static AstcError PackAstcBlock(
            LogAstcBlock logBlk,
            out AstcBlock blk,
            PackFlags flags,
            ref PackStats stats,
            out byte expectedEndpointRange)
        {
            AstcError r = PackAstcBlockInternal(logBlk, out blk, flags, ref stats, true, out expectedEndpointRange);
            AstcConstants.AssertNoCallerError(r, nameof(PackAstcBlock), IsPackCallerError);
            return r;
        }

        /// <summary>
        /// Non-asserting variant of <see cref="PackAstcBlock(LogAstcBlock, out AstcBlock, PackFlags)"/>
        /// (identical results, never <c>Debug.Assert</c>s on its inputs), for data-driven paths and cross-checks.
        /// C++: <c>astc_helpers::pack_astc_block</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>pack::pack_astc_block_quiet</c>
        /// </summary>
        public static AstcError PackAstcBlockQuiet(LogAstcBlock logBlk, out AstcBlock blk, PackFlags flags = PackFlags.None)
        {
            PackStats dummy = default;
            return PackAstcBlockInternal(logBlk, out blk, flags, ref dummy, false, out _);
        }

        /// <summary>
        /// Non-asserting variant of <see cref="PackAstcBlock(LogAstcBlock, out AstcBlock, PackFlags)"/>
        /// writing directly into a 16-byte <see cref="Span{Byte}"/> (throws upfront if <paramref name="dst"/> is shorter than 16 bytes).
        /// </summary>
        public static AstcError PackAstcBlockQuiet(LogAstcBlock logBlk, Span<byte> dst, PackFlags flags = PackFlags.None)
        {
            if (dst.Length < 16)
                throw new ArgumentException("Destination span must have length >= 16.", nameof(dst));
            PackStats dummy = default;
            AstcError err = PackAstcBlockInternal(logBlk, out AstcBlock blk, flags, ref dummy, false, out _);
            if (err == AstcError.None)
                blk.CopyTo(dst);
            return err;
        }

        /// <summary>Non-asserting reference packer accumulating bit counts into <paramref name="stats"/>.</summary>
        public static AstcError PackAstcBlockQuiet(LogAstcBlock logBlk, out AstcBlock blk, ref PackStats stats)
        {
            return PackAstcBlockInternal(logBlk, out blk, PackFlags.None, ref stats, true, out _);
        }

        /// <summary>Non-asserting reference packer with explicit <paramref name="flags"/> and <paramref name="stats"/>.</summary>
        public static AstcError PackAstcBlockQuiet(LogAstcBlock logBlk, out AstcBlock blk, PackFlags flags, ref PackStats stats)
        {
            return PackAstcBlockInternal(logBlk, out blk, flags, ref stats, true, out _);
        }

        /// <summary>Non-asserting reference packer reporting <paramref name="expectedEndpointRange"/> on <see cref="AstcError.EndpointRangeMismatch"/>.</summary>
        public static AstcError PackAstcBlockQuiet(
            LogAstcBlock logBlk,
            out AstcBlock blk,
            PackFlags flags,
            out byte expectedEndpointRange)
        {
            PackStats dummy = default;
            return PackAstcBlockInternal(logBlk, out blk, flags, ref dummy, false, out expectedEndpointRange);
        }

        /// <summary>Non-asserting reference packer with <paramref name="stats"/> and <paramref name="expectedEndpointRange"/>.</summary>
        public static AstcError PackAstcBlockQuiet(
            LogAstcBlock logBlk,
            out AstcBlock blk,
            PackFlags flags,
            ref PackStats stats,
            out byte expectedEndpointRange)
        {
            return PackAstcBlockInternal(logBlk, out blk, flags, ref stats, true, out expectedEndpointRange);
        }

        private static AstcError PackAstcBlockInternal(
            LogAstcBlock logBlock,
            out AstcBlock blk,
            PackFlags packFlags,
            ref PackStats stats,
            bool hasStats,
            out byte expectedEndpointRange)
        {
            blk = default;
            expectedEndpointRange = 0;

            Span<byte> phys = stackalloc byte[16];

            // P0b, P0a, P1: the C++ Debug asserts at basisu_astc_helpers.h, in their exact order.
            if (!logBlock.DualPlane && logBlock.ColorComponentSelector != 0)
                return AstcError.SinglePlaneCcs;
            if (logBlock.SolidColorFlagLdr && logBlock.SolidColorFlagHdr)
                return AstcError.ConflictingSolidFlags;
            if (logBlock.ErrorFlag)
                return AstcError.ErrorFlagSet;

            if (logBlock.SolidColorFlagLdr)
            {
                if (hasStats)
                {
                    PackVoidExtentLdr(
                        logBlock.SolidColor[0], logBlock.SolidColor[1],
                        logBlock.SolidColor[2], logBlock.SolidColor[3],
                        out blk, ref stats);
                }
                else
                {
                    PackVoidExtentLdr(
                        logBlock.SolidColor[0], logBlock.SolidColor[1],
                        logBlock.SolidColor[2], logBlock.SolidColor[3],
                        out blk);
                }
                return AstcError.None;
            }
            else if (logBlock.SolidColorFlagHdr)
            {
                if (hasStats)
                {
                    PackVoidExtentHdr(
                        logBlock.SolidColor[0], logBlock.SolidColor[1],
                        logBlock.SolidColor[2], logBlock.SolidColor[3],
                        out blk, ref stats);
                }
                else
                {
                    PackVoidExtentHdr(
                        logBlock.SolidColor[0], logBlock.SolidColor[1],
                        logBlock.SolidColor[2], logBlock.SolidColor[3],
                        out blk);
                }
                return AstcError.None;
            }

            uint numPartitions = logBlock.NumPartitions;
            if (numPartitions < 1u || numPartitions > AstcConstants.MAX_PARTITIONS)
                return AstcError.InvalidPartitionCount;

            // Max usable weight range is 11
            if (logBlock.WeightIseRange > AstcConstants.LAST_VALID_WEIGHT_ISE_RANGE)
                return AstcError.InvalidWeightRange;

            // 23.24 Illegal Encodings: [0,5] is the minimum ISE encoding for endpoints
            if (logBlock.EndpointIseRange < AstcConstants.FIRST_VALID_ENDPOINT_ISE_RANGE
                || logBlock.EndpointIseRange > AstcConstants.LAST_VALID_ENDPOINT_ISE_RANGE)
            {
                return AstcError.InvalidEndpointRange;
            }

            if (logBlock.ColorComponentSelector > 3)
                return AstcError.InvalidCcs;

            AstcError cfgErr = BlockMode.GetConfigBits(logBlock, out uint configBits);
            if (cfgErr != AstcError.None)
                return cfgErr;

            uint bitPos = 0u;
            // configBits fits 11 bits for weight ranges <= 11 (checked above).
            Bise.AstcSetBits(phys, ref bitPos, configBits & 0x7FFu, 11u);
            if (hasStats)
                stats.HeaderBits = unchecked(stats.HeaderBits + 11u);

            (uint totalGridWeights, int totalWeightBitsSigned) = Unpack.GridWeightCounts(logBlock);
            // 18.24 Illegal Encodings
            if (totalGridWeights == 0u
                || totalGridWeights > AstcConstants.MAX_GRID_WEIGHTS
                || totalWeightBitsSigned < 24
                || totalWeightBitsSigned > 96)
            {
                return AstcError.InvalidWeightCount;
            }

            uint totalWeightBits = (uint)totalWeightBitsSigned; // 24..=96
            uint totalExtraBits = 0u;

            Bise.AstcSetBits(phys, ref bitPos, numPartitions - 1u, 2u);
            if (hasStats)
                stats.HeaderBits = unchecked(stats.HeaderBits + 2u);

            int np = (int)numPartitions;
            if (numPartitions > 1u)
            {
                if (logBlock.PartitionId >= AstcConstants.NUM_PARTITION_PATTERNS)
                    return AstcError.InvalidPartitionId;

                Bise.AstcSetBits(phys, ref bitPos, logBlock.PartitionId, 10u);
                if (hasStats)
                    stats.HeaderBits = unchecked(stats.HeaderBits + 10u);

                uint highestCem = 0u;
                uint lowestCem = uint.MaxValue;
                for (int i = 0; i < np; i++)
                {
                    uint c = logBlock.ColorEndpointModes[i];
                    if (c > highestCem) highestCem = c;
                    if (c < lowestCem) lowestCem = c;
                }

                if (highestCem > 15u)
                    return AstcError.InvalidCem;

                // Ensure the CEM range is contiguous
                if ((highestCem >> 2) > 1u + (lowestCem >> 2))
                    return AstcError.CemClassSpan;

                // See tables 79/80
                uint encodedCem = (uint)logBlock.ColorEndpointModes[0] << 2;
                // The suboptimal flag forces the multi-partition CEM form even if the CEMs are all equal,
                // which can lower the endpoint BISE range (fewer remaining bits).
                if (lowestCem != highestCem || logBlock.UsesSuboptimalCemEncoding)
                {
                    uint minClass = 1u + (lowestCem >> 2);
                    encodedCem = minClass < 3u ? minClass : 3u;
                    int baseClass = (int)(encodedCem & 3u) - 1;
                    // See the tables at 23.11 Color Endpoint Mode
                    for (uint j = 0u; j < numPartitions; j++)
                    {
                        uint cem = logBlock.ColorEndpointModes[(int)j];
                        int m = (int)(cem & 3u);
                        int c = (int)(cem >> 2) - baseClass;
                        if ((c & 1) != c)
                            return AstcError.CemClassSpan;
                        // c is 0 or 1 and m is 0..=3 here.
                        encodedCem |= ((uint)c << (int)(2u + j)) | ((uint)m << (int)(2u + numPartitions + 2u * j));
                    }

                    totalExtraBits = 3u * numPartitions - 4u;
                    if (totalWeightBits + totalExtraBits > 128u)
                        return AstcError.NotEnoughBits;

                    uint cemBitPos = 128u - totalWeightBits - totalExtraBits;
                    Bise.AstcSetBits(phys, ref cemBitPos, encodedCem >> 6, totalExtraBits);
                    if (hasStats)
                        stats.HeaderBits = unchecked(stats.HeaderBits + totalExtraBits);
                }

                Bise.AstcSetBits(phys, ref bitPos, encodedCem & 0x3Fu, 6u);
                if (hasStats)
                    stats.HeaderBits = unchecked(stats.HeaderBits + 6u);
            }
            else
            {
                if (logBlock.UsesSuboptimalCemEncoding)
                {
                    // No multi-partition CEM form exists for one partition.
                    return AstcError.SuboptimalSinglePartition;
                }
                if (logBlock.PartitionId != 0)
                    return AstcError.InvalidPartitionId;
                if (logBlock.ColorEndpointModes[0] > 15)
                    return AstcError.InvalidCem;

                Bise.AstcSetBits(phys, ref bitPos, logBlock.ColorEndpointModes[0], 4u);
                if (hasStats)
                    stats.HeaderBits = unchecked(stats.HeaderBits + 4u);
            }

            if (logBlock.DualPlane)
            {
                if (numPartitions > 3u)
                    return AstcError.DualPlaneFourPartitions;
                totalExtraBits += 2u;
                uint ccsBitPos = 128u - totalWeightBits - totalExtraBits;
                Bise.AstcSetBits(phys, ref ccsBitPos, logBlock.ColorComponentSelector, 2u);
                if (hasStats)
                    stats.HeaderBits = unchecked(stats.HeaderBits + 2u);
            }

            uint totalConfigBits = bitPos + totalExtraBits;
            long numRemainingBits = 128L - (long)totalConfigBits - (long)totalWeightBits;
            if (numRemainingBits < 0L)
                return AstcError.NotEnoughBits;

            uint totalCemVals = 0u;
            for (int i = 0; i < np; i++)
                totalCemVals += AstcConstants.GetNumCemValues(logBlock.ColorEndpointModes[i]);
            if (totalCemVals > AstcConstants.MAX_ENDPOINT_VALS)
                return AstcError.TooManyEndpointValues;

            if ((packFlags & PackFlags.VALIDATE_EARLY_OUT_AT_ENDPOINT_ISE_CHECKS) != 0)
            {
                blk = AstcBlock.FromBytes(phys);
                return AstcError.None;
            }

            int endpointIseRange = Unpack.DeriveEndpointIseRange(totalCemVals, (int)numRemainingBits);
            // 23.24 Illegal Encodings: [0,5] is the minimum ISE encoding for endpoints
            if (endpointIseRange < (int)AstcConstants.FIRST_VALID_ENDPOINT_ISE_RANGE)
                return AstcError.EndpointRangeTooLow;
            uint er = (uint)endpointIseRange;

            // Ensure the caller used the right endpoint ISE range.
            if (logBlock.EndpointIseRange != er)
            {
                expectedEndpointRange = (byte)er;
                return AstcError.EndpointRangeMismatch;
            }

            int eptBits = AstcConstants.GetIseSequenceBits((int)totalCemVals, endpointIseRange) ?? 0;
            if (hasStats)
            {
                unchecked
                {
                    stats.EndpointBits += (uint)eptBits;
                    stats.WeightBits += totalWeightBits;
                }
            }

            if ((packFlags & PackFlags.VALIDATE_SKIP_FINAL_ENDPOINT_WEIGHT_PACKING) != 0)
            {
                blk = AstcBlock.FromBytes(phys);
                return AstcError.None;
            }

            ReadOnlySpan<byte> endpoints = logBlock.Endpoints.AsSpan(0, (int)totalCemVals);
            ReadOnlySpan<byte> weights = logBlock.Weights.AsSpan(0, (int)totalGridWeights);
            uint wr = logBlock.WeightIseRange;
            if (!ValuesInRange(endpoints, er) || !ValuesInRange(weights, wr))
                return AstcError.ValueOutOfRange;

            // Pack the endpoints forwards
            AstcError encErr = Bise.EncodeBiseQuiet(phys, endpoints, bitPos, (int)er);
            if (encErr != AstcError.None)
                return encErr;

            // Pack the weights backwards: OR in the 128-bit bit reversal of their stream
            Span<byte> weightData = stackalloc byte[16];
            encErr = Bise.EncodeBiseQuiet(weightData, weights, 0u, (int)wr);
            if (encErr != AstcError.None)
                return encErr;

            Uint128 physU128 = Uint128.FromLeBytes(phys);
            Uint128 weightRev = Uint128.FromLeBytes(weightData).GetReversedBits();
            blk = AstcBlock.FromUint128(physU128 | weightRev);
            return AstcError.None;
        }

        /// <summary>
        /// Streamlined packer body for XUASTC LDR logical blocks: builds the header in a 128-bit accumulator,
        /// uses the block's endpoint ISE range directly, and packs via <see cref="Bise.EncodeBiseAcc128"/>.
        /// Validates the exact Debug-asserted C++ contract (SPEC A.8.5 checks 1-8) in C++ order, returning
        /// <see cref="AstcError.StreamlinedContract"/> with the failing <paramref name="check"/> (or
        /// <see cref="AstcError.UnencodableBlockMode"/> if <see cref="BlockMode.GetConfigBits"/> fails).
        /// Non-asserting, exposed for cross-checks and data-driven callers.
        /// C++: <c>astc_helpers::pack_astc_block_xuastc_ldr_internal</c> (<c>basisu_astc_helpers.h</c>) &amp;
        /// <c>transcoder/basisu_astc_pack.inl</c> | Rust: <c>pack::pack_astc_block_xuastc_ldr_internal</c>
        /// </summary>
        public static AstcError PackAstcBlockXuastcLdrInternal(
            LogAstcBlock logBlock,
            out AstcBlock blk,
            out StreamlinedCheck check)
        {
            blk = default;
            check = StreamlinedCheck.None;

            // Check 1 (basisu_astc_helpers.h)
            if (logBlock.ErrorFlag || logBlock.SolidColorFlagHdr || logBlock.UsesSuboptimalCemEncoding)
            {
                check = StreamlinedCheck.Flags;
                return AstcError.StreamlinedContract;
            }

            if (logBlock.SolidColorFlagLdr)
            {
                PackVoidExtentLdr(
                    logBlock.SolidColor[0], logBlock.SolidColor[1],
                    logBlock.SolidColor[2], logBlock.SolidColor[3],
                    out blk);
                return AstcError.None;
            }

            uint numParts = logBlock.NumPartitions;
            byte cem = logBlock.ColorEndpointModes[0];
            // Check 2 (basisu_astc_helpers.h)
            if (numParts < 1u || numParts > AstcConstants.MAX_PARTITIONS || cem > 15)
            {
                check = StreamlinedCheck.PartitionsOrCems;
                return AstcError.StreamlinedContract;
            }
            for (int i = 1; i < (int)numParts; i++)
            {
                if (logBlock.ColorEndpointModes[i] != cem)
                {
                    check = StreamlinedCheck.PartitionsOrCems;
                    return AstcError.StreamlinedContract;
                }
            }

            // Check 3 (basisu_astc_helpers.h)
            uint wr = logBlock.WeightIseRange;
            uint er = logBlock.EndpointIseRange;
            if (wr > AstcConstants.LAST_VALID_WEIGHT_ISE_RANGE
                || er < AstcConstants.FIRST_VALID_ENDPOINT_ISE_RANGE
                || er > AstcConstants.LAST_VALID_ENDPOINT_ISE_RANGE)
            {
                check = StreamlinedCheck.IseRanges;
                return AstcError.StreamlinedContract;
            }

            // Check 4 (basisu_astc_helpers.h)
            byte ccs = logBlock.ColorComponentSelector;
            if (logBlock.DualPlane ? (ccs > 3 || numParts > 3u) : (ccs != 0))
            {
                check = StreamlinedCheck.DualPlane;
                return AstcError.StreamlinedContract;
            }

            // Check 5 (basisu_astc_helpers.h)
            (uint totalGridWeights, int totalWeightBitsSigned) = Unpack.GridWeightCounts(logBlock);
            uint totalCemVals = numParts * AstcConstants.GetNumCemValues(cem);
            if (totalGridWeights == 0u
                || totalGridWeights > AstcConstants.MAX_GRID_WEIGHTS
                || totalCemVals > AstcConstants.MAX_ENDPOINT_VALS)
            {
                check = StreamlinedCheck.Counts;
                return AstcError.StreamlinedContract;
            }

            // Check 6 (basisu_astc_helpers.h): weight bits in 24..=96 and endpoint range is the largest that fits.
            if (totalWeightBitsSigned < 24 || totalWeightBitsSigned > 96)
            {
                check = StreamlinedCheck.EndpointRangeNotDerived;
                return AstcError.StreamlinedContract;
            }
            int numRemainingBits = 128 - (numParts > 1u ? 29 : 17) - (logBlock.DualPlane ? 2 : 0) - totalWeightBitsSigned;
            if (Unpack.DeriveEndpointIseRange(totalCemVals, numRemainingBits) != (int)er)
            {
                check = StreamlinedCheck.EndpointRangeNotDerived;
                return AstcError.StreamlinedContract;
            }

            // Check 7 (basisu_astc_helpers.h via encoders)
            ReadOnlySpan<byte> endpoints = logBlock.Endpoints.AsSpan(0, (int)totalCemVals);
            ReadOnlySpan<byte> weights = logBlock.Weights.AsSpan(0, (int)totalGridWeights);
            if (!ValuesInRange(endpoints, er) || !ValuesInRange(weights, wr))
            {
                check = StreamlinedCheck.ValueOutOfRange;
                return AstcError.StreamlinedContract;
            }

            // Block mode (11 bits): weight grid dimensions, weight ISE range, dual plane
            AstcError cfgErr = BlockMode.GetConfigBits(logBlock, out uint configBits);
            if (cfgErr != AstcError.None)
                return cfgErr;

            // Check 8 (basisu_astc_helpers.h): partition id
            uint pid = logBlock.PartitionId;
            if (numParts > 1u ? (pid >= AstcConstants.NUM_PARTITION_PATTERNS) : (pid != 0u))
            {
                check = StreamlinedCheck.PartitionId;
                return AstcError.StreamlinedContract;
            }

            unchecked
            {
                // Partition count - 1 (2 bits)
                ulong lo = (ulong)configBits | ((ulong)(numParts - 1u) << 11);
                ulong hi = 0ul;
                uint bitPos;
                if (numParts > 1u)
                {
                    // Partition seed (10 bits), then 6-bit CEM field (selector 00 + 4-bit CEM).
                    lo |= ((ulong)pid << 13) | ((ulong)cem << 25);
                    bitPos = 29u;
                }
                else
                {
                    // CEM (4 bits)
                    lo |= (ulong)cem << 13;
                    bitPos = 17u;
                }

                uint totalWeightBits = (uint)totalWeightBitsSigned;
                if (logBlock.DualPlane)
                {
                    // Colour component selector (2 bits), just below the weights
                    Bise.AstcAcc128Insert(ref lo, ref hi, 128u - totalWeightBits - 2u, (ulong)(ccs & 3));
                }

                // Pack the endpoints forwards, after the header
                if (!Bise.TryGetRangeBitsAndGroup(er, out uint en, out int eg))
                    return AstcError.InvalidIseRange;
                uint dummyStats = 0u;
                Bise.EncodeBiseAcc128(ref lo, ref hi, endpoints, bitPos, en, eg, ref dummyStats, false);

                // Pack the weights backwards: bit k of the weight stream goes to block bit 127 - k
                if (!Bise.TryGetRangeBitsAndGroup(wr, out uint wn, out int wg))
                    return AstcError.InvalidIseRange;
                ulong weightLo = 0ul;
                ulong weightHi = 0ul;
                Bise.EncodeBiseAcc128(ref weightLo, ref weightHi, weights, 0u, wn, wg, ref dummyStats, false);

                lo |= Bise.RevQword(weightHi);
                hi |= Bise.RevQword(weightLo);

                blk = new AstcBlock(lo, hi);
                return AstcError.None;
            }
        }

        /// <summary>
        /// Streamlined XUASTC LDR packer writing directly into a 16-byte <see cref="Span{Byte}"/>
        /// (throws upfront if <paramref name="dst"/> is shorter than 16 bytes).
        /// </summary>
        public static AstcError PackAstcBlockXuastcLdrInternal(
            LogAstcBlock logBlock,
            Span<byte> dst,
            out StreamlinedCheck check)
        {
            if (dst.Length < 16)
                throw new ArgumentException("Destination span must have length >= 16.", nameof(dst));
            AstcError err = PackAstcBlockXuastcLdrInternal(logBlock, out AstcBlock blk, out check);
            if (err == AstcError.None)
                blk.CopyTo(dst);
            return err;
        }

        /// <summary>
        /// Streamlined packer for XUASTC LDR logical blocks (bit-exact match with
        /// <see cref="PackAstcBlock(LogAstcBlock, out AstcBlock, PackFlags)"/> wherever its contract holds).
        /// Debug builds assert on <see cref="AstcError.StreamlinedContract"/>; Release builds return the error.
        /// C++: <c>astc_helpers::pack_astc_block_xuastc_ldr</c> (<c>basisu_astc_helpers.h</c>) &amp;
        /// <c>transcoder/basisu_astc_pack.inl</c> | Rust: <c>pack::pack_astc_block_xuastc_ldr</c>
        /// </summary>
        public static AstcError PackAstcBlockXuastcLdr(LogAstcBlock logBlk, out AstcBlock blk)
        {
            AstcError r = PackAstcBlockXuastcLdrInternal(logBlk, out blk, out _);
            AstcConstants.AssertNoCallerError(r, nameof(PackAstcBlockXuastcLdr), e => e == AstcError.StreamlinedContract);
            return r;
        }
    }
}
