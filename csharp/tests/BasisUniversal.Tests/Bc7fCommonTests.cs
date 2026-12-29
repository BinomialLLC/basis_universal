// Bc7fCommonTests.cs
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
//   rust/bc7f/src/bc7f/common.rs (#[cfg(test)] mod tests)
// Plus additional coverage for fast_opt_*, m1_pvote/m7_pdist, compute_least_squares_endpoints_3d_z, and compute_pca_3d/4d.

using System;
using System.Collections.Generic;
using BasisUniversal.Bc7f;
using Xunit;

namespace BasisUniversal.Tests
{
    public class Bc7fCommonTests
    {
        /// <summary>Small deterministic LCG matching Rust common.rs tests.</summary>
        private struct Lcg
        {
            private uint _state;

            public Lcg(uint seed) => _state = seed;

            public uint Next()
            {
                unchecked
                {
                    _state = _state * 1664525u + 1013904223u;
                    return _state >> 8;
                }
            }

            public byte NextByte() => unchecked((byte)(Next() & 0xFFu));
        }

        private static List<ColorRgba[]> TestBlocks()
        {
            var v = new List<ColorRgba[]>();

            ColorRgba[] MakeSolid(byte r, byte g, byte b, byte a)
            {
                var blk = new ColorRgba[16];
                Array.Fill(blk, new ColorRgba(r, g, b, a));
                return blk;
            }

            v.Add(MakeSolid(0, 0, 0, 0));
            v.Add(MakeSolid(255, 255, 255, 255));
            v.Add(MakeSolid(128, 64, 32, 200));

            var alt = new ColorRgba[16];
            for (int i = 0; i < 16; i++)
                alt[i] = (i & 1) == 0 ? new ColorRgba(0, 0, 0, 0) : new ColorRgba(255, 255, 255, 255);
            v.Add(alt);

            var split = new ColorRgba[16];
            for (int i = 0; i < 16; i++)
                split[i] = i < 8 ? new ColorRgba(255, 0, 255, 0) : new ColorRgba(0, 255, 0, 255);
            v.Add(split);

            var rng = new Lcg(12345u);
            for (int t = 0; t < 200; t++)
            {
                var blk = new ColorRgba[16];
                for (int i = 0; i < 16; i++)
                    blk[i] = new ColorRgba(rng.NextByte(), rng.NextByte(), rng.NextByte(), rng.NextByte());
                v.Add(blk);
            }

            return v;
        }

        [Fact]
        public void SmallHelpers()
        {
            Assert.Equal(0, Bc7fCommon.Popcount32(0u));
            Assert.Equal(32, Bc7fCommon.Popcount32(0xFFFFFFFFu));
            Assert.Equal(3, Bc7fCommon.Popcount32(0x80000101u));
            Assert.Equal(3, Bc7fCommon.FastRoundfPosInt(2.5f));
            Assert.Equal(2, Bc7fCommon.FastRoundfPosInt(2.49f));
            Assert.Equal(1, Bc7fCommon.FastFloorfInt(1.7f));
            Assert.Equal(-2, Bc7fCommon.FastFloorfInt(-1.5f));
            Assert.Equal(-2, Bc7fCommon.FastFloorfInt(-2.0f));
            Assert.Equal(-1, Bc7fCommon.FastFloorfInt(-0.25f));
            Assert.Equal(0, Bc7fCommon.FastFloorfInt(0.0f));
            _ = Bc7fCommon.FastFloorfInt(-3.0e9f); // out of range (C++ UB): saturates and wraps, no exception
            _ = Bc7fCommon.FastFloorfInt(float.NaN);
        }

        [Fact]
        public void FromToHandValues()
        {
            Assert.Equal(0u, Bc7fCommon.From7(0u));
            Assert.Equal(255u, Bc7fCommon.From7(127u));
            Assert.Equal(129u, Bc7fCommon.From7(64u));
            Assert.Equal(129u, Bc7fCommon.From7P(64u, 1u));
            Assert.Equal(254u, Bc7fCommon.From7P(127u, 0u));
            Assert.Equal(255u, Bc7fCommon.From6(63u));
            Assert.Equal(130u, Bc7fCommon.From6(32u));
            Assert.Equal(255u, Bc7fCommon.From6P(63u, 1u));
            Assert.Equal(2u, Bc7fCommon.From6P(0u, 1u));
            Assert.Equal(255u, Bc7fCommon.From5(31u));
            Assert.Equal(132u, Bc7fCommon.From5(16u));
            Assert.Equal(255u, Bc7fCommon.From5P(31u, 1u));
            Assert.Equal(4u, Bc7fCommon.From5P(0u, 1u));
            Assert.Equal(255u, Bc7fCommon.From4(15u, 1u));
            Assert.Equal(8u, Bc7fCommon.From4(0u, 1u));
            Assert.Equal(132u, Bc7fCommon.From4(8u, 0u));

            Assert.Equal(64, Bc7fCommon.To7(128));
            Assert.Equal(127, Bc7fCommon.To7(255));
            Assert.Equal(16, Bc7fCommon.To5(128));
            Assert.Equal(31, Bc7fCommon.To5(255));
            Assert.Equal(25, Bc7fCommon.To6(100));
            Assert.Equal(127, Bc7fCommon.To7Pbit(255, 0));
            Assert.Equal(127, Bc7fCommon.To7Pbit(255, 1));
            Assert.Equal(0, Bc7fCommon.To7Pbit(0, 0));
            Assert.Equal(127, Bc7fCommon.To7F(254.6f, 0));
            Assert.Equal(0, Bc7fCommon.To7Clamp(-30.0f, 1));
            Assert.Equal(127, Bc7fCommon.To7Clamp(1000.0f, 0));
            Assert.Equal(0, Bc7fCommon.To5Clamp(-1.0f));
            Assert.Equal(31, Bc7fCommon.To5Clamp(255.0f));
            Assert.Equal(31, Bc7fCommon.To5Clamp(1000.0f));
            Assert.Equal(63, Bc7fCommon.To6Clamp(300.0f, 1));
            Assert.Equal(0, Bc7fCommon.To5ClampPbit(-5.0f, 0u));
            Assert.Equal(31, Bc7fCommon.To5ClampPbit(300.0f, 1u));
        }

        [Fact]
        public void FromToAllInputs()
        {
            for (int c8 = 0; c8 <= 255; c8++)
            {
                Assert.Equal((c8 * 127 + 127) / 255, Bc7fCommon.To7(c8));
                Assert.Equal((c8 * 63 + 127) / 255, Bc7fCommon.To6(c8));
                Assert.Equal((c8 * 31 + 127) / 255, Bc7fCommon.To5(c8));

                for (int p = 0; p <= 1; p++)
                {
                    int e = Bc7fCommon.To7Pbit(c8, p);
                    int best = int.MaxValue;
                    for (uint cand = 0u; cand < 128u; cand++)
                    {
                        int d = Math.Abs((int)Bc7fCommon.From7P(cand, (uint)p) - c8);
                        if (d < best)
                            best = d;
                    }
                    Assert.Equal(best, Math.Abs((int)Bc7fCommon.From7P((uint)e, (uint)p) - c8));
                    Assert.Equal(e, Bc7fCommon.To7F((float)c8, p));
                    Assert.Equal(e, Bc7fCommon.To7Clamp((float)c8, p));

                    int v6 = Bc7fCommon.To6Pbit(c8, p);
                    Assert.InRange(v6, 0, 63);
                    int q7 = (v6 << 1) | p;
                    float exact7 = (float)c8 * 127.0f / 255.0f;
                    Assert.True(MathF.Abs((float)q7 - exact7) <= 1.5f, $"To6Pbit({c8}, {p}) = {v6}");
                    Assert.Equal(v6, Bc7fCommon.To6Clamp((float)c8, p));

                    int v5 = Bc7fCommon.To5Pbit(c8, p);
                    Assert.InRange(v5, 0, 31);
                    int q6 = (v5 << 1) | p;
                    float exact6 = (float)c8 * 63.0f / 255.0f;
                    Assert.True(MathF.Abs((float)q6 - exact6) <= 1.5f, $"To5Pbit({c8}, {p}) = {v5}");
                    Assert.Equal(v5, Bc7fCommon.To5ClampPbit((float)c8, (uint)p));
                }
            }

            // Round trips: quantize(dequantize(v)) == v.
            for (uint v = 0u; v < 128u; v++)
            {
                Assert.Equal((int)v, Bc7fCommon.To7((int)Bc7fCommon.From7(v)));
                for (uint p = 0u; p < 2u; p++)
                    Assert.Equal((int)v, Bc7fCommon.To7Pbit((int)Bc7fCommon.From7P(v, p), (int)p));
            }
            for (uint v = 0u; v < 64u; v++)
            {
                Assert.Equal((int)v, Bc7fCommon.To6((int)Bc7fCommon.From6(v)));
                for (uint p = 0u; p < 2u; p++)
                    Assert.Equal((int)v, Bc7fCommon.To6Pbit((int)Bc7fCommon.From6P(v, p), (int)p));
            }
            for (uint v = 0u; v < 32u; v++)
            {
                Assert.Equal((int)v, Bc7fCommon.To5((int)Bc7fCommon.From5(v)));
                Assert.Equal((int)v, Bc7fCommon.To5Clamp((float)Bc7fCommon.From5(v)));
                for (uint p = 0u; p < 2u; p++)
                    Assert.Equal((int)v, Bc7fCommon.To5Pbit((int)Bc7fCommon.From5P(v, p), (int)p));
            }
            for (uint v = 0u; v < 16u; v++)
            {
                for (uint p = 0u; p < 2u; p++)
                    Assert.Equal((v << 1) | p, Bc7fCommon.From4(v, p) >> 3);
            }
        }

        [Fact]
        public void InitTablesValues()
        {
            Bc7fCommon.Init();

            ReadOnlySpan<Vec4F> t2 = Bc7fCommon.G_BC7_2BIT_LS_TAB;
            Assert.Equal(new Vec4F(0.0f, 0.0f, 1.0f, 0.0f), t2[0]);
            Assert.Equal(new Vec4F(1.0f, 0.0f, 0.0f, 1.0f), t2[3]);
            float w = 21.0f / 64.0f;
            Assert.Equal(new Vec4F(w * w, (1.0f - w) * w, (1.0f - w) * (1.0f - w), w), t2[1]);
            Assert.Equal(new Vec4F(1.0f, 0.0f, 0.0f, 1.0f), Bc7fCommon.G_BC7_3BIT_LS_TAB[7]);
            Assert.Equal(new Vec4F(1.0f, 0.0f, 0.0f, 1.0f), Bc7fCommon.G_BC7_4BIT_LS_TAB[15]);
            Assert.Equal(new Vec4F(0.0f, 0.0f, 1.0f, 0.0f), Bc7fCommon.G_BC7_4BIT_LS_TAB[0]);

            // Pattern 0 of 2-subset table: pixels 2, 3, 6, 7, 10, 11, 14, 15 are subset 1.
            Assert.Equal((ushort)0xCCCC, Bc7fCommon.G_BC7_PART2_BITMASKS[0]);
            for (int i = 0; i < 64; i++)
            {
                ushort m = Bc7fCommon.G_BC7_PART2_BITMASKS[i];
                for (int x = 0; x < 16; x++)
                    Assert.Equal((uint)Bc7Tables.G_BC7_PARTITION2[i * 16 + x], (uint)((m >> x) & 1));

                uint m3 = Bc7fCommon.G_PART3_BITMASKS[i];
                Assert.Equal(0u, m3 & (m3 >> 16)); // disjoint
                for (int j = 0; j < 16; j++)
                {
                    byte s = Bc7Tables.G_BC7_PARTITION3[i * 16 + j];
                    Assert.Equal(s == 0, ((m3 >> j) & 1u) == 1u);
                    Assert.Equal(s == 1, ((m3 >> (16 + j)) & 1u) == 1u);
                }
            }

            // Fast p-bit deq tables match From4 / From5P / From6P.
            for (uint p = 0u; p < 2u; p++)
            {
                ReadOnlySpan<byte> m0Deq = Bc7fCommon.GetPbitM0Deq((int)p);
                ReadOnlySpan<byte> m7Deq = Bc7fCommon.GetPbitM7Deq((int)p);
                ReadOnlySpan<byte> m1Deq = Bc7fCommon.GetPbitM1Deq((int)p);
                for (uint q = 0u; q < 16u; q++)
                    Assert.Equal((byte)Bc7fCommon.From4(q, p), m0Deq[(int)q]);
                for (uint q = 0u; q < 32u; q++)
                    Assert.Equal((byte)Bc7fCommon.From5P(q, p), m7Deq[(int)q]);
                for (uint q = 0u; q < 64u; q++)
                    Assert.Equal((byte)Bc7fCommon.From6P(q, p), m1Deq[(int)q]);
                Assert.Equal(512, Bc7fCommon.GetPbitM0Q512((int)p).Length);
                Assert.Equal(512, Bc7fCommon.GetPbitM7Q512((int)p).Length);
                Assert.Equal(512, Bc7fCommon.GetPbitM1Q512((int)p).Length);
            }
        }

        [Fact]
        public void LeastSquaresTrivial()
        {
            ReadOnlySpan<Vec4F> tab2 = Bc7fCommon.G_BC7_2BIT_LS_TAB;
            var c0 = new ColorRgba(10, 20, 30, 40);
            var c1 = new ColorRgba(200, 150, 100, 250);
            var colors = new ColorRgba[16];
            var weights = new byte[16];
            for (int i = 0; i < 16; i++)
            {
                colors[i] = i < 8 ? c0 : c1;
                weights[i] = i < 8 ? (byte)0 : (byte)3;
            }

            Span<float> t = stackalloc float[4];
            for (int i = 0; i < 16; i++)
            {
                t[0] += colors[i].R;
                t[1] += colors[i].G;
                t[2] += colors[i].B;
                t[3] += colors[i].A;
            }

            Vec4F xl = default, xh = default;
            Assert.True(Bc7fCommon.ComputeLeastSquaresEndpoints4D(
                16u, weights, 4u, tab2, ref xl, ref xh, colors, t[0], t[1], t[2], t[3]));
            for (int k = 0; k < 4; k++)
            {
                Assert.True(MathF.Abs(xl[k] - (float)c0[k]) < 1e-3f, $"{xl}");
                Assert.True(MathF.Abs(xh[k] - (float)c1[k]) < 1e-3f, $"{xh}");
            }

            Vec4F xl3 = new Vec4F(9.0f, 9.0f, 9.0f, 9.0f);
            Vec4F xh3 = new Vec4F(9.0f, 9.0f, 9.0f, 9.0f);
            Assert.True(Bc7fCommon.ComputeLeastSquaresEndpoints3D(
                16u, weights, 4u, tab2, ref xl3, ref xh3, colors, t[0], t[1], t[2]));
            for (int k = 0; k < 3; k++)
            {
                Assert.True(MathF.Abs(xl3[k] - (float)c0[k]) < 1e-3f);
                Assert.True(MathF.Abs(xh3[k] - (float)c1[k]) < 1e-3f);
            }
            Assert.Equal(0.0f, xl3.W);
            Assert.Equal(0.0f, xh3.W);

            // 3DZ matches 3D and returns exact Gram entries (8 weight-0 => z11=8, 8 weight-3 => z00=8, z10=0).
            Vec4F xl3z = default, xh3z = default, uxl = default, uxh = default;
            float z00 = 0.0f, z10 = 0.0f, z11 = 0.0f;
            Assert.True(Bc7fCommon.ComputeLeastSquaresEndpoints3DZ(
                16u, weights, 4u, tab2, ref xl3z, ref xh3z, colors, t[0], t[1], t[2],
                ref z00, ref z10, ref z11, ref uxl, ref uxh));
            Assert.Equal(xl3, xl3z);
            Assert.Equal(xh3, xh3z);
            Assert.Equal(8.0f, z00);
            Assert.Equal(0.0f, z10);
            Assert.Equal(8.0f, z11);

            float l1 = 0.0f, h1 = 0.0f;
            Assert.True(Bc7fCommon.ComputeLeastSquaresEndpoints1D(16u, weights, 4u, tab2, ref l1, ref h1, colors, 3u, t[3]));
            Assert.True(MathF.Abs(l1 - 40.0f) < 1e-3f && MathF.Abs(h1 - 250.0f) < 1e-3f);

            // All the same selector: singular, outputs untouched.
            var same = new byte[16];
            Array.Fill(same, (byte)1);
            l1 = -1.0f;
            h1 = -2.0f;
            Assert.False(Bc7fCommon.ComputeLeastSquaresEndpoints1D(16u, same, 4u, tab2, ref l1, ref h1, colors, 0u, t[0]));
            Assert.Equal(-1.0f, l1);
            Assert.Equal(-2.0f, h1);

            // Results are clamped to [0, 255].
            _ = Bc7fCommon.ComputeLeastSquaresEndpoints3D(16u, weights, 4u, tab2, ref xl3, ref xh3, colors, 1e9f, -1e9f, 0.0f);
            for (int k = 0; k < 3; k++)
            {
                Assert.InRange(xl3[k], 0.0f, 255.0f);
                Assert.InRange(xh3[k], 0.0f, 255.0f);
            }
        }

        [Fact]
        public void LeastSquaresCallerErrors()
        {
#if DEBUG
            // Caller-error inputs trigger Debug.Assert (matching Rust cfg!(debug_assertions)).
            return;
#else
            ReadOnlySpan<Vec4F> tab2 = Bc7fCommon.G_BC7_2BIT_LS_TAB;
            var colors = new ColorRgba[16];
            Array.Fill(colors, new ColorRgba(1, 2, 3, 4));
            float l1 = 0.0f, h1 = 0.0f;
            byte[] wild = { 0, 3, 0, 3, 200, 255, 0, 3, 0, 3, 0, 3, 0, 3, 0, 3 };
            _ = Bc7fCommon.ComputeLeastSquaresEndpoints1D(99u, wild, 4u, tab2, ref l1, ref h1, colors, 7u, -1e9f);
            Assert.InRange(l1, 0.0f, 255.0f);
            Assert.InRange(h1, 0.0f, 255.0f);
#endif
        }

        [Fact]
        public void Bc7SseValues()
        {
            int d = 100 - ((255 * 32 + 32) >> 6);
            Assert.Equal((uint)(d * d), Bc7fCommon.Bc7Sse1(100, 0, 255, 32));
            Assert.Equal(0u, Bc7fCommon.Bc7Sse1(0, 255, -255, 64));
            Assert.Equal(0u, Bc7fCommon.Bc7Sse3(1, 2, 3, 1, 2, 3, 10, 10, 10, 0));
            Assert.Equal(0u, Bc7fCommon.Bc7Sse4(0, 0, 0, 0, 255, 255, 255, 255, -255, -255, -255, -255, 64));
            Assert.Equal(255u * 255u, Bc7fCommon.Bc7Sse4(255, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 13));
        }

        [Fact]
        public void EvalWeightsSolidAndTwoColor()
        {
            var px = new ColorRgba[16];
            Array.Fill(px, new ColorRgba(77, 88, 99, 111));
            var w = new byte[16];
            Array.Fill(w, (byte)9);

            Bc7fCommon.EvalWeightsMode6Rgb(px, w, 40, 40, 40, 40, 40, 40, 0u, 0u);
            Assert.All(w, x => Assert.Equal((byte)0, x));

            Bc7fCommon.EvalWeightsMode4_2BitA(px, w, 10, 10);
            Assert.All(w, x => Assert.True(x <= 3));

            var bw = new ColorRgba[16];
            for (int i = 0; i < 16; i++)
                bw[i] = i < 8 ? new ColorRgba(0, 0, 0, 255) : new ColorRgba(255, 255, 255, 255);

            uint sse = Bc7fCommon.EvalWeightsMode6RgbSse(bw, w, 0, 0, 0, 127, 127, 127, 0u, 1u);
            for (int i = 0; i < 8; i++) Assert.Equal((byte)0, w[i]);
            for (int i = 8; i < 16; i++) Assert.Equal((byte)15, w[i]);
            Assert.Equal(8u, sse);

            sse = Bc7fCommon.EvalWeightsMode6RgbaSse(bw, w, 0, 0, 0, 127, 0, 127, 127, 127, 127, 1);
            for (int i = 0; i < 8; i++) Assert.Equal((byte)0, w[i]);
            for (int i = 8; i < 16; i++) Assert.Equal((byte)15, w[i]);
            Assert.Equal(8u, sse);

            sse = Bc7fCommon.EvalWeightsMode5_2BitRgbSse(bw, w, 0, 0, 0, 127, 127, 127);
            Assert.Equal(0u, sse);
            for (int i = 0; i < 8; i++) Assert.Equal((byte)0, w[i]);
            for (int i = 8; i < 16; i++) Assert.Equal((byte)3, w[i]);

            sse = Bc7fCommon.EvalWeightsMode4_3BitRgbSse(bw, w, 0, 0, 0, 31, 31, 31);
            Assert.Equal(0u, sse);
            for (int i = 0; i < 8; i++) Assert.Equal((byte)0, w[i]);
            for (int i = 8; i < 16; i++) Assert.Equal((byte)7, w[i]);

            sse = Bc7fCommon.EvalWeightsMode4_2BitRgbSse(bw, w, 0, 0, 0, 31, 31, 31);
            Assert.Equal(0u, sse);
            for (int i = 0; i < 8; i++) Assert.Equal((byte)0, w[i]);
            for (int i = 8; i < 16; i++) Assert.Equal((byte)3, w[i]);

            // Alpha: 0 / 255 alternating.
            var a = new ColorRgba[16];
            for (int i = 0; i < 16; i++)
                a[i] = new ColorRgba(0, 0, 0, (i & 1) == 1 ? (byte)255 : (byte)0);

            sse = Bc7fCommon.EvalWeightsMode5_2BitASse(a, w, 0, 255);
            Assert.Equal(0u, sse);
            for (int i = 0; i < 16; i++)
                Assert.Equal((i & 1) == 1 ? (byte)3 : (byte)0, w[i]);

            Assert.Equal(0u, Bc7fCommon.EvalWeightsMode4_2BitASse(a, w, 0, 63));
            Assert.Equal(0u, Bc7fCommon.EvalWeightsMode4_3BitASse(a, w, 0, 63));
            for (int i = 0; i < 16; i++)
                Assert.Equal((i & 1) == 1 ? (byte)7 : (byte)0, w[i]);

            // Reversed alpha endpoints (negative da).
            Assert.Equal(0u, Bc7fCommon.EvalWeightsMode5_2BitASse(a, w, 255, 0));
            for (int i = 0; i < 16; i++)
                Assert.Equal((i & 1) == 1 ? (byte)0 : (byte)3, w[i]);

            // Two subsets (mode 1/3/7).
            uint mask = 0xFF00u;
            uint[] m1 = { 0u, 63u };
            uint[] p12 = { 0u, 1u };
            Assert.Equal(0u, Bc7fCommon.EvalWeightsMode1RgbSse(bw, w, m1, m1, m1, m1, m1, m1, p12, mask));

            uint[] m3 = { 0u, 127u };
            uint[] p4 = { 0u, 0u, 1u, 1u };
            Assert.Equal(0u, Bc7fCommon.EvalWeightsMode3RgbSse(bw, w, m3, m3, m3, m3, m3, m3, p4, mask));

            uint[] z2 = { 0u, 0u };
            uint[] a31 = { 31u, 31u };
            uint[] h31 = { 0u, 31u };
            sse = Bc7fCommon.EvalWeightsMode7RgbaSse(bw, w, z2, z2, z2, a31, h31, h31, h31, a31, p4, mask);
            for (int i = 0; i < 8; i++) Assert.Equal((byte)0, w[i]);
            for (int i = 8; i < 16; i++) Assert.Equal((byte)3, w[i]);
            Assert.Equal(8u * 16u, sse);

            // Explicit branchless sign-mask clamp test (both sel < 0 -> 0 and sel > max -> max).
            var extreme = new ColorRgba[16];
            for (int i = 0; i < 16; i++)
                extreme[i] = i < 8 ? new ColorRgba(0, 0, 0, 0) : new ColorRgba(255, 255, 255, 255);
            Bc7fCommon.EvalWeightsMode6Rgb(extreme, w, 50, 50, 50, 60, 60, 60, 0u, 0u);
            for (int i = 0; i < 8; i++) Assert.Equal((byte)0, w[i]);
            for (int i = 8; i < 16; i++) Assert.Equal((byte)15, w[i]);
        }

        [Fact]
        public void EvalWeightsSweeps()
        {
            List<ColorRgba[]> blocks = TestBlocks();
            var rng = new Lcg(777u);
            var w0 = new byte[16];
            var w1 = new byte[16];
            int[] e7 = new int[8];
            int[] e5 = new int[8];
            int[] e6 = new int[8];
            uint[] ba = new uint[2];
            uint[] bb = new uint[2];
            uint[] b3 = new uint[3];
            uint[] p2 = new uint[2];
            uint[] p4 = new uint[4];
            uint[] p6 = new uint[6];

            foreach (ColorRgba[] px in blocks)
            {
                for (int iter = 0; iter < 4; iter++)
                {
                    for (int k = 0; k < 8; k++)
                    {
                        e7[k] = (int)(rng.Next() & 127u);
                        e5[k] = e7[k] & 31;
                        e6[k] = e7[k] & 63;
                    }
                    uint p0 = rng.Next() & 1u;
                    uint p1 = rng.Next() & 1u;

                    Bc7fCommon.EvalWeightsMode6Rgb(px, w0, e7[0], e7[1], e7[2], e7[3], e7[4], e7[5], p0, p1);
                    _ = Bc7fCommon.EvalWeightsMode6RgbSse(px, w1, e7[0], e7[1], e7[2], e7[3], e7[4], e7[5], p0, p1);
                    Assert.Equal(w0, w1);
                    Assert.All(w0, x => Assert.True(x <= 15));

                    Bc7fCommon.EvalWeightsMode6Rgba(px, w0, e7[0], e7[1], e7[2], e7[6], (int)p0, e7[3], e7[4], e7[5], e7[7], (int)p1);
                    _ = Bc7fCommon.EvalWeightsMode6RgbaSse(px, w1, e7[0], e7[1], e7[2], e7[6], (int)p0, e7[3], e7[4], e7[5], e7[7], (int)p1);
                    Assert.Equal(w0, w1);

                    Bc7fCommon.EvalWeightsMode5_2BitRgb(px, w0, e7[0], e7[1], e7[2], e7[3], e7[4], e7[5]);
                    _ = Bc7fCommon.EvalWeightsMode5_2BitRgbSse(px, w1, e7[0], e7[1], e7[2], e7[3], e7[4], e7[5]);
                    Assert.Equal(w0, w1);

                    int la = rng.NextByte();
                    int ha = rng.NextByte();
                    Bc7fCommon.EvalWeightsMode5_2BitA(px, w0, la, ha);
                    _ = Bc7fCommon.EvalWeightsMode5_2BitASse(px, w1, la, ha);
                    Assert.Equal(w0, w1);

                    Bc7fCommon.EvalWeightsMode4_3BitRgb(px, w0, e5[0], e5[1], e5[2], e5[3], e5[4], e5[5]);
                    _ = Bc7fCommon.EvalWeightsMode4_3BitRgbSse(px, w1, e5[0], e5[1], e5[2], e5[3], e5[4], e5[5]);
                    Assert.Equal(w0, w1);
                    Assert.All(w0, x => Assert.True(x <= 7));

                    Bc7fCommon.EvalWeightsMode4_2BitRgb(px, w0, e5[0], e5[1], e5[2], e5[3], e5[4], e5[5]);
                    _ = Bc7fCommon.EvalWeightsMode4_2BitRgbSse(px, w1, e5[0], e5[1], e5[2], e5[3], e5[4], e5[5]);
                    Assert.Equal(w0, w1);
                    Assert.All(w0, x => Assert.True(x <= 3));

                    Bc7fCommon.EvalWeightsMode4_2BitA(px, w0, e6[6], e6[7]);
                    _ = Bc7fCommon.EvalWeightsMode4_2BitASse(px, w1, e6[6], e6[7]);
                    Assert.Equal(w0, w1);

                    Bc7fCommon.EvalWeightsMode4_3BitA(px, w0, e6[6], e6[7]);
                    _ = Bc7fCommon.EvalWeightsMode4_3BitASse(px, w1, e6[6], e6[7]);
                    Assert.Equal(w0, w1);

                    uint mask = rng.Next() & 0xFFFFu;
                    p2[0] = p0; p2[1] = p1;

                    ba[0] = (uint)e7[0] & 63u; ba[1] = (uint)e7[3] & 63u;
                    bb[0] = (uint)e7[1] & 63u; bb[1] = (uint)e7[4] & 63u;
                    Bc7fCommon.EvalWeightsMode1Rgb(px, w0, ba, bb, ba, bb, ba, bb, p2, mask);
                    _ = Bc7fCommon.EvalWeightsMode1RgbSse(px, w1, ba, bb, ba, bb, ba, bb, p2, mask);
                    Assert.Equal(w0, w1);
                    Assert.All(w0, x => Assert.True(x <= 7));

                    p4[0] = p0; p4[1] = p1; p4[2] = p1; p4[3] = p0;
                    ba[0] = (uint)e7[0] & 127u; ba[1] = (uint)e7[3] & 127u;
                    bb[0] = (uint)e7[1] & 127u; bb[1] = (uint)e7[4] & 127u;
                    Bc7fCommon.EvalWeightsMode3Rgb(px, w0, ba, bb, ba, bb, ba, bb, p4, mask);
                    _ = Bc7fCommon.EvalWeightsMode3RgbSse(px, w1, ba, bb, ba, bb, ba, bb, p4, mask);
                    Assert.Equal(w0, w1);

                    ba[0] = (uint)e7[0] & 31u; ba[1] = (uint)e7[3] & 31u;
                    bb[0] = (uint)e7[1] & 31u; bb[1] = (uint)e7[4] & 31u;
                    Bc7fCommon.EvalWeightsMode7Rgba(px, w0, ba, bb, ba, bb, bb, ba, bb, ba, p4, mask);
                    _ = Bc7fCommon.EvalWeightsMode7RgbaSse(px, w1, ba, bb, ba, bb, bb, ba, bb, ba, p4, mask);
                    Assert.Equal(w0, w1);

                    p6[0] = p0; p6[1] = p1; p6[2] = p1; p6[3] = p0; p6[4] = p0; p6[5] = p0;
                    uint pat0 = rng.Next() & 15u;
                    b3[0] = (uint)e7[0] & 15u; b3[1] = (uint)e7[3] & 15u; b3[2] = (uint)e7[6] & 15u;
                    Bc7fCommon.EvalWeightsMode0Rgb(px, w0, b3, b3, b3, b3, b3, b3, p6, pat0);
                    _ = Bc7fCommon.EvalWeightsMode0RgbSse(px, w1, b3, b3, b3, b3, b3, b3, p6, pat0);
                    Assert.Equal(w0, w1);

                    uint pat2 = rng.Next() & 63u;
                    b3[0] = (uint)e7[0] & 31u; b3[1] = (uint)e7[3] & 31u; b3[2] = (uint)e7[6] & 31u;
                    Bc7fCommon.EvalWeightsMode2Rgb(px, w0, b3, b3, b3, b3, b3, b3, pat2);
                    _ = Bc7fCommon.EvalWeightsMode2RgbSse(px, w1, b3, b3, b3, b3, b3, b3, pat2);
                    Assert.Equal(w0, w1);
                    Assert.All(w0, x => Assert.True(x <= 3));
                }
            }
        }

        [Fact]
        public void EvalWeightsMode6SseRecompute()
        {
            var rng = new Lcg(4242u);
            var w = new byte[16];
            int[] e = new int[6];
            uint[] l = new uint[4];
            uint[] h = new uint[4];

            foreach (ColorRgba[] px in TestBlocks())
            {
                for (int k = 0; k < 6; k++)
                    e[k] = (int)(rng.Next() & 127u);
                uint p0 = rng.Next() & 1u;
                uint p1 = rng.Next() & 1u;

                uint sse = Bc7fCommon.EvalWeightsMode6RgbSse(px, w, e[0], e[1], e[2], e[3], e[4], e[5], p0, p1);
                l[0] = Bc7fCommon.From7P((uint)e[0], p0);
                l[1] = Bc7fCommon.From7P((uint)e[1], p0);
                l[2] = Bc7fCommon.From7P((uint)e[2], p0);
                l[3] = Bc7fCommon.From7P(127u, p0);
                h[0] = Bc7fCommon.From7P((uint)e[3], p1);
                h[1] = Bc7fCommon.From7P((uint)e[4], p1);
                h[2] = Bc7fCommon.From7P((uint)e[5], p1);
                h[3] = Bc7fCommon.From7P(127u, p1);

                uint expect = 0u;
                for (int i = 0; i < 16; i++)
                {
                    int wt = (int)Bc7Tables.G_BC7_WEIGHTS4[w[i]];
                    for (int c = 0; c < 4; c++)
                    {
                        int interp = (int)l[c] + ((((int)h[c] - (int)l[c]) * wt + 32) >> 6);
                        int diff = px[i][c] - interp;
                        expect += (uint)(diff * diff);
                    }
                }
                Assert.Equal(expect, sse);
            }
        }

        [Fact]
        public void AnalyticalEstimates()
        {
            float v = Bc7fCommon.AnalyticalQuantEstSse1(256, 4, 255, 1.0f, 1.0f, 16);
            Assert.True(MathF.Abs(v - 65025.0f * 16.0f / 108.0f) < 0.05f, $"{v}");

            ReadOnlySpan<int> sp1 = stackalloc int[] { 255, 0, 0, 0 };
            float m = Bc7fCommon.AnalyticalQuantEstSse(256, 4, 1, sp1, default, 1.0f, 16);
            Assert.True(MathF.Abs(m - v) < 0.05f);

            ReadOnlySpan<int> sp2 = stackalloc int[] { 255, 255, 0, 0 };
            ReadOnlySpan<float> sw2 = stackalloc float[] { 0.5f, 0.5f, 9.0f, 9.0f };
            float m2 = Bc7fCommon.AnalyticalQuantEstSse(256, 4, 2, sp2, sw2, 1.0f, 16);
            Assert.True(MathF.Abs(m2 - v) < 0.05f);

            float abSum = (2.0f * 4.0f - 1.0f) / (3.0f * 3.0f);
            ReadOnlySpan<int> zeros = stackalloc int[] { 0, 0, 0, 0 };
            float e = Bc7fCommon.AnalyticalQuantEstSse(128, 4, 3, zeros, default, 1.0f, 1);
            float inv127 = 1.0f / 127.0f;
            float expect = (inv127 * inv127) * (abSum / 12.0f) * 65025.0f * 3.0f;
            Assert.True(MathF.Abs(e - expect) < 1e-4f, $"{e} {expect}");

            ReadOnlySpan<int> maxSpans = stackalloc int[] { int.MaxValue, int.MaxValue, int.MaxValue, int.MaxValue };
            _ = Bc7fCommon.AnalyticalQuantEstSse(64, 8, 4, maxSpans, default, 1.0f, 16);
        }

        [Fact]
        public void SlamToLine()
        {
            ReadOnlySpan<float> covR = stackalloc float[] { 10.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
            float v = Bc7fCommon.EstimateSlamToLineSse3D(covR, 2.0f, 0.0f, 0.0f, out float r);
            Assert.Equal(0.0f, v);
            Assert.Equal(0.0f, r);

            v = Bc7fCommon.EstimateSlamToLineSse3D(covR, 0.0f, 1.0f, 0.0f, out r);
            Assert.Equal(10.0f, v);
            Assert.Equal(1.0f, r);

            ReadOnlySpan<float> covI = stackalloc float[] { 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f };
            v = Bc7fCommon.EstimateSlamToLineSse3D(covI, 0.0f, 0.0f, 0.0f);
            Assert.True(MathF.Abs(v - 2.0f) < 1e-5f);

            ReadOnlySpan<float> covZero = stackalloc float[] { 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
            _ = Bc7fCommon.EstimateSlamToLineSse3D(covZero, 1.0f, 1.0f, 1.0f, out r);
            Assert.Equal(0.0f, r);

            Span<float> cov4 = stackalloc float[10];
            cov4[9] = 4.0f;
            v = Bc7fCommon.EstimateSlamToLineSse4D(cov4, 0.0f, 0.0f, 0.0f, 3.0f, out r);
            Assert.Equal(0.0f, v);
            Assert.Equal(0.0f, r);

            v = Bc7fCommon.EstimateSlamToLineSse4D(cov4, 0.0f, 0.0f, 0.0f, 0.0f, out r);
            Assert.True(MathF.Abs(v - 3.0f) < 1e-5f && MathF.Abs(r - 0.75f) < 1e-5f);
        }

        [Fact]
        public void CalcSseMatchesDecode()
        {
            var c = new ColorRgba(12, 200, 77, 255);
            Bc7fPack.PackMode5Solid(out Bc7Block block, c);
            var dec = new ColorRgba[16];
            Assert.True(Bc7u.UnpackBc7(in block, dec));
            Assert.Equal(0u, Bc7fCommon.CalcSse(in block, dec));

            var px = (ColorRgba[])dec.Clone();
            px[3] = px[3].WithChannel(1, unchecked((byte)(px[3].G + 5)));
            Assert.Equal(25u, Bc7fCommon.CalcSse(in block, px));
        }

        [Fact]
        public void FastOptPbitHelpersAndPca()
        {
            // FastOptQ7IntRgb: majority p-bit check
            Bc7fCommon.FastOptQ7IntRgb(new ColorRgba(1, 3, 2, 255), out int qr, out int qg, out int qb, out int p);
            Assert.Equal(1, p);
            Assert.Equal(0, qr);
            Assert.Equal(1, qg);
            Assert.Equal(1, qb);

            // FastOptQ7IntRgba & FastOptQ7FltRgba agree on integer RGBA
            var col = new ColorRgba(17, 42, 99, 200);
            Bc7fCommon.FastOptQ7IntRgba(col, out int ir, out int ig, out int ib, out int ia, out int ip);
            Bc7fCommon.FastOptQ7FltRgba(col.R, col.G, col.B, col.A, out int fr, out int fg, out int fb, out int fa, out int fp);
            Assert.Equal((ir, ig, ib, ia, ip), (fr, fg, fb, fa, fp));

            // M1Pvote / M7Pdist sanity
            Assert.Equal(-1, Bc7fCommon.M1Pvote(0));
            Assert.Equal(1, Bc7fCommon.M1Pvote(2));
            Assert.Equal(1, Bc7fCommon.M1Pvote(255));
            Assert.Equal(4, Bc7fCommon.M7Pdist(0));
            Assert.Equal(0, Bc7fCommon.M7Pdist(4));
            Assert.Equal(0, Bc7fCommon.M7Pdist(255));

            // FastOptQ7LsRgb / FastOptM0Flt / FastOptM1Flt / FastOptM7Flt basic sanity
            Bc7fCommon.FastOptQ7LsRgb(0.0f, 0.0f, 0.0f, 255.0f, 255.0f, 255.0f, 8.0f, 8.0f, 0.0f,
                out int qlr, out int qlg, out int qlb, out int qhr, out int qhg, out int qhb, out int p0, out int p1);
            Assert.Equal((0, 0, 0, 127, 127, 127, 0, 1), (qlr, qlg, qlb, qhr, qhg, qhb, p0, p1));

            Bc7fCommon.FastOptM1Flt(0.0f, 0.0f, 0.0f, 255.0f, 255.0f, 255.0f, 8.0f, 8.0f, 0.0f,
                out uint m1lr, out uint m1lg, out uint m1lb, out uint m1hr, out uint m1hg, out uint m1hb, out uint m1p);
            Assert.InRange(m1p, 0u, 1u);
            Assert.True(m1lr <= 63u && m1lg <= 63u && m1lb <= 63u && m1hr <= 63u && m1hg <= 63u && m1hb <= 63u);

            Bc7fCommon.FastOptM0Flt(0.0f, 0.0f, 0.0f, 255.0f, 255.0f, 255.0f, 8.0f, 8.0f, 0.0f,
                out uint m0lr, out uint m0lg, out uint m0lb, out uint m0hr, out uint m0hg, out uint m0hb, out uint m0p0, out uint m0p1);
            Assert.Equal((0u, 0u, 0u, 15u, 15u, 15u, 0u, 1u), (m0lr, m0lg, m0lb, m0hr, m0hg, m0hb, m0p0, m0p1));

            Bc7fCommon.FastOptM7Flt(0.0f, 0.0f, 0.0f, 0.0f, 255.0f, 255.0f, 255.0f, 255.0f, 8.0f, 8.0f, 0.0f,
                out uint m7lr, out uint m7lg, out uint m7lb, out uint m7la,
                out uint m7hr, out uint m7hg, out uint m7hb, out uint m7ha, out uint m7p0, out uint m7p1);
            Assert.Equal((0u, 0u, 0u, 0u, 31u, 31u, 31u, 31u, 0u, 1u), (m7lr, m7lg, m7lb, m7la, m7hr, m7hg, m7hb, m7ha, m7p0, m7p1));

            // ComputePca3D / ComputePca4D degenerate and dominant axis
            ReadOnlySpan<float> covZero3 = stackalloc float[6];
            Assert.False(Bc7fCommon.ComputePca3D(covZero3, out _, out _, out _, out float slam3, out float ratio3));
            Assert.Equal(0.0f, slam3);
            Assert.Equal(0.0f, ratio3);

            ReadOnlySpan<float> covDom3 = stackalloc float[] { 100.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f };
            Span<float> split3 = stackalloc float[3];
            Assert.True(Bc7fCommon.ComputePca3D(covDom3, out float xr3, out float xg3, out float xb3, out slam3, out ratio3, split3));
            Assert.Equal(1.0f, xr3);
            Assert.True(MathF.Abs(xg3) < 1e-4f && MathF.Abs(xb3) < 1e-4f);
            Assert.True(MathF.Abs(slam3 - 1.0f) < 1e-3f);
            Assert.True(split3[0] > 0.0f);

            // Trigger 3D fallback: diagonal equal with negative off-diagonal (all-positive seed is orthogonal to dominant eigenvector [1, -1, 0])
            ReadOnlySpan<float> covFb3 = stackalloc float[] { 10.0f, -10.0f, 0.0f, 10.0f, 0.0f, 0.0f };
            Assert.True(Bc7fCommon.ComputePca3D(covFb3, out xr3, out xg3, out xb3, out slam3, out _));
            Assert.True(MathF.Abs(MathF.Abs(xr3) - 1.0f) < 1e-4f && MathF.Abs(xr3 + xg3) < 1e-4f && MathF.Abs(xb3) < 1e-4f);
            Assert.True(slam3 < 1e-3f);

            ReadOnlySpan<float> covZero4 = stackalloc float[10];
            Assert.False(Bc7fCommon.ComputePca4D(covZero4, out _, out _, out _, out _, out float slam4, out float ratio4));
            Assert.Equal(0.0f, slam4);
            Assert.Equal(0.0f, ratio4);

            Span<float> covDom4 = stackalloc float[10];
            covDom4[9] = 50.0f;
            covDom4[0] = 2.0f;
            Span<float> split4 = stackalloc float[4];
            Assert.True(Bc7fCommon.ComputePca4D(covDom4, out float xr4, out float xg4, out float xb4, out float xa4, out slam4, out ratio4, split4));
            Assert.Equal(1.0f, xa4);
            Assert.True(MathF.Abs(xr4) < 1e-3f && MathF.Abs(xg4) < 1e-4f && MathF.Abs(xb4) < 1e-4f);
            Assert.True(MathF.Abs(slam4 - 2.0f) < 1e-2f);
            Assert.Equal(1.0f, split4[3]);

            // Trigger 4D fallback
            Span<float> covFb4 = stackalloc float[10];
            covFb4[0] = 10.0f; covFb4[3] = -10.0f; covFb4[9] = 10.0f;
            Assert.True(Bc7fCommon.ComputePca4D(covFb4, out xr4, out xg4, out xb4, out xa4, out slam4, out _));
            Assert.True(MathF.Abs(MathF.Abs(xr4) - 1.0f) < 1e-4f && MathF.Abs(xr4 + xa4) < 1e-4f);
            Assert.True(slam4 < 1e-3f);
        }
    }
}
