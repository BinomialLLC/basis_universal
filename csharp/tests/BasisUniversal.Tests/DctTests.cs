// DctTests.cs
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

// Unit + C++ oracle golden tests ported 1-to-1 from:
//   - rust/xuastc-dec/src/xuastc/dct.rs (mod tests)
//   - rust/xuastc-dec/tests/golden_idct.rs (against rust/xuastc-dec/tests/golden_idct_cpp.txt)

using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Runtime.CompilerServices;
using BasisUniversal.AstcHelpers;
using BasisUniversal.XuastcDec;
using BasisUniversal.XuastcDec.Xuastc;
using Xunit;

namespace BasisUniversal.Tests
{
    public class DctTests
    {
        private static readonly (uint W, uint H)[] BlockSizes =
        {
            (4u, 4u),
            (5u, 4u),
            (5u, 5u),
            (6u, 5u),
            (6u, 6u),
            (8u, 5u),
            (8u, 6u),
            (10u, 5u),
            (10u, 6u),
            (8u, 8u),
            (10u, 8u),
            (10u, 10u),
            (12u, 10u),
            (12u, 12u),
        };

        private struct Rng
        {
            private ulong _state;

            public Rng(ulong seed) => _state = seed;

            public uint Next()
            {
                unchecked
                {
                    _state ^= _state << 13;
                    _state ^= _state >> 7;
                    _state ^= _state << 17;
                    return (uint)(_state >> 32);
                }
            }

            public uint Below(uint n) => Next() % n;
        }

        private static DctPlaneParams MakeParams(uint gw, uint gh)
        {
            return new DctPlaneParams
            {
                GridWidth = gw,
                GridHeight = gh,
                DualPlane = false,
                PlaneIndex = 0u,
                WeightIseRange = 11u,
                SpanLen = 100.0f,
            };
        }

        private static GridWeightDct CreateDct(uint bw, uint bh)
        {
            Assert.Equal(DctError.None, GridWeightDct.TryCreate(bw, bh, out GridWeightDct? d));
            Assert.NotNull(d);
            return d!;
        }

        private static string FindRepoRoot([CallerFilePath] string sourceFile = "")
        {
            foreach (string? start in new[] { Path.GetDirectoryName(sourceFile), AppContext.BaseDirectory, Directory.GetCurrentDirectory() })
            {
                string? dir = start;
                while (!string.IsNullOrEmpty(dir))
                {
                    if (File.Exists(Path.Combine(dir, "rust", "xuastc-dec", "tests", "golden_idct_cpp.txt")))
                        return dir;
                    dir = Directory.GetParent(dir)?.FullName;
                }
            }
            throw new InvalidOperationException("Could not locate basis_universal repository root containing rust/xuastc-dec/tests/golden_idct_cpp.txt");
        }

        private static int HexDigit(char c)
        {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            throw new FormatException(FormattableString.Invariant($"Invalid hex digit '{c}'"));
        }

        private static byte[] HexVec(string s)
        {
            Assert.True((s.Length & 1) == 0, "odd hex length: " + s);
            byte[] outBytes = new byte[s.Length / 2];
            for (int i = 0; i < outBytes.Length; i++)
                outBytes[i] = (byte)((HexDigit(s[i * 2]) << 4) | HexDigit(s[i * 2 + 1]));
            return outBytes;
        }

        [Fact]
        public void DcLevels()
        {
            for (uint r = 0u; r <= 5u; r++)
                Assert.Equal(9u, GridWeightDct.GetNumWeightDcLevels(r));
            for (uint r = 6u; r <= 11u; r++)
                Assert.Equal(33u, GridWeightDct.GetNumWeightDcLevels(r));
        }

        [Fact]
        public void ScaleQuantStepsMatchTheFormula()
        {
            double[] levels = { 2.0, 3.0, 4.0, 5.0, 6.0, 8.0, 10.0, 12.0, 16.0, 20.0, 24.0, 32.0 };
            for (int i = 0; i < levels.Length; i++)
            {
                double f = Math.Clamp(Math.Pow(63.0 / (levels[i] - 1.0), 0.1), 1.0, 2.0);
                Assert.True(Math.Abs(f - (double)GridWeightDct.G_SCALE_QUANT_STEPS[i]) < 1.25e-4,
                    FormattableString.Invariant($"{levels[i]} {GridWeightDct.G_SCALE_QUANT_STEPS[i]} {f}"));
            }
        }

        [Fact]
        public void LevelScaleValues()
        {
            static float Ls(float q, float s, uint r)
            {
                float? v = GridWeightDct.ComputeLevelScale(q, s, r);
                Assert.True(v.HasValue);
                return v!.Value;
            }

            Assert.Equal(Ls(1.0f, 14.0f, 0u), Ls(0.5f, 0.0f, 0u));
            Assert.Equal(Ls(100.0f, 14.0f, 4u), Ls(150.0f, 3.0f, 4u));
            Assert.Equal(0.0f, Ls(100.0f, 50.0f, 11u));
            Assert.Equal(GridWeightDct.G_SCALE_QUANT_STEPS[11], Ls(50.0f, 64.0f, 11u));
            Assert.Null(GridWeightDct.ComputeLevelScale(50.0f, 1.0f, 12u));
            // NaN / Inf never throw.
            _ = Ls(float.NaN, float.NaN, 3u);
            _ = Ls(float.PositiveInfinity, float.NegativeInfinity, 3u);
        }

        [Fact]
        public void Zigzag4x4AndPermutations()
        {
            byte[] z = new byte[GridWeightDct.MAX_GRID_WEIGHTS];
            Assert.Equal(16, GridWeightDct.GenerateZigzagOrder(4u, 4u, z));
            Assert.Equal(new byte[] { 0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15 }, z.AsSpan(0, 16).ToArray());

            Assert.Equal(6, GridWeightDct.GenerateZigzagOrder(3u, 2u, z));
            Assert.Equal(new byte[] { 0, 1, 3, 4, 2, 5 }, z.AsSpan(0, 6).ToArray());

            for (uint gh = 1u; gh <= 12u; gh++)
            {
                for (uint gw = 1u; gw <= 12u; gw++)
                {
                    int? r = GridWeightDct.GenerateZigzagOrder(gw, gh, z);
                    if (gw * gh > 64u)
                    {
                        Assert.Null(r);
                        continue;
                    }
                    Assert.True(r.HasValue);
                    int n = r!.Value;
                    bool[] seen = new bool[64];
                    for (int i = 0; i < n; i++)
                    {
                        byte v = z[i];
                        Assert.False(seen[v]);
                        seen[v] = true;
                    }
                    Assert.Equal((byte)0, z[0]);
                }
            }

            Assert.Null(GridWeightDct.GenerateZigzagOrder(0u, 4u, z));
            Assert.Null(GridWeightDct.GenerateZigzagOrder(4u, 4u, z.AsSpan(0, 15)));
        }

        [Fact]
        public void BasisIsOrthonormalAndMatchesCos()
        {
            int zeros = 0;
            for (uint n = 2u; n <= 12u; n++)
            {
                float[]? b = DctBasis.GetBasis(n);
                Assert.NotNull(b);
                int nn = (int)n;
                Assert.Equal(nn * nn, b!.Length);
                for (int k = 0; k < nn; k++)
                {
                    for (int k2 = 0; k2 < nn; k2++)
                    {
                        double dot = 0.0;
                        for (int x = 0; x < nn; x++)
                            dot += (double)b[k * nn + x] * (double)b[k2 * nn + x];
                        double want = k == k2 ? 1.0 : 0.0;
                        Assert.True(Math.Abs(dot - want) < 1e-6, FormattableString.Invariant($"n {n} k {k} k2 {k2} {dot}"));
                    }

                    double alpha = k == 0 ? Math.Sqrt(1.0 / (double)n) : Math.Sqrt(2.0 / (double)n);
                    for (int x = 0; x < nn; x++)
                    {
                        double c = alpha * Math.Cos(Math.PI * (double)((2 * x + 1) * k) / (2.0 * (double)n));
                        float bv = b[k * nn + x];
                        Assert.True(Math.Abs(c - (double)bv) < 1e-6, FormattableString.Invariant($"n {n} k {k} x {x}"));
                        Assert.Equal(Math.Abs(c) < 1e-12, bv == 0.0f);
                        if (bv == 0.0f)
                            zeros++;
                    }
                }
            }

            Assert.Null(DctBasis.GetBasis(1u));
            Assert.Null(DctBasis.GetBasis(13u));

            float[] b4 = DctBasis.GetBasis(4u)!;
            Assert.Equal(
                new float[] { 6.532814503e-01f, 2.705980539e-01f, -2.705981135e-01f, -6.532815099e-01f },
                b4.AsSpan(4, 4).ToArray());
            Assert.Equal(27, zeros);
        }

        [Fact]
        public void QuantBaseTableSpotValues()
        {
            GridWeightDct d8 = CreateDct(8u, 8u);
            for (int y = 0; y < 8; y++)
            {
                for (int x = 0; x < 8; x++)
                    Assert.Equal((float)GridWeightDct.G_BASELINE_JPEG_Y[y, x], d8._quantBaseTab[x + y * 12]);
            }

            GridWeightDct d4 = CreateDct(4u, 4u);
            Assert.Equal(10.0f, d4._quantBaseTab[1]);
            Assert.Equal(120.0f, d4._quantBaseTab[3 + 3 * 12]);

            Assert.Equal(1, d4.SampleQuantTablePrecomputed(100.0f, 5.0f, 1u, 0u));
            Assert.Equal(1, d4.SampleQuantTablePrecomputed(50.0f, 0.0f, 1u, 0u));
            Assert.Equal(120, d4.SampleQuantTablePrecomputed(50.0f, 1.0f, 3u, 3u));
            Assert.Equal(1, d4.SampleQuantTablePrecomputed(50.0f, 1.0f, 12u, 0u));
            Assert.Equal(1, d4.SampleQuantTablePrecomputed(50.0f, 1.0f, uint.MaxValue, uint.MaxValue));
            Assert.True(d4.ToString().Length < 80);
            Assert.Equal(4u, d4.BlockWidth);
            Assert.Equal(4u, d4.BlockHeight);
        }

        [Fact]
        public void BlockSizeAndGridChecks()
        {
            Assert.Equal(DctError.InvalidBlockSize, GridWeightDct.TryCreate(3u, 4u, out _));
            Assert.Equal(DctError.InvalidBlockSize, GridWeightDct.TryCreate(4u, 13u, out _));

            GridWeightDct d = CreateDct(6u, 5u);
            byte[] w = new byte[64];
            var s = new DctSyms(0u, ReadOnlySpan<DctCoeff>.Empty);
            foreach ((uint gw, uint gh) in new[] { (1u, 2u), (2u, 1u), (7u, 5u), (6u, 6u) })
            {
                DctPlaneParams pBad = MakeParams(gw, gh);
                Assert.Equal(DctError.InvalidGridDims, d.DecodeBlockWeights(50.0f, in pBad, in s, w));
            }

            GridWeightDct d12 = CreateDct(12u, 12u);
            Assert.False(d12.IsSupportedGrid(9u, 8u));
            Assert.True(d12.IsSupportedGrid(8u, 8u));
            Assert.True(d12.IsSupportedGrid(12u, 5u));

            DctPlaneParams p = MakeParams(8u, 8u);
            p.DualPlane = true;
            Assert.Equal(DctError.InvalidPlane, d12.DecodeBlockWeights(50.0f, in p, in s, w));

            p = MakeParams(4u, 4u);
            p.PlaneIndex = 1u;
            Assert.Equal(DctError.InvalidPlane, d12.DecodeBlockWeights(50.0f, in p, in s, w));

            p.DualPlane = true;
            Assert.Equal(DctError.None, d12.DecodeBlockWeights(50.0f, in p, in s, w));

            p.WeightIseRange = 12u;
            Assert.Equal(DctError.InvalidWeightRange, d12.DecodeBlockWeights(50.0f, in p, in s, w));

            p.WeightIseRange = 3u;
            Assert.Equal(DctError.OutputTooSmall, d12.DecodeBlockWeights(50.0f, in p, in s, w.AsSpan(0, 31)));
        }

        [Fact]
        public void RunOverflowAndEndStop()
        {
            GridWeightDct d = CreateDct(4u, 4u);
            byte[] w = new byte[64];
            Array.Fill(w, (byte)0xEE);
            DctPlaneParams p = MakeParams(4u, 4u);

            DctCoeff[] stop = { new DctCoeff(15, 5), new DctCoeff(60000, 1) };
            var t = new DctTrace();
            var stopSyms = new DctSyms(16u, stop);
            Assert.Equal(DctError.None, d.DecodeBlockWeightsTraced(50.0f, in p, in stopSyms, w, t));
            Assert.Equal(0, t.NumCoeffs);
            for (int i = 0; i < 16; i++)
                Assert.Equal((byte)32, w[i]);

            DctCoeff[] over = { new DctCoeff(16, 5) };
            byte[] w2 = new byte[64];
            Array.Fill(w2, (byte)0xEE);
            var overSyms = new DctSyms(16u, over);
            Assert.Equal(DctError.RunOverflow, d.DecodeBlockWeights(50.0f, in p, in overSyms, w2));
            // On error, weights is untouched.
            Assert.All(w2, v => Assert.Equal((byte)0xEE, v));

            DctCoeff[] full = new DctCoeff[16];
            for (int i = 0; i < 16; i++)
                full[i] = new DctCoeff(0, 1);
            var fullSyms = new DctSyms(16u, full);
            Assert.Equal(DctError.None, d.DecodeBlockWeights(50.0f, in p, in fullSyms, w2));

            full[15].NumZeros = 1;
            var fullOverSyms = new DctSyms(16u, full);
            Assert.Equal(DctError.RunOverflow, d.DecodeBlockWeights(50.0f, in p, in fullOverSyms, w2));

            var full15Syms = new DctSyms(16u, full.AsSpan(0, 15));
            Assert.Equal(DctError.None, d.DecodeBlockWeightsTraced(50.0f, in p, in full15Syms, w2, t));
            Assert.Equal(15, t.NumCoeffs);
            byte[] z = new byte[64];
            _ = GridWeightDct.GenerateZigzagOrder(4u, 4u, z);
            Assert.Equal(z.AsSpan(1, 15).ToArray(), t.CoeffIdx.AsSpan(0, 15).ToArray());
        }

        [Fact]
        public void DcOnlyAndClamping()
        {
            GridWeightDct d = CreateDct(5u, 5u);
            byte[] w = new byte[64];
            DctPlaneParams p = MakeParams(5u, 5u);
            (uint Range, uint Dc, byte Want)[] cases =
            {
                (11u, 0u, 0),
                (11u, 17u, 34),
                (11u, 32u, 64),
                (11u, 255u, 64),
                (5u, 3u, 24),
                (0u, 8u, 64),
                (2u, 15u, 64),
            };
            foreach (var c in cases)
            {
                p.WeightIseRange = c.Range;
                var s = new DctSyms(c.Dc, ReadOnlySpan<DctCoeff>.Empty);
                Assert.Equal(DctError.None, d.DecodeBlockWeights(50.0f, in p, in s, w));
                for (int i = 0; i < 25; i++)
                    Assert.Equal(c.Want, w[i]);
            }

            DctCoeff[] neg = { new DctCoeff(0, short.MinValue) };
            var negSyms = new DctSyms(0u, neg);
            Assert.Equal(DctError.None, d.DecodeBlockWeights(1.0f, in p, in negSyms, w));
            for (int i = 0; i < 25; i++)
                Assert.True(w[i] <= 64);
        }

        [Fact]
        public void DualPlaneWritesOnlyItsPlane()
        {
            GridWeightDct d = CreateDct(6u, 6u);
            DctPlaneParams p = MakeParams(4u, 4u);
            p.DualPlane = true;
            DctCoeff[] coeffs = { new DctCoeff(0, 3), new DctCoeff(2, -2) };
            var s = new DctSyms(16u, coeffs);
            for (uint plane = 0u; plane < 2u; plane++)
            {
                p.PlaneIndex = plane;
                byte[] w = new byte[64];
                Array.Fill(w, (byte)0xEE);
                Assert.Equal(DctError.None, d.DecodeBlockWeights(20.0f, in p, in s, w));
                for (int i = 0; i < 64; i++)
                {
                    if (i < 32 && (i & 1) == (int)plane)
                        Assert.True(w[i] <= 64);
                    else
                        Assert.Equal((byte)0xEE, w[i]);
                }
            }
        }

        [Fact]
        public void IdctMatchesDirectFormula()
        {
            var rng = new Rng(0x1234_5678_9abc_def1ul);
            byte[] w = new byte[64];
            var t = new DctTrace();

            foreach ((uint bw, uint bh) in BlockSizes)
            {
                GridWeightDct d = CreateDct(bw, bh);
                for (uint gh = 2u; gh <= bh; gh++)
                {
                    for (uint gw = 2u; gw <= bw; gw++)
                    {
                        if (gw * gh > 64u)
                            continue;
                        int total = (int)(gw * gh);
                        var coeffs = new DctCoeff[total - 1];
                        for (int i = 0; i < coeffs.Length; i++)
                            coeffs[i] = new DctCoeff(0, (short)((int)rng.Below(9u) - 4));

                        DctPlaneParams p = MakeParams(gw, gh);
                        p.WeightIseRange = rng.Below(12u);
                        p.SpanLen = (float)rng.Below(400u);

                        float q = (float)(rng.Below(200u) + 1u) / 2.0f;
                        var s = new DctSyms(rng.Below(9u), coeffs);
                        Assert.Equal(DctError.None, d.DecodeBlockWeightsTraced(q, in p, in s, w, t));

                        double[] block = new double[total];
                        double sumAbs = 0.0;
                        for (int i = 0; i < t.NumCoeffs; i++)
                        {
                            uint idx = t.CoeffIdx[i];
                            double v = (double)GridWeightDct.DequantDeadzone(coeffs[i].Coeff, t.Quant[i], idx % gw, idx / gw);
                            block[idx] = v;
                            sumAbs += Math.Abs(v);
                        }

                        double tol = 1e-5 * (sumAbs + 64.0);
                        static double Alpha(uint k, uint n) => k == 0u ? Math.Sqrt(1.0 / (double)n) : Math.Sqrt(2.0 / (double)n);

                        for (uint r = 0u; r < gh; r++)
                        {
                            for (uint c = 0u; c < gw; c++)
                            {
                                double sum = 0.0;
                                for (uint u = 0u; u < gh; u++)
                                {
                                    double cu = Alpha(u, gh) * Math.Cos(Math.PI * (double)((2u * r + 1u) * u) / (double)(2u * gh));
                                    for (uint v = 0u; v < gw; v++)
                                    {
                                        double cv = Alpha(v, gw) * Math.Cos(Math.PI * (double)((2u * c + 1u) * v) / (double)(2u * gw));
                                        sum += cu * cv * block[(int)(u * gw + v)];
                                    }
                                }

                                double exact = (double)t.MeanWeight + sum + 0.5;
                                double fl = Math.Floor(exact);
                                byte want = (byte)Math.Clamp(fl, 0.0, 64.0);
                                byte got = w[(int)(r * gw + c)];
                                double frac = exact - fl;
                                if (frac > tol && frac < 1.0 - tol)
                                    Assert.Equal(want, got);
                            }
                        }
                    }
                }
            }
        }

        [Fact]
        public void BasisBitsGoldenHash()
        {
            unchecked
            {
                ulong h = 0xcbf2_9ce4_8422_2325ul;
                int nVals = 0;
                for (uint n = 2u; n <= 12u; n++)
                {
                    float[] b = DctBasis.GetBasis(n)!;
                    for (int i = 0; i < b.Length; i++)
                    {
                        nVals++;
                        uint bits = DetOps.SingleToUInt32Bits(b[i]);
                        h ^= bits & 0xFFu;
                        h *= 0x0000_0100_0000_01b3ul;
                        h ^= (bits >> 8) & 0xFFu;
                        h *= 0x0000_0100_0000_01b3ul;
                        h ^= (bits >> 16) & 0xFFu;
                        h *= 0x0000_0100_0000_01b3ul;
                        h ^= (bits >> 24) & 0xFFu;
                        h *= 0x0000_0100_0000_01b3ul;
                    }
                }

                Assert.Equal(649, nVals);
                Assert.Equal(0x9584_b56e_5c46_b7d1ul, h);
            }
        }

        private sealed class GoldenVector
        {
            public uint Bw, Bh, Gw, Gh, Plane, Range, IntQ, Dc, SpanBits;
            public bool Dual;
            public (ushort Run, short Coeff)[] Coeffs = Array.Empty<(ushort, short)>();
            public uint[] IdctBits = Array.Empty<uint>();
            public byte[] Vals = Array.Empty<byte>();
        }

        [Fact]
        public void IdctMatchesCppGoldenVectors()
        {
            GoldenVector[] goldens =
            {
                new GoldenVector
                {
                    Bw = 8, Bh = 8, Gw = 5, Gh = 5, Dual = false, Plane = 0, Range = 11, IntQ = 96, Dc = 119, SpanBits = 0x4380bdf3u,
                    Coeffs = new (ushort, short)[]
                    {
                        (0, 1), (0, -1), (0, 2), (0, -1), (0, 1), (0, -2), (0, 2), (0, -2), (0, -1), (0, -2),
                        (0, 1), (0, 2), (0, 2), (0, 1), (0, 2), (0, -1), (0, -2), (0, -2), (0, -1), (0, -2),
                    },
                    IdctBits = new uint[]
                    {
                        0xc03803d8u, 0xc0bca64au, 0x40c2c1f0u, 0xc14b6354u, 0x4145a24bu,
                        0x41bf902bu, 0xc156d540u, 0xc030cbd8u, 0x3e28da80u, 0x40f2c718u,
                        0xc14cbad2u, 0xc100d0ffu, 0x40aaa8b6u, 0xc082d50bu, 0xc1437bf5u,
                        0x3f966878u, 0x41a51e5cu, 0x40392778u, 0xc1716ad0u, 0xc0a87413u,
                        0xc07f5af8u, 0x410b28aeu, 0xc0442228u, 0x3fe671bcu, 0x4138ecb1u,
                    },
                    Vals = new byte[]
                    {
                        64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64,
                    },
                },
                new GoldenVector
                {
                    Bw = 8, Bh = 5, Gw = 6, Gh = 4, Dual = false, Plane = 0, Range = 1, IntQ = 38, Dc = 5, SpanBits = 0x00000000u,
                    Coeffs = new (ushort, short)[]
                    {
                        (0, 1), (0, 4), (0, -6), (0, 5), (0, -2), (0, 1), (0, -4), (0, -8), (0, 8), (0, -3),
                        (0, -8), (0, 6), (0, 4), (0, 6), (0, -5), (0, 1), (0, -1), (0, 8), (0, -5), (0, 7),
                        (0, -1), (0, -2), (0, 4),
                    },
                    IdctBits = new uint[]
                    {
                        0xc2835e1cu, 0xc523db68u, 0x4535c4e4u, 0xc4ee5b26u, 0x4604c797u, 0xc5a25fd6u,
                        0x44b400a9u, 0x434aca10u, 0x452237f3u, 0xc5335eecu, 0xc5ce1ec8u, 0x451fba99u,
                        0x45a2217eu, 0xc59ad33au, 0x45319f40u, 0xc3d665d0u, 0x45929adfu, 0xc4278964u,
                        0xc57e2cbdu, 0x44b7a7d8u, 0xc50a75deu, 0x44ffa6e6u, 0xc59a0b19u, 0x45024c3bu,
                    },
                    Vals = new byte[] { 0, 0, 64, 0, 64, 0, 64, 64, 64, 0, 0, 64, 64, 0, 64, 0, 64, 0, 0, 64, 0, 64, 0, 64 },
                },
                new GoldenVector
                {
                    Bw = 10, Bh = 10, Gw = 3, Gh = 7, Dual = true, Plane = 0, Range = 4, IntQ = 120, Dc = 6, SpanBits = 0x43052397u,
                    Coeffs = new (ushort, short)[] { (4, -1), (8, 1), (0, 2), (3, -2), (1, 2) },
                    IdctBits = new uint[]
                    {
                        0xbf1d779cu, 0x40c0574eu, 0x40b62b2cu, 0xbfd62c98u, 0xc0e13bc1u, 0xc19ac7b2u,
                        0xc0418624u, 0x41537d1fu, 0x41b4214cu, 0x4090f35eu, 0xc0c5821eu, 0xc1be8a81u,
                        0xc1189cfeu, 0x40d68354u, 0x41800390u, 0x40ce685bu, 0x3f8adec4u, 0xc13395b0u,
                        0xc0875f6du, 0x40194df8u, 0x4004f600u,
                    },
                    Vals = new byte[] { 47, 54, 54, 46, 41, 29, 45, 61, 64, 53, 42, 24, 38, 55, 64, 54, 49, 37, 44, 50, 50 },
                },
                new GoldenVector
                {
                    Bw = 8, Bh = 5, Gw = 4, Gh = 2, Dual = false, Plane = 0, Range = 6, IntQ = 115, Dc = 23, SpanBits = 0x43372243u,
                    Coeffs = new (ushort, short)[] { (2, 1), (2, -1), (0, -2) },
                    IdctBits = new uint[]
                    {
                        0xc040e456u, 0x41553548u, 0xc1005af7u, 0xc01284e2u, 0x4040e456u, 0xc1553548u, 0x41005af7u, 0x401284e2u,
                    },
                    Vals = new byte[] { 43, 59, 38, 44, 49, 33, 54, 48 },
                },
                new GoldenVector
                {
                    Bw = 10, Bh = 8, Gw = 8, Gh = 8, Dual = false, Plane = 0, Range = 4, IntQ = 138, Dc = 8, SpanBits = 0x437cb30eu,
                    Coeffs = new (ushort, short)[]
                    {
                        (7, -7), (5, -2), (0, 6), (11, -4), (8, 5), (5, -6), (11, 6), (3, 8), (2, -5), (1, 8),
                    },
                    IdctBits = new uint[]
                    {
                        0x409ea91cu, 0xc117fdf4u, 0xbe5fbe60u, 0x41473f2cu, 0xc12b0e60u, 0xc0f24303u, 0x41b24f3au, 0xc13b8570u,
                        0xc21686c3u, 0x4205ac10u, 0xc236dc3au, 0x415f5da6u, 0xc1432cd0u, 0x4217b41bu, 0xc1a507f4u, 0x41f6f53au,
                        0x421c9c48u, 0xc08e5638u, 0xc0b92c70u, 0x428f5e84u, 0xc28bd86cu, 0xc00028e0u, 0x4189e5bcu, 0xc237a87bu,
                        0xc23e90cdu, 0x4217ada8u, 0xc1fdb91au, 0xc1da8682u, 0x41e89ef4u, 0x41bf68dau, 0xc1c90b16u, 0x422384a4u,
                        0x428f9971u, 0xc289343eu, 0x42ba239cu, 0xc1fb8fdeu, 0x4204d423u, 0xc2c9b7aeu, 0x42a2c85au, 0xc29d1f9fu,
                        0xc2627a12u, 0x428c788du, 0xc2b06414u, 0x423e6ef5u, 0xc23762c0u, 0x42a0d007u, 0xc265c912u, 0x42476e00u,
                        0x420e0c1cu, 0xc22a2be9u, 0x42416526u, 0xc17f4bf6u, 0x418dbe63u, 0xc2608d48u, 0x425d5417u, 0xc2291867u,
                        0xc130aebcu, 0xc126715eu, 0x41005d27u, 0xc1cdce18u, 0x41dbe685u, 0xc17cfda6u, 0x41b988feu, 0x4088fb98u,
                    },
                    Vals = new byte[]
                    {
                        64, 55, 64, 64, 53, 56, 64, 52, 26, 64, 18, 64, 52, 64, 43, 64,
                        64, 60, 58, 64, 0, 62, 64, 18, 16, 64, 32, 37, 64, 64, 39, 64,
                        64, 0, 64, 33, 64, 0, 64, 0, 7, 64, 0, 64, 18, 64, 7, 64,
                        64, 21, 64, 48, 64, 8, 64, 22, 53, 54, 64, 38, 64, 48, 64, 64,
                    },
                },
            };

            var t = new DctTrace();
            byte[] w = new byte[64];
            foreach (GoldenVector g in goldens)
            {
                GridWeightDct d = CreateDct(g.Bw, g.Bh);
                var coeffs = new DctCoeff[g.Coeffs.Length];
                for (int i = 0; i < coeffs.Length; i++)
                    coeffs[i] = new DctCoeff(g.Coeffs[i].Run, g.Coeffs[i].Coeff);

                var p = new DctPlaneParams
                {
                    GridWidth = g.Gw,
                    GridHeight = g.Gh,
                    DualPlane = g.Dual,
                    PlaneIndex = g.Plane,
                    WeightIseRange = g.Range,
                    SpanLen = DetOps.UInt32BitsToSingle(g.SpanBits),
                };
                var s = new DctSyms(g.Dc, coeffs);
                Array.Clear(w, 0, w.Length);
                t.Reset();
                Assert.Equal(DctError.None, d.DecodeBlockWeightsTraced((float)g.IntQ / 2.0f, in p, in s, w, t));

                int total = (int)(g.Gw * g.Gh);
                uint[] bits = new uint[total];
                for (int i = 0; i < total; i++)
                    bits[i] = unchecked((uint)BitConverter.SingleToInt32Bits(t.Idct[i]));
                Assert.Equal(g.IdctBits, bits);

                int planes = g.Dual ? 2 : 1;
                byte[] vals = new byte[total];
                for (int i = 0; i < total; i++)
                    vals[i] = w[(int)g.Plane + i * planes];
                Assert.Equal(g.Vals, vals);
            }
        }

        [Fact]
        public void IdctAll87GridsMatchesCppScalarAndSimd()
        {
            unchecked
            {
                ulong s = 0x51a7_c0de_1234_5678ul;
                ulong Next()
                {
                    s ^= s << 13;
                    s ^= s >> 7;
                    s ^= s << 17;
                    return s;
                }

                ulong hBits = 0xcbf2_9ce4_8422_2325ul;
                ulong hW = 0xcbf2_9ce4_8422_2325ul;
                uint planes = 0u;

                float[] coeffVals = new float[GridWeightDct.MAX_GRID_WEIGHTS];
                int[] rowOfs = new int[GridWeightDct.MAX_GRID_WEIGHTS];
                int[] colOfs = new int[GridWeightDct.MAX_GRID_WEIGHTS];
                float[] idct = new float[GridWeightDct.MAX_GRID_WEIGHTS];
                byte[] weights = new byte[GridWeightDct.MAX_GRID_WEIGHTS];

                for (uint gh = 2u; gh <= 12u; gh++)
                {
                    for (uint gw = 2u; gw <= 12u; gw++)
                    {
                        uint total = gw * gh;
                        if (total > 64u)
                            continue;

                        int nH = (int)gh;
                        int nW = (int)gw;
                        float[] bh = DctBasis.GetBasis(gh)!;
                        float[] bw = DctBasis.GetBasis(gw)!;

                        for (int t = 0; t < 60; t++)
                        {
                            int nc;
                            if (t == 0) nc = 0;
                            else if (t <= 3) nc = 1;
                            else if (t <= 6) nc = 2;
                            else nc = (int)(Next() % (ulong)(total - 1u)) + 1;

                            Array.Clear(coeffVals, 0, coeffVals.Length);
                            Array.Clear(rowOfs, 0, rowOfs.Length);
                            Array.Clear(colOfs, 0, colOfs.Length);
                            for (int i = 0; i < nc; i++)
                            {
                                uint idx = (uint)(Next() % (ulong)(total - 1u)) + 1u;
                                int iv = (int)(Next() % 2001ul) - 1000;
                                coeffVals[i] = (float)iv * 0.25f;
                                rowOfs[i] = (int)(idx / gw) * nH;
                                colOfs[i] = (int)(idx % gw) * nW;
                            }

                            float meanWeight = (float)(Next() % 65ul);
                            Array.Clear(idct, 0, idct.Length);
                            Array.Clear(weights, 0, weights.Length);

                            GridWeightDct.Idct2dOuterProduct(
                                bh, bw, nH, nW,
                                coeffVals, rowOfs, colOfs, nc,
                                meanWeight, 0, 1,
                                idct, weights);

                            for (int i = 0; i < (int)total; i++)
                            {
                                uint bits = (uint)BitConverter.SingleToInt32Bits(idct[i]);
                                hBits ^= bits & 0xFFu;
                                hBits *= 0x0000_0100_0000_01b3ul;
                                hBits ^= (bits >> 8) & 0xFFu;
                                hBits *= 0x0000_0100_0000_01b3ul;
                                hBits ^= (bits >> 16) & 0xFFu;
                                hBits *= 0x0000_0100_0000_01b3ul;
                                hBits ^= (bits >> 24) & 0xFFu;
                                hBits *= 0x0000_0100_0000_01b3ul;

                                hW ^= weights[i];
                                hW *= 0x0000_0100_0000_01b3ul;
                            }

                            planes++;
                        }
                    }
                }

                Assert.Equal(5220u, planes);
                Assert.Equal(0x4043_4b1e_a1da_4315ul, hBits);
                Assert.Equal(0x8291_c456_95b2_9e1aul, hW);
            }
        }

        [Fact]
        public void NeverPanicsOnRandomInputs()
        {
            var rng = new Rng(42ul);
            var blocks = new GridWeightDct[BlockSizes.Length];
            for (int i = 0; i < BlockSizes.Length; i++)
                blocks[i] = CreateDct(BlockSizes[i].W, BlockSizes[i].H);

            var coeffs = new DctCoeff[80];
            byte[] w = new byte[64];
            for (int iter = 0; iter < 20_000; iter++)
            {
                GridWeightDct d = blocks[rng.Below(14u)];
                int n = (int)rng.Below(80u);
                for (int i = 0; i < n; i++)
                    coeffs[i] = new DctCoeff((ushort)(rng.Below(5u) * rng.Below(3u)), unchecked((short)rng.Next()));

                var p = new DctPlaneParams
                {
                    GridWidth = rng.Below(14u),
                    GridHeight = rng.Below(14u),
                    DualPlane = rng.Below(2u) == 1u,
                    PlaneIndex = rng.Below(3u),
                    WeightIseRange = rng.Below(13u),
                    SpanLen = DetOps.UInt32BitsToSingle(rng.Next()),
                };
                float q = rng.Below(4u) == 0u
                    ? DetOps.UInt32BitsToSingle(rng.Next())
                    : (float)(rng.Below(200u) + 1u) / 2.0f;
                var s = new DctSyms(rng.Next(), coeffs.AsSpan(0, n));
                Array.Clear(w, 0, w.Length);
                if (d.DecodeBlockWeights(q, in p, in s, w) == DctError.None)
                {
                    for (int i = 0; i < 64; i++)
                        Assert.True(w[i] <= 64);
                }
            }
        }

        [Fact]
        public void ErrorsDisplayAndKinds()
        {
            Assert.Contains("run", DctError.RunOverflow.Describe(), StringComparison.Ordinal);
            Assert.Equal(DecodeErrorKind.None, DctError.None.GetKind());
            Assert.Equal(DecodeErrorKind.CorruptData, DctError.RunOverflow.GetKind());
            Assert.Equal(DecodeErrorKind.InvalidArgument, DctError.InvalidBlockSize.GetKind());
            Assert.Equal(DecodeErrorKind.InvalidArgument, DctError.InvalidGridDims.GetKind());
            Assert.Equal(DecodeErrorKind.InvalidArgument, DctError.InvalidPlane.GetKind());
            Assert.Equal(DecodeErrorKind.InvalidArgument, DctError.InvalidWeightRange.GetKind());
            Assert.Equal(DecodeErrorKind.InvalidArgument, DctError.OutputTooSmall.GetKind());
        }

        /// <summary>
        /// Verifies 0-ULP bit-exact f32 IDCT outputs and final weights against EVERY vector in shared
        /// <c>rust/xuastc-dec/tests/golden_idct_cpp.txt</c> (all 87 valid ASTC weight grids + edge cases = 102 records).
        /// Ported 1-to-1 from <c>rust/xuastc-dec/tests/golden_idct.rs</c>.
        /// </summary>
        [Fact]
        public void MatchesCppIdct0UlpAll87Grids()
        {
            string repoRoot = FindRepoRoot();
            string goldenPath = Path.Combine(repoRoot, "rust", "xuastc-dec", "tests", "golden_idct_cpp.txt");
            string[] lines = File.ReadAllLines(goldenPath);

            var grids = new HashSet<(uint Gw, uint Gh)>();
            int totalRecords = 0;
            byte[] weights = new byte[64];
            var trace = new DctTrace();

            for (int lineIdx = 0; lineIdx < lines.Length; lineIdx++)
            {
                string line = lines[lineIdx].Trim();
                if (line.Length == 0 || line[0] == '#')
                    continue;

                string[] cols = line.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries);
                Assert.Equal(15, cols.Length);

                uint bw = uint.Parse(cols[0], CultureInfo.InvariantCulture);
                uint bh = uint.Parse(cols[1], CultureInfo.InvariantCulture);
                uint gw = uint.Parse(cols[2], CultureInfo.InvariantCulture);
                uint gh = uint.Parse(cols[3], CultureInfo.InvariantCulture);
                bool dual = cols[4] == "1";
                uint plane = uint.Parse(cols[5], CultureInfo.InvariantCulture);
                uint wrange = uint.Parse(cols[6], CultureInfo.InvariantCulture);
                uint intQ = uint.Parse(cols[7], CultureInfo.InvariantCulture);
                uint spanBits = uint.Parse(cols[8], NumberStyles.HexNumber, CultureInfo.InvariantCulture);
                uint dcSym = uint.Parse(cols[9], CultureInfo.InvariantCulture);

                DctCoeff[] coeffs;
                if (cols[10] == "-")
                {
                    coeffs = Array.Empty<DctCoeff>();
                }
                else
                {
                    string[] pairs = cols[10].Split(',');
                    coeffs = new DctCoeff[pairs.Length];
                    for (int pi = 0; pi < pairs.Length; pi++)
                    {
                        int colon = pairs[pi].IndexOf(':');
                        Assert.True(colon > 0);
                        ushort run = ushort.Parse(pairs[pi].AsSpan(0, colon), NumberStyles.Integer, CultureInfo.InvariantCulture);
                        short coeff = short.Parse(pairs[pi].AsSpan(colon + 1), NumberStyles.Integer, CultureInfo.InvariantCulture);
                        coeffs[pi] = new DctCoeff(run, coeff);
                    }
                }

                bool wantOk = cols[11] == "1";
                uint wantLevelScaleBits = uint.Parse(cols[12], NumberStyles.HexNumber, CultureInfo.InvariantCulture);

                float q = (float)intQ / 2.0f;
                float spanLen = DetOps.UInt32BitsToSingle(spanBits);
                float? computedLs = GridWeightDct.ComputeLevelScale(q, spanLen, wrange);
                Assert.True(computedLs.HasValue);
                Assert.Equal(
                    wantLevelScaleBits,
                    unchecked((uint)BitConverter.SingleToInt32Bits(computedLs!.Value)));

                GridWeightDct dct = CreateDct(bw, bh);
                var p = new DctPlaneParams
                {
                    GridWidth = gw,
                    GridHeight = gh,
                    DualPlane = dual,
                    PlaneIndex = plane,
                    WeightIseRange = wrange,
                    SpanLen = spanLen,
                };
                var syms = new DctSyms(dcSym, coeffs);
                int stride = dual ? 2 : 1;
                Array.Fill(weights, (byte)0xEE);
                trace.Reset();

                DctError res = dct.DecodeBlockWeightsTraced(q, in p, in syms, weights, trace);
                Assert.Equal(wantOk, res == DctError.None);

                if (wantOk)
                {
                    int n = (int)(gw * gh);
                    byte[] wantVals = HexVec(cols[13]);
                    Assert.Equal(n, wantVals.Length);
                    byte[] idctRaw = HexVec(cols[14]);
                    Assert.Equal(n * 4, idctRaw.Length);

                    Assert.Equal(
                        wantLevelScaleBits,
                        unchecked((uint)BitConverter.SingleToInt32Bits(trace.LevelScale)));

                    for (int i = 0; i < n; i++)
                    {
                        byte gotW = weights[i * stride + (int)plane];
                        Assert.Equal(wantVals[i], gotW);

                        uint wantBits = ((uint)idctRaw[i * 4] << 24)
                            | ((uint)idctRaw[i * 4 + 1] << 16)
                            | ((uint)idctRaw[i * 4 + 2] << 8)
                            | (uint)idctRaw[i * 4 + 3];
                        uint gotBits = unchecked((uint)BitConverter.SingleToInt32Bits(trace.Idct[i]));
                        Assert.True(
                            gotBits == wantBits,
                            FormattableString.Invariant(
                                $"line {lineIdx + 1} ({bw}x{bh} grid {gw}x{gh}): idct[{i}] f32 bits mismatch (got {gotBits:x8}, want {wantBits:x8})"));
                    }

                    if (coeffs.Length > 0)
                        grids.Add((gw, gh));
                }

                totalRecords++;
            }

            Assert.Equal(87, grids.Count);
            Assert.Equal(102, totalRecords);
        }
    }
}
