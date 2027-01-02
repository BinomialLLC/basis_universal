// TexFilesTests.cs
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
//   - rust/tex-files/src/astc_file.rs
//   - rust/tex-files/src/dds.rs
//   - rust/tex-files/src/ktx2.rs
//   - rust/xuastc-dec-cli/src/png.rs

using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using BasisUniversal.TexFiles;
using Xunit;

namespace BasisUniversal.Tests
{
    public class TexFilesTests
    {
        // =====================================================================
        // AstcFile tests (rust/tex-files/src/astc_file.rs)
        // =====================================================================

        private static byte[] MakeAstcHeader(byte bw, byte bh, byte bd, uint w, uint h, uint d)
        {
            byte[] v = new byte[16];
            AstcFile.Magic.CopyTo(v.AsSpan(0, 4));
            v[4] = bw;
            v[5] = bh;
            v[6] = bd;
            v[7] = unchecked((byte)w);
            v[8] = unchecked((byte)(w >> 8));
            v[9] = unchecked((byte)(w >> 16));
            v[10] = unchecked((byte)h);
            v[11] = unchecked((byte)(h >> 8));
            v[12] = unchecked((byte)(h >> 16));
            v[13] = unchecked((byte)d);
            v[14] = unchecked((byte)(d >> 8));
            v[15] = unchecked((byte)(d >> 16));
            return v;
        }

        private static byte[] MakeAstcSample(byte bw, byte bh, uint w, uint h)
        {
            byte[] hdr = MakeAstcHeader(bw, bh, 1, w, h, 1u);
            ulong n = AstcFile.ExpectedDataLength(bw, bh, w, h);
            byte[] v = new byte[16 + (int)n];
            Buffer.BlockCopy(hdr, 0, v, 0, 16);
            for (ulong i = 0; i < n; i++)
                v[16 + (int)i] = (byte)(i % 251ul);
            return v;
        }

        [Fact]
        public void AstcKnownHeaderBytes()
        {
            byte[] blocks = new byte[32];
            blocks.AsSpan().Fill(0xAA);
            Assert.True(AstcFile.TryCreate(4, 4, 7u, 3u, blocks, out AstcFile? f, out AstcFileError err), err.ToString());
            Assert.NotNull(f);
            byte[] b = f!.ToBytes();
            byte[] expectedHeader = { 0x13, 0xAB, 0xA1, 0x5C, 4, 4, 1, 7, 0, 0, 3, 0, 0, 1, 0, 0 };
            Assert.Equal(expectedHeader, b.AsSpan(0, 16).ToArray());
            Assert.Equal(48, b.Length);

            // 24-bit field byte order
            uint bigW = 0x01_0203u;
            uint bx = AstcFile.BlocksFor(bigW, 12);
            byte[] bigBlocks = new byte[16 * (int)bx];
            Assert.True(AstcFile.TryCreate(12, 12, bigW, 1u, bigBlocks, out AstcFile? f2, out AstcFileError err2), err2.ToString());
            Assert.Equal(new byte[] { 0x03, 0x02, 0x01 }, f2!.ToBytes().AsSpan(7, 3).ToArray());
        }

        [Fact]
        public void AstcRoundTripAllBlockSizes()
        {
            foreach (var (bw, bh) in AstcFile.ASTC_2D_BLOCK_SIZES)
            {
                (uint W, uint H)[] dims = { (1u, 1u), (7u, 3u), (bw, bh), ((uint)bw + 1u, 33u), (4097u, 3u) };
                foreach (var (w, h) in dims)
                {
                    byte[] bytes = MakeAstcSample(bw, bh, w, h);
                    Assert.True(AstcFile.TryParse(bytes, out AstcFile? f, out AstcFileError err), err.ToString());
                    Assert.NotNull(f);
                    Assert.Equal((bw, bh, w, h), (f!.BlockWidth, f.BlockHeight, f.Width, f.Height));
                    Assert.Equal((ulong)f.BlocksX * f.BlocksY * 16ul, (ulong)f.Blocks.Length);
                    Assert.Equal(bytes, f.ToBytes());

                    Assert.True(f.TryGetBlock(f.BlocksX - 1u, f.BlocksY - 1u, out ReadOnlySpan<byte> last));
                    Assert.True(last.SequenceEqual(bytes.AsSpan(bytes.Length - 16, 16)));
                    Assert.False(f.TryGetBlock(f.BlocksX, 0u, out _));
                    Assert.False(f.TryGetBlock(0u, f.BlocksY, out _));

                    ulong count = 0;
                    foreach (var (bx, by, blk) in f.EnumerateBlocks())
                    {
                        Assert.True(f.TryGetBlock(bx, by, out ReadOnlySpan<byte> expectedBlk));
                        Assert.True(blk.Span.SequenceEqual(expectedBlk));
                        Assert.Equal((ulong)by * f.BlocksX + bx, count);
                        count++;
                    }
                    Assert.Equal((ulong)f.BlocksX * f.BlocksY, count);
                    Assert.Equal(bytes.AsSpan(16).ToArray(), f.ToBlocksArray());

                    Assert.True(AstcFile.TryCreate(f.BlockWidth, f.BlockHeight, f.Width, f.Height, f.Blocks, out AstcFile? f2, out _));
                    Assert.Equal(f, f2);
                }
            }
        }

        [Fact]
        public void AstcRejectsMalformed()
        {
            byte[] good = MakeAstcSample(6, 6, 13u, 7u);
            Assert.True(AstcFile.TryParse(good, out _, out _));

            // Every truncation, including inside the header
            for (int len = 0; len < good.Length; len++)
            {
                Assert.False(AstcFile.TryParse(good.AsSpan(0, len), out _, out AstcFileError err), $"truncated to {len}");
                if (len < 16)
                    Assert.Equal(AstcFileErrorKind.TooShort, err.Kind);
            }

            // Trailing byte
            byte[] trailing = new byte[good.Length + 1];
            Buffer.BlockCopy(good, 0, trailing, 0, good.Length);
            Assert.False(AstcFile.TryParse(trailing, out _, out AstcFileError errTrail));
            Assert.Equal(AstcFileErrorKind.DataLength, errTrail.Kind);

            // Magic bit flips
            for (int i = 0; i < 4; i++)
            {
                byte[] m = (byte[])good.Clone();
                m[i] ^= 0x01;
                Assert.False(AstcFile.TryParse(m, out _, out AstcFileError errMagic));
                Assert.Equal(AstcFileErrorKind.BadMagic, errMagic.Kind);
            }

            // Invalid block sizes: 3D, invalid 2D, zero
            (byte Bw, byte Bh, byte Bd)[] badBlockSizes =
            {
                (4, 4, 4), (6, 6, 6), (4, 4, 0), (4, 4, 2),
                (3, 3, 1), (4, 5, 1), (0, 0, 1), (12, 11, 1),
            };
            foreach (var (bw, bh, bd) in badBlockSizes)
            {
                byte[] v = new byte[32];
                MakeAstcHeader(bw, bh, bd, 4u, 4u, 1u).CopyTo(v, 0);
                Assert.False(AstcFile.TryParse(v, out _, out AstcFileError errBs), $"{bw}x{bh}x{bd}");
                Assert.Equal(AstcFileErrorKind.InvalidBlockSize, errBs.Kind);
            }

            // Image depth != 1
            foreach (uint d in new uint[] { 0u, 2u, 0xFF_FFFFu })
            {
                byte[] v = new byte[32];
                MakeAstcHeader(4, 4, 1, 4u, 4u, d).CopyTo(v, 0);
                Assert.False(AstcFile.TryParse(v, out _, out AstcFileError errD));
                Assert.Equal(AstcFileErrorKind.UnsupportedDepth, errD.Kind);
            }

            // Zero width / height
            foreach (var (w, h) in new (uint, uint)[] { (0u, 4u), (4u, 0u), (0u, 0u) })
            {
                byte[] v = MakeAstcHeader(4, 4, 1, w, h, 1u);
                Assert.False(AstcFile.TryParse(v, out _, out AstcFileError errZ));
                Assert.Equal(AstcFileErrorKind.ZeroDimension, errZ.Kind);
            }

            // Huge header with tiny data: rejected without allocating
            byte[] huge = MakeAstcHeader(4, 4, 1, AstcFile.ASTC_MAX_DIM, AstcFile.ASTC_MAX_DIM, 1u);
            Assert.False(AstcFile.TryParse(huge, out _, out AstcFileError errHuge));
            Assert.Equal(AstcFileErrorKind.DataLength, errHuge.Kind);
            ulong maxBlocks = AstcFile.BlocksFor(AstcFile.ASTC_MAX_DIM, 4);
            Assert.Equal(maxBlocks * maxBlocks * 16ul, errHuge.Expected);
            Assert.Equal(0ul, errHuge.Actual);

            // Error formatting non-empty
            Assert.False(AstcFile.TryParse(ReadOnlySpan<byte>.Empty, out _, out AstcFileError eShort));
            Assert.False(string.IsNullOrEmpty(eShort.ToString()));
            Assert.False(string.IsNullOrEmpty(errTrail.ToString()));
            Assert.False(AstcFile.TryParse(good.AsSpan(0, 20), out _, out AstcFileError eTrunc));
            Assert.False(string.IsNullOrEmpty(eTrunc.ToString()));
        }

        [Fact]
        public void AstcCreateValidates()
        {
            Assert.True(AstcFile.TryCreate(4, 4, 4u, 4u, new byte[16], out _, out _));
            Assert.False(AstcFile.TryCreate(4, 4, 4u, 4u, new byte[15], out _, out AstcFileError e1));
            Assert.Equal(AstcFileErrorKind.DataLength, e1.Kind);
            Assert.False(AstcFile.TryCreate(4, 4, 4u, 4u, new byte[32], out _, out AstcFileError e2));
            Assert.Equal(AstcFileErrorKind.DataLength, e2.Kind);
            Assert.False(AstcFile.TryCreate(3, 3, 4u, 4u, new byte[16], out _, out AstcFileError e3));
            Assert.Equal(AstcFileErrorKind.InvalidBlockSize, e3.Kind);
            Assert.False(AstcFile.TryCreate(4, 4, 0u, 4u, ReadOnlySpan<byte>.Empty, out _, out AstcFileError e4));
            Assert.Equal(AstcFileErrorKind.ZeroDimension, e4.Kind);
            Assert.False(AstcFile.TryCreate(12, 12, AstcFile.ASTC_MAX_DIM + 1u, 1u, ReadOnlySpan<byte>.Empty, out _, out AstcFileError e5));
            Assert.Equal(AstcFileErrorKind.DimensionTooLarge, e5.Kind);
        }

        [Fact]
        public void AstcFileWriteAndReadRoundTrip()
        {
            string dir = Path.Combine(Path.GetTempPath(), "cs_stage4d_texfiles_tests");
            Directory.CreateDirectory(dir);
            string path = Path.Combine(dir, "sample_roundtrip.astc");

            byte[] sample = MakeAstcSample(8, 6, 19u, 13u);
            Assert.True(AstcFile.TryParse(sample, out AstcFile? orig, out _));
            Assert.True(orig!.TryWriteFile(path, out AstcFileError wErr), wErr.ToString());
            // Overwrite existing file atomically
            Assert.True(orig.TryWriteFile(path, out AstcFileError wErr2), wErr2.ToString());
            Assert.True(AstcFile.TryReadFile(path, out AstcFile? loaded, out AstcFileError rErr), rErr.ToString());
            Assert.Equal(orig, loaded);
        }

        [Fact]
        public void AstcBlockSizesAreReadOnlyAndErrorOutOfMemoryFormats()
        {
            ReadOnlySpan<(byte Width, byte Height)> sizes = AstcFile.ASTC_2D_BLOCK_SIZES;
            Assert.Equal(14, sizes.Length);
            Assert.Equal(((byte)4, (byte)4), sizes[0]);
            Assert.Equal(((byte)12, (byte)12), sizes[13]);

            AstcFileError oom = AstcFileError.OutOfMemory();
            Assert.Equal(AstcFileErrorKind.OutOfMemory, oom.Kind);
            Assert.False(oom.IsOk);
            Assert.Equal("out of memory", oom.ToString());
        }

        [Fact]
        public void DdsBuildPackHeaderRejectsZeroDimensions()
        {
            Assert.False(DdsFile.TryBuildPackHeader(0u, 4u, srgb: true, out byte[] h1, out TexWriteError e1));
            Assert.Empty(h1);
            Assert.Equal(TexWriteError.ZeroDimension(0u, 4u), e1);

            Assert.False(DdsFile.TryBuildPackHeader(4u, 0u, srgb: false, out byte[] h2, out TexWriteError e2));
            Assert.Empty(h2);
            Assert.Equal(TexWriteError.ZeroDimension(4u, 0u), e2);

            Assert.False(DdsFile.TryBuildPackHeader(0u, 0u, srgb: false, out byte[] h3, out TexWriteError e3));
            Assert.Empty(h3);
            Assert.Equal(TexWriteError.ZeroDimension(0u, 0u), e3);
        }

        // =====================================================================
        // Pinned basisu_pack golden tests (rust/tex-files/tests/pinned.rs)
        // =====================================================================

        private static string RepoRoot([CallerFilePath] string callerFile = "")
        {
            // callerFile = <repo>/csharp/tests/BasisUniversal.Tests/TexFilesTests.cs
            string dir = Path.GetDirectoryName(callerFile)!;
            return Path.GetFullPath(Path.Combine(dir, "..", "..", ".."));
        }

        private static byte[] ReadPinnedData(string name)
        {
            string path = Path.Combine(RepoRoot(), "rust", "tex-files", "tests", "data", name);
            Assert.True(File.Exists(path), $"missing pinned golden file: {path}");
            return File.ReadAllBytes(path);
        }

        private static List<(byte[] Key, byte[] Value)> ParseKtx2KvEntries(byte[] file)
        {
            int ofs = (int)ReadU32LE(file, 56);
            int len = (int)ReadU32LE(file, 60);
            var entries = new List<(byte[] Key, byte[] Value)>();
            int pos = 0;
            while (pos < len)
            {
                int entryLen = (int)ReadU32LE(file, ofs + pos);
                ReadOnlySpan<byte> entry = file.AsSpan(ofs + pos + 4, entryLen);
                int nulIdx = entry.IndexOf((byte)0);
                Assert.True(nulIdx >= 0);
                entries.Add((entry.Slice(0, nulIdx).ToArray(), entry.Slice(nulIdx + 1).ToArray()));
                int padded = (entryLen + 3) & ~3;
                pos += 4 + padded;
            }
            return entries;
        }

        [Fact]
        public void Pinned_Dds1x1Bc7EqualsBasisuPack()
        {
            byte[] want = ReadPinnedData("pack_1x1_bc7.dds");
            Assert.Equal(148 + 16, want.Length);
            Assert.True(
                DdsFile.TryWritePackDds(1u, 1u, srgb: true, want.AsSpan(148), out byte[] got, out TexWriteError err),
                err.ToString());
            Assert.Equal(want, got);
        }

        [Fact]
        public void Pinned_Ktx21x1Bc7EqualsBasisuPack()
        {
            (string Name, bool Srgb, bool Flip)[] cases =
            {
                ("pack_1x1_bc7.ktx2", true, false),
                ("pack_1x1_bc7_yflip_linear.ktx2", false, true),
            };

            foreach (var (name, srgb, flip) in cases)
            {
                byte[] want = ReadPinnedData(name);
                int ofs = (int)ReadU64LE(want, 80);
                ReadOnlySpan<byte> blocks = want.AsSpan(ofs, 16);
                Assert.Equal(ofs + 16, want.Length);

                // With basisu_pack's own writer string the file is byte-identical.
                Assert.True(
                    Ktx2File.TryWriteKtx2(
                        Ktx2BlockFormat.Bc7, 1u, 1u, srgb, hasAlpha: true, yFlipped: flip,
                        "basisu_pack v2.60.0", blocks, out byte[] same, out TexWriteError errSame),
                    $"{name}: {errSame}");
                Assert.Equal(want, same);

                // With another writer string, only KTXwriter and what it shifts differ.
                Assert.True(
                    Ktx2File.TryWriteKtx2(
                        Ktx2BlockFormat.Bc7, 1u, 1u, srgb, hasAlpha: true, yFlipped: flip,
                        "rt-pack v0.1.0", blocks, out byte[] ours, out TexWriteError errOurs),
                    $"{name}: {errOurs}");

                Assert.Equal(want.AsSpan(0, 60).ToArray(), ours.AsSpan(0, 60).ToArray());
                Assert.Equal(want.AsSpan(64, 16).ToArray(), ours.AsSpan(64, 16).ToArray());
                Assert.Equal(want.AsSpan(88, 60).ToArray(), ours.AsSpan(88, 60).ToArray());

                var ko = ParseKtx2KvEntries(ours);
                var kw = ParseKtx2KvEntries(want);
                byte[] writerKey = Encoding.ASCII.GetBytes("KTXwriter");
                Assert.Equal(
                    kw.Select(e => Encoding.ASCII.GetString(e.Key)).ToArray(),
                    ko.Select(e => Encoding.ASCII.GetString(e.Key)).ToArray());

                var koNonWriter = ko.Where(e => !e.Key.AsSpan().SequenceEqual(writerKey)).ToList();
                var kwNonWriter = kw.Where(e => !e.Key.AsSpan().SequenceEqual(writerKey)).ToList();
                Assert.Equal(kwNonWriter.Count, koNonWriter.Count);
                for (int i = 0; i < kwNonWriter.Count; i++)
                {
                    Assert.Equal(kwNonWriter[i].Key, koNonWriter[i].Key);
                    Assert.Equal(kwNonWriter[i].Value, koNonWriter[i].Value);
                }

                int ourOfs = (int)ReadU64LE(ours, 80);
                Assert.Equal(0, ourOfs % 16);
                Assert.Equal(blocks.ToArray(), ours.AsSpan(ourOfs).ToArray());
            }
        }

        // =====================================================================
        // AtomicFile tests (rust/tex-files/src/outfile.rs)
        // =====================================================================

        private static string MakeTempDir(string tag)
        {
            string dir = Path.Combine(
                Path.GetTempPath(),
                FormattableString.Invariant($"bu_texfiles_{tag}_{Environment.ProcessId}_{Guid.NewGuid():N}"));
            Directory.CreateDirectory(dir);
            return dir;
        }

        private static string[] SortedNames(string dir)
        {
            return Directory.GetFileSystemEntries(dir)
                .Select(p => Path.GetFileName(p))
                .OrderBy(n => n, StringComparer.Ordinal)
                .ToArray();
        }

        [Fact]
        public void AtomicFile_WritesAndReplacesWithoutLeftovers()
        {
            string d = MakeTempDir("replace");
            string p = Path.Combine(d, "a.bin");
            byte[] first = Encoding.ASCII.GetBytes("first, longer contents");
            byte[] second = Encoding.ASCII.GetBytes("second");

            Assert.True(AtomicFile.TryWriteAllBytes(p, first, out string? e1), e1);
            Assert.Equal(first, File.ReadAllBytes(p));

            Assert.True(AtomicFile.TryWriteAllBytes(p, second, out string? e2), e2);
            Assert.Equal(second, File.ReadAllBytes(p));
            Assert.Equal(new[] { "a.bin" }, SortedNames(d));
        }

        [Fact]
        public void AtomicFile_FailureLeavesNothing()
        {
            string d = MakeTempDir("fail");
            string missing = Path.Combine(d, "missing_subdir", "a.bin");
            Assert.False(AtomicFile.TryWriteAllBytes(missing, new byte[] { 1 }, out _));
            Assert.False(File.Exists(missing));

            string isDir = Path.Combine(d, "is_a_dir");
            Directory.CreateDirectory(Path.Combine(isDir, "inner"));
            Assert.False(AtomicFile.TryWriteAllBytes(isDir, new byte[] { 1 }, out string? dirErr));
            Assert.Contains("directory", dirErr ?? string.Empty, StringComparison.OrdinalIgnoreCase);
            Assert.True(Directory.Exists(isDir));
            Assert.Equal(new[] { "is_a_dir" }, SortedNames(d));
        }

        [Fact]
        public void AtomicFile_ReadOnlyDestinationErrors()
        {
            string d = MakeTempDir("ro");
            string p = Path.Combine(d, "c.bin");
            byte[] keep = Encoding.ASCII.GetBytes("keep");
            File.WriteAllBytes(p, keep);
            File.SetAttributes(p, File.GetAttributes(p) | FileAttributes.ReadOnly);

            try
            {
                Assert.False(AtomicFile.TryWriteAllBytes(p, Encoding.ASCII.GetBytes("new"), out string? err));
                Assert.Contains("read-only", err ?? string.Empty, StringComparison.OrdinalIgnoreCase);
                Assert.Equal(keep, File.ReadAllBytes(p));
                Assert.Equal(new[] { "c.bin" }, SortedNames(d));
            }
            finally
            {
                File.SetAttributes(p, File.GetAttributes(p) & ~FileAttributes.ReadOnly);
            }
        }

        [Fact]
        public void AtomicFile_ConcurrentWritersLeaveOneCompleteFile()
        {
            string d = MakeTempDir("concurrent");
            string p = Path.Combine(d, "d.bin");
            byte[][] contents = new byte[8][];
            for (int i = 0; i < 8; i++)
            {
                contents[i] = new byte[64 * 1024];
                contents[i].AsSpan().Fill((byte)i);
            }

            Parallel.For(0, 8, i =>
            {
                for (int round = 0; round < 4; round++)
                {
                    _ = AtomicFile.TryWriteAllBytes(p, contents[i], out _);
                }
            });

            byte[] got = File.ReadAllBytes(p);
            Assert.Contains(contents, c => c.AsSpan().SequenceEqual(got));
            Assert.Equal(new[] { "d.bin" }, SortedNames(d));
        }

        [Fact]
        public void AtomicFile_SpecialDestinationWrittenDirectly()
        {
            string nullDev = RuntimeInformation.IsOSPlatform(OSPlatform.Windows) ? "NUL" : "/dev/null";
            Assert.True(
                AtomicFile.TryWriteAllBytes(nullDev, Encoding.ASCII.GetBytes("discarded"), out string? err),
                err);
        }

        [Fact]
        public async Task AtomicFile_UnixSymlinksAndFifo()
        {
            if (RuntimeInformation.IsOSPlatform(OSPlatform.Windows))
                return;

            string d = MakeTempDir("unix_links");

            // Symlink to existing file is preserved.
            string realFile = Path.Combine(d, "real.bin");
            File.WriteAllBytes(realFile, Encoding.ASCII.GetBytes("old"));
            string link = Path.Combine(d, "link.bin");
            File.CreateSymbolicLink(link, "real.bin");
            Assert.True(AtomicFile.TryWriteAllBytes(link, Encoding.ASCII.GetBytes("new"), out string? e1), e1);
            Assert.Equal("real.bin", new FileInfo(link).LinkTarget);
            Assert.Equal(Encoding.ASCII.GetBytes("new"), File.ReadAllBytes(realFile));

            // Dangling symlink creates target and preserves link.
            string dangleLink = Path.Combine(d, "dangle.bin");
            string dangleTarget = Path.Combine(d, "created_via_dangle.bin");
            File.CreateSymbolicLink(dangleLink, "created_via_dangle.bin");
            Assert.True(AtomicFile.TryWriteAllBytes(dangleLink, Encoding.ASCII.GetBytes("born"), out string? e2), e2);
            Assert.Equal("created_via_dangle.bin", new FileInfo(dangleLink).LinkTarget);
            Assert.Equal(Encoding.ASCII.GetBytes("born"), File.ReadAllBytes(dangleTarget));

            // Symlink to /dev/null succeeds and preserves link.
            string nullLink = Path.Combine(d, "null_link.bin");
            File.CreateSymbolicLink(nullLink, "/dev/null");
            Assert.True(AtomicFile.TryWriteAllBytes(nullLink, Encoding.ASCII.GetBytes("void"), out string? e3), e3);
            Assert.Equal("/dev/null", new FileInfo(nullLink).LinkTarget);

            // FIFO (named pipe) is written directly without temp/rename.
            string fifo = Path.Combine(d, "pipe.fifo");
            using (Process mkfifo = Process.Start(new ProcessStartInfo("mkfifo", fifo)
            {
                UseShellExecute = false,
                RedirectStandardInput = true,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
            })!)
            {
                mkfifo.StandardInput.Close();
                mkfifo.WaitForExit();
                Assert.Equal(0, mkfifo.ExitCode);
            }

            byte[] payload = Encoding.ASCII.GetBytes("fifo_payload_12345");
            Task<byte[]> reader = Task.Run(() => File.ReadAllBytes(fifo));
            await Task.Delay(50).ConfigureAwait(true);
            Assert.True(AtomicFile.TryWriteAllBytes(fifo, payload, out string? e4), e4);
            Task completed = await Task.WhenAny(reader, Task.Delay(TimeSpan.FromSeconds(10))).ConfigureAwait(true);
            Assert.True(ReferenceEquals(completed, reader), "FIFO reader timed out");
            Assert.Equal(payload, await reader.ConfigureAwait(true));
            Assert.All(SortedNames(d), n => Assert.DoesNotContain(".tmp-", n, StringComparison.Ordinal));
        }

        // =====================================================================
        // DdsFile tests (rust/tex-files/src/dds.rs)
        // =====================================================================

        private static uint ReadU32LE(byte[] buf, int byteOffset) =>
            BinaryPrimitives.ReadUInt32LittleEndian(buf.AsSpan(byteOffset, 4));

        private static ulong ReadU64LE(byte[] buf, int byteOffset) =>
            BinaryPrimitives.ReadUInt64LittleEndian(buf.AsSpan(byteOffset, 8));

        [Fact]
        public void DdsHeaderFields()
        {
            byte[] h = DdsFile.BuildHeader(61u, 37u, 6u, 1u, cubemap: false, srgb: true);
            Assert.Equal(148, h.Length);
            uint D(byte[] b, int word) => ReadU32LE(b, word * 4);

            Assert.Equal(Encoding.ASCII.GetBytes("DDS "), h.AsSpan(0, 4).ToArray());
            Assert.Equal((124u, 0x2_1007u, 37u, 61u, 0u, 0u, 6u), (D(h, 1), D(h, 2), D(h, 3), D(h, 4), D(h, 5), D(h, 6), D(h, 7)));
            Assert.Equal((32u, 4u), (D(h, 19), D(h, 20)));
            Assert.Equal(Encoding.ASCII.GetBytes("DX10"), h.AsSpan(84, 4).ToArray());
            Assert.Equal((0x40_1008u, 0u), (D(h, 27), D(h, 28)));
            Assert.Equal((99u, 3u, 0u, 1u, 0u), (D(h, 32), D(h, 33), D(h, 34), D(h, 35), D(h, 36)));

            byte[] c = DdsFile.BuildHeader(8u, 8u, 1u, 2u, cubemap: true, srgb: false);
            Assert.Equal((0xF_C200u, 98u, 4u, 2u), (D(c, 28), D(c, 32), D(c, 34), D(c, 35)));
        }

        [Fact]
        public void DdsFileLayoutAndChecks()
        {
            byte[] a = new byte[16 * 4];
            a.AsSpan().Fill(1);
            byte[] b = new byte[16];
            b.AsSpan().Fill(2);

            var elem = new[] { new DdsLevel(5u, 7u, a), new DdsLevel(2u, 3u, b) };
            Assert.True(DdsFile.TryWriteDds(new[] { elem, elem }, cubemap: false, srgb: false, out byte[] f, out TexWriteError err), err.ToString());
            Assert.Equal(148 + 2 * (64 + 16), f.Length);
            Assert.Equal(a, f.AsSpan(148, 64).ToArray());
            Assert.Equal(b, f.AsSpan(148 + 64, 16).ToArray());

            // Cubemap needs 6 faces
            Assert.False(DdsFile.TryWriteDds(new[] { elem }, cubemap: true, srgb: false, out _, out TexWriteError errCube));
            Assert.Equal(TexWriteErrorKind.Inconsistent, errCube.Kind);

            // Malformed mip chain
            var bad = new[] { new DdsLevel(5u, 7u, a), new DdsLevel(3u, 3u, b) };
            Assert.False(DdsFile.TryWriteDds(new[] { bad }, cubemap: false, srgb: false, out _, out TexWriteError errMip));
            Assert.Equal(TexWriteErrorKind.Inconsistent, errMip.Kind);
        }

        [Fact]
        public void DdsPackHeaderFields()
        {
            Assert.True(DdsFile.TryBuildPackHeader(61u, 37u, srgb: true, out byte[] h, out TexWriteError err), err.ToString());
            Assert.Equal(148, h.Length);
            uint D(int word) => ReadU32LE(h, word * 4);

            Assert.Equal(Encoding.ASCII.GetBytes("DDS "), h.AsSpan(0, 4).ToArray());
            Assert.Equal((124u, 0x8_1007u, 37u, 61u, 16u * 10u * 16u, 0u, 1u), (D(1), D(2), D(3), D(4), D(5), D(6), D(7)));
            for (int i = 8; i < 19; i++)
                Assert.Equal(0u, D(i));
            Assert.Equal((32u, 4u), (D(19), D(20)));
            Assert.Equal(Encoding.ASCII.GetBytes("DX10"), h.AsSpan(84, 4).ToArray());
            Assert.Equal((0u, 0u), (D(22), D(26)));
            Assert.Equal((0x1000u, 0u, 0u, 0u, 0u), (D(27), D(28), D(29), D(30), D(31)));
            Assert.Equal((99u, 3u, 0u, 1u, 0u), (D(32), D(33), D(34), D(35), D(36)));

            Assert.True(DdsFile.TryBuildPackHeader(1u, 1u, srgb: false, out byte[] u, out _));
            Assert.Equal(16u, ReadU32LE(u, 20));
            Assert.Equal(98u, ReadU32LE(u, 128));

            Assert.False(DdsFile.TryBuildPackHeader(uint.MaxValue, uint.MaxValue, srgb: false, out _, out TexWriteError errBig));
            Assert.Equal(TexWriteError.TooLarge(), errBig);
        }

        [Fact]
        public void DdsPackFileLayoutAndChecks()
        {
            byte[] blocks = Enumerable.Range(0, 96).Select(i => (byte)i).ToArray();
            Assert.True(DdsFile.TryWritePackDds(9u, 7u, srgb: false, blocks, out byte[] f, out TexWriteError err), err.ToString());
            Assert.Equal(148 + 96, f.Length);
            Assert.True(DdsFile.TryBuildPackHeader(9u, 7u, srgb: false, out byte[] hdr, out _));
            Assert.Equal(hdr, f.AsSpan(0, 148).ToArray());
            Assert.Equal(blocks, f.AsSpan(148).ToArray());

            Assert.False(DdsFile.TryWritePackDds(9u, 7u, srgb: false, blocks.AsSpan(0, 80), out _, out TexWriteError errLen));
            Assert.Equal(TexWriteError.BlockDataLength(96ul, 80ul), errLen);

            Assert.False(DdsFile.TryWritePackDds(0u, 7u, srgb: false, ReadOnlySpan<byte>.Empty, out _, out TexWriteError errW));
            Assert.Equal(TexWriteErrorKind.ZeroDimension, errW.Kind);

            Assert.False(DdsFile.TryWritePackDds(9u, 0u, srgb: false, ReadOnlySpan<byte>.Empty, out _, out TexWriteError errH));
            Assert.Equal(TexWriteErrorKind.ZeroDimension, errH.Kind);
        }

        // =====================================================================
        // Ktx2File tests (rust/tex-files/src/ktx2.rs)
        // =====================================================================

        [Fact]
        public void Ktx2DfdBytes()
        {
            byte[] d = Ktx2File.BuildDfd(Ktx2BlockFormat.Bc7, srgb: true, hasAlpha: false);
            uint[] wantWords =
            {
                44u, 0u, 2u | (40u << 16), 0x86u | (1u << 8) | (2u << 16),
                0x303u, 16u, 0u, 127u << 16, 0u, 0u, uint.MaxValue,
            };
            byte[] want = new byte[44];
            for (int i = 0; i < wantWords.Length; i++)
                BinaryPrimitives.WriteUInt32LittleEndian(want.AsSpan(i * 4, 4), wantWords[i]);
            Assert.Equal(want, d);

            // BC7 ignores hasAlpha
            Assert.Equal(d, Ktx2File.BuildDfd(Ktx2BlockFormat.Bc7, srgb: true, hasAlpha: true));

            byte[] a = Ktx2File.BuildDfd(Ktx2BlockFormat.Astc4x4, srgb: false, hasAlpha: false);
            Assert.Equal(44, a.Length);
            Assert.Equal(0xA2u | (1u << 8) | (1u << 16), ReadU32LE(a, 12));

            // ASTC with alpha sets channel id 3 (byte 31)
            byte[] wantAlpha = (byte[])a.Clone();
            wantAlpha[31] = 3;
            Assert.Equal(wantAlpha, Ktx2File.BuildDfd(Ktx2BlockFormat.Astc4x4, srgb: false, hasAlpha: true));
        }

        [Fact]
        public void Ktx2LayoutAndKeys()
        {
            byte[] blocks = Enumerable.Range(0, 16 * 3 * 2).Select(i => (byte)(i & 0xFF)).ToArray();
            (Ktx2BlockFormat Fmt, bool Srgb, uint Vk)[] variants =
            {
                (Ktx2BlockFormat.Bc7, false, 145u),
                (Ktx2BlockFormat.Bc7, true, 146u),
                (Ktx2BlockFormat.Astc4x4, false, 157u),
                (Ktx2BlockFormat.Astc4x4, true, 158u),
            };

            foreach (var (fmt, srgb, vk) in variants)
            {
                foreach (bool flip in new[] { false, true })
                {
                    Assert.True(
                        Ktx2File.TryWriteKtx2(fmt, 9u, 5u, srgb, hasAlpha: false, yFlipped: flip, "rt-pack v0.1.0", blocks, out byte[] f, out TexWriteError err),
                        err.ToString());

                    Assert.True(f.AsSpan(0, 12).SequenceEqual(Ktx2File.Identifier));
                    uint[] hdr = Enumerable.Range(0, 9).Select(i => ReadU32LE(f, 12 + 4 * i)).ToArray();
                    Assert.Equal(new uint[] { vk, 1u, 9u, 5u, 0u, 0u, 1u, 1u, 0u }, hdr);
                    Assert.Equal((104u, 44u, 148u), (ReadU32LE(f, 48), ReadU32LE(f, 52), ReadU32LE(f, 56)));
                    Assert.Equal((0ul, 0ul), (ReadU64LE(f, 64), ReadU64LE(f, 72)));

                    int kvdLen = (int)ReadU32LE(f, 60);
                    byte[] kvd = f.AsSpan(148, kvdLen).ToArray();
                    var wantKvd = new List<byte>();
                    if (flip)
                    {
                        byte[] len18 = new byte[4];
                        BinaryPrimitives.WriteUInt32LittleEndian(len18, 18u);
                        wantKvd.AddRange(len18);
                        wantKvd.AddRange(Encoding.ASCII.GetBytes("KTXorientation\0ru\0\0\0"));
                    }
                    byte[] len25 = new byte[4];
                    BinaryPrimitives.WriteUInt32LittleEndian(len25, 25u);
                    wantKvd.AddRange(len25);
                    wantKvd.AddRange(Encoding.ASCII.GetBytes("KTXwriter\0rt-pack v0.1.0\0\0\0\0"));
                    Assert.Equal(wantKvd.ToArray(), kvd);

                    int ofs = (int)ReadU64LE(f, 80);
                    Assert.Equal(0, ofs % 16);
                    Assert.True(ofs >= 148 + kvdLen && ofs < 148 + kvdLen + 16);
                    for (int i = 148 + kvdLen; i < ofs; i++)
                        Assert.Equal(0, f[i]);
                    Assert.Equal((96ul, 96ul), (ReadU64LE(f, 88), ReadU64LE(f, 96)));
                    Assert.Equal(blocks, f.AsSpan(ofs).ToArray());
                }
            }
        }

        [Fact]
        public void Ktx2RejectsBadArguments()
        {
            byte[] b = new byte[16];
            Assert.True(Ktx2File.TryWriteKtx2(Ktx2BlockFormat.Bc7, 4u, 4u, false, false, false, "w", b, out _, out _));
            Assert.False(Ktx2File.TryWriteKtx2(Ktx2BlockFormat.Bc7, 0u, 4u, false, false, false, "w", ReadOnlySpan<byte>.Empty, out _, out _));
            Assert.False(Ktx2File.TryWriteKtx2(Ktx2BlockFormat.Bc7, 4u, 0u, false, false, false, "w", ReadOnlySpan<byte>.Empty, out _, out _));
            Assert.False(Ktx2File.TryWriteKtx2(Ktx2BlockFormat.Bc7, 5u, 4u, false, false, false, "w", b, out _, out _));
            Assert.False(Ktx2File.TryWriteKtx2(Ktx2BlockFormat.Bc7, 4u, 4u, false, false, false, "w\0x", b, out _, out TexWriteError errNul));
            Assert.Equal(TexWriteError.WriterContainsNul(), errNul);
            Assert.False(Ktx2File.TryWriteKtx2(Ktx2BlockFormat.Astc4x4, uint.MaxValue, uint.MaxValue, false, false, false, "w", b, out _, out _));
        }

        // =====================================================================
        // PngWriter tests (rust/xuastc-dec-cli/src/png.rs)
        // =====================================================================

        [Fact]
        public void PngCrc32KnownVectors()
        {
            Assert.Equal(0u, Crc32.Compute(ReadOnlySpan<byte>.Empty));
            Assert.Equal(0xCBF4_3926u, Crc32.Compute(Encoding.ASCII.GetBytes("123456789")));
            Assert.Equal(0xAE42_6082u, Crc32.Compute(Encoding.ASCII.GetBytes("IEND")));

            byte[] data = new byte[40 * 256];
            for (int i = 0; i < data.Length; i++)
                data[i] = (byte)(i & 0xFF);
            Assert.Equal(0xBBCE_3B9Du, Crc32.Compute(data));

            // Incremental == one-shot at an odd split
            Crc32 c = Crc32.Create();
            c.Update(data.AsSpan(0, 1234));
            c.Update(data.AsSpan(1234));
            Assert.Equal(Crc32.Compute(data), c.Finish());

            // Table spot checks
            Assert.Equal(0x7707_3096u, Crc32.TableEntry(1));
            Assert.Equal(0x2D02_EF8Du, Crc32.TableEntry(255));
        }

        [Fact]
        public void PngAdler32KnownVectors()
        {
            Assert.Equal(1u, Adler32.Compute(ReadOnlySpan<byte>.Empty));
            Assert.Equal(0x11E6_0398u, Adler32.Compute(Encoding.ASCII.GetBytes("Wikipedia")));

            byte[] hundredK = new byte[100_000];
            hundredK.AsSpan().Fill(0xFF);
            Assert.Equal(0x149A_302Cu, Adler32.Compute(hundredK));

            Adler32 a = Adler32.Create();
            a.Update(hundredK.AsSpan(0, 777));
            a.Update(hundredK.AsSpan(777));
            Assert.Equal(0x149A_302Cu, a.Finish());
        }

        [Fact]
        public void PngKnown1x1RgbaGolden()
        {
            byte[] expected =
            {
                0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00,
                0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1F, 0x15, 0xC4, 0x89, 0x00, 0x00, 0x00,
                0x10, 0x49, 0x44, 0x41, 0x54, 0x78, 0x01, 0x01, 0x05, 0x00, 0xFA, 0xFF, 0x00, 0x11, 0x22, 0x33, 0x44, 0x01,
                0x59, 0x00, 0xAB, 0x48, 0xCF, 0xFD, 0xF5, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60,
                0x82,
            };
            Assert.True(PngWriter.TryEncodePng(1u, 1u, PngColor.Rgba8, new byte[] { 0x11, 0x22, 0x33, 0x44 }, out byte[] png, out PngError err), err.ToString());
            Assert.Equal(expected, png);
        }

        private static (uint Width, uint Height, byte ColorType, byte[] Pixels, int Idats, int Blocks) ParseStoredPng(byte[] png)
        {
            Assert.True(png.AsSpan(0, 8).SequenceEqual(PngWriter.Signature));
            int pos = 8;
            byte[]? ihdr = null;
            var z = new List<byte>();
            int idats = 0;
            bool ended = false;

            while (pos < png.Length)
            {
                int len = (int)BinaryPrimitives.ReadUInt32BigEndian(png.AsSpan(pos, 4));
                string kind = Encoding.ASCII.GetString(png, pos + 4, 4);
                ReadOnlySpan<byte> data = png.AsSpan(pos + 8, len);
                uint crc = BinaryPrimitives.ReadUInt32BigEndian(png.AsSpan(pos + 8 + len, 4));
                Assert.Equal(Crc32.Compute(png.AsSpan(pos + 4, 4 + len)), crc);

                if (kind == "IHDR")
                {
                    ihdr = data.ToArray();
                }
                else if (kind == "IDAT")
                {
                    Assert.NotNull(ihdr);
                    z.AddRange(data.ToArray());
                    idats++;
                }
                else if (kind == "IEND")
                {
                    Assert.Equal(0, len);
                    ended = true;
                }
                else
                {
                    throw new Xunit.Sdk.XunitException("Unexpected PNG chunk: " + kind);
                }

                pos += 12 + len;
            }

            Assert.True(ended && pos == png.Length);
            Assert.NotNull(ihdr);
            uint w = BinaryPrimitives.ReadUInt32BigEndian(ihdr!.AsSpan(0, 4));
            uint h = BinaryPrimitives.ReadUInt32BigEndian(ihdr.AsSpan(4, 4));
            Assert.Equal(8, ihdr[8]);
            Assert.Equal(0, ihdr[10]);
            Assert.Equal(0, ihdr[11]);
            Assert.Equal(0, ihdr[12]);

            byte[] zArr = z.ToArray();
            Assert.Equal(0x78, zArr[0]);
            Assert.Equal(0x01, zArr[1]);
            Assert.Equal(0, (zArr[0] * 256 + zArr[1]) % 31);

            int p = 2;
            var raw = new List<byte>();
            int blocks = 0;
            while (true)
            {
                byte hdr = zArr[p];
                ushort len = BinaryPrimitives.ReadUInt16LittleEndian(zArr.AsSpan(p + 1, 2));
                ushort nlen = BinaryPrimitives.ReadUInt16LittleEndian(zArr.AsSpan(p + 3, 2));
                Assert.Equal(0, hdr & 0b110);
                Assert.Equal(unchecked((ushort)~len), nlen);
                for (int i = 0; i < len; i++)
                    raw.Add(zArr[p + 5 + i]);
                p += 5 + len;
                blocks++;
                if ((hdr & 1) == 1)
                    break;
                Assert.Equal(PngWriter.MAX_STORED_BLOCK, len);
            }

            byte[] rawArr = raw.ToArray();
            uint storedAdler = BinaryPrimitives.ReadUInt32BigEndian(zArr.AsSpan(p, 4));
            Assert.Equal(Adler32.Compute(rawArr), storedAdler);
            Assert.Equal(zArr.Length, p + 4);

            int ch = ihdr[9] == 6 ? 4 : 3;
            int row = (int)w * ch + 1;
            Assert.Equal(row * (int)h, rawArr.Length);

            byte[] pixels = new byte[(int)w * (int)h * ch];
            int dstPos = 0;
            for (int r = 0; r < (int)h; r++)
            {
                Assert.Equal(0, rawArr[r * row]);
                Buffer.BlockCopy(rawArr, r * row + 1, pixels, dstPos, row - 1);
                dstPos += row - 1;
            }

            return (w, h, ihdr[9], pixels, idats, blocks);
        }

        private static byte[] MakePattern(uint w, uint h, int ch)
        {
            int n = (int)w * (int)h * ch;
            byte[] buf = new byte[n];
            for (int i = 0; i < n; i++)
                buf[i] = (byte)((i * 7 + i / 13) % 256);
            return buf;
        }

        [Fact]
        public void PngRoundTripSizes()
        {
            (uint W, uint H)[] dims =
            {
                (1u, 1u), (7u, 3u), (3u, 7u), (4097u, 3u),
                (16384u, 2u), (5461u, 3u), (5461u, 6u), (1u, 70000u),
            };

            foreach (PngColor color in new[] { PngColor.Rgba8, PngColor.Rgb8 })
            {
                int ch = PngWriter.Channels(color);
                foreach (var (w, h) in dims)
                {
                    byte[] px = MakePattern(w, h, ch);
                    Assert.True(PngWriter.TryEncodePng(w, h, color, px, out byte[] png, out PngError err), err.ToString());
                    var parsed = ParseStoredPng(png);
                    Assert.Equal((w, h, (byte)color), (parsed.Width, parsed.Height, parsed.ColorType));
                    Assert.Equal(px, parsed.Pixels);

                    int raw = ((int)w * ch + 1) * (int)h;
                    int expectedBlocks = (raw + PngWriter.MAX_STORED_BLOCK - 1) / PngWriter.MAX_STORED_BLOCK;
                    Assert.Equal(expectedBlocks, parsed.Blocks);
                    if (color == PngColor.Rgba8 && w == 5461u)
                        Assert.Equal(0, raw % PngWriter.MAX_STORED_BLOCK);
                }
            }
        }

        [Fact]
        public void PngMultipleIdatChunks()
        {
            byte[] px = MakePattern(300u, 300u, 4);
            foreach (int idat in new[] { 1, 7, 4096, 65535, 65536 })
            {
                Assert.True(PngWriter.TryEncodeWithIdatLen(300u, 300u, PngColor.Rgba8, px, idat, out byte[] png, out PngError err), err.ToString());
                var parsed = ParseStoredPng(png);
                Assert.Equal(px, parsed.Pixels);
                int raw = 1201 * 300;
                int zlen = 2 + 5 * ((raw + 65534) / 65535) + raw + 4;
                Assert.Equal((zlen + idat - 1) / idat, parsed.Idats);
            }

            // Default 1 MiB limit produces 2 IDATs on 1024x300 RGBA
            byte[] pxBig = MakePattern(1024u, 300u, 4);
            Assert.True(PngWriter.TryEncodePng(1024u, 300u, PngColor.Rgba8, pxBig, out byte[] pngBig, out _));
            var parsedBig = ParseStoredPng(pngBig);
            Assert.Equal(pxBig, parsedBig.Pixels);
            Assert.Equal(2, parsedBig.Idats);
        }

        [Fact]
        public void PngRejectsBadInput()
        {
            Assert.False(PngWriter.TryEncodePng(0u, 1u, PngColor.Rgba8, ReadOnlySpan<byte>.Empty, out _, out PngError e1));
            Assert.Equal(PngErrorKind.ZeroDimension, e1.Kind);

            Assert.False(PngWriter.TryEncodePng(1u, 0u, PngColor.Rgb8, ReadOnlySpan<byte>.Empty, out _, out PngError e2));
            Assert.Equal(PngErrorKind.ZeroDimension, e2.Kind);

            Assert.False(PngWriter.TryEncodePng(0x8000_0000u, 1u, PngColor.Rgba8, ReadOnlySpan<byte>.Empty, out _, out PngError e3));
            Assert.Equal(PngErrorKind.DimensionTooLarge, e3.Kind);

            Assert.False(PngWriter.TryEncodePng(2u, 2u, PngColor.Rgba8, new byte[15], out _, out PngError e4));
            Assert.Equal(PngErrorKind.PixelLength, e4.Kind);

            Assert.False(PngWriter.TryEncodePng(2u, 2u, PngColor.Rgba8, new byte[17], out _, out PngError e5));
            Assert.Equal(PngErrorKind.PixelLength, e5.Kind);

            Assert.False(PngWriter.TryEncodePng(2u, 2u, PngColor.Rgb8, new byte[16], out _, out PngError e6));
            Assert.Equal(PngErrorKind.PixelLength, e6.Kind);

            // Huge dims with tiny buffer: clean error, no allocation
            Assert.False(PngWriter.TryEncodePng(PngWriter.PNG_MAX_DIM, PngWriter.PNG_MAX_DIM, PngColor.Rgba8, new byte[4], out _, out PngError eHuge));
            Assert.Equal(PngErrorKind.PixelLength, eHuge.Kind);
            Assert.Equal((ulong)PngWriter.PNG_MAX_DIM * PngWriter.PNG_MAX_DIM * 4ul, eHuge.Expected);
            Assert.Equal(4ul, eHuge.Actual);

            Assert.False(string.IsNullOrEmpty(PngError.TooLarge().ToString()));
        }

        [Fact]
        public void PngWriteFileRoundTrip()
        {
            string dir = Path.Combine(Path.GetTempPath(), "cs_stage4d_texfiles_tests");
            Directory.CreateDirectory(dir);
            string path = Path.Combine(dir, "sample_roundtrip.png");

            byte[] px = MakePattern(17u, 11u, 4);
            Assert.True(PngWriter.TryWritePngFile(path, 17u, 11u, PngColor.Rgba8, px, out PngError err), err.ToString());
            byte[] onDisk = File.ReadAllBytes(path);
            var parsed = ParseStoredPng(onDisk);
            Assert.Equal((17u, 11u, (byte)PngColor.Rgba8), (parsed.Width, parsed.Height, parsed.ColorType));
            Assert.Equal(px, parsed.Pixels);
        }

        [Fact]
        public void AtomicFileUsesDirectNet8ApisOnNet8()
        {
            Assert.True(AtomicFile.UsesDirectNet8Apis);
        }
    }
}
