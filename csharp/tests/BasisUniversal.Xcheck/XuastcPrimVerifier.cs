// XuastcPrimVerifier.cs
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
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using BasisUniversal.AstcHelpers;
using BasisUniversal.XuastcDec.Xuastc;

namespace BasisUniversal.Xcheck
{
    /// <summary>
    /// Live C++ oracle verifiers for XUASTC primitive modules:
    /// <c>arith</c> (42), <c>arith-prime</c> (43), <c>bits</c> (44), <c>sbits</c> (45),
    /// <c>dct</c> (41, strict 0-ULP <see cref="BitConverter.SingleToInt32Bits"/> exactness),
    /// and <c>deblock</c> (40, byte-exact serial + multi-threaded parity).
    /// </summary>
    internal static class XuastcPrimVerifier
    {
        private const int MaxReportedMismatches = 10;

        // Operation codes for XCHK kind arith (42).
        private const byte OpGetBit = 0;
        private const byte OpGetBits = 1;
        private const byte OpTruncBin = 2;
        private const byte OpDecodeBit = 3;
        private const byte OpGamma = 4;
        private const byte OpDecodeSym = 5;

        // Sentinel fill values matching xchk_dct.h and P1aVerifier conventions.
        private const byte DctFillSentinel = 0xEE;
        private const byte DeblockFillSentinel = 0xA5;

        // DCT output flags matching xchk_dct.h / dct.rs.
        private const byte DctOutFlagSse = 1;
        private const byte DctOutFlagValues = 2;

        // The 14 ASTC block sizes in astc_helpers::g_astc_block_sizes order.
        private static readonly (uint W, uint H)[] AstcBlockSizes =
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

        // -----------------------------------------------------------------------------------------
        // Public CLI entry points
        // -----------------------------------------------------------------------------------------

        public static int VerifyArith(string path, long perturbRec)
        {
            AstcTables.InitTables();
            using var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, bufferSize: 65536);
            using var reader = new XchkReader(fs);
            XchkRecordKind kind = reader.Header.Kind;
            if (kind != XchkRecordKind.Arith && kind != XchkRecordKind.ArithPrime)
            {
                throw new XchkFormatException(
                    $"verify-arith expects XCHK kind arith (42) or arith-prime (43), got {XchkKindInfo.GetName(kind)} ({(ushort)kind}).");
            }
            return VerifySingleRecordStream(reader, perturbRec);
        }

        public static int VerifyBits(string path, long perturbRec)
        {
            using var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, bufferSize: 65536);
            using var reader = new XchkReader(fs);
            XchkRecordKind kind = reader.Header.Kind;
            if (kind != XchkRecordKind.Bits && kind != XchkRecordKind.Sbits)
            {
                throw new XchkFormatException(
                    $"verify-bits expects XCHK kind bits (44) or sbits (45), got {XchkKindInfo.GetName(kind)} ({(ushort)kind}).");
            }
            return VerifySingleRecordStream(reader, perturbRec);
        }

        public static int VerifyDct(string path, long perturbRec)
        {
            AstcTables.InitTables();
            using var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, bufferSize: 65536);
            using var reader = new XchkReader(fs);
            if (reader.Header.Kind != XchkRecordKind.Dct)
            {
                throw new XchkFormatException(
                    $"verify-dct expects XCHK kind dct (41), got {XchkKindInfo.GetName(reader.Header.Kind)} ({(ushort)reader.Header.Kind}).");
            }
            return VerifyDctStream(reader, perturbRec);
        }

        public static int VerifyDeblock(string path, long perturbRec)
        {
            using var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, bufferSize: 65536);
            using var reader = new XchkReader(fs);
            if (reader.Header.Kind != XchkRecordKind.Deblock)
            {
                throw new XchkFormatException(
                    $"verify-deblock expects XCHK kind deblock (40), got {XchkKindInfo.GetName(reader.Header.Kind)} ({(ushort)reader.Header.Kind}).");
            }
            return VerifyDeblockStream(reader, perturbRec);
        }

        /// <summary>
        /// Single-record replay dispatcher for <c>arith</c>, <c>arith-prime</c>, <c>bits</c>, and <c>sbits</c>.
        /// </summary>
        public static ReplayResult Replay(XchkRecordKind kind, in XchkRecord rec, ByteBuilder outBuf)
        {
            outBuf.Reset();
            switch (kind)
            {
                case XchkRecordKind.Arith:
                {
                    byte verdict = ReplayArith(rec.Input, outBuf);
                    return new ReplayResult { Verdict = verdict, Id = 0, CheckId = true, OutputLength = outBuf.Length };
                }
                case XchkRecordKind.ArithPrime:
                {
                    ReplayArithPrime(rec.Index, rec.Input, outBuf);
                    return new ReplayResult { Verdict = XchkReader.VerdictOk, Id = 0, CheckId = true, OutputLength = outBuf.Length };
                }
                case XchkRecordKind.Bits:
                {
                    ReplayBits(rec.Input, outBuf);
                    return new ReplayResult { Verdict = XchkReader.VerdictOk, Id = 0, CheckId = true, OutputLength = outBuf.Length };
                }
                case XchkRecordKind.Sbits:
                {
                    ReplaySbits(rec.Input, outBuf);
                    return new ReplayResult { Verdict = XchkReader.VerdictOk, Id = 0, CheckId = true, OutputLength = outBuf.Length };
                }
                default:
                    throw new XchkFormatException($"Unsupported XuastcPrimVerifier record kind: {kind}.");
            }
        }

        public static int VerifyDctStream(XchkReader reader, long perturbRec)
        {
            var dcts = new GridWeightDct[AstcBlockSizes.Length];
            for (int i = 0; i < AstcBlockSizes.Length; i++)
            {
                DctError initErr = GridWeightDct.TryCreate(AstcBlockSizes[i].W, AstcBlockSizes[i].H, out GridWeightDct? d);
                if (initErr != DctError.None || d is null)
                    throw new XchkFormatException($"Failed to initialize GridWeightDct for {AstcBlockSizes[i].W}x{AstcBlockSizes[i].H}: {initErr}");
                dcts[i] = d;
            }

            var trace = new DctTrace();
            Span<byte> weights = stackalloc byte[GridWeightDct.MAX_GRID_WEIGHTS];
            Span<byte> csVals = stackalloc byte[GridWeightDct.MAX_GRID_WEIGHTS];
            Span<DctCoeff> coeffsBuf = stackalloc DctCoeff[256];

            ulong records = 0;
            ulong accepted = 0;
            ulong rejected = 0;
            ulong idctFloatsChecked = 0;
            ulong sseChecked = 0;
            ulong mismatches = 0;

            while (reader.TryReadNext(out XchkRecord rec))
            {
                records++;
                string? mismatchReason = VerifyOneDctRecord(
                    in rec,
                    dcts,
                    trace,
                    weights,
                    csVals,
                    coeffsBuf,
                    perturbRec >= 0 && (long)rec.Index == perturbRec,
                    ref accepted,
                    ref rejected,
                    ref idctFloatsChecked,
                    ref sseChecked);

                if (mismatchReason != null)
                {
                    mismatches++;
                    if (mismatches <= MaxReportedMismatches)
                    {
                        Console.Error.WriteLine(string.Format(
                            CultureInfo.InvariantCulture,
                            "MISMATCH kind=dct rec={0} {1}",
                            rec.Index,
                            mismatchReason));
                    }
                }
            }

            bool pass = mismatches == 0 && records > 0;
            Console.WriteLine(string.Format(
                CultureInfo.InvariantCulture,
                "XCHECK-CS kind=dct records={0} accepted={1} rejected={2} idct_f32_0ulp={3} sse_checked={4} mismatches={5} status={6}",
                records,
                accepted,
                rejected,
                idctFloatsChecked,
                sseChecked,
                mismatches,
                pass ? "PASS" : "FAIL"));

            return pass ? 0 : 1;
        }

        public static int VerifyDeblockStream(XchkReader reader, long perturbRec)
        {
            ulong records = 0;
            ulong cases = 0;
            ulong pixels = 0;
            ulong mismatches = 0;

            bool hasActiveCase = false;
            uint activeCaseId = 0;
            uint activeWidth = 0;
            uint activeHeight = 0;
            uint activeBw = 0;
            uint activeBh = 0;
            uint activePattern = 0;
            uint nextExpectedY0 = 0;
            byte[] srcImage = Array.Empty<byte>();
            byte[] expectedDstImage = Array.Empty<byte>();
            var chunks = new List<DeblockChunkInfo>();

            while (reader.TryReadNext(out XchkRecord rec))
            {
                records++;
                ReadOnlySpan<byte> input = rec.Input;
                if (input.Length < 28)
                    throw new XchkFormatException($"deblock record {rec.Index}: input too short ({input.Length} < 28).");

                uint caseId = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(0, 4));
                uint width = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(4, 4));
                uint height = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(8, 4));
                uint bw = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(12, 4));
                uint bh = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(16, 4));
                uint pattern = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(20, 4));
                uint y0 = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(24, 4));

                if (rec.Verdict != XchkReader.VerdictOk || rec.Id != 0)
                {
                    throw new XchkFormatException(
                        $"deblock record {rec.Index}: unexpected verdict={rec.Verdict} id={rec.Id}.");
                }

                if (width == 0u || height == 0u)
                    throw new XchkFormatException($"deblock record {rec.Index}: zero dimension {width}x{height}.");

                ulong rowBytesU64 = (ulong)width * 4ul;
                if (rowBytesU64 > int.MaxValue)
                    throw new XchkFormatException($"deblock record {rec.Index}: row bytes overflow.");
                int rowBytes = (int)rowBytesU64;

                int chunkBytes = input.Length - 28;
                if (chunkBytes <= 0 || (chunkBytes % rowBytes) != 0)
                {
                    throw new XchkFormatException(
                        $"deblock record {rec.Index}: chunk bytes {chunkBytes} is not a positive multiple of rowBytes {rowBytes}.");
                }
                if (rec.Output.Length != chunkBytes)
                {
                    throw new XchkFormatException(
                        $"deblock record {rec.Index}: output length {rec.Output.Length} != input chunk length {chunkBytes}.");
                }

                uint chunkRows = (uint)(chunkBytes / rowBytes);

                if (hasActiveCase && caseId != activeCaseId)
                {
                    VerifyCompletedDeblockCase(
                        activeCaseId,
                        activeWidth,
                        activeHeight,
                        activeBw,
                        activeBh,
                        nextExpectedY0,
                        srcImage,
                        expectedDstImage,
                        chunks,
                        perturbRec,
                        ref mismatches);
                    cases++;
                    pixels += (ulong)activeWidth * (ulong)activeHeight;
                    hasActiveCase = false;
                    chunks.Clear();
                }

                if (!hasActiveCase)
                {
                    if (y0 != 0u)
                    {
                        throw new XchkFormatException(
                            $"deblock record {rec.Index}: new case {caseId} starts at y0={y0}, expected 0.");
                    }
                    ulong imgBytesU64 = rowBytesU64 * (ulong)height;
                    if (imgBytesU64 > int.MaxValue)
                        throw new XchkFormatException($"deblock record {rec.Index}: image bytes {imgBytesU64} exceeds int.MaxValue.");

                    int imgBytes = (int)imgBytesU64;
                    if (srcImage.Length < imgBytes)
                    {
                        srcImage = new byte[imgBytes];
                        expectedDstImage = new byte[imgBytes];
                    }

                    activeCaseId = caseId;
                    activeWidth = width;
                    activeHeight = height;
                    activeBw = bw;
                    activeBh = bh;
                    activePattern = pattern;
                    nextExpectedY0 = 0u;
                    hasActiveCase = true;
                }
                else
                {
                    if (width != activeWidth || height != activeHeight || bw != activeBw || bh != activeBh || pattern != activePattern)
                    {
                        throw new XchkFormatException(
                            $"deblock record {rec.Index}: case {caseId} geometry/pattern changed mid-case.");
                    }
                    if (y0 != nextExpectedY0)
                    {
                        throw new XchkFormatException(
                            $"deblock record {rec.Index}: case {caseId} y0={y0}, expected {nextExpectedY0}.");
                    }
                }

                if ((ulong)y0 + (ulong)chunkRows > (ulong)height)
                {
                    throw new XchkFormatException(
                        $"deblock record {rec.Index}: chunk rows {y0}+{chunkRows} exceed height {height}.");
                }

                int byteOffset = (int)((ulong)y0 * rowBytesU64);
                input.Slice(28, chunkBytes).CopyTo(srcImage.AsSpan(byteOffset, chunkBytes));
                rec.Output.AsSpan().CopyTo(expectedDstImage.AsSpan(byteOffset, chunkBytes));
                chunks.Add(new DeblockChunkInfo(rec.Index, y0, byteOffset, chunkBytes));
                nextExpectedY0 += chunkRows;
            }

            if (hasActiveCase)
            {
                VerifyCompletedDeblockCase(
                    activeCaseId,
                    activeWidth,
                    activeHeight,
                    activeBw,
                    activeBh,
                    nextExpectedY0,
                    srcImage,
                    expectedDstImage,
                    chunks,
                    perturbRec,
                    ref mismatches);
                cases++;
                pixels += (ulong)activeWidth * (ulong)activeHeight;
            }

            bool pass = mismatches == 0 && records > 0;
            Console.WriteLine(string.Format(
                CultureInfo.InvariantCulture,
                "XCHECK-CS kind=deblock cases={0} records={1} pixels={2} mismatches={3} status={4}",
                cases,
                records,
                pixels,
                mismatches,
                pass ? "PASS" : "FAIL"));

            return pass ? 0 : 1;
        }

        // -----------------------------------------------------------------------------------------
        // Single-record XCHK verification loop (arith, arith-prime, bits, sbits)
        // -----------------------------------------------------------------------------------------

        private static int VerifySingleRecordStream(XchkReader reader, long perturbRec)
        {
            XchkRecordKind kind = reader.Header.Kind;
            string kindName = XchkKindInfo.GetName(kind);

            var outBuf = new ByteBuilder(4096);
            ulong records = 0;
            ulong mismatches = 0;

            while (reader.TryReadNext(out XchkRecord rec))
            {
                records++;
                ReplayResult res = Replay(kind, in rec, outBuf);

                if (perturbRec >= 0 && (long)rec.Index == perturbRec)
                {
                    if (res.OutputLength > 0)
                        outBuf.Buffer[0] ^= 0x01;
                    else
                        res.Verdict ^= 0x01;
                }

                ReadOnlySpan<byte> actual = outBuf.WrittenSpan;
                ReadOnlySpan<byte> expected = rec.Output;

                bool verdictMatch = res.Verdict == rec.Verdict;
                bool idMatch = !res.CheckId || res.Id == rec.Id;
                bool bytesMatch = actual.SequenceEqual(expected);

                if (!verdictMatch || !idMatch || !bytesMatch)
                {
                    mismatches++;
                    if (mismatches <= MaxReportedMismatches)
                        ReportByteMismatch(kindName, in rec, in res, expected, actual);
                }
            }

            bool pass = mismatches == 0 && records > 0;
            Console.WriteLine(string.Format(
                CultureInfo.InvariantCulture,
                "XCHECK-CS kind={0} records={1} mismatches={2} status={3}",
                kindName,
                records,
                mismatches,
                pass ? "PASS" : "FAIL"));

            return pass ? 0 : 1;
        }

        private static void ReportByteMismatch(
            string kindName,
            in XchkRecord rec,
            in ReplayResult res,
            ReadOnlySpan<byte> expected,
            ReadOnlySpan<byte> actual)
        {
            int firstDiff = -1;
            int minLen = Math.Min(expected.Length, actual.Length);
            for (int i = 0; i < minLen; i++)
            {
                if (expected[i] != actual[i])
                {
                    firstDiff = i;
                    break;
                }
            }
            if (firstDiff < 0 && expected.Length != actual.Length)
                firstDiff = minLen;

            string diffDetail = firstDiff >= 0 && firstDiff < minLen
                ? string.Format(
                    CultureInfo.InvariantCulture,
                    "first_diff_byte={0} expected=0x{1:X2} actual=0x{2:X2}",
                    firstDiff,
                    expected[firstDiff],
                    actual[firstDiff])
                : string.Format(
                    CultureInfo.InvariantCulture,
                    "len_expected={0} len_actual={1}",
                    expected.Length,
                    actual.Length);

            Console.Error.WriteLine(string.Format(
                CultureInfo.InvariantCulture,
                "MISMATCH kind={0} rec={1} verdict(exp={2},act={3}) id(exp={4},act={5},derived={6}) {7}",
                kindName,
                rec.Index,
                rec.Verdict,
                res.Verdict,
                rec.Id,
                res.Id,
                rec.IdIsDerived,
                diffDetail));
        }

        // -----------------------------------------------------------------------------------------
        // Arith & Arith-Prime replay helpers (kinds 42 & 43)
        // -----------------------------------------------------------------------------------------

        private static void PutBitModel(ByteBuilder outBuf, in ArithBitModel m)
        {
            outBuf.WriteU32(m.Bit0Prob);
            outBuf.WriteU32(m.Bit0Count);
            outBuf.WriteU32(m.BitCount);
            outBuf.WriteU32(unchecked((uint)m.BitsUntilUpdate));
            outBuf.WriteU32(m.UpdateInterval);
        }

        private static void PutDataModel(ByteBuilder outBuf, ArithDataModel m)
        {
            uint n = m.GetNumDataSyms();
            outBuf.WriteU32(n);
            ReadOnlySpan<uint> freqs = m.SymFreqs;
            for (int i = 0; i < (int)n; i++)
                outBuf.WriteU32(freqs[i]);
            outBuf.WriteU32(m.TotalSymFreq);
            if (n > 0u)
            {
                ReadOnlySpan<uint> cum = m.CumSymFreqs;
                for (int i = 0; i <= (int)n; i++)
                    outBuf.WriteU32(cum[i]);
            }
            outBuf.WriteU32(m.UpdateInterval);
            outBuf.WriteU32(unchecked((uint)m.NumSymsUntilNextUpdate));
        }

        private static ulong GammaHash(ArithGammaContexts g)
        {
            ulong h = Arith.FNV1A_64_OFFSET_BASIS;
            for (int i = 0; i < g.CtxPrefix.Length; i++)
                h = g.CtxPrefix[i].HashState(h);
            for (int i = 0; i < g.CtxTail.Length; i++)
                h = g.CtxTail[i].HashState(h);
            return h;
        }

        private static bool TryCreateXuastcSet(bool primed, bool hybrid, out ArithDataModel[] dms, out ArithBitModel[] bms)
        {
            ArithError err = XuastcLdrPrimedModelSet.TryCreate(primed: false, hybrid: hybrid, out XuastcLdrPrimedModelSet set);
            if (err != ArithError.None)
            {
                dms = Array.Empty<ArithDataModel>();
                bms = Array.Empty<ArithBitModel>();
                return false;
            }
            if (primed)
            {
                XuastcLdrPriorModels view = set.AsPriorModels();
                err = Prime.XuastcLdrPrimeModels(ref view);
                if (err != ArithError.None)
                {
                    dms = set.Data;
                    bms = set.Bits;
                    return false;
                }
            }
            dms = set.Data;
            bms = set.Bits;
            return true;
        }

        private static byte ReplayArith(ReadOnlySpan<byte> input, ByteBuilder outBuf)
        {
            int ofs = 0;
            EnsureRemaining(input, ofs, 7, "arith header");
            // byte flavour = input[ofs];
            // byte useTables = input[ofs + 1];
            byte modelSet = input[ofs + 2];
            uint streamLen = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(ofs + 3, 4));
            ofs += 7;

            EnsureRemaining(input, ofs, streamLen, "arith stream");
            ReadOnlySpan<byte> stream = input.Slice(ofs, (int)streamLen);
            ofs += (int)streamLen;

            ArithDataModel[] dms;
            ArithBitModel[] bms;
            ArithGammaContexts[] gammas;
            bool setupOk = true;

            if (modelSet == 0)
            {
                EnsureRemaining(input, ofs, 2, "arith num_dm");
                ushort numDm = BinaryPrimitives.ReadUInt16LittleEndian(input.Slice(ofs, 2));
                ofs += 2;
                dms = new ArithDataModel[numDm];
                for (int d = 0; d < numDm; d++)
                {
                    EnsureRemaining(input, ofs, 4, "arith dm header");
                    ushort n = BinaryPrimitives.ReadUInt16LittleEndian(input.Slice(ofs, 2));
                    bool fu = input[ofs + 2] != 0;
                    bool primed = input[ofs + 3] != 0;
                    ofs += 4;

                    ArithError initErr = ArithDataModel.TryCreate(n, fu, out ArithDataModel m);
                    if (initErr != ArithError.None)
                        setupOk = false;

                    if (primed)
                    {
                        EnsureRemaining(input, ofs, (uint)n * 2u, "arith dm counts");
                        ushort[] counts = new ushort[n];
                        for (int i = 0; i < n; i++)
                        {
                            counts[i] = BinaryPrimitives.ReadUInt16LittleEndian(input.Slice(ofs, 2));
                            ofs += 2;
                        }
                        if (m.Prime(counts) != ArithError.None)
                            setupOk = false;
                    }
                    dms[d] = m;
                }

                EnsureRemaining(input, ofs, 2, "arith num_bm");
                ushort numBm = BinaryPrimitives.ReadUInt16LittleEndian(input.Slice(ofs, 2));
                ofs += 2;
                bms = ArithBitModel.CreateArray(numBm);
                for (int b = 0; b < numBm; b++)
                {
                    EnsureRemaining(input, ofs, 5, "arith bm entry");
                    bool primed = input[ofs] != 0;
                    ushort c0 = BinaryPrimitives.ReadUInt16LittleEndian(input.Slice(ofs + 1, 2));
                    ushort c1 = BinaryPrimitives.ReadUInt16LittleEndian(input.Slice(ofs + 3, 2));
                    ofs += 5;
                    if (primed)
                    {
                        if (bms[b].Prime(c0, c1) != ArithError.None)
                            setupOk = false;
                    }
                }

                EnsureRemaining(input, ofs, 1, "arith num_g");
                byte numG = input[ofs++];
                gammas = new ArithGammaContexts[numG];
                for (int g = 0; g < numG; g++)
                    gammas[g] = new ArithGammaContexts();
            }
            else if (modelSet <= 3)
            {
                setupOk = TryCreateXuastcSet(primed: modelSet >= 2, hybrid: modelSet == 3, out dms, out bms);
                gammas = new[] { new ArithGammaContexts() };
            }
            else
            {
                throw new XchkFormatException($"arith: unknown model_set {modelSet}.");
            }

            EnsureRemaining(input, ofs, 4, "arith num_ops");
            uint numOps = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(ofs, 4));
            ofs += 4;
            EnsureRemaining(input, ofs, (ulong)numOps * 5ul, "arith ops");

            int opsStart = ofs;
            ofs += (int)(numOps * 5u);
            if (ofs != input.Length)
                throw new XchkFormatException($"arith: trailing input bytes ({input.Length - ofs}).");

            // Initial model hashes (written even when rejected).
            for (int d = 0; d < dms.Length; d++)
                outBuf.WriteU64(dms[d].HashState(Arith.FNV1A_64_OFFSET_BASIS));
            for (int b = 0; b < bms.Length; b++)
                outBuf.WriteU64(bms[b].HashState(Arith.FNV1A_64_OFFSET_BASIS));

            if (!setupOk)
                return XchkReader.VerdictRejected;

            if (ArithDecoder.TryInit(stream, out ArithDecoder dec) != ArithError.None)
                return XchkReader.VerdictRejected;

            int opOfs = opsStart;
            for (uint i = 0u; i < numOps; i++)
            {
                byte opType = input[opOfs];
                uint param = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(opOfs + 1, 4));
                opOfs += 5;

                uint r;
                ulong h = 0ul;
                switch (opType)
                {
                    case OpGetBit:
                        r = dec.GetBit();
                        break;
                    case OpGetBits:
                        r = dec.GetBits(param);
                        break;
                    case OpTruncBin:
                        r = dec.DecodeTruncatedBinary(param);
                        break;
                    case OpDecodeBit:
                        if (param >= (uint)bms.Length)
                            throw new XchkFormatException($"arith: decode_bit model index {param} out of range ({bms.Length}).");
                        r = dec.DecodeBit(ref bms[param]);
                        h = bms[param].HashState(Arith.FNV1A_64_OFFSET_BASIS);
                        break;
                    case OpGamma:
                        if (param >= (uint)gammas.Length)
                            throw new XchkFormatException($"arith: decode_gamma context index {param} out of range ({gammas.Length}).");
                        r = dec.DecodeGamma(gammas[param]);
                        h = GammaHash(gammas[param]);
                        break;
                    case OpDecodeSym:
                        if (param >= (uint)dms.Length)
                            throw new XchkFormatException($"arith: decode_sym model index {param} out of range ({dms.Length}).");
                        r = dec.DecodeSym(dms[param]);
                        h = dms[param].HashState(Arith.FNV1A_64_OFFSET_BASIS);
                        break;
                    default:
                        throw new XchkFormatException($"arith: unknown op type {opType}.");
                }

                outBuf.WriteU32(r);
                outBuf.WriteU32(dec.Value);
                outBuf.WriteU32(dec.Length);
                outBuf.WriteU32(unchecked((uint)dec.CurOfs));
                outBuf.WriteU64(h);
            }

            // Final full state of every model.
            for (int d = 0; d < dms.Length; d++)
                PutDataModel(outBuf, dms[d]);
            for (int b = 0; b < bms.Length; b++)
                PutBitModel(outBuf, in bms[b]);
            for (int g = 0; g < gammas.Length; g++)
            {
                ArithGammaContexts ctx = gammas[g];
                for (int i = 0; i < ctx.CtxPrefix.Length; i++)
                    PutBitModel(outBuf, in ctx.CtxPrefix[i]);
                for (int i = 0; i < ctx.CtxTail.Length; i++)
                    PutBitModel(outBuf, in ctx.CtxTail[i]);
            }

            return XchkReader.VerdictOk;
        }

        private static void ReplayArithPrime(uint recordIndex, ReadOnlySpan<byte> input, ByteBuilder outBuf)
        {
            uint k = recordIndex % 81u;
            bool ok = TryCreateXuastcSet(primed: true, hybrid: false, out ArithDataModel[] dms, out ArithBitModel[] bms);

            if (k < 64u)
            {
                if (input.Length != 5)
                    throw new XchkFormatException($"arith-prime rec {recordIndex}: expected 5 input bytes, got {input.Length}.");

                byte f = input[0];
                byte m = input[1];
                ushort n = BinaryPrimitives.ReadUInt16LittleEndian(input.Slice(2, 2));
                byte fu = input[4];

                uint expectedN = Prime.XuastcLdrPriorNumSyms(f, m);
                if (expectedN != n || f >= Prime.G_PRIOR_HASH_FAMILIES.GetLength(0) || Prime.G_PRIOR_HASH_FAMILIES[f, 2] != fu)
                {
                    throw new XchkFormatException(
                        $"arith-prime rec {recordIndex}: input descriptor mismatch f={f} m={m} n={n} fu={fu}.");
                }

                outBuf.WriteBool(ok);
                if (!Prime.G_PRIOR_COUNTS.TryGetModelCounts((int)k, out ReadOnlySpan<ushort> counts))
                    throw new XchkFormatException($"arith-prime rec {recordIndex}: missing prior counts for model {k}.");

                outBuf.WriteU16(unchecked((ushort)counts.Length));
                for (int i = 0; i < counts.Length; i++)
                    outBuf.WriteU16(counts[i]);
                if (ok)
                    PutDataModel(outBuf, dms[k]);
            }
            else if (k < 78u)
            {
                if (input.Length != 1 || input[0] != (byte)(k - 64u))
                    throw new XchkFormatException($"arith-prime rec {recordIndex}: invalid bit-model input.");

                outBuf.WriteBool(ok);
                if (ok)
                    PutBitModel(outBuf, in bms[k - 64u]);
            }
            else
            {
                byte mode = (byte)(k - 78u);
                if (input.Length != 1 || input[0] != mode)
                    throw new XchkFormatException($"arith-prime rec {recordIndex}: invalid set-hash input.");

                bool primed = mode != 2;
                bool hybrid = mode == 1;
                bool ok2 = TryCreateXuastcSet(primed: primed, hybrid: hybrid, out ArithDataModel[] d2, out ArithBitModel[] b2);
                ulong h = 0ul;
                if (ok2)
                {
                    h = Arith.FNV1A_64_OFFSET_BASIS;
                    for (int i = 0; i < d2.Length; i++)
                        h = d2[i].HashState(h);
                    for (int i = 0; i < b2.Length; i++)
                        h = b2[i].HashState(h);
                }
                outBuf.WriteBool(ok2);
                outBuf.WriteU64(h);
                outBuf.WriteBool(mode == 0 && Prime.XuastcLdrPrimeModelsSelfCheck());
            }
        }

        // -----------------------------------------------------------------------------------------
        // Bits & Sbits replay helpers (kinds 44 & 45)
        // -----------------------------------------------------------------------------------------

        private static void ReplayBits(ReadOnlySpan<byte> input, ByteBuilder outBuf)
        {
            int ofs = 0;
            EnsureRemaining(input, ofs, 4, "bits len");
            uint len = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(ofs, 4));
            ofs += 4;

            EnsureRemaining(input, ofs, len, "bits buffer");
            ReadOnlySpan<byte> buf = input.Slice(ofs, (int)len);
            ofs += (int)len;

            EnsureRemaining(input, ofs, 4, "bits num_ops");
            uint numOps = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(ofs, 4));
            ofs += 4;

            EnsureRemaining(input, ofs, (ulong)numOps * 5ul, "bits ops");
            int opOfs = ofs;
            ofs += (int)(numOps * 5u);
            if (ofs != input.Length)
                throw new XchkFormatException($"bits: trailing input bytes ({input.Length - ofs}).");

            var dec = new BitwiseDecoder(buf);
            for (uint i = 0u; i < numOps; i++)
            {
                byte opType = input[opOfs];
                uint param = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(opOfs + 1, 4));
                opOfs += 5;

                uint r = 0u;
                if (opType == 0)
                    r = dec.GetBits(param);
                else if (opType == 1)
                    r = dec.DecodeTruncatedBinary(param);
                else if (opType != 2)
                    throw new XchkFormatException($"bits: unknown op type {opType}.");

                outBuf.WriteU32(r);
                outBuf.WriteU32(unchecked((uint)dec.Pos));
                outBuf.WriteU32(dec.BitBuf);
                outBuf.WriteU32(dec.BitBufSize);
                outBuf.WriteBool(dec.AtEnd);
                outBuf.WriteU32(unchecked((uint)dec.GetBitsRemaining()));
            }
        }

        private static void ReplaySbits(byte[] inputArr, ByteBuilder outBuf)
        {
            ReadOnlySpan<byte> input = inputArr;
            int ofs = 0;
            EnsureRemaining(input, ofs, 4, "sbits len");
            uint len = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(ofs, 4));
            ofs += 4;

            EnsureRemaining(input, ofs, len, "sbits buffer");
            int bufStart = ofs;
            ofs += (int)len;

            EnsureRemaining(input, ofs, 5, "sbits width + num_ops");
            byte width = input[ofs++];
            uint numOps = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(ofs, 4));
            ofs += 4;

            EnsureRemaining(input, ofs, numOps, "sbits variants");
            int varOfs = ofs;
            ofs += (int)numOps;
            if (ofs != input.Length)
                throw new XchkFormatException($"sbits: trailing input bytes ({input.Length - ofs}).");

            var dec = new SimplifiedBitwiseDecoder(inputArr, bufStart, (int)len);
            for (uint i = 0u; i < numOps; i++)
            {
                byte variant = input[varOfs + (int)i];
                uint r;
                if (variant == 0)
                {
                    r = dec.GetBits(width);
                }
                else if (variant == 1)
                {
                    r = width switch
                    {
                        1 => dec.GetBits1(),
                        2 => dec.GetBits2(),
                        4 => dec.GetBits4(),
                        8 => dec.GetBits8(),
                        _ => throw new XchkFormatException($"sbits: unexpected width {width}."),
                    };
                }
                else
                {
                    throw new XchkFormatException($"sbits: unknown variant {variant}.");
                }

                outBuf.WriteU32(r);
                outBuf.WriteU32(unchecked((uint)dec.Pos));
                outBuf.WriteU32(dec.BitBuf);
                outBuf.WriteBool(dec.Overrun);
                outBuf.WriteBool(dec.AtEnd);
            }
        }

        // -----------------------------------------------------------------------------------------
        // DCT strict 0-ULP verifier (kind 41)
        // -----------------------------------------------------------------------------------------

        private static int FindBlockSizeIndex(uint bw, uint bh)
        {
            for (int i = 0; i < AstcBlockSizes.Length; i++)
            {
                if (AstcBlockSizes[i].W == bw && AstcBlockSizes[i].H == bh)
                    return i;
            }
            return -1;
        }

        /// <summary>
        /// Computes endpoint span identically to C++ <c>grid_weight_dct::get_max_span_len</c> and Rust
        /// <c>dct::harness_span</c> for generated direct CEMs (8 / 12, endpoint range 20, no blue contraction).
        /// </summary>
        private static float ComputeHarnessSpan(
            uint cem,
            uint parts,
            uint dual,
            uint plane,
            uint ccs,
            ReadOnlySpan<byte> endpoints)
        {
            int nvals = cem == 8u ? 6 : 8;
            if (dual == 1u)
            {
                float l0 = endpoints.Length > 0 ? endpoints[0] : 255.0f;
                float h0 = endpoints.Length > 1 ? endpoints[1] : 255.0f;
                float l1 = endpoints.Length > 2 ? endpoints[2] : 255.0f;
                float h1 = endpoints.Length > 3 ? endpoints[3] : 255.0f;
                float l2 = endpoints.Length > 4 ? endpoints[4] : 255.0f;
                float h2 = endpoints.Length > 5 ? endpoints[5] : 255.0f;
                float l3 = (nvals == 8 && endpoints.Length > 6) ? endpoints[6] : 255.0f;
                float h3 = (nvals == 8 && endpoints.Length > 7) ? endpoints[7] : 255.0f;

                Span<float> l = stackalloc float[4] { l0, l1, l2, l3 };
                Span<float> h = stackalloc float[4] { h0, h1, h2, h3 };
                float s = 0.0f;
                for (int c = 0; c < 4; c++)
                {
                    bool isCcs = c == (int)ccs;
                    if ((plane == 1u) == isCcs)
                    {
                        float d = h[c] - l[c];
                        s += d * d;
                    }
                }
                return MathF.Sqrt(s);
            }
            else
            {
                float span = 0.0f;
                for (int p = 0; p < (int)parts; p++)
                {
                    int b = p * nvals;
                    float l0 = b + 0 < endpoints.Length ? endpoints[b + 0] : 255.0f;
                    float h0 = b + 1 < endpoints.Length ? endpoints[b + 1] : 255.0f;
                    float l1 = b + 2 < endpoints.Length ? endpoints[b + 2] : 255.0f;
                    float h1 = b + 3 < endpoints.Length ? endpoints[b + 3] : 255.0f;
                    float l2 = b + 4 < endpoints.Length ? endpoints[b + 4] : 255.0f;
                    float h2 = b + 5 < endpoints.Length ? endpoints[b + 5] : 255.0f;
                    float l3 = (nvals == 8 && b + 6 < endpoints.Length) ? endpoints[b + 6] : 255.0f;
                    float h3 = (nvals == 8 && b + 7 < endpoints.Length) ? endpoints[b + 7] : 255.0f;

                    float d0 = h0 - l0;
                    float d1 = h1 - l1;
                    float d2 = h2 - l2;
                    float d3 = h3 - l3;
                    float part = MathF.Sqrt((d0 * d0) + (d1 * d1) + (d2 * d2) + (d3 * d3));
                    if (part > span)
                        span = part;
                }
                return span;
            }
        }

        private static string? VerifyOneDctRecord(
            in XchkRecord rec,
            GridWeightDct[] dcts,
            DctTrace trace,
            Span<byte> weights,
            Span<byte> csVals,
            Span<DctCoeff> coeffsBuf,
            bool perturb,
            ref ulong accepted,
            ref ulong rejected,
            ref ulong idctFloatsChecked,
            ref ulong sseChecked)
        {
            // --- Parse input ---
            ReadOnlySpan<byte> inp = rec.Input;
            if (inp.Length < 19)
                throw new XchkFormatException($"dct rec {rec.Index}: input too short ({inp.Length}).");

            uint bw = inp[0];
            uint bh = inp[1];
            uint gw = inp[2];
            uint gh = inp[3];
            uint dual = inp[4];
            uint plane = inp[5];
            uint ccs = inp[6];
            uint parts = inp[7];
            uint cem = inp[8];
            uint range = inp[9];
            uint intQ = inp[10];
            // byte band = inp[11];
            // byte dens = inp[12];
            uint dc = BinaryPrimitives.ReadUInt32LittleEndian(inp.Slice(13, 4));
            int numEndpoints = inp[17];
            int inOfs = 18;
            EnsureRemaining(inp, inOfs, (uint)numEndpoints + 1u, "dct endpoints");
            ReadOnlySpan<byte> endpoints = inp.Slice(inOfs, numEndpoints);
            inOfs += numEndpoints;

            int numCoeffs = inp[inOfs++];
            EnsureRemaining(inp, inOfs, (uint)numCoeffs * 4u, "dct coeffs");
            for (int c = 0; c < numCoeffs; c++)
            {
                ushort run = BinaryPrimitives.ReadUInt16LittleEndian(inp.Slice(inOfs, 2));
                short coeff = BinaryPrimitives.ReadInt16LittleEndian(inp.Slice(inOfs + 2, 2));
                inOfs += 4;
                coeffsBuf[c] = new DctCoeff(run, coeff);
            }
            if (inOfs != inp.Length)
                throw new XchkFormatException($"dct rec {rec.Index}: trailing input bytes ({inp.Length - inOfs}).");

            int bs = FindBlockSizeIndex(bw, bh);
            if (bs < 0)
                throw new XchkFormatException($"dct rec {rec.Index}: invalid block size {bw}x{bh}.");

            // --- Parse C++ expected output ---
            ReadOnlySpan<byte> exp = rec.Output;
            if (exp.Length < 14)
                throw new XchkFormatException($"dct rec {rec.Index}: output too short ({exp.Length}).");

            uint cppSpanBits = BinaryPrimitives.ReadUInt32LittleEndian(exp.Slice(0, 4));
            uint cppLevelScaleBits = BinaryPrimitives.ReadUInt32LittleEndian(exp.Slice(4, 4));
            byte cppFlags = exp[8];
            byte cppOkScalar = exp[9];
            byte cppOkSse = exp[10];
            byte cppUntouchedScalar = exp[11];
            byte cppUntouchedSse = exp[12];
            int total = exp[13];

            if ((cppFlags & DctOutFlagValues) != 0)
                throw new XchkFormatException($"dct rec {rec.Index}: dump is not a C++ astc_ref dump (OUT_FLAG_VALUES set).");
            if (total != (int)(gw * gh))
                throw new XchkFormatException($"dct rec {rec.Index}: output total {total} != gw*gh ({gw * gh}).");

            int expOfs = 14;
            EnsureRemaining(exp, expOfs, (uint)(2 * total + 65 + 1), "dct weights+map");
            ReadOnlySpan<byte> cppScalarRanks = exp.Slice(expOfs, total);
            expOfs += total;
            ReadOnlySpan<byte> cppSseRanks = exp.Slice(expOfs, total);
            expOfs += total;
            ReadOnlySpan<byte> cppValToRankMap = exp.Slice(expOfs, 65);
            expOfs += 65;

            int cppNumPlaced = exp[expOfs++];
            EnsureRemaining(exp, expOfs, (uint)cppNumPlaced * 5u + 5u + (uint)total * 5u, "dct placed+stats+idct");
            int cppPlacedOfs = expOfs;
            expOfs += cppNumPlaced * 5;

            byte cppStatsOk = exp[expOfs++];
            byte cppStatsNumPlaced = exp[expOfs++];
            ushort cppStatsMaxAc = BinaryPrimitives.ReadUInt16LittleEndian(exp.Slice(expOfs, 2));
            expOfs += 2;

            byte cppHaveVals = exp[expOfs++];
            int cppIdctOfs = expOfs;
            expOfs += total * 4;
            ReadOnlySpan<byte> cppVals = exp.Slice(expOfs, total);
            expOfs += total;
            if (expOfs != exp.Length)
                throw new XchkFormatException($"dct rec {rec.Index}: trailing output bytes ({exp.Length - expOfs}).");

            bool cppHasSse = (cppFlags & DctOutFlagSse) != 0;

            if (rec.Verdict == XchkReader.VerdictOk)
                accepted++;
            else
                rejected++;

            // --- Run C# GridWeightDct ---
            float span = ComputeHarnessSpan(cem, parts, dual, plane, ccs, endpoints);
            float q = (float)intQ / 2.0f;
            float? levelScaleOpt = GridWeightDct.ComputeLevelScale(q, span, range);

            var planeParams = new DctPlaneParams
            {
                GridWidth = gw,
                GridHeight = gh,
                DualPlane = dual == 1u,
                PlaneIndex = plane,
                WeightIseRange = range,
                SpanLen = span,
            };
            var syms = new DctSyms(dc, coeffsBuf.Slice(0, numCoeffs));

            weights.Fill(DctFillSentinel);
            trace.Reset();
            DctError err = dcts[bs].DecodeBlockWeightsTraced(q, in planeParams, in syms, weights, trace);
            bool csOk = err == DctError.None;

            int planes = dual == 1u ? 2 : 1;
            bool csUntouched = true;
            for (int k = 0; k < GridWeightDct.MAX_GRID_WEIGHTS; k++)
            {
                if (csOk && k < total * planes && (k % planes) == (int)plane)
                {
                    byte v = weights[k];
                    csVals[k / planes] = v;
                    if (v > GridWeightDct.MAX_WEIGHT_VALUE)
                        csUntouched = false;
                }
                else
                {
                    if (weights[k] != DctFillSentinel)
                        csUntouched = false;
                }
            }

            // Anti-vacuous perturbation: flip 1 ULP on IDCT output[0] when accepted, or flip verdict when rejected.
            if (perturb)
            {
                if (csOk && total > 0)
                {
                    int perturbedBits = BitConverter.SingleToInt32Bits(trace.Idct[0]) ^ 1;
                    trace.Idct[0] = BitConverter.Int32BitsToSingle(perturbedBits);
                }
                else
                {
                    csOk = !csOk;
                }
            }

            // --- Strict comparisons ---
            int csSpanBits = BitConverter.SingleToInt32Bits(span);
            if (csSpanBits != unchecked((int)cppSpanBits))
            {
                return string.Format(
                    CultureInfo.InvariantCulture,
                    "span_bits exp=0x{0:X8} act=0x{1:X8}",
                    cppSpanBits,
                    unchecked((uint)csSpanBits));
            }

            if (!levelScaleOpt.HasValue)
                return string.Format(CultureInfo.InvariantCulture, "level_scale null for range={0}", range);

            int csLevelScaleBits = BitConverter.SingleToInt32Bits(levelScaleOpt.Value);
            if (csLevelScaleBits != unchecked((int)cppLevelScaleBits))
            {
                return string.Format(
                    CultureInfo.InvariantCulture,
                    "level_scale_bits exp=0x{0:X8} act=0x{1:X8}",
                    cppLevelScaleBits,
                    unchecked((uint)csLevelScaleBits));
            }

            byte csVerdict = csOk ? XchkReader.VerdictOk : XchkReader.VerdictRejected;
            if (csVerdict != rec.Verdict || csVerdict != cppOkScalar)
            {
                return string.Format(
                    CultureInfo.InvariantCulture,
                    "verdict exp={0} cpp_scalar={1} act={2}",
                    rec.Verdict,
                    cppOkScalar,
                    csVerdict);
            }

            if (cppHasSse && cppOkSse != cppOkScalar)
                return string.Format(CultureInfo.InvariantCulture, "cpp_sse_verdict exp={0} act={1}", cppOkScalar, cppOkSse);

            if (!csUntouched || cppUntouchedScalar != 1 || (cppHasSse && cppUntouchedSse != 1))
            {
                return string.Format(
                    CultureInfo.InvariantCulture,
                    "untouched cs={0} cpp_scalar={1} cpp_sse={2}",
                    csUntouched,
                    cppUntouchedScalar,
                    cppUntouchedSse);
            }

            // Verify value->rank map agrees with C# AstcTables.
            DequantTable? wtab = AstcTables.G_DEQUANT_TABLES.GetWeightTab(range);
            if (wtab is null)
                return string.Format(CultureInfo.InvariantCulture, "missing weight dequant table for range={0}", range);
            for (int v = 0; v <= 64; v++)
            {
                byte expectedRank = wtab.IseToRank[wtab.ValToIse[v]];
                if (expectedRank != cppValToRankMap[v])
                {
                    return string.Format(
                        CultureInfo.InvariantCulture,
                        "val_to_rank_map[{0}] exp={1} act={2}",
                        v,
                        cppValToRankMap[v],
                        expectedRank);
                }
            }

            if (!csOk)
                return null;

            int traceLsBits = BitConverter.SingleToInt32Bits(trace.LevelScale);
            if (traceLsBits != unchecked((int)cppLevelScaleBits))
            {
                return string.Format(
                    CultureInfo.InvariantCulture,
                    "trace_level_scale_bits exp=0x{0:X8} act=0x{1:X8}",
                    cppLevelScaleBits,
                    unchecked((uint)traceLsBits));
            }

            if (trace.NumCoeffs != cppNumPlaced)
            {
                return string.Format(
                    CultureInfo.InvariantCulture,
                    "num_placed exp={0} act={1}",
                    cppNumPlaced,
                    trace.NumCoeffs);
            }

            for (int k = 0; k < cppNumPlaced; k++)
            {
                byte expIdx = exp[cppPlacedOfs + k * 5];
                int expQuant = BinaryPrimitives.ReadInt32LittleEndian(exp.Slice(cppPlacedOfs + k * 5 + 1, 4));
                if (trace.CoeffIdx[k] != expIdx)
                {
                    return string.Format(
                        CultureInfo.InvariantCulture,
                        "placed[{0}].idx exp={1} act={2}",
                        k,
                        expIdx,
                        trace.CoeffIdx[k]);
                }
                if (trace.Quant[k] != expQuant)
                {
                    return string.Format(
                        CultureInfo.InvariantCulture,
                        "placed[{0}].quant exp={1} act={2}",
                        k,
                        expQuant,
                        trace.Quant[k]);
                }
            }

            ushort csMaxAc = trace.MaxAcCoeff > ushort.MaxValue ? ushort.MaxValue : (ushort)trace.MaxAcCoeff;
            if (cppStatsOk != 1 || cppStatsNumPlaced != (byte)trace.NumCoeffs || cppStatsMaxAc != csMaxAc)
            {
                return string.Format(
                    CultureInfo.InvariantCulture,
                    "stats exp=({0},{1},{2}) act=(1,{3},{4})",
                    cppStatsOk,
                    cppStatsNumPlaced,
                    cppStatsMaxAc,
                    trace.NumCoeffs,
                    csMaxAc);
            }

            if (cppHaveVals != 1)
                return "cpp_have_vals=0 on accepted record";

            // Strict 0-ULP SingleToInt32Bits IDCT comparison + exact weight value & rank parity.
            for (int k = 0; k < total; k++)
            {
                uint expIdctBits = BinaryPrimitives.ReadUInt32LittleEndian(exp.Slice(cppIdctOfs + k * 4, 4));
                int actIdctBits = BitConverter.SingleToInt32Bits(trace.Idct[k]);
                idctFloatsChecked++;
                if (actIdctBits != unchecked((int)expIdctBits))
                {
                    return string.Format(
                        CultureInfo.InvariantCulture,
                        "idct_0ulp[{0}] exp=0x{1:X8} act=0x{2:X8}",
                        k,
                        expIdctBits,
                        unchecked((uint)actIdctBits));
                }

                byte csVal = csVals[k];
                if (csVal != cppVals[k])
                {
                    return string.Format(
                        CultureInfo.InvariantCulture,
                        "val[{0}] exp={1} act={2}",
                        k,
                        cppVals[k],
                        csVal);
                }

                byte csRank = cppValToRankMap[csVal];
                if (csRank != cppScalarRanks[k])
                {
                    return string.Format(
                        CultureInfo.InvariantCulture,
                        "scalar_rank[{0}] exp={1} act={2}",
                        k,
                        cppScalarRanks[k],
                        csRank);
                }

                if (cppHasSse)
                {
                    if (csRank != cppSseRanks[k])
                    {
                        return string.Format(
                            CultureInfo.InvariantCulture,
                            "sse_rank[{0}] exp={1} act={2}",
                            k,
                            cppSseRanks[k],
                            csRank);
                    }
                }
            }

            if (cppHasSse)
                sseChecked++;

            return null;
        }

        // -----------------------------------------------------------------------------------------
        // Deblock case verifier (kind 40)
        // -----------------------------------------------------------------------------------------

        private readonly struct DeblockChunkInfo
        {
            public readonly uint RecordIndex;
            public readonly uint Y0;
            public readonly int ByteOffset;
            public readonly int ByteLength;

            public DeblockChunkInfo(uint recordIndex, uint y0, int byteOffset, int byteLength)
            {
                RecordIndex = recordIndex;
                Y0 = y0;
                ByteOffset = byteOffset;
                ByteLength = byteLength;
            }
        }

        private static void VerifyCompletedDeblockCase(
            uint caseId,
            uint width,
            uint height,
            uint bw,
            uint bh,
            uint rowsRead,
            byte[] srcImage,
            byte[] expectedDstImage,
            List<DeblockChunkInfo> chunks,
            long perturbRec,
            ref ulong mismatches)
        {
            if (rowsRead != height)
            {
                throw new XchkFormatException(
                    $"deblock case {caseId}: incomplete image (read {rowsRead} rows, expected {height}).");
            }

            DeblockError geomErr = DeblockGeometry.TryCreate(width, height, bw, bh, out DeblockGeometry geom);
            if (geomErr != DeblockError.None)
            {
                throw new XchkFormatException(
                    $"deblock case {caseId}: DeblockGeometry.TryCreate({width},{height},{bw},{bh}) failed: {geomErr}.");
            }

            int imageBytes = (int)geom.ImageBytes;
            byte[] dstSerial = new byte[imageBytes];
            dstSerial.AsSpan().Fill(DeblockFillSentinel);

            DeblockError errSerial = Deblock.XuastcDeblockFilterInto(
                in geom,
                srcImage.AsSpan(0, imageBytes),
                dstSerial.AsSpan(0, imageBytes));
            if (errSerial != DeblockError.None)
            {
                mismatches++;
                if (mismatches <= MaxReportedMismatches)
                {
                    Console.Error.WriteLine(string.Format(
                        CultureInfo.InvariantCulture,
                        "MISMATCH kind=deblock case={0} serial_err={1}",
                        caseId,
                        errSerial));
                }
                return;
            }

            byte[] dstParallel = new byte[imageBytes];
            dstParallel.AsSpan().Fill(DeblockFillSentinel);
            DeblockError errParallel = Deblock.XuastcDeblockFilterParallelInto(
                in geom,
                new ReadOnlyMemory<byte>(srcImage, 0, imageBytes),
                new Memory<byte>(dstParallel, 0, imageBytes),
                totalThreads: 4u);
            if (errParallel != DeblockError.None)
            {
                mismatches++;
                if (mismatches <= MaxReportedMismatches)
                {
                    Console.Error.WriteLine(string.Format(
                        CultureInfo.InvariantCulture,
                        "MISMATCH kind=deblock case={0} parallel_err={1}",
                        caseId,
                        errParallel));
                }
                return;
            }

            for (int i = 0; i < chunks.Count; i++)
            {
                DeblockChunkInfo ch = chunks[i];
                ReadOnlySpan<byte> expSpan = expectedDstImage.AsSpan(ch.ByteOffset, ch.ByteLength);
                Span<byte> serSpan = dstSerial.AsSpan(ch.ByteOffset, ch.ByteLength);
                ReadOnlySpan<byte> parSpan = dstParallel.AsSpan(ch.ByteOffset, ch.ByteLength);

                bool parMatch = parSpan.SequenceEqual(expSpan);

                if (perturbRec >= 0 && (long)ch.RecordIndex == perturbRec && serSpan.Length > 0)
                    serSpan[0] ^= 0x01;

                bool serMatch = serSpan.SequenceEqual(expSpan);
                if (!serMatch || !parMatch)
                {
                    mismatches++;
                    if (mismatches <= MaxReportedMismatches)
                    {
                        ReadOnlySpan<byte> bad = !serMatch ? (ReadOnlySpan<byte>)serSpan : parSpan;
                        string mode = !serMatch ? "serial" : "parallel";
                        int diff = FindFirstDiff(expSpan, bad);
                        Console.Error.WriteLine(string.Format(
                            CultureInfo.InvariantCulture,
                            "MISMATCH kind=deblock rec={0} case={1} dims={2}x{3} tile={4}x{5} y0={6} path={7} first_diff_byte={8} expected=0x{9:X2} actual=0x{10:X2}",
                            ch.RecordIndex,
                            caseId,
                            width,
                            height,
                            bw,
                            bh,
                            ch.Y0,
                            mode,
                            diff,
                            expSpan[diff],
                            bad[diff]));
                    }
                }
            }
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

        private static void EnsureRemaining(ReadOnlySpan<byte> buf, int ofs, ulong needed, string label)
        {
            if (ofs < 0 || (ulong)(buf.Length - ofs) < needed)
            {
                throw new XchkFormatException(string.Format(
                    CultureInfo.InvariantCulture,
                    "Truncated {0}: need {1} bytes at offset {2}, buffer length {3}.",
                    label,
                    needed,
                    ofs,
                    buf.Length));
            }
        }
    }
}
