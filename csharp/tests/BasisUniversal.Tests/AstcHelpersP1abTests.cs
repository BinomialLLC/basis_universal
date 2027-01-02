// AstcHelpersP1abTests.cs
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

// Mirrors Rust unit tests from:
//   mod.rs, tables.rs, uint128.rs, bise.rs, blocks.rs, block_mode.rs, partition.rs

using System;
using System.Collections.Generic;
using System.Numerics;
using BasisUniversal.AstcHelpers;
using Xunit;

namespace BasisUniversal.Tests
{
    public class AstcHelpersP1abTests
    {
        // IEEE 802.3 CRC-32 (matching Rust test_util::crc32 / zlib crc32)
        private static uint Crc32(ReadOnlySpan<byte> data)
        {
            unchecked
            {
                uint crc = ~0u;
                for (int i = 0; i < data.Length; i++)
                {
                    crc ^= data[i];
                    for (int b = 0; b < 8; b++)
                        crc = (crc & 1u) != 0u ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
                }
                return ~crc;
            }
        }

        // PCG32 (XSH-RR), identical to Rust test_util::Rng
        private struct Pcg32
        {
            private ulong _state;
            private readonly ulong _inc;

            public Pcg32(ulong seed)
            {
                _state = 0ul;
                _inc = (54ul << 1) | 1ul;
                NextU32();
                _state = unchecked(_state + seed);
                NextU32();
            }

            public uint NextU32()
            {
                unchecked
                {
                    ulong old = _state;
                    _state = old * 6364136223846793005ul + _inc;
                    uint x = (uint)(((old >> 18) ^ old) >> 27);
                    return DetOps.Rotr32(x, (int)(old >> 59));
                }
            }

            public uint Below(uint n)
            {
                unchecked
                {
                    uint threshold = (0u - n) % n;
                    while (true)
                    {
                        uint r = NextU32();
                        if (r >= threshold)
                            return r % n;
                    }
                }
            }
        }

        private static byte[] SerializeDequantTable(DequantTable t)
        {
            byte[] buf = new byte[t.ValToIse.Length + t.IseToVal.Length + t.IseToRank.Length + t.RankToIse.Length];
            int ofs = 0;
            t.ValToIse.CopyTo(buf.AsSpan(ofs)); ofs += t.ValToIse.Length;
            t.IseToVal.CopyTo(buf.AsSpan(ofs)); ofs += t.IseToVal.Length;
            t.IseToRank.CopyTo(buf.AsSpan(ofs)); ofs += t.IseToRank.Length;
            t.RankToIse.CopyTo(buf.AsSpan(ofs));
            return buf;
        }

        // =====================================================================
        // mod.rs -> AstcConstants tests
        // =====================================================================

        [Fact]
        public void Crc32AndConstantsMatchCpp()
        {
            Assert.Equal(0xCBF43926u, Crc32(System.Text.Encoding.ASCII.GetBytes("123456789")));
            var r1 = new Pcg32(42);
            var r2 = new Pcg32(42);
            Assert.Equal(r1.NextU32(), r2.NextU32());

            Assert.Equal(144u, AstcConstants.MAX_BLOCK_PIXELS);
            Assert.Equal(17u, AstcConstants.TOTAL_ENDPOINT_ISE_RANGES);
            Assert.Equal(12u, AstcConstants.TOTAL_WEIGHT_ISE_RANGES);
            Assert.Equal(4u, AstcConstants.FIRST_VALID_ENDPOINT_ISE_RANGE);
            Assert.Equal(20u, AstcConstants.LAST_VALID_ENDPOINT_ISE_RANGE);
            Assert.Equal(0u, AstcConstants.FIRST_VALID_WEIGHT_ISE_RANGE);
            Assert.Equal(11u, AstcConstants.LAST_VALID_WEIGHT_ISE_RANGE);
            Assert.Equal(65408, AstcConstants.MAX_RGB9E5);
            Assert.Equal(AstcConstants.TOTAL_BLOCK_SIZES, AstcConstants.NUM_ASTC_BLOCK_SIZES);
            Assert.Equal((int)AstcConstants.NUM_ASTC_BLOCK_SIZES, AstcTables.G_ASTC_BLOCK_SIZES.Length);

            // All AstcError descriptions distinct and non-empty
            var seen = new HashSet<string>();
            foreach (AstcError err in Enum.GetValues(typeof(AstcError)))
            {
                string desc = err.Describe();
                Assert.False(string.IsNullOrEmpty(desc));
                Assert.True(seen.Add(desc), $"Duplicate AstcError description: {desc}");
            }
            var seenChecks = new HashSet<string>();
            foreach (StreamlinedCheck chk in Enum.GetValues(typeof(StreamlinedCheck)))
            {
                string desc = chk.Describe();
                Assert.False(string.IsNullOrEmpty(desc));
                Assert.True(seenChecks.Add(desc), $"Duplicate StreamlinedCheck description: {desc}");
            }
        }

        [Fact]
        public void GetBitsMatchesShiftMask()
        {
            uint[] vals = { 0u, uint.MaxValue, 0x12345678u, 0x80000001u };
            for (int low = 0; low < 32; low++)
            {
                for (int high = low; high < 32; high++)
                {
                    int w = high - low + 1;
                    foreach (uint v in vals)
                    {
                        uint want = w == 32 ? v : ((v >> low) & ((1u << w) - 1u));
                        Assert.Equal(want, AstcConstants.GetBits(v, low, high));
                    }
                }
            }
            Assert.Null(AstcConstants.GetBits(1u, 3, 2));
            Assert.Null(AstcConstants.GetBits(1u, -1, 2));
            Assert.Null(AstcConstants.GetBits(1u, 0, 32));
            Assert.Null(AstcConstants.GetBits(1u, 32, 32));
            Assert.Null(AstcConstants.GetBits(1u, int.MinValue, int.MaxValue));
        }

        [Fact]
        public void IseLevelsIdentityAndSequenceBits()
        {
            for (uint r = 0u; r < AstcConstants.TOTAL_ISE_RANGES; r++)
            {
                var row = AstcTables.G_ISE_RANGE_TABLE[(int)r];
                uint b = (uint)row.Bits;
                uint t = (uint)row.Trits;
                uint q = (uint)row.Quints;
                Assert.Equal((1u + 2u * t + 4u * q) << (int)b, AstcConstants.GetIseLevels(r));

                int ri = (int)r;
                if (t == 1u)
                    Assert.Equal((int)(5u * b + 8u), AstcConstants.GetIseSequenceBits(5, ri));
                else if (q == 1u)
                    Assert.Equal((int)(3u * b + 7u), AstcConstants.GetIseSequenceBits(3, ri));
                else
                    Assert.Equal((int)(7u * b), AstcConstants.GetIseSequenceBits(7, ri));
                Assert.Equal(0, AstcConstants.GetIseSequenceBits(0, ri));
            }

            Assert.Null(AstcConstants.GetIseLevels(AstcConstants.TOTAL_ISE_RANGES));
            Assert.Null(AstcConstants.GetIseSequenceBits(1, 21));
            Assert.Null(AstcConstants.GetIseSequenceBits(1, -1));
            Assert.Null(AstcConstants.GetIseSequenceBits(int.MaxValue, 20));
            Assert.Null(AstcConstants.GetIseSequenceBits(int.MaxValue / 7, 1));
            Assert.Equal(-3 + (-20 / 5), AstcConstants.GetIseSequenceBits(-3, 4));

            Assert.Equal(3, AstcConstants.BoundsCheck(3, 0, 4));
            Assert.Equal(0u, AstcConstants.BoundsCheck(0u, 0u, 1u));
            Assert.Equal(9, AstcConstants.BoundsCheck(9, 0, 4));
            Assert.Equal(uint.MaxValue, AstcConstants.BoundsCheck(uint.MaxValue, 1u, 0u));

            for (uint cem = 0u; cem < 16u; cem++)
                Assert.Equal(2u + 2u * (cem >> 2), AstcConstants.GetNumCemValues(cem));
        }

        // =====================================================================
        // tables.rs -> AstcTables tests
        // =====================================================================

        [Fact]
        public void LiteralTableCrcsMatchSpec()
        {
            byte[] blockSizes = new byte[14 * 2];
            for (int i = 0; i < 14; i++)
            {
                var bs = AstcTables.G_ASTC_BLOCK_SIZES[i];
                blockSizes[i * 2] = bs.Width;
                blockSizes[i * 2 + 1] = bs.Height;
            }
            Assert.Equal(0x3836996Cu, Crc32(blockSizes));

            byte[] iseTable = new byte[21 * 3];
            for (int i = 0; i < 21; i++)
            {
                var row = AstcTables.G_ISE_RANGE_TABLE[i];
                iseTable[i * 3] = unchecked((byte)row.Bits);
                iseTable[i * 3 + 1] = unchecked((byte)row.Trits);
                iseTable[i * 3 + 2] = unchecked((byte)row.Quints);
            }
            Assert.Equal(0x23A59725u, Crc32(iseTable));

            byte[] levelsLe = new byte[21 * 2];
            for (int i = 0; i < 21; i++)
            {
                levelsLe[i * 2] = (byte)(AstcTables.G_BISE_LEVELS[i] & 0xFF);
                levelsLe[i * 2 + 1] = (byte)(AstcTables.G_BISE_LEVELS[i] >> 8);
            }
            Assert.Equal(0x38A7C66Cu, Crc32(levelsLe));

            Assert.Equal(0xA1C29B4Bu, Crc32(AstcTables.G_ASTC_QUINT_ENCODE));
            Assert.Equal(0xEAF2C942u, Crc32(AstcTables.G_ASTC_TRIT_ENCODE));

            Assert.Equal(256 * 5, AstcTables.S_TRIT_DECODE.Length);
            Assert.Equal(0x8D5079DAu, Crc32(AstcTables.S_TRIT_DECODE));

            Assert.Equal(128 * 3, AstcTables.S_QUINT_DECODE.Length);
            Assert.Equal(0x13956C35u, Crc32(AstcTables.S_QUINT_DECODE));
        }

        [Fact]
        public void TritQuintTablesInverseAndSpecProcedures()
        {
            for (int idx = 0; idx < 243; idx++)
            {
                byte code = AstcTables.G_ASTC_TRIT_ENCODE[idx];
                ReadOnlySpan<byte> d = AstcTables.GetTritDecode(code);
                int back = d[0] + 3 * d[1] + 9 * d[2] + 27 * d[3] + 81 * d[4];
                Assert.Equal(idx, back);
            }
            for (int idx = 0; idx < 125; idx++)
            {
                byte code = AstcTables.G_ASTC_QUINT_ENCODE[idx];
                ReadOnlySpan<byte> d = AstcTables.GetQuintDecode(code);
                int back = d[0] + 5 * d[1] + 25 * d[2];
                Assert.Equal(idx, back);
            }

            int tritNc = 0;
            for (int c = 0; c < 256; c++)
            {
                ReadOnlySpan<byte> d = AstcTables.GetTritDecode(c);
                int i = d[0] + 3 * d[1] + 9 * d[2] + 27 * d[3] + 81 * d[4];
                if (AstcTables.G_ASTC_TRIT_ENCODE[i] != c) tritNc++;
            }
            int quintNc = 0;
            for (int c = 0; c < 128; c++)
            {
                ReadOnlySpan<byte> d = AstcTables.GetQuintDecode(c);
                int i = d[0] + 5 * d[1] + 25 * d[2];
                if (AstcTables.G_ASTC_QUINT_ENCODE[i] != c) quintNc++;
            }
            Assert.Equal(13, tritNc);
            Assert.Equal(3, quintNc);
        }

        [Fact]
        public void DequantTableCrcsMatchSpec()
        {
            uint[] weightCrcs =
            {
                0xFC9DC013u, 0x8790BC11u, 0x1DC9284Du, 0x04256E1Bu,
                0x4C10C03Fu, 0xDCB5D560u, 0x374F365Eu, 0x4BF82841u,
                0x01138635u, 0xFB327EF3u, 0x082507DAu, 0xE39C4B7Au,
            };
            uint[] endpointCrcs =
            {
                0xFA558E71u, 0x389BF1D7u, 0x410F0D36u, 0x9BB9771Bu,
                0x01C8D9F8u, 0x81E2441Cu, 0xA5D1DB5Fu, 0x247574C4u,
                0xE7DB0A99u, 0xB145B428u, 0x249089A1u, 0xB78C5D7Fu,
                0x19986473u, 0x885F6EB3u, 0x181231A8u, 0x55B828F3u,
                0xB70B4C26u,
            };

            var allW = new List<byte>();
            for (uint r = 0u; r < 12u; r++)
            {
                byte[] s = SerializeDequantTable(AstcTables.G_DEQUANT_TABLES.GetWeightTab(r)!);
                Assert.Equal(weightCrcs[r], Crc32(s));
                allW.AddRange(s);
            }

            var allE = new List<byte>();
            for (uint r = 4u; r < 21u; r++)
            {
                byte[] s = SerializeDequantTable(AstcTables.G_DEQUANT_TABLES.GetEndpointTab(r)!);
                Assert.Equal(endpointCrcs[r - 4u], Crc32(s));
                allE.AddRange(s);
            }

            Assert.Equal(0xACA77249u, Crc32(allW.ToArray()));
            Assert.Equal(0x370F375Fu, Crc32(allE.ToArray()));

            Assert.Equal(new byte[] { 0, 64, 12, 52, 25, 39 }, AstcTables.G_DEQUANT_TABLES.GetWeightTab(4u)!.IseToVal.ToArray());
            Assert.Equal(new byte[] { 0, 64, 17, 47, 5, 59, 23, 41, 11, 53, 28, 36 }, AstcTables.G_DEQUANT_TABLES.GetWeightTab(7u)!.IseToVal.ToArray());
        }

        [Fact]
        public void CreateQuantTablesMatchesGlobalAndRejectsBadInputs()
        {
            for (uint r = 0u; r < 12u; r++)
            {
                int levels = (int)AstcConstants.GetIseLevels(r)!.Value;
                byte[] a = new byte[65], b = new byte[levels], c = new byte[levels], d = new byte[levels];
                Array.Fill(a, (byte)0xA5); Array.Fill(b, (byte)0xA5); Array.Fill(c, (byte)0xA5); Array.Fill(d, (byte)0xA5);
                Assert.Equal(AstcError.None, AstcTables.CreateQuantTablesQuiet(a, b, c, d, r, true));
                DequantTable t = AstcTables.G_DEQUANT_TABLES.GetWeightTab(r)!;
                Assert.Equal(t.ValToIse.ToArray(), a);
                Assert.Equal(t.IseToVal.ToArray(), b);
                Assert.Equal(t.IseToRank.ToArray(), c);
                Assert.Equal(t.RankToIse.ToArray(), d);
                for (int k = 1; k < levels; k++)
                    Assert.True(t.GetRankToVal((uint)k)!.Value > t.GetRankToVal((uint)(k - 1))!.Value);
            }

            foreach (uint r in new uint[] { 0, 1, 2, 3, 21, 255, uint.MaxValue })
            {
                Assert.Null(AstcTables.DequantBiseEndpoint(0u, r));
                Assert.Null(AstcTables.FindNearestBiseEndpoint(0, r));
                Assert.Equal(AstcError.InvalidIseRange, AstcTables.CreateQuantTablesQuiet(null, null, null, null, r, false));
                Assert.Null(AstcTables.G_DEQUANT_TABLES.GetEndpointTab(r));
            }
            foreach (uint r in new uint[] { 12, 20, 21, uint.MaxValue })
            {
                Assert.Null(AstcTables.DequantBiseWeight(0u, r));
                Assert.Null(AstcTables.FindNearestBiseWeight(0, r));
                Assert.Equal(AstcError.InvalidIseRange, AstcTables.CreateQuantTablesQuiet(null, null, null, null, r, true));
                Assert.Null(AstcTables.G_DEQUANT_TABLES.GetWeightTab(r));
            }
            Assert.Equal(AstcError.BufferTooSmall, AstcTables.CreateQuantTablesQuiet(new byte[64], null, null, null, 0u, true));
            Assert.Equal(AstcError.BufferTooSmall, AstcTables.CreateQuantTablesQuiet(null, null, new byte[5], null, 4u, false));

            // Global singleton tables are read-only and reject mutation via Init().
            DequantTable globalEp = AstcTables.G_DEQUANT_TABLES.GetEndpointTab(4u)!;
            DequantTable globalWt = AstcTables.G_DEQUANT_TABLES.GetWeightTab(0u)!;
            Assert.True(globalEp.IsReadOnly);
            Assert.True(globalWt.IsReadOnly);
            Assert.Throws<InvalidOperationException>(() => globalEp.Init(false, 8u));
            Assert.Throws<InvalidOperationException>(() => globalWt.Init(true, 2u));
            DequantTable cloned = globalEp.Clone();
            Assert.False(cloned.IsReadOnly);
            cloned.Init(false, 8u);
            Assert.Equal(8, cloned.IseToVal.Length);

            // DequantTables struct API & resize semantics
            var dt = new DequantTables();
            Assert.False(dt.InitializedFlag);
            dt.Init();
            Assert.True(dt.ContentEquals(AstcTables.G_DEQUANT_TABLES));
            DequantTable tab = dt.GetEndpointTab(4u)!;
            Assert.False(tab.IsReadOnly);
            tab.Init(false, 8u);
            Assert.Equal(new byte[] { 0, 255, 51, 204, 102, 153, 0, 0 }, tab.IseToVal.ToArray());
            tab.Init(true, 2u);
            Assert.Equal(65, tab.ValToIse.Length);
            Assert.Equal(new byte[] { 0, 255 }, tab.IseToVal.ToArray());
            dt.Init(); // already initialized -> no-op
            Assert.False(dt.ContentEquals(AstcTables.G_DEQUANT_TABLES));
            AstcTables.InitTables();
        }

        // =====================================================================
        // uint128.rs -> Uint128 tests (verified against BigInteger oracle)
        // =====================================================================

        private static readonly BigInteger Two128 = BigInteger.One << 128;
        private static readonly BigInteger Mask128 = Two128 - BigInteger.One;
        private static readonly BigInteger Two127 = BigInteger.One << 127;

        private static BigInteger ToBigUnsigned(Uint128 v) => ((BigInteger)v.Hi << 64) | (BigInteger)v.Lo;

        private static BigInteger ToBigSigned(Uint128 v)
        {
            BigInteger u = ToBigUnsigned(v);
            return u >= Two127 ? u - Two128 : u;
        }

        private static Uint128 FromBig(BigInteger b)
        {
            BigInteger m = b & Mask128;
            return new Uint128((ulong)(m & ulong.MaxValue), (ulong)(m >> 64));
        }

        [Fact]
        public void Uint128HalvesBytesReversalAndFormatting()
        {
            var v = new Uint128(0x0123456789ABCDEFul, 0xFEDCBA9876543210ul);
            Assert.Equal(0x0123456789ABCDEFul, v.GetLow());
            Assert.Equal(0xFEDCBA9876543210ul, v.GetHigh());
            Assert.Equal((byte)0xEF, v.AsU8());
            Assert.Equal((ushort)0xCDEF, v.AsU16());
            Assert.Equal(0x89ABCDEFu, v.AsU32());
            Assert.Equal(v.Lo, v.AsU64());

            byte[] le = v.ToLeBytes();
            Assert.Equal(v, Uint128.FromLeBytes(le));
            Assert.Equal("0xfedcba98765432100123456789abcdef", v.ToHexString());

            // Bit reversal & byteswap
            Assert.Equal(v, v.ReverseBits().ReverseBits());
            Assert.Equal(v, v.GetByteswapped().GetByteswapped());
            Assert.Equal(new Uint128(0ul, 1ul << 63), Uint128.One.ReverseBits());
            Assert.Equal(new Uint128(0x1032547698BADCFEul, 0xEFCDAB8967452301ul), v.GetByteswapped());

            Assert.Equal(new Uint128(unchecked((ulong)(-2L)), ulong.MaxValue), Uint128.FromSigned(-2L));
            Assert.Equal(new Uint128(3ul, 0ul), Uint128.FromSigned(3L));

            // Formatting
            Assert.Equal("0", Uint128.Zero.FormatUnsigned());
            Assert.Equal("-1", Uint128.MaxValue.FormatSigned());
            Assert.Equal("-170141183460469231731687303715884105728", (Uint128.One << 127).FormatSigned());
            Assert.Equal("340282366920938463463374607431768211455", Uint128.MaxValue.FormatUnsigned());
        }

        [Fact]
        public void Uint128ArithmeticMatchesBigIntegerAndNeverOverflows()
        {
            var rng = new Pcg32(5);
            var vals = new List<Uint128>
            {
                Uint128.Zero,
                Uint128.One,
                Uint128.FromU64(10ul),
                Uint128.MaxValue,
                Uint128.One << 127,
                new Uint128(ulong.MaxValue, 0ul),
                new Uint128(0ul, 1ul),
            };
            for (int i = 0; i < 120; i++)
            {
                ulong a = rng.NextU32() | ((ulong)rng.NextU32() << 32);
                ulong b = rng.NextU32() | ((ulong)rng.NextU32() << 32);
                vals.Add(new Uint128(a, b));
            }

            foreach (Uint128 a in vals)
            {
                BigInteger x = ToBigUnsigned(a);
                BigInteger xs = ToBigSigned(a);
                foreach (Uint128 b in vals)
                {
                    BigInteger y = ToBigUnsigned(b);
                    BigInteger ys = ToBigSigned(b);

                    Assert.Equal(FromBig(x + y), a + b);
                    Assert.Equal(FromBig(x - y), a - b);
                    Assert.Equal(FromBig(x * y), a * b);
                    Assert.Equal(FromBig(x | y), a | b);
                    Assert.Equal(FromBig(x & y), a & b);
                    Assert.Equal(FromBig(x ^ y), a ^ b);

                    (Uint128 q, Uint128 rem) = Uint128.Divide(a, b);
                    if (y.IsZero)
                    {
                        Assert.Equal(Uint128.MaxValue, q);
                        Assert.Equal(Uint128.Zero, rem);
                    }
                    else
                    {
                        BigInteger wantQ = BigInteger.DivRem(x, y, out BigInteger wantR);
                        Assert.Equal(FromBig(wantQ), q);
                        Assert.Equal(FromBig(wantR), rem);
                    }
                    Assert.Equal(q, a / b);
                    Assert.Equal(rem, a % b);

                    Assert.Equal(x < y, a < b);
                    Assert.Equal(xs < ys, a.SignedLess(b));
                    Assert.Equal(xs >= ys, a.SignedGreaterEqual(b));
                    Assert.Equal(xs <= ys, a.SignedLessEqual(b));
                    Assert.Equal(xs > ys, a.SignedGreater(b));
                }

                Assert.Equal(FromBig(-x), -a);
                Assert.Equal(FromBig(Mask128 ^ x), ~a);
                Assert.Equal(FromBig(BigInteger.Abs(xs)), a.Abs());
                Assert.Equal(x.IsZero, a.IsZero);
                Assert.Equal(!x.IsZero, a.IsNonZero);
                Assert.Equal(x == Mask128, a.IsAllOnes);

                foreach (int s in new[] { 0, 1, 63, 64, 127, 128, 200, -1 })
                {
                    Uint128 want;
                    if (s < 0)
                        want = a;
                    else if (s >= 128)
                        want = xs < 0 ? Uint128.MaxValue : Uint128.Zero;
                    else
                        want = FromBig(xs >> s);
                    Assert.Equal(want, a.SignedShiftRight(s));
                }

                Uint128 c = a;
                c++;
                Assert.Equal(a + Uint128.One, c);
                c--;
                Assert.Equal(a, c);
            }

            Assert.Equal(-Math.Pow(2.0, 127.0), (Uint128.One << 127).GetSignedDouble());
            Assert.Equal(-5.0, (-Uint128.FromU64(5ul)).GetSignedDouble());
        }

        [Fact]
        public void Uint128ShiftsAndBitfieldsFollowCpp()
        {
            var v = new Uint128(0x0123456789ABCDEFul, 0xFEDCBA9876543210ul);
            BigInteger x = ToBigUnsigned(v);

            for (int s = 0; s <= 200; s++)
            {
                Assert.Equal(s >= 128 ? Uint128.Zero : FromBig(x >> s), v >> s);
                Assert.Equal(s >= 128 ? Uint128.Zero : FromBig(x << s), v << s);
            }
            foreach (int s in new[] { -1, -64, int.MinValue })
            {
                Assert.Equal(v, v >> s);
                Assert.Equal(v, v << s);
            }

            for (uint ofs = 0u; ofs < 128u; ofs++)
            {
                uint maxLen = Math.Min(64u, 128u - ofs);
                for (uint len = 1u; len <= maxLen; len++)
                {
                    BigInteger mask = len == 64u ? (BigInteger)ulong.MaxValue : ((BigInteger.One << (int)len) - BigInteger.One);
                    Assert.Equal((ulong)((x >> (int)ofs) & mask), v.GetBits64(ofs, len));
                    ulong val = 0x5A5A5A5A5A5A5A5Aul & (ulong)mask;
                    Uint128 w = v.SetBits(val, ofs, len);
                    BigInteger want = (x & (~(mask << (int)ofs) & Mask128)) | (((BigInteger)val << (int)ofs) & Mask128);
                    Assert.Equal(FromBig(want), w);
                }
            }

            // Out-of-contract C++ release behavior
            Assert.Equal((ulong)(x >> 120), v.GetBits64(120u, 64u));
            Assert.Equal(0ul, v.GetBits64(128u, 8u));
            Assert.Equal(0ul, v.GetBits64(0x7FFFFFFFu, 8u));
            Assert.Equal(0xEFul, v.GetBits64(0x80000000u, 8u));
            Assert.Equal(0xCDEFul, v.GetBits64(uint.MaxValue, 16u));
            Assert.Equal(0ul, v.GetBits64(5u, 0u));
            Assert.Equal(v.Lo, v.GetBits64(0u, 65u));

            uint bitOfs = uint.MaxValue - 3u;
            Assert.Equal(0xEFu, v.NextBits(ref bitOfs, 8u));
            Assert.Equal(4u, bitOfs);
            Assert.Equal(0x789ABCDEu, v.GetBits(4u, 40u));
        }

        // =====================================================================
        // bise.rs -> Bise tests
        // =====================================================================

        [Fact]
        public void BiseEncodersAgreeAndRoundTrip()
        {
            var rng = new Pcg32(1);
            for (uint r = 0u; r < AstcConstants.TOTAL_ISE_RANGES; r++)
            {
                int ri = (int)r;
                uint levels = AstcConstants.GetIseLevels(r)!.Value;
                var row = AstcTables.G_ISE_RANGE_TABLE[ri];
                uint n = (uint)row.Bits;
                int gs = row.Trits != 0 ? 5 : (row.Quints != 0 ? 3 : 1);
                uint groupBits = gs == 5 ? (5u * n + 8u) : (gs == 3 ? (3u * n + 7u) : n);

                for (int count = 0; count <= 64; count++)
                {
                    uint seq = (uint)AstcConstants.GetIseSequenceBits(count, ri)!.Value;
                    uint numGroups = count == 0 ? 0u : (uint)((count - 1) / gs + 1);
                    uint written = numGroups * groupBits;
                    Assert.True(written >= seq);
                    if (written > 160u)
                        continue;

                    byte[] vals = new byte[count];
                    byte[] init = new byte[16];
                    byte[] a = new byte[16];
                    byte[] b = new byte[16];
                    byte[] z = new byte[16];
                    byte[] decoded = new byte[count];

                    for (int iter = 0; iter < 4; iter++)
                    {
                        for (int i = 0; i < count; i++)
                            vals[i] = (byte)rng.Below(levels);
                        uint pos = rng.Below(161u - written);
                        for (int i = 0; i < 16; i++)
                            init[i] = (byte)rng.Below(256u);
                        Buffer.BlockCopy(init, 0, a, 0, 16);
                        Buffer.BlockCopy(init, 0, b, 0, 16);
                        uint sa = 5u, sb = 5u;

                        Assert.Equal(AstcError.None, Bise.EncodeBiseQuiet(a, vals, pos, ri, ref sa));
                        Assert.Equal(AstcError.None, Bise.EncodeBiseFastQuiet(b, vals, pos, ri, ref sb));
                        Assert.Equal(a, b);
                        Assert.Equal(sa, sb);
                        Assert.Equal(5u + written, sa);

                        Array.Clear(z, 0, 16);
                        Assert.Equal(AstcError.None, Bise.EncodeBiseQuiet(z, vals, pos, ri));
                        if (count > 0 && pos + seq <= 128u)
                        {
                            Array.Clear(decoded, 0, count);
                            Assert.Equal(AstcError.None, Bise.DecodeBiseQuiet(r, decoded, z, pos));
                            Assert.Equal(vals, decoded);
                        }

                        for (int i = 0; i < 16; i++)
                            Assert.Equal((byte)(init[i] | z[i]), a[i]);
                    }
                }
            }
        }

        [Fact]
        public void BiseContractErrorsAndOverrunSemantics()
        {
            byte[] d = new byte[16];
            byte[] zero1 = { 0 };
            foreach (int r in new[] { -1, 21, 1000, int.MinValue })
            {
                Assert.Equal(AstcError.InvalidIseRange, Bise.EncodeBiseQuiet(d, zero1, 0u, r));
                Assert.Equal(AstcError.InvalidIseRange, Bise.EncodeBiseFastQuiet(d, zero1, 0u, r));
            }

            for (uint r = 0u; r < AstcConstants.TOTAL_ISE_RANGES; r++)
            {
                int ri = (int)r;
                uint levels = AstcConstants.GetIseLevels(r)!.Value;
                if (levels <= 255u)
                {
                    byte[] bad = { 0, (byte)levels };
                    uint s = 7u;
                    Assert.Equal(AstcError.ValueOutOfRange, Bise.EncodeBiseQuiet(d, bad, 0u, ri, ref s));
                    Assert.Equal(AstcError.ValueOutOfRange, Bise.EncodeBiseFastQuiet(d, bad, 0u, ri, ref s));
                    Assert.Equal(7u, s);
                }
                Assert.Equal(AstcError.BufferTooSmall, Bise.EncodeBiseQuiet(d, zero1, 161u, ri));
                Assert.Equal(AstcError.BufferTooSmall, Bise.EncodeBiseFastQuiet(d, zero1, uint.MaxValue, ri));
                Assert.Equal(AstcError.None, Bise.EncodeBiseQuiet(d, ReadOnlySpan<byte>.Empty, uint.MaxValue, ri));
                Assert.Equal(AstcError.None, Bise.EncodeBiseFastQuiet(d, ReadOnlySpan<byte>.Empty, uint.MaxValue, ri));
            }
            Assert.Equal(new byte[16], d);

            byte[] block = new byte[16];
            for (int i = 0; i < 16; i++)
                block[i] = (byte)((i * 17 + 3) & 0xFF);
            byte[] v = new byte[2];
            Assert.Equal(AstcError.None, Bise.DecodeBiseQuiet(20u, v, block, 120u));
            Assert.Equal(new byte[] { block[15], 0 }, v);
            Assert.Equal(AstcError.None, Bise.DecodeBiseQuiet(20u, v, block, 0x80000000u));
            Assert.Equal(new byte[] { block[0], block[0] }, v);
            Assert.Equal(AstcError.None, Bise.DecodeBiseQuiet(20u, v, block, uint.MaxValue - 7u));
            Assert.Equal(new byte[] { block[0], block[0] }, v);
            Assert.Equal(AstcError.None, Bise.DecodeBiseQuiet(20u, v, block, 1000u));
            Assert.Equal(new byte[] { 0, 0 }, v);
            Assert.Equal(AstcError.InvalidIseRange, Bise.DecodeBiseQuiet(21u, v, block, 0u));

            // RevDword / RevQword
            Assert.Equal(0x80000000u, Bise.RevDword(1u));
            Assert.Equal(0x8000000000000000ul, Bise.RevQword(1ul));
        }

        // =====================================================================
        // blocks.rs -> Blocks tests
        // =====================================================================

        [Fact]
        public void BlocksActiveMemberEqualityAndHelpers()
        {
            var a = new LogAstcBlock();
            var b = a.Clone();
            a.Weights[3] = 7;
            Assert.NotEqual(a, b);
            a.SolidColorFlagLdr = true;
            b.SolidColorFlagLdr = true;
            Assert.Equal(a, b); // weights inactive in a solid block
            a.SolidColor[1] = 1;
            Assert.NotEqual(a, b);
            a.Clear();
            Assert.Equal(new LogAstcBlock(), a);

            Blocks.SetLdrSolidBlock(b, 0x12u, 0xFFu, 0u, 0x10001u);
            Assert.True(b.SolidColorFlagLdr);
            Assert.Equal(new ushort[] { 0x1212, 0xFFFF, 0, 0x0101 }, b.SolidColor);

            var s = new PackStats { HeaderBits = 5u };
            s.Clear();
            Assert.Equal(default(PackStats), s);

            // AstcBlock byte indexer & Uint128 round-trip
            var blk = new AstcBlock();
            for (int i = 0; i < 16; i++)
                blk[i] = (byte)(i * 11 + 5);
            byte[] arr = blk.ToArray();
            Assert.Equal(blk, AstcBlock.FromBytes(arr));
            Assert.Equal(blk, AstcBlock.FromUint128(blk.ToUint128()));
            for (int i = 0; i < 16; i++)
                Assert.Equal((byte)(i * 11 + 5), blk[i]);
            Assert.Throws<ArgumentOutOfRangeException>(() => { _ = blk[-1]; });
            Assert.Throws<ArgumentOutOfRangeException>(() => { _ = blk[16]; });
        }

        // =====================================================================
        // block_mode.rs -> BlockMode tests
        // =====================================================================

        [Fact]
        public void SDecRowsCrcAndAll2048BlockModesMatchSpec()
        {
            byte[] rowBytes = new byte[10 * 11];
            for (int i = 0; i < 10; i++)
            {
                AstcDecRow r = BlockMode.S_DEC_ROWS[i];
                int o = i * 11;
                rowBytes[o + 0] = unchecked((byte)r.DpOfs);
                rowBytes[o + 1] = unchecked((byte)r.POfs);
                rowBytes[o + 2] = unchecked((byte)r.WOfs);
                rowBytes[o + 3] = unchecked((byte)r.WSize);
                rowBytes[o + 4] = unchecked((byte)r.HOfs);
                rowBytes[o + 5] = unchecked((byte)r.HSize);
                rowBytes[o + 6] = unchecked((byte)r.WBias);
                rowBytes[o + 7] = unchecked((byte)r.HBias);
                rowBytes[o + 8] = unchecked((byte)r.P0Ofs);
                rowBytes[o + 9] = unchecked((byte)r.P1Ofs);
                rowBytes[o + 10] = unchecked((byte)r.P2Ofs);
            }
            Assert.Equal(0x48AD5487u, Crc32(rowBytes));

            int valid = 0;
            int voidCount = 0;
            var tab = new List<byte>(2048 * 4);
            var blk = new LogAstcBlock();
            var re = new LogAstcBlock();

            for (uint m = 0u; m < 2048u; m++)
            {
                if ((m & 0x1FFu) == 0x1FCu)
                    voidCount++;

                blk.Clear();
                Uint128 u = Uint128.FromU64(m);
                AstcError err = BlockMode.DecodeConfig(in u, blk, true);
                if (err == AstcError.None && !blk.IsSolid)
                {
                    valid++;
                    tab.Add(blk.GridWidth);
                    tab.Add(blk.GridHeight);
                    tab.Add(blk.DualPlane ? (byte)1 : (byte)0);
                    tab.Add(blk.WeightIseRange);

                    re.Clear();
                    re.GridWidth = blk.GridWidth;
                    re.GridHeight = blk.GridHeight;
                    re.DualPlane = blk.DualPlane;
                    re.WeightIseRange = blk.WeightIseRange;
                    Assert.Equal(AstcError.None, BlockMode.GetConfigBits(re, out uint gotM));
                    Assert.Equal(m, gotM);
                }
                else
                {
                    tab.Add(0xFF); tab.Add(0xFF); tab.Add(0xFF); tab.Add(0xFF);
                }
            }

            Assert.Equal(1872, valid);
            Assert.Equal(4, voidCount);
            Assert.Equal(0x41C4993Bu, Crc32(tab.ToArray()));

            int accepted = 0;
            for (byte w = 0; w <= 15; w++)
            {
                for (byte h = 0; h <= 15; h++)
                {
                    for (int dpi = 0; dpi < 2; dpi++)
                    {
                        bool dp = dpi != 0;
                        for (byte r = 0; r < 12; r++)
                        {
                            re.Clear();
                            re.GridWidth = w;
                            re.GridHeight = h;
                            re.DualPlane = dp;
                            re.WeightIseRange = r;
                            if (BlockMode.GetConfigBits(re, out uint m) == AstcError.None)
                            {
                                accepted++;
                                blk.Clear();
                                Uint128 u = Uint128.FromU64(m);
                                Assert.Equal(AstcError.None, BlockMode.DecodeConfig(in u, blk, true));
                                Assert.False(blk.IsSolid);
                                Assert.Equal((w, h, dp, r), (blk.GridWidth, blk.GridHeight, blk.DualPlane, blk.WeightIseRange));
                            }
                        }
                    }
                }
            }
            Assert.Equal(1872, accepted);
        }

        [Fact]
        public void BlockSizeHelpersMatchSpec()
        {
            for (uint i = 0u; i < AstcConstants.NUM_ASTC_BLOCK_SIZES; i++)
            {
                uint w = AstcTables.G_ASTC_BLOCK_SIZES[(int)i].Width;
                uint h = AstcTables.G_ASTC_BLOCK_SIZES[(int)i].Height;
                Assert.True(BlockMode.IsValidBlockSize(w, h));
                Assert.Equal(i, BlockMode.GetBlockSizeIndex(w, h));
                Assert.Equal(i, BlockMode.FindAstcBlockSizeIndex(w, h));
                Assert.Equal((w, h), BlockMode.GetAstcBlockSizeByIndex(i));
                Assert.True(BlockMode.GetBitrateFromBlockSize(w, h) > 0.0f);
            }
            Assert.False(BlockMode.IsValidBlockSize(4u, 5u));
            Assert.Equal(AstcConstants.BLOCK_SIZE_4X4, BlockMode.GetBlockSizeIndex(3u, 3u));
            Assert.Equal(AstcConstants.BLOCK_SIZE_4X4, BlockMode.GetBlockSizeIndex(uint.MaxValue, uint.MaxValue));
            Assert.Null(BlockMode.FindAstcBlockSizeIndex(4u, 5u));
            Assert.Null(BlockMode.GetAstcBlockSizeByIndex(14u));
            Assert.Equal(0u, DetOps.SingleToUInt32Bits(BlockMode.GetBitrateFromBlockSize(4u, 5u)));
        }

        // =====================================================================
        // partition.rs -> Partition tests
        // =====================================================================

        [Fact]
        public void Hash52AndPartitionLutCrcsMatchSpec()
        {
            Assert.Equal(0u, Partition.Hash52(0u));
            Assert.Equal(0x0C46F563u, Partition.Hash52(1u));
            Assert.Equal(0xBD3D4343u, Partition.Hash52(1024u));
            Assert.Equal(0x94F75EB7u, Partition.Hash52(2047u));
            Assert.Equal(0x85C559B5u, Partition.Hash52(4095u));

            TexelPartitionTable t = Partition.TexelPartitions;
            Assert.Equal(1024, t.Length);
            Assert.Equal(0x654ABD2Fu, Crc32(t.AsSpan()));
            Assert.Equal((byte)136, t[0, 0, 0]);
            Assert.Same(t, Partition.TexelPartitions);

            var p4 = new List<byte>(853000);
            var all = new List<byte>(2558976);
            for (int bi = 0; bi < (int)AstcConstants.NUM_ASTC_BLOCK_SIZES; bi++)
            {
                uint w = AstcTables.G_ASTC_BLOCK_SIZES[bi].Width;
                uint h = AstcTables.G_ASTC_BLOCK_SIZES[bi].Height;
                bool small = Partition.IsSmallBlock(w, h);
                for (uint seed = 0u; seed < 1024u; seed++)
                    for (uint y = 0u; y < h; y++)
                        for (uint x = 0u; x < w; x++)
                            p4.Add((byte)Partition.ComputeTexelPartition(seed, x, y, 0u, 4, small));

                for (int np = 2; np <= 4; np++)
                    for (uint seed = 0u; seed < 1024u; seed++)
                        for (uint y = 0u; y < h; y++)
                            for (uint x = 0u; x < w; x++)
                                all.Add((byte)Partition.ComputeTexelPartition(seed, x, y, 0u, np, small));
            }
            Assert.Equal(0xFD82F156u, Crc32(p4.ToArray()));
            Assert.Equal(2558976, all.Count);
            Assert.Equal(0xFE9344CDu, Crc32(all.ToArray()));
        }

        [Fact]
        public void PartitionLutEqualsComputeTexelPartition()
        {
            for (int bi = 0; bi < (int)AstcConstants.NUM_ASTC_BLOCK_SIZES; bi++)
            {
                uint w = AstcTables.G_ASTC_BLOCK_SIZES[bi].Width;
                uint h = AstcTables.G_ASTC_BLOCK_SIZES[bi].Height;
                bool small = Partition.IsSmallBlock(w, h);
                for (uint seed = 0u; seed < 1024u; seed++)
                {
                    for (uint y = 0u; y < h; y++)
                    {
                        for (uint x = 0u; x < w; x++)
                        {
                            for (uint np = 2u; np <= 3u; np++)
                            {
                                int want = Partition.ComputeTexelPartition(seed, x, y, 0u, (int)np, small);
                                Assert.Equal(want, Partition.GetPrecomputedTexelPartition(w, h, seed, x, y, np));
                            }
                        }
                    }
                }
            }

            Assert.Null(Partition.GetPrecomputedTexelPartition(4u, 4u, 1024u, 0u, 0u, 2u));
            Assert.Null(Partition.GetPrecomputedTexelPartition(12u, 12u, 0u, 12u, 0u, 2u));
            Assert.NotNull(Partition.GetPrecomputedTexelPartition(4u, 4u, 5u, 11u, 11u, 4u));
            Assert.True(Partition.IsSmallBlock(6u, 5u));
            Assert.False(Partition.IsSmallBlock(6u, 6u));
            Assert.False(Partition.IsSmallBlock(uint.MaxValue, 2u));

            // Out-of-contract arguments never throw under CheckForOverflowUnderflow=true
            _ = Partition.ComputeTexelPartition(uint.MaxValue, uint.MaxValue, uint.MaxValue, 7u, int.MinValue, true);
            _ = Partition.ComputeTexelPartition(3u, 1u, 2u, 0u, int.MaxValue, false);
            Partition.PrecomputeTexelPartitions();
        }

        [Fact]
        public void DecodeTablesMatchSpecProceduresAndNearestMatchesBruteForce()
        {
            static uint Bit(uint v, int i) => (v >> i) & 1u;
            static uint Bits(uint v, int hi, int lo) => (v >> lo) & ((1u << (hi - lo + 1)) - 1u);

            for (uint t = 0u; t < 256u; t++)
            {
                uint c, t4, t3;
                if (Bits(t, 4, 2) == 7u)
                {
                    c = (Bits(t, 7, 5) << 2) | Bits(t, 1, 0);
                    t4 = 2u; t3 = 2u;
                }
                else
                {
                    c = Bits(t, 4, 0);
                    if (Bits(t, 6, 5) == 3u)
                    {
                        t4 = 2u; t3 = Bit(t, 7);
                    }
                    else
                    {
                        t4 = Bit(t, 7); t3 = Bits(t, 6, 5);
                    }
                }
                uint t2, t1, t0;
                if (Bits(c, 1, 0) == 3u)
                {
                    t2 = 2u; t1 = Bit(c, 4);
                    t0 = (Bit(c, 3) << 1) | (Bit(c, 2) & (Bit(c, 3) ^ 1u));
                }
                else if (Bits(c, 3, 2) == 3u)
                {
                    t2 = 2u; t1 = 2u; t0 = Bits(c, 1, 0);
                }
                else
                {
                    t2 = Bit(c, 4); t1 = Bits(c, 3, 2);
                    t0 = (Bit(c, 1) << 1) | (Bit(c, 0) & (Bit(c, 1) ^ 1u));
                }
                ReadOnlySpan<byte> td = AstcTables.GetTritDecode((int)t);
                Assert.Equal((byte)t0, td[0]);
                Assert.Equal((byte)t1, td[1]);
                Assert.Equal((byte)t2, td[2]);
                Assert.Equal((byte)t3, td[3]);
                Assert.Equal((byte)t4, td[4]);
            }

            for (uint q = 0u; q < 128u; q++)
            {
                uint q0, q1, q2;
                if (Bits(q, 2, 1) == 3u && Bits(q, 6, 5) == 0u)
                {
                    q2 = (Bit(q, 0) << 2) | ((Bit(q, 4) & (Bit(q, 0) ^ 1u)) << 1) | (Bit(q, 3) & (Bit(q, 0) ^ 1u));
                    q1 = 4u; q0 = 4u;
                }
                else
                {
                    uint c;
                    if (Bits(q, 2, 1) == 3u)
                    {
                        q2 = 4u;
                        c = (Bits(q, 4, 3) << 3) | ((Bit(q, 6) ^ 1u) << 2) | ((Bit(q, 5) ^ 1u) << 1) | Bit(q, 0);
                    }
                    else
                    {
                        q2 = Bits(q, 6, 5);
                        c = Bits(q, 4, 0);
                    }
                    if (Bits(c, 2, 0) == 5u)
                    {
                        q1 = 4u; q0 = Bits(c, 4, 3);
                    }
                    else
                    {
                        q1 = Bits(c, 4, 3); q0 = Bits(c, 2, 0);
                    }
                }
                ReadOnlySpan<byte> qd = AstcTables.GetQuintDecode((int)q);
                Assert.Equal((byte)q0, qd[0]);
                Assert.Equal((byte)q1, qd[1]);
                Assert.Equal((byte)q2, qd[2]);
            }

            // Nearest matches brute force across wide signed range (incl. int.MinValue / int.MaxValue)
            for (uint r = 4u; r < 21u; r++)
            {
                DequantTable tab = AstcTables.G_DEQUANT_TABLES.GetEndpointTab(r)!;
                for (int v = -300; v < 600; v++)
                {
                    uint got = AstcTables.FindNearestBiseEndpoint(v, r)!.Value;
                    long best = long.MaxValue;
                    int first = 0;
                    for (int i = 0; i < tab.IseToVal.Length; i++)
                    {
                        long d = Math.Abs((long)v - tab.IseToVal[i]);
                        if (d < best) { best = d; first = i; }
                    }
                    Assert.Equal((uint)first, got);
                }
                Assert.Equal(0u, AstcTables.FindNearestBiseEndpoint(int.MinValue, r));
                Assert.NotNull(AstcTables.FindNearestBiseEndpoint(int.MaxValue, r));
            }
        }

        [Fact]
        public void BiseEveryTritAndQuintGroupCodeDecodesExactTuple()
        {
            for (uint r = 0u; r < AstcConstants.TOTAL_ISE_RANGES; r++)
            {
                var row = AstcTables.G_ISE_RANGE_TABLE[(int)r];
                uint n = (uint)row.Bits;
                bool t = row.Trits != 0;
                bool q = row.Quints != 0;
                if (!t && !q)
                    continue;

                int gs = t ? 5 : 3;
                uint ncodes = t ? 256u : 128u;
                uint[] tb = t ? new uint[] { 2, 2, 1, 2, 1 } : new uint[] { 3, 2, 2 };
                byte[] decoded = new byte[gs];

                for (uint code = 0u; code < ncodes; code++)
                {
                    Uint128 bits = Uint128.Zero;
                    int pos = 3;
                    int cofs = 0;
                    for (int i = 0; i < gs; i++)
                    {
                        uint m = (uint)i & ((1u << (int)n) - 1u);
                        bits |= Uint128.FromU64(m) << pos;
                        pos += (int)n;
                        uint cb = (code >> cofs) & ((1u << (int)tb[i]) - 1u);
                        bits |= Uint128.FromU64(cb) << pos;
                        pos += (int)tb[i];
                        cofs += (int)tb[i];
                    }

                    Assert.Equal(AstcError.None, Bise.DecodeBiseU128Quiet(r, decoded, in bits, 3u));
                    ReadOnlySpan<byte> decRow = t ? AstcTables.GetTritDecode((int)code) : AstcTables.GetQuintDecode((int)code);
                    for (int i = 0; i < gs; i++)
                    {
                        byte tv = decRow[i];
                        byte m = (byte)(i & ((1 << (int)n) - 1));
                        Assert.Equal((byte)((tv << (int)n) | m), decoded[i]);
                    }
                }
            }
        }
    }
}
