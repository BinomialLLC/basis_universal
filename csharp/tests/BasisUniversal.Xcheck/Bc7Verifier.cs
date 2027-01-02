// Bc7Verifier.cs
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
using System.Buffers.Binary;
using System.Globalization;
using System.IO;
using BasisUniversal.Bc7f;
using BasisUniversal.Bc7fAstc;

namespace BasisUniversal.Xcheck
{
    /// <summary>
    /// Replays live C++ BC7 oracle binary dumps (<c>decode-rand</c> / <c>decode-raw</c> and
    /// <c>encode-rand</c> / <c>encode-raw</c>) against <see cref="Bc7u"/>, <see cref="Bc7uLogBlk"/>,
    /// and <see cref="Bc7fAnalytical"/>.
    /// </summary>
    internal static class Bc7Verifier
    {
        private const int MaxReportedMismatches = 10;

        // Decode record: 16 + 1 + 64 + 1 + 1 + 16 + 1 + 64 = 164 bytes
        private const int DecodeRecordSize = 164;

        // Encode record: 64 + 18 * (20 + 20 + 16 + 20) = 64 + 18 * 76 = 1432 bytes
        private const int EncodeFlagSetCount = 18;
        private const int EncodePerFlagBytes = 76;
        private const int EncodeRecordSize = 64 + EncodeFlagSetCount * EncodePerFlagBytes;

        // ASTC record: 64 (px) + 16 (bc7) + 6 * (1 + 16 + 1 + 16) = 80 + 6 * 34 = 284 bytes
        private const int AstcFlagSetCount = 6;
        private const int AstcPerFlagBytes = 34;
        private const int AstcRecordSize = 80 + AstcFlagSetCount * AstcPerFlagBytes;

        // Exact 6 flag sets from xchk_bc7.h astc_flag_set(i)
        private static readonly uint[] AstcFlagSets =
        {
            0u,
            Bc7Flags.C_PACK_BC7_FLAG_DEFAULT,
            Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL,
            Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_NON_ANALYTICAL,
            Bc7Flags.C_PACK_BC7_FLAG_DEFAULT | Bc7Flags.C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA,
            Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_FAST,
        };

        // Exact 18 flag sets from xchk_bc7.h bc7_flag_set(fi)
        private static readonly uint[] FlagSets =
        {
            Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_FASTEST,
            Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_FASTER,
            Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_FAST,
            Bc7Flags.C_PACK_BC7_FLAG_DEFAULT,
            Bc7Flags.C_PACK_BC7_FLAG_DEFAULT | Bc7Flags.C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA,
            Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL,
            Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL | Bc7Flags.C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA,
            Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_NON_ANALYTICAL,
            Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_NON_ANALYTICAL | Bc7Flags.C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA,
            Bc7Flags.C_PACK_BC7_FLAG_DEFAULT | Bc7Flags.C_PACK_BC7_FLAG_ASTC_COMPATIBLE,
            Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL | Bc7Flags.C_PACK_BC7_FLAG_ASTC_COMPATIBLE,
            Bc7Flags.C_PACK_BC7_FLAG_DEFAULT | Bc7Flags.C_PACK_BC7_FLAG_DISABLE_RGB_DUAL_PLANE,
            Bc7Flags.C_PACK_BC7_FLAG_DEFAULT & ~Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT,
            Bc7Flags.C_PACK_BC7_FLAG_DEFAULT & ~Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT_MODE6,
            Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL & ~(Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT | Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT_MODE6),
            0u,
            Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_FAST | Bc7Flags.C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA,
            Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT_MODE6 | Bc7Flags.C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA,
        };

        private static bool ReadExact(Stream stream, Span<byte> dst, out int bytesRead)
        {
            bytesRead = 0;
            while (bytesRead < dst.Length)
            {
                int n = stream.Read(dst.Slice(bytesRead));
                if (n == 0)
                    return false;
                bytesRead += n;
            }
            return true;
        }

        private static void PixelsToBytes(ReadOnlySpan<ColorRgba> px, Span<byte> dst)
        {
            for (int i = 0; i < 16; i++)
            {
                dst[i * 4] = px[i].R;
                dst[i * 4 + 1] = px[i].G;
                dst[i * 4 + 2] = px[i].B;
                dst[i * 4 + 3] = px[i].A;
            }
        }

        private static void BytesToPixels(ReadOnlySpan<byte> src, Span<ColorRgba> px)
        {
            for (int i = 0; i < 16; i++)
            {
                px[i] = new ColorRgba(src[i * 4], src[i * 4 + 1], src[i * 4 + 2], src[i * 4 + 3]);
            }
        }

        public static int VerifyDecode(string path, long perturbRec)
        {
            Bc7fCommon.Init();

            using var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, bufferSize: 65536);
            if (fs.Length == 0 || (fs.Length % DecodeRecordSize) != 0)
            {
                Console.Error.WriteLine($"error: invalid bc7 decode dump '{path}': size {fs.Length} is not a positive multiple of {DecodeRecordSize}");
                return 2;
            }

            byte[] expected = new byte[DecodeRecordSize];
            byte[] actual = new byte[DecodeRecordSize];
            var px = new ColorRgba[16];
            var px2 = new ColorRgba[16];
            var logBlk = new LogBc7Block();

            ulong records = 0;
            ulong mismatches = 0;

            while (ReadExact(fs, expected, out int read))
            {
                long recIdx = (long)records;
                records++;

                expected.AsSpan(0, 16).CopyTo(actual);
                Bc7Block blk = Bc7Block.FromBytes(expected.AsSpan(0, 16));

                Array.Clear(px, 0, px.Length);
                bool ok = Bc7u.UnpackBc7(in blk, px);
                actual[16] = ok ? (byte)1 : (byte)0;
                PixelsToBytes(px, actual.AsSpan(17, 64));

                logBlk.Clear();
                bool ok2 = Bc7uLogBlk.UnpackBc7Log(in blk, logBlk);
                actual[81] = ok2 ? (byte)1 : (byte)0;

                actual.AsSpan(82, 82).Clear();
                if (ok2)
                {
                    Bc7Block phys2 = default;
                    bool ok3 = Bc7uLogBlk.PackBc7(logBlk, ref phys2);
                    Array.Clear(px2, 0, px2.Length);
                    bool ok4 = Bc7uLogBlk.UnpackBc7LogToPixels(logBlk, px2);

                    actual[82] = ok3 ? (byte)1 : (byte)0;
                    phys2.CopyTo(actual.AsSpan(83, 16));
                    actual[99] = ok4 ? (byte)1 : (byte)0;
                    PixelsToBytes(px2, actual.AsSpan(100, 64));
                }

                if (perturbRec >= 0 && recIdx == perturbRec)
                {
                    actual[17] ^= 0x01;
                }

                if (!actual.AsSpan().SequenceEqual(expected))
                {
                    mismatches++;
                    if (mismatches <= MaxReportedMismatches)
                    {
                        int firstDiff = FindFirstDiff(expected, actual);
                        Console.Error.WriteLine(string.Format(
                            CultureInfo.InvariantCulture,
                            "MISMATCH kind=bc7_decode rec={0} first_diff_byte={1} expected=0x{2:X2} actual=0x{3:X2}",
                            recIdx,
                            firstDiff,
                            expected[firstDiff],
                            actual[firstDiff]));
                    }
                }
            }

            bool pass = mismatches == 0 && records > 0;
            Console.WriteLine(string.Format(
                CultureInfo.InvariantCulture,
                "XCHECK-CS kind=bc7_decode records={0} mismatches={1} status={2}",
                records,
                mismatches,
                pass ? "PASS" : "FAIL"));

            return pass ? 0 : 1;
        }

        private static bool IsBlockOpaque(ReadOnlySpan<ColorRgba> px)
        {
            for (int i = 0; i < 16; i++)
            {
                if (px[i].A != 255)
                    return false;
            }
            return true;
        }

        /// <summary>
        /// Auto-detects whether the C++ BC7 oracle dump was produced by a Debug build (which forces
        /// opaque alpha on <c>auto_rgb</c> inputs) or a Release build (which passes raw <c>px</c>).
        /// Only invokes analytical RGB paths (never <c>PARTIALLY_ANALYTICAL_RGB</c>), so it never trips
        /// Debug-only <c>CalcSse</c> asserts on non-opaque blocks.
        /// </summary>
        private static bool DetectProducerDebug(FileStream fs)
        {
            long savedPos = fs.Position;
            try
            {
                byte[] rec = new byte[EncodeRecordSize];
                var px = new ColorRgba[16];
                var opaquePx = new ColorRgba[16];
                Span<byte> rawOut = stackalloc byte[16];
                Span<byte> opaqueOut = stackalloc byte[16];

                // Flag indices without C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB that exercise solid + dual-plane RGB.
                ReadOnlySpan<int> probeFlagIndices = stackalloc int[] { 0, 3 };

                while (ReadExact(fs, rec, out _))
                {
                    BytesToPixels(rec.AsSpan(0, 64), px);
                    if (IsBlockOpaque(px))
                        continue;

                    for (int i = 0; i < 16; i++)
                        opaquePx[i] = px[i].WithAlpha(255);

                    for (int pi = 0; pi < probeFlagIndices.Length; pi++)
                    {
                        int fi = probeFlagIndices[pi];
                        uint flags = FlagSets[fi];
                        int autoRgbOfs = 64 + fi * EncodePerFlagBytes + 20;
                        ReadOnlySpan<byte> expBlock = rec.AsSpan(autoRgbOfs, 16);

                        Bc7fAnalytical.FastPackBc7AutoRgb(rawOut, px, flags);
                        Bc7fAnalytical.FastPackBc7AutoRgb(opaqueOut, opaquePx, flags);
                        if (!rawOut.SequenceEqual(opaqueOut))
                        {
                            if (expBlock.SequenceEqual(opaqueOut))
                                return true;
                            if (expBlock.SequenceEqual(rawOut))
                                return false;
                        }
                    }
                }

                return false;
            }
            finally
            {
                fs.Position = savedPos;
            }
        }

        public static int VerifyEncode(string path, long perturbRec, bool? producerDebugOpt = null)
        {
            Bc7fCommon.Init();

            using var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, bufferSize: 65536);
            if (fs.Length == 0 || (fs.Length % EncodeRecordSize) != 0)
            {
                Console.Error.WriteLine($"error: invalid bc7 encode dump '{path}': size {fs.Length} is not a positive multiple of {EncodeRecordSize}");
                return 2;
            }

            bool producerDebug = producerDebugOpt ?? DetectProducerDebug(fs);

            byte[] expected = new byte[EncodeRecordSize];
            byte[] actual = new byte[EncodeRecordSize];
            var px = new ColorRgba[16];
            var rgbPx = new ColorRgba[16];

            ulong records = 0;
            ulong totalEncodes = 0;
            ulong autoRgbVerified = 0;
            ulong autoRgbSkippedDebug = 0;
            ulong mismatches = 0;

            while (ReadExact(fs, expected, out int read))
            {
                long recIdx = (long)records;
                records++;

                expected.AsSpan(0, 64).CopyTo(actual);
                BytesToPixels(expected.AsSpan(0, 64), px);

                bool opaque = IsBlockOpaque(px);
                for (int i = 0; i < 16; i++)
                {
                    rgbPx[i] = producerDebug ? px[i].WithAlpha(255) : px[i];
                }

#if DEBUG
                // In Debug builds, FastPackBc7RgbPartialAnalytical asserts CalcSse == bestActualSse (which
                // assumes opaque alpha). Against a Release dump with non-opaque blocks, verify auto_rgb on
                // all opaque blocks (and all 3 RGBA entry points on every block); against a Debug dump (or
                // opaque blocks / Release builds), verify all 4 entry points on every block.
                bool verifyAutoRgb = producerDebug || opaque;
#else
                bool verifyAutoRgb = true;
#endif

                int ofs = 64;
                for (int fi = 0; fi < EncodeFlagSetCount; fi++)
                {
                    uint flags = FlagSets[fi];

                    uint r1 = Bc7fAnalytical.FastPackBc7AutoRgba(actual.AsSpan(ofs, 16), px, flags);
                    BinaryPrimitives.WriteUInt32LittleEndian(actual.AsSpan(ofs + 16, 4), r1);
                    ofs += 20;
                    totalEncodes++;

                    if (verifyAutoRgb)
                    {
                        uint r2 = Bc7fAnalytical.FastPackBc7AutoRgb(actual.AsSpan(ofs, 16), rgbPx, flags);
                        BinaryPrimitives.WriteUInt32LittleEndian(actual.AsSpan(ofs + 16, 4), r2);
                        totalEncodes++;
                        autoRgbVerified++;
                    }
                    else
                    {
                        expected.AsSpan(ofs, 20).CopyTo(actual.AsSpan(ofs, 20));
                        autoRgbSkippedDebug++;
                    }
                    ofs += 20;

                    Bc7fAnalytical.FastPackBc7RgbaAnalytical(actual.AsSpan(ofs, 16), px, flags);
                    ofs += 16;
                    totalEncodes++;

                    uint r4 = Bc7fAnalytical.FastPackBc7RgbaPartialAnalytical(actual.AsSpan(ofs, 16), px, flags);
                    BinaryPrimitives.WriteUInt32LittleEndian(actual.AsSpan(ofs + 16, 4), r4);
                    ofs += 20;
                    totalEncodes++;
                }

                if (perturbRec >= 0 && recIdx == perturbRec)
                {
                    actual[64] ^= 0x01;
                }

                if (!actual.AsSpan().SequenceEqual(expected))
                {
                    mismatches++;
                    if (mismatches <= MaxReportedMismatches)
                    {
                        int firstDiff = FindFirstDiff(expected, actual);
                        int flagIdx = firstDiff >= 64 ? (firstDiff - 64) / EncodePerFlagBytes : -1;
                        int subOfs = firstDiff >= 64 ? (firstDiff - 64) % EncodePerFlagBytes : firstDiff;
                        Console.Error.WriteLine(string.Format(
                            CultureInfo.InvariantCulture,
                            "MISMATCH kind=bc7_encode rec={0} flag_idx={1} sub_ofs={2} first_diff_byte={3} expected=0x{4:X2} actual=0x{5:X2}",
                            recIdx,
                            flagIdx,
                            subOfs,
                            firstDiff,
                            expected[firstDiff],
                            actual[firstDiff]));
                    }
                }
            }

            bool pass = mismatches == 0 && records > 0;
            Console.WriteLine(string.Format(
                CultureInfo.InvariantCulture,
                "XCHECK-CS kind=bc7_encode producer={0} records={1} encodes={2} auto_rgb_verified={3} auto_rgb_skipped_debug={4} mismatches={5} status={6}",
                producerDebug ? "debug" : "release",
                records,
                totalEncodes,
                autoRgbVerified,
                autoRgbSkippedDebug,
                mismatches,
                pass ? "PASS" : "FAIL"));

            return pass ? 0 : 1;
        }

        public static int VerifyAstc(string path, long perturbRec)
        {
            Bc7fCommon.Init();

            using var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, bufferSize: 65536);
            if (fs.Length == 0 || (fs.Length % AstcRecordSize) != 0)
            {
                Console.Error.WriteLine($"error: invalid bc7 astc dump '{path}': size {fs.Length} is not a positive multiple of {AstcRecordSize}");
                return 2;
            }

            byte[] expected = new byte[AstcRecordSize];
            byte[] actual = new byte[AstcRecordSize];
            var px = new ColorRgba[16];

            ulong records = 0;
            ulong totalPxEncodes = 0;
            ulong totalBc7Transcodes = 0;
            ulong mismatches = 0;

            while (ReadExact(fs, expected, out _))
            {
                long recIdx = (long)records;
                records++;

                expected.AsSpan(0, 80).CopyTo(actual);
                BytesToPixels(expected.AsSpan(0, 64), px);
                Bc7Block blk = Bc7Block.FromBytes(expected.AsSpan(64, 16));

                int ofs = 80;
                for (int fi = 0; fi < AstcFlagSetCount; fi++)
                {
                    uint flags = AstcFlagSets[fi];

                    actual.AsSpan(ofs + 1, 16).Fill(0xA5);
                    bool okPx = Bc7fAstcEncoder.FastPackAstc(actual.AsSpan(ofs + 1, 16), px, flags);
                    actual[ofs] = okPx ? (byte)1 : (byte)0;
                    totalPxEncodes++;

                    actual.AsSpan(ofs + 18, 16).Fill(0xA5);
                    bool okBc7 = Bc7fAstcEncoder.FastPackAstcFromBc7(actual.AsSpan(ofs + 18, 16), in blk, flags);
                    actual[ofs + 17] = okBc7 ? (byte)1 : (byte)0;
                    totalBc7Transcodes++;

                    ofs += AstcPerFlagBytes;
                }

                if (perturbRec >= 0 && recIdx == perturbRec)
                {
                    actual[81] ^= 0x01;
                }

                if (!actual.AsSpan().SequenceEqual(expected))
                {
                    mismatches++;
                    if (mismatches <= MaxReportedMismatches)
                    {
                        int firstDiff = FindFirstDiff(expected, actual);
                        int flagIdx = firstDiff >= 80 ? (firstDiff - 80) / AstcPerFlagBytes : -1;
                        int subOfs = firstDiff >= 80 ? (firstDiff - 80) % AstcPerFlagBytes : firstDiff;
                        Console.Error.WriteLine(string.Format(
                            CultureInfo.InvariantCulture,
                            "MISMATCH kind=bc7_astc rec={0} flag_idx={1} sub_ofs={2} first_diff_byte={3} expected=0x{4:X2} actual=0x{5:X2}",
                            recIdx,
                            flagIdx,
                            subOfs,
                            firstDiff,
                            expected[firstDiff],
                            actual[firstDiff]));
                    }
                }
            }

            bool pass = mismatches == 0 && records > 0;
            Console.WriteLine(string.Format(
                CultureInfo.InvariantCulture,
                "XCHECK-CS kind=bc7_astc records={0} px_encodes={1} bc7_transcodes={2} mismatches={3} status={4}",
                records,
                totalPxEncodes,
                totalBc7Transcodes,
                mismatches,
                pass ? "PASS" : "FAIL"));

            return pass ? 0 : 1;
        }

        private static int FindFirstDiff(ReadOnlySpan<byte> expected, ReadOnlySpan<byte> actual)
        {
            int len = Math.Min(expected.Length, actual.Length);
            for (int i = 0; i < len; i++)
            {
                if (expected[i] != actual[i])
                    return i;
            }
            return 0;
        }
    }
}
