// PortSyncTests.cs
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
using System.IO;
using System.Runtime.CompilerServices;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using BasisUniversal.AstcHelpers;
using BasisUniversal.Bc7f;
using Xunit;

namespace BasisUniversal.Tests
{
    public class PortSyncTests
    {
        private static string FindRepoRoot([CallerFilePath] string sourceFile = "")
        {
            foreach (string? start in new[] { Path.GetDirectoryName(sourceFile), AppContext.BaseDirectory, Directory.GetCurrentDirectory() })
            {
                string? dir = start;
                while (!string.IsNullOrEmpty(dir))
                {
                    if (File.Exists(Path.Combine(dir, "rust", "PORT_SYNC.json")) &&
                        File.Exists(Path.Combine(dir, "transcoder", "basisu_transcoder.cpp")))
                    {
                        return dir;
                    }
                    dir = Directory.GetParent(dir)?.FullName;
                }
            }
            throw new InvalidOperationException("Could not locate basis_universal repository root from " + AppContext.BaseDirectory);
        }

        private static byte[] NormalizeLf(byte[] raw)
        {
            var ms = new MemoryStream(raw.Length);
            for (int i = 0; i < raw.Length; i++)
            {
                if (raw[i] == (byte)'\r' && i + 1 < raw.Length && raw[i + 1] == (byte)'\n')
                {
                    ms.WriteByte((byte)'\n');
                    i++;
                }
                else
                {
                    ms.WriteByte(raw[i]);
                }
            }
            return ms.ToArray();
        }

        // Pinned LF-normalized length & SHA-256 of rust/PORT_SYNC.json so updating transcoder/ + rust/PORT_SYNC.json
        // without syncing csharp/ fails this test immediately.
        private const int PinnedPortSyncBytesLf = 2293;
        private const string PinnedPortSyncSha256Lf = "b4bb53b24c236dae4475aec3b102c24724adfea23a99d208c6d5fe2faf3485d7";

        [Fact]
        public void CppOracleFilesMatchPortSyncJson()
        {
            string repoRoot = FindRepoRoot();
            string syncPath = Path.Combine(repoRoot, "rust", "PORT_SYNC.json");
            byte[] syncNorm = NormalizeLf(File.ReadAllBytes(syncPath));
            string syncSha = Convert.ToHexString(SHA256.HashData(syncNorm)).ToLowerInvariant();
            Assert.True(
                syncNorm.Length == PinnedPortSyncBytesLf && string.Equals(syncSha, PinnedPortSyncSha256Lf, StringComparison.Ordinal),
                $"rust/PORT_SYNC.json changed ({syncSha}, {syncNorm.Length} B) vs C# pin ({PinnedPortSyncSha256Lf}, {PinnedPortSyncBytesLf} B) — sync csharp/ and update pin.");

            using var doc = JsonDocument.Parse(Encoding.UTF8.GetString(syncNorm));
            JsonElement watched = doc.RootElement.GetProperty("watched_files");

            var diffs = new List<string>();
            int count = 0;
            foreach (JsonProperty prop in watched.EnumerateObject())
            {
                count++;
                string rel = prop.Name;
                int wantBytes = prop.Value.GetProperty("bytes_lf").GetInt32();
                string wantSha = prop.Value.GetProperty("sha256_lf").GetString() ?? "";

                string fullPath = Path.Combine(repoRoot, rel.Replace('/', Path.DirectorySeparatorChar));
                byte[] norm = NormalizeLf(File.ReadAllBytes(fullPath));
                byte[] hash = SHA256.HashData(norm);
                string gotSha = Convert.ToHexString(hash).ToLowerInvariant();
                if (norm.Length != wantBytes || !string.Equals(gotSha, wantSha, StringComparison.Ordinal))
                {
                    diffs.Add($"{rel}: got {gotSha} ({norm.Length} B), PORT_SYNC.json pins {wantSha} ({wantBytes} B)");
                }
            }

            Assert.Equal(12, count);
            Assert.True(diffs.Count == 0, "C++ oracle changed since last port sync:\n" + string.Join("\n", diffs));
        }

        [Fact]
        public void FpEnvironmentIsDeterministic()
        {
            string hazards = DetOps.CheckFpEnvironment();
            Assert.Equal("", hazards);
            DetOps.EnsureFpEnvironmentChecked();
        }

        [Fact]
        public void DetOpsPrimitivesEdgeCases()
        {
            Assert.Equal(0, DetOps.F32ToI32Sat(float.NaN));
            Assert.Equal(int.MinValue, DetOps.F32ToI32Sat(float.NegativeInfinity));
            Assert.Equal(int.MaxValue, DetOps.F32ToI32Sat(float.PositiveInfinity));
            Assert.Equal(int.MinValue, DetOps.F32ToI32Sat(-3e9f));
            Assert.Equal(int.MaxValue, DetOps.F32ToI32Sat(3e9f));
            Assert.Equal(-42, DetOps.F32ToI32Sat(-42.9f));
            Assert.Equal(42, DetOps.F32ToI32Sat(42.9f));
            // Exact 2^31 boundaries
            Assert.Equal(2147483520, DetOps.F32ToI32Sat(2147483520.0f));
            Assert.Equal(int.MaxValue, DetOps.F32ToI32Sat(2147483648.0f));
            Assert.Equal(-2147483520, DetOps.F32ToI32Sat(-2147483520.0f));
            Assert.Equal(int.MinValue, DetOps.F32ToI32Sat(-2147483648.0f));

            Assert.Equal((byte)0, DetOps.F32ToU8Sat(float.NaN));
            Assert.Equal((byte)0, DetOps.F32ToU8Sat(-1.0f));
            Assert.Equal((byte)255, DetOps.F32ToU8Sat(256.0f));
            Assert.Equal((byte)64, DetOps.F32ToU8Sat(64.9f));

            // Shifts: >= width and negative shifts must yield 0 (never masked mod 32/64)
            Assert.Equal(0u, DetOps.Shl32(1u, 32));
            Assert.Equal(0u, DetOps.Shr32(0xFFFFFFFFu, 32));
            Assert.Equal(0ul, DetOps.Shl64(1ul, 64));
            Assert.Equal(0ul, DetOps.Shr64(0xFFFFFFFFFFFFFFFFul, 64));
            Assert.Equal(0u, DetOps.Shl32(0xFFFFFFFFu, -1));
            Assert.Equal(0u, DetOps.Shl32(0xFFFFFFFFu, int.MinValue));
            Assert.Equal(0u, DetOps.Shr32(0xFFFFFFFFu, -1));
            Assert.Equal(0u, DetOps.Shr32(0xFFFFFFFFu, int.MinValue));
            Assert.Equal(0ul, DetOps.Shl64(0xFFFFFFFFFFFFFFFFul, -1));
            Assert.Equal(0ul, DetOps.Shl64(0xFFFFFFFFFFFFFFFFul, int.MinValue));
            Assert.Equal(0ul, DetOps.Shr64(0xFFFFFFFFFFFFFFFFul, -1));
            Assert.Equal(0ul, DetOps.Shr64(0xFFFFFFFFFFFFFFFFul, int.MinValue));

            // U64ToDouble single-rounding sticky-bit boundaries
            Assert.Equal(0x43E0000000000000L, BitConverter.DoubleToInt64Bits(DetOps.U64ToDouble(0x8000000000000400ul)));
            Assert.Equal(0x43E0000000000001L, BitConverter.DoubleToInt64Bits(DetOps.U64ToDouble(0x8000000000000401ul)));
            Assert.Equal(0x43E0000000000001L, BitConverter.DoubleToInt64Bits(DetOps.U64ToDouble(0x8000000000000BFFul)));
            Assert.Equal(0x43E0000000000002L, BitConverter.DoubleToInt64Bits(DetOps.U64ToDouble(0x8000000000000C00ul)));
            Assert.Equal(0x43F0000000000000L, BitConverter.DoubleToInt64Bits(DetOps.U64ToDouble(ulong.MaxValue)));

            Assert.Equal(32, DetOps.Clz32(0u));
            Assert.Equal(0, DetOps.Clz32(0x80000000u));
            Assert.Equal(31, DetOps.Clz32(1u));
            Assert.Equal(32, DetOps.Ctz32(0u));
            Assert.Equal(0, DetOps.Ctz32(1u));
            Assert.Equal(31, DetOps.Ctz32(0x80000000u));
            Assert.Equal(64, DetOps.Clz64(0ul));
            Assert.Equal(0, DetOps.Clz64(1ul << 63));
            Assert.Equal(63, DetOps.Clz64(1ul));

            Assert.Equal(0, DetOps.PopCount32(0u));
            Assert.Equal(32, DetOps.PopCount32(0xFFFFFFFFu));
            Assert.Equal(16, DetOps.PopCount32(0xAAAAAAAAu));

            Assert.Equal(0x80000000u, DetOps.BitReverse32(1u));
            Assert.Equal(0x12345678u, DetOps.BitReverse32(DetOps.BitReverse32(0x12345678u)));
            Assert.Equal(0x0123456789ABCDEFul, DetOps.BitReverse64(DetOps.BitReverse64(0x0123456789ABCDEFul)));
        }

        [Fact]
        public void WeightsInPlaceOverlappingSpanSafety()
        {
            const uint bx = 8u, by = 6u, wx = 4u, wy = 3u;
            int ns = (int)(wx * wy);
            int nd = (int)(bx * by);

            byte[] src0 = new byte[ns];
            byte[] src1 = new byte[ns];
            for (int i = 0; i < ns; i++)
            {
                src0[i] = (byte)((i * 7 + 3) % 65);
                src1[i] = (byte)((64 - i * 5) % 65);
            }

            // Single-plane UpsampleWeightGridQuiet: in-place vs out-of-place
            byte[] expected = new byte[nd];
            Assert.Equal(AstcError.None, Weights.UpsampleWeightGridQuiet(bx, by, wx, wy, src0, expected));

            byte[] inPlace = new byte[nd];
            src0.CopyTo(inPlace, 0);
            Assert.Equal(AstcError.None, Weights.UpsampleWeightGridQuiet(bx, by, wx, wy, inPlace, inPlace));
            Assert.Equal(expected, inPlace);

            // XUASTC LDR single-plane: in-place vs out-of-place
            byte[] expX0 = new byte[nd];
            Assert.Equal(AstcError.None, Weights.UpsampleWeightGridXuastcLdrQuiet(bx, by, wx, wy, src0, expX0));

            byte[] inPlaceX0 = new byte[nd];
            src0.CopyTo(inPlaceX0, 0);
            Assert.Equal(AstcError.None, Weights.UpsampleWeightGridXuastcLdrQuiet(bx, by, wx, wy, inPlaceX0, inPlaceX0));
            Assert.Equal(expX0, inPlaceX0);

            // XUASTC LDR dual-plane: in-place vs out-of-place
            byte[] expD0 = new byte[nd];
            byte[] expD1 = new byte[nd];
            Assert.Equal(AstcError.None, Weights.UpsampleWeightGridXuastcLdrQuiet(bx, by, wx, wy, src0, expD0, src1, expD1));

            byte[] inPlaceD0 = new byte[nd];
            byte[] inPlaceD1 = new byte[nd];
            src0.CopyTo(inPlaceD0, 0);
            src1.CopyTo(inPlaceD1, 0);
            Assert.Equal(AstcError.None, Weights.UpsampleWeightGridXuastcLdrQuiet(bx, by, wx, wy, inPlaceD0, inPlaceD0, inPlaceD1, inPlaceD1));
            Assert.Equal(expD0, inPlaceD0);
            Assert.Equal(expD1, inPlaceD1);
        }

        [Fact]
        public void Bc7LogBlkEndpointDpcmRgb6ByteResidualsAndBounds()
        {
            var pred = new LogBc7Block();
            Bc7uLogBlk.InitLogBlk(pred, 1u);
            pred.SetEndpointColor(0, 0, new ColorRgba(10, 20, 30, 0));
            pred.SetEndpointColor(0, 1, new ColorRgba(40, 50, 60, 0));
            pred.Pbits[0] = 1;

            var blk = new LogBc7Block();
            Bc7uLogBlk.InitLogBlk(blk, 1u);
            blk.SetEndpointColor(0, 0, new ColorRgba(15, 25, 35, 0));
            blk.SetEndpointColor(0, 1, new ColorRgba(45, 55, 62, 0));
            blk.Pbits[0] = 0;

            // Mode 1 is 3-component RGB -> 6 residuals, 1 shared p-bit.
            byte[] residuals6 = new byte[6];
            byte[] bits1 = new byte[1];
            Bc7uLogBlk.EndpointDpcm(false, pred, 0u, blk, 0u, residuals6, out uint nRes, bits1, out uint nPb);
            Assert.Equal(6u, nRes);
            Assert.Equal(1u, nPb);

            var decoded = new LogBc7Block();
            Bc7uLogBlk.InitLogBlk(decoded, 1u);
            Bc7uLogBlk.EndpointDpcm(true, pred, 0u, decoded, 0u, residuals6, out uint nResDec, bits1, out uint nPbDec);
            Assert.Equal(6u, nResDec);
            Assert.Equal(1u, nPbDec);
            Assert.Equal(blk.GetEndpointColor(0, 0), decoded.GetEndpointColor(0, 0));
            Assert.Equal(blk.GetEndpointColor(0, 1), decoded.GetEndpointColor(0, 1));
            Assert.Equal(blk.Pbits[0], decoded.Pbits[0]);

            // Short residual / p-bit spans must throw ArgumentException
            Assert.Throws<ArgumentException>(() =>
            {
                Span<byte> shortRes = stackalloc byte[5];
                Span<byte> pb = stackalloc byte[1];
                Bc7uLogBlk.EndpointDpcm(true, pred, 0u, decoded, 0u, shortRes, out _, pb, out _);
            });
            Assert.Throws<ArgumentException>(() =>
            {
                Span<byte> res = stackalloc byte[6];
                Span<byte> shortPb = Span<byte>.Empty;
                Bc7uLogBlk.EndpointDpcm(true, pred, 0u, decoded, 0u, res, out _, shortPb, out _);
            });
        }

        [Fact]
        public void LogBc7BlockRejectsOutOfRangeIndices()
        {
            var blk = new LogBc7Block();
            Assert.Throws<ArgumentOutOfRangeException>(() => blk.GetEndpoint(-1, 0, 0));
            Assert.Throws<ArgumentOutOfRangeException>(() => blk.GetEndpoint(3, 0, 0));
            Assert.Throws<ArgumentOutOfRangeException>(() => blk.GetEndpoint(0, 2, 0));
            Assert.Throws<ArgumentOutOfRangeException>(() => blk.GetEndpoint(0, 0, 4));
            Assert.Throws<ArgumentOutOfRangeException>(() => blk.SetEndpoint(3, 0, 0, 1));
            Assert.Throws<ArgumentOutOfRangeException>(() => blk.SetEndpoint(0, -1, 0, 1));
            Assert.Throws<ArgumentOutOfRangeException>(() => blk.SetEndpoint(0, 0, -1, 1));
            Assert.Throws<ArgumentOutOfRangeException>(() => blk.GetEndpointColor(3, 0));
            Assert.Throws<ArgumentOutOfRangeException>(() => blk.SetEndpointColor(0, 2, default));
            Assert.Throws<ArgumentOutOfRangeException>(() => blk.GetWeight(-1, 0));
            Assert.Throws<ArgumentOutOfRangeException>(() => blk.GetWeight(2, 0));
            Assert.Throws<ArgumentOutOfRangeException>(() => blk.GetWeight(0, 16));
            Assert.Throws<ArgumentOutOfRangeException>(() => blk.SetWeight(2, 0, 1));
            Assert.Throws<ArgumentOutOfRangeException>(() => blk.SetWeight(0, -1, 1));
            Assert.Throws<ArgumentOutOfRangeException>(() => blk.GetWeightsSpan(2));
            Assert.Throws<ArgumentOutOfRangeException>(() => blk.GetWeightsSpan(-1));
        }

        [Fact]
        public void PackBc7InvalidBlocksZeroOutputAndReturnFalseRelease()
        {
#if DEBUG
            // Mode < 0, Mode > 7, and mode-4 selector > 1 hit Debug.Assert(false) matching C++ and Rust.
            return;
#else
            var sentinel = new Bc7Block(0x0123456789ABCDEFul, 0xFEDCBA9876543210ul);
            byte[] sentinelBytes = new byte[16];
            sentinel.CopyTo(sentinelBytes);
            byte[] zeros = new byte[16];

            foreach (sbyte badMode in new sbyte[] { sbyte.MinValue, -1, 8, 9, sbyte.MaxValue })
            {
                var blk = new LogBc7Block { Mode = badMode };

                Bc7Block phys = sentinel;
                Assert.False(Bc7uLogBlk.PackBc7(blk, ref phys));
                Assert.Equal(default(Bc7Block), phys);

                byte[] dst = (byte[])sentinelBytes.Clone();
                Assert.False(Bc7uLogBlk.PackBc7(blk, dst));
                Assert.Equal(zeros, dst);
            }

            foreach (byte badSel in new byte[] { 2, 3, 255 })
            {
                var blk = new LogBc7Block();
                Bc7uLogBlk.InitLogBlk(blk, 4u);
                blk.Mode4IndexSelector = badSel;

                Bc7Block phys = sentinel;
                Assert.False(Bc7uLogBlk.PackBc7(blk, ref phys));
                Assert.Equal(default(Bc7Block), phys);

                byte[] dst = (byte[])sentinelBytes.Clone();
                Assert.False(Bc7uLogBlk.PackBc7(blk, dst));
                Assert.Equal(zeros, dst);
            }
#endif
        }

        [Fact]
        public void Bc7uM6FieldHandlesBitsGreaterThan32()
        {
            var blk = new Bc7Block(0x1122334455667788ul, 0x99AABBCCDDEEFF00ul);
            Assert.Equal(0x55667788u, Bc7u.M6Field(in blk, 0u, 33u));
            Assert.Equal(0x55667788u, Bc7u.M6Field(in blk, 0u, 64u));
            Assert.Equal(0x55667788u, Bc7u.M6Field(in blk, 0u, uint.MaxValue));
            Assert.Equal(0xEEFF0011u, Bc7u.M6Field(in blk, 56u, 40u));
            Assert.Equal(0u, Bc7u.M6Field(in blk, 128u, 32u));
            Assert.Equal(0u, Bc7u.M6Field(in blk, 0u, 0u));
        }

        [Fact]
        public void ShortSpanAtomicGuardsDoNotPartiallyWrite()
        {
            byte[] guard12 = new byte[12];
            guard12.AsSpan().Fill(0xA5);

            var u128 = new Uint128(0x0102030405060708ul, 0x090A0B0C0D0E0F10ul);
            Assert.Throws<ArgumentException>(() => u128.ToLeBytes(guard12));
            Assert.All(guard12, b => Assert.Equal((byte)0xA5, b));
            Assert.Throws<ArgumentException>(() => Uint128.FromLeBytes(guard12));

            var astc = new AstcBlock(0x0102030405060708ul, 0x090A0B0C0D0E0F10ul);
            Assert.Throws<ArgumentException>(() => astc.CopyTo(guard12));
            Assert.All(guard12, b => Assert.Equal((byte)0xA5, b));
            Assert.Throws<ArgumentException>(() => AstcBlock.FromBytes(guard12));

            var bc7 = new Bc7Block(0x0102030405060708ul, 0x090A0B0C0D0E0F10ul);
            Assert.Throws<ArgumentException>(() => bc7.CopyTo(guard12));
            Assert.All(guard12, b => Assert.Equal((byte)0xA5, b));
            Assert.Throws<ArgumentException>(() => Bc7Block.FromBytes(guard12));

            byte[] guard3 = { 0x5A, 0x5A, 0x5A };
            var color = new ColorRgba(1, 2, 3, 4);
            Assert.Throws<ArgumentException>(() => color.CopyTo(guard3));
            Assert.All(guard3, b => Assert.Equal((byte)0x5A, b));
            Assert.Throws<ArgumentException>(() => ColorRgba.FromBytes(guard3));

            var px = new ColorRgba[16];
            px.AsSpan().Fill(new ColorRgba(10, 20, 30, 255));
            Assert.Throws<ArgumentException>(() => Bc7fAnalytical.FastPackBc7AutoRgba(guard12, px));
            Assert.All(guard12, b => Assert.Equal((byte)0xA5, b));

            Assert.Throws<ArgumentException>(() => Bc7fPack.PackMode5Solid(guard12, color));
            Assert.All(guard12, b => Assert.Equal((byte)0xA5, b));

            var shortPx = new ColorRgba[15];
            Assert.Throws<ArgumentException>(() => Bc7fAnalytical.FastPackBc7AutoRgba(out _, shortPx));

            // Zero-copy Pack.PackAstcBlockQuiet / PackAstcBlockXuastcLdrInternal short-span guard
            var solidLog = new LogAstcBlock();
            Blocks.SetLdrSolidBlock(solidLog, 10u, 20u, 30u, 255u);
            Assert.Throws<ArgumentException>(() => Pack.PackAstcBlockQuiet(solidLog, guard12));
            Assert.All(guard12, b => Assert.Equal((byte)0xA5, b));
            Assert.Throws<ArgumentException>(() => Pack.PackAstcBlockXuastcLdrInternal(solidLog, guard12, out _));
            Assert.All(guard12, b => Assert.Equal((byte)0xA5, b));
        }
    }
}
