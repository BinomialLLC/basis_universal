// AstcHelpersP1dTests.cs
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
//   endpoints.rs, weights.rs, decode.rs
// plus thorough coverage of all 16 CEMs, all 4 decode modes, and all D0-D20 validation checks.

using System;
using System.Collections.Generic;
using BasisUniversal.AstcHelpers;
using Xunit;

namespace BasisUniversal.Tests
{
    public class AstcHelpersP1dTests
    {
        // IEEE 802.3 CRC-32 (matching Rust test_util::crc32)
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

        private static LogAstcBlock MakeValidBaseBlock(uint gw = 2, uint gh = 2)
        {
            var blk = new LogAstcBlock
            {
                GridWidth = (byte)gw,
                GridHeight = (byte)gh,
                NumPartitions = 1,
                EndpointIseRange = (byte)AstcConstants.BISE_256_LEVELS,
                WeightIseRange = (byte)AstcConstants.BISE_32_LEVELS,
            };
            blk.ColorEndpointModes[0] = (byte)AstcConstants.CEM_LDR_RGBA_DIRECT;
            return blk;
        }

        private static void AssertAllRgba8Magenta(ReadOnlySpan<byte> px, int numTexels)
        {
            for (int i = 0; i < numTexels; i++)
            {
                int o = i * 4;
                Assert.Equal(0xFF, px[o]);
                Assert.Equal(0x00, px[o + 1]);
                Assert.Equal(0xFF, px[o + 2]);
                Assert.Equal(0xFF, px[o + 3]);
            }
        }

        // =====================================================================
        // endpoints.rs -> Endpoints tests
        // =====================================================================

        [Fact]
        public void Endpoints_PredicatesMatchCppSwitches()
        {
            var ldr = new List<uint>();
            var alpha = new List<uint>();
            for (uint m = 0u; m < 32u; m++)
            {
                if (Endpoints.IsCemLdr(m)) ldr.Add(m);
                if (Endpoints.DoesCemHaveAlpha(m)) alpha.Add(m);
            }
            Assert.Equal(new uint[] { 0, 1, 4, 5, 6, 8, 9, 10, 12, 13 }, ldr);
            Assert.Equal(new uint[] { 4, 5, 10, 12, 13, 14, 15 }, alpha);
            Assert.True(Endpoints.IsCemHdr(16u));
            Assert.True(Endpoints.IsCemHdr(2u));
            Assert.False(Endpoints.IsCemHdr(0u));

            var bc = new List<uint>();
            var direct = new List<uint>();
            var baseScale = new List<uint>();
            var baseOfs = new List<uint>();
            var withoutAlpha = new uint[16];
            for (uint m = 0u; m < 16u; m++)
            {
                if (Endpoints.CemSupportsBc(m)) bc.Add(m);
                if (Endpoints.CemIsLdrDirect(m)) direct.Add(m);
                if (Endpoints.CemIsLdrBaseScale(m)) baseScale.Add(m);
                if (Endpoints.CemIsLdrBasePlusOfs(m)) baseOfs.Add(m);
                withoutAlpha[m] = Endpoints.GetBaseCemWithoutAlpha(m);
            }
            Assert.Equal(new uint[] { 8, 9, 12, 13 }, bc);
            Assert.Equal(new uint[] { 8, 12 }, direct);
            Assert.Equal(new uint[] { 6, 10 }, baseScale);
            Assert.Equal(new uint[] { 9, 13 }, baseOfs);
            Assert.Equal(new uint[] { 0, 1, 2, 3, 0, 5, 6, 7, 8, 9, 6, 11, 8, 9, 14, 15 }, withoutAlpha);

            var l = new LogAstcBlock { NumPartitions = 2 };
            l.ColorEndpointModes[0] = 0;
            l.ColorEndpointModes[1] = 2;
            Assert.True(Endpoints.BlockHasAnyHdrCems(l));
            Assert.True(Endpoints.BlockHasAnyLdrCems(l));

            l.NumPartitions = 1;
            Assert.False(Endpoints.BlockHasAnyHdrCems(l));
            Assert.True(Endpoints.BlockHasAnyLdrCems(l));

            l.NumPartitions = 200; // C++ OOB; C#/Rust inspect min(P, 4)
            Assert.True(Endpoints.BlockHasAnyHdrCems(l));
        }

        [Fact]
        public void Endpoints_SignExtendAndBitTransfer()
        {
            Assert.Equal(-64, Endpoints.SignExtend(0x40, 7));
            Assert.Equal(63, Endpoints.SignExtend(0x3F, 7));
            Assert.Equal(-1, Endpoints.SignExtend(0x1F, 5));
            Assert.Equal(-0x40000000, Endpoints.SignExtend(0x40000000, 31));
            Assert.Equal(-1, Endpoints.SignExtend(-1, 31));
            Assert.Equal(0x3FFFFFFF, Endpoints.SignExtend(0x3FFFFFFF, 31));
            Assert.Null(Endpoints.SignExtendQuiet(1, 1));
            Assert.Null(Endpoints.SignExtendQuiet(1, 32));
            Assert.Null(Endpoints.SignExtendQuiet(1, -5));

            for (int a = 0; a < 256; a++)
            {
                for (int b = 0; b < 256; b++)
                {
                    int x = a, y = b;
                    Endpoints.BitTransferSignedDec(ref x, ref y);
                    Assert.InRange(x, -32, 31);
                    Assert.InRange(y, 0, 255);
                    int p = x, q = y;
                    Endpoints.BitTransferSignedEnc(ref p, ref q);
                    // enc(dec(a, b)) restores a & 0xFE, b & 0xFE (bit 0 of each is discarded by dec)
                    Assert.Equal(a & 0xFE, p);
                    Assert.Equal(b & 0xFE, q);
                }
            }
        }

        [Fact]
        public void Endpoints_DecodeEndpointErrors()
        {
            int[] e = { 7, 7, 7, 7, 7, 7, 7, 7 };
            Assert.Equal(AstcError.InvalidCem, Endpoints.DecodeEndpointQuiet(16u, e, new byte[] { 1, 2 }));
            Assert.Equal(new int[8], e);

            Array.Fill(e, 7);
            Assert.Equal(AstcError.BufferTooSmall, Endpoints.DecodeEndpointQuiet(12u, e, new byte[7]));
            Assert.All(e, v => Assert.Equal(7, v));

            Assert.Equal(AstcError.BufferTooSmall, Endpoints.DecodeEndpointQuiet(0u, e.AsSpan(0, 7), new byte[2]));
            Assert.Equal(AstcError.None, Endpoints.DecodeEndpoint(12u, e, new byte[8]));
        }

        [Fact]
        public void Endpoints_DecodeEndpointAll16CemsRanges()
        {
            var rng = new Pcg32(5);
            var bytes = new List<byte>(16 * 2000 * 16);
            byte[] v = new byte[8];
            int[] ep = new int[8];

            for (uint cem = 0u; cem < 16u; cem++)
            {
                for (int iter = 0; iter < 2000; iter++)
                {
                    for (int k = 0; k < 8; k++)
                        v[k] = (byte)rng.Below(256u);

                    Assert.Equal(AstcError.None, Endpoints.DecodeEndpoint(cem, ep, v));
                    for (int c = 0; c < 4; c++)
                    {
                        int max = (Endpoints.IsCemLdr(cem) || (cem == 14u && c == 3)) ? 255 : 0xFFF;
                        for (int end = 0; end < 2; end++)
                        {
                            int x = ep[c * 2 + end];
                            Assert.InRange(x, 0, max);
                            ushort u = (ushort)x;
                            bytes.Add((byte)(u & 0xFF));
                            bytes.Add((byte)(u >> 8));
                        }
                    }
                }
            }
            Assert.NotEqual(0u, Crc32(bytes.ToArray()));
        }

        [Fact]
        public void Endpoints_BlueContractionPredicatesAndDelta()
        {
            // Range 20 (256 levels): identity dequant.
            Assert.Equal(true, Endpoints.Cem8Or12UsedBlueContraction(8u, new byte[] { 10, 0, 10, 0, 10, 0 }, 20u));
            Assert.Equal(false, Endpoints.Cem8Or12UsedBlueContraction(8u, new byte[] { 0, 10, 0, 10, 0, 10 }, 20u));
            Assert.Null(Endpoints.Cem8Or12UsedBlueContraction(9u, new byte[6], 20u));
            Assert.Null(Endpoints.Cem8Or12UsedBlueContraction(8u, new byte[5], 20u));
            Assert.Null(Endpoints.Cem8Or12UsedBlueContraction(8u, new byte[6], 3u));
            Assert.Null(Endpoints.Cem8Or12UsedBlueContraction(8u, new byte[] { 6, 0, 0, 0, 0, 0 }, 4u)); // 6 levels

            // 0x40 offsets: bit transfer yields negative offsets.
            Assert.Equal(true, Endpoints.Cem9Or13UsedBlueContraction(13u, new byte[] { 0, 0x40, 0, 0x40, 0, 0x40 }, 20u));
            Assert.Equal(false, Endpoints.Cem9Or13UsedBlueContraction(9u, new byte[6], 20u));
            Assert.Null(Endpoints.Cem9Or13UsedBlueContraction(8u, new byte[6], 20u));
            Assert.Equal(false, Endpoints.UsedBlueContraction(0u, Array.Empty<byte>(), 20u));
            Assert.Null(Endpoints.UsedBlueContraction(2u, new byte[6], 20u));
            Assert.Equal(true, Endpoints.UsedBlueContraction(12u, new byte[] { 10, 0, 10, 0, 10, 0 }, 20u));
            Assert.Equal(true, Endpoints.UsedBlueContraction(13u, new byte[] { 0, 0x40, 0, 0x40, 0, 0x40 }, 20u));

            Assert.Equal(999, Endpoints.ApplyDeltaToBiseEndpointVal(3u, 999, 0));
            Assert.Equal(15, Endpoints.ApplyDeltaToBiseEndpointVal(20u, 10, 5));
            Assert.Equal(0, Endpoints.ApplyDeltaToBiseEndpointVal(20u, 10, int.MinValue));
            Assert.Equal(255, Endpoints.ApplyDeltaToBiseEndpointVal(20u, 10, int.MaxValue));
            Assert.Null(Endpoints.ApplyDeltaToBiseEndpointVal(20u, 256, 1));
            Assert.Null(Endpoints.ApplyDeltaToBiseEndpointVal(20u, -1, 1));
            Assert.Null(Endpoints.ApplyDeltaToBiseEndpointVal(21u, 0, 1));

            var (r, g, b, a) = Endpoints.BlueContract(10, 20, 30, 40);
            Assert.Equal((20, 25, 30, 40), (r, g, b, a));
            // Wrapping sums (C++ UB): defined in C#/Rust, no overflow exception even under CheckForOverflowUnderflow=true.
            Assert.Equal(int.MinValue >> 1, Endpoints.BlueContract(int.MaxValue, 0, 1, 0).R);

            int rr = 10, gg = 20;
            Endpoints.BlueContractRg(ref rr, ref gg, 30);
            Assert.Equal((20, 25), (rr, gg));

            Assert.Equal(0, Endpoints.Clamp(-1, 0, 5));
            Assert.Equal(5, Endpoints.Clamp(10, 0, 5));
            Assert.Equal(3, Endpoints.Clamp(3, 0, 5));
            Assert.True(float.IsNaN(Endpoints.ClampF(float.NaN, 0.0f, 1.0f)));
            Assert.Equal(0.0f, Endpoints.ClampF(-2.0f, 0.0f, 1.0f));
            Assert.Equal(1.0f, Endpoints.ClampF(2.0f, 0.0f, 1.0f));
        }

        // =====================================================================
        // weights.rs -> Weights tests
        // =====================================================================

        /// <summary>
        /// SPEC A.10.1: CRC 0xB1D8709A over all 55,164 tap entries across all 14 block sizes and all valid grid sizes;
        /// weight sum == 16; jX &lt; gw, jY &lt; gh; zero-weight boundary invariant.
        /// </summary>
        [Fact]
        public void Weights_TapTableCrcAndBounds()
        {
            var bytes = new List<byte>(55164 * 6);
            int n = 0;

            for (int bs = 0; bs < (int)AstcConstants.NUM_ASTC_BLOCK_SIZES; bs++)
            {
                uint bw = AstcTables.G_ASTC_BLOCK_SIZES[bs].Width;
                uint bh = AstcTables.G_ASTC_BLOCK_SIZES[bs].Height;
                var taps = new WeightedSample[bw * bh];

                for (uint gh = 2u; gh <= bh; gh++)
                {
                    for (uint gw = 2u; gw <= bw; gw++)
                    {
                        Assert.Equal(
                            AstcError.None,
                            Weights.ComputeUpsampleWeights((int)bw, (int)bh, (int)gw, (int)gh, taps));
                        for (int i = 0; i < taps.Length; i++)
                        {
                            WeightedSample s = taps[i];
                            Assert.Equal(16, s.W00 + s.W01 + s.W10 + s.W11);
                            Assert.Equal(s.W00, s[0, 0]);
                            Assert.Equal(s.W01, s[0, 1]);
                            Assert.Equal(s.W10, s[1, 0]);
                            Assert.Equal(s.W11, s[1, 1]);
                            Assert.True(s.SrcX < gw && s.SrcY < gh);
                            if ((uint)s.SrcX + 1u == gw)
                                Assert.True(s.W01 == 0 && s.W11 == 0);
                            if ((uint)s.SrcY + 1u == gh)
                                Assert.True(s.W10 == 0 && s.W11 == 0);
                            bytes.Add(s.SrcX);
                            bytes.Add(s.SrcY);
                            bytes.Add(s.W00);
                            bytes.Add(s.W01);
                            bytes.Add(s.W10);
                            bytes.Add(s.W11);
                            n++;
                        }
                    }
                }
            }

            Assert.Equal(55164, n);
            Assert.Equal(0xB1D8709Au, Crc32(bytes.ToArray()));
        }

        [Fact]
        public void Weights_XuastcUpsamplerEqualsReference()
        {
            var rng = new Pcg32(9);
            byte[] a0 = new byte[144];
            byte[] a1 = new byte[144];
            byte[] b0 = new byte[144];
            byte[] b1 = new byte[144];
            byte[] s0Only = new byte[144];

            for (int bs = 0; bs < (int)AstcConstants.NUM_ASTC_BLOCK_SIZES; bs++)
            {
                uint bw = AstcTables.G_ASTC_BLOCK_SIZES[bs].Width;
                uint bh = AstcTables.G_ASTC_BLOCK_SIZES[bs].Height;
                int nd = (int)(bw * bh);

                for (uint gh = 2u; gh <= bh; gh++)
                {
                    for (uint gw = 2u; gw <= bw; gw++)
                    {
                        int ns = (int)(gw * gh);
                        byte[] src0 = new byte[ns];
                        byte[] src1 = new byte[ns];
                        for (int i = 0; i < ns; i++)
                        {
                            src0[i] = (byte)rng.Below(65u);
                            src1[i] = (byte)rng.Below(65u);
                        }

                        Array.Clear(a0, 0, a0.Length);
                        Array.Clear(a1, 0, a1.Length);
                        Assert.Equal(AstcError.None, Weights.UpsampleWeightGrid(bw, bh, gw, gh, src0, a0));
                        Assert.Equal(AstcError.None, Weights.UpsampleWeightGrid(bw, bh, gw, gh, src1, a1));

                        if (gw == bw && gh == bh)
                        {
                            Assert.True(a0.AsSpan(0, nd).SequenceEqual(src0));
                            Assert.Equal(
                                AstcError.InvalidGrid,
                                Weights.UpsampleWeightGridXuastcLdrQuiet(bw, bh, gw, gh, src0, b0));
                            continue;
                        }

                        Array.Clear(b0, 0, b0.Length);
                        Array.Clear(b1, 0, b1.Length);
                        Array.Clear(s0Only, 0, s0Only.Length);
                        Assert.Equal(
                            AstcError.None,
                            Weights.UpsampleWeightGridXuastcLdr(bw, bh, gw, gh, src0, b0, src1, b1));
                        Assert.Equal(
                            AstcError.None,
                            Weights.UpsampleWeightGridXuastcLdr(bw, bh, gw, gh, src0, s0Only));
                        Assert.Equal(a0, b0);
                        Assert.Equal(a1, b1);
                        Assert.Equal(a0, s0Only);
                        Assert.All(a0, w => Assert.True(w <= 64));
                    }
                }
            }
        }

        [Fact]
        public void Weights_ContractErrors()
        {
            var t = new WeightedSample[144];
            Assert.Equal(AstcError.InvalidBlockSize, Weights.ComputeUpsampleWeightsQuiet(1, 4, 2, 2, t));
            Assert.Equal(AstcError.InvalidBlockSize, Weights.ComputeUpsampleWeightsQuiet(13, 4, 2, 2, t));
            Assert.Equal(AstcError.InvalidBlockSize, Weights.ComputeUpsampleWeightsQuiet(-1, 4, 2, 2, t));
            Assert.Equal(AstcError.InvalidGrid, Weights.ComputeUpsampleWeightsQuiet(4, 4, 1, 2, t));
            Assert.Equal(AstcError.InvalidGrid, Weights.ComputeUpsampleWeightsQuiet(4, 4, 5, 2, t));
            Assert.Equal(AstcError.BufferTooSmall, Weights.ComputeUpsampleWeightsQuiet(4, 4, 2, 2, t.AsSpan(0, 15)));

            Assert.Equal(AstcError.BufferTooSmall, Weights.UpsampleWeightGridQuiet(4u, 4u, 2u, 2u, new byte[3], new byte[16]));
            Assert.Equal(AstcError.BufferTooSmall, Weights.UpsampleWeightGridQuiet(4u, 4u, 2u, 2u, new byte[4], new byte[15]));
            Assert.Equal(
                AstcError.BufferTooSmall,
                Weights.UpsampleWeightGridXuastcLdrQuiet(4u, 4u, 2u, 2u, new byte[4], new byte[16], ReadOnlySpan<byte>.Empty, new byte[16]));
            Assert.Equal(
                AstcError.BufferTooSmall,
                Weights.UpsampleWeightGridXuastcLdrQuiet(4u, 4u, 2u, 2u, new byte[4], new byte[16], new byte[4], new byte[15]));
        }

        // =====================================================================
        // decode.rs -> Decode tests
        // =====================================================================

        /// <summary>
        /// SPEC A.11.5: UNORM16 -&gt; half matches integer formula and CRC 0xC2D785CC;
        /// qlog16_to_half over 0..=0xFFFF has CRC 0x3BFFB40C.
        /// </summary>
        [Fact]
        public void Decode_Unorm16AndQlog16Tables()
        {
            byte[] a = new byte[65536 * 2];
            byte[] q = new byte[65536 * 2];

            for (uint k = 0u; k <= 0xFFFFu; k++)
            {
                ushort h = Decode.Unorm16ToHalf(k);
                uint want;
                if (k == 0xFFFFu)
                {
                    want = 0x3C00u;
                }
                else if (k == 0u)
                {
                    want = 0u;
                }
                else
                {
                    int e = 31 - DetOps.Clz32(k);
                    want = e < 2 ? (k << 8) : (((uint)(e - 1) << 10) | (((k << 10) >> e) & 0x3FFu));
                }
                Assert.Equal(want, (uint)h);

                a[k * 2] = (byte)(h & 0xFF);
                a[k * 2 + 1] = (byte)(h >> 8);

                ushort qh = Decode.Qlog16ToHalf((int)k);
                q[k * 2] = (byte)(qh & 0xFF);
                q[k * 2 + 1] = (byte)(qh >> 8);
            }

            Assert.Equal(0xC2D785CCu, Crc32(a));
            Assert.Equal(0x3BFFB40Cu, Crc32(q));
        }

        [Fact]
        public void Decode_HalfFloatRoundTripsAndRgb9e5()
        {
            // Constants parity
            Assert.Equal(5, Decode.RGB9E5_EXPONENT_BITS);
            Assert.Equal(9, Decode.RGB9E5_MANTISSA_BITS);
            Assert.Equal(15, Decode.RGB9E5_EXP_BIAS);
            Assert.Equal(31, Decode.RGB9E5_MAX_VALID_BIASED_EXP);
            Assert.Equal(16, Decode.MAX_RGB9E5_EXP);
            Assert.Equal(512, Decode.RGB9E5_MANTISSA_VALUES);
            Assert.Equal(511, Decode.MAX_RGB9E5_MANTISSA);
            Assert.Equal(0, Decode.EPSILON_RGB9E5);

            // Exhaustive 65,536-entry half <-> float round trip
            for (int hi = 0; hi <= 0xFFFF; hi++)
            {
                ushort h = (ushort)hi;
                float f = Decode.HalfToFloat(h);
                if (float.IsNaN(f))
                {
                    Assert.Equal(0x7C00, Decode.FloatToHalf(f, true) & 0x7C00);
                    Assert.Equal(0x7C00, Decode.FloatToHalf(f, false) & 0x7C00);
                    continue;
                }
                Assert.Equal(h, Decode.FloatToHalf(f, true));
                Assert.Equal(h, Decode.FloatToHalf(f, false));
            }

            // Ties-to-even vs toward-zero checks on binary32 -> binary16
            // 1.0f + 0.5 ULP(half) = 1.0f + 2^-11 -> ties to even = 0x3C00; 1.0f + 1.5 ULP(half) -> 0x3C02
            const float halfUlpHalf = 1.0f / 2048.0f;
            Assert.Equal((ushort)0x3C00, Decode.FloatToHalf(1.0f + halfUlpHalf, false));
            Assert.Equal((ushort)0x3C02, Decode.FloatToHalf(1.0f + 3.0f * halfUlpHalf, false));
            Assert.Equal((ushort)0x3C01, Decode.FloatToHalf(1.0f + 3.0f * halfUlpHalf, true));
            // Overflow to +-Inf
            Assert.Equal((ushort)0x7C00, Decode.FloatToHalf(100000.0f, false));
            Assert.Equal((ushort)0xFC00, Decode.FloatToHalf(-100000.0f, true));
            // Float denormal -> signed zero
            Assert.Equal((ushort)0x0000, Decode.FloatToHalf(DetOps.UInt32BitsToSingle(1u), false));
            Assert.Equal((ushort)0x8000, Decode.FloatToHalf(DetOps.UInt32BitsToSingle(0x80000001u), false));

            // RGB9E5 & helpers
            Assert.Equal(Decode.RGB9E5_ERROR_COLOR, Decode.PackRgb9e5(1.0f, 0.0f, 1.0f));
            Assert.Equal(Decode.PackRgb9e5(0.0f, 0.0f, 1.0f), Decode.PackRgb9e5(float.NaN, 0.0f, 1.0f));
            Assert.Equal(0u, Decode.PackRgb9e5(-5.0f, -1.0f, 0.0f));

            uint[] words = { 0u, 1u, 0x1FFu, 0x84000100u, 0xFFFFFFFFu, 0x7C1FF0FFu };
            foreach (uint w in words)
            {
                var (r, g, b) = Decode.UnpackRgb9e5(w);
                uint repacked = Decode.PackRgb9e5(r, g, b);
                var (r2, g2, b2) = Decode.UnpackRgb9e5(repacked);
                Assert.Equal(r, r2);
                Assert.Equal(g, g2);
                Assert.Equal(b, b2);
            }

            Assert.Equal(17, Decode.Clz17(0u));
            Assert.Equal(16, Decode.Clz17(1u));
            Assert.Equal(0, Decode.Clz17(0x10000u));
            Assert.Equal(0, Decode.FloorLog2(1.0f));
            Assert.Equal(3, Decode.FloorLog2(8.0f));
            Assert.Equal(5, Decode.MaximumI(3, 5));
            Assert.Equal(5.0f, Decode.MaximumF(3.0f, 5.0f));
            Assert.Equal(2.0f, Decode.MaximumF(float.NaN, 2.0f));
            Assert.True(float.IsNaN(Decode.MaximumF(2.0f, float.NaN)));

            Assert.Equal((16u << 27) | 0x100u, Decode.PackRgb9e5LdrAstc(0xFFFF, 0, 0));
            // HDR ASTC pack: > 0x7C00 -> 0, 0x7C00 -> 0x7BFF
            Assert.Equal(0u, Decode.PackRgb9e5HdrAstc(0x8000, 0xFFFF, 0x7C01));
            Assert.Equal(Decode.PackRgb9e5HdrAstc(0x7BFF, 0, 0), Decode.PackRgb9e5HdrAstc(0x7C00, 0, 0));

            Assert.Equal(0xFFFFu, Decode.WeightInterpolate(0u, 0xFFFFu, 64u));
            Assert.Equal(255, Decode.ChannelInterpolate(255, 255, 32, true));
            Assert.Equal(255, Decode.ChannelInterpolate(0, 255, 64, false));
        }

        [Fact]
        public void Decode_ErrorPathsAndAllD0ToD20Checks()
        {
            byte[] px = new byte[64];
            ushort[] h = new ushort[64];
            uint[] w = new uint[16];

            // D2: error_flag set -> writes error colour for all formats
            var errBlk = new LogAstcBlock { ErrorFlag = true };
            Assert.Equal(AstcError.ErrorFlagSet, Decode.DecodeBlock(errBlk, px, 4u, 4u, DecodeMode.DECODE_MODE_LDR8));
            AssertAllRgba8Magenta(px, 16);

            Assert.Equal(AstcError.ErrorFlagSet, Decode.DecodeBlock(errBlk, h, 4u, 4u, DecodeMode.DECODE_MODE_HDR16));
            Assert.All(h, v => Assert.Equal((ushort)0xFFFF, v));

            Assert.Equal(AstcError.ErrorFlagSet, Decode.DecodeBlock(errBlk, w, 4u, 4u, DecodeMode.DECODE_MODE_RGB9E5));
            Assert.All(w, v => Assert.Equal(Decode.RGB9E5_ERROR_COLOR, v));

            // D0 / D20 / BufferTooSmall: nothing written
            byte[] z = new byte[64];
            Array.Fill(z, (byte)7);
            Assert.Equal(AstcError.InvalidBlockSize, Decode.DecodeBlockQuiet(errBlk, z, 3u, 3u, DecodeMode.DECODE_MODE_LDR8));
            Assert.Equal(AstcError.InvalidDecodeMode, Decode.DecodeBlockQuiet(errBlk, z, 4u, 4u, (DecodeMode)4u));
            Assert.Equal(AstcError.InvalidDecodeMode, Decode.DecodeBlockQuiet(errBlk, z, 4u, 4u, DecodeMode.DECODE_MODE_HDR16));
            Assert.Equal(AstcError.InvalidDecodeMode, Decode.DecodeBlockQuiet(errBlk, h, 4u, 4u, DecodeMode.DECODE_MODE_LDR8));
            Assert.Equal(AstcError.InvalidDecodeMode, Decode.DecodeBlockQuiet(errBlk, w, 4u, 4u, DecodeMode.DECODE_MODE_HDR16));
            Assert.Equal(AstcError.BufferTooSmall, Decode.DecodeBlockQuiet(errBlk, z.AsSpan(0, 63), 4u, 4u, DecodeMode.DECODE_MODE_LDR8));
            Assert.Equal(AstcError.BufferTooSmall, Decode.DecodeBlockQuiet(errBlk, h.AsSpan(0, 63), 4u, 4u, DecodeMode.DECODE_MODE_HDR16));
            Assert.Equal(AstcError.BufferTooSmall, Decode.DecodeBlockQuiet(errBlk, w.AsSpan(0, 15), 4u, 4u, DecodeMode.DECODE_MODE_RGB9E5));
            Assert.All(z, v => Assert.Equal((byte)7, v));

            // D0b / D0c: contradictory logical-block parameters -> nothing written
            var ccsBad = new LogAstcBlock { ColorComponentSelector = 2, NumPartitions = 1 };
            Assert.Equal(AstcError.SinglePlaneCcs, Decode.DecodeBlockQuiet(ccsBad, z, 4u, 4u, DecodeMode.DECODE_MODE_LDR8));
            var bothSolid = new LogAstcBlock { SolidColorFlagLdr = true, SolidColorFlagHdr = true };
            Assert.Equal(AstcError.ConflictingSolidFlags, Decode.DecodeBlockQuiet(bothSolid, z, 4u, 4u, DecodeMode.DECODE_MODE_LDR8));
            Assert.All(z, v => Assert.Equal((byte)7, v));

            // D4: HDR solid block in 8-bit mode -> error block; works in HDR16 & RGB9E5
            var hdrSolid = new LogAstcBlock { SolidColorFlagHdr = true };
            Array.Fill(hdrSolid.SolidColor, (ushort)0x3C00); // 1.0h
            Assert.Equal(AstcError.HdrInLdrMode, Decode.DecodeBlock(hdrSolid, px, 4u, 4u, DecodeMode.DECODE_MODE_SRGB8));
            AssertAllRgba8Magenta(px, 16);
            Assert.Equal(AstcError.None, Decode.DecodeBlock(hdrSolid, h, 4u, 4u, DecodeMode.DECODE_MODE_HDR16));
            Assert.All(h, v => Assert.Equal((ushort)0x3C00, v));
            Assert.Equal(AstcError.None, Decode.DecodeBlock(hdrSolid, w, 4u, 4u, DecodeMode.DECODE_MODE_RGB9E5));
            Assert.All(w, v => Assert.Equal(Decode.PackRgb9e5(1.0f, 1.0f, 1.0f), v));

            // D5: grid < 2
            var b = MakeValidBaseBlock(1, 2);
            Assert.Equal(AstcError.InvalidGrid, Decode.DecodeBlock(b, px, 4u, 4u, DecodeMode.DECODE_MODE_LDR8));
            AssertAllRgba8Magenta(px, 16);

            // D6: grid > block
            b = MakeValidBaseBlock(5, 4);
            Assert.Equal(AstcError.GridExceedsBlock, Decode.DecodeBlock(b, px, 4u, 4u, DecodeMode.DECODE_MODE_LDR8));
            AssertAllRgba8Magenta(px, 16);

            // D7: invalid endpoint ISE range
            b = MakeValidBaseBlock();
            b.EndpointIseRange = 3;
            Assert.Equal(AstcError.InvalidEndpointRange, Decode.DecodeBlock(b, px, 4u, 4u, DecodeMode.DECODE_MODE_LDR8));
            AssertAllRgba8Magenta(px, 16);

            // D8: invalid weight ISE range
            b = MakeValidBaseBlock();
            b.WeightIseRange = 12;
            Assert.Equal(AstcError.InvalidWeightRange, Decode.DecodeBlock(b, px, 4u, 4u, DecodeMode.DECODE_MODE_LDR8));
            AssertAllRgba8Magenta(px, 16);

            // D9: invalid partition count
            b = MakeValidBaseBlock();
            b.NumPartitions = 0;
            Assert.Equal(AstcError.InvalidPartitionCount, Decode.DecodeBlock(b, px, 4u, 4u, DecodeMode.DECODE_MODE_LDR8));
            b.NumPartitions = 5;
            Assert.Equal(AstcError.InvalidPartitionCount, Decode.DecodeBlock(b, px, 4u, 4u, DecodeMode.DECODE_MODE_LDR8));

            // D10: dual plane with 4 partitions
            b = MakeValidBaseBlock();
            b.DualPlane = true;
            b.NumPartitions = 4;
            Assert.Equal(AstcError.DualPlaneFourPartitions, Decode.DecodeBlock(b, px, 4u, 4u, DecodeMode.DECODE_MODE_LDR8));

            // D11 / D12: invalid partition id
            b = MakeValidBaseBlock();
            b.NumPartitions = 1;
            b.PartitionId = 1;
            Assert.Equal(AstcError.InvalidPartitionId, Decode.DecodeBlock(b, px, 4u, 4u, DecodeMode.DECODE_MODE_LDR8));
            b.NumPartitions = 2;
            b.PartitionId = 1024;
            Assert.Equal(AstcError.InvalidPartitionId, Decode.DecodeBlock(b, px, 4u, 4u, DecodeMode.DECODE_MODE_LDR8));

            // D13: invalid CCS (> 3) with dual plane
            b = MakeValidBaseBlock();
            b.DualPlane = true;
            b.ColorComponentSelector = 4;
            Assert.Equal(AstcError.InvalidCcs, Decode.DecodeBlock(b, px, 4u, 4u, DecodeMode.DECODE_MODE_LDR8));
            AssertAllRgba8Magenta(px, 16);

            // D14: invalid CEM (> 15)
            b = MakeValidBaseBlock();
            b.ColorEndpointModes[0] = 16;
            Assert.Equal(AstcError.InvalidCem, Decode.DecodeBlock(b, px, 4u, 4u, DecodeMode.DECODE_MODE_LDR8));

            // D15: too many endpoint values (> 18: 3 partitions * 8 = 24)
            b = MakeValidBaseBlock();
            b.NumPartitions = 3;
            b.ColorEndpointModes[0] = 12;
            b.ColorEndpointModes[1] = 12;
            b.ColorEndpointModes[2] = 12;
            Assert.Equal(AstcError.TooManyEndpointValues, Decode.DecodeBlock(b, px, 4u, 4u, DecodeMode.DECODE_MODE_LDR8));

            // D16: endpoint value out of range
            b = MakeValidBaseBlock();
            b.EndpointIseRange = (byte)AstcConstants.BISE_6_LEVELS;
            b.Endpoints[0] = 6;
            Assert.Equal(AstcError.ValueOutOfRange, Decode.DecodeBlock(b, px, 4u, 4u, DecodeMode.DECODE_MODE_LDR8));

            // D17: weight value out of range
            b = MakeValidBaseBlock();
            b.WeightIseRange = (byte)AstcConstants.BISE_2_LEVELS;
            b.Weights[0] = 2;
            Assert.Equal(AstcError.ValueOutOfRange, Decode.DecodeBlock(b, px, 4u, 4u, DecodeMode.DECODE_MODE_LDR8));

            // D18: > 64 weights (2 * 6 * 6 = 72)
            var d18 = MakeValidBaseBlock(6, 6);
            d18.DualPlane = true;
            byte[] px36 = new byte[4 * 36];
            Assert.Equal(AstcError.InvalidWeightCount, Decode.DecodeBlockQuiet(d18, px36, 6u, 6u, DecodeMode.DECODE_MODE_LDR8));
            AssertAllRgba8Magenta(px36, 36);

#if !DEBUG
            // Release builds never assert on caller errors; they return the error cleanly.
            Assert.Equal(AstcError.InvalidBlockSize, Decode.DecodeBlock(errBlk, z, 3u, 3u, DecodeMode.DECODE_MODE_LDR8));
#endif
        }

        [Fact]
        public void Decode_AllFourModesSolidAndMultiPartitionAndD19Mixed()
        {
            // LDR solid block in all 4 modes
            var solid = new LogAstcBlock();
            Blocks.SetLdrSolidBlock(solid, 100u, 150u, 200u, 255u);

            byte[] rgbaLdr = new byte[64];
            byte[] rgbaSrgb = new byte[64];
            ushort[] halfPx = new ushort[64];
            uint[] rgb9e5Px = new uint[16];

            Assert.Equal(AstcError.None, Decode.DecodeBlock(solid, rgbaLdr, 4u, 4u, DecodeMode.DECODE_MODE_LDR8));
            Assert.Equal(AstcError.None, Decode.DecodeBlock(solid, rgbaSrgb, 4u, 4u, DecodeMode.DECODE_MODE_SRGB8));
            Assert.Equal(AstcError.None, Decode.DecodeBlock(solid, halfPx, 4u, 4u, DecodeMode.DECODE_MODE_HDR16));
            Assert.Equal(AstcError.None, Decode.DecodeBlock(solid, rgb9e5Px, 4u, 4u, DecodeMode.DECODE_MODE_RGB9E5));

            for (int i = 0; i < 16; i++)
            {
                Assert.Equal(100, rgbaLdr[i * 4 + 0]);
                Assert.Equal(150, rgbaLdr[i * 4 + 1]);
                Assert.Equal(200, rgbaLdr[i * 4 + 2]);
                Assert.Equal(255, rgbaLdr[i * 4 + 3]);
                Assert.Equal(rgbaLdr[i * 4 + 0], rgbaSrgb[i * 4 + 0]);
                Assert.Equal((ushort)0x3C00, halfPx[i * 4 + 3]); // alpha 0xFFFF -> 1.0h
            }

            // Mixed LDR + HDR 2-partition block: D19 writes magenta on HDR subset texels, decodes LDR subset, returns HdrInLdrMode
            // Pick a non-degenerate 2-partition seed on 4x4 (seed 0 happens to map all 4x4 texels to subset 0; seed 1 splits cleanly).
            const uint mixedSeed = 1u;
            var mixed = MakeValidBaseBlock(4, 4);
            mixed.NumPartitions = 2;
            mixed.PartitionId = (ushort)mixedSeed;
            mixed.ColorEndpointModes[0] = (byte)AstcConstants.CEM_LDR_LUM_DIRECT;     // 2 vals
            mixed.ColorEndpointModes[1] = (byte)AstcConstants.CEM_HDR_LUM_LARGE_RANGE; // 2 vals
            mixed.Endpoints[0] = 40;
            mixed.Endpoints[1] = 40;
            mixed.Endpoints[2] = 100;
            mixed.Endpoints[3] = 200;

            Assert.Equal(AstcError.HdrInLdrMode, Decode.DecodeBlock(mixed, rgbaLdr, 4u, 4u, DecodeMode.DECODE_MODE_LDR8));
            int ldrCount = 0;
            int hdrCount = 0;
            for (uint y = 0u; y < 4u; y++)
            {
                for (uint x = 0u; x < 4u; x++)
                {
                    int p = Partition.GetPrecomputedTexelPartition(4u, 4u, mixedSeed, x, y, 2u)!.Value;
                    int o = (int)(x + y * 4u) * 4;
                    if (p == 0)
                    {
                        Assert.Equal(40, rgbaLdr[o]);
                        Assert.Equal(40, rgbaLdr[o + 1]);
                        Assert.Equal(40, rgbaLdr[o + 2]);
                        Assert.Equal(255, rgbaLdr[o + 3]);
                        ldrCount++;
                    }
                    else
                    {
                        Assert.Equal(0xFF, rgbaLdr[o]);
                        Assert.Equal(0x00, rgbaLdr[o + 1]);
                        Assert.Equal(0xFF, rgbaLdr[o + 2]);
                        Assert.Equal(0xFF, rgbaLdr[o + 3]);
                        hdrCount++;
                    }
                }
            }
            Assert.True(ldrCount > 0 && hdrCount > 0);

            // Same mixed block succeeds in HDR16 and RGB9E5!
            Assert.Equal(AstcError.None, Decode.DecodeBlock(mixed, halfPx, 4u, 4u, DecodeMode.DECODE_MODE_HDR16));
            Assert.Equal(AstcError.None, Decode.DecodeBlock(mixed, rgb9e5Px, 4u, 4u, DecodeMode.DECODE_MODE_RGB9E5));

            // 4-partition LDR block exercises ComputeTexelPartition path (non-precomputed) in both LDR8 & SRGB8
            var p4 = MakeValidBaseBlock(4, 4);
            p4.NumPartitions = 4;
            p4.PartitionId = 7;
            for (int s = 0; s < 4; s++)
            {
                p4.ColorEndpointModes[s] = (byte)AstcConstants.CEM_LDR_LUM_DIRECT;
                p4.Endpoints[s * 2 + 0] = (byte)(30 + s * 50);
                p4.Endpoints[s * 2 + 1] = (byte)(30 + s * 50);
            }
            Assert.Equal(AstcError.None, Decode.DecodeBlock(p4, rgbaLdr, 4u, 4u, DecodeMode.DECODE_MODE_LDR8));
            Assert.Equal(AstcError.None, Decode.DecodeBlock(p4, rgbaSrgb, 4u, 4u, DecodeMode.DECODE_MODE_SRGB8));
            for (uint y = 0u; y < 4u; y++)
            {
                for (uint x = 0u; x < 4u; x++)
                {
                    int part = Partition.ComputeTexelPartition(7u, x, y, 0u, 4, true);
                    byte expected = (byte)(30 + part * 50);
                    int o = (int)(x + y * 4u) * 4;
                    Assert.Equal(expected, rgbaLdr[o]);
                    Assert.Equal(expected, rgbaSrgb[o]);
                }
            }

            // Dual-plane + 4-partition LDR + CEM 14 (HDR RGB + LDR alpha) end-to-end
            var dp = MakeValidBaseBlock(4, 4);
            dp.DualPlane = true;
            dp.ColorComponentSelector = (byte)AstcConstants.CCS_RGB_A;
            dp.ColorEndpointModes[0] = (byte)AstcConstants.CEM_LDR_RGBA_DIRECT;
            dp.Endpoints[0] = 10; dp.Endpoints[1] = 210; // R
            dp.Endpoints[2] = 20; dp.Endpoints[3] = 220; // G
            dp.Endpoints[4] = 30; dp.Endpoints[5] = 230; // B
            dp.Endpoints[6] = 40; dp.Endpoints[7] = 240; // A
            // Plane 0 weight = 0 (min), Plane 1 (alpha) weight = 31 (max -> 64)
            for (int i = 0; i < 16; i++)
            {
                dp.Weights[i * 2 + 0] = 0;
                dp.Weights[i * 2 + 1] = 31;
            }
            Assert.Equal(AstcError.None, Decode.DecodeBlock(dp, rgbaLdr, 4u, 4u, DecodeMode.DECODE_MODE_LDR8));
            Assert.Equal(10, rgbaLdr[0]);
            Assert.Equal(20, rgbaLdr[1]);
            Assert.Equal(30, rgbaLdr[2]);
            Assert.Equal(240, rgbaLdr[3]);

            // CEM 14 (HDR RGB + LDR alpha) in HDR16: alpha uses UNORM16 -> half (255 -> 0x3C00)
            var cem14 = MakeValidBaseBlock(2, 2);
            cem14.ColorEndpointModes[0] = (byte)AstcConstants.CEM_HDR_RGB_LDR_ALPHA;
            cem14.Endpoints[6] = 255;
            cem14.Endpoints[7] = 255;
            Assert.Equal(AstcError.None, Decode.DecodeBlock(cem14, halfPx, 4u, 4u, DecodeMode.DECODE_MODE_HDR16));
            Assert.Equal((ushort)0x3C00, halfPx[3]);
        }

        [Fact]
        public void Decode_PackRgb9e5HdrAstc_NegativeInputDoesNotMaskShift()
        {
            // Direct callers passing negative int (cr = -1 -> re = 31 -> gshift = bshift = 32):
            // C# `>> 32` would wrap mod 32 to `>> 0` and leak cg/cb mantissa bits; DetOps.Shr32 must yield 0.
            uint pZero = Decode.PackRgb9e5HdrAstc(-1, 0, 0);
            Assert.Equal(0x1FFu, pZero & 0x1FFu);
            Assert.Equal(0u, (pZero >> 9) & 0x1FFu);
            Assert.Equal(0u, (pZero >> 18) & 0x1FFu);

            uint pNonZeroGb = Decode.PackRgb9e5HdrAstc(-1, 0x3FF, 0x3FF);
            Assert.Equal(0x1FFu, pNonZeroGb & 0x1FFu);
            Assert.Equal(0u, (pNonZeroGb >> 9) & 0x1FFu);
            Assert.Equal(0u, (pNonZeroGb >> 18) & 0x1FFu);

            // Symmetric check when cg = -1 (rshift = bshift = 32) or cb = -1 (rshift = gshift = 32).
            uint pNegG = Decode.PackRgb9e5HdrAstc(0x3FF, -1, 0x3FF);
            Assert.Equal(0u, pNegG & 0x1FFu);
            Assert.Equal(0x1FFu, (pNegG >> 9) & 0x1FFu);
            Assert.Equal(0u, (pNegG >> 18) & 0x1FFu);

            uint pNegB = Decode.PackRgb9e5HdrAstc(0x3FF, 0x3FF, -1);
            Assert.Equal(0u, pNegB & 0x1FFu);
            Assert.Equal(0u, (pNegB >> 9) & 0x1FFu);
            Assert.Equal(0x1FFu, (pNegB >> 18) & 0x1FFu);
        }

        [Fact]
        public void DetOps_FpEnvironmentCompliantIncludingWiderF32Probe()
        {
            // Exercises RNE, signed-zero, NaN, Inf, reassociation, reciprocal, FTZ, DAZ,
            // wider-than-f32, conv-r4-not-narrowed, scalar f32/f64 FMA, and 4-lane stackalloc float[16] FMA probes.
            string hazards = DetOps.CheckFpEnvironment();
            Assert.Equal(string.Empty, hazards);
            DetOps.EnsureFpEnvironmentChecked();

            // Directly verify the explicit conv.r4 narrowing probes produce 0 false positives on compliant runtimes.
            float one = DetOps.UInt32BitsToSingle(0x3F800000u);
            float halfUlp = DetOps.UInt32BitsToSingle(0x33800000u); // 2^-24
            float f32A = DetOps.UInt32BitsToSingle(0x3F800001u);    // 1 + 2^-23
            float f32B = DetOps.UInt32BitsToSingle(0x3F7FFFFEu);    // 1 - 2^-23
            float negOne = DetOps.UInt32BitsToSingle(0xBF800000u);  // -1.0f
            Assert.False(DetOps.ProbeConvR4NotNarrowed(one, halfUlp));
            Assert.False(DetOps.ProbeFmaContractionF32Narrowed(f32A, f32B, negOne));
            Assert.False(DetOps.ProbeFmaContractionF32x4Narrowed(f32A, f32B, negOne));

            // Uint128.GetDouble() triggers EnsureFpEnvironmentChecked cleanly and returns exact values.
            Assert.Equal(1.0, Uint128.One.GetDouble());
            Assert.Equal(18446744073709551616.0, new Uint128(0ul, 1ul).GetDouble());
        }

        private sealed class ThrowingTextWriter : System.IO.TextWriter
        {
            public override System.Text.Encoding Encoding => System.Text.Encoding.UTF8;
            public override void WriteLine(string? value) => throw new System.IO.IOException("closed stderr");
        }

        [Fact]
        public void DetOps_EnsureFpEnvironmentChecked_IsIdempotentConcurrentAndGuardedAgainstStderrErrors()
        {
            // Concurrent/repeated invocation is safe and idempotent.
            System.Threading.Tasks.Parallel.For(0, 16, _ => DetOps.EnsureFpEnvironmentChecked());

            // Compliant or wider-than-f32-only emits 0 bytes.
            using (var sw = new System.IO.StringWriter())
            {
                DetOps.ReportFpHazards("", sw);
                DetOps.ReportFpHazards("wider-than-f32;", sw);
                Assert.Equal(0, sw.ToString().Length);
            }

            // FMA-only (including alongside wider-than-f32) emits WARNING; non-FMA emits ERROR.
            using (var sw = new System.IO.StringWriter())
            {
                DetOps.ReportFpHazards("fp-contraction-f32;", sw);
                Assert.Contains("WARNING:", sw.ToString(), StringComparison.Ordinal);
            }
            using (var sw = new System.IO.StringWriter())
            {
                DetOps.ReportFpHazards("wider-than-f32;fp-contraction-f32;", sw);
                string msg = sw.ToString();
                Assert.Contains("WARNING:", msg, StringComparison.Ordinal);
                Assert.Contains("fp-contraction-f32;", msg, StringComparison.Ordinal);
            }
            using (var sw = new System.IO.StringWriter())
            {
                DetOps.ReportFpHazards("ftz;", sw);
                Assert.Contains("ERROR:", sw.ToString(), StringComparison.Ordinal);
            }
            // conv-r4-not-narrowed must remain actionable (ERROR) and never be stripped like wider-than-f32.
            using (var sw = new System.IO.StringWriter())
            {
                DetOps.ReportFpHazards("conv-r4-not-narrowed;", sw);
                string msg = sw.ToString();
                Assert.Contains("ERROR:", msg, StringComparison.Ordinal);
                Assert.Contains("conv-r4-not-narrowed;", msg, StringComparison.Ordinal);
            }
            using (var sw = new System.IO.StringWriter())
            {
                DetOps.ReportFpHazards("wider-than-f32;conv-r4-not-narrowed;", sw);
                string msg = sw.ToString();
                Assert.Contains("ERROR:", msg, StringComparison.Ordinal);
                Assert.Contains("conv-r4-not-narrowed;", msg, StringComparison.Ordinal);
            }

            // Broken/closed stderr must never throw out of ReportFpHazards (prevents TypeInitializationException).
            using (var badWriter = new ThrowingTextWriter())
            {
                DetOps.ReportFpHazards("fp-contraction-f32;", badWriter);
                DetOps.ReportFpHazards("non-default-rounding-mode;", badWriter);
            }
        }
    }
}
