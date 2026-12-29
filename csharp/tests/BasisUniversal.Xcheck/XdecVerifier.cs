// XdecVerifier.cs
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
using System.Text;
using BasisUniversal.AstcHelpers;
using BasisUniversal.TexFiles;
using BasisUniversal.XuastcDec;
using BasisUniversal.XuastcDec.Ktx2;
using BasisUniversal.XuastcDec.Xuastc;
using BasisUniversal.XuastcDec.ZstdSharp;
using XuastcDecoder = BasisUniversal.XuastcDec.Decoder;

namespace BasisUniversal.Xcheck
{
    /// <summary>
    /// End-to-end XUASTC LDR level, KTX2/ASTC/PNG, and BC7 C++ oracle verifiers:
    /// <list type="bullet">
    ///   <item><c>verify-xdec</c>: verifies C++ XDEC v3 binary streams against
    ///   <see cref="PreparedLevel"/> (both serial sink and stripe-parallel grid paths) and streamlined ASTC packing.</item>
    ///   <item><c>e2e-dump</c>: writes <c>info.json</c>, <c>.astc</c>, <c>_db.png</c>, and <c>_nodb.png</c>
    ///   for differential verification against the C++ transcoder.</item>
    ///   <item><c>bc7-transcode</c>: emits per-image FNV-1a 64 hashes across all 12
    ///   <c>(deblock x HQ x ExactOpaqueAlpha)</c> combos for differential verification against the C++ transcoder.</item>
    /// </list>
    /// </summary>
    internal static class XdecVerifier
    {
        private const int MaxReportedMismatches = 10;
        private const int RecBlockBytes = 121;
        private const uint XdecStreamVersion = 3u;
        private const uint Bc7NumTranscodeCombos = 12u;
        private const ulong Fnv1a64Offset = 0xCBF2_9CE4_8422_2325ul;
        private const ulong Fnv1a64Prime = 0x0000_0100_0000_01B3ul;

        private static readonly UTF8Encoding Utf8NoBom = new UTF8Encoding(encoderShouldEmitUTF8Identifier: false);

        // =========================================================================================
        // 1. verify-xdec <dump.xchk> [--list <list.txt>] [--perturb-rec N] [--corrupt]
        // =========================================================================================

        private readonly struct SideHash
        {
            public readonly bool Zstd;
            public readonly ulong Compressed;
            public readonly ulong Decompressed;

            public SideHash(bool zstd, ulong compressed, ulong decompressed)
            {
                Zstd = zstd;
                Compressed = compressed;
                Decompressed = decompressed;
            }

            public bool Equals(SideHash other) =>
                Zstd == other.Zstd && Compressed == other.Compressed && Decompressed == other.Decompressed;
        }

        private sealed class CppImageRecord
        {
            public readonly uint Line;
            public readonly uint Spec;
            public readonly uint Image;
            public readonly bool Ok;
            public readonly SideHash[] Sides;
            public readonly uint[] Facts;
            public readonly byte[] Blocks;

            public CppImageRecord(
                uint line,
                uint spec,
                uint image,
                bool ok,
                SideHash[] sides,
                uint[] facts,
                byte[] blocks)
            {
                Line = line;
                Spec = spec;
                Image = image;
                Ok = ok;
                Sides = sides;
                Facts = facts;
                Blocks = blocks;
            }
        }

        private sealed class CsDecodedImage
        {
            public readonly LevelInfo Info;
            public readonly LogAstcBlock[] Blocks;
            public readonly BlockMeta[] Meta;

            public CsDecodedImage(LevelInfo info, LogAstcBlock[] blocks, BlockMeta[] meta)
            {
                Info = info;
                Blocks = blocks;
                Meta = meta;
            }
        }

        private sealed class GridSink : IBlockSink
        {
            private readonly uint _nbx;
            public readonly List<LogAstcBlock?> Blocks = new List<LogAstcBlock?>();
            public readonly List<BlockMeta> Meta = new List<BlockMeta>();
            public readonly List<bool> Seen = new List<bool>();

            public GridSink(uint nbx)
            {
                _nbx = nbx;
            }

            public XuastcError Put(uint bx, uint by, LogAstcBlock blk, BlockMeta meta)
            {
                ulong idxU64 = (ulong)by * (ulong)_nbx + (ulong)bx;
                if (idxU64 > (ulong)int.MaxValue - 1ul)
                    return XuastcError.OutOfMemory();
                int idx = (int)idxU64;
                while (Blocks.Count <= idx)
                {
                    Blocks.Add(null);
                    Meta.Add(default);
                    Seen.Add(false);
                }
                if (Seen[idx])
                    return XuastcError.Internal("block delivered twice");
                Seen[idx] = true;
                Blocks[idx] = blk.Clone();
                Meta[idx] = meta;
                return XuastcError.Ok;
            }
        }

        private sealed class XdecStats
        {
            public ulong Files;
            public ulong Variants;
            public ulong Images;
            public ulong AgreeAccept;
            public ulong AgreeReject;
            public ulong CppAcceptCsReject;
            public ulong CppRejectCsAccept;
            public ulong Blocks;
            public ulong FactsMismatch;
            public ulong CsPathsDiffer;
            public ulong SideLayoutMismatch;
            public ulong ZstdDivergent;
            public ulong DctBlocks;
            public ulong DctWeights;
            public readonly ulong[] DctHist = new ulong[4];
            public ulong WarnD2Plus;
            public uint Printed;
            public readonly SortedDictionary<string, ulong> FieldMismatch = new SortedDictionary<string, ulong>(StringComparer.Ordinal);
            public readonly SortedDictionary<uint, ulong> BySyntax = new SortedDictionary<uint, ulong>();

            public ulong TotalMismatches()
            {
                ulong fm = 0ul;
                foreach (KeyValuePair<string, ulong> kv in FieldMismatch)
                    fm += kv.Value;
                return CppAcceptCsReject
                    + CppRejectCsAccept
                    + fm
                    + FactsMismatch
                    + CsPathsDiffer
                    + SideLayoutMismatch;
            }
        }

        public static int VerifyXdec(string dumpPath, string? listPathOpt, long perturbRec, bool corrupt)
        {
            AstcTables.InitTables();

            string listPath = ResolveListPath(dumpPath, listPathOpt);
            string[] listLines = ReadNonEmptyLines(listPath, "xdec list");

            using var fs = new FileStream(dumpPath, FileMode.Open, FileAccess.Read, FileShare.Read, bufferSize: 65536);

            // Read 9-byte XDEC header: "XDEC", u32 version == 3, u8 sse.
            Span<byte> hdr = stackalloc byte[9];
            ReadExact(fs, hdr, "XDEC stream header");
            if (hdr[0] != (byte)'X' || hdr[1] != (byte)'D' || hdr[2] != (byte)'E' || hdr[3] != (byte)'C')
                throw new XchkFormatException("Not an XDEC dump (bad magic).");
            uint ver = BinaryPrimitives.ReadUInt32LittleEndian(hdr.Slice(4, 4));
            if (ver != XdecStreamVersion)
                throw new XchkFormatException($"XDEC stream version {ver}; expected {XdecStreamVersion}.");
            byte sseFlag = hdr[8];

            var st = new XdecStats();
            bool perturbed = false;
            var mutated = new List<byte>(65536);
            Span<byte> physBytes = stackalloc byte[16];
            Span<uint> csFacts = stackalloc uint[13];

            for (uint lineNo = 0u; lineNo < (uint)listLines.Length; lineNo++)
            {
                string[] cols = listLines[lineNo].Split('\t');
                if (cols.Length < 2)
                    throw new XchkFormatException($"xdec list line {lineNo} has no specs.");

                string filePath = cols[0];
                byte[] fileBytes = File.ReadAllBytes(filePath);
                if (!Ktx2.TryParse(fileBytes, out Ktx2? ktx2, out Ktx2Error kerr) || ktx2 is null)
                    throw new XchkFormatException($"'{filePath}': C# KTX2 parse failed: {kerr}");

                var images = new List<Ktx2Image>((int)ktx2.ImageCount);
                uint levels = ktx2.Levels;
                uint layers = ktx2.Layers > 0u ? ktx2.Layers : 1u;
                uint faces = ktx2.Faces;
                for (uint l = 0u; l < levels; l++)
                {
                    for (uint y = 0u; y < layers; y++)
                    {
                        for (uint f = 0u; f < faces; f++)
                        {
                            if (!ktx2.TryGetImage(l, y, f, out Ktx2Image kimg, out Ktx2Error ierr))
                                throw new XchkFormatException($"'{filePath}': TryGetImage({l},{y},{f}) failed: {ierr}");
                            images.Add(kimg);
                        }
                    }
                }

                st.Files++;

                for (uint specIdx = 0u; specIdx < (uint)(cols.Length - 1); specIdx++)
                {
                    st.Variants++;
                    string spec = cols[specIdx + 1];

                    int startImg;
                    int endImg;
                    string ops;
                    if (string.Equals(spec, "-", StringComparison.Ordinal))
                    {
                        startImg = 0;
                        endImg = images.Count;
                        ops = "-";
                    }
                    else
                    {
                        int colon = spec.IndexOf(':');
                        if (colon <= 0)
                            throw new XchkFormatException($"xdec list line {lineNo}: bad spec '{spec}'.");
                        string idxStr = spec.Substring(0, colon);
                        if (!int.TryParse(idxStr, NumberStyles.None, CultureInfo.InvariantCulture, out int imgIndex)
                            || imgIndex < 0 || imgIndex >= images.Count)
                        {
                            throw new XchkFormatException($"xdec list line {lineNo}: image index out of range in spec '{spec}'.");
                        }
                        startImg = imgIndex;
                        endImg = imgIndex + 1;
                        ops = spec.Substring(colon + 1);
                    }

                    for (int ii = startImg; ii < endImg; ii++)
                    {
                        Ktx2Image img = images[ii];
                        mutated.Clear();
                        if (mutated.Capacity < img.Data.Length)
                            mutated.Capacity = img.Data.Length;
                        ReadOnlySpan<byte> origSpan = img.Span;
                        for (int k = 0; k < origSpan.Length; k++)
                            mutated.Add(origSpan[k]);

                        if (!ApplyOps(ops, mutated))
                            throw new XchkFormatException($"xdec list line {lineNo}: bad ops '{ops}' in spec '{spec}'.");

                        byte[] streamBytes = mutated.ToArray();
                        var exp = new ExpectedLayout(img.BlockWidth, img.BlockHeight, img.BlocksX, img.BlocksY);

                        bool serOk = TryDecodeSerial(streamBytes, in exp, out CsDecodedImage? serImg, out XuastcError serErr);
                        bool parOk = TryDecodeParallel(streamBytes, in exp, out CsDecodedImage? parImg, out XuastcError parErr);

                        bool pathsMatch;
                        if (serOk && parOk && serImg is not null && parImg is not null)
                            pathsMatch = CsImagesEqual(serImg, parImg);
                        else
                            pathsMatch = serOk == parOk;

                        if (!pathsMatch)
                        {
                            st.CsPathsDiffer++;
                            if (st.Printed < MaxReportedMismatches)
                            {
                                st.Printed++;
                                Console.Error.WriteLine(string.Format(
                                    CultureInfo.InvariantCulture,
                                    "MISMATCH kind=xdec file={0} spec={1} image={2}: C# serial ({3}) and parallel ({4}) results differ",
                                    filePath,
                                    spec,
                                    ii,
                                    serOk ? "ok" : serErr.Name,
                                    parOk ? "ok" : parErr.Name));
                            }
                        }

                        if (!TryReadXdecRecord(fs, out CppImageRecord? cpp) || cpp is null)
                            throw new XchkFormatException("XDEC stream ended early before matching all list records.");

                        if (cpp.Line != lineNo || cpp.Spec != specIdx || cpp.Image != (uint)ii)
                        {
                            throw new XchkFormatException(string.Format(
                                CultureInfo.InvariantCulture,
                                "XDEC stream desync: C++ record {0}.{1}.{2} vs expected {3}.{4}.{5}.",
                                cpp.Line,
                                cpp.Spec,
                                cpp.Image,
                                lineNo,
                                specIdx,
                                ii));
                        }

                        long recIdx = (long)st.Images;
                        st.Images++;

                        bool csOk = serOk;
                        CsDecodedImage? csImg = serImg;
                        XuastcError csErr = serErr;

                        // Negative mutation test hook (--perturb-rec N).
                        if (perturbRec >= 0 && recIdx == perturbRec)
                        {
                            perturbed = true;
                            if (csOk && csImg is not null && csImg.Blocks.Length > 0)
                            {
                                csImg.Blocks[0].PartitionId ^= 1;
                                csImg.Blocks[0].SolidColor[0] ^= 1;
                            }
                            else
                            {
                                csOk = !csOk;
                            }
                        }

                        // Verify side stream hashes (C++ C-zstd vs C# ZstdSharp).
                        DebugSideHash[] rsd = Level.DebugSideStreamHashes(streamBytes, ZstdSharpDecompressor.Instance);
                        if (rsd.Length != cpp.Sides.Length)
                        {
                            st.SideLayoutMismatch++;
                            if (st.Printed < MaxReportedMismatches)
                            {
                                st.Printed++;
                                Console.Error.WriteLine(string.Format(
                                    CultureInfo.InvariantCulture,
                                    "MISMATCH kind=xdec rec={0} file={1} spec={2} image={3}: side stream count C++={4} C#={5}",
                                    recIdx,
                                    filePath,
                                    spec,
                                    ii,
                                    cpp.Sides.Length,
                                    rsd.Length));
                            }
                            continue;
                        }

                        bool sidesEqual = true;
                        bool badNonZstdDiff = false;
                        for (int k = 0; k < rsd.Length; k++)
                        {
                            SideHash cSide = cpp.Sides[k];
                            var rSide = new SideHash(rsd[k].Zstd, rsd[k].Compressed, rsd[k].Decompressed);
                            if (!rSide.Equals(cSide))
                            {
                                sidesEqual = false;
                                if (rSide.Zstd != cSide.Zstd
                                    || rSide.Compressed != cSide.Compressed
                                    || (!rSide.Zstd && rSide.Decompressed != cSide.Decompressed))
                                {
                                    badNonZstdDiff = true;
                                }
                            }
                        }

                        if (!sidesEqual)
                        {
                            if (!corrupt || badNonZstdDiff)
                            {
                                st.SideLayoutMismatch++;
                                if (st.Printed < MaxReportedMismatches)
                                {
                                    st.Printed++;
                                    Console.Error.WriteLine(string.Format(
                                        CultureInfo.InvariantCulture,
                                        "MISMATCH kind=xdec rec={0} file={1} spec={2} image={3}: side stream hashes differ",
                                        recIdx,
                                        filePath,
                                        spec,
                                        ii));
                                }
                            }
                            else
                            {
                                st.ZstdDivergent++;
                            }
                            continue;
                        }

                        if (!csOk && !cpp.Ok)
                        {
                            st.AgreeReject++;
                            continue;
                        }

                        if (!csOk && cpp.Ok)
                        {
                            st.CppAcceptCsReject++;
                            if (st.Printed < MaxReportedMismatches)
                            {
                                st.Printed++;
                                Console.Error.WriteLine(string.Format(
                                    CultureInfo.InvariantCulture,
                                    "MISMATCH kind=xdec rec={0} file={1} spec={2} image={3}: C++ accepts, C# rejects: {4}",
                                    recIdx,
                                    filePath,
                                    spec,
                                    ii,
                                    csErr));
                            }
                            continue;
                        }

                        if (csOk && !cpp.Ok)
                        {
                            st.CppRejectCsAccept++;
                            if (st.Printed < MaxReportedMismatches)
                            {
                                st.Printed++;
                                Console.Error.WriteLine(string.Format(
                                    CultureInfo.InvariantCulture,
                                    "MISMATCH kind=xdec rec={0} file={1} spec={2} image={3}: C++ rejects, C# accepts",
                                    recIdx,
                                    filePath,
                                    spec,
                                    ii));
                            }
                            continue;
                        }

                        // Both accepted.
                        st.AgreeAccept++;
                        LevelInfo info = csImg!.Info;
                        LevelHeader h = info.Header;

                        uint synKey = info.Syntax;
                        st.BySyntax[synKey] = st.BySyntax.TryGetValue(synKey, out ulong synCnt) ? synCnt + 1ul : 1ul;

                        csFacts[0] = info.NumBlocksX;
                        csFacts[1] = info.NumBlocksY;
                        csFacts[2] = h.BlockWidth;
                        csFacts[3] = h.BlockHeight;
                        csFacts[4] = h.Width;
                        csFacts[5] = h.Height;
                        csFacts[6] = h.SrgbDecodeProfile ? 1u : 0u;
                        csFacts[7] = h.HasAlpha ? 1u : 0u;
                        csFacts[8] = h.IntQ;
                        csFacts[9] = info.NumStripes;
                        csFacts[10] = info.NumStripes;
                        csFacts[11] = info.StripeFlags;
                        csFacts[12] = info.Syntax;

                        bool factsOk = true;
                        for (int fi = 0; fi < 13; fi++)
                        {
                            if (cpp.Facts[fi] != csFacts[fi])
                            {
                                factsOk = false;
                                break;
                            }
                        }

                        if (!factsOk)
                        {
                            st.FactsMismatch++;
                            if (st.Printed < MaxReportedMismatches)
                            {
                                st.Printed++;
                                Console.Error.WriteLine(string.Format(
                                    CultureInfo.InvariantCulture,
                                    "MISMATCH kind=xdec rec={0} file={1} spec={2} image={3}: level facts differ",
                                    recIdx,
                                    filePath,
                                    spec,
                                    ii));
                            }
                            continue;
                        }

                        int numBlocks = csImg.Blocks.Length;
                        int nbxInt = (int)info.NumBlocksX;
                        for (int bi = 0; bi < numBlocks; bi++)
                        {
                            st.Blocks++;
                            ReadOnlySpan<byte> cb = cpp.Blocks.AsSpan(bi * RecBlockBytes, RecBlockBytes);
                            LogAstcBlock rb = csImg.Blocks[bi];
                            BlockMeta bm = csImg.Meta[bi];

                            string? diff = CompareBlock(cb, rb, bm, st, physBytes);
                            if (diff is not null && st.Printed < MaxReportedMismatches)
                            {
                                st.Printed++;
                                int bx = nbxInt > 0 ? bi % nbxInt : 0;
                                int by = nbxInt > 0 ? bi / nbxInt : 0;
                                Console.Error.WriteLine(string.Format(
                                    CultureInfo.InvariantCulture,
                                    "MISMATCH kind=xdec rec={0} file={1} spec={2} image={3} block=({4},{5}) coding={6}: {7}",
                                    recIdx,
                                    filePath,
                                    spec,
                                    ii,
                                    bx,
                                    by,
                                    FormatBlockCoding(bm.Coding),
                                    diff));
                            }
                        }
                    }
                }
            }

            if (TryReadXdecRecord(fs, out _))
                throw new XchkFormatException("XDEC stream has extra trailing records not in list.");

            ulong mm = st.TotalMismatches();
            Console.WriteLine(string.Format(
                CultureInfo.InvariantCulture,
                "XDEC-STATS files={0} variants={1} images={2} agree_accept={3} agree_reject={4} cpp_accept_cs_reject={5} cpp_reject_cs_accept={6} facts_mismatch={7} cs_paths_differ={8} side_mismatch={9} zstd_divergent={10} blocks={11} dct_blocks={12} dct_d0={13} dct_d1={14} dct_d2={15} dct_d3plus={16} sse={17}",
                st.Files,
                st.Variants,
                st.Images,
                st.AgreeAccept,
                st.AgreeReject,
                st.CppAcceptCsReject,
                st.CppRejectCsAccept,
                st.FactsMismatch,
                st.CsPathsDiffer,
                st.SideLayoutMismatch,
                st.ZstdDivergent,
                st.Blocks,
                st.DctBlocks,
                st.DctHist[0],
                st.DctHist[1],
                st.DctHist[2],
                st.DctHist[3],
                sseFlag));

            // Under --corrupt, only C++-vs-C# corrupt-stream verdict divergence is report-only:
            // C# serial-vs-parallel diffs, non-Zstd side layout mismatches, and --perturb-rec must still fail!
            ulong corruptMismatches = st.CsPathsDiffer + st.SideLayoutMismatch;
            if (perturbed)
                corruptMismatches = mm > 0ul ? mm : 1ul;
            ulong reportedMismatches = corrupt ? corruptMismatches : mm;
            bool pass = st.Images > 0 && reportedMismatches == 0ul;
            Console.WriteLine(string.Format(
                CultureInfo.InvariantCulture,
                "XCHECK-CS kind=xdec records={0} blocks={1} mismatches={2} status={3}",
                st.Images,
                st.Blocks,
                reportedMismatches,
                pass ? "PASS" : "FAIL"));

            return pass ? 0 : 1;
        }

        private static bool TryDecodeSerial(
            byte[] data,
            in ExpectedLayout exp,
            out CsDecodedImage? image,
            out XuastcError error)
        {
            image = null;
            if (!PreparedLevel.TryCreate(data, out PreparedLevel? prep, out error, expect: exp, maxBlocks: null, zstd: ZstdSharpDecompressor.Instance)
                || prep is null)
            {
                return false;
            }

            LevelInfo info = prep.Info;
            var sinks = new GridSink[prep.StripeRows.Count];
            for (int i = 0; i < sinks.Length; i++)
                sinks[i] = new GridSink(exp.NumBlocksX);

            if (!prep.TryDecodeWithSinks(threads: 1, sinks, out error))
                return false;

            ulong nU64 = (ulong)info.NumBlocksX * (ulong)info.NumBlocksY;
            if (nU64 > (ulong)int.MaxValue)
            {
                error = XuastcError.OutOfMemory();
                return false;
            }
            int n = (int)nU64;
            var blocks = new LogAstcBlock[n];
            var meta = new BlockMeta[n];
            var seen = new bool[n];

            for (int si = 0; si < sinks.Length; si++)
            {
                GridSink s = sinks[si];
                for (int i = 0; i < s.Seen.Count; i++)
                {
                    if (!s.Seen[i])
                        continue;
                    if (i >= n || seen[i] || s.Blocks[i] is null)
                    {
                        error = XuastcError.Internal("sink: block outside the level or delivered twice");
                        return false;
                    }
                    seen[i] = true;
                    blocks[i] = s.Blocks[i]!;
                    meta[i] = s.Meta[i];
                }
            }

            for (int i = 0; i < n; i++)
            {
                if (!seen[i])
                {
                    error = XuastcError.Internal("sink: not every block delivered");
                    return false;
                }
            }

            image = new CsDecodedImage(info, blocks, meta);
            error = XuastcError.Ok;
            return true;
        }

        private static bool TryDecodeParallel(
            byte[] data,
            in ExpectedLayout exp,
            out CsDecodedImage? image,
            out XuastcError error)
        {
            image = null;
            if (!PreparedLevel.TryCreate(data, out PreparedLevel? prep, out error, expect: exp, maxBlocks: null, zstd: ZstdSharpDecompressor.Instance)
                || prep is null)
            {
                return false;
            }
            if (!prep.TryDecodeBlocks(threads: 0, out DecodedLevel? decoded, out error) || decoded is null)
                return false;

            image = new CsDecodedImage(decoded.Info, decoded.Blocks, decoded.Meta);
            error = XuastcError.Ok;
            return true;
        }

        private static bool CsImagesEqual(CsDecodedImage a, CsDecodedImage b)
        {
            if (!a.Info.Equals(b.Info) || a.Meta.Length != b.Meta.Length || a.Blocks.Length != b.Blocks.Length)
                return false;
            for (int i = 0; i < a.Meta.Length; i++)
            {
                if (!a.Meta[i].Equals(b.Meta[i]))
                    return false;
            }
            for (int i = 0; i < a.Blocks.Length; i++)
            {
                LogAstcBlock x = a.Blocks[i];
                LogAstcBlock y = b.Blocks[i];
                if (!x.Equals(y)
                    || !x.Weights.AsSpan().SequenceEqual(y.Weights)
                    || !x.SolidColor.AsSpan().SequenceEqual(y.SolidColor))
                {
                    return false;
                }
            }
            return true;
        }

        private static string? CompareBlock(
            ReadOnlySpan<byte> cb,
            LogAstcBlock rb,
            BlockMeta meta,
            XdecStats st,
            Span<byte> physBytes)
        {
            string? first = null;
            void RecordBad(string field, string detail)
            {
                st.FieldMismatch[field] = st.FieldMismatch.TryGetValue(field, out ulong cnt) ? cnt + 1ul : 1ul;
                if (first is null)
                    first = string.Format(CultureInfo.InvariantCulture, "{0}: {1}", field, detail);
            }

            byte cflags = cb[0];
            byte rflags = unchecked((byte)(
                (rb.ErrorFlag ? 1 : 0)
                | (rb.SolidColorFlagLdr ? 2 : 0)
                | (rb.SolidColorFlagHdr ? 4 : 0)
                | (rb.DualPlane ? 8 : 0)
                | (rb.UsesSuboptimalCemEncoding ? 16 : 0)));

            if (cflags != rflags)
            {
                RecordBad("flags", string.Format(CultureInfo.InvariantCulture, "C++ 0x{0:X2} C# 0x{1:X2}", cflags, rflags));
                return first;
            }

            if (cb[1] != rb.UserMode)
                RecordBad("user_mode", string.Format(CultureInfo.InvariantCulture, "{0} vs {1}", cb[1], rb.UserMode));

            bool solid = (cflags & 6) != 0;
            if (solid)
            {
                for (int k = 0; k < 4; k++)
                {
                    ushort cVal = BinaryPrimitives.ReadUInt16LittleEndian(cb.Slice(14 + 2 * k, 2));
                    if (cVal != rb.SolidColor[k])
                    {
                        RecordBad("solid_color", string.Format(CultureInfo.InvariantCulture, "ch {0}: {1} vs {2}", k, cVal, rb.SolidColor[k]));
                        break;
                    }
                }
            }
            else
            {
                bool cfgOk = true;
                if (cb[2] != rb.GridWidth) { RecordBad("grid_width", string.Format(CultureInfo.InvariantCulture, "{0} vs {1}", cb[2], rb.GridWidth)); cfgOk = false; }
                if (cb[3] != rb.GridHeight) { RecordBad("grid_height", string.Format(CultureInfo.InvariantCulture, "{0} vs {1}", cb[3], rb.GridHeight)); cfgOk = false; }
                if (cb[4] != rb.WeightIseRange) { RecordBad("weight_ise_range", string.Format(CultureInfo.InvariantCulture, "{0} vs {1}", cb[4], rb.WeightIseRange)); cfgOk = false; }
                if (cb[5] != rb.EndpointIseRange) { RecordBad("endpoint_ise_range", string.Format(CultureInfo.InvariantCulture, "{0} vs {1}", cb[5], rb.EndpointIseRange)); cfgOk = false; }
                if (cb[6] != rb.ColorComponentSelector) { RecordBad("ccs", string.Format(CultureInfo.InvariantCulture, "{0} vs {1}", cb[6], rb.ColorComponentSelector)); cfgOk = false; }
                if (cb[7] != rb.NumPartitions) { RecordBad("num_partitions", string.Format(CultureInfo.InvariantCulture, "{0} vs {1}", cb[7], rb.NumPartitions)); cfgOk = false; }

                ushort cPartId = BinaryPrimitives.ReadUInt16LittleEndian(cb.Slice(8, 2));
                if (cPartId != rb.PartitionId)
                    RecordBad("partition_id", string.Format(CultureInfo.InvariantCulture, "{0} vs {1}", cPartId, rb.PartitionId));

                if (!cb.Slice(10, 4).SequenceEqual(rb.ColorEndpointModes.AsSpan(0, 4)))
                {
                    RecordBad("cems", string.Format(
                        CultureInfo.InvariantCulture,
                        "[{0},{1},{2},{3}] vs [{4},{5},{6},{7}]",
                        cb[10], cb[11], cb[12], cb[13],
                        rb.ColorEndpointModes[0], rb.ColorEndpointModes[1], rb.ColorEndpointModes[2], rb.ColorEndpointModes[3]));
                    cfgOk = false;
                }

                if (!cfgOk)
                    return first;

                int ne = Math.Min((int)(AstcConstants.GetNumCemValues(rb.ColorEndpointModes[0]) * rb.NumPartitions), 18);
                if (!cb.Slice(22, ne).SequenceEqual(rb.Endpoints.AsSpan(0, ne)))
                    RecordBad("endpoints", string.Format(CultureInfo.InvariantCulture, "{0} endpoint values differ", ne));

                int planes = rb.DualPlane ? 2 : 1;
                int nw = Math.Min(rb.GridWidth * rb.GridHeight * planes, 64);
                ReadOnlySpan<byte> cw = cb.Slice(40, nw);
                ReadOnlySpan<byte> rw = rb.Weights.AsSpan(0, nw);
                bool weightsEqual = cw.SequenceEqual(rw);

                if (meta.Dct)
                {
                    st.DctBlocks++;
                    DequantTable? tab = AstcTables.G_DEQUANT_TABLES.GetWeightTab(rb.WeightIseRange);
                    for (int i = 0; i < nw; i++)
                    {
                        int cr = (tab is not null && cw[i] < tab.IseToRank.Length) ? tab.IseToRank[cw[i]] : cw[i];
                        int rr = (tab is not null && rw[i] < tab.IseToRank.Length) ? tab.IseToRank[rw[i]] : rw[i];
                        int d = Math.Abs(cr - rr);
                        int bucket = d < 3 ? d : 3;
                        st.DctHist[bucket]++;
                        st.DctWeights++;
                        if (d >= 2)
                            st.WarnD2Plus++;
                    }
                }

                if (!weightsEqual)
                    RecordBad(meta.Dct ? "dct_weights" : "weights", string.Format(CultureInfo.InvariantCulture, "{0} weights differ", nw));
            }

            // Streamlined packer status and 16 physical ASTC bytes (gated bit-exact for all blocks).
            AstcError packErr = Pack.PackAstcBlockXuastcLdrInternal(rb, out AstcBlock phys, out _);
            bool csPackOk = packErr == AstcError.None;
            bool cppPackOk = cb[104] != 0;
            if (cppPackOk != csPackOk)
            {
                RecordBad("pack_status", string.Format(CultureInfo.InvariantCulture, "C++ {0} C# {1}", cppPackOk ? 1 : 0, csPackOk ? 1 : 0));
            }
            else if (csPackOk)
            {
                phys.CopyTo(physBytes);
                if (!cb.Slice(105, 16).SequenceEqual(physBytes))
                    RecordBad("phys", "16-byte physical ASTC block differs");
            }

            return first;
        }

        private static bool TryReadXdecRecord(Stream stream, out CppImageRecord? record)
        {
            record = null;
            Span<byte> tagBuf = stackalloc byte[1];
            ReadExact(stream, tagBuf, "XDEC record tag");
            byte tag = tagBuf[0];

            if (tag == (byte)'E')
            {
                Span<byte> extra = stackalloc byte[1];
                if (stream.Read(extra) != 0)
                    throw new XchkFormatException("XDEC stream has trailing bytes after end tag.");
                return false;
            }

            if (tag != (byte)'R')
                throw new XchkFormatException($"XDEC stream: bad record tag 0x{tag:X2}.");

            Span<byte> metaBuf = stackalloc byte[14];
            ReadExact(stream, metaBuf, "XDEC record header");
            uint line = BinaryPrimitives.ReadUInt32LittleEndian(metaBuf.Slice(0, 4));
            uint spec = BinaryPrimitives.ReadUInt32LittleEndian(metaBuf.Slice(4, 4));
            uint image = BinaryPrimitives.ReadUInt32LittleEndian(metaBuf.Slice(8, 4));
            byte okByte = metaBuf[12];
            if (okByte > 1)
                throw new XchkFormatException($"XDEC stream: invalid ok byte {okByte}.");
            byte numSides = metaBuf[13];

            SideHash[] sides = numSides > 0 ? new SideHash[numSides] : Array.Empty<SideHash>();
            Span<byte> sideBuf = stackalloc byte[17];
            for (int k = 0; k < numSides; k++)
            {
                ReadExact(stream, sideBuf, "XDEC side hash");
                bool z = sideBuf[0] != 0;
                ulong comp = BinaryPrimitives.ReadUInt64LittleEndian(sideBuf.Slice(1, 8));
                ulong decomp = BinaryPrimitives.ReadUInt64LittleEndian(sideBuf.Slice(9, 8));
                sides[k] = new SideHash(z, comp, decomp);
            }

            uint[] facts = new uint[13];
            byte[] blocks = Array.Empty<byte>();
            if (okByte != 0)
            {
                Span<byte> factsBuf = stackalloc byte[43];
                ReadExact(stream, factsBuf, "XDEC level facts");
                for (int i = 0; i < 6; i++)
                    facts[i] = BinaryPrimitives.ReadUInt32LittleEndian(factsBuf.Slice(i * 4, 4));
                facts[6] = factsBuf[24];
                facts[7] = factsBuf[25];
                for (int i = 0; i < 4; i++)
                    facts[8 + i] = BinaryPrimitives.ReadUInt32LittleEndian(factsBuf.Slice(26 + i * 4, 4));
                facts[12] = factsBuf[42];

                ulong blockCount = (ulong)facts[0] * (ulong)facts[1];
                if (blockCount > (ulong)int.MaxValue / (ulong)RecBlockBytes)
                    throw new XchkFormatException($"XDEC stream: block count overflow ({facts[0]}x{facts[1]}).");
                int byteLen = (int)(blockCount * (ulong)RecBlockBytes);
                blocks = byteLen > 0 ? new byte[byteLen] : Array.Empty<byte>();
                if (byteLen > 0)
                    ReadExact(stream, blocks, "XDEC block payload");
            }

            record = new CppImageRecord(line, spec, image, okByte != 0, sides, facts, blocks);
            return true;
        }

        private static string FormatBlockCoding(BlockCoding coding)
        {
            switch (coding)
            {
                case BlockCoding.Solid: return "Solid";
                case BlockCoding.Raw: return "Raw";
                case BlockCoding.ReuseLeft: return "ReuseLeft";
                case BlockCoding.ReuseUp: return "ReuseUp";
                case BlockCoding.ReuseDiag: return "ReuseDiag";
                case BlockCoding.Run: return "Run";
                default: return "Unknown";
            }
        }

        // =========================================================================================
        // 2. e2e-dump <file.ktx2> --out-dir <dir> [--threads N]
        // =========================================================================================

        private sealed class E2eImageRec
        {
            public uint Level;
            public uint Layer;
            public uint Face;
            public uint OrigW;
            public uint OrigH;
            public uint Nbx;
            public uint Nby;
            public bool AlphaFlag;
            public ulong DataOfs;
            public ulong DataLen;
            public int Syntax = -1;
            public uint NumStripes = 1u;
            public bool Primed;
            public bool StripesValid;
            public bool PrimingApplies;
            public bool WillDeblockDefault;
            public string DefaultIs = string.Empty;
            public bool DbEqualsNodb;
            public string BaseName = string.Empty;
            public bool Ok;
            public string Err = string.Empty;
        }

        public static int RunE2eDump(string[] args)
        {
            string? inputPath = null;
            string? outDir = null;
            int threads = 1;

            for (int i = 1; i < args.Length; i++)
            {
                string a = args[i];
                if (string.Equals(a, "--out-dir", StringComparison.Ordinal))
                {
                    if (i + 1 >= args.Length)
                    {
                        Console.Error.WriteLine("error: e2e-dump --out-dir requires a directory argument");
                        return 2;
                    }
                    outDir = args[++i];
                }
                else if (string.Equals(a, "--in", StringComparison.Ordinal))
                {
                    if (i + 1 >= args.Length)
                    {
                        Console.Error.WriteLine("error: e2e-dump --in requires a file path argument");
                        return 2;
                    }
                    inputPath = args[++i];
                }
                else if (string.Equals(a, "--threads", StringComparison.Ordinal))
                {
                    if (i + 1 >= args.Length || !int.TryParse(args[i + 1], NumberStyles.None, CultureInfo.InvariantCulture, out threads))
                    {
                        Console.Error.WriteLine("error: e2e-dump --threads requires a non-negative integer argument");
                        return 2;
                    }
                    i++;
                }
                else if (a.StartsWith('-') || inputPath is not null)
                {
                    Console.Error.WriteLine($"error: e2e-dump unexpected argument '{a}'");
                    return 2;
                }
                else
                {
                    inputPath = a;
                }
            }

            if (string.IsNullOrEmpty(inputPath) || string.IsNullOrEmpty(outDir))
            {
                Console.Error.WriteLine("usage: BasisUniversal.Xcheck e2e-dump <file.ktx2> --out-dir <dir> [--threads N]");
                return 2;
            }

            byte[] data;
            try
            {
                data = File.ReadAllBytes(inputPath!);
                Directory.CreateDirectory(outDir!);
            }
            catch (IOException ex)
            {
                Console.Error.WriteLine($"error: e2e-dump I/O failure: {ex.Message}");
                return 2;
            }
            catch (UnauthorizedAccessException ex)
            {
                Console.Error.WriteLine($"error: e2e-dump access failure: {ex.Message}");
                return 2;
            }

            string fileErr = string.Empty;
            var imgs = new List<E2eImageRec>();
            bool opened = XuastcDecoder.TryOpen(data, out XuastcDecoder? dec, out DecodeError openErr, zstd: ZstdSharpDecompressor.Instance);
            if (!opened || dec is null)
            {
                fileErr = "init";
                Console.Error.WriteLine($"e2e-dump: {openErr}");
            }

            bool fileOk = opened && dec is not null;
            if (dec is not null)
            {
                Ktx2 k = dec.Ktx2;
                DecodeParams baseParams = DecodeParams.CreateDefault().WithThreads(threads);

                foreach ((uint l, uint y, uint f) in dec.GetImageIds())
                {
                    var r = new E2eImageRec
                    {
                        Level = l,
                        Layer = y,
                        Face = f,
                        BaseName = string.Format(CultureInfo.InvariantCulture, "L{0}_Y{1}_F{2}", l, y, f),
                        Syntax = -1,
                        NumStripes = 1u,
                    };

                    if (!k.TryGetImage(l, y, f, out Ktx2Image kimg, out _))
                    {
                        r.Err = "image_level_info";
                        imgs.Add(r);
                        fileOk = false;
                        continue;
                    }

                    r.OrigW = kimg.Width;
                    r.OrigH = kimg.Height;
                    r.Nbx = kimg.BlocksX;
                    r.Nby = kimg.BlocksY;
                    r.AlphaFlag = k.HasAlpha;
                    r.DataOfs = kimg.FileOffset;
                    r.DataLen = (ulong)(uint)kimg.Data.Length;
                    r.Syntax = kimg.Data.Length > 0 ? (int)kimg.Span[0] : -1;

                    if (dec.TryInspect(l, y, f, out LevelInfo inspectInfo, out _))
                    {
                        r.NumStripes = inspectInfo.NumStripes;
                        r.Primed = (inspectInfo.StripeFlags & 1u) != 0u;
                        r.StripesValid = true;
                        r.PrimingApplies = r.Syntax != 2 && r.Syntax != 5;
                    }

                    r.WillDeblockDefault = dec.WillDeblock(Deblocking.FileDefault);

                    // 1. Native ASTC passthrough.
                    if (!dec.TryDecodeAstc(l, y, f, in baseParams, out AstcImage? astcImg, out DecodeError astcErr)
                        || astcImg is null)
                    {
                        Console.Error.WriteLine($"e2e-dump: {astcErr}");
                        r.Err = "transcode_astc";
                        imgs.Add(r);
                        fileOk = false;
                        continue;
                    }

                    if (!AstcFile.TryCreate(
                            unchecked((byte)astcImg.BlockWidth),
                            unchecked((byte)astcImg.BlockHeight),
                            astcImg.Width,
                            astcImg.Height,
                            astcImg.Blocks,
                            out AstcFile? astcFile,
                            out AstcFileError afErr)
                        || astcFile is null)
                    {
                        Console.Error.WriteLine($"error: e2e-dump failed to build .astc for {r.BaseName}: {afErr}");
                        return 2;
                    }

                    string astcPath = Path.Combine(outDir!, r.BaseName + ".astc");
                    if (!TryWriteBytes(astcPath, astcFile.ToBytes()))
                        return 2;

                    // 2. RGBA8 with deblocking ForceOn, ForceOff, and FileDefault.
                    DecodeParams pDb = baseParams.WithDeblocking(Deblocking.ForceOn);
                    DecodeParams pNoDb = baseParams.WithDeblocking(Deblocking.ForceOff);
                    DecodeParams pDef = baseParams.WithDeblocking(Deblocking.FileDefault);

                    if (!dec.TryDecodeRgba8(l, y, f, in pDb, out Rgba8Image? dbImg, out DecodeError dbErr) || dbImg is null)
                    {
                        Console.Error.WriteLine($"e2e-dump: {dbErr}");
                        r.Err = "transcode_rgba_db";
                        imgs.Add(r);
                        fileOk = false;
                        continue;
                    }
                    if (!dec.TryDecodeRgba8(l, y, f, in pNoDb, out Rgba8Image? nodbImg, out DecodeError nodbErr) || nodbImg is null)
                    {
                        Console.Error.WriteLine($"e2e-dump: {nodbErr}");
                        r.Err = "transcode_rgba_nodb";
                        imgs.Add(r);
                        fileOk = false;
                        continue;
                    }
                    if (!dec.TryDecodeRgba8(l, y, f, in pDef, out Rgba8Image? defImg, out DecodeError defErr) || defImg is null)
                    {
                        Console.Error.WriteLine($"e2e-dump: {defErr}");
                        r.Err = "transcode_rgba_default";
                        imgs.Add(r);
                        fileOk = false;
                        continue;
                    }

                    bool defIsDb = defImg.Pixels.AsSpan().SequenceEqual(dbImg.Pixels);
                    bool defIsNoDb = defImg.Pixels.AsSpan().SequenceEqual(nodbImg.Pixels);
                    r.DbEqualsNodb = dbImg.Pixels.AsSpan().SequenceEqual(nodbImg.Pixels);
                    r.DefaultIs = (defIsDb && defIsNoDb)
                        ? "both"
                        : (defIsDb ? "db" : (defIsNoDb ? "nodb" : "neither"));

                    if (!PngWriter.TryEncodePng(dbImg.Width, dbImg.Height, PngColor.Rgba8, dbImg.Pixels, out byte[] dbPng, out PngError dbPngErr))
                    {
                        Console.Error.WriteLine($"error: e2e-dump PNG encode failed for {r.BaseName}_db.png: {dbPngErr}");
                        return 2;
                    }
                    if (!PngWriter.TryEncodePng(nodbImg.Width, nodbImg.Height, PngColor.Rgba8, nodbImg.Pixels, out byte[] nodbPng, out PngError nodbPngErr))
                    {
                        Console.Error.WriteLine($"error: e2e-dump PNG encode failed for {r.BaseName}_nodb.png: {nodbPngErr}");
                        return 2;
                    }

                    if (!TryWriteBytes(Path.Combine(outDir!, r.BaseName + "_db.png"), dbPng)
                        || !TryWriteBytes(Path.Combine(outDir!, r.BaseName + "_nodb.png"), nodbPng))
                    {
                        return 2;
                    }

                    r.Ok = true;
                    imgs.Add(r);
                }
            }

            string json = BuildInfoJson(dec, data.Length, fileOk, fileErr, imgs);
            if (!TryWriteBytes(Path.Combine(outDir!, "info.json"), Utf8NoBom.GetBytes(json)))
                return 2;

            return fileOk ? 0 : 1;
        }

        private static string BuildInfoJson(
            XuastcDecoder? dec,
            int fileSize,
            bool ok,
            string fileErr,
            List<E2eImageRec> imgs)
        {
            var sb = new StringBuilder(1024);
            sb.Append("{\n");
            sb.Append("  \"tool\": \"BasisUniversal.Xcheck\",\n");
            sb.Append("  \"ok\": ").Append(BoolJson(ok)).Append(",\n");
            sb.Append("  \"error\": ");
            AppendJsonString(sb, fileErr);
            sb.Append(",\n");
            sb.AppendFormat(CultureInfo.InvariantCulture, "  \"file_size\": {0},\n", fileSize);

            if (dec is null)
            {
                sb.Append("  \"images\": []\n}\n");
                return sb.ToString();
            }

            Ktx2 k = dec.Ktx2;
            sb.AppendFormat(
                CultureInfo.InvariantCulture,
                "  \"width\": {0}, \"height\": {1}, \"levels\": {2}, \"layers\": {3}, \"faces\": {4},\n",
                k.Width,
                k.Height,
                k.Levels,
                k.Layers,
                k.Faces);
            sb.AppendFormat(
                CultureInfo.InvariantCulture,
                "  \"block_width\": {0}, \"block_height\": {1},\n",
                k.BlockWidth,
                k.BlockHeight);
            sb.AppendFormat(
                CultureInfo.InvariantCulture,
                "  \"vk_format\": {0}, \"dfd_transfer_func\": {1}, \"dfd_srgb\": {2}, \"has_alpha\": {3},\n",
                k.VkFormat,
                k.DfdTransferFunc,
                BoolJson(k.IsSrgb),
                k.HasAlpha ? 1u : 0u);
            sb.AppendFormat(
                CultureInfo.InvariantCulture,
                "  \"deblock_filter_index\": {0},\n",
                k.DeblockingFilterIndex);
            sb.AppendFormat(
                CultureInfo.InvariantCulture,
                "  \"supercompression_scheme\": {0},\n",
                k.SupercompressionScheme);

            sb.Append("  \"key_values\": {");
            IReadOnlyList<Ktx2KeyValue> kvs = k.KeyValues;
            for (int i = 0; i < kvs.Count; i++)
            {
                if (i > 0)
                    sb.Append(", ");
                AppendJsonString(sb, FormatKvText(kvs[i].Key.Span));
                sb.Append(": ");
                AppendJsonString(sb, FormatKvText(kvs[i].Value.Span));
            }
            sb.Append("},\n  \"images\": [\n");

            for (int i = 0; i < imgs.Count; i++)
            {
                E2eImageRec r = imgs[i];
                sb.Append("    {\"level\": ");
                sb.AppendFormat(
                    CultureInfo.InvariantCulture,
                    "{0}, \"layer\": {1}, \"face\": {2}, \"base\": ",
                    r.Level,
                    r.Layer,
                    r.Face);
                AppendJsonString(sb, r.BaseName);
                sb.Append(", \"ok\": ").Append(BoolJson(r.Ok)).Append(", \"error\": ");
                AppendJsonString(sb, r.Err);
                sb.AppendFormat(
                    CultureInfo.InvariantCulture,
                    ", \"orig_width\": {0}, \"orig_height\": {1}, \"num_blocks_x\": {2}, \"num_blocks_y\": {3}, \"alpha_flag\": {4}",
                    r.OrigW,
                    r.OrigH,
                    r.Nbx,
                    r.Nby,
                    BoolJson(r.AlphaFlag));
                sb.AppendFormat(
                    CultureInfo.InvariantCulture,
                    ", \"data_offset\": {0}, \"data_length\": {1}, \"syntax\": {2}, \"num_stripes\": {3}, \"stripes_valid\": {4}, \"primed\": {5}, \"priming_applies\": {6}",
                    r.DataOfs,
                    r.DataLen,
                    r.Syntax,
                    r.NumStripes,
                    BoolJson(r.StripesValid),
                    BoolJson(r.Primed),
                    BoolJson(r.PrimingApplies));
                sb.Append(", \"will_deblock_default\": ").Append(BoolJson(r.WillDeblockDefault));
                sb.Append(", \"default_is\": ");
                AppendJsonString(sb, r.DefaultIs);
                sb.Append(", \"db_equals_nodb\": ").Append(BoolJson(r.DbEqualsNodb)).Append('}');
                sb.Append(i + 1 < imgs.Count ? ",\n" : "\n");
            }

            sb.Append("  ]\n}\n");
            return sb.ToString();
        }

        private static string BoolJson(bool v) => v ? "true" : "false";

        private static string FormatKvText(ReadOnlySpan<byte> bytes)
        {
            int end = bytes.Length;
            while (end > 0 && bytes[end - 1] == 0)
                end--;
            ReadOnlySpan<byte> trimmed = bytes.Slice(0, end);
            bool printable = true;
            for (int i = 0; i < trimmed.Length; i++)
            {
                if (trimmed[i] < 0x20 || trimmed[i] > 0x7E)
                {
                    printable = false;
                    break;
                }
            }
            if (printable)
            {
                var sb = new StringBuilder(trimmed.Length);
                for (int i = 0; i < trimmed.Length; i++)
                    sb.Append((char)trimmed[i]);
                return sb.ToString();
            }
            else
            {
                var sb = new StringBuilder(4 + trimmed.Length * 2);
                sb.Append("hex:");
                for (int i = 0; i < trimmed.Length; i++)
                    sb.AppendFormat(CultureInfo.InvariantCulture, "{0:x2}", trimmed[i]);
                return sb.ToString();
            }
        }

        private static void AppendJsonString(StringBuilder sb, string value)
        {
            sb.Append('"');
            for (int i = 0; i < value.Length; i++)
            {
                char c = value[i];
                if (c == '"' || c == '\\')
                {
                    sb.Append('\\');
                    sb.Append(c);
                }
                else if (c < 0x20)
                {
                    sb.AppendFormat(CultureInfo.InvariantCulture, "\\u{0:x4}", (int)c);
                }
                else
                {
                    sb.Append(c);
                }
            }
            sb.Append('"');
        }

        // =========================================================================================
        // 3. bc7-transcode --in <file.ktx2> --out <txt> [--save-dir <dir>] [--threads N]
        // =========================================================================================

        public static int RunBc7Transcode(string[] args)
        {
            string? inputPath = null;
            string? outPath = null;
            string? saveDir = null;
            int threads = 1;

            for (int i = 1; i < args.Length; i++)
            {
                string a = args[i];
                if (string.Equals(a, "--in", StringComparison.Ordinal))
                {
                    if (i + 1 >= args.Length)
                    {
                        Console.Error.WriteLine("error: bc7-transcode --in requires a file path argument");
                        return 2;
                    }
                    inputPath = args[++i];
                }
                else if (string.Equals(a, "--out", StringComparison.Ordinal))
                {
                    if (i + 1 >= args.Length)
                    {
                        Console.Error.WriteLine("error: bc7-transcode --out requires a file path argument");
                        return 2;
                    }
                    outPath = args[++i];
                }
                else if (string.Equals(a, "--save-dir", StringComparison.Ordinal))
                {
                    if (i + 1 >= args.Length)
                    {
                        Console.Error.WriteLine("error: bc7-transcode --save-dir requires a directory argument");
                        return 2;
                    }
                    saveDir = args[++i];
                }
                else if (string.Equals(a, "--threads", StringComparison.Ordinal))
                {
                    if (i + 1 >= args.Length || !int.TryParse(args[i + 1], NumberStyles.None, CultureInfo.InvariantCulture, out threads))
                    {
                        Console.Error.WriteLine("error: bc7-transcode --threads requires a non-negative integer argument");
                        return 2;
                    }
                    i++;
                }
                else
                {
                    Console.Error.WriteLine($"error: bc7-transcode unexpected argument '{a}'");
                    return 2;
                }
            }

            if (string.IsNullOrEmpty(inputPath) || string.IsNullOrEmpty(outPath))
            {
                Console.Error.WriteLine("usage: BasisUniversal.Xcheck bc7-transcode --in <file.ktx2> --out <txt> [--save-dir <dir>] [--threads N]");
                return 2;
            }

            byte[] data;
            try
            {
                data = File.ReadAllBytes(inputPath!);
                if (!string.IsNullOrEmpty(saveDir))
                    Directory.CreateDirectory(saveDir!);
            }
            catch (IOException ex)
            {
                Console.Error.WriteLine($"error: bc7-transcode I/O failure: {ex.Message}");
                return 2;
            }
            catch (UnauthorizedAccessException ex)
            {
                Console.Error.WriteLine($"error: bc7-transcode access failure: {ex.Message}");
                return 2;
            }

            var text = new StringBuilder(1024);
            int rc = 0;

            if (!XuastcDecoder.TryOpen(data, out XuastcDecoder? dec, out DecodeError openErr, zstd: ZstdSharpDecompressor.Instance)
                || dec is null)
            {
                text.Append("ERROR ").Append(openErr).Append('\n');
                rc = 1;
            }
            else
            {
                foreach ((uint l, uint y, uint f) in dec.GetImageIds())
                {
                    for (uint combo = 0u; combo < Bc7NumTranscodeCombos; combo++)
                    {
                        Deblocking deblocking = (combo % 3u) switch
                        {
                            0u => Deblocking.FileDefault,
                            1u => Deblocking.ForceOn,
                            _ => Deblocking.ForceOff,
                        };
                        bool highQuality = ((combo / 3u) & 1u) != 0u;
                        bool exactOpaqueAlpha = (combo / 6u) != 0u;

                        DecodeParams p = DecodeParams.CreateDefault()
                            .WithDeblocking(deblocking)
                            .WithThreads(threads)
                            .WithBc7HighQuality(highQuality)
                            .WithBc7ExactOpaqueAlpha(exactOpaqueAlpha);

                        if (dec.TryDecodeBc7(l, y, f, in p, out Bc7Image? bc7, out _) && bc7 is not null)
                        {
                            ulong hash = Fnv1a64(Fnv1a64Offset, bc7.Blocks);
                            text.AppendFormat(
                                CultureInfo.InvariantCulture,
                                "L{0} Y{1} F{2} c{3} {4}x{5} {6}x{7} {8:x16}\n",
                                l,
                                y,
                                f,
                                combo,
                                bc7.Width,
                                bc7.Height,
                                bc7.NumBlocksX,
                                bc7.NumBlocksY,
                                hash);

                            if (!string.IsNullOrEmpty(saveDir))
                            {
                                string bc7File = Path.Combine(
                                    saveDir!,
                                    string.Format(CultureInfo.InvariantCulture, "L{0}_Y{1}_F{2}_c{3}.bc7", l, y, f, combo));
                                if (!TryWriteBytes(bc7File, bc7.Blocks))
                                    return 2;
                            }
                        }
                        else
                        {
                            text.AppendFormat(
                                CultureInfo.InvariantCulture,
                                "L{0} Y{1} F{2} c{3} ERROR transcode_bc7\n",
                                l,
                                y,
                                f,
                                combo);
                            rc = 1;
                        }
                    }
                }
            }

            byte[] outBytes = Utf8NoBom.GetBytes(text.ToString());
            if (string.Equals(outPath, "-", StringComparison.Ordinal))
            {
                try
                {
                    using Stream stdout = Console.OpenStandardOutput();
                    stdout.Write(outBytes, 0, outBytes.Length);
                    stdout.Flush();
                }
                catch (IOException ex)
                {
                    Console.Error.WriteLine($"error: bc7-transcode stdout write failure: {ex.Message}");
                    return 2;
                }
            }
            else if (!TryWriteBytes(outPath!, outBytes))
            {
                return 2;
            }

            return rc;
        }

        // =========================================================================================
        // Shared utilities
        // =========================================================================================

        private static ulong Fnv1a64(ulong h, ReadOnlySpan<byte> bytes)
        {
            unchecked
            {
                for (int i = 0; i < bytes.Length; i++)
                {
                    h ^= bytes[i];
                    h *= Fnv1a64Prime;
                }
                return h;
            }
        }

        private static bool TryWriteBytes(string path, byte[] bytes)
        {
            try
            {
                File.WriteAllBytes(path, bytes);
                return true;
            }
            catch (IOException ex)
            {
                Console.Error.WriteLine($"error: cannot write '{path}': {ex.Message}");
                return false;
            }
            catch (UnauthorizedAccessException ex)
            {
                Console.Error.WriteLine($"error: cannot write '{path}': {ex.Message}");
                return false;
            }
        }

        private static void ReadExact(Stream stream, Span<byte> dst, string context)
        {
            int offset = 0;
            while (offset < dst.Length)
            {
                int n = stream.Read(dst.Slice(offset));
                if (n == 0)
                    throw new XchkFormatException($"Truncated {context} (unexpected EOF).");
                offset += n;
            }
        }

        private static string ResolveListPath(string dumpPath, string? explicitListPath)
        {
            if (!string.IsNullOrEmpty(explicitListPath))
                return explicitListPath!;

            string withListExt = dumpPath + ".list";
            if (File.Exists(withListExt))
                return withListExt;

            string changedExt = Path.ChangeExtension(dumpPath, ".list");
            if (!string.Equals(changedExt, dumpPath, StringComparison.Ordinal) && File.Exists(changedExt))
                return changedExt;

            string? dir = Path.GetDirectoryName(dumpPath);
            string siblingList = string.IsNullOrEmpty(dir) ? "list.txt" : Path.Combine(dir, "list.txt");
            if (File.Exists(siblingList))
                return siblingList;

            throw new XchkFormatException(
                $"verify-xdec requires the input list file used to generate '{dumpPath}'. Pass --list <list.txt> (or place a companion '{withListExt}' / '{siblingList}').");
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

        /// <summary>
        /// Applies an <c>xchk_ktx2::apply_ops</c> mutation spec (<c>-</c>, or <c>+</c>-joined
        /// <c>tN</c>, <c>xO.V</c>, <c>wO.V</c>, <c>iO.N</c>).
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
                        return false;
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
    }
}
