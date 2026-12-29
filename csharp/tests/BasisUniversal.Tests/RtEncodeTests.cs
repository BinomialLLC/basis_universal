// RtEncodeTests.cs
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

// Unit tests ported 1-to-1 from:
//   - rust/rt-encode/src/tests.rs
//   - rust/rt-encode/tests/golden.rs (ALL 2,028 C++ oracle cases in golden_cpp.txt:
//     2,000 random + 12 banding + 16 swizzle constants)

using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Runtime.CompilerServices;
using System.Threading;
using System.Threading.Tasks;
using BasisUniversal.Bc7f;
using BasisUniversal.RtEncode;
using Xunit;

namespace BasisUniversal.Tests
{
    public class RtEncodeTests
    {
        private static readonly RtFormat[] Formats = { RtFormat.Bc7Rgba, RtFormat.AstcLdr4x4Rgba };
        private const byte Sentinel = 0xA5;

        // =====================================================================
        // Deterministic test PRNGs (xorshift64* from tests.rs, PCG32 from golden.rs)
        // =====================================================================

        private struct XorShift64Star
        {
            private ulong _state;

            public XorShift64Star(ulong seed) => _state = seed;

            public uint Next()
            {
                unchecked
                {
                    _state ^= _state >> 12;
                    _state ^= _state << 25;
                    _state ^= _state >> 27;
                    return (uint)((_state * 0x2545_F491_4F6C_DD1Dul) >> 32);
                }
            }

            public byte[] Bytes(int n)
            {
                byte[] buf = new byte[n];
                for (int i = 0; i < n; i++)
                    buf[i] = unchecked((byte)Next());
                return buf;
            }
        }

        private struct Pcg32
        {
            private ulong _state;
            private readonly ulong _inc;

            public Pcg32(ulong seed)
            {
                unchecked
                {
                    _state = 0ul;
                    _inc = (54ul << 1) | 1ul;
                    Next();
                    _state += seed;
                    Next();
                }
            }

            public uint Next()
            {
                unchecked
                {
                    ulong old = _state;
                    _state = old * 6_364_136_223_846_793_005ul + _inc;
                    uint xs = (uint)(((old >> 18) ^ old) >> 27);
                    int rot = (int)(old >> 59);
                    return (xs >> rot) | (xs << ((-rot) & 31));
                }
            }
        }

        private static uint DivCeil4(uint v) => (uint)(((ulong)v + 3ul) >> 2);

        private static ulong Fnv1a64(ReadOnlySpan<byte> data)
        {
            unchecked
            {
                ulong h = 0xcbf2_9ce4_8422_2325ul;
                for (int i = 0; i < data.Length; i++)
                {
                    h ^= data[i];
                    h *= 0x0000_0100_0000_01b3ul;
                }
                return h;
            }
        }

        private static byte[] Enc(ReadOnlySpan<byte> src, uint w, uint h, uint nc, RtFormat fmt, in RtEncodeParams p)
        {
            Assert.Equal(RtEncodeError.None, RtEncoder.OutputSizeInBytes(fmt, w, h, 0u, out long need));
            byte[] dst = new byte[need];
            dst.AsSpan().Fill(Sentinel);
            Assert.Equal(RtEncodeError.None, RtEncoder.EncodeImage(fmt, src, w, h, nc, 0u, dst, 0u, in p));
            return dst;
        }

        private static void ExpectErr(
            RtEncodeError expected,
            ReadOnlySpan<byte> src,
            uint w,
            uint h,
            uint nc,
            uint srcPitch,
            int dstLen,
            RtFormat fmt,
            in RtEncodeParams p,
            uint dstPitch)
        {
            byte[] dst = new byte[dstLen];
            dst.AsSpan().Fill(Sentinel);
            Assert.Equal(expected, RtEncoder.EncodeImage(fmt, src, w, h, nc, srcPitch, dst, dstPitch, in p));
            for (int i = 0; i < dst.Length; i++)
                Assert.True(dst[i] == Sentinel, $"dst written on error {expected} at index {i}");
        }

        // =====================================================================
        // Unit tests (1-to-1 port of rust/rt-encode/src/tests.rs)
        // =====================================================================

        [Fact]
        public void DefaultsAndSetHighQuality()
        {
            RtEncodeParams p = RtEncodeParams.CreateDefault();
            Assert.Equal((RtEncoder.SWIZZLE_DEFAULT, RtEncoder.SWIZZLE_DEFAULT, RtEncoder.SWIZZLE_DEFAULT, RtEncoder.SWIZZLE_DEFAULT), p.Swizzle);
            Assert.Equal(Bc7Flags.C_PACK_BC7_FLAG_DEFAULT, p.Bc7fFlags);
            Assert.Equal(Bc7Flags.C_PACK_BC7_FLAG_DEFAULT, p.AstcBc7fFlags);
            Assert.False(p.Bc7ExactOpaqueAlpha);
            Assert.Equal(1, p.Threads);
            Assert.Null(p.ParallelFor);
            Assert.True(p.AreFlagsValid());

            RtEncodeParams q = p.WithSwizzle(3, 2, 1, 0).WithAstcBc7fFlags(0u).WithBc7ExactOpaqueAlpha(true).WithThreads(7);
            q.SetHighQuality(true);
            Assert.Equal(Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL, q.Bc7fFlags);
            Assert.Equal(((byte)3, (byte)2, (byte)1, (byte)0), q.Swizzle);
            Assert.Equal(0u, q.AstcBc7fFlags);
            Assert.True(q.Bc7ExactOpaqueAlpha);
            Assert.Equal(7, q.Threads);

            q.SetHighQuality(false);
            Assert.Equal(Bc7Flags.C_PACK_BC7_FLAG_DEFAULT, q.Bc7fFlags);
        }

        [Fact]
        public void FormatQueries()
        {
            foreach (RtFormat fmt in Formats)
            {
                Assert.True(RtEncoder.IsFormatSupported(fmt));
                Assert.Equal(16, RtEncoder.BytesPerBlock(fmt));
            }
            Assert.False(RtEncoder.IsFormatSupported((RtFormat)99));
            Assert.Equal(0, RtEncoder.BytesPerBlock((RtFormat)99));
            Assert.Equal(RtEncodeError.Unsupported, RtEncoder.OutputSizeInBytes((RtFormat)99, 4u, 4u, 0u, out _));
            byte[] src = new byte[64];
            byte[] dst = new byte[16];
            dst.AsSpan().Fill(Sentinel);
            RtEncodeParams p = RtEncodeParams.CreateDefault();
            Assert.Equal(RtEncodeError.Unsupported, RtEncoder.EncodeImage((RtFormat)99, src, 4u, 4u, 4u, 0u, dst, 0u, in p));
            Assert.All(dst, b => Assert.Equal(Sentinel, b));
        }

        [Fact]
        public void PaddedDimensionsValues()
        {
            Assert.Equal((4u, 4u), RtEncoder.PaddedDimensions(1u, 1u));
            Assert.Equal((4u, 8u), RtEncoder.PaddedDimensions(4u, 5u));
            Assert.Equal((0u, 4u), RtEncoder.PaddedDimensions(0u, 3u));
            Assert.Equal((16388u, 16384u), RtEncoder.PaddedDimensions(16385u, 16384u));
            Assert.Equal((uint.MaxValue - 3u, uint.MaxValue - 3u), RtEncoder.PaddedDimensions(uint.MaxValue - 3u, uint.MaxValue - 4u));
            Assert.Equal((uint.MaxValue, uint.MaxValue - 2u), RtEncoder.PaddedDimensions(uint.MaxValue, uint.MaxValue - 2u));
        }

        [Fact]
        public void OutputSizeValuesAndErrors()
        {
            foreach (RtFormat fmt in Formats)
            {
                Assert.Equal(RtEncodeError.None, RtEncoder.OutputSizeInBytes(fmt, 1u, 1u, 0u, out long b));
                Assert.Equal(16L, b);
                Assert.Equal(RtEncodeError.None, RtEncoder.OutputSizeInBytes(fmt, 5u, 9u, 0u, out b));
                Assert.Equal(2L * 3L * 16L, b);
                Assert.Equal(RtEncodeError.None, RtEncoder.OutputSizeInBytes(fmt, 5u, 9u, 2u, out b));
                Assert.Equal(2L * 3L * 16L, b);
                Assert.Equal(RtEncodeError.None, RtEncoder.OutputSizeInBytes(fmt, 5u, 9u, 7u, out b));
                Assert.Equal((2L * 7L + 2L) * 16L, b);
                // One block row: pitch is not used.
                Assert.Equal(RtEncodeError.None, RtEncoder.OutputSizeInBytes(fmt, 9u, 4u, uint.MaxValue, out b));
                Assert.Equal(3L * 16L, b);

                Assert.Equal(RtEncodeError.ZeroSize, RtEncoder.OutputSizeInBytes(fmt, 0u, 4u, 0u, out _));
                Assert.Equal(RtEncodeError.ZeroSize, RtEncoder.OutputSizeInBytes(fmt, 4u, 0u, 0u, out _));
                Assert.Equal(RtEncodeError.DstPitch, RtEncoder.OutputSizeInBytes(fmt, 9u, 8u, 2u, out _));
                // ZeroSize wins over DstPitch.
                Assert.Equal(RtEncodeError.ZeroSize, RtEncoder.OutputSizeInBytes(fmt, 0u, 8u, 1u, out _));
                // (nby - 1) * pitch + nbx > 2^32 - 1.
                Assert.Equal(RtEncodeError.DstBlocksOverflow, RtEncoder.OutputSizeInBytes(fmt, 4u, 8u, uint.MaxValue, out _));
                Assert.Equal(RtEncodeError.DstBlocksOverflow, RtEncoder.OutputSizeInBytes(fmt, uint.MaxValue, uint.MaxValue, 0u, out _));
                // Exactly 2^32 - 1 blocks: fits 32 bits (bytes fit 64-bit address space, overflow 32-bit).
                RtEncodeError r = RtEncoder.OutputSizeInBytes(fmt, 4u * 65535u, 4u * 65537u, 0u, out long maxBytes);
                if (IntPtr.Size >= 8)
                {
                    Assert.Equal(RtEncodeError.None, r);
                    Assert.Equal(0xFFFF_FFFFL * 16L, maxBytes);
                }
                else
                {
                    Assert.Equal(RtEncodeError.DstSizeOverflow, r);
                }
            }
        }

        [Fact]
        public void Bc7fFlagsRules()
        {
            // Keep in sync with Rust const assert
            Assert.Equal(8192u, Bc7Flags.C_PACK_BC7_FLAG_DISABLE_RGB_DUAL_PLANE);
            Assert.Equal(16384u, Bc7Flags.C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA);

            Assert.True(RtEncoder.IsBc7fFlagsValid(0u));
            uint[] validPresets =
            {
                Bc7Flags.C_PACK_BC7_FLAG_DEFAULT,
                Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL,
                Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_NON_ANALYTICAL,
                0x7FFFu,
                Bc7Flags.C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA,
            };
            foreach (uint f in validPresets)
                Assert.True(RtEncoder.IsBc7fFlagsValid(f), FormattableString.Invariant($"0x{f:X}"));

            for (int bit = 15; bit < 32; bit++)
                Assert.False(RtEncoder.IsBc7fFlagsValid(1u << bit));

            Assert.False(RtEncoder.IsBc7fFlagsValid(Bc7Flags.C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB));
            Assert.True(RtEncoder.IsBc7fFlagsValid(Bc7Flags.C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB | Bc7Flags.C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB));
            Assert.False(RtEncoder.IsBc7fFlagsValid(Bc7Flags.C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB | Bc7Flags.C_PACK_BC7_FLAG_USE_2_SUBSETS_RGBA));
            Assert.False(RtEncoder.IsBc7fFlagsValid(Bc7Flags.C_PACK_BC7_FLAG_NON_ANALYTICAL_RGB));
            Assert.True(RtEncoder.IsBc7fFlagsValid(Bc7Flags.C_PACK_BC7_FLAG_NON_ANALYTICAL_RGB | Bc7Flags.C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB));
            Assert.False(RtEncoder.IsBc7fFlagsValid(Bc7Flags.C_PACK_BC7_FLAG_NON_ANALYTICAL_RGB | Bc7Flags.C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA));
            Assert.False(RtEncoder.IsBc7fFlagsValid(Bc7Flags.C_PACK_BC7_FLAG_NON_ANALYTICAL_RGBA));
            Assert.True(RtEncoder.IsBc7fFlagsValid(Bc7Flags.C_PACK_BC7_FLAG_NON_ANALYTICAL_RGBA | Bc7Flags.C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA));
            Assert.False(RtEncoder.IsBc7fFlagsValid(0x7FFFu & ~Bc7Flags.C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB));
            Assert.False(RtEncoder.IsBc7fFlagsValid(0x7FFFu & ~Bc7Flags.C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB));
            Assert.False(RtEncoder.IsBc7fFlagsValid(0x7FFFu & ~Bc7Flags.C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA));
        }

        [Fact]
        public void EveryCallerErrorClass()
        {
            byte[] src = new byte[4096];
            src.AsSpan().Fill(7);
            RtEncodeParams p = RtEncodeParams.CreateDefault();

            foreach (RtFormat fmt in Formats)
            {
                ExpectErr(RtEncodeError.ZeroSize, src, 0u, 4u, 4u, 0u, 64, fmt, in p, 0u);
                ExpectErr(RtEncodeError.ZeroSize, src, 4u, 0u, 4u, 0u, 64, fmt, in p, 0u);
                ExpectErr(RtEncodeError.NumComps, src, 4u, 4u, 0u, 0u, 64, fmt, in p, 0u);
                ExpectErr(RtEncodeError.NumComps, src, 4u, 4u, 5u, 0u, 64, fmt, in p, 0u);
                ExpectErr(RtEncodeError.NumComps, src, 4u, 4u, uint.MaxValue, 0u, 64, fmt, in p, 0u);

                for (int i = 0; i < 4; i++)
                {
                    foreach (byte v in new byte[] { 6, 7, 0x80, 0xFE })
                    {
                        RtEncodeParams q = p;
                        q.SetSwizzle(i, v);
                        ExpectErr(RtEncodeError.Swizzle, src, 4u, 4u, 4u, 0u, 64, fmt, in q, 0u);
                    }
                }

                uint[] badFlags =
                {
                    1u << 15,
                    1u << 31,
                    Bc7Flags.C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB,
                    Bc7Flags.C_PACK_BC7_FLAG_NON_ANALYTICAL_RGB,
                };
                foreach (uint bad in badFlags)
                {
                    RtEncodeParams q1 = p.WithBc7fFlags(bad);
                    Assert.False(q1.AreFlagsValid());
                    ExpectErr(RtEncodeError.Bc7fFlags, src, 4u, 4u, 4u, 0u, 64, fmt, in q1, 0u);

                    RtEncodeParams q2 = p.WithAstcBc7fFlags(bad);
                    Assert.False(q2.AreFlagsValid());
                    ExpectErr(RtEncodeError.AstcBc7fFlags, src, 4u, 4u, 4u, 0u, 64, fmt, in q2, 0u);
                }

                // EXACT_OPAQUE_ALPHA is ORed in after validation: valid flag set stays valid.
                RtEncodeParams qZeroExact = p.WithBc7fFlags(0u).WithBc7ExactOpaqueAlpha(true);
                byte[] dst16 = new byte[16];
                Assert.Equal(RtEncodeError.None, RtEncoder.EncodeImage(fmt, src, 4u, 4u, 4u, 0u, dst16, 0u, in qZeroExact));

                ExpectErr(RtEncodeError.SrcPitch, src, 4u, 4u, 4u, 15u, 64, fmt, in p, 0u);
                ExpectErr(RtEncodeError.SrcPitch, src, 5u, 4u, 3u, 14u, 64, fmt, in p, 0u);
                Assert.Equal(RtEncodeError.None, RtEncoder.EncodeImage(fmt, src, 4u, 4u, 4u, 16u, dst16, 0u, in p));

                // Source too short: (h - 1) * pitch + w * nc bytes needed.
                ExpectErr(RtEncodeError.SrcTooSmall, src.AsSpan(0, 63), 4u, 4u, 4u, 0u, 64, fmt, in p, 0u);
                ExpectErr(RtEncodeError.SrcTooSmall, src.AsSpan(0, 3 * 20 + 15), 4u, 4u, 4u, 20u, 64, fmt, in p, 0u);
                ExpectErr(RtEncodeError.SrcTooSmall, ReadOnlySpan<byte>.Empty, 1u, 1u, 1u, 0u, 64, fmt, in p, 0u);
                // Last row needs only w * nc bytes, not a whole pitch.
                Assert.Equal(RtEncodeError.None, RtEncoder.EncodeImage(fmt, src.AsSpan(0, 3 * 20 + 16), 4u, 4u, 4u, 20u, dst16, 0u, in p));

                ExpectErr(RtEncodeError.DstPitch, src, 8u, 8u, 1u, 0u, 1024, fmt, in p, 1u);
                byte[] tall = new byte[8];
                ExpectErr(RtEncodeError.DstBlocksOverflow, tall, 1u, 8u, 1u, 0u, 1024, fmt, in p, uint.MaxValue);

                // dst too small; whole blocks count (non-multiple-of-16 length is fine).
                ExpectErr(RtEncodeError.DstTooSmall, src, 8u, 8u, 1u, 0u, 4 * 16 - 1, fmt, in p, 0u);
                ExpectErr(RtEncodeError.DstTooSmall, src, 8u, 8u, 1u, 0u, 0, fmt, in p, 0u);
                ExpectErr(RtEncodeError.DstTooSmall, src, 8u, 8u, 1u, 0u, (3 + 2) * 16 - 1, fmt, in p, 3u);

                byte[] dstExtra = new byte[4 * 16 + 15];
                dstExtra.AsSpan().Fill(Sentinel);
                Assert.Equal(RtEncodeError.None, RtEncoder.EncodeImage(fmt, src, 8u, 8u, 1u, 0u, dstExtra, 0u, in p));
                for (int i = 64; i < dstExtra.Length; i++)
                    Assert.Equal(Sentinel, dstExtra[i]);
            }
        }

        [Fact]
        public void ErrorOrderFollowsCpp()
        {
            byte[] src = new byte[16];
            RtEncodeParams bad = RtEncodeParams.CreateDefault()
                .WithSwizzle(9, 0, 0, 0)
                .WithBc7fFlags(1u << 20)
                .WithAstcBc7fFlags(1u << 21);
            RtEncodeParams badFlags = RtEncodeParams.CreateDefault()
                .WithBc7fFlags(1u << 20)
                .WithAstcBc7fFlags(1u << 21);
            RtEncodeParams badAstc = RtEncodeParams.CreateDefault()
                .WithAstcBc7fFlags(1u << 21);
            RtEncodeParams ok = RtEncodeParams.CreateDefault();
            byte[] big = new byte[8 * 8 * 4];

            foreach (RtFormat fmt in Formats)
            {
                ExpectErr(RtEncodeError.ZeroSize, src, 0u, 8u, 9u, 1u, 0, fmt, in bad, 1u);
                ExpectErr(RtEncodeError.NumComps, src, 8u, 8u, 9u, 1u, 0, fmt, in bad, 1u);
                ExpectErr(RtEncodeError.Swizzle, src, 8u, 8u, 4u, 1u, 0, fmt, in bad, 1u);
                ExpectErr(RtEncodeError.Bc7fFlags, src, 8u, 8u, 4u, 1u, 0, fmt, in badFlags, 1u);
                ExpectErr(RtEncodeError.AstcBc7fFlags, src, 8u, 8u, 4u, 1u, 0, fmt, in badAstc, 1u);
                ExpectErr(RtEncodeError.SrcPitch, src, 8u, 8u, 4u, 1u, 0, fmt, in ok, 1u);
                ExpectErr(RtEncodeError.SrcSizeOverflow, ReadOnlySpan<byte>.Empty, uint.MaxValue, uint.MaxValue, 4u, 0u, 0, fmt, in ok, 1u);
                ExpectErr(RtEncodeError.SrcTooSmall, src, 8u, 8u, 4u, 0u, 0, fmt, in ok, 1u);
                ExpectErr(RtEncodeError.DstPitch, big, 8u, 8u, 4u, 0u, 0, fmt, in ok, 1u);
                ExpectErr(RtEncodeError.DstTooSmall, big, 8u, 8u, 4u, 0u, 0, fmt, in ok, 0u);
            }
        }

        [Fact]
        public void PaddingBetweenRowsAndAfterLastBlockUntouched()
        {
            var r = new XorShift64Star(0x1234_5678_9abc_def1ul);
            (uint w, uint h, uint pitch)[] cases = { (9u, 13u, 5u), (4u, 8u, 1u), (1u, 5u, 3u), (17u, 4u, 100u) };
            RtEncodeParams p = RtEncodeParams.CreateDefault();

            foreach (RtFormat fmt in Formats)
            {
                foreach (var (w, h, pitch) in cases)
                {
                    byte[] src = r.Bytes((int)(w * h * 4u));
                    int nbx = (int)DivCeil4(w);
                    int nby = (int)DivCeil4(h);
                    Assert.Equal(RtEncodeError.None, RtEncoder.OutputSizeInBytes(fmt, w, h, pitch, out long need));
                    byte[] dst = new byte[need + 48];
                    dst.AsSpan().Fill(Sentinel);
                    Assert.Equal(RtEncodeError.None, RtEncoder.EncodeImage(fmt, src, w, h, 4u, 0u, dst, pitch, in p));

                    byte[] tight = Enc(src, w, h, 4u, fmt, in p);
                    int pb = nby > 1 ? (int)pitch * 16 : nbx * 16;
                    for (int by = 0; by < nby; by++)
                    {
                        Assert.True(dst.AsSpan(by * pb, nbx * 16).SequenceEqual(tight.AsSpan(by * nbx * 16, nbx * 16)));
                        if (by + 1 < nby)
                        {
                            for (int k = by * pb + nbx * 16; k < (by + 1) * pb; k++)
                                Assert.Equal(Sentinel, dst[k]);
                        }
                    }
                    for (int k = (int)need; k < dst.Length; k++)
                        Assert.Equal(Sentinel, dst[k]);
                }
            }
        }

        [Fact]
        public void SingleBlockRowHugePitch()
        {
            var r = new XorShift64Star(5ul);
            byte[] src = r.Bytes(13 * 3 * 4);
            RtEncodeParams p = RtEncodeParams.CreateDefault();
            foreach (RtFormat fmt in Formats)
            {
                byte[] tight = Enc(src, 13u, 3u, 4u, fmt, in p);
                byte[] dst = new byte[tight.Length + 16];
                dst.AsSpan().Fill(Sentinel);
                Assert.Equal(RtEncodeError.None, RtEncoder.EncodeImage(fmt, src, 13u, 3u, 4u, 0u, dst, uint.MaxValue, in p));
                Assert.True(dst.AsSpan(0, tight.Length).SequenceEqual(tight));
                for (int k = tight.Length; k < dst.Length; k++)
                    Assert.Equal(Sentinel, dst[k]);
            }
        }

        private static byte[] ReferenceRgba(byte[] src, uint w, uint h, uint nc, int pitch, byte s0, byte s1, byte s2, byte s3)
        {
            byte[] outBytes = new byte[w * h * 4u];
            byte[] swz = { s0, s1, s2, s3 };
            int dstPos = 0;
            for (int y = 0; y < (int)h; y++)
            {
                for (int x = 0; x < (int)w; x++)
                {
                    int p = y * pitch + x * (int)nc;
                    byte r, g, b, a;
                    switch (nc)
                    {
                        case 1u: r = src[p]; g = src[p]; b = src[p]; a = 255; break;
                        case 2u: r = src[p]; g = src[p]; b = src[p]; a = src[p + 1]; break;
                        case 3u: r = src[p]; g = src[p + 1]; b = src[p + 2]; a = 255; break;
                        default: r = src[p]; g = src[p + 1]; b = src[p + 2]; a = src[p + 3]; break;
                    }
                    byte[] rgba = { r, g, b, a };
                    for (int i = 0; i < 4; i++)
                    {
                        byte s = swz[i];
                        outBytes[dstPos++] = s switch
                        {
                            4 => 0,
                            5 => 255,
                            RtEncoder.SWIZZLE_DEFAULT => rgba[i],
                            _ => rgba[s],
                        };
                    }
                }
            }
            return outBytes;
        }

        [Fact]
        public void NumCompsSwizzleAndPitchMatchExpandedRgba()
        {
            var r = new XorShift64Star(0xfeed_beef_cafe_0001ul);
            (byte s0, byte s1, byte s2, byte s3)[] swizzles =
            {
                (0, 1, 2, 3),
                (RtEncoder.SWIZZLE_DEFAULT, RtEncoder.SWIZZLE_DEFAULT, RtEncoder.SWIZZLE_DEFAULT, RtEncoder.SWIZZLE_DEFAULT),
                (3, 2, 1, 0),
                (0, 0, 0, 0),
                (3, 3, 3, 3),
                (0, 1, 2, 1),
                (2, 1, 0, 3),
                (1, 3, 0, 2),
                (4, 4, 4, 4),
                (5, 5, 5, 5),
                (0, 4, 5, 3),
                (RtEncoder.SWIZZLE_DEFAULT, 4, 5, RtEncoder.SWIZZLE_DEFAULT),
                (4, RtEncoder.SWIZZLE_DEFAULT, RtEncoder.SWIZZLE_DEFAULT, 5),
                (5, 0, 4, 4),
            };
            (uint w, uint h)[] dims = { (1u, 1u), (3u, 5u), (4u, 4u), (7u, 9u), (13u, 2u), (21u, 17u) };
            RtEncodeParams defP = RtEncodeParams.CreateDefault();

            foreach (var (w, h) in dims)
            {
                for (uint nc = 1u; nc <= 4u; nc++)
                {
                    foreach (int extra in new[] { 0, 3 })
                    {
                        int pitch = (int)(w * nc) + extra;
                        byte[] src = r.Bytes(pitch * (int)h);
                        uint sp = extra == 0 ? 0u : (uint)pitch;
                        foreach (var (s0, s1, s2, s3) in swizzles)
                        {
                            RtEncodeParams p = defP.WithSwizzle(s0, s1, s2, s3);
                            byte[] rgba = ReferenceRgba(src, w, h, nc, pitch, s0, s1, s2, s3);
                            foreach (RtFormat fmt in Formats)
                            {
                                Assert.Equal(RtEncodeError.None, RtEncoder.OutputSizeInBytes(fmt, w, h, 0u, out long need));
                                byte[] got = new byte[need];
                                got.AsSpan().Fill(Sentinel);
                                Assert.Equal(RtEncodeError.None, RtEncoder.EncodeImage(fmt, src, w, h, nc, sp, got, 0u, in p));
                                byte[] want = Enc(rgba, w, h, 4u, fmt, in defP);
                                Assert.Equal(want, got);
                            }
                        }
                    }
                }
            }
        }

        [Fact]
        public void SwizzleConstantsDefaultAndRejection()
        {
            var r = new XorShift64Star(0x55aa_1234ul);
            byte[] src = r.Bytes(4 * 4 * 4);
            RtEncodeParams defP = RtEncodeParams.CreateDefault();
            byte[] zeros = new byte[4 * 4 * 4];
            byte[] ones = new byte[4 * 4 * 4];
            ones.AsSpan().Fill(255);

            foreach (RtFormat fmt in Formats)
            {
                for (int slot = 0; slot < 4; slot++)
                {
                    for (int vi = 0; vi <= 255; vi++)
                    {
                        byte v = (byte)vi;
                        RtEncodeParams p = defP;
                        p.SetSwizzle(slot, v);
                        byte[] dst = new byte[16];
                        dst.AsSpan().Fill(Sentinel);
                        RtEncodeError res = RtEncoder.EncodeImage(fmt, src, 4u, 4u, 4u, 0u, dst, 0u, in p);
                        if (v <= 5 || v == RtEncoder.SWIZZLE_DEFAULT)
                        {
                            Assert.Equal(RtEncodeError.None, res);
                        }
                        else
                        {
                            Assert.Equal(RtEncodeError.Swizzle, res);
                            Assert.All(dst, b => Assert.Equal(Sentinel, b));
                        }
                    }
                }

                for (uint nc = 1u; nc <= 4u; nc++)
                {
                    ReadOnlySpan<byte> s = src.AsSpan(0, (int)(4u * 4u * nc));
                    RtEncodeParams pDef = defP.WithSwizzle(RtEncoder.SWIZZLE_DEFAULT, RtEncoder.SWIZZLE_DEFAULT, RtEncoder.SWIZZLE_DEFAULT, RtEncoder.SWIZZLE_DEFAULT);
                    RtEncodeParams pId = defP.WithSwizzle(0, 1, 2, 3);
                    Assert.Equal(Enc(s, 4u, 4u, nc, fmt, in pDef), Enc(s, 4u, 4u, nc, fmt, in pId));

                    RtEncodeParams pZero = defP.WithSwizzle(RtEncoder.SWIZZLE_ZERO, RtEncoder.SWIZZLE_ZERO, RtEncoder.SWIZZLE_ZERO, RtEncoder.SWIZZLE_ZERO);
                    RtEncodeParams pOne = defP.WithSwizzle(RtEncoder.SWIZZLE_ONE, RtEncoder.SWIZZLE_ONE, RtEncoder.SWIZZLE_ONE, RtEncoder.SWIZZLE_ONE);
                    Assert.Equal(Enc(zeros, 4u, 4u, 4u, fmt, in defP), Enc(s, 4u, 4u, nc, fmt, in pZero));
                    Assert.Equal(Enc(ones, 4u, 4u, 4u, fmt, in defP), Enc(s, 4u, 4u, nc, fmt, in pOne));
                }
            }
        }

        [Fact]
        public void AlphaConst255IsStructural()
        {
            static bool Check(uint nc, byte s0, byte s1, byte s2, byte s3)
            {
                RtEncodeParams p = RtEncodeParams.CreateDefault().WithSwizzle(s0, s1, s2, s3);
                Assert.Equal(RtEncodeError.None, RtEncoder.ValidateForTests(RtFormat.Bc7Rgba, 64, 2u, 2u, nc, 0u, 0u, in p, out bool a255));
                return a255;
            }

            Assert.True(Check(1u, 0, 1, 2, 3));
            Assert.True(Check(3u, 0, 1, 2, 3));
            Assert.True(Check(1u, RtEncoder.SWIZZLE_DEFAULT, RtEncoder.SWIZZLE_DEFAULT, RtEncoder.SWIZZLE_DEFAULT, RtEncoder.SWIZZLE_DEFAULT));
            Assert.True(Check(3u, RtEncoder.SWIZZLE_DEFAULT, RtEncoder.SWIZZLE_DEFAULT, RtEncoder.SWIZZLE_DEFAULT, RtEncoder.SWIZZLE_DEFAULT));
            Assert.True(Check(3u, 2, 2, 2, 3));
            Assert.False(Check(3u, 0, 1, 3, 0));
            Assert.False(Check(1u, 3, 3, 3, 0));
            Assert.False(Check(2u, 0, 1, 2, 3));
            Assert.False(Check(4u, 0, 1, 2, 3));
            Assert.False(Check(2u, RtEncoder.SWIZZLE_DEFAULT, RtEncoder.SWIZZLE_DEFAULT, RtEncoder.SWIZZLE_DEFAULT, RtEncoder.SWIZZLE_DEFAULT));
            Assert.False(Check(4u, RtEncoder.SWIZZLE_DEFAULT, RtEncoder.SWIZZLE_DEFAULT, RtEncoder.SWIZZLE_DEFAULT, RtEncoder.SWIZZLE_DEFAULT));

            for (uint nc = 1u; nc <= 4u; nc++)
            {
                Assert.True(Check(nc, 0, 1, 2, RtEncoder.SWIZZLE_ONE));
                Assert.True(Check(nc, RtEncoder.SWIZZLE_DEFAULT, RtEncoder.SWIZZLE_DEFAULT, RtEncoder.SWIZZLE_DEFAULT, RtEncoder.SWIZZLE_ONE));
                Assert.False(Check(nc, 0, 1, 2, RtEncoder.SWIZZLE_ZERO));
            }
        }

        [Fact]
        public void RgbAndRgbaPathsAgreeOnOpaqueInput()
        {
            var r = new XorShift64Star(42ul);
            uint[] flagSets =
            {
                Bc7Flags.C_PACK_BC7_FLAG_DEFAULT,
                Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL,
                Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_NON_ANALYTICAL,
                0u,
                Bc7Flags.C_PACK_BC7_FLAG_DEFAULT | Bc7Flags.C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA,
            };

            Span<ColorRgba> px = stackalloc ColorRgba[16];
            Span<byte> a = stackalloc byte[16];
            Span<byte> b = stackalloc byte[16];

            foreach (uint flags in flagSets)
            {
                for (int n = 0; n < 300; n++)
                {
                    for (int i = 0; i < 16; i++)
                        px[i] = new ColorRgba(unchecked((byte)r.Next()), unchecked((byte)r.Next()), unchecked((byte)r.Next()), 255);

                    Bc7fAnalytical.FastPackBc7AutoRgb(a, px, flags);
                    Bc7fAnalytical.FastPackBc7AutoRgba(b, px, flags);
                    Assert.True(a.SequenceEqual(b));
                }

                const uint w = 23u, h = 19u;
                byte[] rgb = r.Bytes((int)(w * h * 3u));
                byte[] rgba = new byte[w * h * 4u];
                for (int i = 0; i < (int)(w * h); i++)
                {
                    rgba[i * 4 + 0] = rgb[i * 3 + 0];
                    rgba[i * 4 + 1] = rgb[i * 3 + 1];
                    rgba[i * 4 + 2] = rgb[i * 3 + 2];
                    rgba[i * 4 + 3] = 255;
                }
                RtEncodeParams p = RtEncodeParams.CreateDefault().WithBc7fFlags(flags);
                Assert.Equal(Enc(rgb, w, h, 3u, RtFormat.Bc7Rgba, in p), Enc(rgba, w, h, 4u, RtFormat.Bc7Rgba, in p));
            }
        }

        private static (byte[] Padded, uint Pw, uint Ph) PadByReplication(byte[] src, uint w, uint h, uint nc)
        {
            var (pw, ph) = RtEncoder.PaddedDimensions(w, h);
            int nci = (int)nc;
            byte[] outBytes = new byte[pw * ph * nc];
            int dstPos = 0;
            for (int y = 0; y < (int)ph; y++)
            {
                int sy = Math.Min(y, (int)h - 1);
                for (int x = 0; x < (int)pw; x++)
                {
                    int sx = Math.Min(x, (int)w - 1);
                    int o = (sy * (int)w + sx) * nci;
                    Buffer.BlockCopy(src, o, outBytes, dstPos, nci);
                    dstPos += nci;
                }
            }
            return (outBytes, pw, ph);
        }

        [Fact]
        public void PaddedCopyEncodesIdentically()
        {
            var r = new XorShift64Star(7ul);
            (uint w, uint h)[] dims = { (1u, 1u), (2u, 3u), (5u, 5u), (6u, 1u), (13u, 22u), (33u, 31u), (4u, 7u) };
            (byte s0, byte s1, byte s2, byte s3)[] swizzles = { (0, 1, 2, 3), (3, 0, 1, 2) };

            foreach (var (w, h) in dims)
            {
                for (uint nc = 1u; nc <= 4u; nc++)
                {
                    byte[] src = r.Bytes((int)(w * h * nc));
                    var (padded, pw, ph) = PadByReplication(src, w, h, nc);
                    foreach (RtFormat fmt in Formats)
                    {
                        foreach (var (s0, s1, s2, s3) in swizzles)
                        {
                            RtEncodeParams p = RtEncodeParams.CreateDefault().WithSwizzle(s0, s1, s2, s3);
                            Assert.Equal(Enc(src, w, h, nc, fmt, in p), Enc(padded, pw, ph, nc, fmt, in p));
                        }
                    }
                }
            }
        }

        [Fact]
        public void HugeSides16384And16385()
        {
            RtEncodeParams p = RtEncodeParams.CreateDefault();
            (uint w, uint h)[] dims = { (16384u, 1u), (16385u, 1u), (1u, 16384u), (1u, 16385u), (16385u, 5u) };
            foreach (var (w, h) in dims)
            {
                var r = new XorShift64Star((ulong)w * 3ul + (ulong)h);
                byte[] src = r.Bytes((int)(w * h));
                foreach (RtFormat fmt in Formats)
                {
                    byte[] a = Enc(src, w, h, 1u, fmt, in p);
                    Assert.Equal((int)(DivCeil4(w) * DivCeil4(h) * 16u), a.Length);
                    if (w == 16385u && h == 1u)
                    {
                        byte[] b = Enc(src.AsSpan(16384), 1u, 1u, 1u, fmt, in p);
                        Assert.True(a.AsSpan(a.Length - 16, 16).SequenceEqual(b));
                    }
                }
            }
        }

        [Fact]
        public void BandRuleMatchesCpp()
        {
            Assert.Null(RtEncoder.BlockRowsPerBand(8u, 8u, 4u));
            Assert.Null(RtEncoder.BlockRowsPerBand(33u, 31u, 4u));
            Assert.Null(RtEncoder.BlockRowsPerBand(1000u, 1000u, 1u));
            Assert.Null(RtEncoder.BlockRowsPerBand(1000u, 1000u, 0u));
            Assert.Null(RtEncoder.BlockRowsPerBand(1024u, 1u, 8u));
            Assert.Equal(4u, RtEncoder.BlockRowsPerBand(32u, 32u, 2u));
            Assert.Equal(2u, RtEncoder.BlockRowsPerBand(32u, 32u, 4u));
            Assert.Equal(2u, RtEncoder.BlockRowsPerBand(32u, 32u, 16u));
            Assert.Equal(1u, RtEncoder.BlockRowsPerBand(64u, 16u, 8u));
            Assert.Equal(16u, RtEncoder.BlockRowsPerBand(256u, 256u, 4u));
            Assert.Equal(4u, RtEncoder.BlockRowsPerBand(64u, 64u, 4u));
            Assert.Equal(1u, RtEncoder.BlockRowsPerBand(64u, 64u, 64u));
            Assert.Equal(1u, RtEncoder.BlockRowsPerBand(1024u, 16u, 4u));
            Assert.Equal(25u, RtEncoder.BlockRowsPerBand(1024u, 100_000u, 5000u));
            Assert.Equal(25u, RtEncoder.BlockRowsPerBand(1024u, 100_000u, 1024u));
            Assert.Null(RtEncoder.BlockRowsPerBand(1u, 1000u, 8u));
            Assert.Equal(64u, RtEncoder.BlockRowsPerBand(1u, 1024u, 8u));
            Assert.Equal(1u, RtEncoder.BlockRowsPerBand(uint.MaxValue, 2u, 8u));
        }

        [Fact]
        public void ThreadsAndParallelForGiveIdenticalBytes()
        {
            var r = new XorShift64Star(99ul);
#if DEBUG
            (uint w, uint h, uint nc)[] sizes = { (256u, 256u, 4u), (4096u, 64u, 3u), (300u, 257u, 2u) };
#else
            (uint w, uint h, uint nc)[] sizes = { (256u, 256u, 4u), (4096u, 64u, 3u), (1024u, 1024u, 4u), (1024u, 1024u, 1u), (300u, 257u, 2u) };
#endif
            int[] threadCounts = { 1, 2, 4, 0, 3, 64, 2000, int.MaxValue };

            foreach (var (w, h, nc) in sizes)
            {
                byte[] src = r.Bytes((int)(w * h * nc));
                int nbx = (int)DivCeil4(w);
                int nby = (int)DivCeil4(h);
                int rowb = nbx * 16;
                uint pitch = (uint)(nbx + 1);
                int pb = (int)pitch * 16;

                foreach (RtFormat fmt in Formats)
                {
                    foreach (uint flags in new[] { Bc7Flags.C_PACK_BC7_FLAG_DEFAULT, Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL })
                    {
                        RtEncodeParams p1 = RtEncodeParams.CreateDefault().WithBc7fFlags(flags).WithAstcBc7fFlags(flags);
                        byte[] serial = Enc(src, w, h, nc, fmt, in p1);
                        Assert.Equal(RtEncodeError.None, RtEncoder.OutputSizeInBytes(fmt, w, h, pitch, out long needPadded));

                        foreach (int threads in threadCounts)
                        {
                            RtEncodeParams p = p1.WithThreads(threads);

                            // Span overload with padded pitch and sentinels between rows & trailing
                            byte[] dst = new byte[needPadded + 16];
                            dst.AsSpan().Fill(Sentinel);
                            Assert.Equal(RtEncodeError.None, RtEncoder.EncodeImage(fmt, src.AsSpan(), w, h, nc, 0u, dst.AsSpan(), pitch, in p));
                            for (int by = 0; by < nby; by++)
                            {
                                Assert.True(dst.AsSpan(by * pb, rowb).SequenceEqual(serial.AsSpan(by * rowb, rowb)));
                                if (by + 1 < nby)
                                {
                                    for (int k = by * pb + rowb; k < (by + 1) * pb; k++)
                                        Assert.Equal(Sentinel, dst[k]);
                                }
                            }
                            for (int k = (int)needPadded; k < dst.Length; k++)
                                Assert.Equal(Sentinel, dst[k]);

                            // Memory / byte[] overload (zero-copy)
                            byte[] dstMem = new byte[serial.Length];
                            dstMem.AsSpan().Fill(Sentinel);
                            Assert.Equal(RtEncodeError.None, RtEncoder.EncodeImage(fmt, src, 0, src.Length, w, h, nc, 0u, dstMem, 0, dstMem.Length, 0u, in p));
                            Assert.Equal(serial, dstMem);
                        }

                        // Custom ParallelFor scheduler hook (reverse-order parallel dispatch to prove order-independence!)
                        int dispatchCalls = 0;
                        int totalBandsExecuted = 0;
                        RtEncodeParams pCustom = p1.WithThreads(4).WithParallelFor((bandCount, body) =>
                        {
                            Interlocked.Increment(ref dispatchCalls);
                            Parallel.For(0, bandCount, idx =>
                            {
                                int rev = bandCount - 1 - idx;
                                body(rev);
                                Interlocked.Increment(ref totalBandsExecuted);
                            });
                        });

                        byte[] dstCustomMem = new byte[serial.Length];
                        dstCustomMem.AsSpan().Fill(Sentinel);
                        Assert.Equal(RtEncodeError.None, RtEncoder.EncodeImage(fmt, src.AsMemory(), w, h, nc, 0u, dstCustomMem.AsMemory(), 0u, in pCustom));
                        Assert.Equal(serial, dstCustomMem);
                        Assert.Equal(1, dispatchCalls);
                        Assert.True(totalBandsExecuted >= 2);

                        // Also test custom ParallelFor through the Span overload
                        byte[] dstCustomSpan = new byte[needPadded + 16];
                        dstCustomSpan.AsSpan().Fill(Sentinel);
                        Assert.Equal(RtEncodeError.None, RtEncoder.EncodeImage(fmt, src.AsSpan(), w, h, nc, 0u, dstCustomSpan.AsSpan(), pitch, in pCustom));
                        Assert.Equal(2, dispatchCalls);
                        for (int by = 0; by < nby; by++)
                        {
                            Assert.True(dstCustomSpan.AsSpan(by * pb, rowb).SequenceEqual(serial.AsSpan(by * rowb, rowb)));
                            if (by + 1 < nby)
                            {
                                for (int k = by * pb + rowb; k < (by + 1) * pb; k++)
                                    Assert.Equal(Sentinel, dstCustomSpan[k]);
                            }
                        }
                        for (int k = (int)needPadded; k < dstCustomSpan.Length; k++)
                            Assert.Equal(Sentinel, dstCustomSpan[k]);
                    }
                }
            }
        }

        [Fact]
        public void EveryFlagBitEncodes()
        {
            var r = new XorShift64Star(3ul);
            byte[] src = r.Bytes(9 * 7 * 4);
            for (int bit = 0; bit < 15; bit++)
            {
                uint f = 1u << bit;
                if ((f & Bc7Flags.C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB) != 0u)
                    f |= Bc7Flags.C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB;
                if ((f & Bc7Flags.C_PACK_BC7_FLAG_NON_ANALYTICAL_RGB) != 0u)
                    f |= Bc7Flags.C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB;
                if ((f & Bc7Flags.C_PACK_BC7_FLAG_NON_ANALYTICAL_RGBA) != 0u)
                    f |= Bc7Flags.C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA;

                foreach (RtFormat fmt in Formats)
                {
                    foreach (bool exact in new[] { false, true })
                    {
                        RtEncodeParams p = RtEncodeParams.CreateDefault()
                            .WithBc7fFlags(f)
                            .WithAstcBc7fFlags(f)
                            .WithBc7ExactOpaqueAlpha(exact);
                        _ = Enc(src, 9u, 7u, 4u, fmt, in p);
                    }
                }
            }
        }

        [Fact]
        public void ExactOpaqueAlphaOrsTheFlag()
        {
            var r = new XorShift64Star(11ul);
            byte[] src = r.Bytes(8 * 8 * 3);
            RtEncodeParams pa = RtEncodeParams.CreateDefault().WithBc7ExactOpaqueAlpha(true);
            RtEncodeParams pb = RtEncodeParams.CreateDefault()
                .WithBc7fFlags(Bc7Flags.C_PACK_BC7_FLAG_DEFAULT | Bc7Flags.C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA);
            Assert.Equal(Enc(src, 8u, 8u, 3u, RtFormat.Bc7Rgba, in pa), Enc(src, 8u, 8u, 3u, RtFormat.Bc7Rgba, in pb));
        }

        [Fact]
        public void DisplayMessagesAreDistinct()
        {
            (RtEncodeError err, string key)[] all =
            {
                (RtEncodeError.Unsupported, "isn't supported"),
                (RtEncodeError.ZeroSize, "width or height is 0"),
                (RtEncodeError.NumComps, "num_comps"),
                (RtEncodeError.Swizzle, "swizzle"),
                (RtEncodeError.Bc7fFlags, "bc7f_flags"),
                (RtEncodeError.AstcBc7fFlags, "astc_bc7f_flags"),
                (RtEncodeError.SrcPitch, "src_row_pitch_in_bytes"),
                (RtEncodeError.SrcSizeOverflow, "source image's size"),
                (RtEncodeError.SrcTooSmall, "source slice"),
                (RtEncodeError.DstPitch, "dst_row_pitch_in_blocks"),
                (RtEncodeError.DstBlocksOverflow, "in blocks"),
                (RtEncodeError.DstSizeOverflow, "in bytes"),
                (RtEncodeError.DstTooSmall, "dst is too small"),
            };
            var seen = new HashSet<string>(StringComparer.Ordinal);
            foreach (var (err, key) in all)
            {
                string msg = RtEncoder.GetErrorMessage(err);
                Assert.Contains(key, msg, StringComparison.Ordinal);
                Assert.True(seen.Add(msg), $"Duplicate error message for {err}: {msg}");
            }
            Assert.DoesNotContain("astc", RtEncoder.GetErrorMessage(RtEncodeError.Bc7fFlags), StringComparison.Ordinal);
        }

        [Fact]
        public void BuilderMethods()
        {
            Action<int, Action<int>> hook = (n, body) =>
            {
                for (int i = 0; i < n; i++)
                    body(i);
            };
            RtEncodeParams p = RtEncodeParams.CreateDefault()
                .WithSwizzle(3, 2, 1, 0)
                .WithBc7fFlags(5u)
                .WithAstcBc7fFlags(7u)
                .WithBc7ExactOpaqueAlpha(true)
                .WithThreads(9)
                .WithParallelFor(hook);

            Assert.Equal(((byte)3, (byte)2, (byte)1, (byte)0), p.Swizzle);
            Assert.Equal(5u, p.Bc7fFlags);
            Assert.Equal(7u, p.AstcBc7fFlags);
            Assert.True(p.Bc7ExactOpaqueAlpha);
            Assert.Equal(9, p.Threads);
            Assert.Same(hook, p.ParallelFor);

            RtEncodeParams q = p;
            q.SetHighQuality(true);
            Assert.Equal(q, p.WithHighQuality(true));
            Assert.Equal(Bc7Flags.C_PACK_BC7_FLAG_DEFAULT, p.WithHighQuality(false).Bc7fFlags);
        }

        // =====================================================================
        // Golden tests against ALL 2,028 C++ oracle vectors in
        // rust/rt-encode/tests/golden_cpp.txt (1-to-1 mirror of golden.rs)
        // =====================================================================

        private static string FindRepoRoot([CallerFilePath] string sourceFile = "")
        {
            foreach (string? start in new[] { Path.GetDirectoryName(sourceFile), AppContext.BaseDirectory, Directory.GetCurrentDirectory() })
            {
                string? dir = start;
                while (!string.IsNullOrEmpty(dir))
                {
                    if (File.Exists(Path.Combine(dir, "rust", "rt-encode", "tests", "golden_cpp.txt")))
                        return dir;
                    dir = Directory.GetParent(dir)?.FullName;
                }
            }
            throw new InvalidOperationException("Could not locate basis_universal repository root containing rust/rt-encode/tests/golden_cpp.txt");
        }

        private static List<(uint CaseIndex, bool Ok, ulong Hash)> LoadGolden()
        {
            string path = Path.Combine(FindRepoRoot(), "rust", "rt-encode", "tests", "golden_cpp.txt");
            var list = new List<(uint, bool, ulong)>(2048);
            foreach (string line in File.ReadLines(path))
            {
                if (line.Length == 0 || line[0] == '#' || string.IsNullOrWhiteSpace(line))
                    continue;
                string[] parts = line.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries);
                Assert.Equal(3, parts.Length);
                uint idx = uint.Parse(parts[0], NumberStyles.None, CultureInfo.InvariantCulture);
                bool ok = string.Equals(parts[1], "1", StringComparison.Ordinal);
                ulong hash = ulong.Parse(parts[2], NumberStyles.HexNumber, CultureInfo.InvariantCulture);
                list.Add((idx, ok, hash));
            }
            Assert.Equal(2028, list.Count);
            return list;
        }

        private static uint GenFlags(ref Pcg32 r)
        {
            uint idx = r.Next() % 8u;
            switch (idx)
            {
                case 0u: return Bc7Flags.C_PACK_BC7_FLAG_DEFAULT;
                case 1u: return Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL;
                case 2u: return Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_NON_ANALYTICAL;
                case 3u: return Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_FASTEST;
                case 4u: return Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_FASTER;
                case 5u: return Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_FAST;
                case 6u: return 0u;
                default:
                {
                    uint f = r.Next() & 0x7FFFu;
                    if ((f & 4u) != 0u) f |= 1u;
                    if ((f & 1024u) != 0u) f |= 256u;
                    if ((f & 2048u) != 0u) f |= 512u;
                    return f;
                }
            }
        }

        private sealed class GoldenCase
        {
            public RtFormat Format;
            public uint W, H, Nc, SrcPitch, DstPitch;
            public RtEncodeParams Params;
            public byte[] Src = Array.Empty<byte>();
            public int DstBytes;
            public int BufBytes;
            public RtEncodeError Expect;
        }

        private static readonly byte[][] SwzTable2M =
        {
            new byte[] { 0xFF, 0xFF, 0xFF, 0xFF },
            new byte[] { 4, 0, 5, 3 },
            new byte[] { 0xFF, 4, 5, 0xFF },
            new byte[] { 0, 1, 2, 5 },
            new byte[] { 0, 1, 2, 4 },
            new byte[] { 5, 5, 5, 5 },
            new byte[] { 4, 4, 4, 4 },
            new byte[] { 5, 4, 0xFF, 1 },
        };

        private static GoldenCase GenCase(uint caseIndex)
        {
            unchecked
            {
                var r = new Pcg32((ulong)caseIndex * 2_654_435_761ul + 1ul);
                uint fmtSel = r.Next() % 2u;
                bool big = (r.Next() % 8u) == 0u;
                uint w = big ? (1u + r.Next() % 300u) : (1u + r.Next() % 40u);
                uint h = big ? (1u + r.Next() % 300u) : (1u + r.Next() % 40u);
                uint nc = 1u + r.Next() % 4u;

                if (caseIndex >= 1_000_000u && caseIndex < 2_000_000u)
                {
                    uint k = (caseIndex - 1_000_000u) % 4u;
                    w = k switch { 0u => 512u, 1u => 1024u, 2u => 4096u, _ => 257u };
                    h = k switch { 0u => 512u, 1u => 1024u, 2u => 64u, _ => 1031u };
                }
                else if (caseIndex >= 2_000_000u)
                {
                    uint k = caseIndex - 2_000_000u;
                    fmtSel = k & 1u;
                    nc = 1u + ((k >> 1) & 3u);
                    w = 1u + (r.Next() % 32u);
                    h = 1u + (r.Next() % 32u);
                }

                RtEncodeParams p = RtEncodeParams.CreateDefault();
                uint swzClass = r.Next() % 5u;
                switch (swzClass)
                {
                    case 0u:
                        break;
                    case 1u:
                        for (int i = 0; i < 4; i++)
                            p.SetSwizzle(i, (byte)(r.Next() % 4u));
                        break;
                    case 2u:
                    {
                        byte c = (byte)(r.Next() % 4u);
                        p = p.WithSwizzle(c, c, c, c);
                        break;
                    }
                    case 3u:
                        p = p.WithSwizzle(3, 2, 1, 0);
                        break;
                    default:
                        for (int i = 0; i < 3; i++)
                            p.SetSwizzle(i, (byte)(r.Next() % 4u));
                        p.Swizzle3 = 3;
                        break;
                }

                if (caseIndex >= 2_000_000u)
                {
                    uint k = caseIndex - 2_000_000u;
                    int si = (int)(k < 8u ? (k >> 2) : (k - 8u));
                    byte[] sw = SwzTable2M[si % 8];
                    p = p.WithSwizzle(sw[0], sw[1], sw[2], sw[3]);
                }

                uint rowBytes = w * nc;
                uint srcPitch = 0u;
                if ((r.Next() % 2u) != 0u)
                    srcPitch = rowBytes + r.Next() % 9u;

                uint nbx = DivCeil4(w);
                uint nby = DivCeil4(h);
                uint dstPitch = 0u;
                uint dsel = r.Next() % 3u;
                if (dsel == 1u)
                    dstPitch = nbx;
                else if (dsel == 2u)
                    dstPitch = nbx + 1u + r.Next() % 4u;

                p.Bc7fFlags = GenFlags(ref r);
                p.AstcBc7fFlags = GenFlags(ref r);
                p.Bc7ExactOpaqueAlpha = (r.Next() % 4u) == 0u;
                if ((r.Next() % 6u) == 0u)
                {
                    bool hq = (r.Next() % 2u) != 0u;
                    p.SetHighQuality(hq);
                }

                uint content = r.Next() % 5u;
                uint[] vals = new uint[4];
                for (int i = 0; i < 4; i++)
                    vals[i] = r.Next() & 255u;
                uint ga = r.Next() % 16u;
                uint gb = r.Next() % 16u;

                uint pitchEff = srcPitch != 0u ? srcPitch : rowBytes;
                int srcSize = (int)((ulong)(h - 1u) * pitchEff + rowBytes);
                byte[] src = new byte[srcSize];
                for (int k = 0; k < srcSize; k++)
                {
                    uint y = (uint)(k / (int)pitchEff);
                    uint xb = (uint)(k % (int)pitchEff);
                    uint x = xb / nc;
                    int ch = (int)(xb % nc);
                    uint v = content switch
                    {
                        0u => r.Next() & 255u,
                        1u => vals[ch],
                        2u => ((nc == 2u && ch == 1) || (nc == 4u && ch == 3))
                            ? ((r.Next() & 0u) | 255u) // consume draw identically!
                            : (r.Next() & 255u),
                        3u => (x * ga + y * gb + (uint)ch * 40u) & 255u,
                        _ => (vals[ch] + (r.Next() % 5u)) & 255u,
                    };
                    src[k] = (byte)v;
                }

                uint dstPitchEff = dstPitch != 0u ? dstPitch : nbx;
                uint needed = (nby - 1u) * dstPitchEff + nbx;
                uint bufBlocks = needed;

                uint fault = (caseIndex < 2_000_000u && (r.Next() % 10u) == 0u) ? (1u + r.Next() % 10u) : 0u;
                RtEncodeError expect = RtEncodeError.None;
                switch (fault)
                {
                    case 1u:
                        w = 0u;
                        expect = RtEncodeError.ZeroSize;
                        break;
                    case 2u:
                        h = 0u;
                        expect = RtEncodeError.ZeroSize;
                        break;
                    case 3u:
                        nc = 0u;
                        expect = RtEncodeError.NumComps;
                        break;
                    case 4u:
                        nc = 5u;
                        expect = RtEncodeError.NumComps;
                        break;
                    case 5u:
                    {
                        int i = (int)(r.Next() % 4u);
                        uint v = 4u + r.Next() % 252u;
                        p.SetSwizzle(i, (byte)v);
                        if (v > 5u && v != 0xFFu)
                            expect = RtEncodeError.Swizzle;
                        break;
                    }
                    case 6u:
                    {
                        int b = (int)(15u + r.Next() % 17u);
                        p.Bc7fFlags |= 1u << b;
                        expect = RtEncodeError.Bc7fFlags;
                        break;
                    }
                    case 7u:
                        p.AstcBc7fFlags = 4u;
                        expect = RtEncodeError.AstcBc7fFlags;
                        break;
                    case 8u:
                        if (rowBytes >= 2u)
                        {
                            srcPitch = rowBytes - 1u;
                            expect = RtEncodeError.SrcPitch;
                        }
                        break;
                    case 9u:
                        if (nbx >= 2u)
                        {
                            dstPitch = nbx - 1u;
                            expect = RtEncodeError.DstPitch;
                        }
                        break;
                    case 10u:
                        bufBlocks = needed - 1u;
                        expect = RtEncodeError.DstTooSmall;
                        break;
                }

                return new GoldenCase
                {
                    Format = fmtSel != 0u ? RtFormat.AstcLdr4x4Rgba : RtFormat.Bc7Rgba,
                    W = w,
                    H = h,
                    Nc = nc,
                    SrcPitch = srcPitch,
                    DstPitch = dstPitch,
                    Params = p,
                    Src = src,
                    DstBytes = (int)needed * 16 + 32,
                    BufBytes = (int)bufBlocks * 16,
                    Expect = expect,
                };
            }
        }

        private static (bool Ok, ulong Hash) RunGoldenCase(GoldenCase c, int threads, bool alsoCheckMemory = false)
        {
            byte[] dst = new byte[c.DstBytes];
            dst.AsSpan().Fill(Sentinel);
            RtEncodeParams p = c.Params.WithThreads(threads);
            RtEncodeError res = RtEncoder.EncodeImage(c.Format, c.Src, c.W, c.H, c.Nc, c.SrcPitch, dst.AsSpan(0, c.BufBytes), c.DstPitch, in p);
            Assert.Equal(c.Expect, res);
            if (res != RtEncodeError.None)
            {
                for (int i = 0; i < dst.Length; i++)
                    Assert.True(dst[i] == Sentinel, "dst written on error");
            }

            if (alsoCheckMemory)
            {
                byte[] dstMem = new byte[c.DstBytes];
                dstMem.AsSpan().Fill(Sentinel);
                RtEncodeError resMem = RtEncoder.EncodeImage(
                    c.Format,
                    new ReadOnlyMemory<byte>(c.Src),
                    c.W,
                    c.H,
                    c.Nc,
                    c.SrcPitch,
                    new Memory<byte>(dstMem, 0, c.BufBytes),
                    c.DstPitch,
                    in p);
                Assert.Equal(res, resMem);
                Assert.Equal(dst, dstMem);
            }

            bool ok = res == RtEncodeError.None;
            return (ok, Fnv1a64(dst) ^ (ok ? 1ul : 0ul));
        }

        [Fact]
        public void GoldenRandomCasesMatchCpp()
        {
            List<(uint CaseIndex, bool Ok, ulong Hash)> all = LoadGolden();
            int smallCount = 0;
            int accepted = 0;
            int rejected = 0;
            foreach (var (idx, ok, hash) in all)
            {
                if (idx >= 1_000_000u)
                    continue;
                smallCount++;
                GoldenCase c = GenCase(idx);
                foreach (int threads in new[] { 1, 4 })
                {
                    var got = RunGoldenCase(c, threads);
                    Assert.True(
                        got.Ok == ok && got.Hash == hash,
                        FormattableString.Invariant($"case {idx} threads {threads}: got ({got.Ok}, {got.Hash:x16}), want ({ok}, {hash:x16})"));
                }
                if (ok) accepted++; else rejected++;
            }
            Assert.Equal(2000, smallCount);
            Assert.Equal(1815, accepted);
            Assert.Equal(185, rejected);
        }

        [Fact]
        public void GoldenBandingSizesMatchCpp()
        {
            List<(uint CaseIndex, bool Ok, ulong Hash)> all = LoadGolden();
            int bigCount = 0;
            foreach (var (idx, ok, hash) in all)
            {
                if (idx < 1_000_000u || idx >= 2_000_000u)
                    continue;
                bigCount++;
                GoldenCase c = GenCase(idx);
                foreach (int threads in new[] { 1, 4, 0 })
                {
                    var got = RunGoldenCase(c, threads, alsoCheckMemory: true);
                    Assert.True(
                        got.Ok == ok && got.Hash == hash,
                        FormattableString.Invariant($"case {idx} threads {threads}: got ({got.Ok}, {got.Hash:x16}), want ({ok}, {hash:x16})"));
                }
            }
            Assert.Equal(12, bigCount);
        }

        [Fact]
        public void GoldenSwizzleConstantsMatchCpp()
        {
            List<(uint CaseIndex, bool Ok, ulong Hash)> all = LoadGolden();
            int swzCount = 0;
            foreach (var (idx, ok, hash) in all)
            {
                if (idx < 2_000_000u)
                    continue;
                swzCount++;
                Assert.True(ok, FormattableString.Invariant($"swizzle golden case {idx} expected ok"));
                GoldenCase c = GenCase(idx);
                foreach (int threads in new[] { 1, 4 })
                {
                    var got = RunGoldenCase(c, threads);
                    Assert.True(
                        got.Ok == ok && got.Hash == hash,
                        FormattableString.Invariant($"case {idx} threads {threads}: got ({got.Ok}, {got.Hash:x16}), want ({ok}, {hash:x16})"));
                }
            }
            Assert.Equal(16, swzCount);
        }

        [Fact]
        public void OverlapAndAliasingAreBitExactAcrossOverloadsAndThreads()
        {
            // Cover small serial in-place (8x8x1), banding in-place (128x128x1 & 128x128x4), partial overlap, and disjoint shared arena.
            (RtFormat fmt, uint w, uint h, uint nc)[] cases =
            {
                (RtFormat.Bc7Rgba, 8u, 8u, 1u),
                (RtFormat.AstcLdr4x4Rgba, 8u, 8u, 4u),
                (RtFormat.Bc7Rgba, 128u, 128u, 1u),
                (RtFormat.Bc7Rgba, 128u, 128u, 4u),
                (RtFormat.AstcLdr4x4Rgba, 128u, 128u, 4u),
            };

            foreach (var (fmt, w, h, nc) in cases)
            {
                int srcBytes = checked((int)(w * h * nc));
                int dstBytes = checked((int)(((w + 3u) / 4u) * ((h + 3u) / 4u) * 16u));
                byte[] srcOrig = new byte[srcBytes];
                for (int i = 0; i < srcBytes; i++)
                    srcOrig[i] = unchecked((byte)(i * 37 + (i >> 5) * 13 + 7));

                byte[] refDst = new byte[dstBytes];
                RtEncodeParams pRef = RtEncodeParams.CreateDefault().WithThreads(1);
                Assert.Equal(RtEncodeError.None, RtEncoder.EncodeImage(fmt, srcOrig, w, h, nc, 0u, refDst, 0u, in pRef));

                int arenaSize = Math.Max(srcBytes, dstBytes) + 64;
                int[] dstOffsets = { 0, 16, 32 };
                foreach (int dstOfs in dstOffsets)
                {
                    foreach (int threads in new[] { 1, 4 })
                    {
                        RtEncodeParams p = RtEncodeParams.CreateDefault().WithThreads(threads);

                        // Span overload with overlapping src [0..srcBytes) and dst [dstOfs..dstOfs+dstBytes)
                        byte[] bufSpan = new byte[arenaSize];
                        bufSpan.AsSpan().Fill(Sentinel);
                        srcOrig.CopyTo(bufSpan, 0);
                        Assert.Equal(
                            RtEncodeError.None,
                            RtEncoder.EncodeImage(fmt, bufSpan.AsSpan(0, srcBytes), w, h, nc, 0u, bufSpan.AsSpan(dstOfs, dstBytes), 0u, in p));
                        Assert.True(
                            bufSpan.AsSpan(dstOfs, dstBytes).SequenceEqual(refDst),
                            FormattableString.Invariant($"Span overlap mismatch fmt={fmt} {w}x{h}x{nc} dstOfs={dstOfs} threads={threads}"));

                        // Memory / byte[] slice overload with overlapping src and dst
                        byte[] bufMem = new byte[arenaSize];
                        bufMem.AsSpan().Fill(Sentinel);
                        srcOrig.CopyTo(bufMem, 0);
                        Assert.Equal(
                            RtEncodeError.None,
                            RtEncoder.EncodeImage(fmt, bufMem, 0, srcBytes, w, h, nc, 0u, bufMem, dstOfs, dstBytes, 0u, in p));
                        Assert.True(
                            bufMem.AsSpan(dstOfs, dstBytes).SequenceEqual(refDst),
                            FormattableString.Invariant($"Memory overlap mismatch fmt={fmt} {w}x{h}x{nc} dstOfs={dstOfs} threads={threads}"));
                    }
                }

                // Disjoint slices of the same byte[] arena (zero-copy fast path)
                byte[] sharedDisjoint = new byte[srcBytes + dstBytes];
                srcOrig.CopyTo(sharedDisjoint, 0);
                sharedDisjoint.AsSpan(srcBytes, dstBytes).Fill(Sentinel);
                RtEncodeParams pMt = RtEncodeParams.CreateDefault().WithThreads(4);
                Assert.Equal(
                    RtEncodeError.None,
                    RtEncoder.EncodeImage(fmt, sharedDisjoint, 0, srcBytes, w, h, nc, 0u, sharedDisjoint, srcBytes, dstBytes, 0u, in pMt));
                Assert.True(sharedDisjoint.AsSpan(srcBytes, dstBytes).SequenceEqual(refDst));
            }
        }

        [Fact]
        public void NegativeThreadsAndParallelForContracts()
        {
            const uint w = 128u;
            const uint h = 128u;
            byte[] src = new byte[w * h * 4u];
            for (int i = 0; i < src.Length; i++)
                src[i] = unchecked((byte)(i * 29 + 3));

            int dstBytes = checked((int)((w / 4u) * (h / 4u) * 16u));
            byte[] refDst = new byte[dstBytes];
            RtEncodeParams pSerial = RtEncodeParams.CreateDefault().WithThreads(1);
            Assert.Equal(RtEncodeError.None, RtEncoder.EncodeImage(RtFormat.Bc7Rgba, src, w, h, 4u, 0u, refDst, 0u, in pSerial));

            // Negative Threads (-1, int.MinValue) and Threads == 1 must run serially without invoking ParallelFor.
            foreach (int t in new[] { 1, -1, int.MinValue })
            {
                bool invoked = false;
                byte[] dst = new byte[dstBytes];
                RtEncodeParams p = RtEncodeParams.CreateDefault().WithThreads(t).WithParallelFor((n, body) =>
                {
                    invoked = true;
                    for (int i = 0; i < n; i++) body(i);
                });
                Assert.Equal(RtEncodeError.None, RtEncoder.EncodeImage(RtFormat.Bc7Rgba, src, w, h, 4u, 0u, dst, 0u, in p));
                Assert.False(invoked);
                Assert.Equal(refDst, dst);
            }

            // Custom ParallelFor passing out-of-range bandIndex must throw ArgumentOutOfRangeException and leave Span dst untouched.
            byte[] untouchedDst = new byte[dstBytes];
            untouchedDst.AsSpan().Fill(Sentinel);
            RtEncodeParams pBadLow = RtEncodeParams.CreateDefault().WithThreads(4).WithParallelFor((_, body) => body(-1));
            Assert.Throws<ArgumentOutOfRangeException>(() =>
                RtEncoder.EncodeImage(RtFormat.Bc7Rgba, src.AsSpan(), w, h, 4u, 0u, untouchedDst.AsSpan(), 0u, in pBadLow));
            for (int i = 0; i < untouchedDst.Length; i++)
                Assert.Equal(Sentinel, untouchedDst[i]);

            RtEncodeParams pBadHigh = RtEncodeParams.CreateDefault().WithThreads(4).WithParallelFor((n, body) => body(n));
            Assert.Throws<ArgumentOutOfRangeException>(() =>
                RtEncoder.EncodeImage(RtFormat.Bc7Rgba, src.AsSpan(), w, h, 4u, 0u, untouchedDst.AsSpan(), 0u, in pBadHigh));
            for (int i = 0; i < untouchedDst.Length; i++)
                Assert.Equal(Sentinel, untouchedDst[i]);
        }

        [Fact]
        public void ByteArrayOverloadsAndGuards()
        {
            byte[] src = new byte[4 * 4 * 4];
            for (int i = 0; i < src.Length; i++)
                src[i] = unchecked((byte)(i * 17 + 11));
            byte[] dstRef = new byte[16];
            byte[] dstArr = new byte[16];
            RtEncodeParams p = RtEncodeParams.CreateDefault();

            Assert.Equal(RtEncodeError.None, RtEncoder.EncodeImage(RtFormat.Bc7Rgba, src.AsSpan(), 4u, 4u, 4u, 0u, dstRef.AsSpan(), 0u, in p));
            Assert.Equal(RtEncodeError.None, RtEncoder.EncodeImage(RtFormat.Bc7Rgba, src, 4u, 4u, 4u, 0u, dstArr, 0u, in p));
            Assert.Equal(dstRef, dstArr);

            Assert.Throws<ArgumentNullException>(() =>
                RtEncoder.EncodeImage(RtFormat.Bc7Rgba, (byte[])null!, 4u, 4u, 4u, 0u, dstArr, 0u, in p));
            Assert.Throws<ArgumentNullException>(() =>
                RtEncoder.EncodeImage(RtFormat.Bc7Rgba, src, 4u, 4u, 4u, 0u, (byte[])null!, 0u, in p));
            Assert.Throws<ArgumentNullException>(() =>
                RtEncoder.EncodeImage(RtFormat.Bc7Rgba, (byte[])null!, 0, 0, 4u, 4u, 4u, 0u, dstArr, 0, 16, 0u, in p));
            Assert.Throws<ArgumentNullException>(() =>
                RtEncoder.EncodeImage(RtFormat.Bc7Rgba, src, 0, 64, 4u, 4u, 4u, 0u, (byte[])null!, 0, 0, 0u, in p));
            Assert.Throws<ArgumentOutOfRangeException>(() =>
                RtEncoder.EncodeImage(RtFormat.Bc7Rgba, src, -1, 64, 4u, 4u, 4u, 0u, dstArr, 0, 16, 0u, in p));
            Assert.Throws<ArgumentOutOfRangeException>(() =>
                RtEncoder.EncodeImage(RtFormat.Bc7Rgba, src, 0, 64, 4u, 4u, 4u, 0u, dstArr, 0, 17, 0u, in p));
        }

        [Fact]
        public void DefaultRtEncodeParamsMatchesCreateDefaultAndRoundTripsAllValues()
        {
            RtEncodeParams def = default;
            RtEncodeParams created = RtEncodeParams.CreateDefault();
            Assert.Equal(created, def);
            Assert.Equal(created.GetHashCode(), def.GetHashCode());
            Assert.Equal(RtEncoder.SWIZZLE_DEFAULT, def.Swizzle0);
            Assert.Equal(RtEncoder.SWIZZLE_DEFAULT, def.Swizzle1);
            Assert.Equal(RtEncoder.SWIZZLE_DEFAULT, def.Swizzle2);
            Assert.Equal(RtEncoder.SWIZZLE_DEFAULT, def.Swizzle3);
            Assert.Equal(Bc7Flags.C_PACK_BC7_FLAG_DEFAULT, def.Bc7fFlags);
            Assert.Equal(Bc7Flags.C_PACK_BC7_FLAG_DEFAULT, def.AstcBc7fFlags);
            Assert.False(def.Bc7ExactOpaqueAlpha);
            Assert.Equal(1, def.Threads);
            Assert.Null(def.ParallelFor);

            // Round-trip all 256 byte swizzle values, key flag masks, and int thread values.
            for (int v = 0; v <= 255; v++)
            {
                byte b = (byte)v;
                RtEncodeParams p = default;
                p.Swizzle0 = b;
                p.Swizzle1 = b;
                p.Swizzle2 = b;
                p.Swizzle3 = b;
                Assert.Equal((b, b, b, b), p.Swizzle);
            }

            foreach (uint f in new[] { 0u, 1u, Bc7Flags.C_PACK_BC7_FLAG_DEFAULT, Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL, uint.MaxValue })
            {
                RtEncodeParams p = new RtEncodeParams { Bc7fFlags = f, AstcBc7fFlags = f };
                Assert.Equal(f, p.Bc7fFlags);
                Assert.Equal(f, p.AstcBc7fFlags);
            }

            foreach (int t in new[] { int.MinValue, -5, -1, 0, 1, 2, 8, int.MaxValue })
            {
                RtEncodeParams p = new RtEncodeParams { Threads = t };
                Assert.Equal(t, p.Threads);
            }

            // Encoding with default(RtEncodeParams) produces identical output to CreateDefault() and stays serial.
            const uint w = 128u, h = 128u;
            byte[] src = new byte[w * h * 4u];
            for (int i = 0; i < src.Length; i++)
                src[i] = unchecked((byte)(i * 31 + 7));
            byte[] dstCreate = new byte[(w / 4u) * (h / 4u) * 16u];
            byte[] dstDefault = new byte[dstCreate.Length];

            RtEncodeParams pDef = default;
            pDef.ParallelFor = (_, _) => throw new InvalidOperationException("default(RtEncodeParams) must run serially");
            Assert.Equal(RtEncodeError.None, RtEncoder.EncodeImage(RtFormat.Bc7Rgba, src, w, h, 4u, 0u, dstCreate, 0u, in created));
            Assert.Equal(RtEncodeError.None, RtEncoder.EncodeImage(RtFormat.Bc7Rgba, src, w, h, 4u, 0u, dstDefault, 0u, in pDef));
            Assert.Equal(dstCreate, dstDefault);
        }
    }
}
