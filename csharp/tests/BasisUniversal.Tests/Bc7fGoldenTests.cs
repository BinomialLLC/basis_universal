// Bc7fGoldenTests.cs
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
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Runtime.CompilerServices;
using System.Text;
using BasisUniversal.Bc7f;
using Xunit;

namespace BasisUniversal.Tests
{
    public class Bc7fGoldenTests
    {
        private static string FindRepoRoot([CallerFilePath] string sourceFile = "")
        {
            foreach (string? start in new[] { Path.GetDirectoryName(sourceFile), AppContext.BaseDirectory, Directory.GetCurrentDirectory() })
            {
                string? dir = start;
                while (!string.IsNullOrEmpty(dir))
                {
                    if (File.Exists(Path.Combine(dir, "rust", "bc7f", "tests", "golden_cpp.txt")))
                        return dir;
                    dir = Directory.GetParent(dir)?.FullName;
                }
            }
            throw new InvalidOperationException("Could not locate basis_universal repository root containing rust/bc7f/tests/golden_cpp.txt");
        }

        private static int HexDigit(char c)
        {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            throw new FormatException($"Invalid hex digit '{c}'");
        }

        private static byte[] ParseHexBytes(string s, int expectedBytes)
        {
            Assert.Equal(expectedBytes * 2, s.Length);
            byte[] outBytes = new byte[expectedBytes];
            for (int i = 0; i < expectedBytes; i++)
            {
                outBytes[i] = (byte)((HexDigit(s[i * 2]) << 4) | HexDigit(s[i * 2 + 1]));
            }
            return outBytes;
        }

        private static ColorRgba[] ToPixels(byte[] raw)
        {
            Assert.Equal(64, raw.Length);
            var px = new ColorRgba[16];
            for (int i = 0; i < 16; i++)
            {
                px[i] = new ColorRgba(raw[i * 4], raw[i * 4 + 1], raw[i * 4 + 2], raw[i * 4 + 3]);
            }
            return px;
        }

        private static byte[] FromPixels(ReadOnlySpan<ColorRgba> px)
        {
            byte[] raw = new byte[64];
            for (int i = 0; i < 16; i++)
            {
                raw[i * 4] = px[i].R;
                raw[i * 4 + 1] = px[i].G;
                raw[i * 4 + 2] = px[i].B;
                raw[i * 4 + 3] = px[i].A;
            }
            return raw;
        }

        private struct TestLcg
        {
            private ulong _state;

            public TestLcg(ulong seed) => _state = seed;

            public uint Next()
            {
                unchecked
                {
                    _state = _state * 6_364_136_223_846_793_005ul + 1_442_695_040_888_963_407ul;
                    return (uint)(_state >> 33);
                }
            }
        }

        private static byte SatAdd(byte a, byte d) => (byte)Math.Min(255, a + d);
        private static byte SatSub(byte a, byte d) => (byte)Math.Max(0, a - d);

        private static List<ColorRgba[]> BuildTestBlocks()
        {
            unchecked
            {
                var list = new List<ColorRgba[]>(12 * 60);
                var rng = new TestLcg(12345ul);
                for (uint kind = 0u; kind < 12u; kind++)
                {
                    for (int n = 0; n < 60; n++)
                    {
                        var b = new ColorRgba[16];
                        var c0 = new ColorRgba((byte)rng.Next(), (byte)rng.Next(), (byte)rng.Next(), (byte)rng.Next());
                        var c1 = new ColorRgba((byte)rng.Next(), (byte)rng.Next(), (byte)rng.Next(), (byte)rng.Next());
                        var c2 = new ColorRgba((byte)rng.Next(), (byte)rng.Next(), (byte)rng.Next(), (byte)rng.Next());
                        for (int i = 0; i < 16; i++)
                        {
                            b[i] = kind switch
                            {
                                0u => c0,
                                1u => new ColorRgba(c0.R, c0.G, c0.B, 255),
                                2u => BuildNearSolid(c0, (byte)(rng.Next() % 3u)),
                                3u => (i % 2 == 0) ? c0 : c1,
                                4u => new ColorRgba(
                                    (byte)(c0.R ^ (byte)(i * 16)),
                                    (byte)(c0.G ^ (byte)(i * 16)),
                                    (byte)(c0.B ^ (byte)(i * 16)),
                                    255),
                                5u => new ColorRgba((byte)(i * 17), (byte)(255 - i * 17), (byte)(i * 5), 255),
                                6u => new ColorRgba((byte)rng.Next(), (byte)rng.Next(), (byte)rng.Next(), 255),
                                7u => new ColorRgba((byte)rng.Next(), (byte)rng.Next(), (byte)rng.Next(), (byte)rng.Next()),
                                8u => (i & 1) == 0 ? new ColorRgba(0, 0, 0, 0) : new ColorRgba(255, 255, 255, 255),
                                9u => new ColorRgba(c0.R, c0.G, c0.B, (byte)(i * 16)),
                                10u => (i % 3) switch { 0 => c0, 1 => c1, _ => c2 },
                                _ => new ColorRgba((i >> 2) < 2 ? c0.R : c1.R, c0.G, (byte)(i * 16), 255),
                            };
                        }
                        list.Add(b);
                    }
                }
                return list;
            }
        }

        private static ColorRgba BuildNearSolid(ColorRgba c0, byte d) =>
            new ColorRgba(SatAdd(c0.R, d), c0.G, SatSub(c0.B, d), 255);

        [Fact]
        public void PresetsProduceValidBlocks()
        {
            uint[] presets =
            {
                Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_FASTEST,
                Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_FASTER,
                Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_FAST,
                Bc7Flags.C_PACK_BC7_FLAG_DEFAULT,
                Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL,
                Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_NON_ANALYTICAL,
            };

            var outPx = new ColorRgba[16];
            foreach (ColorRgba[] px in BuildTestBlocks())
            {
                bool opaque = true;
                bool solid = true;
                for (int i = 0; i < 16; i++)
                {
                    if (px[i].A != 255) opaque = false;
                    if (px[i] != px[0]) solid = false;
                }

                foreach (uint preset in presets)
                {
                    uint[] flagPair = { preset, preset | Bc7Flags.C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA };
                    foreach (uint flags in flagPair)
                    {
                        uint sse = Bc7fAnalytical.FastPackBc7AutoRgba(out Bc7Block blk, px, flags);
                        Assert.True(Bc7u.UnpackBc7(in blk, outPx));

                        if ((flags & (Bc7Flags.C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB | Bc7Flags.C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA)) != 0u
                            && !solid)
                        {
                            Assert.Equal(Bc7fCommon.CalcSse(in blk, px), sse);
                        }

                        if (opaque && (flags & Bc7Flags.C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA) != 0u)
                        {
                            for (int i = 0; i < 16; i++)
                                Assert.Equal((byte)255, outPx[i].A);
                        }

                        if (opaque)
                        {
                            Bc7fAnalytical.FastPackBc7AutoRgb(out Bc7Block blk2, px, flags);
                            Assert.Equal(blk, blk2);
                        }
                    }
                }
            }
        }

        [Fact]
        public void MatchesCppBc7fAndBc7uGoldens()
        {
            string repoRoot = FindRepoRoot();
            string goldenPath = Path.Combine(repoRoot, "rust", "bc7f", "tests", "golden_cpp.txt");
            string[] lines = File.ReadAllLines(goldenPath, Encoding.UTF8);

            int decCount = 0;
            int encCount = 0;
            var log = new LogBc7Block();
            var pxOut = new ColorRgba[16];
            var pxOut2 = new ColorRgba[16];
            var rgbPx = new ColorRgba[16];
            byte[] blockBytes = new byte[16];

            for (int lineIdx = 0; lineIdx < lines.Length; lineIdx++)
            {
                string line = lines[lineIdx].Trim();
                if (line.Length == 0 || line[0] == '#')
                    continue;

                int lineNo = lineIdx + 1;
                string[] cols = line.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries);
                Assert.True(cols.Length > 0, $"line {lineNo}: empty split");

                if (cols[0] == "DEC")
                {
                    Assert.Equal(9, cols.Length);
                    Bc7Block blk = Bc7Block.FromBytes(ParseHexBytes(cols[1], 16));
                    bool wantOk = cols[2] == "1";
                    byte[] wantPx = ParseHexBytes(cols[3], 64);
                    bool wantOk2 = cols[4] == "1";
                    bool wantOk3 = cols[5] == "1";
                    byte[] wantPhys2 = ParseHexBytes(cols[6], 16);
                    bool wantOk4 = cols[7] == "1";
                    byte[] wantPx2 = ParseHexBytes(cols[8], 64);

                    Array.Clear(pxOut, 0, pxOut.Length);
                    bool ok = Bc7u.UnpackBc7(in blk, pxOut);
                    Assert.True(ok == wantOk, $"line {lineNo}: unpack_bc7 ok mismatch");
                    if (ok)
                    {
                        Assert.Equal(wantPx, FromPixels(pxOut));
                    }

                    log.Clear();
                    bool ok2 = Bc7uLogBlk.UnpackBc7Log(in blk, log);
                    Assert.True(ok2 == wantOk2, $"line {lineNo}: unpack_bc7_log ok mismatch");
                    if (ok2)
                    {
                        Bc7Block phys2 = default;
                        bool ok3 = Bc7uLogBlk.PackBc7(log, ref phys2);
                        Assert.True(ok3 == wantOk3, $"line {lineNo}: pack_bc7 ok mismatch");
                        if (ok3)
                        {
                            Assert.Equal(wantPhys2, phys2.ToArray());
                        }

                        Array.Clear(pxOut2, 0, pxOut2.Length);
                        bool ok4 = Bc7uLogBlk.UnpackBc7LogToPixels(log, pxOut2);
                        Assert.True(ok4 == wantOk4, $"line {lineNo}: unpack_bc7_log_to_pixels ok mismatch");
                        if (ok4)
                        {
                            Assert.Equal(wantPx2, FromPixels(pxOut2));
                        }
                    }

                    decCount++;
                }
                else if (cols[0] == "ENC")
                {
                    Assert.Equal(10, cols.Length);
                    ColorRgba[] px = ToPixels(ParseHexBytes(cols[1], 64));
                    uint flags = uint.Parse(cols[2], NumberStyles.HexNumber, CultureInfo.InvariantCulture);
                    byte[] wantRgba = ParseHexBytes(cols[3], 16);
                    uint wantRgbaRet = uint.Parse(cols[4], NumberStyles.HexNumber, CultureInfo.InvariantCulture);
                    byte[] wantRgb = ParseHexBytes(cols[5], 16);
                    uint wantRgbRet = uint.Parse(cols[6], NumberStyles.HexNumber, CultureInfo.InvariantCulture);
                    byte[] wantAna = ParseHexBytes(cols[7], 16);
                    byte[] wantPa = ParseHexBytes(cols[8], 16);
                    uint wantPaRet = uint.Parse(cols[9], NumberStyles.HexNumber, CultureInfo.InvariantCulture);

                    uint r1 = Bc7fAnalytical.FastPackBc7AutoRgba(blockBytes, px, flags);
                    Assert.True(r1 == wantRgbaRet && blockBytes.AsSpan().SequenceEqual(wantRgba),
                        $"line {lineNo}: auto_rgba mismatch (ret got={r1:x8} want={wantRgbaRet:x8})");

                    for (int i = 0; i < 16; i++)
                        rgbPx[i] = px[i].WithAlpha(255);

                    uint r2 = Bc7fAnalytical.FastPackBc7AutoRgb(blockBytes, rgbPx, flags);
                    Assert.True(r2 == wantRgbRet && blockBytes.AsSpan().SequenceEqual(wantRgb),
                        $"line {lineNo}: auto_rgb mismatch (ret got={r2:x8} want={wantRgbRet:x8})");

                    Bc7fAnalytical.FastPackBc7RgbaAnalytical(blockBytes, px, flags);
                    Assert.True(blockBytes.AsSpan().SequenceEqual(wantAna),
                        $"line {lineNo}: rgba_analytical mismatch");

                    uint r4 = Bc7fAnalytical.FastPackBc7RgbaPartialAnalytical(blockBytes, px, flags);
                    Assert.True(r4 == wantPaRet && blockBytes.AsSpan().SequenceEqual(wantPa),
                        $"line {lineNo}: rgba_partial_analytical mismatch (ret got={r4:x8} want={wantPaRet:x8})");

                    encCount++;
                }
                else
                {
                    Assert.Fail($"line {lineNo}: unexpected record kind '{cols[0]}'");
                }
            }

            Assert.Equal(64, decCount);
            Assert.Equal(272, encCount);
        }
    }
}
