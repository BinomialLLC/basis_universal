// Program.cs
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
using System.Globalization;
using System.IO;
using BasisUniversal.AstcHelpers;

namespace BasisUniversal.Xcheck
{
    internal static class Program
    {
        private const int MaxReportedMismatches = 10;

        private static int Main(string[] args)
        {
            if (args.Length < 2)
            {
                PrintUsage();
                return 2;
            }

            string cmd = args[0];

            string fpHazards = DetOps.CheckFpEnvironment();
            if (fpHazards.Length > 0)
            {
                Console.Error.WriteLine($"error: non-compliant FP environment detected: {fpHazards}");
                return 2;
            }

            if (string.Equals(cmd, "e2e-dump", StringComparison.Ordinal))
                return XdecVerifier.RunE2eDump(args);
            if (string.Equals(cmd, "bc7-transcode", StringComparison.Ordinal))
                return XdecVerifier.RunBc7Transcode(args);

            bool isXchk = string.Equals(cmd, "verify-xchk", StringComparison.Ordinal);
            bool isBc7Decode = string.Equals(cmd, "verify-bc7-decode", StringComparison.Ordinal);
            bool isBc7Encode = string.Equals(cmd, "verify-bc7-encode", StringComparison.Ordinal);
            bool isBc7Astc = string.Equals(cmd, "verify-bc7-astc", StringComparison.Ordinal);
            bool isArith = string.Equals(cmd, "verify-arith", StringComparison.Ordinal);
            bool isBits = string.Equals(cmd, "verify-bits", StringComparison.Ordinal);
            bool isDct = string.Equals(cmd, "verify-dct", StringComparison.Ordinal);
            bool isDeblock = string.Equals(cmd, "verify-deblock", StringComparison.Ordinal);
            bool isKtx2 = string.Equals(cmd, "verify-ktx2", StringComparison.Ordinal);
            bool isXdec = string.Equals(cmd, "verify-xdec", StringComparison.Ordinal);

            if (!isXchk && !isBc7Decode && !isBc7Encode && !isBc7Astc
                && !isArith && !isBits && !isDct && !isDeblock && !isKtx2 && !isXdec)
            {
                PrintUsage();
                return 2;
            }

            string path = args[1];
            long perturbRec = -1;
            bool? producerDebug = null;
            string? ktx2ListPath = null;
            bool corrupt = false;

            for (int i = 2; i < args.Length; i++)
            {
                if (string.Equals(args[i], "--perturb-rec", StringComparison.Ordinal))
                {
                    if (i + 1 >= args.Length || !long.TryParse(args[i + 1], NumberStyles.None, CultureInfo.InvariantCulture, out perturbRec))
                    {
                        Console.Error.WriteLine("error: --perturb-rec requires a non-negative integer argument");
                        return 2;
                    }
                    i++;
                }
                else if (string.Equals(args[i], "--list", StringComparison.Ordinal))
                {
                    if (i + 1 >= args.Length)
                    {
                        Console.Error.WriteLine("error: --list requires a file path argument");
                        return 2;
                    }
                    ktx2ListPath = args[++i];
                }
                else if (string.Equals(args[i], "--corrupt", StringComparison.Ordinal))
                {
                    corrupt = true;
                }
                else if (string.Equals(args[i], "--producer-debug", StringComparison.Ordinal))
                {
                    producerDebug = true;
                }
                else if (string.Equals(args[i], "--producer-release", StringComparison.Ordinal))
                {
                    producerDebug = false;
                }
                else
                {
                    Console.Error.WriteLine($"error: unknown option '{args[i]}'");
                    return 2;
                }
            }

            try
            {
                if (isBc7Decode)
                    return Bc7Verifier.VerifyDecode(path, perturbRec);
                if (isBc7Encode)
                    return Bc7Verifier.VerifyEncode(path, perturbRec, producerDebug);
                if (isBc7Astc)
                    return Bc7Verifier.VerifyAstc(path, perturbRec);
                if (isArith)
                    return XuastcPrimVerifier.VerifyArith(path, perturbRec);
                if (isBits)
                    return XuastcPrimVerifier.VerifyBits(path, perturbRec);
                if (isDct)
                    return XuastcPrimVerifier.VerifyDct(path, perturbRec);
                if (isDeblock)
                    return XuastcPrimVerifier.VerifyDeblock(path, perturbRec);
                if (isKtx2)
                    return Ktx2Verifier.Verify(path, ktx2ListPath, perturbRec);
                if (isXdec)
                    return XdecVerifier.VerifyXdec(path, ktx2ListPath, perturbRec, corrupt);

                AstcTables.InitTables();
                return VerifyFile(path, perturbRec);
            }
            catch (XchkFormatException ex)
            {
                Console.Error.WriteLine($"error: invalid XCHK dump '{path}': {ex.Message}");
                return 2;
            }
            catch (IOException ex)
            {
                Console.Error.WriteLine($"error: I/O failure reading '{path}': {ex.Message}");
                return 2;
            }
            catch (UnauthorizedAccessException ex)
            {
                Console.Error.WriteLine($"error: access failure reading '{path}': {ex.Message}");
                return 2;
            }
        }

        private static void PrintUsage()
        {
            Console.Error.WriteLine("usage: BasisUniversal.Xcheck verify-xchk <file.xchk> [--perturb-rec N]");
            Console.Error.WriteLine("       BasisUniversal.Xcheck verify-bc7-decode <file.bin> [--perturb-rec N]");
            Console.Error.WriteLine("       BasisUniversal.Xcheck verify-bc7-encode <file.bin> [--perturb-rec N] [--producer-debug|--producer-release]");
            Console.Error.WriteLine("       BasisUniversal.Xcheck verify-bc7-astc <file.bin> [--perturb-rec N]");
            Console.Error.WriteLine("       BasisUniversal.Xcheck verify-arith <file.xchk> [--perturb-rec N]");
            Console.Error.WriteLine("       BasisUniversal.Xcheck verify-bits <file.xchk> [--perturb-rec N]");
            Console.Error.WriteLine("       BasisUniversal.Xcheck verify-dct <file.xchk> [--perturb-rec N]");
            Console.Error.WriteLine("       BasisUniversal.Xcheck verify-deblock <file.xchk> [--perturb-rec N]");
            Console.Error.WriteLine("       BasisUniversal.Xcheck verify-ktx2 <dump.txt> [--list <list.txt>] [--perturb-rec N]");
            Console.Error.WriteLine("       BasisUniversal.Xcheck verify-xdec <dump.xdec> [--list <list.txt>] [--perturb-rec N] [--corrupt]");
            Console.Error.WriteLine("       BasisUniversal.Xcheck e2e-dump <file.ktx2> --out-dir <dir> [--threads N]");
            Console.Error.WriteLine("       BasisUniversal.Xcheck bc7-transcode --in <file.ktx2> --out <txt> [--save-dir <dir>] [--threads N]");
        }

        private static int VerifyFile(string path, long perturbRec)
        {
            using var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, bufferSize: 65536);
            using var reader = new XchkReader(fs);
            XchkRecordKind kind = reader.Header.Kind;
            if (kind == XchkRecordKind.Dct)
                return XuastcPrimVerifier.VerifyDctStream(reader, perturbRec);
            if (kind == XchkRecordKind.Deblock)
                return XuastcPrimVerifier.VerifyDeblockStream(reader, perturbRec);

            string kindName = XchkKindInfo.GetName(kind);

            var outBuf = new ByteBuilder(4096);
            ulong records = 0;
            ulong mismatches = 0;

            while (reader.TryReadNext(out XchkRecord rec))
            {
                records++;
                ReplayResult res = Dispatch(kind, in rec, outBuf);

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
                        ReportMismatch(kindName, in rec, in res, expected, actual);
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

        private static ReplayResult Dispatch(XchkRecordKind kind, in XchkRecord rec, ByteBuilder outBuf)
        {
            switch (kind)
            {
                case XchkRecordKind.Tables:
                case XchkRecordKind.Quant:
                case XchkRecordKind.BiseEnc:
                case XchkRecordKind.BiseDec:
                case XchkRecordKind.Uint128:
                case XchkRecordKind.Overrun:
                    return P1aVerifier.Replay(kind, in rec, outBuf);

                case XchkRecordKind.BlockMode:
                case XchkRecordKind.BlockHelpers:
                case XchkRecordKind.Partition:
                case XchkRecordKind.VoidExt:
                case XchkRecordKind.P1bOverrun:
                    return P1bVerifier.Replay(kind, in rec, outBuf);

                case XchkRecordKind.UnpackRand:
                case XchkRecordKind.CemField:
                case XchkRecordKind.PackRand:
                case XchkRecordKind.Configs:
                case XchkRecordKind.AstcFile:
                    return P1cVerifier.Replay(kind, in rec, outBuf);

                case XchkRecordKind.Cem:
                case XchkRecordKind.CemHelpers:
                case XchkRecordKind.Weights:
                case XchkRecordKind.Floats:
                case XchkRecordKind.DecodePhys:
                case XchkRecordKind.DecodeLogical:
                case XchkRecordKind.P1dOverrun:
                case XchkRecordKind.ConfigsDecode:
                    return P1dVerifier.Replay(kind, in rec, outBuf);

                case XchkRecordKind.Arith:
                case XchkRecordKind.ArithPrime:
                case XchkRecordKind.Bits:
                case XchkRecordKind.Sbits:
                    return XuastcPrimVerifier.Replay(kind, in rec, outBuf);

                default:
                    throw new XchkFormatException($"Unsupported record kind for C# verifier: {XchkKindInfo.GetName(kind)} ({(ushort)kind}).");
            }
        }

        private static void ReportMismatch(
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
                ? $"first_diff_byte={firstDiff} expected=0x{expected[firstDiff]:X2} actual=0x{actual[firstDiff]:X2}"
                : $"len_expected={expected.Length} len_actual={actual.Length}";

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
    }
}
