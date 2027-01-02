// ZstdSharpTests.cs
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

// Unit tests ported 1-to-1 from rust/xuastc-dec/src/xuastc/zstd_tests.rs
// exercising BasisUniversal.XuastcDec.ZstdSharp.ZstdSharpDecompressor.

using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Runtime.CompilerServices;
using System.Threading.Tasks;
using BasisUniversal.XuastcDec;
using BasisUniversal.XuastcDec.ZstdSharp;
using Xunit;
using ZstdSharp;
using ZstdSharp.Unsafe;

namespace BasisUniversal.Tests
{
    public class ZstdSharpTests
    {
        // Real XUASTC Zstd side section (KTX2 corpus): 204 bytes -> 508 bytes; FNV = 0x50A9_74C8_072C_7A33.
        private static readonly byte[] RealSection =
        {
            0x28, 0xB5, 0x2F, 0xFD, 0x60, 0xFC, 0x00, 0x15, 0x06, 0x00, 0x26, 0xD3, 0x1D, 0x0F, 0xA0, 0x17,
            0x24, 0x8D, 0x01, 0xFF, 0xFF, 0x79, 0x81, 0x58, 0xDB, 0xC8, 0x96, 0x32, 0x05, 0x18, 0x00, 0x17,
            0x00, 0x1A, 0x00, 0x59, 0x05, 0x83, 0xF3, 0x2E, 0x20, 0xE4, 0x42, 0x92, 0x9A, 0x17, 0x5E, 0x0F,
            0x20, 0x93, 0x7C, 0xA6, 0x20, 0xE7, 0xA7, 0x00, 0xBF, 0x17, 0x1A, 0x37, 0x97, 0x12, 0x83, 0xB3,
            0x5F, 0x88, 0x7C, 0xB7, 0x0B, 0x5D, 0xA6, 0x54, 0x72, 0xA1, 0x20, 0x4F, 0xF5, 0x82, 0xAE, 0xE2,
            0x2E, 0x67, 0x09, 0xB3, 0x9A, 0xFD, 0x22, 0xC0, 0x30, 0x81, 0xF1, 0x4B, 0xA2, 0x90, 0x15, 0x4D,
            0x37, 0xB2, 0x81, 0x41, 0xE6, 0x45, 0x4F, 0x15, 0x66, 0xF9, 0x00, 0x0E, 0x4B, 0x16, 0x31, 0x53,
            0xCD, 0x22, 0xBD, 0x5C, 0x84, 0xEE, 0x0E, 0x99, 0x91, 0x3C, 0x7B, 0xA3, 0xF2, 0x2D, 0x17, 0x41,
            0xB2, 0xE4, 0x29, 0x0B, 0x1F, 0x28, 0x50, 0x22, 0x21, 0x24, 0xF5, 0x01, 0x10, 0x10, 0xC2, 0x56,
            0x1D, 0x58, 0x45, 0xA0, 0x02, 0x44, 0x57, 0x91, 0x2C, 0x63, 0x17, 0x83, 0x4B, 0xFD, 0x00, 0x1A,
            0x12, 0x1B, 0x9D, 0x11, 0x0C, 0x30, 0x80, 0xC8, 0x3C, 0xDC, 0xA8, 0x87, 0xCF, 0x3E, 0x12, 0x40,
            0x39, 0xE9, 0x86, 0x8B, 0xFD, 0x2F, 0xA4, 0x05, 0x0B, 0x93, 0x65, 0x43, 0xD4, 0x61, 0x29, 0x2B,
            0x0E, 0xD6, 0xD3, 0x3A, 0x08, 0xA1, 0x5A, 0x6D, 0x69, 0xAE, 0xE2, 0x78,
        };

        private const int RealLen = 508;
        private const ulong RealFnv = 0x50A9_74C8_072C_7A33ul;

        private static readonly ZstdSharpDecompressor Dec = ZstdSharpDecompressor.Instance;

        private static ulong FnvStudy(ReadOnlySpan<byte> p)
        {
            unchecked
            {
                ulong h = 1_469_598_103_934_665_603ul;
                for (int i = 0; i < p.Length; i++)
                    h = (h ^ p[i]) * 0x0100_0000_01B3ul;
                return h;
            }
        }

        private static string FindRepoZstdDataDir([CallerFilePath] string sourceFile = "")
        {
            string? dir = Path.GetDirectoryName(sourceFile);
            while (!string.IsNullOrEmpty(dir))
            {
                string candidate = Path.Combine(dir, "rust", "xuastc-dec", "tests", "data", "zstd");
                if (Directory.Exists(candidate))
                    return candidate;
                dir = Path.GetDirectoryName(dir);
            }
            throw new DirectoryNotFoundException("Could not locate rust/xuastc-dec/tests/data/zstd from " + sourceFile);
        }

        private static byte[] LoadData(string relPath) => File.ReadAllBytes(Path.Combine(FindRepoZstdDataDir(), relPath));

        private static byte[] StudyStream(string name) => LoadData(Path.Combine("study", name));

        private static byte[] StudyPayload()
        {
            byte[] data = new byte[1000];
            for (int i = 0; i < data.Length; i++)
                data[i] = unchecked((byte)(((i * 7) ^ (i >> 3)) & 0xFF));
            return data;
        }

        private static byte[] CompressSample(ReadOnlySpan<byte> payload, bool withChecksum)
        {
            using var comp = new Compressor(3);
            comp.SetParameter(ZSTD_cParameter.ZSTD_c_checksumFlag, withChecksum ? 1 : 0);
            return comp.Wrap(payload).ToArray();
        }

        private static byte[] MakeSkippable(byte magicLow, byte[] payload)
        {
            byte[] f = new byte[8 + payload.Length];
            f[0] = (byte)(0x50 | (magicLow & 0x0F));
            f[1] = 0x2A;
            f[2] = 0x4D;
            f[3] = 0x18;
            BinaryPrimitives.WriteUInt32LittleEndian(f.AsSpan(4, 4), (uint)payload.Length);
            Buffer.BlockCopy(payload, 0, f, 8, payload.Length);
            return f;
        }

        private static byte[] Concat(params byte[][] parts)
        {
            int total = parts.Sum(p => p.Length);
            byte[] result = new byte[total];
            int pos = 0;
            foreach (byte[] p in parts)
            {
                Buffer.BlockCopy(p, 0, result, pos, p.Length);
                pos += p.Length;
            }
            return result;
        }

        private static byte[] Repeat(byte[] src, int count)
        {
            byte[] result = new byte[src.Length * count];
            for (int i = 0; i < count; i++)
                Buffer.BlockCopy(src, 0, result, i * src.Length, src.Length);
            return result;
        }

        // Hand-made Zstd frame (RFC 8878 §3.1.1) for test vectors only: FHD + optional window + FCS + last raw block.
        private static byte[] RawFrame(byte fhd, byte? window, byte[] fcs, byte[] payload)
        {
            var list = new List<byte> { 0x28, 0xB5, 0x2F, 0xFD, fhd };
            if (window.HasValue)
                list.Add(window.Value);
            list.AddRange(fcs);
            uint bh = ((uint)payload.Length << 3) | 1u; // raw block, last
            list.Add(unchecked((byte)bh));
            list.Add(unchecked((byte)(bh >> 8)));
            list.Add(unchecked((byte)(bh >> 16)));
            list.AddRange(payload);
            return list.ToArray();
        }

        private static byte[] Fcs2(ushort n)
        {
            byte[] b = new byte[2];
            BinaryPrimitives.WriteUInt16LittleEndian(b, (ushort)(n - 256));
            return b;
        }

        private static byte[] RleFrame(byte fhd, byte[] fcs, int blocks, byte fillByte)
        {
            var list = new List<byte> { 0x28, 0xB5, 0x2F, 0xFD, fhd, 0x38 };
            list.AddRange(fcs);
            for (int i = 0; i < blocks; i++)
            {
                uint bh = (131_072u << 3) | (1u << 1) | (i + 1 == blocks ? 1u : 0u);
                list.Add(unchecked((byte)bh));
                list.Add(unchecked((byte)(bh >> 8)));
                list.Add(unchecked((byte)(bh >> 16)));
                list.Add(fillByte);
            }
            return list.ToArray();
        }

        [Fact]
        public void RoundTrips()
        {
            byte[] sample = LoadData("sample.bin");
            byte[] sampleZst = LoadData("sample.zst");
            byte[] sampleChecksumZst = LoadData("sample_checksum.zst");

            Assert.True(Dec.TryDecompress(sampleZst, sample.Length, out byte[] out1, out ZstdError err1), err1.ToString());
            Assert.Equal(sample, out1);

            Assert.True(Dec.TryDecompress(sampleChecksumZst, sample.Length, out byte[] out2, out ZstdError err2), err2.ToString());
            Assert.Equal(sample, out2);

            // Also round-trip frames compressed by ZstdSharp.Compressor (with and without checksum)
            byte[] genNoCk = CompressSample(sample, withChecksum: false);
            byte[] genCk = CompressSample(sample, withChecksum: true);
            Assert.True(Dec.TryDecompress(genNoCk, sample.Length, out byte[] out3, out ZstdError err3), err3.ToString());
            Assert.Equal(sample, out3);
            Assert.True(Dec.TryDecompress(genCk, sample.Length, out byte[] out4, out ZstdError err4), err4.ToString());
            Assert.Equal(sample, out4);

            Assert.True(Dec.TryDecompress(RealSection, int.MaxValue, out byte[] real, out ZstdError errReal), errReal.ToString());
            Assert.Equal(RealLen, real.Length);
            Assert.Equal(RealFnv, FnvStudy(real));

            Assert.True(Dec.TryDecompress(ReadOnlySpan<byte>.Empty, 0, out byte[] empty, out ZstdError errEmpty), errEmpty.ToString());
            Assert.Empty(empty);

            // Negative maxOutput rejected
            Assert.False(Dec.TryDecompress(sampleZst, -1, out _, out ZstdError errNeg));
            Assert.Equal(ZstdErrorKind.OutputTooLarge, errNeg.Kind);
        }

        [Fact]
        public void SkippableFramesMatchCppFirstFrameParity()
        {
            byte[] sample = LoadData("sample.bin");
            byte[] sampleZst = LoadData("sample.zst");

            // Trailing skippable frame after a valid frame with FCS is accepted (matches C++ ZSTD_getFrameContentSize + ZSTD_decompress).
            byte[] trailingSkip = Concat(
                sampleZst,
                MakeSkippable(0xF, System.Text.Encoding.ASCII.GetBytes("meta")));
            Assert.True(Dec.TryDecompress(trailingSkip, sample.Length, out byte[] gotTrail, out ZstdError errTrail), errTrail.ToString());
            Assert.Equal(sample, gotTrail);

            // Leading skippable frame declares 0 bytes; non-empty following frame must be rejected (matches C++).
            byte[] leadingSkip = Concat(
                MakeSkippable(0, System.Text.Encoding.ASCII.GetBytes("hello")),
                sampleZst);
            Assert.False(Dec.TryDecompress(leadingSkip, sample.Length, out _, out ZstdError errLead));
            Assert.Equal(DecodeErrorKind.CorruptData, errLead.ErrorKind);

            // Skippable-only stream declares 0 bytes and produces 0 bytes (accepted, matches C++).
            byte[] onlySkip = MakeSkippable(3, System.Text.Encoding.ASCII.GetBytes("only"));
            Assert.True(Dec.TryDecompress(onlySkip, 0, out byte[] gotOnly, out ZstdError errOnly), errOnly.ToString());
            Assert.Empty(gotOnly);

            // Truncated skippable frame is an error, never a throw — in both TryGetDeclaredSize and TryDecompress.
            byte[] trunc = MakeSkippable(0, System.Text.Encoding.ASCII.GetBytes("abc"));
            Assert.True(Dec.TryGetDeclaredSize(trunc, out ulong validSkipDecl, out ZstdError validSkipErr), validSkipErr.ToString());
            Assert.Equal(0ul, validSkipDecl);

            Assert.False(Dec.TryGetDeclaredSize(trunc.AsSpan(0, 4), out _, out ZstdError errSkipHdr4));
            Assert.Equal(ZstdErrorKind.Decode, errSkipHdr4.Kind);
            Assert.False(Dec.TryGetDeclaredSize(trunc.AsSpan(0, 7), out _, out ZstdError errSkipHdr7));
            Assert.Equal(ZstdErrorKind.Decode, errSkipHdr7.Kind);

            Assert.False(Dec.TryGetDeclaredSize(trunc.AsSpan(0, trunc.Length - 1), out _, out ZstdError errSkipTruncDecl));
            Assert.Equal(ZstdErrorKind.Decode, errSkipTruncDecl.Kind);
            Assert.Contains("truncated Zstd skippable frame", errSkipTruncDecl.ToString(), StringComparison.Ordinal);

            // Overflow-safe check: 8-byte skippable header claiming u32::MAX payload bytes.
            byte[] hugeSkip = { 0x50, 0x2A, 0x4D, 0x18, 0xFF, 0xFF, 0xFF, 0xFF };
            Assert.False(Dec.TryGetDeclaredSize(hugeSkip, out _, out ZstdError errSkipHugeDecl));
            Assert.Equal(ZstdErrorKind.Decode, errSkipHugeDecl.Kind);
            Assert.Contains("truncated Zstd skippable frame", errSkipHugeDecl.ToString(), StringComparison.Ordinal);

            Assert.False(Dec.TryDecompress(trunc.AsSpan(0, trunc.Length - 1), 100, out _, out _));
        }

        [Fact]
        public void ChecksumVerified()
        {
            byte[] sampleChecksumZst = LoadData("sample_checksum.zst");
            int n = sampleChecksumZst.Length;

            for (int i = n - 4; i < n; i++)
            {
                byte[] m = (byte[])sampleChecksumZst.Clone();
                m[i] ^= 1;
                Assert.False(Dec.TryDecompress(m, 1 << 20, out _, out ZstdError err));
                Assert.Equal(ZstdErrorKind.ChecksumMismatch, err.Kind);
                Assert.Equal(DecodeErrorKind.CorruptData, err.ErrorKind);
            }

            foreach (int i in new[] { n / 4, n / 2, (3 * n) / 4 })
            {
                for (int b = 0; b < 8; b++)
                {
                    byte[] m = (byte[])sampleChecksumZst.Clone();
                    m[i] ^= (byte)(1 << b);
                    Assert.False(Dec.TryDecompress(m, 1 << 20, out _, out _));
                }
            }
        }

        [Fact]
        public void OutputCap()
        {
            byte[] sample = LoadData("sample.bin");
            byte[] sampleZst = LoadData("sample.zst");
            byte[] sampleChecksumZst = LoadData("sample_checksum.zst");

            void AssertDeclaredTooLarge(byte[] src, int maxOutput, int declared)
            {
                Assert.False(Dec.TryDecompress(src, maxOutput, out _, out ZstdError err));
                Assert.Equal(ZstdError.DeclaredSizeTooLarge((ulong)declared, (ulong)maxOutput), err);
                Assert.Equal(DecodeErrorKind.LimitExceeded, err.ErrorKind);
            }

            AssertDeclaredTooLarge(sampleZst, sample.Length - 1, sample.Length);
            AssertDeclaredTooLarge(sampleChecksumZst, 0, sample.Length);
            AssertDeclaredTooLarge(RealSection, RealLen - 1, RealLen);

            // Multi-frame input whose total output exceeds frame 0's declared size is rejected (matches C++ ZSTD_decompress).
            byte[] repeated = Repeat(sampleZst, 50);
            Assert.False(Dec.TryDecompress(repeated, 4 * sample.Length, out _, out ZstdError errRep));
            Assert.Equal(ZstdError.ContentSizeMismatch((ulong)sample.Length, (ulong)(2 * sample.Length)), errRep);
            Assert.Equal(DecodeErrorKind.CorruptData, errRep.ErrorKind);

            // Skippable frame 0 declares 0 bytes, so a huge Frame 2 exceeds frame 0's expected total (0) upfront without allocating.
            byte[] hugeFcs2 = new byte[4];
            BinaryPrimitives.WriteUInt32LittleEndian(hugeFcs2, 0x1000_0000u);
            byte[] skipThenHuge = Concat(
                MakeSkippable(2, System.Text.Encoding.ASCII.GetBytes("meta")),
                RawFrame(0x80, 0, hugeFcs2, new byte[] { 1, 2, 3, 4 }));
            Assert.False(Dec.TryDecompress(skipThenHuge, 1024, out _, out ZstdError errSkipHuge));
            Assert.Equal(ZstdError.ContentSizeMismatch(0ul, 0x1000_0000ul), errSkipHuge);
            Assert.Equal(DecodeErrorKind.CorruptData, errSkipHuge.ErrorKind);

            // Multi-frame where Frame 2 produces additional bytes past Frame 0's declared size is rejected.
            byte[] twoSamples = Concat(sampleZst, sampleZst);
            int capPartialSecond = sample.Length + 17;
            Assert.False(Dec.TryDecompress(twoSamples, capPartialSecond, out _, out ZstdError errSecond));
            Assert.Equal(ZstdError.ContentSizeMismatch((ulong)sample.Length, (ulong)(2 * sample.Length)), errSecond);
            Assert.Equal(DecodeErrorKind.CorruptData, errSecond.ErrorKind);

            // Frames without a declared size (ZSTD_CONTENTSIZE_UNKNOWN) are rejected upfront (matches C++).
            byte[] nofcs = StudyStream("std_flag0_data1000_nofcs.zst");
            Assert.False(Dec.TryDecompress(nofcs, 1000, out _, out ZstdError errNoFcs));
            Assert.Equal(ZstdErrorKind.Decode, errNoFcs.Kind);
            Assert.Equal(DecodeErrorKind.CorruptData, errNoFcs.ErrorKind);

            // Huge 8-byte declared size rejected upfront without allocating.
            byte[] maxFcs = new byte[8];
            BinaryPrimitives.WriteUInt64LittleEndian(maxFcs, ulong.MaxValue);
            byte[] huge8 = RleFrame(0xC0, maxFcs, 1, 0);
            Assert.False(Dec.TryDecompress(huge8, int.MaxValue, out _, out ZstdError errHuge8));
            Assert.Equal(ZstdError.DeclaredSizeTooLarge(ulong.MaxValue, (ulong)int.MaxValue), errHuge8);

            // Repeated no-FCS frames are also rejected upfront.
            byte[] nofcs3 = Repeat(nofcs, 3);
            Assert.False(Dec.TryDecompress(nofcs3, 3000, out _, out ZstdError errNoFcs3));
            Assert.Equal(ZstdErrorKind.Decode, errNoFcs3.Kind);
        }

        [Fact]
        public void CppStudyStreams()
        {
            byte[] data = StudyPayload();
            // Exact C++ ZSTD_getFrameContentSize() + ZSTD_decompress() parity:
            // frame 0 must declare the total output size (or be skippable for 0 bytes).
            (string Name, int? WantLen)[] cases =
            {
                ("EDITED_declared0_raw16.zst", null),
                ("EDITED_declared0_rle5000.zst", null),
                ("EDITED_empty_fcs0+garbage12.zst", null),
                ("EDITED_skippable+data1000.zst", null),
                ("EDITED_skippable_only.zst", 0),
                ("cat_data1000+empty_fcs0.zst", 1000),
                ("cat_empty_fcs0+data1000.zst", null),
                ("cat_flag0empty_nofcs+data1000.zst", null),
                ("std_data1000_fcs.zst", 1000),
                ("std_empty_fcs0.zst", 0),
                ("std_flag0_data1000_nofcs.zst", null),
                ("std_flag0_empty_nofcs.zst", null),
                ("std_stream_data1000_nofcs.zst", null),
                ("std_stream_empty.zst", null),
            };

            foreach (var (name, want) in cases)
            {
                bool ok = Dec.TryDecompress(StudyStream(name), 1 << 20, out byte[] got, out ZstdError err);
                if (want.HasValue)
                {
                    Assert.True(ok, $"{name}: expected {want.Value} bytes, got error {err}");
                    Assert.Equal(want.Value, got.Length);
                    if (want.Value > 0)
                        Assert.Equal(data, got);
                }
                else
                {
                    Assert.False(ok, $"{name}: expected error, got {got.Length} bytes");
                    Assert.Equal(DecodeErrorKind.CorruptData, err.ErrorKind);
                }
            }
        }

        [Fact]
        public void DeclaredSizes()
        {
            byte[] payload = new byte[300];
            payload.AsSpan().Fill(0xAB);

            // Declares exactly what it holds
            byte[] exact = RawFrame(0x40, 0, Fcs2(300), payload);
            Assert.True(Dec.TryDecompress(exact, 1000, out byte[] gotExact, out ZstdError errExact), errExact.ToString());
            Assert.Equal(payload, gotExact);

            // Declares more than it holds: exact ContentSizeMismatch(400, 300)
            byte[] more = RawFrame(0x40, 0, Fcs2(400), payload);
            Assert.False(Dec.TryDecompress(more, 1000, out _, out ZstdError errMore));
            Assert.Equal(ZstdError.ContentSizeMismatch(400ul, 300ul), errMore);
            Assert.Equal(DecodeErrorKind.CorruptData, errMore.ErrorKind);

            // Declares less than it holds: exact ContentSizeMismatch(256, 257)
            byte[] less = RawFrame(0x40, 0, Fcs2(256), payload);
            Assert.False(Dec.TryDecompress(less, 1000, out _, out ZstdError errLess));
            Assert.Equal(ZstdError.ContentSizeMismatch(256ul, 257ul), errLess);
            Assert.Equal(DecodeErrorKind.CorruptData, errLess.ErrorKind);

            // Invalid Window_Descriptor (> 128 MiB) must be rejected as Decode BEFORE DeclaredSizeTooLarge!
            byte[] hugeFcsForBadWin = new byte[4];
            BinaryPrimitives.WriteUInt32LittleEndian(hugeFcsForBadWin, 0xFFFF_FFF0u);
            // wd = 0xFF => exponent=31 (windowLog=41 >> 27)
            byte[] badWinHugeFcs = RawFrame(0x80, 0xFF, hugeFcsForBadWin, payload);
            Assert.False(Dec.TryGetDeclaredSize(badWinHugeFcs, out _, out ZstdError errBadWinHdr));
            Assert.Equal(ZstdErrorKind.Decode, errBadWinHdr.Kind);
            Assert.False(Dec.TryDecompress(badWinHugeFcs, 1 << 20, out _, out ZstdError errBadWinDec));
            Assert.Equal(ZstdErrorKind.Decode, errBadWinDec.Kind);

            // wd = 0x89 => exponent=17 (windowLog=27), mantissa=1 => 144 MiB > 128 MiB => Decode
            byte[] badWinMantissa = RawFrame(0x40, 0x89, Fcs2(300), payload);
            Assert.False(Dec.TryGetDeclaredSize(badWinMantissa, out _, out ZstdError errBadWinM));
            Assert.Equal(ZstdErrorKind.Decode, errBadWinM.Kind);
            Assert.False(Dec.TryDecompress(badWinMantissa, 1000, out _, out ZstdError errBadWinMDec));
            Assert.Equal(ZstdErrorKind.Decode, errBadWinMDec.Kind);

            // wd = 0x88 => exponent=17 (windowLog=27), mantissa=0 => exact 128 MiB => accepted
            byte[] exact128MiBWin = RawFrame(0x40, 0x88, Fcs2(300), payload);
            Assert.True(Dec.TryGetDeclaredSize(exact128MiBWin, out ulong exact128Decl, out _));
            Assert.Equal(300ul, exact128Decl);
            Assert.True(Dec.TryDecompress(exact128MiBWin, 1000, out byte[] exact128Out, out ZstdError err128), err128.ToString());
            Assert.Equal(payload, exact128Out);

            // Huge claim rejected from header without decompressing
            byte[] hugeFcs = new byte[4];
            BinaryPrimitives.WriteUInt32LittleEndian(hugeFcs, 0xFFFF_FFF0u);
            byte[] huge = RawFrame(0x80, 0, hugeFcs, payload);
            Assert.False(Dec.TryDecompress(huge, 1 << 20, out _, out ZstdError errHuge));
            Assert.Equal(ZstdError.DeclaredSizeTooLarge(0xFFFF_FFF0ul, 1ul << 20), errHuge);
            Assert.True(Dec.TryGetDeclaredSize(huge, out ulong hugeDecl, out _));
            Assert.Equal(0xFFFF_FFF0ul, hugeDecl);

            // Declared 0 in single-segment form: data rejected, empty accepted
            Assert.False(Dec.TryDecompress(RawFrame(0x20, null, new byte[] { 0 }, payload), 1000, out _, out _));
            Assert.True(Dec.TryDecompress(RawFrame(0x20, null, new byte[] { 0 }, Array.Empty<byte>()), 1000, out byte[] emptyOut, out _));
            Assert.Empty(emptyOut);

            // Explicit 4-byte FCS=0 with window descriptor and non-empty payload: libzstd/ZstdSharp rejects it (matching C++).
            byte[] zero4 = RawFrame(0x80, 0, new byte[4], payload);
            Assert.False(Dec.TryDecompress(zero4, 1000, out _, out ZstdError errZero4));
            Assert.Equal(DecodeErrorKind.CorruptData, errZero4.ErrorKind);

            // TryGetDeclaredSize: empty, skippable, fcs, nofcs, garbage
            Assert.True(Dec.TryGetDeclaredSize(ReadOnlySpan<byte>.Empty, out ulong sEmpty, out _));
            Assert.Equal(0ul, sEmpty);

            Assert.True(Dec.TryGetDeclaredSize(StudyStream("EDITED_skippable+data1000.zst"), out ulong sSkip, out _));
            Assert.Equal(0ul, sSkip);

            Assert.True(Dec.TryGetDeclaredSize(StudyStream("std_data1000_fcs.zst"), out ulong s1000, out _));
            Assert.Equal(1000ul, s1000);

            // No-FCS frame 0 returns false (ZSTD_CONTENTSIZE_UNKNOWN) matching C++ xuastc_ldr_check_side_content_sizes().
            Assert.False(Dec.TryGetDeclaredSize(StudyStream("std_flag0_data1000_nofcs.zst"), out _, out ZstdError errNoFcsDecl));
            Assert.Equal(ZstdErrorKind.Decode, errNoFcsDecl.Kind);

            Assert.False(Dec.TryGetDeclaredSize(System.Text.Encoding.ASCII.GetBytes("garbage"), out _, out ZstdError errGarbage));
            Assert.Equal(ZstdErrorKind.Decode, errGarbage.Kind);
        }

        [Fact]
        public void ErrorKindsAndMessages()
        {
            (ZstdError Err, DecodeErrorKind Kind)[] cases =
            {
                (ZstdError.Decode("x"), DecodeErrorKind.CorruptData),
                (ZstdError.ChecksumMismatch(), DecodeErrorKind.CorruptData),
                (ZstdError.ContentSizeMismatch(1ul, 2ul), DecodeErrorKind.CorruptData),
                (ZstdError.OutputTooLarge(1), DecodeErrorKind.LimitExceeded),
                (ZstdError.DeclaredSizeTooLarge(2ul, 1ul), DecodeErrorKind.LimitExceeded),
                (ZstdError.OutOfMemory(), DecodeErrorKind.OutOfMemory),
                (ZstdError.MissingProvider(), DecodeErrorKind.Unsupported),
            };
            foreach (var (err, kind) in cases)
            {
                Assert.Equal(kind, err.ErrorKind);
                Assert.False(string.IsNullOrEmpty(err.ToString()));
            }
        }

        [Fact]
        public void GarbageAndTruncatedInput()
        {
            Assert.False(Dec.TryDecompress(System.Text.Encoding.ASCII.GetBytes("not zstd at all"), 1 << 20, out _, out ZstdError err1));
            Assert.Equal(ZstdErrorKind.Decode, err1.Kind);

            Assert.False(Dec.TryDecompress(new byte[] { 0x28, 0xB5, 0x2F, 0xFD }, 1 << 20, out _, out ZstdError err2));
            Assert.Equal(ZstdErrorKind.Decode, err2.Kind);

            byte[] sampleZst = LoadData("sample.zst");
            byte[] sampleChecksumZst = LoadData("sample_checksum.zst");
            foreach (byte[] src in new[] { sampleZst, sampleChecksumZst, RealSection })
            {
                for (int n = 1; n < src.Length; n++)
                {
                    Assert.False(Dec.TryDecompress(src.AsSpan(0, n), 1 << 20, out _, out _), $"truncated to {n} should fail");
                }
            }

            // Trailing garbage after a valid frame must fail
            byte[] trailing = Concat(sampleZst, new byte[] { (byte)'x' });
            Assert.False(Dec.TryDecompress(trailing, 1 << 20, out _, out _));
        }

        [Fact]
        public void MutationsNeverThrowOrExceedCap()
        {
            ulong x = 0x9E37_79B9_7F4A_7C15ul;
            ulong Next()
            {
                unchecked
                {
                    x ^= x << 13;
                    x ^= x >> 7;
                    x ^= x << 17;
                    return x;
                }
            }

            const int cap = 1 << 16;
            byte[] sampleZst = LoadData("sample.zst");
            byte[] sampleChecksumZst = LoadData("sample_checksum.zst");
            foreach (byte[] src in new[] { sampleZst, sampleChecksumZst, RealSection })
            {
                for (int iter = 0; iter < 3000; iter++)
                {
                    byte[] m = (byte[])src.Clone();
                    int flips = (int)(Next() % 4ul) + 1;
                    for (int k = 0; k < flips; k++)
                    {
                        int idx = (int)(Next() % (ulong)m.Length);
                        m[idx] ^= (byte)(1 << (int)(Next() % 8ul));
                    }
                    if (Dec.TryDecompress(m, cap, out byte[] v, out _))
                    {
                        Assert.True(v.Length <= cap);
                    }
                }
            }
        }

        [Fact]
        public void OutputPastLimitMultiChunk()
        {
            const int total = 3 * 131_072;
            byte[] nofcs = RleFrame(0x00, Array.Empty<byte>(), 3, 0x5A);

            // Frame 0 without FCS is rejected upfront (matches C++ ZSTD_CONTENTSIZE_UNKNOWN).
            Assert.False(Dec.TryDecompress(nofcs, total, out _, out ZstdError errNoFcs));
            Assert.Equal(ZstdErrorKind.Decode, errNoFcs.Kind);

            byte[] MakeFcsRle(uint n)
            {
                byte[] fcs = new byte[4];
                BinaryPrimitives.WriteUInt32LittleEndian(fcs, n);
                return RleFrame(0x80, fcs, 3, 0xC3);
            }

            Assert.True(Dec.TryDecompress(MakeFcsRle(393_216u), total, out byte[] okFcs, out ZstdError errFcs), errFcs.ToString());
            Assert.Equal(total, okFcs.Length);
            Assert.All(okFcs, b => Assert.Equal(0xC3, b));

            // Respects maxOutput cap upfront via DeclaredSizeTooLarge.
            Assert.False(Dec.TryDecompress(MakeFcsRle(393_216u), total - 1, out _, out ZstdError errCap));
            Assert.Equal(ZstdError.DeclaredSizeTooLarge(393_216ul, (ulong)(total - 1)), errCap);

            Assert.False(Dec.TryDecompress(MakeFcsRle(100_000u), total, out _, out ZstdError errSmall));
            Assert.Equal(ZstdError.ContentSizeMismatch(100_000ul, 100_001ul), errSmall);
            Assert.Equal(DecodeErrorKind.CorruptData, errSmall.ErrorKind);

            Assert.False(Dec.TryDecompress(MakeFcsRle(393_217u), 1 << 20, out _, out ZstdError errBig));
            Assert.Equal(ZstdError.ContentSizeMismatch(393_217ul, 393_216ul), errBig);
            Assert.Equal(DecodeErrorKind.CorruptData, errBig.ErrorKind);

            // Trailing empty frame (FCS=0) after a multi-chunk FCS frame succeeds (matches C++).
            byte[] emptyFcs0 = RawFrame(0x20, null, new byte[] { 0 }, Array.Empty<byte>());
            byte[] fcsPlusEmpty = Concat(MakeFcsRle(393_216u), emptyFcs0);
            Assert.True(Dec.TryDecompress(fcsPlusEmpty, total, out byte[] okPlusEmpty, out ZstdError errPlusEmpty), errPlusEmpty.ToString());
            Assert.Equal(total, okPlusEmpty.Length);

            // Two concatenated non-empty FCS frames exceed frame 0's declared size and fail (matches C++).
            byte[] two = Concat(MakeFcsRle(393_216u), MakeFcsRle(393_216u));
            Assert.False(Dec.TryDecompress(two, 2 * total, out _, out ZstdError errTwo));
            Assert.Equal(ZstdError.ContentSizeMismatch((ulong)total, (ulong)(2 * total)), errTwo);
            Assert.Equal(DecodeErrorKind.CorruptData, errTwo.ErrorKind);
        }

        [Fact]
        public void ThreadSafetySharedInstance()
        {
            byte[] sample = LoadData("sample.bin");
            byte[] sampleZst = LoadData("sample.zst");
            byte[] sampleChecksumZst = LoadData("sample_checksum.zst");

            Parallel.For(0, 64, i =>
            {
                if ((i & 1) == 0)
                {
                    Assert.True(Dec.TryDecompress(sampleZst, sample.Length, out byte[] d, out ZstdError e), e.ToString());
                    Assert.Equal(sample, d);
                }
                else if ((i & 2) == 0)
                {
                    Assert.True(Dec.TryDecompress(sampleChecksumZst, sample.Length, out byte[] d, out ZstdError e), e.ToString());
                    Assert.Equal(sample, d);
                }
                else
                {
                    Assert.True(Dec.TryDecompress(RealSection, RealLen, out byte[] d, out ZstdError e), e.ToString());
                    Assert.Equal(RealFnv, FnvStudy(d));
                }
            });
        }
    }
}
