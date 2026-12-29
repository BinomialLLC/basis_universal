// Bc7fAstcTests.cs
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
//   - rust/xuastc-dec/src/xuastc/endpoints.rs
//   - rust/xuastc-dec/src/bc7f_astc/tests.rs
//   - rust/xuastc-dec/tests/golden_bc7f_astc_cpp.txt (192 PX + 192 BC7 = 384 C++ oracle vectors)

using System;
using System.Globalization;
using System.IO;
using System.Runtime.CompilerServices;
using System.Text;
using BasisUniversal.AstcHelpers;
using BasisUniversal.Bc7f;
using BasisUniversal.Bc7fAstc;
using Xunit;

namespace BasisUniversal.Tests
{
    public class Bc7fAstcTests
    {
        // =====================================================================
        // Shared test helpers (deterministic xorshift32, CRC-32, hex, ASTC decode)
        // =====================================================================

        private struct XorShift32
        {
            private uint _state;

            public XorShift32(uint seed) => _state = seed;

            public uint Next()
            {
                unchecked
                {
                    _state ^= _state << 13;
                    _state ^= _state >> 17;
                    _state ^= _state << 5;
                    return _state;
                }
            }

            public byte Byte() => (byte)(Next() >> 24);
        }

        private static uint Crc32(ReadOnlySpan<byte> data)
        {
            unchecked
            {
                uint crc = 0xFFFFFFFFu;
                for (int i = 0; i < data.Length; i++)
                {
                    crc ^= data[i];
                    for (int b = 0; b < 8; b++)
                        crc = (crc & 1u) != 0u ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
                }
                return ~crc;
            }
        }

        private static ColorRgba[] DecodeAstc(ReadOnlySpan<byte> astc16)
        {
            var log = new LogAstcBlock();
            AstcError uerr = Unpack.UnpackBlock(astc16, log, 4u, 4u, true);
            Assert.Equal(AstcError.None, uerr);
            byte[] rgba = new byte[64];
            AstcError derr = Decode.DecodeBlock(log, PixelsMut.FromRgba8(rgba), 4u, 4u, DecodeMode.DECODE_MODE_LDR8);
            Assert.Equal(AstcError.None, derr);
            var px = new ColorRgba[16];
            for (int i = 0; i < 16; i++)
                px[i] = new ColorRgba(rgba[i * 4], rgba[i * 4 + 1], rgba[i * 4 + 2], rgba[i * 4 + 3]);
            return px;
        }

        private static ulong Sse(ReadOnlySpan<ColorRgba> a, ReadOnlySpan<ColorRgba> b)
        {
            ulong sum = 0ul;
            for (int i = 0; i < 16; i++)
            {
                for (int c = 0; c < 4; c++)
                {
                    long d = (long)a[i][c] - (long)b[i][c];
                    sum += (ulong)(d * d);
                }
            }
            return sum;
        }

        private static double Psnr(ulong sse, ulong n)
        {
            if (sse == 0ul)
                return 99.0;
            double mse = (double)sse / (double)n;
            return 10.0 * Math.Log10((255.0 * 255.0) / mse);
        }

        private static string FindRepoRoot([CallerFilePath] string sourceFile = "")
        {
            foreach (string? start in new[] { Path.GetDirectoryName(sourceFile), AppContext.BaseDirectory, Directory.GetCurrentDirectory() })
            {
                string? dir = start;
                while (!string.IsNullOrEmpty(dir))
                {
                    if (File.Exists(Path.Combine(dir, "rust", "xuastc-dec", "tests", "golden_bc7f_astc_cpp.txt")))
                        return dir;
                    dir = Directory.GetParent(dir)?.FullName;
                }
            }
            throw new InvalidOperationException("Could not locate basis_universal repository root containing rust/xuastc-dec/tests/golden_bc7f_astc_cpp.txt");
        }

        private static int HexDigit(char c)
        {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            throw new FormatException(FormattableString.Invariant($"Invalid hex digit '{c}'"));
        }

        private static byte[] ParseHexBytes(string s, int expectedBytes)
        {
            Assert.Equal(expectedBytes * 2, s.Length);
            byte[] outBytes = new byte[expectedBytes];
            for (int i = 0; i < expectedBytes; i++)
                outBytes[i] = (byte)((HexDigit(s[i * 2]) << 4) | HexDigit(s[i * 2 + 1]));
            return outBytes;
        }

        private static ColorRgba[] ToPixels(byte[] raw)
        {
            Assert.Equal(64, raw.Length);
            var px = new ColorRgba[16];
            for (int i = 0; i < 16; i++)
                px[i] = new ColorRgba(raw[i * 4], raw[i * 4 + 1], raw[i * 4 + 2], raw[i * 4 + 3]);
            return px;
        }

        // =====================================================================
        // XuastcEndpoints unit tests (rust/xuastc-dec/src/xuastc/endpoints.rs)
        // =====================================================================

        [Fact]
        public void BitTransferRoundTrip()
        {
            for (int a = -32; a <= 31; a++)
            {
                for (int b = 0; b <= 255; b++)
                {
                    int ea = a;
                    int eb = b;
                    XuastcEndpoints.BitTransferSignedEnc(ref ea, ref eb);
                    Assert.InRange(ea, 0, 255);
                    Assert.InRange(eb, 0, 255);

                    int da = ea;
                    int db = eb;
                    XuastcEndpoints.BitTransferSignedDec(ref da, ref db);
                    Assert.Equal(a, da);
                    Assert.Equal(b, db);
                }
            }
        }

        [Fact]
        public void Preserve2KeepsMsbs()
        {
            for (uint r = AstcConstants.BISE_6_LEVELS; r <= AstcConstants.BISE_192_LEVELS; r++)
            {
                DequantTable tab = AstcTables.G_DEQUANT_TABLES.GetEndpointTab(r)!;
                for (int v = 0; v <= 255; v++)
                {
                    byte? q = XuastcEndpoints.QuantPreserve2(r, (byte)v);
                    Assert.True(q.HasValue);
                    Assert.Equal(v & 0xC0, tab.IseToVal[q.Value] & 0xC0);
                }
            }
            Assert.Equal((byte)77, XuastcEndpoints.QuantPreserve2(AstcConstants.BISE_256_LEVELS, 77));
            Assert.Null(XuastcEndpoints.QuantPreserve2(AstcConstants.BISE_5_LEVELS, 77));
        }

        [Fact]
        public void NudgesShape()
        {
            byte[][][] nudges = XuastcEndpoints.BaseOfsNudges;
            for (uint r = AstcConstants.FIRST_VALID_ENDPOINT_ISE_RANGE; r <= AstcConstants.LAST_VALID_ENDPOINT_ISE_RANGE; r++)
            {
                int levels = (int)AstcConstants.GetIseLevels(r)!.Value;
                Assert.Equal(levels, nudges[(int)r][0].Length);
                Assert.Equal(levels, nudges[(int)r][1].Length);
            }
        }

        [Fact]
        public void DecodeEndpointsBasics()
        {
            // CEM 8 at 256 levels: direct, then blue contracted
            Assert.True(XuastcEndpoints.DecodeEndpoints(
                8u, new byte[] { 10, 20, 30, 40, 50, 60 }, AstcConstants.BISE_256_LEVELS, out ColorRgba l, out ColorRgba h));
            Assert.Equal(new ColorRgba(10, 30, 50, 255), l);
            Assert.Equal(new ColorRgba(20, 40, 60, 255), h);

            Assert.True(XuastcEndpoints.DecodeEndpoints(
                8u, new byte[] { 20, 10, 40, 30, 60, 50 }, AstcConstants.BISE_256_LEVELS, out l, out h));
            Assert.Equal(new ColorRgba(30, 40, 50, 255), l);
            Assert.Equal(new ColorRgba(40, 50, 60, 255), h);

            Assert.False(XuastcEndpoints.DecodeEndpoints(2u, new byte[8], AstcConstants.BISE_256_LEVELS, out _, out _));
            Assert.False(XuastcEndpoints.DecodeEndpoints(8u, new byte[8], 3u, out _, out _));
            Assert.Equal(true, XuastcEndpoints.UsedBlueContraction(8u, new byte[] { 20, 10, 40, 30, 60, 50 }, AstcConstants.BISE_256_LEVELS));
            Assert.Equal(false, XuastcEndpoints.UsedBlueContraction(6u, new byte[4], AstcConstants.BISE_256_LEVELS));
        }

        [Fact]
        public void ConvertPreservesBcOnDirect()
        {
            uint[] cems = { 0u, 4u, 6u, 8u, 9u, 10u, 12u, 13u };
            var rng = new XorShift32(12345u);
            byte[] prev = new byte[8];
            byte[] outBuf = new byte[8];

            for (int iter = 0; iter < 2000; iter++)
            {
                uint pc = cems[rng.Next() % 8u];
                uint dc = cems[rng.Next() % 8u];
                uint pr = 4u + (rng.Next() % 17u);
                uint dr = 4u + (rng.Next() % 17u);
                uint levels = AstcConstants.GetIseLevels(pr)!.Value;
                for (int i = 0; i < 8; i++)
                    prev[i] = (byte)(rng.Next() % levels);

                bool bc = (rng.Next() & 1u) != 0u;
                Assert.True(XuastcEndpoints.ConvertEndpointsAcrossCems(pc, pr, prev, dc, dr, outBuf, false, bc, false));
                uint dl = AstcConstants.GetIseLevels(dr)!.Value;
                int nDst = (int)AstcConstants.GetNumCemValues(dc);
                for (int i = 0; i < nDst; i++)
                    Assert.True(outBuf[i] < dl);
            }
        }

        [Fact]
        public void RequantizeAndConvertOverlappingSpansAreSafe()
        {
            uint[] cems = { 0u, 4u, 6u, 8u, 9u, 10u, 12u, 13u };
            var rng = new XorShift32(0x5A5A1234u);
            byte[] src = new byte[10];
            byte[] outSeparate = new byte[10];
            byte[] overlap = new byte[10];

            for (int iter = 0; iter < 500; iter++)
            {
                uint pc = cems[rng.Next() % 8u];
                uint dc = cems[rng.Next() % 8u];
                uint pr = 4u + (rng.Next() % 17u);
                uint dr = 4u + (rng.Next() % 17u);
                uint levels = AstcConstants.GetIseLevels(pr)!.Value;
                for (int i = 0; i < 10; i++)
                    src[i] = (byte)(rng.Next() % levels);

                bool bc = (rng.Next() & 1u) != 0u;
                bool alwaysRepack = (rng.Next() & 1u) != 0u;
                int nDst = (int)AstcConstants.GetNumCemValues(dc);

                // Separate dst vs identical in-place span
                Array.Clear(outSeparate, 0, outSeparate.Length);
                Assert.True(XuastcEndpoints.ConvertEndpointsAcrossCems(pc, pr, src.AsSpan(0, 8), dc, dr, outSeparate.AsSpan(0, 8), alwaysRepack, bc, false));

                Array.Copy(src, overlap, 10);
                Assert.True(XuastcEndpoints.ConvertEndpointsAcrossCems(pc, pr, overlap.AsSpan(0, 8), dc, dr, overlap.AsSpan(0, 8), alwaysRepack, bc, false));
                Assert.Equal(outSeparate.AsSpan(0, nDst).ToArray(), overlap.AsSpan(0, nDst).ToArray());

                // Partially overlapping (dst shifted by +1)
                Array.Copy(src, overlap, 10);
                Assert.True(XuastcEndpoints.ConvertEndpointsAcrossCems(pc, pr, overlap.AsSpan(0, 8), dc, dr, overlap.AsSpan(1, 8), alwaysRepack, bc, false));
                Assert.Equal(outSeparate.AsSpan(0, nDst).ToArray(), overlap.AsSpan(1, nDst).ToArray());
            }
        }

        // =====================================================================
        // Bc7fAstc unit tests (rust/xuastc-dec/src/bc7f_astc/tests.rs)
        // =====================================================================

        [Fact]
        public void TableCrcsAndConsistency()
        {
            byte[] lowBytes = new byte[Bc7fAstcEncoder.S_BC7_2SUBSETS_TO_COMMON_PATTERN.Length];
            for (int i = 0; i < lowBytes.Length; i++)
                lowBytes[i] = unchecked((byte)Bc7fAstcEncoder.S_BC7_2SUBSETS_TO_COMMON_PATTERN[i]);
            Assert.Equal(0x7AE484B1u, Crc32(lowBytes));
            Assert.Equal(0xF47E1FF4u, Crc32(Bc7fAstcEncoder.S_P_WEIGHT_TO_ISE));

            bool[] seen = new bool[30];
            for (int part = 0; part < Bc7fAstcEncoder.S_BC7_2SUBSETS_TO_COMMON_PATTERN.Length; part++)
            {
                short r = Bc7fAstcEncoder.S_BC7_2SUBSETS_TO_COMMON_PATTERN[part];
                if (r >= 0)
                {
                    Assert.Equal((byte)part, Bc7Tables.G_ASTC_BC7_COMMON_PARTITIONS2[r].Bc7);
                    seen[r] = true;
                }
            }
            Assert.All(seen, s => Assert.True(s));

            byte[] tab = Bc7fAstcEncoder.GetWeightValToIse(AstcConstants.BISE_12_LEVELS);
            for (int w = 0; w < 16; w++)
                Assert.Equal(tab[Bc7Tables.G_BC7_WEIGHTS4[w]], Bc7fAstcEncoder.S_P_WEIGHT_TO_ISE[w]);
        }

        [Fact]
        public void DequantTableCopies()
        {
            for (uint r = 4u; r <= 20u; r++)
            {
                DequantTable src = AstcTables.G_DEQUANT_TABLES.GetEndpointTab(r)!;
                EndpointTab t = Bc7fAstcEncoder.GetEndpointTab(r);
                Assert.Equal(src.ValToIse, t.ValToIse);
                Assert.Equal(src.IseToVal, t.IseToVal.AsSpan(0, src.IseToVal.Length).ToArray());
            }
            for (uint r = 0u; r <= 11u; r++)
            {
                DequantTable src = AstcTables.G_DEQUANT_TABLES.GetWeightTab(r)!;
                Assert.Equal(src.ValToIse, Bc7fAstcEncoder.GetWeightValToIse(r));
            }
            Assert.All(Bc7fAstcEncoder.GetEndpointTab(3u).ValToIse, v => Assert.Equal((byte)0, v));
            Assert.All(Bc7fAstcEncoder.GetEndpointTab(99u).IseToVal, v => Assert.Equal((byte)0, v));
            Assert.All(Bc7fAstcEncoder.GetWeightValToIse(12u), v => Assert.Equal((byte)0, v));
        }

        [Fact]
        public void WeightGridHelpers()
        {
            Assert.Equal(1u, Bc7fAstcEncoder.EvalLineSse3TapAvg(new byte[] { 0, 5, 10, 15 }));
            Assert.Equal(0u, Bc7fAstcEncoder.EvalLineSse3TapAvg(new byte[] { 7, 7, 7, 7 }));

            byte[] line = { 0, 5, 10, 15 };
            byte[] ramp = new byte[16];
            byte[] transposed = new byte[16];
            byte[] checker = new byte[16];
            for (int i = 0; i < 16; i++)
            {
                ramp[i] = line[i & 3];
                transposed[i] = line[i >> 2];
                checker[i] = (((i & 3) ^ (i >> 2)) & 1) != 0 ? (byte)15 : (byte)0;
            }
            Assert.Equal(4u, Bc7fAstcEncoder.EvalBlockSseAs3x4(ramp));
            Assert.Equal(0u, Bc7fAstcEncoder.EvalBlockSseAs4x3(ramp));
            Assert.Equal(AstcWeightGrid2d.Grid4x3, Bc7fAstcEncoder.ChooseAstcWeightGrid4x4Block(ramp, 0u));
            Assert.Equal(AstcWeightGrid2d.Grid3x4, Bc7fAstcEncoder.ChooseAstcWeightGrid4x4Block(transposed, 0u));

            byte[] flat = new byte[16];
            Array.Fill(flat, (byte)3);
            Assert.Equal(AstcWeightGrid2d.Grid4x3, Bc7fAstcEncoder.ChooseAstcWeightGrid4x4Block(flat, 0u));
            Assert.Equal(AstcWeightGrid2d.Grid4x4, Bc7fAstcEncoder.ChooseAstcWeightGrid4x4Block(checker, 6u));
            Assert.True(AstcWeightGrid2d.Grid3x4 >= AstcWeightGrid2d.Grid4x3);
            Assert.True(AstcWeightGrid2d.Grid4x4 < AstcWeightGrid2d.Grid4x3);

            byte[] s = new byte[16];
            for (int i = 0; i < 16; i++) s[i] = (byte)i;
            byte[] d = new byte[12];
            Bc7fAstcEncoder.Bc7Weights4x4To4x3AvgU(s, d, 0);
            Assert.Equal(new byte[] { 0, 1, 2, 3, 6, 7, 8, 9, 12, 13, 14, 15 }, d);
            Bc7fAstcEncoder.Bc7Weights4x4To3x4AvgU(s, d, 0);
            Assert.Equal(new byte[] { 0, 2, 3, 4, 6, 7, 8, 10, 11, 12, 14, 15 }, d);
            Bc7fAstcEncoder.Bc7Weights4x4To3x4AvgU(s, d, 15);
            Assert.Equal(new byte[] { 15, 13, 12, 11, 9, 8, 7, 5, 4, 3, 1, 0 }, d);
        }

        [Fact]
        public void SetSolidReplicates()
        {
            var b = new LogAstcBlock();
            Bc7fAstcEncoder.SetSolid(b, 0x12u, 0u, 255u, 0x80u);
            Assert.True(b.SolidColorFlagLdr);
            Assert.Equal(new ushort[] { 0x1212, 0, 0xFFFF, 0x8080 }, b.SolidColor);
        }

        private static (int[] Lo, int[] Hi) DecodeCem(uint cem, ReadOnlySpan<byte> vals, uint range)
        {
            EndpointTab t = Bc7fAstcEncoder.GetEndpointTab(range);
            Span<byte> deq = stackalloc byte[8];
            for (int i = 0; i < vals.Length; i++)
                deq[i] = t.IseToVal[vals[i]];
            Span<int> de = stackalloc int[8];
            Assert.Equal(AstcError.None, Endpoints.DecodeEndpoint(cem, de, deq.Slice(0, vals.Length)));
            return (
                new int[] { de[0], de[2], de[4], de[6] },
                new int[] { de[1], de[3], de[5], de[7] }
            );
        }

        [Fact]
        public void CemEncodersRoundTrip()
        {
            var rng = new XorShift32(0x12345678u);
            uint[] ranges =
            {
                AstcConstants.BISE_12_LEVELS,
                AstcConstants.BISE_16_LEVELS,
                AstcConstants.BISE_32_LEVELS,
                AstcConstants.BISE_48_LEVELS,
                AstcConstants.BISE_96_LEVELS,
                AstcConstants.BISE_192_LEVELS,
            };
            Span<ColorRgba> src = stackalloc ColorRgba[2];
            Span<byte> dst = stackalloc byte[8];

            for (uint iter = 0u; iter < 10_000u; iter++)
            {
                uint cem = (iter & 1u) == 0u ? 8u : 12u;
                uint range = ranges[rng.Next() % 6u];
                var lo = new ColorRgba(rng.Byte(), rng.Byte(), rng.Byte(), rng.Byte());
                ColorRgba hi;
                if (iter % 7u == 0u)
                {
                    byte b = rng.Byte();
                    hi = new ColorRgba(b, b, b, b);
                }
                else
                {
                    hi = new ColorRgba(rng.Byte(), rng.Byte(), rng.Byte(), rng.Byte());
                }
                src[0] = lo;
                src[1] = hi;

                EndpointTab t = Bc7fAstcEncoder.GetEndpointTab(range);
                uint levels = AstcConstants.GetIseLevels(range)!.Value;
                int step = 255 / ((int)levels - 1);
                int n = cem == 12u ? 8 : 6;

                for (int bcIdx = 0; bcIdx < 2; bcIdx++)
                {
                    bool bc = bcIdx != 0;
                    dst.Clear();
                    bool inv = bc
                        ? Bc7fAstcEncoder.CemEncodeBc(cem, dst, src, range, t.ValToIse, t.IseToVal)
                        : Bc7fAstcEncoder.CemEncodeNoBc(cem, dst, src, range, t.ValToIse, t.IseToVal);

                    for (int i = 0; i < n; i++)
                        Assert.True(dst[i] < levels);

                    var (dl, dh) = DecodeCem(cem, dst.Slice(0, n), range);
                    ColorRgba wantLo = inv ? src[1] : src[0];
                    ColorRgba wantHi = inv ? src[0] : src[1];

                    int maxErrL = 0, maxErrH = 0;
                    for (int c = 0; c < n / 2; c++)
                    {
                        maxErrL = Math.Max(maxErrL, Math.Abs(dl[c] - wantLo[c]));
                        maxErrH = Math.Max(maxErrH, Math.Abs(dh[c] - wantHi[c]));
                    }
                    int lim = bc ? (2 * step + 2) : step;
                    Assert.True(maxErrL <= lim && maxErrH <= lim,
                        FormattableString.Invariant($"cem={cem} range={range} bc={bc} errL={maxErrL} errH={maxErrH} lim={lim}"));
                }
            }
        }

        [Fact]
        public void CemEncodersRejectShortBuffersInRelease()
        {
#if DEBUG
            return;
#else
            EndpointTab t = Bc7fAstcEncoder.GetEndpointTab(AstcConstants.BISE_16_LEVELS);
            byte[] dst5 = new byte[5];
            ColorRgba[] src = { new ColorRgba(1, 1, 1, 1), new ColorRgba(2, 2, 2, 2) };
            Assert.False(Bc7fAstcEncoder.CemEncodeBc(8u, dst5, src, AstcConstants.BISE_16_LEVELS, t.ValToIse, t.IseToVal));
            Assert.False(Bc7fAstcEncoder.CemEncodeNoBc(12u, new byte[7], src, AstcConstants.BISE_16_LEVELS, t.ValToIse, t.IseToVal));
            Assert.Equal(new byte[5], dst5);
#endif
        }

        [Fact]
        public void SolidPixelsGiveVoidExtent()
        {
            ColorRgba[] colors =
            {
                new ColorRgba(0, 0, 0, 0),
                new ColorRgba(255, 255, 255, 255),
                new ColorRgba(1, 2, 3, 4),
                new ColorRgba(200, 100, 50, 255),
                new ColorRgba(0, 255, 0, 128),
            };
            byte[] expectedHeader = { 0xFC, 0xFD, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
            var px = new ColorRgba[16];
            var log = new LogAstcBlock();
            byte[] astc = new byte[16];

            foreach (ColorRgba c in colors)
            {
                Array.Fill(px, c);
                Assert.True(Bc7fAstcEncoder.FastPackAstcLog(log, px, 0u));
                Assert.True(log.SolidColorFlagLdr);
                Assert.Equal(new ushort[]
                {
                    (ushort)(c.R * 257),
                    (ushort)(c.G * 257),
                    (ushort)(c.B * 257),
                    (ushort)(c.A * 257),
                }, log.SolidColor);

                Assert.True(Bc7fAstcEncoder.FastPackAstc(astc, px, 0u));
                Assert.Equal(expectedHeader, astc.AsSpan(0, 8).ToArray());
                Assert.Equal(px, DecodeAstc(astc));
            }
        }

        [Fact]
        public void EncodeQualitySmoothBlocks()
        {
            ulong totalSse = 0ul;
            var rng = new XorShift32(77u);
            var px = new ColorRgba[16];
            byte[] astc = new byte[16];

            for (int iter = 0; iter < 2000; iter++)
            {
                byte b0 = rng.Byte(), b1 = rng.Byte(), b2 = rng.Byte();
                int dx = (int)(rng.Next() % 9u) - 4;
                int dy = (int)(rng.Next() % 9u) - 4;
                bool alpha = (rng.Next() % 3u) == 0u;

                for (int i = 0; i < 16; i++)
                {
                    int x = i & 3;
                    int y = i >> 2;
                    int g = x * dx + y * dy;
                    byte r = (byte)Endpoints.Clamp(b0 + g * 3, 0, 255);
                    byte gn = (byte)Endpoints.Clamp(b1 + g * 2, 0, 255);
                    byte bl = (byte)Endpoints.Clamp(b2 + g, 0, 255);
                    byte a = alpha ? (byte)Endpoints.Clamp(128 + g * 5, 0, 255) : (byte)255;
                    px[i] = new ColorRgba(r, gn, bl, a);
                }

                Assert.True(Bc7fAstcEncoder.FastPackAstc(astc, px, 0u));
                ColorRgba[] dec = DecodeAstc(astc);
                totalSse += Sse(px, dec);
            }

            double p = Psnr(totalSse, 2000ul * 64ul);
            Assert.True(p > 40.0, FormattableString.Invariant($"smooth gradient PSNR {p:F2}"));
        }

        [Fact]
        public void EncodeNoPanicOnExtremeAndRandomPixels()
        {
            var rng = new XorShift32(0xBEEFu);
            uint[] flagSets =
            {
                0u,
                Bc7Flags.C_PACK_BC7_FLAG_DEFAULT,
                Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_FAST,
                Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_FASTEST,
                Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL,
                Bc7Flags.C_PACK_BC7_FLAG_ASTC_COMPATIBLE,
                uint.MaxValue,
            };

            var px = new ColorRgba[16];
            byte[] astc = new byte[16];

            for (int iter = 0; iter < 4000; iter++)
            {
                int kind = iter % 4;
                for (int i = 0; i < 16; i++)
                {
                    if (kind == 0)
                    {
                        px[i] = new ColorRgba(rng.Byte(), rng.Byte(), rng.Byte(), rng.Byte());
                    }
                    else if (kind == 1)
                    {
                        byte m = rng.Byte();
                        px[i] = new ColorRgba(
                            (m & 1) != 0 ? (byte)255 : (byte)0,
                            (m & 2) != 0 ? (byte)255 : (byte)0,
                            (m & 4) != 0 ? (byte)255 : (byte)0,
                            (m & 8) != 0 ? (byte)255 : (byte)0);
                    }
                    else if (kind == 2)
                    {
                        px[i] = new ColorRgba(rng.Byte(), rng.Byte(), rng.Byte(), 255);
                    }
                    else
                    {
                        byte v = rng.Byte();
                        byte a = (rng.Byte() & 1) != 0 ? (byte)0 : (byte)255;
                        px[i] = new ColorRgba(v, v, v, a);
                    }
                }

                uint flags = flagSets[iter % flagSets.Length];
                Assert.True(Bc7fAstcEncoder.FastPackAstc(astc, px, flags));
                _ = DecodeAstc(astc);
            }
        }

        [Fact]
        public void Bc7TranscodeRoundTripAllEncoderModes()
        {
            var rng = new XorShift32(4242u);
            uint[] modeHits = new uint[8];
            ulong totalSse = 0ul, totalCnt = 0ul;
            ulong[] modeSse = new ulong[8];
            ulong[] modeCnt = new ulong[8];
            var px = new ColorRgba[16];
            var bc7Px = new ColorRgba[16];
            byte[] astc = new byte[16];
            var log = new LogAstcBlock();

            const int N = 3000;
            for (int iter = 0; iter < N; iter++)
            {
                bool alpha = iter % 3 == 0;
                uint noise = (uint)(iter % 5) * 12u + 1u;
                byte b0 = rng.Byte(), b1 = rng.Byte(), b2 = rng.Byte(), b3 = rng.Byte();
                int dx = (int)(rng.Next() % 9u) - 4;
                int dy = (int)(rng.Next() % 9u) - 4;

                for (int i = 0; i < 16; i++)
                {
                    int x = i & 3;
                    int y = i >> 2;
                    int edge = (iter % 2 == 0 && (x + y) > 3) ? 90 : 0;
                    int v0 = Endpoints.Clamp(b0 + (x * dx - y * dy) * 1 + edge * -1 + (int)(rng.Next() % noise), 0, 255);
                    int v1 = Endpoints.Clamp(b1 + (x * dx - y * dy) * 2 + edge * 0 + (int)(rng.Next() % noise), 0, 255);
                    int v2 = Endpoints.Clamp(b2 + (x * dx - y * dy) * 3 + edge * 1 + (int)(rng.Next() % noise), 0, 255);
                    int v3 = alpha ? Endpoints.Clamp(b3 + (x * dx - y * dy) * 4 + edge * 2 + (int)(rng.Next() % noise), 0, 255) : 255;
                    px[i] = new ColorRgba((byte)v0, (byte)v1, (byte)v2, (byte)v3);
                }

                Bc7Block bc7;
                if (alpha)
                    Bc7fAnalytical.FastPackBc7AutoRgba(out bc7, px, Bc7Flags.C_PACK_BC7_FLAG_DEFAULT);
                else
                    Bc7fAnalytical.FastPackBc7AutoRgb(out bc7, px, Bc7Flags.C_PACK_BC7_FLAG_DEFAULT);

                int mode = Bc7u.DetermineBc7Mode(in bc7);
                Assert.InRange(mode, 0, 7);
                modeHits[mode]++;

                Assert.True(Bc7u.UnpackBc7(in bc7, bc7Px));
                Assert.True(Bc7fAstcEncoder.FastPackAstcFromBc7(astc, in bc7, 0u));
                ColorRgba[] dec = DecodeAstc(astc);
                ulong e = Sse(bc7Px, dec);
                totalSse += e;
                totalCnt += 64ul;
                modeSse[mode] += e;
                modeCnt[mode] += 64ul;

                Assert.True(Bc7fAstcEncoder.FastPackAstcFromBc7Log(log, in bc7, 0u));
                Assert.Equal(AstcError.None, Pack.PackAstcBlockQuiet(log, out AstcBlock packed));
                Assert.Equal(astc, packed.ToArray());
            }

            for (int m = 0; m < 8; m++)
            {
                Assert.True(modeCnt[m] > 0ul, FormattableString.Invariant($"BC7 mode {m} never produced"));
                double pm = Psnr(modeSse[m], modeCnt[m]);
                Assert.True(pm > 26.0, FormattableString.Invariant($"mode {m}: BC7 -> ASTC PSNR {pm:F2}"));
            }
            double pAll = Psnr(totalSse, totalCnt);
            Assert.True(pAll > 35.0, FormattableString.Invariant($"BC7 -> ASTC PSNR {pAll:F2}"));
        }

        [Fact]
        public void Bc7TranscodeRandomBlocks()
        {
            var rng = new XorShift32(0xC0FFEE11u);
            const uint N = 20_000u;
            uint latent = 0u;
            uint[] modeHits = new uint[8];
            byte[] raw = new byte[16];
            byte[] astc = new byte[16];
            var log = new LogAstcBlock();

            for (uint iter = 0u; iter < N; iter++)
            {
                for (int i = 0; i < 16; i++)
                    raw[i] = rng.Byte();
                uint sel = iter % 10u;
                if (sel < 8u)
                {
                    byte mask = unchecked((byte)((2u << (int)sel) - 1u));
                    raw[0] = unchecked((byte)((raw[0] & (byte)~mask) | (byte)(1u << (int)sel)));
                }
                else if (sel == 8u)
                {
                    raw[0] = 0;
                }

                Bc7Block bc7 = Bc7Block.FromBytes(raw);
                Array.Fill(astc, (byte)0xAA);
                bool ok = Bc7fAstcEncoder.FastPackAstcFromBc7(astc, in bc7, 0u);
                Assert.Equal(raw[0] != 0, ok);

                if (ok)
                {
                    int mode = Bc7u.DetermineBc7Mode(in bc7);
                    modeHits[mode]++;
                    _ = DecodeAstc(astc);
                    if (Bc7fAstcEncoder.FastPackAstcFromBc7LogWithPixels(in bc7, log, ReadOnlySpan<ColorRgba>.Empty, false))
                    {
                        latent++;
                    }
                    else
                    {
                        Assert.True(mode <= 3 || mode == 7, "only 2/3-subset modes fall back");
                    }
                }
                else
                {
                    Assert.Equal(new byte[16], astc);
                    Assert.False(Bc7fAstcEncoder.FastPackAstcFromBc7Log(log, in bc7, 0u));
                    Assert.True(log.ErrorFlag);
                }
            }

            Assert.All(modeHits, h => Assert.True(h > 0u));
            Assert.True(latent > N / 2u);
        }

        [Fact]
        public void UnmappablePatternsFallBack()
        {
            var log = new LogAstcBlock();
            byte[] raw = new byte[16];

            // Mode 1 (bit 1), pattern 16 (unmappable)
            raw[0] = (byte)(0b10 | (16 << 2));
            Bc7Block bc7 = Bc7Block.FromBytes(raw);
            Assert.False(Bc7fAstcEncoder.FastPackAstcFromBc7LogWithPixels(in bc7, log, ReadOnlySpan<ColorRgba>.Empty, false));
            Assert.True(log.ErrorFlag);
            Assert.True(Bc7fAstcEncoder.FastPackAstcFromBc7Log(log, in bc7, 0u));
            Assert.False(log.ErrorFlag);

            // Mode 7 (bit 7), pattern 60 (>= 53)
            Array.Clear(raw, 0, 16);
            raw[0] = 0x80;
            raw[1] = 60;
            bc7 = Bc7Block.FromBytes(raw);
            Assert.False(Bc7fAstcEncoder.FastPackAstcFromBc7LogWithPixels(in bc7, log, ReadOnlySpan<ColorRgba>.Empty, false));
            Assert.True(log.ErrorFlag);
            byte[] astc = new byte[16];
            Assert.True(Bc7fAstcEncoder.FastPackAstcFromBc7(astc, in bc7, 0u));

            // Mode 0 (bit 0), pattern 0 (not in 11 common 3-subset patterns)
            Array.Clear(raw, 0, 16);
            raw[0] = 1;
            bc7 = Bc7Block.FromBytes(raw);
            Assert.False(Bc7fAstcEncoder.FastPackAstcFromBc7LogWithPixels(in bc7, log, new ColorRgba[16], true));
            Assert.True(log.ErrorFlag);
        }

        [Fact]
        public void SolidMode5BlockIsVoidExtent()
        {
            ColorRgba[] colors = { new ColorRgba(10, 20, 30, 255), new ColorRgba(255, 0, 128, 7) };
            var log = new LogAstcBlock();
            var bc7Px = new ColorRgba[16];
            byte[] astc = new byte[16];

            foreach (ColorRgba c in colors)
            {
                Bc7fPack.PackMode5Solid(out Bc7Block bc7, c);
                Assert.Equal(5, Bc7u.DetermineBc7Mode(in bc7));
                Assert.True(Bc7fAstcEncoder.FastPackAstcFromBc7LogWithPixels(in bc7, log, ReadOnlySpan<ColorRgba>.Empty, false));
                Assert.True(log.SolidColorFlagLdr);
                Assert.True(Bc7u.UnpackBc7(in bc7, bc7Px));
                Assert.True(Bc7fAstcEncoder.FastPackAstcFromBc7(astc, in bc7, 0u));
                Assert.Equal(bc7Px, DecodeAstc(astc));
            }
        }

        [Fact]
        public void BlockArrayHelper()
        {
            var rng = new XorShift32(9u);
            byte[] src = new byte[64 * 16];
            var px = new ColorRgba[16];

            for (int i = 0; i < 64; i++)
            {
                for (int k = 0; k < 16; k++)
                    px[k] = new ColorRgba(rng.Byte(), rng.Byte(), 50, 255);
                Bc7fAnalytical.FastPackBc7AutoRgba(out Bc7Block b, px, Bc7Flags.C_PACK_BC7_FLAG_DEFAULT);
                if (i == 5)
                    b = default;
                b.CopyTo(src.AsSpan(i * 16, 16));
            }

            byte[] dst = new byte[src.Length];
            Assert.True(Bc7fAstcEncoder.Bc7ToAstc4x4Blocks(src, dst, 0u, out int failed));
            Assert.Equal(1, failed);

            byte[] one = new byte[16];
            for (int i = 0; i < 64; i++)
            {
                ReadOnlySpan<byte> s = src.AsSpan(i * 16, 16);
                bool ok = Bc7fAstcEncoder.FastPackAstcFromBc7(one, s, 0u);
                Assert.Equal(one, dst.AsSpan(i * 16, 16).ToArray());
                Assert.Equal(s[0] != 0, ok);
            }

            // Invalid lengths: returns false without mutating dst
            byte[] guard = new byte[src.Length];
            Array.Fill(guard, (byte)0xA5);
            Assert.False(Bc7fAstcEncoder.Bc7ToAstc4x4Blocks(src.AsSpan(0, 15), guard, 0u, out failed));
            Assert.Equal(0, failed);
            Assert.All(guard, b => Assert.Equal((byte)0xA5, b));

            Assert.False(Bc7fAstcEncoder.Bc7ToAstc4x4Blocks(src, guard.AsSpan(0, src.Length - 1), 0u, out failed));
            Assert.Equal(0, failed);
            Assert.All(guard, b => Assert.Equal((byte)0xA5, b));

            // Empty succeeds
            Assert.True(Bc7fAstcEncoder.Bc7ToAstc4x4Blocks(ReadOnlySpan<byte>.Empty, Span<byte>.Empty, 0u, out failed));
            Assert.Equal(0, failed);
        }

        [Fact]
        public void ConvertFlagsReportClamping()
        {
            uint r = AstcConstants.BISE_256_LEVELS;
            bool bc = true, bo = true;
            byte[] outBuf = new byte[6];

            Assert.True(XuastcEndpoints.ConvertEndpointsAcrossCemsFlags(
                8u, r, new byte[] { 100, 110, 100, 110, 100, 110 }, 9u, r, outBuf, true, true, true, ref bc, ref bo));
            Assert.False(bo);

            Assert.True(XuastcEndpoints.ConvertEndpointsAcrossCemsFlags(
                8u, r, new byte[] { 0, 200, 0, 200, 0, 200 }, 9u, r, outBuf, true, true, true, ref bc, ref bo));
            Assert.True(bo);

            Assert.True(XuastcEndpoints.ConvertEndpointsAcrossCemsFlags(
                8u, r, new byte[] { 0, 255, 0, 0, 0, 0 }, 8u, r, outBuf, true, true, false, ref bc, ref bo));
            Assert.True(bc && !bo);
        }

        [Fact]
        public void UnmappableFallbackPreservesDefaultFlagsWhenZero()
        {
            var lb = new LogBc7Block();
            Bc7uLogBlk.InitLogBlk(lb, 1u);
            lb.PatternIndex = 16;
            lb.SetEndpointColor(0, 0, new ColorRgba(5, 0, 0, 255));
            lb.SetEndpointColor(0, 1, new ColorRgba(63, 60, 0, 255));
            lb.SetEndpointColor(1, 0, new ColorRgba(0, 0, 5, 255));
            lb.SetEndpointColor(1, 1, new ColorRgba(0, 60, 63, 255));
            lb.Pbits[0] = 1;
            lb.Pbits[1] = 1;
            for (int i = 0; i < 16; i++)
                lb.SetWeight(0, i, (byte)((i & 3) * 2));
            int anchor1 = Bc7Tables.G_BC7_TABLE_ANCHOR_INDEX_SECOND_SUBSET[16];
            lb.SetWeight(0, anchor1, 2);

            Bc7Block bc7 = default;
            Assert.True(Bc7uLogBlk.PackBc7(lb, ref bc7));
            Assert.Equal(1, Bc7u.DetermineBc7Mode(in bc7));

            var log = new LogAstcBlock();
            Assert.False(Bc7fAstcEncoder.FastPackAstcFromBc7LogWithPixels(in bc7, log, ReadOnlySpan<ColorRgba>.Empty, false));
            Assert.True(log.ErrorFlag);

            var bc7Px = new ColorRgba[16];
            Assert.True(Bc7u.UnpackBc7(in bc7, bc7Px));

            byte[] astcZero = new byte[16];
            byte[] astcDirectDefault = new byte[16];
            byte[] astcCompatOnly = new byte[16];
            byte[] astcDirectCompat = new byte[16];

            Assert.True(Bc7fAstcEncoder.FastPackAstcFromBc7(astcZero, in bc7, 0u));
            Assert.True(Bc7fAstcEncoder.FastPackAstc(astcDirectDefault, bc7Px, 0u));
            Assert.Equal(astcDirectDefault, astcZero);

            Assert.True(Bc7fAstcEncoder.FastPackAstcFromBc7(astcCompatOnly, in bc7, Bc7Flags.C_PACK_BC7_FLAG_ASTC_COMPATIBLE));
            Assert.True(Bc7fAstcEncoder.FastPackAstc(astcDirectCompat, bc7Px, Bc7Flags.C_PACK_BC7_FLAG_ASTC_COMPATIBLE));
            Assert.Equal(astcDirectCompat, astcCompatOnly);

            Assert.NotEqual(astcCompatOnly, astcZero);
            ulong sseZero = Sse(bc7Px, DecodeAstc(astcZero));
            ulong sseCompat = Sse(bc7Px, DecodeAstc(astcCompatOnly));
            Assert.True(sseZero < sseCompat);
        }

        [Fact]
        public void StageAcTablesAndHelpers()
        {
            AstcTranscodeTables tabs = Bc7fAstcEncoder.TranscodeTables;
            var rng = new XorShift32(0xA57C0001u);

            byte[] w2Tab16 = new byte[16];
            Array.Copy(Bc7fAstcEncoder.S_ASTC_W2_64, w2Tab16, 4);
            byte[] w = new byte[16];
            for (int iter = 0; iter < 500; iter++)
            {
                for (int i = 0; i < 16; i++) w[i] = (byte)(rng.Byte() & 3);
                Bc7fAstcEncoder.EvalBlock2DeqLut(w, out uint a34, out uint am34, out uint a43, out uint am43);
                Bc7fAstcEncoder.EvalBlockDeq64(w, w2Tab16, out uint b34, out uint bm34, out uint b43, out uint bm43);
                Assert.Equal((a34, am34, a43, am43), (b34, bm34, b43, bm43));
            }

            Span<ColorRgba> ep = stackalloc ColorRgba[2];
            byte[] aw = new byte[16];
            for (int oIdx = 0; oIdx < 2; oIdx++)
            {
                bool opaque = oIdx == 0;
                bool[] seen = new bool[3];
                for (uint iter = 0u; iter < 4000u; iter++)
                {
                    if (iter % 3u == 0u)
                    {
                        ep[0] = new ColorRgba(0, 0, 0, opaque ? (byte)255 : (byte)0);
                        ep[1] = new ColorRgba(255, 255, 255, 255);
                    }
                    else
                    {
                        ep[0] = new ColorRgba(rng.Byte(), rng.Byte(), rng.Byte(), opaque ? (byte)255 : rng.Byte());
                        ep[1] = new ColorRgba(rng.Byte(), rng.Byte(), rng.Byte(), opaque ? (byte)255 : rng.Byte());
                    }
                    uint indexMode = iter & 1u;
                    uint ccs = opaque ? (iter % 3u) : (iter & 3u);
                    byte m0 = indexMode != 0u ? (byte)7 : (byte)3;
                    byte m1 = indexMode != 0u ? (byte)3 : (byte)7;
                    for (int i = 0; i < 16; i++)
                    {
                        w[i] = (byte)(rng.Byte() & m0);
                        aw[i] = (byte)(rng.Byte() & m1);
                    }
                    int q = Bc7fAstcEncoder.SelectMode4QAnalytical(ep, w, aw, indexMode, ccs, opaque);
                    Assert.InRange(q, 0, 2);
                    seen[q] = true;
                }
                Assert.All(seen, s => Assert.True(s));
            }

            (uint RngId, sbyte[] Lut)[] checks =
            {
                (AstcConstants.BISE_160_LEVELS, tabs.EpErr160),
                (AstcConstants.BISE_48_LEVELS, tabs.EpErr48),
                (AstcConstants.BISE_16_LEVELS, tabs.EpErr16),
                (AstcConstants.BISE_8_LEVELS, tabs.EpErr8),
            };
            foreach (var (rngId, lut) in checks)
            {
                EndpointTab et = Bc7fAstcEncoder.GetEndpointTab(rngId);
                for (int v = 0; v < 256; v++)
                    Assert.Equal((int)et.IseToVal[et.ValToIse[v]] - v, (int)lut[v]);
            }
        }

        [Fact]
        public void Mode4_5ConstCcsAndSolidPaths()
        {
            var rng = new XorShift32(0x45459999u);
            var lb = new LogBc7Block();
            var log = new LogAstcBlock();
            var bc7Px = new ColorRgba[16];
            byte[] astc = new byte[16];

            foreach (uint mode in new[] { 4u, 5u })
            {
                byte epMask = mode == 4u ? (byte)31 : (byte)127;
                byte aMask = mode == 4u ? (byte)63 : (byte)255;
                for (uint rot = 0u; rot < 4u; rot++)
                {
                    uint imCount = mode == 4u ? 2u : 1u;
                    for (uint indexMode = 0u; indexMode < imCount; indexMode++)
                    {
                        foreach (bool opaque in new[] { false, true })
                        {
                            Bc7uLogBlk.InitLogBlk(lb, mode);
                            lb.DpRotationIndex = (byte)rot;
                            lb.Mode4IndexSelector = (byte)indexMode;
                            for (int e = 0; e < 2; e++)
                            {
                                lb.SetEndpoint(0, e, 0, (byte)(rng.Byte() & epMask));
                                lb.SetEndpoint(0, e, 1, (byte)(rng.Byte() & epMask));
                                lb.SetEndpoint(0, e, 2, (byte)(rng.Byte() & epMask));
                                lb.SetEndpoint(0, e, 3, (byte)(rng.Byte() & aMask));
                            }
                            if (opaque)
                            {
                                if (rot == 0u)
                                {
                                    lb.SetEndpoint(0, 0, 3, aMask);
                                    lb.SetEndpoint(0, 1, 3, aMask);
                                }
                                else
                                {
                                    int cr = (int)(rot - 1u);
                                    lb.SetEndpoint(0, 0, cr, epMask);
                                    lb.SetEndpoint(0, 1, cr, epMask);
                                }
                            }
                            lb.SetEndpoint(0, 1, 3, lb.GetEndpoint(0, 0, 3));

                            byte p1Mask = mode == 4u ? (byte)7 : (byte)3;
                            for (int k = 0; k < 16; k++)
                            {
                                lb.SetWeight(0, k, k == 0 ? (byte)0 : (byte)(k & 3));
                                lb.SetWeight(1, k, k == 0 ? (byte)0 : (byte)(k & p1Mask));
                            }

                            Bc7Block bc7 = default;
                            Assert.True(Bc7uLogBlk.PackBc7(lb, ref bc7));
                            Assert.True(Bc7fAstcEncoder.FastPackAstcFromBc7LogWithPixels(in bc7, log, ReadOnlySpan<ColorRgba>.Empty, false));
                            Assert.False(log.SolidColorFlagLdr);
                            Assert.False(log.DualPlane);
                            Assert.Equal((byte)1, log.NumPartitions);
                            if (!opaque && mode == 4u && indexMode == 1u)
                            {
                                Assert.Equal((byte)AstcConstants.BISE_192_LEVELS, log.EndpointIseRange);
                                Assert.Equal((byte)AstcConstants.BISE_8_LEVELS, log.WeightIseRange);
                            }
                            Assert.True(Bc7fAstcEncoder.FastPackAstcFromBc7(astc, in bc7, 0u));
                            _ = DecodeAstc(astc);

                            // Solid Mode 4/5 block -> void extent matching unpack_bc7 exactly
                            for (int k = 0; k < 16; k++)
                            {
                                lb.SetWeight(0, k, 1);
                                lb.SetWeight(1, k, mode == 4u ? (byte)3 : (byte)2);
                            }
                            Assert.True(Bc7uLogBlk.PackBc7(lb, ref bc7));
                            Assert.True(Bc7u.UnpackBc7(in bc7, bc7Px));
                            Assert.True(Bc7fAstcEncoder.FastPackAstcFromBc7LogWithPixels(in bc7, log, ReadOnlySpan<ColorRgba>.Empty, false));
                            Assert.True(log.SolidColorFlagLdr);
                            Assert.True(Bc7fAstcEncoder.FastPackAstcFromBc7(astc, in bc7, 0u));
                            Assert.Equal(bc7Px, DecodeAstc(astc));
                        }
                    }
                }
            }
        }

        [Fact]
        public void StageAbGridSelectionPaths()
        {
            var lb6 = new LogBc7Block();
            Bc7uLogBlk.InitLogBlk(lb6, 6u);
            lb6.Pbits[0] = 0;
            lb6.Pbits[1] = 1;
            lb6.SetEndpointColor(0, 0, new ColorRgba(50, 60, 70, 127));
            lb6.SetEndpointColor(0, 1, new ColorRgba(55, 65, 75, 127));
            for (int i = 0; i < 16; i++)
                lb6.SetWeight(0, i, (byte)((i & 3) * 5));

            Bc7Block bc7 = default;
            Assert.True(Bc7uLogBlk.PackBc7(lb6, ref bc7));
            var log = new LogAstcBlock();
            Assert.True(Bc7fAstcEncoder.FastPackAstcFromBc7LogWithPixels(in bc7, log, ReadOnlySpan<ColorRgba>.Empty, false));
            Assert.Equal((byte)4, log.GridWidth);
            Assert.Equal((byte)3, log.GridHeight);
            Assert.Equal((byte)AstcConstants.BISE_256_LEVELS, log.EndpointIseRange);

            lb6.SetEndpointColor(0, 0, new ColorRgba(0, 0, 0, 127));
            lb6.SetEndpointColor(0, 1, new ColorRgba(127, 127, 127, 127));
            for (int i = 0; i < 16; i++)
                lb6.SetWeight(0, i, (((i & 3) ^ (i >> 2)) & 1) != 0 ? (byte)15 : (byte)0);
            Assert.True(Bc7uLogBlk.PackBc7(lb6, ref bc7));
            Assert.True(Bc7fAstcEncoder.FastPackAstcFromBc7LogWithPixels(in bc7, log, ReadOnlySpan<ColorRgba>.Empty, false));
            Assert.Equal((byte)4, log.GridWidth);
            Assert.Equal((byte)4, log.GridHeight);
            Assert.Equal((byte)AstcConstants.BISE_192_LEVELS, log.EndpointIseRange);
        }

        [Fact]
        public void ShortSpanAtomicGuardsDoNotPartiallyWrite()
        {
            byte[] guard12 = new byte[12];
            Array.Fill(guard12, (byte)0xA5);
            byte[] guard16 = new byte[16];
            Array.Fill(guard16, (byte)0xA5);

            var px16 = new ColorRgba[16];
            Array.Fill(px16, new ColorRgba(10, 20, 30, 255));
            var px15 = new ColorRgba[15];
            var bc7 = new Bc7Block(0x40ul, 0ul);
            var log = new LogAstcBlock();

            Assert.Throws<ArgumentException>(() => Bc7fAstcEncoder.FastPackAstc(guard12, px16, 0u));
            Assert.All(guard12, b => Assert.Equal((byte)0xA5, b));

            Assert.Throws<ArgumentException>(() => Bc7fAstcEncoder.FastPackAstc(guard16, px15, 0u));
            Assert.All(guard16, b => Assert.Equal((byte)0xA5, b));

            Assert.Throws<ArgumentException>(() => Bc7fAstcEncoder.FastPackAstc(out _, px15, 0u));
            Assert.Throws<ArgumentException>(() => Bc7fAstcEncoder.FastPackAstcLog(log, px15, 0u));
            Assert.Throws<ArgumentException>(() => Bc7fAstcEncoder.FastPackAstcFromBc7LogWithPixels(in bc7, log, px15, true));

            Assert.Throws<ArgumentException>(() => Bc7fAstcEncoder.FastPackAstcFromBc7(guard12, in bc7, 0u));
            Assert.All(guard12, b => Assert.Equal((byte)0xA5, b));

            Assert.Throws<ArgumentException>(() => Bc7fAstcEncoder.FastPackAstcFromBc7(guard12, guard16, 0u));
            Assert.All(guard12, b => Assert.Equal((byte)0xA5, b));

            Assert.Throws<ArgumentException>(() => Bc7fAstcEncoder.FastPackAstcFromBc7(guard16, guard12, 0u));
            Assert.All(guard16, b => Assert.Equal((byte)0xA5, b));

            Assert.Throws<ArgumentException>(() => Bc7fAstcEncoder.FastPackAstcFromBc7(out _, guard12, 0u));
        }

        // =====================================================================
        // CRITICAL: 192 PX + 192 BC7 = 384 exact C++ oracle golden vectors
        // =====================================================================

        [Fact]
        public void MatchesAll384CppOracleVectors()
        {
            string repoRoot = FindRepoRoot();
            string goldenPath = Path.Combine(repoRoot, "rust", "xuastc-dec", "tests", "golden_bc7f_astc_cpp.txt");
            string[] lines = File.ReadAllLines(goldenPath, Encoding.UTF8);

            int pxCount = 0;
            int bc7Count = 0;
            byte[] gotAstc = new byte[16];
            byte[] gotAstc2 = new byte[16];
            var log = new LogAstcBlock();

            for (int lineIdx = 0; lineIdx < lines.Length; lineIdx++)
            {
                string line = lines[lineIdx].Trim();
                if (line.Length == 0 || line[0] == '#')
                    continue;

                int lineNo = lineIdx + 1;
                string[] cols = line.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries);
                Assert.Equal(5, cols.Length);

                uint flags = uint.Parse(cols[2], NumberStyles.HexNumber, CultureInfo.InvariantCulture);
                bool wantOk = cols[3] == "1";
                byte[] wantAstc = ParseHexBytes(cols[4], 16);

                if (string.Equals(cols[0], "PX", StringComparison.Ordinal))
                {
                    ColorRgba[] px = ToPixels(ParseHexBytes(cols[1], 64));

                    Array.Fill(gotAstc, (byte)0xCC);
                    bool ok = Bc7fAstcEncoder.FastPackAstc(gotAstc, px, flags);
                    Assert.True(ok == wantOk, FormattableString.Invariant($"line {lineNo} PX: ok got={ok} want={wantOk}"));
                    Assert.True(gotAstc.AsSpan().SequenceEqual(wantAstc),
                        FormattableString.Invariant($"line {lineNo} PX: astc mismatch flags={flags:X8}"));

                    // Verify out AstcBlock overload matches identically
                    bool okBlk = Bc7fAstcEncoder.FastPackAstc(out AstcBlock astcBlk, px, flags);
                    Assert.Equal(wantOk, okBlk);
                    Assert.Equal(wantAstc, astcBlk.ToArray());

                    // Verify log form matches physical form
                    bool okLog = Bc7fAstcEncoder.FastPackAstcLog(log, px, flags);
                    Assert.Equal(wantOk, okLog);
                    if (okLog)
                    {
                        Assert.Equal(AstcError.None, Pack.PackAstcBlockQuiet(log, out AstcBlock packed));
                        Assert.Equal(wantAstc, packed.ToArray());
                    }

                    pxCount++;
                }
                else if (string.Equals(cols[0], "BC7", StringComparison.Ordinal))
                {
                    byte[] bc7Raw = ParseHexBytes(cols[1], 16);
                    Bc7Block bc7 = Bc7Block.FromBytes(bc7Raw);

                    Array.Fill(gotAstc, (byte)0xCC);
                    bool ok = Bc7fAstcEncoder.FastPackAstcFromBc7(gotAstc, in bc7, flags);
                    Assert.True(ok == wantOk, FormattableString.Invariant($"line {lineNo} BC7: ok got={ok} want={wantOk}"));
                    Assert.True(gotAstc.AsSpan().SequenceEqual(wantAstc),
                        FormattableString.Invariant($"line {lineNo} BC7: astc mismatch flags={flags:X8}"));

                    // Verify ReadOnlySpan<byte> and out AstcBlock overloads match identically
                    Array.Fill(gotAstc2, (byte)0xDD);
                    bool okSpan = Bc7fAstcEncoder.FastPackAstcFromBc7(gotAstc2, bc7Raw, flags);
                    Assert.Equal(wantOk, okSpan);
                    Assert.Equal(wantAstc, gotAstc2);

                    bool okBlk = Bc7fAstcEncoder.FastPackAstcFromBc7(out AstcBlock astcBlk, in bc7, flags);
                    Assert.Equal(wantOk, okBlk);
                    Assert.Equal(wantAstc, astcBlk.ToArray());

                    bool okBlkSpan = Bc7fAstcEncoder.FastPackAstcFromBc7(out AstcBlock astcBlk2, bc7Raw, flags);
                    Assert.Equal(wantOk, okBlkSpan);
                    Assert.Equal(wantAstc, astcBlk2.ToArray());

                    // Verify log form matches physical form
                    bool okLog = Bc7fAstcEncoder.FastPackAstcFromBc7Log(log, in bc7, flags);
                    Assert.Equal(wantOk, okLog);
                    if (okLog)
                    {
                        Assert.Equal(AstcError.None, Pack.PackAstcBlockQuiet(log, out AstcBlock packed));
                        Assert.Equal(wantAstc, packed.ToArray());
                    }

                    bc7Count++;
                }
                else
                {
                    Assert.Fail(FormattableString.Invariant($"line {lineNo}: unexpected record kind '{cols[0]}'"));
                }
            }

            Assert.Equal(192, pxCount);
            Assert.Equal(192, bc7Count);
        }

        [Fact]
        public void Bc7ToAstc4x4BlocksOverlapSafety()
        {
            const int numBlocks = 6;
            const int len = numBlocks * 16;
            byte[] srcBlocks = new byte[len];
            var rng = new XorShift32(0x5A17C3D1u);

            // Mix valid encoded BC7 blocks with invalid blk[0] == 0 blocks (indices 2 and 5).
            var px = new ColorRgba[16];
            for (int b = 0; b < numBlocks; b++)
            {
                if (b == 2 || b == 5)
                {
                    srcBlocks.AsSpan(b * 16, 16).Clear();
                    srcBlocks[b * 16 + 1] = (byte)(0x10 + b);
                }
                else
                {
                    for (int i = 0; i < 16; i++)
                        px[i] = new ColorRgba(rng.Byte(), rng.Byte(), rng.Byte(), (b & 1) == 0 ? (byte)255 : rng.Byte());
                    Bc7fAnalytical.FastPackBc7AutoRgba(out Bc7Block blk, px, Bc7Flags.C_PACK_BC7_FLAG_DEFAULT);
                    blk.CopyTo(srcBlocks.AsSpan(b * 16, 16));
                }
            }

            byte[] expected = new byte[len];
            expected.AsSpan().Fill(0xA5);
            Assert.True(Bc7fAstcEncoder.Bc7ToAstc4x4Blocks(srcBlocks, expected, 0u, out int expectedFailed));
            Assert.Equal(2, expectedFailed);

            // Test exact in-place (0), aligned/unaligned positive (+16, +8, +1), and negative (-16, -8, -1) overlaps.
            int[] offsets = { 0, 16, 8, 1, -16, -8, -1 };
            foreach (int delta in offsets)
            {
                const int pad = 32;
                byte[] arena = new byte[len + pad * 2];
                arena.AsSpan().Fill((byte)0x5A);
                int srcOfs = pad;
                int dstOfs = pad + delta;
                srcBlocks.CopyTo(arena, srcOfs);

                bool ok = Bc7fAstcEncoder.Bc7ToAstc4x4Blocks(
                    arena.AsSpan(srcOfs, len),
                    arena.AsSpan(dstOfs, len),
                    0u,
                    out int failed);
                Assert.True(ok, FormattableString.Invariant($"overlap delta={delta} returned false"));
                Assert.Equal(expectedFailed, failed);
                Assert.True(
                    arena.AsSpan(dstOfs, len).SequenceEqual(expected),
                    FormattableString.Invariant($"overlap delta={delta} output mismatch"));

                // Guard bytes strictly outside both src and dst ranges must stay untouched.
                int minTouched = Math.Min(srcOfs, dstOfs);
                int maxTouched = Math.Max(srcOfs + len, dstOfs + len);
                for (int i = 0; i < minTouched; i++)
                    Assert.Equal((byte)0x5A, arena[i]);
                for (int i = maxTouched; i < arena.Length; i++)
                    Assert.Equal((byte)0x5A, arena[i]);
            }
        }

        [Fact]
        public void FastPackAstcFromBc7SpanZeroesOnFailure()
        {
            byte[] invalidBc7 = new byte[16];
            invalidBc7[0] = 0; // invalid BC7 mode
            invalidBc7[7] = 0x77;

            byte[] dst = new byte[16];
            dst.AsSpan().Fill(0xA5);
            Assert.False(Bc7fAstcEncoder.FastPackAstcFromBc7(dst, invalidBc7, 0u));
            for (int i = 0; i < 16; i++)
                Assert.Equal((byte)0, dst[i]);
        }

        [Fact]
        public void EndpointConversionFailureLeavesDstUntouched()
        {
            byte[] src = { 10, 20, 30, 40, 50, 60, 70, 80 };
            byte[] dst = new byte[8];

            // RequantizeIseEndpoints with invalid dst range must fail atomically without touching dst.
            dst.AsSpan().Fill(0xA5);
            Assert.False(XuastcEndpoints.RequantizeIseEndpoints(
                AstcConstants.CEM_LDR_RGB_DIRECT, AstcConstants.BISE_256_LEVELS, src,
                AstcConstants.BISE_2_LEVELS, dst));
            for (int i = 0; i < dst.Length; i++)
                Assert.Equal((byte)0xA5, dst[i]);

            // ConvertEndpointsAcrossCemsFlags alpha-add path (RGB_DIRECT -> RGBA_DIRECT) with short dst (< 8 bytes).
            byte[] shortDst = new byte[6];
            shortDst.AsSpan().Fill(0xA5);
            bool bcClamped = false;
            bool ofsClamped = false;
            Assert.False(XuastcEndpoints.ConvertEndpointsAcrossCemsFlags(
                AstcConstants.CEM_LDR_RGB_DIRECT, AstcConstants.BISE_256_LEVELS, src.AsSpan(0, 6),
                AstcConstants.CEM_LDR_RGBA_DIRECT, AstcConstants.BISE_256_LEVELS, shortDst,
                false, false, false, ref bcClamped, ref ofsClamped));
            for (int i = 0; i < shortDst.Length; i++)
                Assert.Equal((byte)0xA5, shortDst[i]);
        }
    }
}
