// Bc7fMode13_02Tests.cs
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
//   rust/bc7f/src/bc7f/mode13_02.rs (#[cfg(test)] mod tests)
// Plus direct coverage for PackMode02Or13RgbAnalytical.

using System;
using System.Collections.Generic;
using BasisUniversal.AstcHelpers;
using BasisUniversal.Bc7f;
using Xunit;

namespace BasisUniversal.Tests
{
    public class Bc7fMode13_02Tests
    {
        /// <summary>Small deterministic xorshift generator matching Rust mode13_02.rs tests.</summary>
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

            public byte NextByte() => unchecked((byte)Next());
        }

        private static readonly uint[] FlagSets =
        {
            0u,
            Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT,
            Bc7Flags.C_PACK_BC7_FLAG_ASTC_COMPATIBLE,
            Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT | Bc7Flags.C_PACK_BC7_FLAG_ASTC_COMPATIBLE,
        };

        /// <summary>Block mean (rounded) and a crude principal axis (the brightest minus the darkest pixel).</summary>
        private static void MeanAxis(ColorRgba[] px, out int[] mean, out float[] axis)
        {
            int t0 = 0, t1 = 0, t2 = 0;
            for (int i = 0; i < 16; i++)
            {
                t0 += px[i].R;
                t1 += px[i].G;
                t2 += px[i].B;
            }
            mean = new[] { (t0 + 8) / 16, (t1 + 8) / 16, (t2 + 8) / 16 };

            static int Luma(ColorRgba p) => (int)p.R + (int)p.G + (int)p.B;

            int lo = 0;
            int hi = 0;
            for (int i = 0; i < 16; i++)
            {
                if (Luma(px[i]) < Luma(px[lo]))
                    lo = i;
                if (Luma(px[i]) > Luma(px[hi]))
                    hi = i;
            }

            axis = new[]
            {
                (float)px[hi].R - (float)px[lo].R,
                (float)px[hi].G - (float)px[lo].G,
                (float)px[hi].B - (float)px[lo].B,
            };
        }

        private static uint ModeOf(in Bc7Block block)
        {
            byte b0 = block[0];
            return b0 == 0 ? 8u : (uint)DetOps.Ctz32(b0);
        }

        /// <summary>The partition id of a mode 0-3 block.</summary>
        private static uint PartOf(in Bc7Block block)
        {
            uint v = (uint)block[0] | ((uint)block[1] << 8);
            return ModeOf(in block) switch
            {
                0u => (v >> 1) & 15u,
                1u => (v >> 2) & 63u,
                2u => (v >> 3) & 63u,
                _ => (v >> 4) & 63u,
            };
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

            v.Add(MakeSolid(0, 0, 0, 255));
            v.Add(MakeSolid(255, 255, 255, 255));
            v.Add(MakeSolid(17, 200, 99, 255));

            var alt = new ColorRgba[16];
            for (int i = 0; i < 16; i++)
                alt[i] = (i & 1) != 0 ? new ColorRgba(255, 255, 255, 255) : new ColorRgba(0, 0, 0, 255);
            v.Add(alt);

            var tri = new ColorRgba[16];
            for (int i = 0; i < 16; i++)
            {
                tri[i] = (i % 3) switch
                {
                    0 => new ColorRgba(255, 0, 0, 255),
                    1 => new ColorRgba(0, 255, 0, 255),
                    _ => new ColorRgba(0, 0, 255, 255),
                };
            }
            v.Add(tri);

            var grad = new ColorRgba[16];
            for (int i = 0; i < 16; i++)
                grad[i] = new ColorRgba((byte)(i * 17), (byte)(255 - i * 17), (byte)(i * 5), 255);
            v.Add(grad);

            var rng = new Rng(0x1234_5678_9abc_def1ul);
            for (int k = 0; k < 400; k++)
            {
                var px = new ColorRgba[16];
                for (int i = 0; i < 16; i++)
                {
                    ColorRgba c = new ColorRgba(rng.NextByte(), rng.NextByte(), rng.NextByte(), 255);
                    if (k % 4 == 1)
                    {
                        uint idx = rng.Next() % 3u;
                        c = new ColorRgba((byte)(idx * 120u), (byte)(255u - idx * 100u), (byte)(idx * 40u), 255);
                    }
                    if (k % 4 == 2)
                    {
                        c = new ColorRgba(
                            (rng.Next() & 1u) != 0u ? (byte)255 : (byte)0,
                            (rng.Next() & 1u) != 0u ? (byte)255 : (byte)0,
                            (rng.Next() & 1u) != 0u ? (byte)255 : (byte)0,
                            255);
                    }
                    px[i] = c;
                }
                v.Add(px);
            }

            return v;
        }

        private static void CheckPacked(in Bc7Block block, ColorRgba[] px, uint mode0, uint mode1, uint sse, uint flags)
        {
            Span<ColorRgba> dec = stackalloc ColorRgba[16];
            Assert.True(Bc7u.UnpackBc7(in block, dec));
            uint mode = ModeOf(in block);
            Assert.True(mode == mode0 || mode == mode1, $"unexpected mode {mode}");
            for (int i = 0; i < 16; i++)
                Assert.Equal((byte)255, dec[i].A);
            Assert.Equal(sse, Bc7fCommon.CalcSse(in block, px));
            if ((flags & Bc7Flags.C_PACK_BC7_FLAG_ASTC_COMPATIBLE) != 0u)
            {
                byte part = (byte)PartOf(in block);
                if (mode == 1u || mode == 3u)
                {
                    Assert.True(
                        Bc7Tables.G_ASTC_BC7_COMMON_PARTITIONS2_BC7.IndexOf(part) >= 0,
                        $"part2 {part}");
                }
                else
                {
                    Assert.True(
                        Bc7Tables.G_ASTC_BC7_COMMON_PARTITIONS3_BC7.IndexOf(part) >= 0,
                        $"part3 {part}");
                }
            }
        }

        [Fact]
        public void PartitionsHaveNonemptySubsets()
        {
            for (int p = 0; p < 64; p++)
            {
                int[] c2 = new int[2];
                int[] c3 = new int[3];
                for (int i = 0; i < 16; i++)
                {
                    c2[Bc7Tables.G_BC7_PARTITION2[p * 16 + i]]++;
                    c3[Bc7Tables.G_BC7_PARTITION3[p * 16 + i]]++;
                }
                Assert.True(c2[0] > 0 && c2[1] > 0, $"pattern2 {p}");
                Assert.True(c3[0] > 0 && c3[1] > 0 && c3[2] > 0, $"pattern3 {p}");
            }
        }

        [Fact]
        public void Dist3AndPop16()
        {
            Assert.Equal(0, Bc7fMode13_02.Dist3(0, 0, 0, 0, 0, 0));
            Assert.Equal(3 * 255 * 255, Bc7fMode13_02.Dist3(0, 0, 0, 255, 255, 255));
            Assert.Equal(9 + 16, Bc7fMode13_02.Dist3(10, 20, 30, 7, 24, 30));
            Assert.Equal(0, Bc7fMode13_02.Pop16(0u));
            Assert.Equal(16, Bc7fMode13_02.Pop16(0xFFFFu));
            Assert.Equal(0, Bc7fMode13_02.Pop16(0xFFFF_0000u));
            Assert.Equal(2, Bc7fMode13_02.Pop16(0x8001_0101u));
        }

        [Fact]
        public void Pick3SubsetExactPatterns()
        {
            uint[] flagChoices = { 0u, Bc7Flags.C_PACK_BC7_FLAG_ASTC_COMPATIBLE };
            byte[][] perms =
            {
                new byte[] { 0, 1, 2 },
                new byte[] { 2, 0, 1 },
                new byte[] { 1, 2, 0 },
            };

            Span<byte> desired = stackalloc byte[16];

            foreach (uint flags in flagChoices)
            {
                var cands = new List<int>();
                if (flags == 0u)
                {
                    for (int p = 0; p < 64; p++)
                        cands.Add(p);
                }
                else
                {
                    foreach (byte p in Bc7Tables.G_ASTC_BC7_COMMON_PARTITIONS3_BC7)
                        cands.Add(p);
                }

                foreach (int p in cands)
                {
                    foreach (byte[] perm in perms)
                    {
                        for (int i = 0; i < 16; i++)
                            desired[i] = perm[Bc7Tables.G_BC7_PARTITION3[p * 16 + i]];

                        int best = Bc7fMode13_02.Pick3SubsetPatIndex(desired, out uint first16, flags);
                        Assert.True(first16 <= 15u);
                        Assert.Contains(best, cands);

                        int bestBase = best * 16;
                        for (int i = 0; i < 16; i++)
                        {
                            for (int j = 0; j < 16; j++)
                            {
                                Assert.Equal(
                                    desired[i] == desired[j],
                                    Bc7Tables.G_BC7_PARTITION3[bestBase + i] == Bc7Tables.G_BC7_PARTITION3[bestBase + j]);
                            }
                        }

                        Assert.True(best <= p, $"first perfect match wins: p={p} best={best}");
                    }
                }
            }
        }

        [Fact]
        public void Pick3SubsetNoPanicBadValues()
        {
            // Caller-error inputs: Debug builds Debug.Assert on them (like the C++/Rust Debug asserts), so this runs in Release only.
#if DEBUG
            return;
#else
            Span<byte> d = stackalloc byte[16];
            d.Fill(7);
            _ = Bc7fMode13_02.Pick3SubsetPatIndex(d, out _, 0u);
#endif
        }

        [Fact]
        public void Determine3SubsetsOutputs()
        {
            Span<byte> output = stackalloc byte[16];
            Span<int> counts = stackalloc int[3];

            foreach (ColorRgba[] px in TestBlocks())
            {
                MeanAxis(px, out int[] m, out float[] a);
                output.Fill(9);
                if (Bc7fMode13_02.Determine3Subsets(output, px, a[0], a[1], a[2], m[0], m[1], m[2]))
                {
                    counts.Clear();
                    for (int i = 0; i < 16; i++)
                    {
                        Assert.True(output[i] <= 2);
                        counts[output[i]]++;
                    }
                    // The lo-luma pixel always lands in subset 0 (dist0 = 0); subset 1 may be empty.
                    Assert.True(counts[0] > 0);
                }
                else
                {
                    for (int i = 0; i < 16; i++)
                        Assert.Equal((byte)9, output[i]);
                }
            }

            // Solid: no split.
            var solid = new ColorRgba[16];
            Array.Fill(solid, new ColorRgba(40, 50, 60, 255));
            output.Clear();
            Assert.False(Bc7fMode13_02.Determine3Subsets(output, solid, 1.0f, 1.0f, 1.0f, 40, 50, 60));
        }

        [Fact]
        public void PackMode1Or3Invariants()
        {
            var rng = new Rng(77ul);
            var sentinelBlock = new Bc7Block(0xAAAA_AAAA_AAAA_AAAAul, 0xAAAA_AAAA_AAAA_AAAAul);

            foreach (ColorRgba[] px in TestBlocks())
            {
                MeanAxis(px, out int[] m, out float[] a);
                foreach (uint flags in FlagSets)
                {
                    for (int axisKind = 0; axisKind < 2; axisKind++)
                    {
                        if (axisKind == 1)
                        {
                            a = new[]
                            {
                                (float)rng.Next() / 4e9f - 0.5f,
                                (float)rng.Next() / 4e9f - 0.5f,
                                (float)rng.Next() / 4e9f - 0.5f,
                            };
                        }

                        Bc7Block block = default;
                        uint sse = uint.MaxValue;
                        bool ok = Bc7fMode13_02.PackMode1Or3Rgb(
                            ref block, px, a[0], a[1], a[2], m[0], m[1], m[2],
                            float.MaxValue, flags, out float est, ref sse);
                        Assert.True(ok);
                        Assert.True(est >= 0.0f);
                        CheckPacked(in block, px, 1u, 3u, sse, flags);

                        // Without the optional outputs: identical block.
                        Bc7Block block2 = default;
                        Assert.True(Bc7fMode13_02.PackMode1Or3Rgb(
                            ref block2, px, a[0], a[1], a[2], m[0], m[1], m[2],
                            float.MaxValue, flags));
                        Assert.Equal(block, block2);

                        // Bail-out: block untouched, estimate still reported.
                        Bc7Block block3 = sentinelBlock;
                        Assert.False(Bc7fMode13_02.PackMode1Or3Rgb(
                            ref block3, px, a[0], a[1], a[2], m[0], m[1], m[2],
                            est, flags, out float est3));
                        Assert.Equal(sentinelBlock, block3);
                        Assert.Equal(DetOps.SingleToUInt32Bits(est), DetOps.SingleToUInt32Bits(est3));
                    }
                }
            }
        }

        [Fact]
        public void PackMode0Or2Invariants()
        {
            int packed = 0;
            var sentinel55 = new Bc7Block(0x5555_5555_5555_5555ul, 0x5555_5555_5555_5555ul);
            var sentinelAA = new Bc7Block(0xAAAA_AAAA_AAAA_AAAAul, 0xAAAA_AAAA_AAAA_AAAAul);

            foreach (ColorRgba[] px in TestBlocks())
            {
                MeanAxis(px, out int[] m, out float[] a);
                foreach (uint flags in FlagSets)
                {
                    Bc7Block block = sentinel55;
                    uint sse = uint.MaxValue;
                    bool ok = Bc7fMode13_02.PackMode0Or2Rgb(
                        ref block, px, a[0], a[1], a[2], m[0], m[1], m[2],
                        float.MaxValue, flags, out float est, ref sse);
                    if (!ok)
                    {
                        Assert.Equal(DetOps.SingleToUInt32Bits(1e9f), DetOps.SingleToUInt32Bits(est));
                        Assert.Equal(sentinel55, block);
                        Assert.Equal(uint.MaxValue, sse);
                        continue;
                    }

                    packed++;
                    Assert.True(est >= 0.0f);
                    CheckPacked(in block, px, 0u, 2u, sse, flags);

                    Bc7Block block2 = default;
                    Assert.True(Bc7fMode13_02.PackMode0Or2Rgb(
                        ref block2, px, a[0], a[1], a[2], m[0], m[1], m[2],
                        float.MaxValue, flags));
                    Assert.Equal(block, block2);

                    Bc7Block block3 = sentinelAA;
                    Assert.False(Bc7fMode13_02.PackMode0Or2Rgb(
                        ref block3, px, a[0], a[1], a[2], m[0], m[1], m[2],
                        est, flags, out float est3));
                    Assert.Equal(sentinelAA, block3);
                    Assert.Equal(DetOps.SingleToUInt32Bits(est), DetOps.SingleToUInt32Bits(est3));
                }
            }

            Assert.True(packed > 1000, $"packed={packed}");
        }

        [Fact]
        public void PackMode02Or13RgbAnalyticalMatchesSeparateCalls()
        {
            int succeeded = 0;
            foreach (ColorRgba[] px in TestBlocks())
            {
                MeanAxis(px, out int[] m, out float[] a);
                foreach (uint flags in FlagSets)
                {
                    Bc7Block combined = new Bc7Block(0x1111_2222_3333_4444ul, 0x5555_6666_7777_8888ul);
                    bool ok = Bc7fMode13_02.PackMode02Or13RgbAnalytical(
                        ref combined, px, a[0], a[1], a[2], m[0], m[1], m[2], float.MaxValue, flags);

                    Bc7Block m02Block = default;
                    bool ok02 = Bc7fMode13_02.PackMode0Or2Rgb(
                        ref m02Block, px, a[0], a[1], a[2], m[0], m[1], m[2], float.MaxValue, flags, out float est02);

                    Assert.Equal(ok02, ok);
                    if (!ok)
                        continue;

                    succeeded++;
                    Bc7Block m13Block = m02Block;
                    _ = Bc7fMode13_02.PackMode1Or3Rgb(
                        ref m13Block, px, a[0], a[1], a[2], m[0], m[1], m[2], est02, flags);
                    Assert.Equal(m13Block, combined);
                }
            }

            Assert.True(succeeded > 1000, $"succeeded={succeeded}");
        }

        [Fact]
        public void NoPanicExtremeArgs()
        {
            // Degenerate axes and caller-error means must not throw (the packed blocks stay valid).
            List<ColorRgba[]> pxSets = TestBlocks();
            float[][] axes =
            {
                new[] { 0.0f, 0.0f, 0.0f },
                new[] { float.NaN, 1.0f, 0.0f },
                new[] { float.PositiveInfinity, float.NegativeInfinity, 1.0f },
                new[] { 1e30f, -1e30f, 1e-30f },
            };
            int[][] means =
            {
                new[] { 0, 0, 0 },
                new[] { 255, 255, 255 },
                new[] { int.MaxValue, int.MinValue, 0 },
                new[] { -1000, 5000, 128 },
            };
            uint[] flagVals = { 0u, uint.MaxValue };

            int limit = Math.Min(40, pxSets.Count);
            for (int k = 0; k < limit; k++)
            {
                ColorRgba[] px = pxSets[k];
                foreach (float[] a in axes)
                {
                    foreach (int[] m in means)
                    {
                        foreach (uint flags in flagVals)
                        {
                            Bc7Block block = default;
                            uint sse = 0u;
                            if (Bc7fMode13_02.PackMode1Or3Rgb(
                                ref block, px, a[0], a[1], a[2], m[0], m[1], m[2],
                                float.MaxValue, flags, ref sse))
                            {
                                CheckPacked(in block, px, 1u, 3u, sse, flags);
                            }

                            if (Bc7fMode13_02.PackMode0Or2Rgb(
                                ref block, px, a[0], a[1], a[2], m[0], m[1], m[2],
                                float.MaxValue, flags, ref sse))
                            {
                                CheckPacked(in block, px, 0u, 2u, sse, flags);
                            }
                        }
                    }
                }
            }
        }
    }
}
