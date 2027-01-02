// Bise.cs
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

// C++: transcoder/basisu_astc_helpers.h (encode_bise, encode_bise_fast, decode_bise, rev_dword, rev_qword)
// Rust: rust/xuastc-dec/src/astc_helpers/bise.rs

using System;
using System.Buffers.Binary;
using System.Diagnostics;
using System.Runtime.CompilerServices;

namespace BasisUniversal.AstcHelpers
{
    /// <summary>
    /// Bounded Integer Sequence Encoding (BISE): reference encoder (<see cref="EncodeBise(Span{byte}, ReadOnlySpan{byte}, uint, int)"/>),
    /// independent 128-bit accumulator encoder (<see cref="EncodeBiseFast(Span{byte}, ReadOnlySpan{byte}, uint, int)"/>),
    /// decoder (<see cref="DecodeBise"/> / <see cref="DecodeBiseU128"/>), and bit-reversal helpers.
    /// C++: <c>transcoder/basisu_astc_helpers.h</c> | Rust: <c>astc_helpers/bise.rs</c>
    /// </summary>
    public static class Bise
    {
        /// <summary>C++: <c>s_muls</c> in <c>astc_encode_trits</c> (basisu_astc_helpers.h) | Rust: <c>ASTC_ENCODE_TRITS_MULS</c>.</summary>
        private static readonly uint[] ASTC_ENCODE_TRITS_MULS = { 1, 3, 9, 27, 81 };

        /// <summary>C++: <c>s_muls</c> in <c>astc_encode_quints</c> (basisu_astc_helpers.h) | Rust: <c>ASTC_ENCODE_QUINTS_MULS</c>.</summary>
        private static readonly uint[] ASTC_ENCODE_QUINTS_MULS = { 1, 5, 25 };

        /// <summary>C++: <c>s_t_bits</c> in <c>decode_trit_block</c> (basisu_astc_helpers.h) | Rust: <c>DECODE_TRIT_BLOCK_T_BITS</c>.</summary>
        internal static readonly uint[] DECODE_TRIT_BLOCK_T_BITS = { 2, 2, 1, 2, 1 };

        /// <summary>C++: <c>s_t_bits</c> in <c>decode_quint_block</c> (basisu_astc_helpers.h) | Rust: <c>DECODE_QUINT_BLOCK_T_BITS</c>.</summary>
        internal static readonly uint[] DECODE_QUINT_BLOCK_T_BITS = { 3, 2, 2 };

        /// <summary>Encoders write into 20 bytes; positions 128..160 are discarded (C++ <c>uint32_t temp[5]</c>).</summary>
        private const int ENCODE_TEMP_BYTES = 20;

        /// <summary>
        /// Reverses the 32 bits of <paramref name="bits"/>.
        /// C++: <c>astc_helpers::rev_dword</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>bise::rev_dword</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint RevDword(uint bits) => DetOps.BitReverse32(bits);

        /// <summary>
        /// Reverses the 64 bits of <paramref name="bits"/>.
        /// C++: <c>astc_helpers::rev_qword</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>bise::rev_qword</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static ulong RevQword(ulong bits) => DetOps.BitReverse64(bits);

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static bool TryGetRangeRow(uint range, out uint bits, out bool trits, out bool quints)
        {
            if (range >= AstcConstants.TOTAL_ISE_RANGES)
            {
                bits = 0;
                trits = false;
                quints = false;
                return false;
            }
            var row = AstcTables.s_iseRangeTable[(int)range];
            bits = (uint)row.Bits;
            trits = row.Trits != 0;
            quints = row.Quints != 0;
            return true;
        }

        /// <summary>Returns <c>(bits per value, group size)</c> for a valid ISE range (internal helper for packers).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        internal static bool TryGetRangeBitsAndGroup(uint range, out uint n, out int groupSize)
        {
            if (!TryGetRangeRow(range, out n, out bool t, out bool q))
            {
                groupSize = 0;
                return false;
            }
            groupSize = t ? 5 : (q ? 3 : 1);
            return true;
        }

        private static AstcError CheckEncodeContract(
            Span<byte> dst,
            ReadOnlySpan<byte> srcVals,
            uint bitPos,
            int range,
            out uint n,
            out int groupSize)
        {
            n = 0;
            groupSize = 1;
            if (dst.Length < 16)
                return AstcError.BufferTooSmall;
            if (range < 0 || !TryGetRangeRow((uint)range, out n, out bool trits, out bool quints))
                return AstcError.InvalidIseRange;

            uint? levelsOpt = AstcConstants.GetIseLevels((uint)range);
            if (!levelsOpt.HasValue)
                return AstcError.InvalidIseRange;
            uint levels = levelsOpt.Value;

            for (int i = 0; i < srcVals.Length; i++)
            {
                if (srcVals[i] >= levels)
                    return AstcError.ValueOutOfRange;
            }

            groupSize = trits ? 5 : (quints ? 3 : 1);

            ulong count = (ulong)srcVals.Length;
            ulong gs = (ulong)groupSize;
            ulong groupBits = groupSize == 5 ? (5ul * n + 8ul) : (groupSize == 3 ? (3ul * n + 7ul) : n);
            ulong numGroups = count == 0ul ? 0ul : ((count - 1ul) / gs + 1ul);
            ulong totalBits = numGroups * groupBits;
            if (totalBits > 0ul && ((ulong)bitPos + totalBits > 160ul))
                return AstcError.BufferTooSmall;

            return AstcError.None;
        }

        /// <summary>
        /// ORs a 1..=9-bit <paramref name="code"/> into <paramref name="dst"/> at <paramref name="bitOffset"/> and advances it.
        /// C++: <c>astc_helpers::astc_set_bits_1_to_9</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>astc_set_bits_1_to_9</c>
        /// </summary>
        private static void AstcSetBits1To9(Span<byte> dst, ref uint bitOffset, uint code, uint codesize)
        {
            Debug.Assert(codesize <= 9u);
            if (codesize != 0u)
            {
                unchecked
                {
                    uint byteBitOffset = bitOffset & 7u;
                    uint val = code << (int)byteBitOffset;
                    int index = (int)(bitOffset >> 3);
                    Debug.Assert(index < dst.Length);
                    if ((uint)index < (uint)dst.Length)
                        dst[index] |= (byte)(val & 0xFFu);
                    if (codesize > 8u - byteBitOffset)
                    {
                        if ((uint)(index + 1) < (uint)dst.Length)
                            dst[index + 1] |= (byte)((val >> 8) & 0xFFu);
                    }
                    bitOffset += codesize;
                }
            }
        }

        /// <summary>
        /// Bits <paramref name="low"/>..=<paramref name="high"/> of <paramref name="bits"/>.
        /// C++: <c>astc_helpers::astc_extract_bits</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>astc_extract_bits</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static uint AstcExtractBits(uint bits, uint low, uint high) =>
            (bits >> (int)low) & ((1u << (int)(high - low + 1u)) - 1u);

        /// <summary>
        /// ORs the low <paramref name="totalBits"/> (&lt;= 31) bits of <paramref name="value"/> into <paramref name="output"/>
        /// at <paramref name="bitPos"/>, byte by byte (endian safe).
        /// C++: <c>astc_helpers::astc_set_bits</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>astc_set_bits</c>
        /// </summary>
        internal static void AstcSetBits(Span<byte> output, ref uint bitPos, uint value, uint totalBits)
        {
            Debug.Assert(totalBits <= 31u && value < (1u << (int)totalBits));
            unchecked
            {
                while (totalBits != 0u)
                {
                    uint remInByte = 8u - (bitPos & 7u);
                    uint bitsToWrite = totalBits < remInByte ? totalBits : remInByte;
                    int idx = (int)(bitPos >> 3);
                    Debug.Assert((uint)idx < (uint)output.Length);
                    if ((uint)idx < (uint)output.Length)
                        output[idx] |= (byte)((value << (int)(bitPos & 7u)) & 0xFFu);
                    bitPos += bitsToWrite;
                    totalBits -= bitsToWrite;
                    value >>= (int)bitsToWrite;
                }
            }
        }

        /// <summary>
        /// Encodes one group of 3 values (quint ranges) with <paramref name="n"/> bits each: <c>3n + 7</c> bits.
        /// C++: <c>astc_helpers::astc_encode_quints</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>astc_encode_quints</c>
        /// </summary>
        private static void AstcEncodeQuints(
            Span<byte> output,
            byte v0, byte v1, byte v2,
            ref uint bitPos,
            uint n,
            ref uint stats,
            bool hasStats)
        {
            unchecked
            {
                uint bitMask = (1u << (int)n) - 1u;
                int ni = (int)n;
                uint quints = ((uint)v0 >> ni) * ASTC_ENCODE_QUINTS_MULS[0]
                    + ((uint)v1 >> ni) * ASTC_ENCODE_QUINTS_MULS[1]
                    + ((uint)v2 >> ni) * ASTC_ENCODE_QUINTS_MULS[2];
                Debug.Assert(quints < 125u);
                uint t = quints < 125u ? AstcTables.s_astcQuintEncode[(int)quints] : 0u;
                uint b0 = (uint)v0 & bitMask;
                uint b1 = (uint)v1 & bitMask;
                uint b2 = (uint)v2 & bitMask;

                uint packed = b0
                    | (AstcExtractBits(t, 0, 2) << ni)
                    | (b1 << (3 + ni))
                    | (AstcExtractBits(t, 3, 4) << (3 + ni * 2))
                    | (b2 << (5 + ni * 2))
                    | (AstcExtractBits(t, 5, 6) << (5 + ni * 3));
                AstcSetBits(output, ref bitPos, packed, 7u + n * 3u);
                if (hasStats)
                    stats += n * 3u + 7u;
            }
        }

        /// <summary>
        /// Encodes one group of 5 values (trit ranges) with <paramref name="n"/> bits each: <c>5n + 8</c> bits.
        /// C++: <c>astc_helpers::astc_encode_trits</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>astc_encode_trits</c>
        /// </summary>
        private static void AstcEncodeTrits(
            Span<byte> output,
            byte v0, byte v1, byte v2, byte v3, byte v4,
            ref uint bitPos,
            uint n,
            ref uint stats,
            bool hasStats)
        {
            unchecked
            {
                uint bitMask = (1u << (int)n) - 1u;
                int ni = (int)n;
                uint trits = ((uint)v0 >> ni) * ASTC_ENCODE_TRITS_MULS[0]
                    + ((uint)v1 >> ni) * ASTC_ENCODE_TRITS_MULS[1]
                    + ((uint)v2 >> ni) * ASTC_ENCODE_TRITS_MULS[2]
                    + ((uint)v3 >> ni) * ASTC_ENCODE_TRITS_MULS[3]
                    + ((uint)v4 >> ni) * ASTC_ENCODE_TRITS_MULS[4];
                Debug.Assert(trits < 243u);
                uint t = trits < 243u ? AstcTables.s_astcTritEncode[(int)trits] : 0u;

                uint b0 = (uint)v0 & bitMask;
                uint b1 = (uint)v1 & bitMask;
                uint b2 = (uint)v2 & bitMask;
                uint b3 = (uint)v3 & bitMask;
                uint b4 = (uint)v4 & bitMask;

                AstcSetBits(
                    output,
                    ref bitPos,
                    b0 | (AstcExtractBits(t, 0, 1) << ni) | (b1 << (2 + ni)),
                    n * 2u + 2u);
                AstcSetBits(
                    output,
                    ref bitPos,
                    AstcExtractBits(t, 2, 3)
                        | (b2 << 2)
                        | (AstcExtractBits(t, 4, 4) << (2 + ni))
                        | (b3 << (3 + ni))
                        | (AstcExtractBits(t, 5, 6) << (3 + ni * 2))
                        | (b4 << (5 + ni * 2))
                        | (AstcExtractBits(t, 7, 7) << (5 + ni * 3)),
                    n * 3u + 6u);
                if (hasStats)
                    stats += n * 5u + 8u;
            }
        }

        /// <summary>
        /// Reference BISE encoder: packs <paramref name="srcVals"/> of range <paramref name="range"/> and ORs into <paramref name="dst"/> starting at <paramref name="bitPos"/>.
        /// C++: <c>astc_helpers::encode_bise</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>bise::encode_bise</c>
        /// </summary>
        public static AstcError EncodeBise(Span<byte> dst, ReadOnlySpan<byte> srcVals, uint bitPos, int range)
        {
            uint dummy = 0u;
            AstcError r = EncodeBiseInternal(dst, srcVals, bitPos, range, ref dummy, false);
            AstcConstants.AssertNoCallerError(r, nameof(EncodeBise), _ => true);
            return r;
        }

        /// <summary>Reference BISE encoder accumulating written bit count into <paramref name="stats"/>.</summary>
        public static AstcError EncodeBise(Span<byte> dst, ReadOnlySpan<byte> srcVals, uint bitPos, int range, ref uint stats)
        {
            AstcError r = EncodeBiseInternal(dst, srcVals, bitPos, range, ref stats, true);
            AstcConstants.AssertNoCallerError(r, nameof(EncodeBise), _ => true);
            return r;
        }

        /// <summary>Non-asserting variant of <see cref="EncodeBise(Span{byte}, ReadOnlySpan{byte}, uint, int)"/>.</summary>
        public static AstcError EncodeBiseQuiet(Span<byte> dst, ReadOnlySpan<byte> srcVals, uint bitPos, int range)
        {
            uint dummy = 0u;
            return EncodeBiseInternal(dst, srcVals, bitPos, range, ref dummy, false);
        }

        /// <summary>Non-asserting variant of <see cref="EncodeBise(Span{byte}, ReadOnlySpan{byte}, uint, int, ref uint)"/>.</summary>
        public static AstcError EncodeBiseQuiet(Span<byte> dst, ReadOnlySpan<byte> srcVals, uint bitPos, int range, ref uint stats)
        {
            return EncodeBiseInternal(dst, srcVals, bitPos, range, ref stats, true);
        }

        private static AstcError EncodeBiseInternal(
            Span<byte> dst,
            ReadOnlySpan<byte> srcVals,
            uint bitPos,
            int range,
            ref uint stats,
            bool hasStats)
        {
            AstcError err = CheckEncodeContract(dst, srcVals, bitPos, range, out uint numBits, out int groupSize);
            if (err != AstcError.None)
                return err;

            Span<byte> temp = stackalloc byte[ENCODE_TEMP_BYTES];
            if (groupSize > 1)
            {
                for (int i = 0; i < srcVals.Length; i += groupSize)
                {
                    if (groupSize == 5)
                    {
                        byte v0 = srcVals[i];
                        byte v1 = (i + 1 < srcVals.Length) ? srcVals[i + 1] : (byte)0;
                        byte v2 = (i + 2 < srcVals.Length) ? srcVals[i + 2] : (byte)0;
                        byte v3 = (i + 3 < srcVals.Length) ? srcVals[i + 3] : (byte)0;
                        byte v4 = (i + 4 < srcVals.Length) ? srcVals[i + 4] : (byte)0;
                        AstcEncodeTrits(temp, v0, v1, v2, v3, v4, ref bitPos, numBits, ref stats, hasStats);
                    }
                    else
                    {
                        byte v0 = srcVals[i];
                        byte v1 = (i + 1 < srcVals.Length) ? srcVals[i + 1] : (byte)0;
                        byte v2 = (i + 2 < srcVals.Length) ? srcVals[i + 2] : (byte)0;
                        AstcEncodeQuints(temp, v0, v1, v2, ref bitPos, numBits, ref stats, hasStats);
                    }
                }
            }
            else
            {
                for (int i = 0; i < srcVals.Length; i++)
                    AstcSetBits1To9(temp, ref bitPos, srcVals[i], numBits);
                if (hasStats)
                    stats = unchecked(stats + (uint)srcVals.Length * numBits);
            }

            for (int i = 0; i < 16; i++)
                dst[i] |= temp[i];

            return AstcError.None;
        }

        /// <summary>
        /// ORs <paramref name="v"/> (&lt; 2^40) into the 128-bit accumulator <c>(lo, hi)</c> at <paramref name="bitPos"/>;
        /// bits at positions &gt;= 128 are discarded.
        /// C++: <c>astc_helpers::astc_acc128_insert</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>astc_acc128_insert</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        internal static void AstcAcc128Insert(ref ulong lo, ref ulong hi, uint bitPos, ulong v)
        {
            Debug.Assert(v < (1ul << 40));
            if (bitPos < 64u)
            {
                lo |= v << (int)bitPos;
                hi |= (v >> 1) >> (int)(63u - bitPos);
            }
            else if (bitPos < 128u)
            {
                hi |= v << (int)(bitPos - 64u);
            }
        }

        /// <summary>
        /// The <c>5n + 8</c>-bit encoding of a group of 5 values as one integer.
        /// C++: <c>astc_helpers::astc_encode_trit_group</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>astc_encode_trit_group</c>
        /// </summary>
        private static ulong AstcEncodeTritGroup(byte v0, byte v1, byte v2, byte v3, byte v4, uint n)
        {
            unchecked
            {
                int ni = (int)n;
                uint bitMask = (1u << ni) - 1u;
                uint u0 = v0, u1 = v1, u2 = v2, u3 = v3, u4 = v4;
                uint trits = (u0 >> ni) + (u1 >> ni) * 3u + (u2 >> ni) * 9u + (u3 >> ni) * 27u + (u4 >> ni) * 81u;
                Debug.Assert(trits < 243u);
                uint t = trits < 243u ? AstcTables.s_astcTritEncode[(int)trits] : 0u;
                uint part0 = (u0 & bitMask) | ((t & 3u) << ni) | ((u1 & bitMask) << (2 + ni));
                uint part1 = ((t >> 2) & 3u)
                    | ((u2 & bitMask) << 2)
                    | (((t >> 4) & 1u) << (2 + ni))
                    | ((u3 & bitMask) << (3 + ni))
                    | (((t >> 5) & 3u) << (3 + ni * 2))
                    | ((u4 & bitMask) << (5 + ni * 2))
                    | ((t >> 7) << (5 + ni * 3));
                return (ulong)part0 | ((ulong)part1 << (ni * 2 + 2));
            }
        }

        /// <summary>
        /// The <c>3n + 7</c>-bit encoding of a group of 3 values as one integer.
        /// C++: <c>astc_helpers::astc_encode_quint_group</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>astc_encode_quint_group</c>
        /// </summary>
        private static uint AstcEncodeQuintGroup(byte v0, byte v1, byte v2, uint n)
        {
            unchecked
            {
                int ni = (int)n;
                uint bitMask = (1u << ni) - 1u;
                uint u0 = v0, u1 = v1, u2 = v2;
                uint quints = (u0 >> ni) + (u1 >> ni) * 5u + (u2 >> ni) * 25u;
                Debug.Assert(quints < 125u);
                uint t = quints < 125u ? AstcTables.s_astcQuintEncode[(int)quints] : 0u;
                return (u0 & bitMask)
                    | ((t & 7u) << ni)
                    | ((u1 & bitMask) << (3 + ni))
                    | (((t >> 3) & 3u) << (3 + ni * 2))
                    | ((u2 & bitMask) << (5 + ni * 2))
                    | ((t >> 5) << (5 + ni * 3));
            }
        }

        /// <summary>
        /// ORs the BISE encoding of <paramref name="srcVals"/> into <c>(lo, hi)</c> starting at <paramref name="bitPos"/>.
        /// C++: <c>astc_helpers::encode_bise_acc128</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>encode_bise_acc128</c>
        /// </summary>
        internal static void EncodeBiseAcc128(
            ref ulong lo,
            ref ulong hi,
            ReadOnlySpan<byte> srcVals,
            uint bitPos,
            uint n,
            int groupSize,
            ref uint stats,
            bool hasStats)
        {
            unchecked
            {
                ulong l = lo;
                ulong h = hi;
                int numVals = srcVals.Length;
                uint statBits;

                if (groupSize == 5 || groupSize == 3)
                {
                    uint groupBits = groupSize == 5 ? (n * 5u + 8u) : (n * 3u + 7u);
                    int numFullGroups = numVals / groupSize;
                    int numLeft = numVals % groupSize;
                    int idx = 0;

                    for (int g = 0; g < numFullGroups; g++, idx += groupSize)
                    {
                        ulong v = groupSize == 5
                            ? AstcEncodeTritGroup(srcVals[idx], srcVals[idx + 1], srcVals[idx + 2], srcVals[idx + 3], srcVals[idx + 4], n)
                            : (ulong)AstcEncodeQuintGroup(srcVals[idx], srcVals[idx + 1], srcVals[idx + 2], n);
                        AstcAcc128Insert(ref l, ref h, bitPos, v);
                        bitPos += groupBits;
                    }

                    if (numLeft != 0)
                    {
                        byte v0 = srcVals[idx];
                        byte v1 = (idx + 1 < numVals) ? srcVals[idx + 1] : (byte)0;
                        byte v2 = (idx + 2 < numVals) ? srcVals[idx + 2] : (byte)0;
                        byte v3 = (idx + 3 < numVals) ? srcVals[idx + 3] : (byte)0;
                        byte v4 = (idx + 4 < numVals) ? srcVals[idx + 4] : (byte)0;
                        ulong v = groupSize == 5
                            ? AstcEncodeTritGroup(v0, v1, v2, v3, v4, n)
                            : (ulong)AstcEncodeQuintGroup(v0, v1, v2, n);
                        AstcAcc128Insert(ref l, ref h, bitPos, v);
                    }

                    uint groups = (uint)(numFullGroups + (numLeft != 0 ? 1 : 0));
                    statBits = groups * groupBits;
                }
                else
                {
                    statBits = (uint)numVals * n;
                    int i = 0;
                    while (i < numVals && bitPos + n <= 64u)
                    {
                        l |= (ulong)srcVals[i] << (int)bitPos;
                        bitPos += n;
                        i++;
                    }
                    while (i < numVals && bitPos < 128u)
                    {
                        AstcAcc128Insert(ref l, ref h, bitPos, srcVals[i]);
                        bitPos += n;
                        i++;
                    }
                }

                if (hasStats)
                    stats += statBits;
                lo = l;
                hi = h;
            }
        }

        private static void AstcAcc128OrBytes(Span<byte> dst, ulong lo, ulong hi)
        {
            ulong va = BinaryPrimitives.ReadUInt64LittleEndian(dst) | lo;
            BinaryPrimitives.WriteUInt64LittleEndian(dst, va);
            ulong vb = BinaryPrimitives.ReadUInt64LittleEndian(dst.Slice(8)) | hi;
            BinaryPrimitives.WriteUInt64LittleEndian(dst.Slice(8), vb);
        }

        /// <summary>
        /// Fast BISE packer with output identical to <see cref="EncodeBise(Span{byte}, ReadOnlySpan{byte}, uint, int)"/>,
        /// implemented independently via a 128-bit accumulator.
        /// C++: <c>astc_helpers::encode_bise_fast</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>bise::encode_bise_fast</c>
        /// </summary>
        public static AstcError EncodeBiseFast(Span<byte> dst, ReadOnlySpan<byte> srcVals, uint bitPos, int range)
        {
            uint dummy = 0u;
            AstcError r = EncodeBiseFastInternal(dst, srcVals, bitPos, range, ref dummy, false);
            AstcConstants.AssertNoCallerError(r, nameof(EncodeBiseFast), _ => true);
            return r;
        }

        /// <summary>Fast BISE packer accumulating written bit count into <paramref name="stats"/>.</summary>
        public static AstcError EncodeBiseFast(Span<byte> dst, ReadOnlySpan<byte> srcVals, uint bitPos, int range, ref uint stats)
        {
            AstcError r = EncodeBiseFastInternal(dst, srcVals, bitPos, range, ref stats, true);
            AstcConstants.AssertNoCallerError(r, nameof(EncodeBiseFast), _ => true);
            return r;
        }

        /// <summary>Non-asserting variant of <see cref="EncodeBiseFast(Span{byte}, ReadOnlySpan{byte}, uint, int)"/>.</summary>
        public static AstcError EncodeBiseFastQuiet(Span<byte> dst, ReadOnlySpan<byte> srcVals, uint bitPos, int range)
        {
            uint dummy = 0u;
            return EncodeBiseFastInternal(dst, srcVals, bitPos, range, ref dummy, false);
        }

        /// <summary>Non-asserting variant of <see cref="EncodeBiseFast(Span{byte}, ReadOnlySpan{byte}, uint, int, ref uint)"/>.</summary>
        public static AstcError EncodeBiseFastQuiet(Span<byte> dst, ReadOnlySpan<byte> srcVals, uint bitPos, int range, ref uint stats)
        {
            return EncodeBiseFastInternal(dst, srcVals, bitPos, range, ref stats, true);
        }

        private static AstcError EncodeBiseFastInternal(
            Span<byte> dst,
            ReadOnlySpan<byte> srcVals,
            uint bitPos,
            int range,
            ref uint stats,
            bool hasStats)
        {
            AstcError err = CheckEncodeContract(dst, srcVals, bitPos, range, out uint n, out int groupSize);
            if (err != AstcError.None)
                return err;

            ulong lo = 0ul;
            ulong hi = 0ul;
            EncodeBiseAcc128(ref lo, ref hi, srcVals, bitPos, n, groupSize, ref stats, hasStats);
            AstcAcc128OrBytes(dst, lo, hi);
            return AstcError.None;
        }

        /// <summary>
        /// Little-endian 32-bit load.
        /// C++: <c>astc_helpers::read_le_dword</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>bise::read_le_dword</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        internal static uint ReadLeDword(ReadOnlySpan<byte> bytes) => BinaryPrimitives.ReadUInt32LittleEndian(bytes);

        /// <summary>
        /// Decodes one trit group of <c>vals.Length</c> (1..=5) values.
        /// C++: <c>astc_helpers::decode_trit_block</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>decode_trit_block</c>
        /// </summary>
        private static void DecodeTritBlock(Span<byte> vals, in Uint128 bits, ref uint bitOfs, uint bitsPerVal)
        {
            Debug.Assert(vals.Length >= 1 && vals.Length <= 5);
            unchecked
            {
                Span<uint> m = stackalloc uint[5];
                uint t = 0u;
                uint tOfs = 0u;
                int count = vals.Length;
                for (int i = 0; i < count; i++)
                {
                    if (bitsPerVal != 0u)
                        m[i] = bits.NextBits(ref bitOfs, bitsPerVal);
                    uint tb = DECODE_TRIT_BLOCK_T_BITS[i];
                    t |= bits.NextBits(ref bitOfs, tb) << (int)tOfs;
                    tOfs += tb;
                }
                int tiBase = (int)t * 5;
                int bpv = (int)bitsPerVal;
                for (int i = 0; i < count; i++)
                {
                    vals[i] = (byte)(((uint)AstcTables.s_tritDecode[tiBase + i] << bpv) | m[i]);
                }
            }
        }

        /// <summary>
        /// Decodes one quint group of <c>vals.Length</c> (1..=3) values.
        /// C++: <c>astc_helpers::decode_quint_block</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>decode_quint_block</c>
        /// </summary>
        private static void DecodeQuintBlock(Span<byte> vals, in Uint128 bits, ref uint bitOfs, uint bitsPerVal)
        {
            Debug.Assert(vals.Length >= 1 && vals.Length <= 3);
            unchecked
            {
                Span<uint> m = stackalloc uint[3];
                uint t = 0u;
                uint tOfs = 0u;
                int count = vals.Length;
                for (int i = 0; i < count; i++)
                {
                    if (bitsPerVal != 0u)
                        m[i] = bits.NextBits(ref bitOfs, bitsPerVal);
                    uint tb = DECODE_QUINT_BLOCK_T_BITS[i];
                    t |= bits.NextBits(ref bitOfs, tb) << (int)tOfs;
                    tOfs += tb;
                }
                int tiBase = (int)t * 3;
                int bpv = (int)bitsPerVal;
                for (int i = 0; i < count; i++)
                {
                    vals[i] = (byte)(((uint)AstcTables.s_quintDecode[tiBase + i] << bpv) | m[i]);
                }
            }
        }

        /// <summary>
        /// Decodes <c>vals.Length</c> ISE symbols of range <paramref name="iseRange"/> from <paramref name="bits"/> starting at <paramref name="bitOfs"/>.
        /// C++: <c>astc_helpers::decode_bise</c> (<c>uint128</c> overload, basisu_astc_helpers.h) | Rust: <c>bise::decode_bise_u128</c>
        /// </summary>
        public static AstcError DecodeBiseU128(uint iseRange, Span<byte> vals, in Uint128 bits, uint bitOfs)
        {
            AstcError r = DecodeBiseU128Quiet(iseRange, vals, in bits, bitOfs);
            AstcConstants.AssertNoCallerError(r, nameof(DecodeBiseU128), _ => true);
            return r;
        }

        /// <summary>Non-asserting variant of <see cref="DecodeBiseU128"/>.</summary>
        public static AstcError DecodeBiseU128Quiet(uint iseRange, Span<byte> vals, in Uint128 bits, uint bitOfs)
        {
            if (!TryGetRangeRow(iseRange, out uint bitsPerVal, out bool trits, out bool quints))
                return AstcError.InvalidIseRange;

            if (trits)
            {
                for (int i = 0; i < vals.Length; i += 5)
                {
                    int len = vals.Length - i;
                    if (len > 5) len = 5;
                    DecodeTritBlock(vals.Slice(i, len), in bits, ref bitOfs, bitsPerVal);
                }
            }
            else if (quints)
            {
                for (int i = 0; i < vals.Length; i += 3)
                {
                    int len = vals.Length - i;
                    if (len > 3) len = 3;
                    DecodeQuintBlock(vals.Slice(i, len), in bits, ref bitOfs, bitsPerVal);
                }
            }
            else
            {
                Debug.Assert(bitsPerVal != 0u);
                unchecked
                {
                    for (int i = 0; i < vals.Length; i++)
                        vals[i] = (byte)bits.NextBits(ref bitOfs, bitsPerVal);
                }
            }

            return AstcError.None;
        }

        /// <summary>
        /// Decodes <c>vals.Length</c> ISE symbols of range <paramref name="iseRange"/> from a 16-byte block starting at <paramref name="bitOfs"/>.
        /// C++: <c>astc_helpers::decode_bise</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>bise::decode_bise</c>
        /// </summary>
        public static AstcError DecodeBise(uint iseRange, Span<byte> vals, ReadOnlySpan<byte> bits128, uint bitOfs)
        {
            AstcError r = DecodeBiseQuiet(iseRange, vals, bits128, bitOfs);
            AstcConstants.AssertNoCallerError(r, nameof(DecodeBise), _ => true);
            return r;
        }

        /// <summary>Non-asserting variant of <see cref="DecodeBise"/>.</summary>
        public static AstcError DecodeBiseQuiet(uint iseRange, Span<byte> vals, ReadOnlySpan<byte> bits128, uint bitOfs)
        {
            if (bits128.Length < 16)
                return AstcError.BufferTooSmall;
            Uint128 bits = Uint128.FromLeBytes(bits128);
            return DecodeBiseU128Quiet(iseRange, vals, in bits, bitOfs);
        }
    }
}
