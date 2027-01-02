// P1aVerifier.cs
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

using System;
using System.Buffers.Binary;
using System.Globalization;
using System.Text;
using BasisUniversal.AstcHelpers;

namespace BasisUniversal.Xcheck
{
    internal static class P1aVerifier
    {
        private static readonly uint[] TritTb = { 2, 2, 1, 2, 1 };
        private static readonly uint[] QuintTb = { 3, 2, 2 };

        public static ReplayResult Replay(XchkRecordKind kind, in XchkRecord rec, ByteBuilder outBuf)
        {
            outBuf.Reset();
            switch (kind)
            {
                case XchkRecordKind.Tables:
                    ReplayTables(rec.Input, outBuf);
                    return new ReplayResult { Verdict = XchkReader.VerdictOk, Id = 0, CheckId = true, OutputLength = outBuf.Length };
                case XchkRecordKind.Quant:
                    ReplayQuant(rec.Input, outBuf);
                    return new ReplayResult { Verdict = XchkReader.VerdictOk, Id = 0, CheckId = true, OutputLength = outBuf.Length };
                case XchkRecordKind.BiseEnc:
                    ReplayBiseEnc(rec.Input, outBuf);
                    return new ReplayResult { Verdict = XchkReader.VerdictOk, Id = 0, CheckId = true, OutputLength = outBuf.Length };
                case XchkRecordKind.BiseDec:
                {
                    byte id = ReplayBiseDec(rec.Input, rec.IdIsDerived != 0, outBuf);
                    return new ReplayResult { Verdict = XchkReader.VerdictOk, Id = id, CheckId = true, OutputLength = outBuf.Length };
                }
                case XchkRecordKind.Uint128:
                    ReplayUint128(rec.Input, outBuf);
                    return new ReplayResult { Verdict = XchkReader.VerdictOk, Id = 0, CheckId = true, OutputLength = outBuf.Length };
                case XchkRecordKind.Overrun:
                    ReplayOverrun(rec.Input, outBuf);
                    return new ReplayResult { Verdict = XchkReader.VerdictOk, Id = 0, CheckId = true, OutputLength = outBuf.Length };
                default:
                    throw new XchkFormatException($"Unsupported P1a record kind: {kind}");
            }
        }

        private static void WriteOptU32(ByteBuilder outBuf, uint? v)
        {
            if (v.HasValue)
            {
                outBuf.WriteU32(v.Value);
            }
            else
            {
                for (int i = 0; i < 5; i++)
                    outBuf.WriteU8(0xFF);
            }
        }

        private static void WriteDequantTable(ByteBuilder outBuf, DequantTable t)
        {
            outBuf.WriteBytes(t.ValToIse);
            outBuf.WriteBytes(t.IseToVal);
            outBuf.WriteBytes(t.IseToRank);
            outBuf.WriteBytes(t.RankToIse);
        }

        private static void ReplayTables(ReadOnlySpan<byte> input, ByteBuilder outBuf)
        {
            string name = Encoding.ASCII.GetString(input);
            switch (name)
            {
                case "constants":
                {
                    uint[] c =
                    {
                        AstcConstants.MIN_GRID_DIM, AstcConstants.MIN_BLOCK_DIM, AstcConstants.MAX_BLOCK_DIM,
                        AstcConstants.MAX_BLOCK_PIXELS, AstcConstants.MAX_GRID_WEIGHTS, AstcConstants.MAX_CEM_ENDPOINT_VALS,
                        AstcConstants.NUM_MODE0_ENDPOINTS, AstcConstants.NUM_MODE4_ENDPOINTS, AstcConstants.NUM_MODE6_ENDPOINTS,
                        AstcConstants.NUM_MODE8_ENDPOINTS, AstcConstants.NUM_MODE9_ENDPOINTS, AstcConstants.NUM_MODE10_ENDPOINTS,
                        AstcConstants.NUM_MODE12_ENDPOINTS, AstcConstants.NUM_MODE13_ENDPOINTS, AstcConstants.NUM_MODE11_ENDPOINTS,
                        AstcConstants.NUM_MODE7_ENDPOINTS, AstcConstants.MAX_WEIGHTS, AstcConstants.MAX_WEIGHT_INTERPOLANT_VALUE,
                        AstcConstants.NUM_ASTC_BLOCK_SIZES, AstcConstants.TOTAL_ISE_RANGES,
                        AstcConstants.FIRST_VALID_ENDPOINT_ISE_RANGE, AstcConstants.LAST_VALID_ENDPOINT_ISE_RANGE,
                        AstcConstants.TOTAL_ENDPOINT_ISE_RANGES,
                        AstcConstants.FIRST_VALID_WEIGHT_ISE_RANGE, AstcConstants.LAST_VALID_WEIGHT_ISE_RANGE,
                        AstcConstants.TOTAL_WEIGHT_ISE_RANGES,
                        AstcConstants.MAX_PARTITIONS, AstcConstants.MAX_DUAL_PLANE_PARTITIONS, AstcConstants.NUM_PARTITION_PATTERNS,
                        AstcConstants.MAX_ENDPOINT_VALS, unchecked((uint)AstcConstants.MAX_RGB9E5),
                    };
                    for (int i = 0; i < c.Length; i++)
                        outBuf.WriteU32(c[i]);
                    return;
                }
                case "enums":
                {
                    uint[] e =
                    {
                        (uint)Cem.CEM_LDR_LUM_DIRECT, (uint)Cem.CEM_LDR_LUM_BASE_PLUS_OFS, (uint)Cem.CEM_HDR_LUM_LARGE_RANGE,
                        (uint)Cem.CEM_HDR_LUM_SMALL_RANGE, (uint)Cem.CEM_LDR_LUM_ALPHA_DIRECT, (uint)Cem.CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS,
                        (uint)Cem.CEM_LDR_RGB_BASE_SCALE, (uint)Cem.CEM_HDR_RGB_BASE_SCALE, (uint)Cem.CEM_LDR_RGB_DIRECT,
                        (uint)Cem.CEM_LDR_RGB_BASE_PLUS_OFFSET, (uint)Cem.CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A, (uint)Cem.CEM_HDR_RGB,
                        (uint)Cem.CEM_LDR_RGBA_DIRECT, (uint)Cem.CEM_LDR_RGBA_BASE_PLUS_OFFSET, (uint)Cem.CEM_HDR_RGB_LDR_ALPHA,
                        (uint)Cem.CEM_HDR_RGB_HDR_ALPHA,
                        (uint)IseRange.BISE_2_LEVELS, (uint)IseRange.BISE_3_LEVELS, (uint)IseRange.BISE_4_LEVELS,
                        (uint)IseRange.BISE_5_LEVELS, (uint)IseRange.BISE_6_LEVELS, (uint)IseRange.BISE_8_LEVELS,
                        (uint)IseRange.BISE_10_LEVELS, (uint)IseRange.BISE_12_LEVELS, (uint)IseRange.BISE_16_LEVELS,
                        (uint)IseRange.BISE_20_LEVELS, (uint)IseRange.BISE_24_LEVELS, (uint)IseRange.BISE_32_LEVELS,
                        (uint)IseRange.BISE_40_LEVELS, (uint)IseRange.BISE_48_LEVELS, (uint)IseRange.BISE_64_LEVELS,
                        (uint)IseRange.BISE_80_LEVELS, (uint)IseRange.BISE_96_LEVELS, (uint)IseRange.BISE_128_LEVELS,
                        (uint)IseRange.BISE_160_LEVELS, (uint)IseRange.BISE_192_LEVELS, (uint)IseRange.BISE_256_LEVELS,
                        (uint)BlockSizeIndex.BLOCK_SIZE_4X4, (uint)BlockSizeIndex.BLOCK_SIZE_5X4, (uint)BlockSizeIndex.BLOCK_SIZE_5X5,
                        (uint)BlockSizeIndex.BLOCK_SIZE_6X5, (uint)BlockSizeIndex.BLOCK_SIZE_6X6, (uint)BlockSizeIndex.BLOCK_SIZE_8X5,
                        (uint)BlockSizeIndex.BLOCK_SIZE_8X6, (uint)BlockSizeIndex.BLOCK_SIZE_10X5, (uint)BlockSizeIndex.BLOCK_SIZE_10X6,
                        (uint)BlockSizeIndex.BLOCK_SIZE_8X8, (uint)BlockSizeIndex.BLOCK_SIZE_10X8, (uint)BlockSizeIndex.BLOCK_SIZE_10X10,
                        (uint)BlockSizeIndex.BLOCK_SIZE_12X10, (uint)BlockSizeIndex.BLOCK_SIZE_12X12, (uint)BlockSizeIndex.TOTAL_BLOCK_SIZES,
                        (uint)Ccs.CCS_GBA_R, (uint)Ccs.CCS_RBA_G, (uint)Ccs.CCS_RGA_B, (uint)Ccs.CCS_RGB_A,
                        (uint)PackFlags.VALIDATE_EARLY_OUT_AT_ENDPOINT_ISE_CHECKS, (uint)PackFlags.VALIDATE_SKIP_FINAL_ENDPOINT_WEIGHT_PACKING,
                        (uint)DecodeMode.DECODE_MODE_SRGB8, (uint)DecodeMode.DECODE_MODE_LDR8,
                        (uint)DecodeMode.DECODE_MODE_HDR16, (uint)DecodeMode.DECODE_MODE_RGB9E5,
                    };
                    for (int i = 0; i < e.Length; i++)
                        outBuf.WriteU32(e[i]);
                    return;
                }
                case "g_astc_block_sizes":
                    for (int i = 0; i < AstcTables.G_ASTC_BLOCK_SIZES.Length; i++)
                    {
                        var bs = AstcTables.G_ASTC_BLOCK_SIZES[i];
                        outBuf.WriteU8(bs.Width);
                        outBuf.WriteU8(bs.Height);
                    }
                    return;
                case "g_ise_range_table":
                    for (int i = 0; i < AstcTables.G_ISE_RANGE_TABLE.Length; i++)
                    {
                        var row = AstcTables.G_ISE_RANGE_TABLE[i];
                        outBuf.WriteU8(unchecked((byte)row.Bits));
                        outBuf.WriteU8(unchecked((byte)row.Trits));
                        outBuf.WriteU8(unchecked((byte)row.Quints));
                    }
                    return;
                case "g_bise_levels":
                    for (int i = 0; i < AstcTables.G_BISE_LEVELS.Length; i++)
                        outBuf.WriteU16(AstcTables.G_BISE_LEVELS[i]);
                    return;
                case "g_astc_quint_encode":
                    outBuf.WriteBytes(AstcTables.G_ASTC_QUINT_ENCODE);
                    return;
                case "g_astc_trit_encode":
                    outBuf.WriteBytes(AstcTables.G_ASTC_TRIT_ENCODE);
                    return;
                case "s_trit_decode":
                    outBuf.WriteBytes(AstcTables.S_TRIT_DECODE);
                    return;
                case "s_quint_decode":
                    outBuf.WriteBytes(AstcTables.S_QUINT_DECODE);
                    return;
            }

            const string wPrefix = "dequant_weight_";
            if (name.StartsWith(wPrefix, StringComparison.Ordinal))
            {
                uint r = uint.Parse(name.Substring(wPrefix.Length), CultureInfo.InvariantCulture);
                DequantTable? t = AstcTables.G_DEQUANT_TABLES.GetWeightTab(r);
                if (t != null)
                    WriteDequantTable(outBuf, t);
                return;
            }

            const string ePrefix = "dequant_endpoint_";
            if (name.StartsWith(ePrefix, StringComparison.Ordinal))
            {
                uint r = uint.Parse(name.Substring(ePrefix.Length), CultureInfo.InvariantCulture);
                DequantTable? t = AstcTables.G_DEQUANT_TABLES.GetEndpointTab(r);
                if (t != null)
                    WriteDequantTable(outBuf, t);
                return;
            }

            throw new XchkFormatException($"Unknown tables record name: '{name}'.");
        }

        private static void ReplayQuant(ReadOnlySpan<byte> input, ByteBuilder outBuf)
        {
            byte fn = input[0];
            switch (fn)
            {
                case 0:
                    WriteOptU32(outBuf, AstcConstants.GetIseLevels(input[1]));
                    return;
                case 1:
                {
                    int r = input[1];
                    int count = BinaryPrimitives.ReadInt32LittleEndian(input.Slice(2, 4));
                    int? res = AstcConstants.GetIseSequenceBits(count, r);
                    WriteOptU32(outBuf, res.HasValue ? unchecked((uint)res.Value) : (uint?)null);
                    return;
                }
                case 2:
                {
                    uint r = input[1];
                    uint v = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(2, 4));
                    WriteOptU32(outBuf, AstcTables.DequantBiseEndpoint(v, r));
                    return;
                }
                case 3:
                {
                    uint r = input[1];
                    uint v = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(2, 4));
                    WriteOptU32(outBuf, AstcTables.DequantBiseWeight(v, r));
                    return;
                }
                case 4:
                {
                    uint r = input[1];
                    int v = BinaryPrimitives.ReadInt32LittleEndian(input.Slice(2, 4));
                    WriteOptU32(outBuf, AstcTables.FindNearestBiseEndpoint(v, r));
                    return;
                }
                case 5:
                {
                    uint r = input[1];
                    int v = BinaryPrimitives.ReadInt32LittleEndian(input.Slice(2, 4));
                    WriteOptU32(outBuf, AstcTables.FindNearestBiseWeight(v, r));
                    return;
                }
                case 6:
                {
                    uint r = input[1];
                    bool weight = input[2] != 0;
                    byte mask = input[3];
                    int levels = (int)(AstcConstants.GetIseLevels(r) ?? 0u);
                    int nv = weight ? 65 : 256;
                    byte[]? a = (mask & 1) != 0 ? Filled(nv, 0xA5) : null;
                    byte[]? b = (mask & 2) != 0 ? Filled(levels, 0xA5) : null;
                    byte[]? c = (mask & 4) != 0 ? Filled(levels, 0xA5) : null;
                    byte[]? d = (mask & 8) != 0 ? Filled(levels, 0xA5) : null;
                    AstcError err = AstcTables.CreateQuantTablesQuiet(a, b, c, d, r, weight);
                    if (err != AstcError.None)
                    {
                        outBuf.WriteU8(0xEE);
                        outBuf.WriteU8(0xEE);
                        outBuf.WriteU8(0xEE);
                    }
                    if (a != null) outBuf.WriteBytes(a);
                    if (b != null) outBuf.WriteBytes(b);
                    if (c != null) outBuf.WriteBytes(c);
                    if (d != null) outBuf.WriteBytes(d);
                    return;
                }
                case 7:
                case 8:
                {
                    uint r = input[1];
                    bool weight = input[2] != 0;
                    uint idx = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(3, 4));
                    DequantTable? tab = weight
                        ? AstcTables.G_DEQUANT_TABLES.GetWeightTab(r)
                        : AstcTables.G_DEQUANT_TABLES.GetEndpointTab(r);
                    uint? v = tab is null ? null : (fn == 7 ? tab.GetRankToVal(idx) : tab.GetValToRank(idx));
                    WriteOptU32(outBuf, v);
                    return;
                }
                case 9:
                {
                    int low = input[1];
                    int high = input[2];
                    uint v = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(3, 4));
                    WriteOptU32(outBuf, AstcConstants.GetBits(v, low, high));
                    return;
                }
                default:
                    throw new XchkFormatException($"Unknown quant fn {fn}.");
            }
        }

        private static byte[] Filled(int len, byte fill)
        {
            byte[] arr = new byte[len];
            arr.AsSpan().Fill(fill);
            return arr;
        }

        private static void ReplayBiseEnc(ReadOnlySpan<byte> input, ByteBuilder outBuf)
        {
            int r = input[0];
            uint bitPos = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(1, 4));
            int count = input[5];
            bool statsMode = input[6] != 0;
            ReadOnlySpan<byte> dstInit = input.Slice(7, 16);
            uint statsInit = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(23, 4));
            ReadOnlySpan<byte> vals = input.Slice(27, count);

            Span<byte> a = stackalloc byte[16];
            Span<byte> b = stackalloc byte[16];
            dstInit.CopyTo(a);
            dstInit.CopyTo(b);
            uint sa = statsInit;
            uint sb = statsInit;

            AstcError ra, rb;
            if (statsMode)
            {
                ra = Bise.EncodeBiseQuiet(a, vals, bitPos, r, ref sa);
                rb = Bise.EncodeBiseFastQuiet(b, vals, bitPos, r, ref sb);
            }
            else
            {
                ra = Bise.EncodeBiseQuiet(a, vals, bitPos, r);
                rb = Bise.EncodeBiseFastQuiet(b, vals, bitPos, r);
            }

            outBuf.WriteBytes(a);
            outBuf.WriteU32(sa);
            outBuf.WriteBytes(b);
            outBuf.WriteU32(sb);
            if (ra != AstcError.None || rb != AstcError.None)
            {
                outBuf.WriteU8(0xEE);
                outBuf.WriteU8(0xEE);
            }
        }

        private static byte ReplayBiseDec(ReadOnlySpan<byte> input, bool idIsDerived, ByteBuilder outBuf)
        {
            uint r = input[0];
            uint ofs = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(1, 4));
            int count = input[5];
            ReadOnlySpan<byte> blk = input.Slice(6, 16);

            Span<byte> vals1 = count <= 256 ? stackalloc byte[count] : new byte[count];
            Span<byte> vals2 = count <= 256 ? stackalloc byte[count] : new byte[count];
            Uint128 bits = Uint128.FromLeBytes(blk);

            AstcError r1 = Bise.DecodeBiseQuiet(r, vals1, blk, ofs);
            AstcError r2 = Bise.DecodeBiseU128Quiet(r, vals2, in bits, ofs);

            outBuf.WriteBytes(vals1);
            outBuf.WriteBytes(vals2);
            if (r1 != AstcError.None || r2 != AstcError.None)
            {
                outBuf.WriteU8(0xEE);
                outBuf.WriteU8(0xEE);
            }

            if (!idIsDerived)
                return 0;

            var row = AstcTables.G_ISE_RANGE_TABLE[(int)r];
            uint n = (uint)row.Bits;
            bool trits = row.Trits != 0;
            bool quints = row.Quints != 0;
            uint g = trits ? 5u : (quints ? 3u : 1u);
            if (g <= 1u || (uint)count != g)
                return 0;

            uint[] tb = g == 5u ? TritTb : QuintTb;
            uint pos = ofs;
            uint code = 0u;
            uint tOfs = 0u;
            for (int c = 0; c < (int)g; c++)
            {
                pos = unchecked(pos + n);
                code |= bits.NextBits(ref pos, tb[c]) << (int)tOfs;
                tOfs += tb[c];
            }

            return IsNonCanonical(g, code) ? (byte)1 : (byte)0;
        }

        private static bool IsNonCanonical(uint g, uint code)
        {
            if (g == 5u)
            {
                ReadOnlySpan<byte> row = AstcTables.GetTritDecode((int)code);
                uint idx = 0u;
                for (int i = 4; i >= 0; i--)
                    idx = idx * 3u + row[i];
                return AstcTables.G_ASTC_TRIT_ENCODE[(int)idx] != code;
            }
            else
            {
                ReadOnlySpan<byte> row = AstcTables.GetQuintDecode((int)code);
                uint idx = 0u;
                for (int i = 2; i >= 0; i--)
                    idx = idx * 5u + row[i];
                return AstcTables.G_ASTC_QUINT_ENCODE[(int)idx] != code;
            }
        }

        private static void ReplayUint128(ReadOnlySpan<byte> input, ByteBuilder outBuf)
        {
            byte op = input[0];
            Uint128 v = Uint128.FromLeBytes(input.Slice(1, 16));
            switch (op)
            {
                case 0:
                {
                    uint ofs = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(17, 4));
                    uint len = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(21, 4));
                    outBuf.WriteU64(v.GetBits64(ofs, len));
                    return;
                }
                case 1:
                {
                    uint ofs = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(17, 4));
                    uint len = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(21, 4));
                    outBuf.WriteU32(v.GetBits(ofs, len));
                    return;
                }
                case 2:
                {
                    uint ofs = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(17, 4));
                    uint len = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(21, 4));
                    uint o = ofs;
                    uint x = v.NextBits(ref o, len);
                    outBuf.WriteU32(x);
                    outBuf.WriteU32(o);
                    return;
                }
                case 3:
                    outBuf.WriteU128(v.GetReversedBits());
                    return;
                case 4:
                    outBuf.WriteAscii(v.FormatUnsigned());
                    return;
                case 5:
                    outBuf.WriteAscii(v.FormatSigned());
                    return;
                case 6:
                    outBuf.WriteAscii(v.ToHexString());
                    return;
                case 7:
                {
                    int shift = BinaryPrimitives.ReadInt32LittleEndian(input.Slice(17, 4));
                    outBuf.WriteU128(v >> shift);
                    return;
                }
                case 8:
                {
                    int shift = BinaryPrimitives.ReadInt32LittleEndian(input.Slice(17, 4));
                    outBuf.WriteU128(v << shift);
                    return;
                }
                case 9:
                {
                    long x = BinaryPrimitives.ReadInt64LittleEndian(input.Slice(17, 8));
                    outBuf.WriteU128(Uint128.FromSigned(x));
                    return;
                }
                case 10:
                {
                    ulong x = BinaryPrimitives.ReadUInt64LittleEndian(input.Slice(17, 8));
                    outBuf.WriteU128(Uint128.FromU64(x));
                    return;
                }
                case 11:
                    outBuf.WriteU8(v.AsU8());
                    outBuf.WriteU16(v.AsU16());
                    outBuf.WriteU32(v.AsU32());
                    outBuf.WriteU64(v.AsU64());
                    return;
                case 12:
                    outBuf.WriteBool(v.IsZero);
                    outBuf.WriteBool(v.IsAllOnes);
                    outBuf.WriteBool(v.IsNonZero);
                    outBuf.WriteBool(v.IsSigned);
                    outBuf.WriteBool(v.IsNonZero);
                    return;
                case 13:
                {
                    Uint128 a = v;
                    outBuf.WriteU128(~v);
                    outBuf.WriteU128(-v);
                    outBuf.WriteU128(v.Abs());
                    Uint128 r1 = ++a;
                    Uint128 r2 = a++;
                    outBuf.WriteU128(r1);
                    outBuf.WriteU128(r2);
                    outBuf.WriteU128(a);
                    Uint128 r3 = --a;
                    Uint128 r4 = a--;
                    outBuf.WriteU128(r3);
                    outBuf.WriteU128(r4);
                    outBuf.WriteU128(a);
                    outBuf.WriteDoubleBits(v.GetDouble());
                    outBuf.WriteDoubleBits(v.GetSignedDouble());
                    outBuf.WriteU128(v.GetByteswapped());
                    return;
                }
                case 14:
                {
                    Uint128 a = v;
                    Uint128 b = Uint128.FromLeBytes(input.Slice(17, 16));
                    outBuf.WriteBool(a == b);
                    outBuf.WriteBool(a != b);
                    outBuf.WriteBool(a < b);
                    outBuf.WriteBool(a > b);
                    outBuf.WriteBool(a <= b);
                    outBuf.WriteBool(a >= b);
                    outBuf.WriteBool(a.SignedLess(b));
                    outBuf.WriteBool(a.SignedGreater(b));
                    outBuf.WriteBool(a.SignedLessEqual(b));
                    outBuf.WriteBool(a.SignedGreaterEqual(b));
                    outBuf.WriteU128(a | b);
                    outBuf.WriteU128(a & b);
                    outBuf.WriteU128(a ^ b);
                    outBuf.WriteU128(a + b);
                    outBuf.WriteU128(a - b);
                    outBuf.WriteU128(a * b);
                    outBuf.WriteU128(a / b);
                    outBuf.WriteU128(a % b);
                    (Uint128 q, Uint128 rem) = Uint128.Divide(a, b);
                    outBuf.WriteU128(q);
                    outBuf.WriteU128(rem);
                    Uint128 c;
                    c = a; c |= b; outBuf.WriteU128(c);
                    c = a; c &= b; outBuf.WriteU128(c);
                    c = a; c ^= b; outBuf.WriteU128(c);
                    c = a; c += b; outBuf.WriteU128(c);
                    c = a; c -= b; outBuf.WriteU128(c);
                    c = a; c *= b; outBuf.WriteU128(c);
                    c = a; c /= b; outBuf.WriteU128(c);
                    c = a; c %= b; outBuf.WriteU128(c);
                    return;
                }
                case 15:
                {
                    int shift = BinaryPrimitives.ReadInt32LittleEndian(input.Slice(17, 4));
                    outBuf.WriteU128(v.SignedShiftRight(shift));
                    return;
                }
                case 16:
                {
                    ulong x = BinaryPrimitives.ReadUInt64LittleEndian(input.Slice(17, 8));
                    uint ofs = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(25, 4));
                    uint nb = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(29, 4));
                    outBuf.WriteU128(v.SetBits(x, ofs, nb));
                    return;
                }
                default:
                    throw new XchkFormatException($"Unknown uint128 op {op}.");
            }
        }

        private static void ReplayOverrun(ReadOnlySpan<byte> input, ByteBuilder outBuf)
        {
            byte sub = input[0];
            switch (sub)
            {
                case 0:
                {
                    Uint128 v = Uint128.FromLeBytes(input.Slice(1, 16));
                    uint ofs = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(17, 4));
                    uint len = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(21, 4));
                    outBuf.WriteU64(v.GetBits64(ofs, len));
                    return;
                }
                case 1:
                {
                    Uint128 v = Uint128.FromLeBytes(input.Slice(1, 16));
                    byte op = input[17];
                    int shift = BinaryPrimitives.ReadInt32LittleEndian(input.Slice(18, 4));
                    outBuf.WriteU128(op == 1 ? (v << shift) : (v >> shift));
                    return;
                }
                case 2:
                {
                    uint r = input[1];
                    uint ofs = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(2, 4));
                    int count = input[6];
                    ReadOnlySpan<byte> blk = input.Slice(7, 16);

                    Span<byte> vals1 = count <= 256 ? stackalloc byte[count] : new byte[count];
                    Span<byte> vals2 = count <= 256 ? stackalloc byte[count] : new byte[count];
                    Uint128 bits = Uint128.FromLeBytes(blk);

                    AstcError r1 = Bise.DecodeBiseQuiet(r, vals1, blk, ofs);
                    AstcError r2 = Bise.DecodeBiseU128Quiet(r, vals2, in bits, ofs);

                    outBuf.WriteBytes(vals1);
                    outBuf.WriteBytes(vals2);
                    if (r1 != AstcError.None || r2 != AstcError.None)
                    {
                        outBuf.WriteU8(0xEE);
                        outBuf.WriteU8(0xEE);
                    }
                    return;
                }
                case 3:
                {
                    Uint128 a = Uint128.FromLeBytes(input.Slice(1, 16));
                    Uint128 z = Uint128.Zero;
                    (Uint128 q, Uint128 rem) = Uint128.Divide(a, z);
                    Uint128 c = a;
                    c /= z;
                    Uint128 d = a;
                    d %= z;
                    outBuf.WriteU128(a / z);
                    outBuf.WriteU128(a % z);
                    outBuf.WriteU128(q);
                    outBuf.WriteU128(rem);
                    outBuf.WriteU128(c);
                    outBuf.WriteU128(d);
                    return;
                }
                case 4:
                {
                    Uint128 v = Uint128.FromLeBytes(input.Slice(1, 16));
                    int shift = BinaryPrimitives.ReadInt32LittleEndian(input.Slice(17, 4));
                    outBuf.WriteU128(v.SignedShiftRight(shift));
                    return;
                }
                case 5:
                {
                    Uint128 v = Uint128.FromLeBytes(input.Slice(1, 16));
                    ulong x = BinaryPrimitives.ReadUInt64LittleEndian(input.Slice(17, 8));
                    uint ofs = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(25, 4));
                    uint nb = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(29, 4));
                    outBuf.WriteU128(v.SetBits(x, ofs, nb));
                    return;
                }
                case 6:
                {
                    uint r = input[1];
                    int v = BinaryPrimitives.ReadInt32LittleEndian(input.Slice(2, 4));
                    WriteOptU32(outBuf, AstcTables.FindNearestBiseWeight(v, r));
                    return;
                }
                case 7:
                {
                    int r = input[1];
                    uint bp = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(2, 4));
                    ReadOnlySpan<byte> dstInit = input.Slice(6, 16);
                    uint statsInit = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(22, 4));

                    Span<byte> a = stackalloc byte[16];
                    Span<byte> b = stackalloc byte[16];
                    dstInit.CopyTo(a);
                    dstInit.CopyTo(b);
                    uint sa = statsInit;
                    uint sb = statsInit;

                    AstcError ra = Bise.EncodeBiseQuiet(a, ReadOnlySpan<byte>.Empty, bp, r, ref sa);
                    AstcError rb = Bise.EncodeBiseFastQuiet(b, ReadOnlySpan<byte>.Empty, bp, r, ref sb);

                    outBuf.WriteBytes(a);
                    outBuf.WriteU32(sa);
                    outBuf.WriteBytes(b);
                    outBuf.WriteU32(sb);
                    if (ra != AstcError.None || rb != AstcError.None)
                    {
                        outBuf.WriteU8(0xEE);
                        outBuf.WriteU8(0xEE);
                    }
                    return;
                }
                default:
                    throw new XchkFormatException($"Unknown P1a overrun sub-kind {sub}.");
            }
        }
    }
}
