// Unpack.cs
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

// C++: transcoder/basisu_astc_helpers.h (is_half_inf_or_nan, decode_void_extent, unpack_block)
// Rust: rust/xuastc-dec/src/astc_helpers/unpack.rs

using System;
using System.Diagnostics;
using System.Runtime.CompilerServices;

namespace BasisUniversal.AstcHelpers
{
    /// <summary>
    /// Physical -&gt; logical ASTC block unpacking (<see cref="UnpackBlock(in AstcBlock, LogAstcBlock, uint, uint, bool)"/>)
    /// and void-extent decoding (<see cref="DecodeVoidExtent"/>).
    /// C++: <c>transcoder/basisu_astc_helpers.h</c> | Rust: <c>astc_helpers/unpack.rs</c>
    /// </summary>
    public static class Unpack
    {
        /// <summary>
        /// True if the IEEE-754 binary16 half-float bit pattern <paramref name="v"/> is an infinity or NaN
        /// (exponent bits 14..10 all set).
        /// C++: <c>astc_helpers::is_half_inf_or_nan</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>unpack::is_half_inf_or_nan</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool IsHalfInfOrNan(ushort v) => BlockMode.IsHalfInfOrNan(v);

        /// <summary>
        /// Decodes a void-extent block (block mode <c>0x1FC</c> in bits 8..0): checks reserved bits 11..10 and
        /// the four 13-bit extent coordinates, sets the LDR or HDR solid flag (bit 9) and raw 16-bit colour,
        /// then (if HDR and <paramref name="rejectVoidExtentNanInfs"/>) rejects Inf / NaN components after storing
        /// the flag and colour (matching C++ order).
        /// C++: <c>astc_helpers::decode_void_extent</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>unpack::decode_void_extent</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static AstcError DecodeVoidExtent(in Uint128 blkBits, LogAstcBlock logBlk, bool rejectVoidExtentNanInfs) =>
            BlockMode.DecodeVoidExtent(in blkBits, logBlk, rejectVoidExtentNanInfs);

        /// <summary>
        /// The largest endpoint ISE range <c>k</c> in 20, 19, ..., 1 whose sequence of <paramref name="totalCemVals"/> values
        /// fits in <paramref name="numRemainingBits"/> (<c>-1</c> if none). Shared by <see cref="Unpack"/> and <see cref="Pack"/>.
        /// C++: <c>basisu_astc_helpers.h</c> | Rust: <c>unpack::derive_endpoint_ise_range</c>
        /// </summary>
        internal static int DeriveEndpointIseRange(uint totalCemVals, int numRemainingBits)
        {
            int tcv = totalCemVals <= (uint)int.MaxValue ? (int)totalCemVals : int.MaxValue;
            for (int k = 20; k >= 1; k--)
            {
                int? bits = AstcConstants.GetIseSequenceBits(tcv, k);
                if (bits.HasValue && bits.Value <= numRemainingBits)
                    return k;
            }
            return -1;
        }

        /// <summary>
        /// The weight count and weight bits of a logical block's grid (<c>(dual ? 2 : 1) * W * H</c>).
        /// Values come from <c>byte</c> fields so the product is at most <c>2 * 255 * 255</c> and cannot overflow.
        /// Returns <c>WeightBits = -1</c> if <c>WeightIseRange</c> is out of range.
        /// Rust: <c>unpack::grid_weight_counts</c>
        /// </summary>
        internal static (uint TotalWeights, int WeightBits) GridWeightCounts(LogAstcBlock logBlk)
        {
            uint total = (logBlk.DualPlane ? 2u : 1u) * (uint)logBlk.GridWidth * (uint)logBlk.GridHeight;
            int bits = AstcConstants.GetIseSequenceBits((int)total, logBlk.WeightIseRange) ?? -1;
            return (total, bits);
        }

        /// <summary>
        /// Decodes a 16-byte physical ASTC block into <paramref name="logBlk"/>.
        /// <paramref name="blkWidth"/> / <paramref name="blkHeight"/> (one of the 14 ASTC sizes) validate the weight grid.
        /// On success <see cref="LogAstcBlock.ErrorFlag"/> is <c>false</c> and unused endpoint/weight entries are 0.
        /// Debug builds assert on caller parameter error (<see cref="AstcError.InvalidBlockSize"/>); data errors never assert.
        /// C++: <c>astc_helpers::unpack_block</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>unpack::unpack_block</c>
        /// </summary>
        public static AstcError UnpackBlock(
            in AstcBlock astcBlock,
            LogAstcBlock logBlk,
            uint blkWidth,
            uint blkHeight,
            bool rejectVoidExtentNanInfs)
        {
            AstcError r = UnpackBlockQuiet(in astcBlock, logBlk, blkWidth, blkHeight, rejectVoidExtentNanInfs);
            AstcConstants.AssertNoCallerError(r, nameof(UnpackBlock), e => e == AstcError.InvalidBlockSize);
            return r;
        }

        /// <summary>
        /// Span overload of <see cref="UnpackBlock(in AstcBlock, LogAstcBlock, uint, uint, bool)"/> accepting 16 physical block bytes.
        /// Debug builds assert on caller parameter errors (<see cref="AstcError.InvalidBlockSize"/>, <see cref="AstcError.BufferTooSmall"/>).
        /// C++: <c>astc_helpers::unpack_block</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>unpack::unpack_block</c>
        /// </summary>
        public static AstcError UnpackBlock(
            ReadOnlySpan<byte> astcBlock,
            LogAstcBlock logBlk,
            uint blkWidth,
            uint blkHeight,
            bool rejectVoidExtentNanInfs)
        {
            AstcError r = UnpackBlockQuiet(astcBlock, logBlk, blkWidth, blkHeight, rejectVoidExtentNanInfs);
            AstcConstants.AssertNoCallerError(
                r,
                nameof(UnpackBlock),
                e => e == AstcError.InvalidBlockSize || e == AstcError.BufferTooSmall);
            return r;
        }

        /// <summary>
        /// Non-asserting span overload of <see cref="UnpackBlockQuiet(in AstcBlock, LogAstcBlock, uint, uint, bool)"/>.
        /// Returns <see cref="AstcError.BufferTooSmall"/> if <paramref name="astcBlock"/> has fewer than 16 bytes.
        /// C++: <c>astc_helpers::unpack_block</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>unpack::unpack_block_quiet</c>
        /// </summary>
        public static AstcError UnpackBlockQuiet(
            ReadOnlySpan<byte> astcBlock,
            LogAstcBlock logBlk,
            uint blkWidth,
            uint blkHeight,
            bool rejectVoidExtentNanInfs)
        {
            if (astcBlock.Length < 16)
                return AstcError.BufferTooSmall;
            AstcBlock blk = AstcBlock.FromBytes(astcBlock);
            return UnpackBlockQuiet(in blk, logBlk, blkWidth, blkHeight, rejectVoidExtentNanInfs);
        }

        /// <summary>
        /// Non-asserting variant of <see cref="UnpackBlock(in AstcBlock, LogAstcBlock, uint, uint, bool)"/>
        /// (identical results, never <c>Debug.Assert</c>s on its inputs), for data-driven paths and cross-checks.
        /// C++: <c>astc_helpers::unpack_block</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>unpack::unpack_block_quiet</c>
        /// </summary>
        public static AstcError UnpackBlockQuiet(
            in AstcBlock astcBlock,
            LogAstcBlock logBlk,
            uint blkWidth,
            uint blkHeight,
            bool rejectVoidExtentNanInfs)
        {
            if (!BlockMode.IsValidBlockSize(blkWidth, blkHeight))
                return AstcError.InvalidBlockSize;

            logBlk.Clear();
            logBlk.ErrorFlag = true;

            Uint128 bits = astcBlock.ToUint128();
            Uint128 revBits = bits.GetReversedBits();

            AstcError err = BlockMode.DecodeConfig(in bits, logBlk, rejectVoidExtentNanInfs);
            if (err != AstcError.None)
                return err;

            if (logBlk.SolidColorFlagHdr || logBlk.SolidColorFlagLdr)
            {
                // Void extent
                logBlk.ErrorFlag = false;
                return AstcError.None;
            }

            // Check grid dimensions
            if (logBlk.GridWidth > blkWidth || logBlk.GridHeight > blkHeight)
                return AstcError.GridExceedsBlock;

            (uint totalGridWeights, int totalWeightBitsSigned) = GridWeightCounts(logBlk);
            // 18.24 Illegal Encodings
            if (totalGridWeights == 0u
                || totalGridWeights > AstcConstants.MAX_GRID_WEIGHTS
                || totalWeightBitsSigned < 24
                || totalWeightBitsSigned > 96)
            {
                return AstcError.InvalidWeightCount;
            }

            uint totalWeightBits = (uint)totalWeightBitsSigned; // 24..=96
            uint endOfWeightBitOfs = 128u - totalWeightBits;
            uint totalExtraBits = 0u;

            // Right before the weight bits there may be extra CEM bits, then the 2 CCS bits if dual plane.
            // bits 12..11 + 1 is 1..=4: byte conversion is exact.
            uint numPartitions = bits.GetBits(11u, 2u) + 1u;
            logBlk.NumPartitions = (byte)numPartitions;
            int np = (int)numPartitions;

            if (numPartitions == 1u)
            {
                logBlk.ColorEndpointModes[0] = (byte)bits.GetBits(13u, 4u); // read the CEM bits
            }
            else
            {
                // 2 or more partitions
                if (logBlk.DualPlane && numPartitions == 4u)
                    return AstcError.DualPlaneFourPartitions;

                logBlk.PartitionId = (ushort)bits.GetBits(13u, 10u);
                uint cemBits = bits.GetBits(23u, 6u);
                if ((cemBits & 3u) == 0u)
                {
                    // All CEMs the same
                    byte cem = (byte)(cemBits >> 2);
                    for (int i = 0; i < np; i++)
                        logBlk.ColorEndpointModes[i] = cem;
                }
                else
                {
                    // CEMs different, but within up to 2 adjacent classes
                    uint firstCemIndex = ((cemBits & 3u) - 1u) * 4u;
                    totalExtraBits = 3u * numPartitions - 4u;
                    if (totalWeightBits + totalExtraBits > 128u)
                        return AstcError.NotEnoughBits;

                    uint cemBitPos = endOfWeightBitOfs - totalExtraBits;
                    Span<uint> c = stackalloc uint[4];
                    Span<uint> m = stackalloc uint[4];
                    cemBits >>= 2;
                    for (int i = 0; i < np; i++)
                    {
                        c[i] = cemBits & 1u;
                        cemBits >>= 1;
                    }

                    if (numPartitions == 2u)
                    {
                        m[0] = cemBits & 3u;
                        m[1] = bits.NextBits(ref cemBitPos, 2u);
                    }
                    else if (numPartitions == 3u)
                    {
                        m[0] = cemBits & 1u;
                        m[0] |= bits.NextBits(ref cemBitPos, 1u) << 1;
                        m[1] = bits.NextBits(ref cemBitPos, 2u);
                        m[2] = bits.NextBits(ref cemBitPos, 2u);
                    }
                    else
                    {
                        for (int i = 0; i < 4; i++)
                            m[i] = bits.NextBits(ref cemBitPos, 2u);
                    }

                    Debug.Assert(cemBitPos == endOfWeightBitOfs);

                    for (int i = 0; i < np; i++)
                    {
                        // firstCemIndex <= 8, c[i] <= 1, m[i] <= 3: at most 15.
                        logBlk.ColorEndpointModes[i] = (byte)(firstCemIndex + c[i] * 4u + m[i]);
                    }

                    // All equal: the block used a suboptimal CEM encoding, which can force a lower endpoint BISE range.
                    byte first = logBlk.ColorEndpointModes[0];
                    bool allEqual = true;
                    for (int i = 1; i < np; i++)
                    {
                        if (logBlk.ColorEndpointModes[i] != first)
                        {
                            allEqual = false;
                            break;
                        }
                    }
                    logBlk.UsesSuboptimalCemEncoding = allEqual;
                }
            }

            // Now we have all the CEM indices.
            if (logBlk.DualPlane)
            {
                // Read the CCS bits, beneath any CEM bits
                totalExtraBits += 2u;
                if (totalExtraBits > endOfWeightBitOfs)
                    return AstcError.NotEnoughBits;
                uint ccsBitPos = endOfWeightBitOfs - totalExtraBits;
                logBlk.ColorComponentSelector = (byte)bits.GetBits(ccsBitPos, 2u);
            }

            // config + num_parts, then the CEM bits (1 partition) or part_id + CEM bits
            uint configBitPos = numPartitions == 1u ? (11u + 2u + 4u) : (11u + 2u + 10u + 6u);
            // config + num_parts + total_extra_bits (CEM extra + CCS); all values <= 128.
            uint totalConfigBits = configBitPos + totalExtraBits;
            long numRemainingBits = 128L - (long)totalConfigBits - (long)totalWeightBits;
            if (numRemainingBits < 0L)
                return AstcError.NotEnoughBits;

            uint totalCemVals = 0u;
            for (int i = 0; i < np; i++)
                totalCemVals += AstcConstants.GetNumCemValues(logBlk.ColorEndpointModes[i]);
            if (totalCemVals > AstcConstants.MAX_ENDPOINT_VALS)
                return AstcError.TooManyEndpointValues;

            // Infer the endpoint ISE range from the number of values and the remaining bits.
            int endpointIseRange = DeriveEndpointIseRange(totalCemVals, (int)numRemainingBits);
            // 23.24 Illegal Encodings: [0,5] is the minimum ISE encoding for endpoints
            if (endpointIseRange < (int)AstcConstants.FIRST_VALID_ENDPOINT_ISE_RANGE)
                return AstcError.EndpointRangeTooLow;
            uint er = (uint)endpointIseRange;
            logBlk.EndpointIseRange = (byte)er;

            // Decode the endpoints forwards in the block, the grid weights backwards (from the bit-reversed block).
            err = Bise.DecodeBiseU128Quiet(er, logBlk.Endpoints.AsSpan(0, (int)totalCemVals), in bits, configBitPos);
            if (err != AstcError.None)
                return err;

            err = Bise.DecodeBiseU128Quiet(
                logBlk.WeightIseRange,
                logBlk.Weights.AsSpan(0, (int)totalGridWeights),
                in revBits,
                0u);
            if (err != AstcError.None)
                return err;

            logBlk.ErrorFlag = false;
            return AstcError.None;
        }
    }
}
