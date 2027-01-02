// DeblockTests.cs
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

// Unit tests ported 1-to-1 from rust/xuastc-dec/src/xuastc/deblock_tests.rs,
// plus C#-specific tests for DeblockParams, ParallelFor hook, and overlapping src/dst safety.

using System;
using System.Collections.Generic;
using System.Linq;
using System.Threading;
using BasisUniversal.XuastcDec;
using BasisUniversal.XuastcDec.Xuastc;
using Xunit;

namespace BasisUniversal.Tests
{
    public class DeblockTests
    {
        private static readonly (uint W, uint H)[] AstcSizes =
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

        private static readonly (uint W, uint H)[] ExtraSizes =
        {
            (3u, 3u),
            (3u, 7u),
            (13u, 5u),
            (16u, 16u),
        };

        private struct Rng
        {
            private ulong _state;

            public Rng(ulong seed) => _state = seed;

            public ulong Next()
            {
                unchecked
                {
                    _state += 0x9E37_79B9_7F4A_7C15ul;
                    ulong z = _state;
                    z = (z ^ (z >> 30)) * 0xBF58_476D_1CE4_E5B9ul;
                    z = (z ^ (z >> 27)) * 0x94D0_49BB_1331_11EBul;
                    return z ^ (z >> 31);
                }
            }

            public uint Below(uint n) => (uint)(Next() % (ulong)n);

            public byte[] Image(uint w, uint h, uint pattern)
            {
                int n = (int)(w * h * 4u);
                ulong solidVal = Next();
                byte[] solid =
                {
                    (byte)(solidVal & 0xFF),
                    (byte)((solidVal >> 8) & 0xFF),
                    (byte)((solidVal >> 16) & 0xFF),
                    (byte)((solidVal >> 24) & 0xFF),
                };
                byte[] img = new byte[n];
                for (int i = 0; i < n; i++)
                {
                    byte b = unchecked((byte)Next());
                    img[i] = pattern switch
                    {
                        0u => b,
                        1u => (b & 1) != 0 ? (byte)255 : (byte)0,
                        2u => solid[i & 3],
                        _ => (b & 0x80) != 0 ? (byte)(0xF8 | (b & 7)) : (byte)(b & 7),
                    };
                }
                return img;
            }
        }

        private static DeblockGeometry CreateGeometry(uint w, uint h, uint fbw, uint fbh)
        {
            Assert.Equal(DeblockError.None, DeblockGeometry.TryCreate(w, h, fbw, fbh, out DeblockGeometry g));
            return g;
        }

        private static byte[] FilterSerial(in DeblockGeometry g, byte[] src)
        {
            byte[] dst = new byte[(int)g.ImageBytes];
            Assert.Equal(DeblockError.None, Deblock.XuastcDeblockFilterInto(in g, src, dst));
            return dst;
        }

        private static byte[] FilterBanded(in DeblockGeometry g, byte[] src, uint threads, uint rows)
        {
            byte[] dst = new byte[(int)g.ImageBytes];
            Assert.Equal(DeblockError.None, Deblock.XuastcDeblockFilterBandedInto(in g, src, dst, threads, rows));
            return dst;
        }

        private static byte[] FilterParallel(in DeblockGeometry g, byte[] src, uint totalThreads)
        {
            byte[] dst = new byte[(int)g.ImageBytes];
            Assert.Equal(DeblockError.None, Deblock.XuastcDeblockFilterParallelInto(in g, src, dst, totalThreads));
            return dst;
        }

        /// <summary>
        /// Direct transliteration of C++ <c>deblock_block_region_interior</c> + <c>xuastc_deblock_filter</c>
        /// (basisu_transcoder.cpp), including float corner formula and <c>set_clipped</c>.
        /// </summary>
        private static byte[] Reference(byte[] src, uint w, uint h, uint fbw, uint fbh)
        {
            long wi = w;
            long hi = h;
            byte[] dst = new byte[src.Length];

            (uint R, uint G, uint B, uint A) Get(long x, long y)
            {
                x = Math.Clamp(x, 0L, wi - 1L);
                y = Math.Clamp(y, 0L, hi - 1L);
                int idx = (int)((y * wi + x) * 4L);
                return (src[idx], src[idx + 1], src[idx + 2], src[idx + 3]);
            }

            void Set(long x, long y, byte r, byte g, byte b, byte a)
            {
                if (x < 0L || y < 0L || x >= wi || y >= hi)
                    return;
                int idx = (int)((y * wi + x) * 4L);
                dst[idx] = r;
                dst[idx + 1] = g;
                dst[idx + 2] = b;
                dst[idx + 3] = a;
            }

            long fbwi = fbw;
            long fbhi = fbh;
            long nbx = (wi + fbwi - 1L) / fbwi;
            long nby = (hi + fbhi - 1L) / fbhi;

            for (long tby = 0L; tby < nby; tby++)
            {
                for (long tbx = 0L; tbx < nbx; tbx++)
                {
                    long bx = tbx * fbwi;
                    long by = tby * fbhi;
                    long xl = bx;
                    long xr = bx + fbwi - 1L;
                    long yt = by;
                    long yb = by + fbhi - 1L;

                    foreach ((long sx, long sy) in new[] { (xl, yt), (xr, yt), (xl, yb), (xr, yb) })
                    {
                        var l = Get(sx - 1L, sy);
                        var c = Get(sx, sy);
                        var r = Get(sx + 1L, sy);
                        var u = Get(sx, sy - 1L);
                        var d = Get(sx, sy + 1L);

                        static byte CppCorner(uint sum)
                        {
                            int v = (int)((float)sum * (1.0f / 6.0f) + 0.5f);
                            return (byte)(v < 255 ? v : 255);
                        }

                        Set(
                            sx, sy,
                            CppCorner(l.R + 2u * c.R + r.R + u.R + d.R),
                            CppCorner(l.G + 2u * c.G + r.G + u.G + d.G),
                            CppCorner(l.B + 2u * c.B + r.B + u.B + d.B),
                            CppCorner(l.A + 2u * c.A + r.A + u.A + d.A));
                    }

                    for (long sy = yt; sy <= yb; sy += fbhi - 1L)
                    {
                        for (long t = 1L; t < fbwi - 1L; t++)
                        {
                            long sx = bx + t;
                            var u = Get(sx, sy - 1L);
                            var c = Get(sx, sy);
                            var d = Get(sx, sy + 1L);
                            Set(
                                sx, sy,
                                (byte)((u.R + c.R + d.R + 1u) / 3u),
                                (byte)((u.G + c.G + d.G + 1u) / 3u),
                                (byte)((u.B + c.B + d.B + 1u) / 3u),
                                (byte)((u.A + c.A + d.A + 1u) / 3u));
                        }
                    }

                    for (long sx = xl; sx <= xr; sx += fbwi - 1L)
                    {
                        for (long t = 1L; t < fbhi - 1L; t++)
                        {
                            long sy = by + t;
                            var l = Get(sx - 1L, sy);
                            var c = Get(sx, sy);
                            var r = Get(sx + 1L, sy);
                            Set(
                                sx, sy,
                                (byte)((l.R + c.R + r.R + 1u) / 3u),
                                (byte)((l.G + c.G + r.G + 1u) / 3u),
                                (byte)((l.B + c.B + r.B + 1u) / 3u),
                                (byte)((l.A + c.A + r.A + 1u) / 3u));
                        }
                    }

                    for (long ty = 1L; ty < fbhi - 1L; ty++)
                    {
                        for (long tx = 1L; tx < fbwi - 1L; tx++)
                        {
                            var p = Get(bx + tx, by + ty);
                            Set(bx + tx, by + ty, (byte)p.R, (byte)p.G, (byte)p.B, (byte)p.A);
                        }
                    }
                }
            }

            return dst;
        }

        [Fact]
        public void CornerTapMatchesCppFloatFormula()
        {
            int fusedDiffs = 0;
            for (uint sum = 0u; sum <= 1530u; sum++)
            {
                int f = (int)((float)sum * (1.0f / 6.0f) + 0.5f);
                int fClamped = f < 255 ? f : 255;
                Assert.Equal(fClamped, (int)Deblock.CornerTap(sum));
                Assert.Equal((sum + 3u) / 6u, (uint)Deblock.CornerTap(sum));

                int fused = (int)MathF.FusedMultiplyAdd((float)sum, 1.0f / 6.0f, 0.5f);
                int fusedClamped = fused < 255 ? fused : 255;
                if (fusedClamped != fClamped)
                    fusedDiffs++;
            }
            Assert.Equal(0, fusedDiffs);
        }

        [Fact]
        public void EdgeTapExhaustive()
        {
            for (int a = 0; a <= 255; a++)
            {
                for (int b = 0; b <= 255; b++)
                {
                    for (int c = 0; c <= 255; c++)
                    {
                        uint want = ((uint)a + (uint)b + (uint)c + 1u) / 3u;
                        Assert.Equal(want, (uint)Deblock.EdgeTap((byte)a, (byte)b, (byte)c));
                    }
                }
            }
        }

        [Fact]
        public void MatchesReferenceAllSizes()
        {
            var rng = new Rng(0x1234_5678ul);
            uint[] dims = { 1, 2, 3, 4, 5, 7, 8, 11, 12, 13, 16, 17, 23, 24, 25, 31, 37 };
            foreach ((uint fbw, uint fbh) in AstcSizes.Concat(ExtraSizes))
            {
                foreach (uint w in dims)
                {
                    foreach (uint h in dims)
                    {
                        uint pattern = rng.Below(4u);
                        byte[] src = rng.Image(w, h, pattern);
                        DeblockGeometry g = CreateGeometry(w, h, fbw, fbh);
                        byte[] want = Reference(src, w, h, fbw, fbh);
                        Assert.Equal(want, FilterSerial(in g, src));
                    }
                }
            }
        }

        [Fact]
        public void MatchesReferenceRandomLarge()
        {
            var rng = new Rng(77ul);
            for (int i = 0; i < 40; i++)
            {
                (uint fbw, uint fbh) = AstcSizes[i % 14];
                uint w = 1u + rng.Below(300u);
                uint h = 1u + rng.Below(300u);
                uint pattern = rng.Below(4u);
                byte[] src = rng.Image(w, h, pattern);
                DeblockGeometry g = CreateGeometry(w, h, fbw, fbh);
                Assert.Equal(Reference(src, w, h, fbw, fbh), FilterSerial(in g, src));
            }
        }

        [Fact]
        public void BandedAndThreadedIdenticalToSerial()
        {
            var rng = new Rng(99ul);
            (uint W, uint H)[] allSizes = AstcSizes.Concat(ExtraSizes).ToArray();
            for (int i = 0; i < allSizes.Length; i++)
            {
                (uint fbw, uint fbh) = allSizes[i];
                uint w = 1u + rng.Below(200u);
                uint h = 1u + rng.Below(260u);
                byte[] src = rng.Image(w, h, (uint)(i % 4));
                DeblockGeometry g = CreateGeometry(w, h, fbw, fbh);
                byte[] serial = FilterSerial(in g, src);

                foreach (uint rows in new uint[] { 0, 1, 2, 3, 5, 64, uint.MaxValue })
                {
                    foreach (uint threads in new uint[] { 0, 1, 2, 3, 8, 33 })
                        Assert.Equal(serial, FilterBanded(in g, src, threads, rows));
                }

                foreach (uint t in new uint[] { 0, 1, 2, 4, 16, 1024, 5000, uint.MaxValue })
                    Assert.Equal(serial, FilterParallel(in g, src, t));

                // Hand-assembled bands through XuastcDeblockFilterBandTask.
                byte[] outBuf = new byte[(int)g.ImageBytes];
                int off = 0;
                uint by = 0u;
                while (by < g.NumBlocksY)
                {
                    uint byEnd = Math.Min(by + 3u, g.NumBlocksY);
                    uint y0 = by * fbh;
                    uint y1 = Math.Min(byEnd * fbh, h);
                    int n = (int)((y1 - y0) * w * 4u);
                    Assert.Equal(
                        DeblockError.None,
                        Deblock.XuastcDeblockFilterBandTask(in g, src, by, byEnd, outBuf.AsSpan(off, n)));
                    off += n;
                    by = byEnd;
                }

                Assert.Equal(outBuf.Length, off);
                Assert.Equal(serial, outBuf);
            }
        }

        [Fact]
        public void BigImageParallelActuallyBands()
        {
            DeblockGeometry g = CreateGeometry(1024u, 1024u, 4u, 4u);
            Assert.Equal(8u, Deblock.DeblockBlockRowsPerBand(in g, 8u));
            var rng = new Rng(5ul);
            byte[] src = rng.Image(1024u, 1024u, 0u);
            byte[] serial = FilterSerial(in g, src);
            Assert.Equal(serial, FilterParallel(in g, src, 8u));
        }

        [Fact]
        public void RowsPerBandFormula()
        {
            DeblockGeometry g1024 = CreateGeometry(1024u, 1024u, 4u, 4u);
            Assert.Null(Deblock.DeblockBlockRowsPerBand(in g1024, 0u));
            Assert.Null(Deblock.DeblockBlockRowsPerBand(in g1024, 1u));

            DeblockGeometry g128 = CreateGeometry(128u, 128u, 12u, 12u);
            Assert.Null(Deblock.DeblockBlockRowsPerBand(in g128, 16u));

            DeblockGeometry g4096_12 = CreateGeometry(4096u, 4096u, 12u, 12u);
            Assert.Equal(6u, Deblock.DeblockBlockRowsPerBand(in g4096_12, 16u));

            DeblockGeometry g4096_4 = CreateGeometry(4096u, 4096u, 4u, 4u);
            Assert.Equal(2u, Deblock.DeblockBlockRowsPerBand(in g4096_4, uint.MaxValue));

            DeblockGeometry gNarrow = CreateGeometry(16u, 4096u, 4u, 4u);
            Assert.Equal(64u, Deblock.DeblockBlockRowsPerBand(in gNarrow, 8u));

            DeblockGeometry gEmpty = CreateGeometry(0u, 0u, 4u, 4u);
            Assert.Null(Deblock.DeblockBlockRowsPerBand(in gEmpty, 8u));
        }

        [Fact]
        public void SolidInSolidOutAndSmallImages()
        {
            foreach ((uint fbw, uint fbh) in AstcSizes)
            {
                foreach ((uint w, uint h) in new[] { (1u, 1u), (1u, 5u), (5u, 1u), (fbw, fbh), (fbw + 1u, fbh * 2u + 3u) })
                {
                    byte[] src = new byte[(int)(w * h * 4u)];
                    for (int i = 0; i < src.Length; i += 4)
                    {
                        src[i] = 17;
                        src[i + 1] = 0;
                        src[i + 2] = 255;
                        src[i + 3] = 128;
                    }
                    DeblockGeometry g = CreateGeometry(w, h, fbw, fbh);
                    Assert.Equal(src, FilterSerial(in g, src));
                }
            }

            DeblockGeometry g1 = CreateGeometry(1u, 1u, 12u, 12u);
            Assert.Equal(new byte[] { 1, 2, 3, 4 }, FilterSerial(in g1, new byte[] { 1, 2, 3, 4 }));
        }

        [Fact]
        public void EmptyImages()
        {
            foreach ((uint w, uint h) in new[] { (0u, 0u), (0u, 7u), (9u, 0u) })
            {
                DeblockGeometry g = CreateGeometry(w, h, 4u, 4u);
                Assert.Empty(FilterSerial(in g, Array.Empty<byte>()));
                Assert.Empty(FilterBanded(in g, Array.Empty<byte>(), 4u, 1u));
                Assert.Empty(FilterParallel(in g, Array.Empty<byte>(), 4u));
            }
        }

        [Fact]
        public void ErrorsAndDecodeErrorKinds()
        {
            foreach ((uint bw, uint bh) in new[] { (0u, 4u), (2u, 4u), (4u, 2u), (4u, 65536u), (uint.MaxValue, 4u) })
                Assert.Equal(DeblockError.InvalidFilterBlockSize, DeblockGeometry.TryCreate(8u, 8u, bw, bh, out _));

            Assert.Equal(DeblockError.None, DeblockGeometry.TryCreate(8u, 8u, 65535u, 3u, out _));
            Assert.Equal(DeblockError.ImageTooLarge, DeblockGeometry.TryCreate(uint.MaxValue, 1u, 4u, 4u, out _));

            if (IntPtr.Size >= 8)
                Assert.Equal(DeblockError.None, DeblockGeometry.TryCreate(Deblock.MAX_IMAGE_DIM, Deblock.MAX_IMAGE_DIM, 4u, 4u, out _));

            DeblockGeometry g = CreateGeometry(5u, 3u, 4u, 4u);
            byte[] srcShort = new byte[59];
            byte[] dstOk = new byte[60];
            Assert.Equal(DeblockError.SrcLength, Deblock.XuastcDeblockFilterInto(in g, srcShort, dstOk));

            byte[] src = new byte[60];
            byte[] dstLong = new byte[61];
            Assert.Equal(DeblockError.DstLength, Deblock.XuastcDeblockFilterInto(in g, src, dstLong));
            Assert.Equal(DeblockError.DstLength, Deblock.XuastcDeblockFilterBandedInto(in g, src, dstLong, 2u, 1u));
            Assert.Equal(DeblockError.InvalidBand, Deblock.XuastcDeblockFilterBandTask(in g, src, 0u, 2u, dstLong));
            Assert.Equal(DeblockError.InvalidBand, Deblock.XuastcDeblockFilterBandTask(in g, src, 1u, 1u, dstLong));
            Assert.Equal(DeblockError.DstLength, Deblock.XuastcDeblockFilterBandTask(in g, src, 0u, 1u, dstLong));

            Assert.Equal(DecodeErrorKind.None, DeblockError.None.GetKind());
            Assert.Equal(DecodeErrorKind.LimitExceeded, DeblockError.ImageTooLarge.GetKind());
            Assert.Equal(DecodeErrorKind.InvalidArgument, DeblockError.InvalidFilterBlockSize.GetKind());
            Assert.Equal(DecodeErrorKind.InvalidArgument, DeblockError.SrcLength.GetKind());
            Assert.Equal(DecodeErrorKind.InvalidArgument, DeblockError.DstLength.GetKind());
            Assert.Equal(DecodeErrorKind.InvalidArgument, DeblockError.InvalidBand.GetKind());
            Assert.NotEmpty(DeblockError.InvalidBand.Describe());
        }

        [Fact]
        public void NoPanicSweep()
        {
            var rng = new Rng(3ul);
            for (int iter = 0; iter < 3000; iter++)
            {
                uint w = rng.Below(40u);
                uint h = rng.Below(40u);
                uint bw = rng.Below(20u);
                uint bh = rng.Below(20u);
                int len = rng.Below(4u) == 0u ? (int)rng.Below(7000u) : (int)(w * h * 4u);
                byte[] src = new byte[len];
                Array.Fill(src, (byte)0x5A);
                if (DeblockGeometry.TryCreate(w, h, bw, bh, out DeblockGeometry g) == DeblockError.None)
                {
                    byte[] dst = new byte[(int)g.ImageBytes];
                    _ = Deblock.XuastcDeblockFilterInto(in g, src, dst);
                    _ = Deblock.XuastcDeblockFilterBandedInto(in g, src, dst, rng.Below(5u), rng.Below(4u));
                    byte[] band = new byte[(int)rng.Below(7000u)];
                    _ = Deblock.XuastcDeblockFilterBandTask(in g, src, rng.Below(6u), rng.Below(6u), band);
                }
            }
        }

        [Fact]
        public void PolicyLowLevel()
        {
            const uint no = Deblock.DECODE_FLAGS_NO_DEBLOCK_FILTERING;
            const uint force = Deblock.DECODE_FLAGS_FORCE_DEBLOCK_FILTERING;

            foreach ((uint bw, uint bh) in AstcSizes)
            {
                bool big = bw * bh >= 80u;
                Assert.Equal(big, Deblock.XuastcAstcLdrDeblockPolicy(bw, bh, 0u));
                Assert.True(Deblock.XuastcAstcLdrDeblockPolicy(bw, bh, force));
                Assert.False(Deblock.XuastcAstcLdrDeblockPolicy(bw, bh, no));
                Assert.False(Deblock.XuastcAstcLdrDeblockPolicy(bw, bh, no | force));
                Assert.Equal(big, Deblock.XuastcAstcLdrDeblockPolicy(bw, bh, ~(no | force)));

                foreach (uint flags in new[] { 0u, no, force, no | force })
                {
                    bool p = Deblock.XuastcAstcLdrDeblockPolicy(bw, bh, flags);
                    Assert.Equal(p, Deblock.BasisWillDeblock(DeblockTarget.NonAstc, bw, bh, flags));
                    if (bw == 4u && bh == 4u)
                    {
                        Assert.Equal(flags == force, Deblock.BasisWillDeblock(DeblockTarget.AstcLdr4x4, 4u, 4u, flags));
                    }
                    else
                    {
                        Assert.False(Deblock.BasisWillDeblock(DeblockTarget.AstcLdrOther, bw, bh, flags));
                        Assert.Equal(p, Deblock.BasisWillDeblock(DeblockTarget.AstcLdr4x4, bw, bh, flags));
                    }
                }
            }

            Assert.Equal(80u, Deblock.BASISU_DEBLOCKING_BLOCK_SIZE_THRESHOLD);
            Assert.True(Deblock.XuastcAstcLdrDeblockPolicy(10u, 8u, 0u));
            Assert.False(Deblock.XuastcAstcLdrDeblockPolicy(10u, 6u, 0u));
            Assert.False(Deblock.XuastcAstcLdrDeblockPolicy(8u, 8u, 0u));

            Assert.True(Deblock.XuastcAstcLdrIsAstcPassthrough(true, false, 12u, 12u, true));
            Assert.True(Deblock.XuastcAstcLdrIsAstcPassthrough(true, true, 4u, 4u, false));
            Assert.False(Deblock.XuastcAstcLdrIsAstcPassthrough(true, true, 4u, 4u, true));
            Assert.False(Deblock.XuastcAstcLdrIsAstcPassthrough(true, true, 6u, 6u, false));
            Assert.False(Deblock.XuastcAstcLdrIsAstcPassthrough(false, false, 4u, 4u, false));
        }

        [Fact]
        public void PolicyKtx2()
        {
            const uint no = Deblock.DECODE_FLAGS_NO_DEBLOCK_FILTERING;
            const uint force = Deblock.DECODE_FLAGS_FORCE_DEBLOCK_FILTERING;

            foreach ((uint bw, uint bh) in AstcSizes)
            {
                foreach (uint index in new uint[] { 0u, 1u, 2u })
                {
                    foreach (uint flags in new[] { no, force, no | force, no | 1u, force | 2048u })
                    {
                        Assert.Equal(flags, Deblock.Ktx2ResolveDeblockFlags(flags, index, bw, bh, false));
                        Assert.Equal(flags, Deblock.Ktx2ResolveDeblockFlags(flags, index, bw, bh, true));
                    }

                    uint r = Deblock.Ktx2ResolveDeblockFlags(0x10u, index, bw, bh, false);
                    Assert.Equal(0x10u | (index >= 1u ? force : no), r);
                    Assert.Equal(index >= 1u, Deblock.Ktx2WillDeblock(DeblockTarget.NonAstc, bw, bh, 0u, index));
                    Assert.False(Deblock.Ktx2WillDeblock(DeblockTarget.NonAstc, bw, bh, no, index));
                    Assert.True(Deblock.Ktx2WillDeblock(DeblockTarget.NonAstc, bw, bh, force, index));

                    if (bw == 4u && bh == 4u)
                    {
                        Assert.Equal(no, Deblock.Ktx2ResolveDeblockFlags(0u, index, 4u, 4u, true));
                        Assert.False(Deblock.Ktx2WillDeblock(DeblockTarget.AstcLdr4x4, 4u, 4u, 0u, index));
                        Assert.True(Deblock.Ktx2WillDeblock(DeblockTarget.AstcLdr4x4, 4u, 4u, force, index));
                    }
                    else
                    {
                        Assert.False(Deblock.Ktx2WillDeblock(DeblockTarget.AstcLdrOther, bw, bh, 0u, index));
                        Assert.False(Deblock.Ktx2WillDeblock(DeblockTarget.AstcLdrOther, bw, bh, force, index));
                        Assert.Equal(index >= 1u, Deblock.Ktx2WillDeblock(DeblockTarget.AstcLdr4x4, bw, bh, 0u, index));
                    }
                }
            }
        }

        [Fact]
        public void FromBlockGridIsThePaddedImage()
        {
            foreach ((uint bw, uint bh) in AstcSizes)
            {
                Assert.Equal(DeblockError.None, DeblockGeometry.TryFromBlockGrid(3u, 2u, bw, bh, out DeblockGeometry g));
                Assert.Equal(3u * bw, g.Width);
                Assert.Equal(2u * bh, g.Height);
                Assert.Equal(bw, g.Fbw);
                Assert.Equal(bh, g.Fbh);
                Assert.Equal(3u, g.NumBlocksX);
                Assert.Equal(2u, g.NumBlocksY);
            }

            Assert.Equal(DeblockError.ImageTooLarge, DeblockGeometry.TryFromBlockGrid(uint.MaxValue, 1u, 4u, 4u, out _));
            Assert.Equal(DeblockError.InvalidFilterBlockSize, DeblockGeometry.TryFromBlockGrid(1u, 1u, 2u, 4u, out _));

            var rng = new Rng(11ul);
            const uint blockW = 12u;
            const uint blockH = 12u;
            const uint cropW = 25u;
            const uint cropH = 17u;
            Assert.Equal(
                DeblockError.None,
                DeblockGeometry.TryFromBlockGrid(
                    (cropW + blockW - 1u) / blockW,
                    (cropH + blockH - 1u) / blockH,
                    blockW,
                    blockH,
                    out DeblockGeometry gp));
            byte[] padded = rng.Image(gp.Width, gp.Height, 0u);
            byte[] filtered = FilterSerial(in gp, padded);

            static byte[] Crop(byte[] img, uint imgW, uint cw, uint ch)
            {
                byte[] res = new byte[(int)(cw * ch * 4u)];
                int rowBytes = (int)(cw * 4u);
                for (uint y = 0u; y < ch; y++)
                    Buffer.BlockCopy(img, (int)(y * imgW * 4u), res, (int)(y * cw * 4u), rowBytes);
                return res;
            }

            DeblockGeometry gc = CreateGeometry(cropW, cropH, blockW, blockH);
            byte[] croppedFirst = FilterSerial(in gc, Crop(padded, gp.Width, cropW, cropH));
            Assert.NotEqual(Crop(filtered, gp.Width, cropW, cropH), croppedFirst);
        }

        [Fact]
        public void ThreadCap()
        {
            DeblockGeometry g = CreateGeometry(64u, 2048u, 4u, 4u);
            byte[] src = new Rng(2ul).Image(64u, 2048u, 0u);
            byte[] serial = FilterSerial(in g, src);
            Assert.Equal(serial, FilterBanded(in g, src, uint.MaxValue, 1u));
            Assert.Equal(1024u, Deblock.MAX_DEBLOCK_THREADS);
        }

        [Fact]
        public void DeblockParamsDefaultsAndParallelForHook()
        {
            DeblockParams def = DeblockParams.CreateDefault();
            Assert.Equal(1, def.Threads);
            Assert.Equal(0u, def.BlockRowsPerBand);
            Assert.Null(def.ParallelFor);

            // 1024x1024 at 4x4: 256x256 tiles; 8 threads -> 8 rows/band -> 32 bands.
            DeblockGeometry g = CreateGeometry(1024u, 1024u, 4u, 4u);
            byte[] src = new Rng(123ul).Image(1024u, 1024u, 0u);
            byte[] serial = FilterSerial(in g, src);

            // Default Threads = 1 must NOT invoke ParallelFor (Unity-WebGL-safe).
            int calls = 0;
            DeblockParams pSerial = def.WithParallelFor((count, body) =>
            {
                Interlocked.Increment(ref calls);
                for (int i = 0; i < count; i++) body(i);
            });
            byte[] dstSerial = new byte[(int)g.ImageBytes];
            Assert.Equal(DeblockError.None, Deblock.DeblockImage(in g, src, dstSerial, in pSerial));
            Assert.Equal(0, calls);
            Assert.Equal(serial, dstSerial);

            // Threads = 8 activates banding and invokes custom ParallelFor with 32 bands.
            int reportedBands = 0;
            int executedBands = 0;
            DeblockParams pHook = def.WithThreads(8).WithParallelFor((count, body) =>
            {
                reportedBands = count;
                // Run bands in reverse order to prove band order independence.
                for (int i = count - 1; i >= 0; i--)
                {
                    Interlocked.Increment(ref executedBands);
                    body(i);
                }
            });
            byte[] dstHook = new byte[(int)g.ImageBytes];
            Assert.Equal(DeblockError.None, Deblock.DeblockImage(in g, src, dstHook, in pHook));
            Assert.Equal(32, reportedBands);
            Assert.Equal(32, executedBands);
            Assert.Equal(serial, dstHook);

            // Span overload with explicit BlockRowsPerBand + ParallelFor hook.
            reportedBands = 0;
            executedBands = 0;
            DeblockParams pExplicit = def.WithThreads(4).WithBlockRowsPerBand(64u).WithParallelFor((count, body) =>
            {
                reportedBands = count;
                for (int i = 0; i < count; i++)
                {
                    Interlocked.Increment(ref executedBands);
                    body(i);
                }
            });
            byte[] dstSpan = new byte[(int)g.ImageBytes];
            Assert.Equal(DeblockError.None, Deblock.DeblockImage(in g, (ReadOnlySpan<byte>)src, (Span<byte>)dstSpan, in pExplicit));
            Assert.Equal(4, reportedBands);
            Assert.Equal(4, executedBands);
            Assert.Equal(serial, dstSpan);

            // Threads = 0 (auto ProcessorCount) matches serial.
            byte[] dstAuto = new byte[(int)g.ImageBytes];
            DeblockParams pAuto = def.WithThreads(0);
            Assert.Equal(DeblockError.None, Deblock.DeblockImage(in g, src, dstAuto, in pAuto));
            Assert.Equal(serial, dstAuto);
        }

        [Fact]
        public void OverlappingSrcDstSafeSerialAndParallel()
        {
            var rng = new Rng(555ul);
            DeblockGeometry g = CreateGeometry(131u, 97u, 8u, 6u);
            int imgBytes = (int)g.ImageBytes;
            byte[] src = rng.Image(g.Width, g.Height, 0u);
            byte[] expected = FilterSerial(in g, src);

            // 1. In-place serial (src == dst via Span).
            byte[] inPlace = (byte[])src.Clone();
            Assert.Equal(DeblockError.None, Deblock.XuastcDeblockFilterInto(in g, inPlace, inPlace));
            Assert.Equal(expected, inPlace);

            // 2. Partially overlapping shifted spans (dst shifted forward and backward).
            byte[] big = new byte[imgBytes + 64];
            Buffer.BlockCopy(src, 0, big, 0, imgBytes);
            Assert.Equal(DeblockError.None, Deblock.XuastcDeblockFilterInto(in g, big.AsSpan(0, imgBytes), big.AsSpan(37, imgBytes)));
            Assert.Equal(expected, big.AsSpan(37, imgBytes).ToArray());

            Buffer.BlockCopy(src, 0, big, 37, imgBytes);
            Assert.Equal(DeblockError.None, Deblock.XuastcDeblockFilterInto(in g, big.AsSpan(37, imgBytes), big.AsSpan(0, imgBytes)));
            Assert.Equal(expected, big.AsSpan(0, imgBytes).ToArray());

            // 3. In-place parallel via DeblockImage (byte[] / Memory overload) and Span overload.
            DeblockParams pPar = DeblockParams.CreateDefault().WithThreads(4).WithBlockRowsPerBand(3u);
            byte[] inPlaceMem = (byte[])src.Clone();
            Assert.Equal(DeblockError.None, Deblock.DeblockImage(in g, inPlaceMem, inPlaceMem, in pPar));
            Assert.Equal(expected, inPlaceMem);

            byte[] inPlaceSpan = (byte[])src.Clone();
            Assert.Equal(DeblockError.None, Deblock.DeblockImage(in g, (ReadOnlySpan<byte>)inPlaceSpan, (Span<byte>)inPlaceSpan, in pPar));
            Assert.Equal(expected, inPlaceSpan);

            // 4. Overlapping XuastcDeblockFilterBandTask (band slice overlaps src).
            byte[] bandOverlap = (byte[])src.Clone();
            (uint y0, uint y1) = (0u, Math.Min(3u * g.Fbh, g.Height));
            int bandLen = (int)((y1 - y0) * g.Width * 4u);
            Assert.Equal(DeblockError.None, Deblock.XuastcDeblockFilterBandTask(in g, bandOverlap, 0u, 3u, bandOverlap.AsSpan(0, bandLen)));
            Assert.Equal(expected.AsSpan(0, bandLen).ToArray(), bandOverlap.AsSpan(0, bandLen).ToArray());
        }

        [Fact]
        public void IncompleteCustomParallelForReturnsInternalError()
        {
            DeblockGeometry g = CreateGeometry(1024u, 1024u, 4u, 4u);
            byte[] src = new Rng(321ul).Image(1024u, 1024u, 0u);

            // Broken ParallelFor that skips the last band.
            Action<int, Action<int>> skipLast = (count, body) =>
            {
                for (int i = 0; i < count - 1; i++)
                    body(i);
            };

            // Broken ParallelFor that runs zero bands.
            Action<int, Action<int>> skipAll = (count, body) => { };

            Assert.Equal(DecodeErrorKind.Internal, DeblockError.Internal.GetKind());
            Assert.NotEmpty(DeblockError.Internal.Describe());

            foreach (Action<int, Action<int>> broken in new[] { skipLast, skipAll })
            {
                // Memory / byte[] overload (DeblockImage -> XuastcDeblockFilterParallelInto).
                byte[] dstMem = new byte[(int)g.ImageBytes];
                DeblockParams p = DeblockParams.CreateDefault().WithThreads(8).WithParallelFor(broken);
                Assert.Equal(DeblockError.Internal, Deblock.DeblockImage(in g, src, dstMem, in p));

                // Span overload (must also return Internal and leave dst untouched).
                byte[] dstSpan = new byte[(int)g.ImageBytes];
                Array.Fill(dstSpan, (byte)0xCC);
                Assert.Equal(
                    DeblockError.Internal,
                    Deblock.DeblockImage(in g, (ReadOnlySpan<byte>)src, (Span<byte>)dstSpan, in p));
                Assert.All(dstSpan, b => Assert.Equal(0xCC, b));

                // Explicit banded overlap path.
                byte[] inPlace = (byte[])src.Clone();
                DeblockParams pBand = DeblockParams.CreateDefault()
                    .WithThreads(4)
                    .WithBlockRowsPerBand(32u)
                    .WithParallelFor(broken);
                Assert.Equal(DeblockError.Internal, Deblock.DeblockImage(in g, inPlace, inPlace, in pBand));
            }
        }
    }
}
