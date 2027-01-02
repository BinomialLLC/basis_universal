// Ktx2Verifier.cs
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
using System.Text;
using BasisUniversal.XuastcDec.Ktx2;

namespace BasisUniversal.Xcheck
{
    /// <summary>
    /// Live C++ oracle verifier for KTX2 text dumps against <see cref="Ktx2"/> (accept/reject parity,
    /// canonical metadata fields/FNV-1a hash parity, zero-copy slice offset/length/content parity,
    /// unmodified zero-warning gate, and documented C#/Rust stricter <c>ImageOutsideLevel(within_file=1)</c>
    /// enforcement).
    /// </summary>
    internal static class Ktx2Verifier
    {
        private const int MaxReportedMismatches = 10;
        private const string HexDigits = "0123456789abcdef";

        public static int Verify(string dumpPath, string? listPathOpt, long perturbRec)
        {
            string listPath = ResolveListPath(dumpPath, listPathOpt, out string resolvedDumpPath);

            string[] dumpLines = ReadNonEmptyLines(resolvedDumpPath, "ktx2_ref dump");
            string[] listLines = ReadNonEmptyLines(listPath, "ktx2 list");

            int dumpCursor = 0;
            ulong records = 0;
            ulong bothAccept = 0;
            ulong bothReject = 0;
            ulong expectedStricter = 0;
            ulong corruptDiffs = 0;
            ulong origAccepted = 0;
            ulong origRejected = 0;
            ulong slicesVerified = 0;
            ulong mismatches = 0;

            var mutated = new List<byte>(65536);

            for (uint lineNo = 0u; lineNo < (uint)listLines.Length; lineNo++)
            {
                string[] cols = listLines[lineNo].Split('\t');
                if (cols.Length < 2)
                    throw new XchkFormatException($"ktx2 list line {lineNo} has no specs.");

                string filePath = cols[0];
                byte[] origBytes = File.ReadAllBytes(filePath);

                for (int v = 1; v < cols.Length; v++)
                {
                    if (dumpCursor >= dumpLines.Length)
                    {
                        throw new XchkFormatException(
                            $"ktx2_ref dump ended early at record {lineNo}.{v - 1} (dump has {dumpLines.Length} records).");
                    }

                    long recIdx = (long)records;
                    records++;

                    string spec = cols[v];
                    bool isUnmodified = string.Equals(spec, "-", StringComparison.Ordinal);
                    string expectedId = string.Format(CultureInfo.InvariantCulture, "{0}.{1}", lineNo, v - 1);

                    mutated.Clear();
                    if (mutated.Capacity < origBytes.Length)
                        mutated.Capacity = origBytes.Length;
                    mutated.AddRange(origBytes);
                    if (!ApplyOps(spec, mutated))
                        throw new XchkFormatException($"ktx2 list line {lineNo}: malformed mutation spec '{spec}'.");

                    byte[] candidate = mutated.ToArray();

                    // Parse corresponding C++ dump line.
                    string rawDump = dumpLines[dumpCursor++];
                    string[] cppCols = rawDump.Split('\t');
                    if (cppCols.Length != 4)
                    {
                        throw new XchkFormatException(
                            $"ktx2_ref dump line {dumpCursor - 1}: expected 4 tab-separated columns, got {cppCols.Length}.");
                    }
                    if (!string.Equals(cppCols[0], expectedId, StringComparison.Ordinal))
                    {
                        throw new XchkFormatException(
                            $"ktx2_ref dump misaligned at record {recIdx}: expected id '{expectedId}', got '{cppCols[0]}'.");
                    }

                    bool cppAccepted;
                    if (string.Equals(cppCols[1], "A", StringComparison.Ordinal))
                        cppAccepted = true;
                    else if (string.Equals(cppCols[1], "R", StringComparison.Ordinal))
                        cppAccepted = false;
                    else
                        throw new XchkFormatException($"ktx2_ref dump record {expectedId}: invalid verdict '{cppCols[1]}'.");

                    string cppFields = cppCols[2];
                    uint cppOutsideLevel = ParseOutsideLevel(cppCols[3], expectedId);

                    // Run C# Ktx2.TryParse.
                    bool csAccepted = Ktx2.TryParse(candidate, out Ktx2? ktx2, out Ktx2Error csError);
                    string csFields = string.Empty;
                    string? sliceFailure = null;
                    int csWarnCount = 0;

                    if (csAccepted && ktx2 != null)
                    {
                        csWarnCount = ktx2.Warnings.Count;
                        string fullFields = FormatCanonicalFields(ktx2, candidate, out sliceFailure, ref slicesVerified);
                        bool cppUsedHash = cppAccepted
                            && cppFields.Length == 18
                            && cppFields.StartsWith("h=", StringComparison.Ordinal);
                        csFields = cppUsedHash
                            ? string.Format(CultureInfo.InvariantCulture, "h={0:x16}", Fnv1a64Ascii(fullFields))
                            : fullFields;
                    }

                    bool isPerturbed = perturbRec >= 0 && recIdx == perturbRec;
                    if (isPerturbed)
                    {
                        if (csAccepted)
                            csFields = csFields.Length > 0 ? ("!" + csFields.Substring(1)) : "!";
                        else
                        {
                            csAccepted = true;
                            csFields = "perturbed";
                        }
                    }

                    // Classify against C++ oracle.
                    if (sliceFailure != null)
                    {
                        mismatches++;
                        if (mismatches <= MaxReportedMismatches)
                        {
                            Console.Error.WriteLine(string.Format(
                                CultureInfo.InvariantCulture,
                                "MISMATCH kind=ktx2 rec={0} id={1} file={2} spec={3} slice_error={4}",
                                recIdx,
                                expectedId,
                                filePath,
                                spec,
                                sliceFailure));
                        }
                    }
                    else if (isPerturbed)
                    {
                        bool exactMatch = cppAccepted == csAccepted
                            && string.Equals(cppFields, csFields, StringComparison.Ordinal);
                        if (!exactMatch)
                        {
                            mismatches++;
                            if (mismatches <= MaxReportedMismatches)
                            {
                                Console.Error.WriteLine(string.Format(
                                    CultureInfo.InvariantCulture,
                                    "MISMATCH kind=ktx2 rec={0} id={1} perturbed=true cpp={2} cs={3}",
                                    recIdx,
                                    expectedId,
                                    cppAccepted ? "A" : "R",
                                    csAccepted ? "A" : "R"));
                            }
                        }
                    }
                    else if (cppAccepted && cppOutsideLevel > 0u)
                    {
                        if (!csAccepted && csError.Kind == Ktx2ErrorKind.ImageOutsideLevel && csError.WithinFile)
                        {
                            expectedStricter++;
                        }
                        else if (csAccepted)
                        {
                            // C++ detected an image outside its own level; C# MUST reject it.
                            mismatches++;
                            if (mismatches <= MaxReportedMismatches)
                            {
                                Console.Error.WriteLine(string.Format(
                                    CultureInfo.InvariantCulture,
                                    "MISMATCH kind=ktx2 rec={0} id={1} file={2} spec={3} cpp_outside_level={4} cs=A (expected ImageOutsideLevel:within_file=1)",
                                    recIdx,
                                    expectedId,
                                    filePath,
                                    spec,
                                    cppOutsideLevel));
                            }
                        }
                        else if (!isUnmodified)
                        {
                            // Mutated file rejected earlier by another stricter KTX2 check (report-only per gates/ktx2.py).
                            corruptDiffs++;
                        }
                        else
                        {
                            mismatches++;
                            if (mismatches <= MaxReportedMismatches)
                            {
                                Console.Error.WriteLine(string.Format(
                                    CultureInfo.InvariantCulture,
                                    "MISMATCH kind=ktx2 rec={0} id={1} file={2} spec={3} cpp_outside_level={4} cs_err={5}",
                                    recIdx,
                                    expectedId,
                                    filePath,
                                    spec,
                                    cppOutsideLevel,
                                    csError));
                            }
                        }
                    }
                    else if (cppAccepted == csAccepted && string.Equals(cppFields, csFields, StringComparison.Ordinal))
                    {
                        if (cppAccepted)
                        {
                            bothAccept++;
                            if (isUnmodified)
                            {
                                origAccepted++;
                                if (csWarnCount > 0)
                                {
                                    mismatches++;
                                    if (mismatches <= MaxReportedMismatches)
                                    {
                                        Console.Error.WriteLine(string.Format(
                                            CultureInfo.InvariantCulture,
                                            "MISMATCH kind=ktx2 rec={0} id={1} file={2} unmodified_warnings={3}",
                                            recIdx,
                                            expectedId,
                                            filePath,
                                            csWarnCount));
                                    }
                                }
                            }
                        }
                        else
                        {
                            bothReject++;
                            if (isUnmodified)
                                origRejected++;
                        }
                    }
                    else if (!isUnmodified && cppAccepted != csAccepted)
                    {
                        // Owner policy (gates/ktx2.py 2026-11-13): on corrupted variants, independent parser
                        // accept/reject differences are report-only; when both accept, fields MUST still match.
                        corruptDiffs++;
                    }
                    else
                    {
                        mismatches++;
                        if (mismatches <= MaxReportedMismatches)
                        {
                            Console.Error.WriteLine(string.Format(
                                CultureInfo.InvariantCulture,
                                "MISMATCH kind=ktx2 rec={0} id={1} file={2} spec={3} cpp=({4},{5}) cs=({6},{7}) err={8}",
                                recIdx,
                                expectedId,
                                filePath,
                                spec,
                                cppAccepted ? "A" : "R",
                                cppCols[3],
                                csAccepted ? "A" : "R",
                                csAccepted ? "fields_differ" : FormatErrorKind(csError.Kind),
                                csAccepted ? "none" : csError.ToString()));
                        }
                    }
                }
            }

            if (dumpCursor != dumpLines.Length)
            {
                throw new XchkFormatException(
                    $"ktx2_ref dump has {dumpLines.Length - dumpCursor} extra trailing records not in list.");
            }

            bool pass = mismatches == 0 && records > 0;
            Console.WriteLine(string.Format(
                CultureInfo.InvariantCulture,
                "XCHECK-CS kind=ktx2 records={0} both_accept={1} both_reject={2} orig_accepted={3} orig_rejected={4} expected_stricter={5} corrupt_diffs={6} slices_verified={7} mismatches={8} status={9}",
                records,
                bothAccept,
                bothReject,
                origAccepted,
                origRejected,
                expectedStricter,
                corruptDiffs,
                slicesVerified,
                mismatches,
                pass ? "PASS" : "FAIL"));

            return pass ? 0 : 1;
        }

        private static string FormatErrorKind(Ktx2ErrorKind kind)
        {
            return kind switch
            {
                Ktx2ErrorKind.None => "None",
                Ktx2ErrorKind.FileTooSmall => "FileTooSmall",
                Ktx2ErrorKind.FileTooLarge => "FileTooLarge",
                Ktx2ErrorKind.BadIdentifier => "BadIdentifier",
                Ktx2ErrorKind.UnsupportedVkFormat => "UnsupportedVkFormat",
                Ktx2ErrorKind.BadTypeSize => "BadTypeSize",
                Ktx2ErrorKind.Not2d => "Not2d",
                Ktx2ErrorKind.TextureTooLarge => "TextureTooLarge",
                Ktx2ErrorKind.BadFaceCount => "BadFaceCount",
                Ktx2ErrorKind.CubemapNotSquare => "CubemapNotSquare",
                Ktx2ErrorKind.LevelCountZero => "LevelCountZero",
                Ktx2ErrorKind.LevelCountTooHigh => "LevelCountTooHigh",
                Ktx2ErrorKind.TooManyLevels => "TooManyLevels",
                Ktx2ErrorKind.TooManyLayers => "TooManyLayers",
                Ktx2ErrorKind.UnsupportedScheme => "UnsupportedScheme",
                Ktx2ErrorKind.NoImageTable => "NoImageTable",
                Ktx2ErrorKind.RegionOffsetTooLow => "RegionOffsetTooLow",
                Ktx2ErrorKind.RegionOutOfBounds => "RegionOutOfBounds",
                Ktx2ErrorKind.LevelZeroLength => "LevelZeroLength",
                Ktx2ErrorKind.UncompressedLengthTooLarge => "UncompressedLengthTooLarge",
                Ktx2ErrorKind.UncompressedLengthNotZero => "UncompressedLengthNotZero",
                Ktx2ErrorKind.UncompressedLengthZero => "UncompressedLengthZero",
                Ktx2ErrorKind.BadDfdLength => "BadDfdLength",
                Ktx2ErrorKind.DfdTotalSizeMismatch => "DfdTotalSizeMismatch",
                Ktx2ErrorKind.DfdKvdGap => "DfdKvdGap",
                Ktx2ErrorKind.BadTransferFunction => "BadTransferFunction",
                Ktx2ErrorKind.NotXuastcLdr => "NotXuastcLdr",
                Ktx2ErrorKind.BadBlockSize => "BadBlockSize",
                Ktx2ErrorKind.KvdOffsetWithoutLength => "KvdOffsetWithoutLength",
                Ktx2ErrorKind.KvdEntryTooShort => "KvdEntryTooShort",
                Ktx2ErrorKind.KvdEntryTruncated => "KvdEntryTruncated",
                Ktx2ErrorKind.KvdKeyNotTerminated => "KvdKeyNotTerminated",
                Ktx2ErrorKind.KvdEmptyKey => "KvdEmptyKey",
                Ktx2ErrorKind.KvdPaddingTruncated => "KvdPaddingTruncated",
                Ktx2ErrorKind.KvdPaddingNotZero => "KvdPaddingNotZero",
                Ktx2ErrorKind.KvdTrailingBytes => "KvdTrailingBytes",
                Ktx2ErrorKind.KvdDuplicateKey => "KvdDuplicateKey",
                Ktx2ErrorKind.KvdLengthMismatch => "KvdLengthMismatch",
                Ktx2ErrorKind.ImageTableLength => "ImageTableLength",
                Ktx2ErrorKind.ImageZeroLength => "ImageZeroLength",
                Ktx2ErrorKind.ImageOutsideLevel => "ImageOutsideLevel",
                Ktx2ErrorKind.OutOfMemory => "OutOfMemory",
                Ktx2ErrorKind.IndexOutOfRange => "IndexOutOfRange",
                _ => "Unknown",
            };
        }

        private static string ResolveListPath(string firstPath, string? explicitListPath, out string resolvedDumpPath)
        {
            if (!string.IsNullOrEmpty(explicitListPath))
            {
                resolvedDumpPath = firstPath;
                return explicitListPath!;
            }

            // Look for companion list file: <dump>.list, <stem>.list, or <dir>/list.txt.
            string withListExt = firstPath + ".list";
            if (File.Exists(withListExt))
            {
                resolvedDumpPath = firstPath;
                return withListExt;
            }

            string changedExt = Path.ChangeExtension(firstPath, ".list");
            if (!string.Equals(changedExt, firstPath, StringComparison.Ordinal) && File.Exists(changedExt))
            {
                resolvedDumpPath = firstPath;
                return changedExt;
            }

            string? dir = Path.GetDirectoryName(firstPath);
            string siblingList = string.IsNullOrEmpty(dir) ? "list.txt" : Path.Combine(dir, "list.txt");
            if (File.Exists(siblingList))
            {
                resolvedDumpPath = firstPath;
                return siblingList;
            }

            throw new XchkFormatException(
                $"verify-ktx2 requires the input list file used to generate '{firstPath}'. Pass --list <list.txt> (or place a companion '{withListExt}' / '{siblingList}').");
        }

        private static string[] ReadNonEmptyLines(string path, string label)
        {
            string text = File.ReadAllText(path, Encoding.UTF8);
            string[] raw = text.Split('\n');
            var list = new List<string>(raw.Length);
            for (int i = 0; i < raw.Length; i++)
            {
                string line = raw[i];
                if (line.Length > 0 && line[line.Length - 1] == '\r')
                    line = line.Substring(0, line.Length - 1);
                if (line.Length > 0)
                    list.Add(line);
            }
            if (list.Count == 0)
                throw new XchkFormatException($"{label} '{path}' is empty.");
            return list.ToArray();
        }

        private static uint ParseOutsideLevel(string metaCol, string recordId)
        {
            const string marker = "outside_level=";
            int idx = metaCol.IndexOf(marker, StringComparison.Ordinal);
            if (idx < 0)
                throw new XchkFormatException($"ktx2_ref dump record {recordId}: missing '{marker}' in '{metaCol}'.");

            string numStr = metaCol.Substring(idx + marker.Length);
            int spaceIdx = numStr.IndexOf(' ');
            if (spaceIdx >= 0)
                numStr = numStr.Substring(0, spaceIdx);

            if (!uint.TryParse(numStr, NumberStyles.None, CultureInfo.InvariantCulture, out uint val))
                throw new XchkFormatException($"ktx2_ref dump record {recordId}: invalid outside_level '{numStr}'.");
            return val;
        }

        /// <summary>
        /// Applies a KTX2 dump mutation spec (<c>-</c>, or <c>+</c>-joined
        /// <c>tN</c>, <c>xO.V</c>, <c>wO.V</c>, <c>iO.N</c>) identically to <c>xchk_ktx2::apply_ops</c>.
        /// </summary>
        private static bool ApplyOps(string spec, List<byte> d)
        {
            if (string.Equals(spec, "-", StringComparison.Ordinal))
                return true;
            if (spec.Length == 0)
                return false;

            int i = 0;
            int len = spec.Length;
            while (i < len)
            {
                char op = spec[i++];
                ulong a = 0ul;
                ulong b = 0ul;
                bool haveA = false;
                bool haveB = false;

                while (i < len && spec[i] >= '0' && spec[i] <= '9')
                {
                    a = checked(a * 10ul + (ulong)(spec[i++] - '0'));
                    haveA = true;
                    if (a > 0x00FF_FFFF_FFFFul)
                        return false;
                }

                bool haveDot = false;
                if (i < len && spec[i] == '.')
                {
                    i++;
                    haveDot = true;
                    while (i < len && spec[i] >= '0' && spec[i] <= '9')
                    {
                        b = checked(b * 10ul + (ulong)(spec[i++] - '0'));
                        haveB = true;
                        if (b > 0xFFFF_FFFFul)
                            return false;
                    }
                }

                if (i < len)
                {
                    if (spec[i] != '+')
                        return false;
                    i++;
                    if (i == len)
                        return false; // trailing '+'
                }

                if (!haveA || (haveDot && !haveB))
                    return false;

                switch (op)
                {
                    case 't':
                        if (haveB)
                            return false;
                        if (a < (ulong)(uint)d.Count)
                            d.RemoveRange((int)a, d.Count - (int)a);
                        break;

                    case 'x':
                        if (!haveB)
                            return false;
                        if (a < (ulong)(uint)d.Count)
                            d[(int)a] ^= unchecked((byte)(b & 0xFFul));
                        break;

                    case 'w':
                        if (!haveB)
                            return false;
                        if (a <= (ulong)(uint)d.Count && 4ul <= (ulong)(uint)d.Count - a)
                        {
                            int pos = (int)a;
                            uint v = unchecked((uint)b);
                            d[pos + 0] = unchecked((byte)(v & 0xFFu));
                            d[pos + 1] = unchecked((byte)((v >> 8) & 0xFFu));
                            d[pos + 2] = unchecked((byte)((v >> 16) & 0xFFu));
                            d[pos + 3] = unchecked((byte)((v >> 24) & 0xFFu));
                        }
                        break;

                    case 'i':
                        if (!haveB || b > 64ul)
                            return false;
                        if (a <= (ulong)(uint)d.Count)
                        {
                            int pos = (int)a;
                            int count = (int)b;
                            for (int k = 0; k < count; k++)
                                d.Insert(pos + k, 0);
                        }
                        break;

                    default:
                        return false;
                }
            }

            return true;
        }

        private static string FormatCanonicalFields(
            Ktx2 k,
            byte[] fileBytes,
            out string? sliceFailure,
            ref ulong slicesVerified)
        {
            sliceFailure = null;
            var s = new StringBuilder(512);
            s.AppendFormat(
                CultureInfo.InvariantCulture,
                "w={0} h={1} lv={2} ly={3} fc={4} vk={5} ss={6} bw={7} bh={8} dfd=",
                k.Width,
                k.Height,
                k.Levels,
                k.Layers,
                k.Faces,
                k.VkFormat,
                k.SupercompressionScheme,
                k.BlockWidth,
                k.BlockHeight);
            AppendHex(s, k.Dfd.Span);
            s.AppendFormat(
                CultureInfo.InvariantCulture,
                " cm={0} pr={1} tf={2} fl={3} ns={4} c0={5} c1={6} srgb={7} alpha={8} video={9} deblock={10} kv={11}",
                k.DfdColorModel,
                k.DfdColorPrimaries,
                k.DfdTransferFunc,
                k.DfdFlags,
                k.DfdTotalSamples,
                k.DfdChannelId0,
                k.DfdChannelId1,
                k.IsSrgb ? 1 : 0,
                k.HasAlpha ? 1 : 0,
                k.IsVideo ? 1 : 0,
                k.DeblockingFilterIndex,
                k.KeyValues.Count);

            IReadOnlyList<Ktx2KeyValue> kvs = k.KeyValues;
            for (int i = 0; i < kvs.Count; i++)
            {
                s.Append(" k=");
                AppendHex(s, kvs[i].Key.Span);
                s.Append(':');
                AppendHex(s, kvs[i].Value.Span);
            }

            s.Append(" L=");
            IReadOnlyList<LevelIndex> lvls = k.LevelIndices;
            for (int i = 0; i < lvls.Count; i++)
            {
                if (i > 0)
                    s.Append(';');
                s.AppendFormat(
                    CultureInfo.InvariantCulture,
                    "{0},{1},{2}",
                    lvls[i].ByteOffset,
                    lvls[i].ByteLength,
                    lvls[i].UncompressedByteLength);
            }

            s.Append(" D=");
            uint imageCount = k.ImageCount;
            for (uint i = 0u; i < imageCount; i++)
            {
                if (!k.TryGetImageDesc(i, out ImageDesc desc))
                {
                    sliceFailure = string.Format(CultureInfo.InvariantCulture, "TryGetImageDesc({0}) failed", i);
                    return string.Empty;
                }
                if (i > 0u)
                    s.Append(';');
                s.AppendFormat(
                    CultureInfo.InvariantCulture,
                    "{0},{1}",
                    desc.SliceByteOffset,
                    desc.SliceByteLength);
            }

            s.Append(" I=");
            uint levels = k.Levels;
            uint effectiveLayers = k.Layers > 0u ? k.Layers : 1u;
            uint faces = k.Faces;
            uint imgIdx = 0u;
            for (uint level = 0u; level < levels; level++)
            {
                for (uint layer = 0u; layer < effectiveLayers; layer++)
                {
                    for (uint face = 0u; face < faces; face++, imgIdx++)
                    {
                        if (!k.TryGetImageLevelInfo(level, layer, face, out ImageLevelInfo li, out Ktx2Error liErr))
                        {
                            sliceFailure = string.Format(
                                CultureInfo.InvariantCulture,
                                "TryGetImageLevelInfo({0},{1},{2}) failed: {3}",
                                level,
                                layer,
                                face,
                                liErr);
                            return string.Empty;
                        }
                        if (!k.TryGetImage(level, layer, face, out Ktx2Image img, out Ktx2Error imgErr))
                        {
                            sliceFailure = string.Format(
                                CultureInfo.InvariantCulture,
                                "TryGetImage({0},{1},{2}) failed: {3}",
                                level,
                                layer,
                                face,
                                imgErr);
                            return string.Empty;
                        }

                        // Verify zero-copy slice bounds and exact byte equality with source buffer.
                        if (img.FileOffset > (ulong)(uint)fileBytes.Length
                            || (ulong)(uint)img.Data.Length > (ulong)(uint)fileBytes.Length - img.FileOffset
                            || !img.Span.SequenceEqual(fileBytes.AsSpan((int)img.FileOffset, img.Data.Length)))
                        {
                            sliceFailure = string.Format(
                                CultureInfo.InvariantCulture,
                                "image slice ({0},{1},{2}) byte content mismatch at offset {3} len {4}",
                                level,
                                layer,
                                face,
                                img.FileOffset,
                                img.Data.Length);
                            return string.Empty;
                        }
                        slicesVerified++;

                        if (imgIdx > 0u)
                            s.Append(';');
                        s.AppendFormat(
                            CultureInfo.InvariantCulture,
                            "{0},{1},{2},{3},{4},{5},{6},{7},{8},{9}",
                            li.OrigWidth,
                            li.OrigHeight,
                            li.Width,
                            li.Height,
                            li.NumBlocksX,
                            li.NumBlocksY,
                            li.TotalBlocks,
                            li.AlphaFlag ? 1 : 0,
                            img.FileOffset,
                            img.Data.Length);
                    }
                }
            }

            return s.ToString();
        }

        private static void AppendHex(StringBuilder sb, ReadOnlySpan<byte> bytes)
        {
            for (int i = 0; i < bytes.Length; i++)
            {
                byte b = bytes[i];
                sb.Append(HexDigits[b >> 4]);
                sb.Append(HexDigits[b & 0x0F]);
            }
        }

        private static ulong Fnv1a64Ascii(string s)
        {
            unchecked
            {
                ulong h = 0xCBF29CE484222325ul;
                for (int i = 0; i < s.Length; i++)
                {
                    h ^= (byte)s[i];
                    h *= 0x00000100000001B3ul;
                }
                return h;
            }
        }
    }
}
