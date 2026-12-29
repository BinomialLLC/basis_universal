// Bc7fMode45_7Tests.cs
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
//   rust/bc7f/src/bc7f/mode45_7.rs (#[cfg(test)] mod tests)

using System;
using System.Collections.Generic;
using BasisUniversal.Bc7f;
using Xunit;

namespace BasisUniversal.Tests
{
    public class Bc7fMode45_7Tests
    {
        /// <summary>xorshift32: deterministic test pixels matching Rust mode45_7.rs tests.</summary>
        private struct Rng
        {
            private uint _state;

            public Rng(uint seed) => _state = seed;

            public uint Next()
            {
                unchecked
                {
                    uint x = _state;
                    x ^= x << 13;
                    x ^= x >> 17;
                    x ^= x << 5;
                    _state = x;
                    return x;
                }
            }

            public byte Byte() => unchecked((byte)(Next() >> 24));
        }

        private static readonly uint[] AllFlags =
        {
            0u,
            Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT,
            Bc7Flags.C_PACK_BC7_FLAG_ASTC_COMPATIBLE,
            Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT | Bc7Flags.C_PACK_BC7_FLAG_ASTC_COMPATIBLE,
        };

        /// <summary>A mix of extreme, solid, two-colour, gradient and random blocks.</summary>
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
            v.Add(MakeSolid(255, 0, 255, 0));
            v.Add(MakeSolid(17, 200, 3, 129));

            var checker = new ColorRgba[16];
            for (int i = 0; i < 16; i++)
            {
                checker[i] = ((i ^ (i >> 2)) & 1) != 0
                    ? new ColorRgba(255, 255, 255, 255)
                    : new ColorRgba(0, 0, 0, 0);
            }
            v.Add(checker);

            var alt = new ColorRgba[16];
            for (int i = 0; i < 16; i++)
            {
                alt[i] = (i & 1) != 0
                    ? new ColorRgba(0, 255, 0, 255)
                    : new ColorRgba(255, 0, 255, 0);
            }
            v.Add(alt);

            var grad = new ColorRgba[16];
            unchecked
            {
                for (int i = 0; i < 16; i++)
                {
                    byte x = (byte)(i * 17);
                    grad[i] = new ColorRgba(x, (byte)(255 - x), (byte)(x / 2), (byte)(255 - x / 3));
                }
            }
            v.Add(grad);

            var rng = new Rng(0x1234_5678u);
            unchecked
            {
                for (int n = 0; n < 400; n++)
                {
                    var b = new ColorRgba[16];
                    for (int p = 0; p < 16; p++)
                    {
                        byte[] ch = new byte[4];
                        for (int c = 0; c < 4; c++)
                        {
                            ch[c] = (n % 4) switch
                            {
                                0 => rng.Byte(),
                                1 => (rng.Next() & 1u) != 0u ? (byte)255 : (byte)0,
                                2 => (byte)(120 + (rng.Byte() & 15)),
                                _ => (byte)(rng.Byte() | 0xF0),
                            };
                        }
                        b[p] = new ColorRgba(ch[0], ch[1], ch[2], ch[3]);
                    }
                    v.Add(b);
                }
            }

            return v;
        }

        /// <summary>Independent SSE recomputation through the decoder.</summary>
        private static uint SseOf(in Bc7Block block, ReadOnlySpan<ColorRgba> pixels)
        {
            Span<ColorRgba> d = stackalloc ColorRgba[16];
            Assert.True(Bc7u.UnpackBc7(in block, d));
            unchecked
            {
                uint sse = 0u;
                for (int i = 0; i < 16; i++)
                {
                    int er = (int)pixels[i].R - (int)d[i].R;
                    int eg = (int)pixels[i].G - (int)d[i].G;
                    int eb = (int)pixels[i].B - (int)d[i].B;
                    int ea = (int)pixels[i].A - (int)d[i].A;
                    sse += (uint)(er * er + eg * eg + eb * eb + ea * ea);
                }
                return sse;
            }
        }

        private static Bc7Block FilledBlock(byte fill)
        {
            Span<byte> bytes = stackalloc byte[16];
            bytes.Fill(fill);
            return Bc7Block.FromBytes(bytes);
        }

        private static (float[] Axis, int[] Mean) AxisAndMeans(ReadOnlySpan<ColorRgba> pixels, ref Rng rng)
        {
            int t0 = 0, t1 = 0, t2 = 0, t3 = 0;
            for (int i = 0; i < 16; i++)
            {
                t0 += pixels[i].R;
                t1 += pixels[i].G;
                t2 += pixels[i].B;
                t3 += pixels[i].A;
            }
            int[] mean = { (t0 + 8) >> 4, (t1 + 8) >> 4, (t2 + 8) >> 4, (t3 + 8) >> 4 };
            float[] axis = (rng.Next() % 4u) switch
            {
                0u => new[] { 1.0f, 1.0f, 1.0f, 1.0f },
                1u => new[]
                {
                    ((float)rng.Byte() - 128.0f) / 64.0f,
                    ((float)rng.Byte() - 128.0f) / 64.0f,
                    ((float)rng.Byte() - 128.0f) / 64.0f,
                    ((float)rng.Byte() - 128.0f) / 64.0f,
                },
                2u => new[] { 0.0f, 0.0f, 0.0f, 0.0f },
                _ => new[] { float.NaN, float.PositiveInfinity, -1.0e30f, 0.5f },
            };
            return (axis, mean);
        }

        [Fact]
        public void Mode4Or5Invariants()
        {
            Bc7Block sentinelA5 = FilledBlock(0xA5);
            Bc7Block sentinel5A = FilledBlock(0x5A);
            Bc7Block sentinel3C = FilledBlock(0x3C);

            foreach (ColorRgba[] pixels in TestBlocks())
            {
                for (uint dp = 0u; dp < 4u; dp++)
                {
                    foreach (uint flags in AllFlags)
                    {
                        Bc7Block blk = sentinelA5;
                        uint actual = uint.MaxValue;
                        Assert.True(Bc7fMode45_7.PackMode4Or5(
                            ref blk, pixels, dp, float.MaxValue, flags, out float est, ref actual));
                        int mode = Bc7u.DetermineBc7Mode(in blk);
                        Assert.True(mode == 4 || mode == 5, $"mode {mode}");
                        Assert.Equal((int)((dp + 1u) & 3u), Bc7u.DetermineBc7Mode4Or5Rotation(in blk));
                        Assert.True(est >= 0.0f && float.IsFinite(est));
                        Assert.Equal(SseOf(in blk, pixels), actual);
                        Assert.Equal(Bc7fCommon.CalcSse(in blk, pixels), actual);

                        // Without `actualSse`, least-squares endpoints are adopted unconditionally, so tracking
                        // `actualSse` (which keeps the better of pre/post LS endpoints) always produces SSE <= blk2.
                        Bc7Block blk2 = sentinel5A;
                        Assert.True(Bc7fMode45_7.PackMode4Or5(ref blk2, pixels, dp, float.MaxValue, flags));
                        Assert.Equal(mode, Bc7u.DetermineBc7Mode(in blk2));
                        Assert.Equal((int)((dp + 1u) & 3u), Bc7u.DetermineBc7Mode4Or5Rotation(in blk2));
                        Assert.True(actual <= SseOf(in blk2, pixels));

                        // A bail-out leaves the block and actualSse untouched but still reports the estimate.
                        Bc7Block blk3 = sentinel3C;
                        uint actual3 = 77u;
                        Assert.False(Bc7fMode45_7.PackMode4Or5(
                            ref blk3, pixels, dp, est, flags, out float est3, ref actual3));
                        Assert.Equal(sentinel3C, blk3);
                        Assert.Equal(77u, actual3);
                        Assert.Equal(BitConverter.SingleToInt32Bits(est), BitConverter.SingleToInt32Bits(est3));
                    }
                }
            }
        }

        [Fact]
        public void Mode4Or5SolidBlocksAreNearExact()
        {
            // A solid block has zero spans: mode 5 (8-bit alpha) wins and the SSE stays small.
            byte[] vals = { 0, 1, 127, 128, 254, 255 };
            foreach (byte v in vals)
            {
                var pixels = new ColorRgba[16];
                Array.Fill(pixels, new ColorRgba(v, (byte)(255 - v), (byte)(v / 2), v));
                Bc7Block blk = default;
                uint actual = 0u;
                Assert.True(Bc7fMode45_7.PackMode4Or5(ref blk, pixels, 3u, float.MaxValue, 0u, ref actual));
                Assert.Equal(5, Bc7u.DetermineBc7Mode(in blk));
                Assert.True(actual <= 16u * 3u, $"solid {v}: sse {actual}");
            }
        }

        [Fact]
        public void Mode7Invariants()
        {
            var common = new HashSet<uint>();
            foreach (byte p in Bc7Tables.G_ASTC_BC7_COMMON_PARTITIONS2_BC7)
                common.Add(p);

            Bc7Block sentinelA5 = FilledBlock(0xA5);
            Bc7Block sentinel5A = FilledBlock(0x5A);
            Bc7Block sentinel3C = FilledBlock(0x3C);

            var rng = new Rng(0xC0FF_EE11u);
            foreach (ColorRgba[] pixels in TestBlocks())
            {
                (float[] x, int[] m) = AxisAndMeans(pixels, ref rng);
                foreach (uint flags in AllFlags)
                {
                    Bc7Block blk = sentinelA5;
                    uint actual = uint.MaxValue;
                    bool ok = Bc7fMode45_7.PackMode7Rgba(
                        ref blk,
                        pixels,
                        x[0], x[1], x[2], x[3],
                        m[0], m[1], m[2], m[3],
                        float.MaxValue,
                        flags,
                        out float est,
                        ref actual);
                    Assert.True(ok);
                    Assert.Equal(7, Bc7u.DetermineBc7Mode(in blk));
                    Assert.True(est >= 0.0f && float.IsFinite(est));
                    Assert.Equal(SseOf(in blk, pixels), actual);
                    Assert.Equal(Bc7fCommon.CalcSse(in blk, pixels), actual);
                    uint part = (uint)(blk[1] & 0x3F);
                    if ((flags & Bc7Flags.C_PACK_BC7_FLAG_ASTC_COMPATIBLE) != 0u)
                    {
                        Assert.True(common.Contains(part), $"partition {part} not ASTC-common");
                    }

                    // Without the out params: the same block.
                    Bc7Block blk2 = sentinel5A;
                    bool ok2 = Bc7fMode45_7.PackMode7Rgba(
                        ref blk2,
                        pixels,
                        x[0], x[1], x[2], x[3],
                        m[0], m[1], m[2], m[3],
                        float.MaxValue,
                        flags);
                    Assert.True(ok2);
                    Assert.Equal(blk, blk2);

                    // A bail-out leaves the block and actualSse untouched but still reports the estimate.
                    Bc7Block blk3 = sentinel3C;
                    uint actual3 = 77u;
                    bool ok3 = Bc7fMode45_7.PackMode7Rgba(
                        ref blk3,
                        pixels,
                        x[0], x[1], x[2], x[3],
                        m[0], m[1], m[2], m[3],
                        est,
                        flags,
                        out float est3,
                        ref actual3);
                    Assert.False(ok3);
                    Assert.Equal(sentinel3C, blk3);
                    Assert.Equal(77u, actual3);
                    Assert.Equal(BitConverter.SingleToInt32Bits(est), BitConverter.SingleToInt32Bits(est3));
                }
            }
        }

        [Fact]
        public void Mode7ExtremeArgsNoPanic()
        {
            var rng = new Rng(7u);
            var blocks = TestBlocks();
            int count = Math.Min(40, blocks.Count);
            (int M, float X)[] extremes =
            {
                (int.MinValue, 1.0f),
                (int.MaxValue, -1.0f),
                (0, float.NaN),
                (255, float.NegativeInfinity),
            };

            for (int bi = 0; bi < count; bi++)
            {
                ColorRgba[] pixels = blocks[bi];
                foreach (var (m, x) in extremes)
                {
                    foreach (uint flags in AllFlags)
                    {
                        Bc7Block blk = default;
                        uint actual = 0u;
                        float xa = (float)rng.Byte() - 128.0f;
                        bool ok = Bc7fMode45_7.PackMode7Rgba(
                            ref blk,
                            pixels,
                            x, -x, x, xa,
                            m, m, m, m,
                            float.MaxValue,
                            flags,
                            ref actual);
                        Assert.True(ok);
                        Assert.Equal(7, Bc7u.DetermineBc7Mode(in blk));
                        Assert.Equal(SseOf(in blk, pixels), actual);
                    }
                }
            }
        }

        [Fact]
        public void Mode4Or5SplitEstimateAndFinishMatchPack()
        {
            var blocks = TestBlocks();
            int count = Math.Min(32, blocks.Count);
            Span<ColorRgba> swizBuf = stackalloc ColorRgba[16];

            for (int bi = 0; bi < count; bi++)
            {
                ColorRgba[] pixels = blocks[bi];
                for (uint dp = 0u; dp < 4u; dp++)
                {
                    var st = new Mode45EstState(swizBuf);
                    Assert.True(Bc7fMode45_7.EstimateMode4Or5(ref st, pixels, dp, float.MaxValue, 0u, out float estSplit));
                    Bc7fMode45_7.FinishPackMode4Or5(out Bc7Block blkSplit, pixels, in st, out uint actualSplit);

                    Bc7Block blkPack = default;
                    uint actualPack = 0u;
                    Assert.True(Bc7fMode45_7.PackMode4Or5(
                        ref blkPack, pixels, dp, float.MaxValue, 0u, out float estPack, ref actualPack));

                    Assert.Equal(BitConverter.SingleToInt32Bits(estPack), BitConverter.SingleToInt32Bits(estSplit));
                    Assert.Equal(actualPack, actualSplit);
                    Assert.Equal(blkPack, blkSplit);

                    // Also verify default (empty-buffer) Mode45EstState auto-alloc fallback + non-SSE finish.
                    Mode45EstState stDefault = default;
                    Assert.True(Bc7fMode45_7.EstimateMode4Or5(ref stDefault, pixels, dp, float.MaxValue, 0u));
                    Bc7fMode45_7.FinishPackMode4Or5(out Bc7Block blkNoSse, pixels, in stDefault);

                    Bc7Block blkPackNoSse = default;
                    Assert.True(Bc7fMode45_7.PackMode4Or5(ref blkPackNoSse, pixels, dp, float.MaxValue, 0u, out float estPackNoSse));
                    Assert.Equal(BitConverter.SingleToInt32Bits(estPack), BitConverter.SingleToInt32Bits(estPackNoSse));
                    Assert.Equal(blkPackNoSse, blkNoSse);
                }
            }
        }
    }
}
