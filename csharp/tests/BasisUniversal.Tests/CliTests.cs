// CliTests.cs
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

// End-to-end and unit regression tests ported from:
//   - rust/rt-pack-cli/tests/cli.rs
//   - rust/rt-pack-cli/tests/review.rs
//   - rust/xuastc-dec-cli/tests/cli.rs
//   - rust/tex-files/src/outfile.rs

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
using BasisUniversal.RtPackCli;
using BasisUniversal.TexFiles;
using BasisUniversal.XuastcDecCli;
using Xunit;
using RtPackProgram = BasisUniversal.RtPackCli.Program;

namespace BasisUniversal.Tests
{
    public class CliTests
    {
        private readonly struct CliOutput
        {
            public readonly int ExitCode;
            public readonly string Stdout;
            public readonly string Stderr;

            public CliOutput(int exitCode, string stdout, string stderr)
            {
                ExitCode = exitCode;
                Stdout = stdout;
                Stderr = stderr;
            }
        }

        private static string RepoRoot([CallerFilePath] string callerFile = "")
        {
            // callerFile = <repo>/csharp/tests/BasisUniversal.Tests/CliTests.cs
            string dir = Path.GetDirectoryName(callerFile)!;
            return Path.GetFullPath(Path.Combine(dir, "..", "..", ".."));
        }

        private static string XuastcData(string name)
        {
            string p = Path.Combine(RepoRoot(), "rust", "xuastc-dec", "tests", "data", name);
            Assert.True(File.Exists(p), $"missing test data file: {p}");
            return p;
        }

        private static string MakeTempDir(string tag)
        {
            string d = Path.Combine(
                Path.GetTempPath(),
                FormattableString.Invariant($"bu_cli_{tag}_{Environment.ProcessId}_{Guid.NewGuid():N}"));
            Directory.CreateDirectory(d);
            return d;
        }

        private static string LocateCliDll(string projectDirName, string assemblyName)
        {
            string baseDir = AppContext.BaseDirectory.TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar);
            string dllFile = assemblyName + ".dll";
            string rcFile = assemblyName + ".runtimeconfig.json";

            var candidates = new List<string>();

            // 1. --artifacts-path layout: <ART>/bin/BasisUniversal.Tests/<cfg> -> <ART>/bin/<Proj>/<cfg>/<asm>.dll
            string lastSeg = Path.GetFileName(baseDir);
            string? parent1 = Path.GetDirectoryName(baseDir);
            string? parent2 = parent1 is not null ? Path.GetDirectoryName(parent1) : null;
            if (!string.IsNullOrEmpty(parent2))
            {
                candidates.Add(Path.Combine(parent2, projectDirName, lastSeg, dllFile));
                // Also handle <ART>/bin/<Proj>/<cfg>/<tfm> if TFM subfolder is present.
                string? parent3 = Path.GetDirectoryName(parent2);
                if (!string.IsNullOrEmpty(parent3) && parent1 is not null)
                {
                    string cfgSeg = Path.GetFileName(parent1);
                    candidates.Add(Path.Combine(parent3, projectDirName, cfgSeg, lastSeg, dllFile));
                }
            }

            // 2. Default layout: <repo>/csharp/cli/<Proj>/bin/<Cfg>/net8.0/<asm>.dll
            string csharpDir = Path.Combine(RepoRoot(), "csharp");
#if DEBUG
            string primaryCfg = "Debug";
            string secondaryCfg = "Release";
#else
            string primaryCfg = "Release";
            string secondaryCfg = "Debug";
#endif
            candidates.Add(Path.Combine(csharpDir, "cli", projectDirName, "bin", primaryCfg, "net8.0", dllFile));
            candidates.Add(Path.Combine(csharpDir, "cli", projectDirName, "bin", secondaryCfg, "net8.0", dllFile));

            foreach (string cand in candidates)
            {
                string full = Path.GetFullPath(cand);
                string rc = Path.Combine(Path.GetDirectoryName(full)!, rcFile);
                if (File.Exists(full) && File.Exists(rc))
                    return full;
            }

            throw new FileNotFoundException(
                $"Could not locate built {dllFile} (with {rcFile}). BaseDirectory={baseDir}; searched:\n  "
                + string.Join("\n  ", candidates.Select(Path.GetFullPath)));
        }

        private static CliOutput RunDotnetCli(string dllPath, string workDir, params string[] args)
        {
            var psi = new ProcessStartInfo("dotnet")
            {
                WorkingDirectory = workDir,
                UseShellExecute = false,
                RedirectStandardInput = true,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                StandardOutputEncoding = Encoding.UTF8,
                StandardErrorEncoding = Encoding.UTF8,
            };
            psi.ArgumentList.Add(dllPath);
            for (int i = 0; i < args.Length; i++)
                psi.ArgumentList.Add(args[i]);

            using Process proc = Process.Start(psi)!;
            proc.StandardInput.Close();
            Task<string> outTask = proc.StandardOutput.ReadToEndAsync();
            Task<string> errTask = proc.StandardError.ReadToEndAsync();
            Assert.True(proc.WaitForExit(120_000), $"CLI timed out: {dllPath} {string.Join(" ", args)}");
            string stdout = outTask.GetAwaiter().GetResult();
            string stderr = errTask.GetAwaiter().GetResult();
            return new CliOutput(proc.ExitCode, stdout, stderr);
        }

        private static CliOutput RunRtPack(string workDir, params string[] args) =>
            RunDotnetCli(LocateCliDll("RtPackCli", "rt-pack"), workDir, args);

        private static CliOutput RunXuastcDec(string workDir, params string[] args) =>
            RunDotnetCli(LocateCliDll("XuastcDecCli", "xuastc-dec"), workDir, args);

        private static string StripDebugBanner(string stdout)
        {
            const string banner = "DEBUG build (assertions enabled)";
            string normalized = stdout.Replace("\r\n", "\n");
#if DEBUG
            Assert.StartsWith(banner + "\n", normalized, StringComparison.Ordinal);
            return normalized.Substring(banner.Length + 1);
#else
            Assert.DoesNotContain(banner, normalized, StringComparison.Ordinal);
            return normalized;
#endif
        }

        private static uint ReadU32LE(byte[] buf, int ofs) =>
            BinaryPrimitives.ReadUInt32LittleEndian(buf.AsSpan(ofs, 4));

        private static ulong ReadU64LE(byte[] buf, int ofs) =>
            BinaryPrimitives.ReadUInt64LittleEndian(buf.AsSpan(ofs, 8));

        private static string[] Listing(string dir) =>
            Directory.GetFileSystemEntries(dir)
                .Select(p => Path.GetFileName(p))
                .OrderBy(n => n, StringComparer.Ordinal)
                .ToArray();

        private static void AssertNoTempFiles(string dir)
        {
            if (Directory.Exists(dir))
                Assert.All(Listing(dir), n => Assert.DoesNotContain(".tmp-", n, StringComparison.Ordinal));
        }

        private static byte[] MakeDeterministicRgba(uint w, uint h, bool forceOpaque = false)
        {
            byte[] px = new byte[(int)(w * h * 4u)];
            int p = 0;
            for (uint y = 0u; y < h; y++)
            {
                for (uint x = 0u; x < w; x++)
                {
                    uint v = unchecked((x * 2_654_435_761u + y * 40_503u) >> 7);
                    px[p++] = unchecked((byte)(x * 7u + y));
                    px[p++] = unchecked((byte)(y * 5u + 3u));
                    px[p++] = unchecked((byte)v);
                    px[p++] = forceOpaque ? (byte)255 : (((x + y) % 9u == 0u) ? (byte)255 : unchecked((byte)(v >> 8)));
                }
            }
            return px;
        }

        private static byte[] MakePngBytes(uint w, uint h, byte[] rgba)
        {
            Assert.True(PngWriter.TryEncodePng(w, h, PngColor.Rgba8, rgba, out byte[] png, out PngError err), err.ToString());
            return png;
        }

        private static byte[] MakeUncompressedTga24(ushort w, ushort h)
        {
            byte[] tga = new byte[18 + w * h * 3];
            tga[2] = 2; // uncompressed true-color
            BinaryPrimitives.WriteUInt16LittleEndian(tga.AsSpan(12, 2), w);
            BinaryPrimitives.WriteUInt16LittleEndian(tga.AsSpan(14, 2), h);
            tga[16] = 24;
            tga[17] = 0x20; // top-down
            for (int i = 18; i < tga.Length; i++)
                tga[i] = (byte)((i * 13) & 0xFF);
            return tga;
        }

        private static byte[] ExtractBlocks(string path)
        {
            byte[] f = File.ReadAllBytes(path);
            string ext = Path.GetExtension(path).ToLowerInvariant();
            if (ext == ".dds")
                return f.AsSpan(148).ToArray();
            if (ext == ".astc")
                return f.AsSpan(16).ToArray();
            int ofs = (int)ReadU64LE(f, 80);
            return f.AsSpan(ofs).ToArray();
        }

        private static ulong Fnv1a64DirHash(string dir)
        {
            ulong h = 0xcbf2_9ce4_8422_2325ul;
            static void Eat(ref ulong hash, ReadOnlySpan<byte> b)
            {
                for (int i = 0; i < b.Length; i++)
                {
                    hash ^= b[i];
                    hash = unchecked(hash * 0x0100_0000_01b3ul);
                }
            }

            foreach (string name in Listing(dir))
            {
                Eat(ref h, Encoding.UTF8.GetBytes(name));
                Eat(ref h, File.ReadAllBytes(Path.Combine(dir, name)));
            }
            return h;
        }

        // =====================================================================
        // RtPackCli tests
        // =====================================================================

        [Fact]
        public void RtPack_FormatFromExtensionOnly_NoContentSniffing()
        {
            string d = MakeTempDir("rtpack_ext");
            byte[] png = MakePngBytes(8u, 8u, MakeDeterministicRgba(8u, 8u));
            byte[] tga = MakeUncompressedTga24(1, 1);

            // PNG renamed to .jpg / .bmp / .tga MUST be rejected (exit 1, no output).
            foreach (string misnamed in new[] { "png.jpg", "png.bmp", "png.tga" })
            {
                File.WriteAllBytes(Path.Combine(d, misnamed), png);
                string outName = misnamed + ".dds";
                CliOutput o = RunRtPack(d, "-format", "bc7", "-output_file", outName, misnamed);
                Assert.Equal(1, o.ExitCode);
                Assert.StartsWith($"ERROR: Failed loading image \"{misnamed}\" (", o.Stderr, StringComparison.Ordinal);
                Assert.False(File.Exists(Path.Combine(d, outName)));
            }

            // 21-byte TGA payload renamed to .png / .jpg / .bmp MUST be rejected (no fall-through to TGA decoder).
            foreach (string misnamed in new[] { "tga.png", "tga.jpg", "tga.bmp" })
            {
                File.WriteAllBytes(Path.Combine(d, misnamed), tga);
                string outName = misnamed + ".dds";
                CliOutput o = RunRtPack(d, "-format", "bc7", "-output_file", outName, misnamed);
                Assert.Equal(1, o.ExitCode);
                Assert.StartsWith($"ERROR: Failed loading image \"{misnamed}\" (", o.Stderr, StringComparison.Ordinal);
                Assert.False(File.Exists(Path.Combine(d, outName)));
            }

            // Other container magics (GIF, PSD, HDR, PNM, WebP) renamed to .tga or .png MUST be rejected.
            (string Tag, byte[] Payload)[] otherContainers =
            {
                ("gif", Encoding.ASCII.GetBytes("GIF89a\x01\x00\x01\x00\x80\x00\x00\xFF\xFF\xFF\x00\x00\x00\x2C\x00\x00\x00\x00")),
                ("psd", Encoding.ASCII.GetBytes("8BPS\x00\x01\x00\x00\x00\x00\x00\x00\x00\x03\x00\x00\x00\x01\x00\x00\x00\x01")),
                ("hdr", Encoding.ASCII.GetBytes("#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 1\n\x00\x00\x00\x00")),
                ("pnm", Encoding.ASCII.GetBytes("P6\n1 1\n255\n\x01\x02\x03\x04\x05\x06\x07\x08\x09\x0A\x0B\x0C")),
                ("webp", Encoding.ASCII.GetBytes("RIFF\x10\x00\x00\x00WEBPVP8 \x04\x00\x00\x00\x00\x00\x00\x00")),
            };

            foreach (var (tag, payload) in otherContainers)
            {
                Assert.False(ImageLoader.TryDecode(payload, InputFormat.Tga, out _, out _), $"{tag} as TGA");
                Assert.False(ImageLoader.TryDecode(payload, InputFormat.Png, out _, out _), $"{tag} as PNG");
            }

            // Valid .tga decodes fine when named .tga.
            File.WriteAllBytes(Path.Combine(d, "valid.tga"), tga);
            CliOutput tgaOk = RunRtPack(d, "-format", "bc7", "-quiet", "-output_file", "valid_tga.dds", "valid.tga");
            Assert.Equal(0, tgaOk.ExitCode);
            Assert.True(File.Exists(Path.Combine(d, "valid_tga.dds")));

            // Upper-case .PNG produces identical blocks to lower-case .png.
            File.WriteAllBytes(Path.Combine(d, "UP.PNG"), png);
            File.WriteAllBytes(Path.Combine(d, "lower.png"), png);
            Assert.Equal(0, RunRtPack(d, "-format", "bc7", "-quiet", "-output_file", "up.dds", "UP.PNG").ExitCode);
            Assert.Equal(0, RunRtPack(d, "-format", "bc7", "-quiet", "-output_file", "lower.dds", "lower.png").ExitCode);
            Assert.Equal(
                ExtractBlocks(Path.Combine(d, "up.dds")),
                ExtractBlocks(Path.Combine(d, "lower.dds")));

            AssertNoTempFiles(d);
        }

        [Fact]
        public void RtPack_SameFileOverwriteProtection_DirectAndDirectoryAlias()
        {
            string d = MakeTempDir("rtpack_samefile");
            string realDir = Path.Combine(d, "real_dir");
            string linkDir = Path.Combine(d, "link_dir");
            Directory.CreateDirectory(realDir);

            byte[] png = MakePngBytes(8u, 8u, MakeDeterministicRgba(8u, 8u));
            string realIn = Path.Combine(realDir, "in.png");
            File.WriteAllBytes(realIn, png);

            // Direct overwrite attempt must fail and leave input untouched.
            CliOutput direct = RunRtPack(realDir, "-format", "bc7", "-output_file", "in.png", "in.png");
            Assert.Equal(1, direct.ExitCode);
            Assert.Contains("is the input file", direct.Stderr, StringComparison.Ordinal);
            Assert.Equal(png, File.ReadAllBytes(realIn));

            // Directory alias: Windows directory junction (mklink /J) or Unix directory symlink.
            bool aliasCreated = false;
            if (RuntimeInformation.IsOSPlatform(OSPlatform.Windows))
            {
                var psi = new ProcessStartInfo("cmd.exe")
                {
                    UseShellExecute = false,
                    RedirectStandardInput = true,
                    RedirectStandardOutput = true,
                    RedirectStandardError = true,
                };
                psi.ArgumentList.Add("/c");
                psi.ArgumentList.Add("mklink");
                psi.ArgumentList.Add("/J");
                psi.ArgumentList.Add(linkDir);
                psi.ArgumentList.Add(realDir);
                using Process p = Process.Start(psi)!;
                p.StandardInput.Close();
                p.WaitForExit();
                aliasCreated = p.ExitCode == 0 && Directory.Exists(linkDir);
            }
            else
            {
                Directory.CreateSymbolicLink(linkDir, realDir);
                aliasCreated = Directory.Exists(linkDir);
            }

            Assert.True(aliasCreated, "failed to create directory alias (junction/symlink)");

            string aliasedOut = Path.Combine(linkDir, "in.png");
            Assert.True(RtPackProgram.SameFile(aliasedOut, realIn));
            Assert.True(RtPackProgram.SameFile(realIn, aliasedOut));

            CliOutput viaDirAlias = RunRtPack(d, "-format", "bc7", "-output_file", aliasedOut, realIn);
            Assert.Equal(1, viaDirAlias.ExitCode);
            Assert.Contains("is the input file", viaDirAlias.Stderr, StringComparison.Ordinal);
            Assert.Equal(png, File.ReadAllBytes(realIn));

            // On Unix, also verify file-symlink alias detection.
            if (!RuntimeInformation.IsOSPlatform(OSPlatform.Windows))
            {
                string symIn = Path.Combine(d, "sym_in.png");
                File.CreateSymbolicLink(symIn, realIn);
                Assert.True(RtPackProgram.SameFile(symIn, realIn));
                CliOutput viaFileSym = RunRtPack(d, "-format", "bc7", "-output_file", symIn, realIn);
                Assert.Equal(1, viaFileSym.ExitCode);
                Assert.Contains("is the input file", viaFileSym.Stderr, StringComparison.Ordinal);
                Assert.Equal(png, File.ReadAllBytes(realIn));
            }

            AssertNoTempFiles(realDir);
            AssertNoTempFiles(d);
        }

        [Fact]
        public void RtPack_EndToEndContainersOptionsAndErrors()
        {
            string d = MakeTempDir("rtpack_e2e");
            byte[] rgba = MakeDeterministicRgba(13u, 9u);
            File.WriteAllBytes(Path.Combine(d, "a.png"), MakePngBytes(13u, 9u, rgba));

            // 1. Default BC7 KTX2 + warning + banner
            CliOutput def = RunRtPack(d, "a.png");
            Assert.Equal(0, def.ExitCode);
            string defOut = StripDebugBanner(def.Stdout);
            Assert.StartsWith("rt-pack v", defOut, StringComparison.Ordinal);
            Assert.Contains("Warning: no -format specified; defaulting to BC7", defOut, StringComparison.Ordinal);
            byte[] ktx2 = File.ReadAllBytes(Path.Combine(d, "a.ktx2"));
            Assert.True(ktx2.AsSpan(0, 12).SequenceEqual(Ktx2File.Identifier));
            Assert.Equal((146u, 13u, 9u), (ReadU32LE(ktx2, 12), ReadU32LE(ktx2, 20), ReadU32LE(ktx2, 24)));
            Assert.Equal(4 * 3 * 16, ExtractBlocks(Path.Combine(d, "a.ktx2")).Length);

            // 2. DDS linear BC7
            CliOutput dds = RunRtPack(d, "-format", "bc7", "-linear", "-output_file", "a.dds", "a.png");
            Assert.Equal(0, dds.ExitCode);
            byte[] ddsBytes = File.ReadAllBytes(Path.Combine(d, "a.dds"));
            Assert.Equal((0x8_1007u, 4u * 3u * 16u, 98u), (ReadU32LE(ddsBytes, 8), ReadU32LE(ddsBytes, 20), ReadU32LE(ddsBytes, 128)));

            // 3. ASTC_4x4 -astc_rt to .astc and .ktx2
            CliOutput astc = RunRtPack(d, "-format", "ASTC_4x4", "-astc_rt", "-quiet", "-output_file", "a.astc", "a.png");
            Assert.Equal(0, astc.ExitCode);
            byte[] astcBytes = File.ReadAllBytes(Path.Combine(d, "a.astc"));
            Assert.Equal(new byte[] { 0x13, 0xAB, 0xA1, 0x5C, 4, 4, 1, 13, 0, 0, 9, 0, 0, 1, 0, 0 }, astcBytes.AsSpan(0, 16).ToArray());

            // 4. -y_flip + -ensure_divisible_by_4_replicate (and alias -ensure_divisible_by_4)
            byte[] flipped = new byte[rgba.Length];
            for (int y = 0; y < 9; y++)
                Buffer.BlockCopy(rgba, (8 - y) * 13 * 4, flipped, y * 13 * 4, 13 * 4);
            byte[] padded = new byte[16 * 12 * 4];
            for (int y = 0; y < 12; y++)
            {
                int sy = Math.Min(y, 8);
                for (int x = 0; x < 16; x++)
                {
                    int sx = Math.Min(x, 12);
                    Buffer.BlockCopy(flipped, (sy * 13 + sx) * 4, padded, (y * 16 + x) * 4, 4);
                }
            }
            File.WriteAllBytes(Path.Combine(d, "padded_flip.png"), MakePngBytes(16u, 12u, padded));

            Assert.Equal(0, RunRtPack(d, "-format", "bc7", "-y_flip", "-ensure_divisible_by_4_replicate", "-output_file", "fy1.ktx2", "a.png").ExitCode);
            Assert.Equal(0, RunRtPack(d, "-format", "bc7", "-y_flip", "-ensure_divisible_by_4", "-output_file", "fy2.ktx2", "a.png").ExitCode);
            Assert.Equal(0, RunRtPack(d, "-format", "bc7", "-output_file", "pf.ktx2", "padded_flip.png").ExitCode);

            byte[] fy1 = File.ReadAllBytes(Path.Combine(d, "fy1.ktx2"));
            Assert.Equal(fy1, File.ReadAllBytes(Path.Combine(d, "fy2.ktx2")));
            Assert.Equal((16u, 12u), (ReadU32LE(fy1, 20), ReadU32LE(fy1, 24)));
            Assert.Equal(ExtractBlocks(Path.Combine(d, "fy1.ktx2")), ExtractBlocks(Path.Combine(d, "pf.ktx2")));
            Assert.Contains("KTXorientation", Encoding.ASCII.GetString(fy1), StringComparison.Ordinal);
            Assert.DoesNotContain("KTXorientation", Encoding.ASCII.GetString(File.ReadAllBytes(Path.Combine(d, "pf.ktx2"))), StringComparison.Ordinal);

            // 5. -swizzle and -no_alpha rules
            byte[] rgaaNoAlpha = new byte[rgba.Length];
            for (int i = 0; i < rgba.Length; i += 4)
            {
                rgaaNoAlpha[i + 0] = rgba[i + 0];
                rgaaNoAlpha[i + 1] = rgba[i + 1];
                rgaaNoAlpha[i + 2] = rgba[i + 3];
                rgaaNoAlpha[i + 3] = 255;
            }
            File.WriteAllBytes(Path.Combine(d, "rgaa_ref.png"), MakePngBytes(13u, 9u, rgaaNoAlpha));
            Assert.Equal(0, RunRtPack(d, "-format", "bc7", "-quiet", "-dds", "-no_alpha", "-swizzle", "rgaa", "-output_file", "swz1.dds", "a.png").ExitCode);
            Assert.Equal(0, RunRtPack(d, "-format", "bc7", "-quiet", "-dds", "-output_file", "swz2.dds", "rgaa_ref.png").ExitCode);
            Assert.Equal(ExtractBlocks(Path.Combine(d, "swz1.dds")), ExtractBlocks(Path.Combine(d, "swz2.dds")));

            // ASTC KTX2 DFD alpha flag: alpha input has channel id 3, -no_alpha clears it to 0, -swizzle rrrg sets it to 3.
            Assert.Equal(0, RunRtPack(d, "-format", "ASTC_4x4", "-astc_rt", "-output_file", "alpha_yes.ktx2", "a.png").ExitCode);
            Assert.Equal(3, File.ReadAllBytes(Path.Combine(d, "alpha_yes.ktx2"))[104 + 31]);
            Assert.Equal(0, RunRtPack(d, "-format", "ASTC_4x4", "-astc_rt", "-no_alpha", "-output_file", "alpha_no.ktx2", "a.png").ExitCode);
            Assert.Equal(0, File.ReadAllBytes(Path.Combine(d, "alpha_no.ktx2"))[104 + 31]);
            Assert.Equal(0, RunRtPack(d, "-format", "ASTC_4x4", "-astc_rt", "-no_alpha", "-swizzle", "rrrg", "-output_file", "alpha_swz.ktx2", "a.png").ExitCode);
            Assert.Equal(3, File.ReadAllBytes(Path.Combine(d, "alpha_swz.ktx2"))[104 + 31]);

            // 6. Error exit codes write nothing
            string errDir = MakeTempDir("rtpack_errs");
            File.WriteAllBytes(Path.Combine(errDir, "in.png"), MakePngBytes(8u, 8u, MakeDeterministicRgba(8u, 8u)));
            string[][] badInvocations =
            {
                new[] { "-format", "astc_4x4", "in.png" },
                new[] { "-astc_rt", "in.png" },
                new[] { "-format", "astc_4x4", "-astc_rt", "-dds", "in.png" },
                new[] { "-format", "bc7", "-container", "astc", "-output_file", "o.astc", "in.png" },
                new[] { "-format", "bc1", "in.png" },
                new[] { "-format", "nope", "in.png" },
                new[] { "-format", "bc7", "-bc7f_flags", "4", "in.png" },
                new[] { "-format", "bc7", "-output_file", "z.ktx", "in.png" },
                new[] { "-format", "bc7", "missing.png" },
                new[] { "-format", "bc7", "in.gif" },
            };
            foreach (string[] inv in badInvocations)
            {
                CliOutput o = RunRtPack(errDir, inv);
                Assert.Equal(1, o.ExitCode);
                Assert.StartsWith("ERROR: ", o.Stderr, StringComparison.Ordinal);
                Assert.Equal(new[] { "in.png" }, Listing(errDir));
            }

            // 7. Special device destination (/dev/null on Unix, NUL on Windows) and Unix symlinks
            if (RuntimeInformation.IsOSPlatform(OSPlatform.Windows))
            {
                CliOutput nulDds = RunRtPack(d, "-format", "bc7", "-dds", "-output_file", "NUL", "a.png");
                Assert.Equal(0, nulDds.ExitCode);
            }
            else
            {
                CliOutput nullDds = RunRtPack(d, "-format", "bc7", "-dds", "-output_file", "/dev/null", "a.png");
                Assert.Equal(0, nullDds.ExitCode);

                CliOutput nullKtx2 = RunRtPack(d, "-format", "bc7", "-ktx2", "-output_file", "/dev/null", "a.png");
                Assert.Equal(0, nullKtx2.ExitCode);

                // Symlink to /dev/null with .astc extension exercises symlink resolution + /dev/null on .astc path!
                string astcNullLink = Path.Combine(d, "null_target.astc");
                File.CreateSymbolicLink(astcNullLink, "/dev/null");
                CliOutput nullAstc = RunRtPack(d, "-format", "ASTC_4x4", "-astc_rt", "-output_file", astcNullLink, "a.png");
                Assert.Equal(0, nullAstc.ExitCode);
                Assert.Equal("/dev/null", new FileInfo(astcNullLink).LinkTarget);

                // Dangling symlink preservation for .astc output!
                string dangleAstcLink = Path.Combine(d, "dangle.astc");
                string dangleAstcTarget = Path.Combine(d, "real_target.astc");
                File.CreateSymbolicLink(dangleAstcLink, "real_target.astc");
                CliOutput symAstc = RunRtPack(d, "-format", "ASTC_4x4", "-astc_rt", "-output_file", dangleAstcLink, "a.png");
                Assert.Equal(0, symAstc.ExitCode);
                Assert.Equal("real_target.astc", new FileInfo(dangleAstcLink).LinkTarget);
                Assert.True(File.Exists(dangleAstcTarget));
                Assert.Equal(astcBytes, File.ReadAllBytes(dangleAstcTarget));
            }

            AssertNoTempFiles(d);
        }

        // =====================================================================
        // XuastcDecCli tests
        // =====================================================================

        [Fact]
        public void XuastcDec_InfoValidateUnpackAndOptions()
        {
            string f = XuastcData("c_arith_8x8_mips_primed.ktx2");
            string d = MakeTempDir("xuastc_e2e");

            // info
            CliOutput info = RunXuastcDec(d, "info", f);
            Assert.Equal(0, info.ExitCode);
            string infoOut = StripDebugBanner(info.Stdout);
            Assert.Contains("Format: XUASTC LDR 8x8", infoOut, StringComparison.Ordinal);
            Assert.Contains("Image L8 Y0 F0: 1x1", infoOut, StringComparison.Ordinal);

            // validate (threads 1, 2, 0 and quiet)
            Assert.Equal(0, RunXuastcDec(d, "validate", f, "--threads", "1").ExitCode);
            Assert.Equal(0, RunXuastcDec(d, "validate", f, "--threads", "2").ExitCode);
            CliOutput valQuiet = RunXuastcDec(d, "validate", f, "--threads", "0", "-q");
            Assert.Equal(0, valQuiet.ExitCode);
            Assert.Equal(string.Empty, StripDebugBanner(valQuiet.Stdout));

            // unpack (threads 1 vs threads 0) and decode alias
            string dT1 = Path.Combine(d, "t1");
            string dT0 = Path.Combine(d, "t0");
            string dAlias = Path.Combine(d, "alias");
            Assert.Equal(0, RunXuastcDec(d, "unpack", f, "--out-dir", dT1, "--threads", "1").ExitCode);
            Assert.Equal(0, RunXuastcDec(d, "unpack", f, "--out-dir", dT0, "--threads", "0", "-q").ExitCode);
            Assert.Equal(0, RunXuastcDec(d, "decode", f, "--out-dir", dAlias, "-q").ExitCode);

            string[] filesT1 = Listing(dT1);
            Assert.Equal(27, filesT1.Length);
            Assert.Equal(filesT1, Listing(dT0));
            Assert.Equal(filesT1, Listing(dAlias));
            foreach (string name in filesT1)
            {
                byte[] b1 = File.ReadAllBytes(Path.Combine(dT1, name));
                Assert.Equal(b1, File.ReadAllBytes(Path.Combine(dT0, name)));
                Assert.Equal(b1, File.ReadAllBytes(Path.Combine(dAlias, name)));
            }

            // Pinned default unpack hash (matches rust/xuastc-dec-cli/tests/cli.rs)
            Assert.Equal(0xf780_2fe5_2783_3ccaul, Fnv1a64DirHash(dT1));

            // --dds-mip-chain + pinned hash + rerun overwrite
            string dChain = Path.Combine(d, "chain");
            for (int round = 0; round < 2; round++)
            {
                CliOutput ch = RunXuastcDec(d, "unpack", f, "--out-dir", dChain, "--dds-mip-chain", "-q");
                Assert.Equal(0, ch.ExitCode);
                Assert.Equal(19, Listing(dChain).Length);
                Assert.Equal(0xda1d_f7d1_3084_8f78ul, Fnv1a64DirHash(dChain));
                AssertNoTempFiles(dChain);
            }

            byte[] chainDds = File.ReadAllBytes(Path.Combine(dChain, "Y0_F0_mips.dds"));
            Assert.Equal(9u, ReadU32LE(chainDds, 28));

            // --deblock on / off
            string dDebOn = Path.Combine(d, "deblock_on");
            string dDebOff = Path.Combine(d, "deblock_off");
            Assert.Equal(0, RunXuastcDec(d, "unpack", f, "--out-dir", dDebOn, "--deblock", "on", "--no-dds", "--no-astc", "-q").ExitCode);
            Assert.Equal(0, RunXuastcDec(d, "unpack", f, "--out-dir", dDebOff, "--deblock", "off", "--no-dds", "--no-astc", "-q").ExitCode);
            Assert.Equal(9, Listing(dDebOn).Length);
            Assert.Equal(9, Listing(dDebOff).Length);

            // --high-quality changes only BC7 (PNG stays identical)
            string dHq = Path.Combine(d, "hq");
            Assert.Equal(0, RunXuastcDec(d, "unpack", f, "--out-dir", dHq, "--high-quality", "-q").ExitCode);
            Assert.Equal(
                File.ReadAllBytes(Path.Combine(dT1, "L0_Y0_F0.png")),
                File.ReadAllBytes(Path.Combine(dHq, "L0_Y0_F0.png")));
            Assert.Equal(
                File.ReadAllBytes(Path.Combine(dT1, "L0_Y0_F0.dds")).Length,
                File.ReadAllBytes(Path.Combine(dHq, "L0_Y0_F0.dds")).Length);

            // --no-dds warnings still print under -q
            string dWarn = Path.Combine(d, "nodds_warn");
            CliOutput warn = RunXuastcDec(d, "unpack", f, "--out-dir", dWarn, "--no-dds", "--dds-mip-chain", "--high-quality", "-q");
            Assert.Equal(0, warn.ExitCode);
            Assert.Contains("Warning: --dds-mip-chain has no effect with --no-dds", warn.Stdout, StringComparison.Ordinal);
            Assert.Contains("Warning: --high-quality has no effect with --no-dds", warn.Stdout, StringComparison.Ordinal);
            Assert.Equal(string.Empty, warn.Stderr);
            Assert.All(Listing(dWarn), n => Assert.False(n.EndsWith(".dds", StringComparison.Ordinal)));

            // --prefix
            string dPre = Path.Combine(d, "prefix");
            Assert.Equal(0, RunXuastcDec(d, "unpack", f, "--out-dir", dPre, "--prefix", "-q").ExitCode);
            Assert.Equal(27, Listing(dPre).Length);
            Assert.All(Listing(dPre), n => Assert.StartsWith("c_arith_8x8_mips_primed_", n, StringComparison.Ordinal));
        }

        [Fact]
        public void XuastcDec_ExitCodesAndFailedUnpackWritesNothing()
        {
            string f = XuastcData("c_arith_8x8_mips_primed.ktx2");
            string d = MakeTempDir("xuastc_errs");

            // Usage errors -> exit 2 with --help hint
            foreach (string[] badArgs in new[]
            {
                new[] { "bogus" },
                new[] { "info", f, "--threads", "2" },
                new[] { "info", f, "--quiet" },
                new[] { "validate", f, "--prefix" },
                new[] { "validate", f, "--no-dds" },
                new[] { "info", "--bogus", "x" },
            })
            {
                CliOutput o = RunXuastcDec(d, badArgs);
                Assert.Equal(2, o.ExitCode);
                Assert.Contains("--help", o.Stderr, StringComparison.Ordinal);
            }

            // I/O errors -> exit 2 without --help hint
            CliOutput missing = RunXuastcDec(d, "info", "no_such_file.ktx2");
            Assert.Equal(2, missing.ExitCode);
            Assert.Contains("file not found", missing.Stderr, StringComparison.Ordinal);
            Assert.DoesNotContain("--help", missing.Stderr, StringComparison.Ordinal);

            CliOutput isDir = RunXuastcDec(d, "info", d);
            Assert.Equal(2, isDir.ExitCode);
            Assert.Contains("is a directory", isDir.Stderr, StringComparison.Ordinal);
            Assert.DoesNotContain("--help", isDir.Stderr, StringComparison.Ordinal);

            // Non-KTX2 -> exit 1
            string notKtx2 = Path.Combine(d, "bad.ktx2");
            File.WriteAllBytes(notKtx2, Encoding.ASCII.GetBytes("not a ktx2 file at all"));
            Assert.Equal(1, RunXuastcDec(d, "info", notKtx2).ExitCode);

            // Patched DFD colorModel = 163 (ETC1S) -> exit 1 naming ETC1S
            byte[] k = File.ReadAllBytes(f);
            int dfd = (int)ReadU32LE(k, 48);
            k[dfd + 12] = 163;
            string etcPath = Path.Combine(d, "etc1s_like.ktx2");
            File.WriteAllBytes(etcPath, k);
            CliOutput etcOut = RunXuastcDec(d, "info", etcPath);
            Assert.Equal(1, etcOut.ExitCode);
            Assert.Contains("is ETC1S, not XUASTC LDR", etcOut.Stderr, StringComparison.Ordinal);
            Assert.Contains("basisu_unpack", etcOut.Stderr, StringComparison.Ordinal);
            Assert.DoesNotContain("--help", etcOut.Stderr, StringComparison.Ordinal);

            // Corrupt last level (L8): decode fails -> exit 1, new out-dir NOT created, existing files untouched!
            byte[] badLast = File.ReadAllBytes(f);
            int levels = (int)ReadU32LE(badLast, 40);
            Assert.Equal(9, levels);
            int l8Off = (int)ReadU64LE(badLast, 80 + 24 * 8);
            int l8Len = (int)ReadU64LE(badLast, 80 + 24 * 8 + 8);
            badLast.AsSpan(l8Off, l8Len).Fill(0xA5);
            string badLastPath = Path.Combine(d, "bad_last_level.ktx2");
            File.WriteAllBytes(badLastPath, badLast);

            CliOutput valBad = RunXuastcDec(d, "validate", badLastPath);
            Assert.Equal(1, valBad.ExitCode);
            Assert.Contains("level 8", valBad.Stderr, StringComparison.Ordinal);

            string newOut = Path.Combine(d, "never_created");
            CliOutput unpackBadNew = RunXuastcDec(d, "unpack", badLastPath, "--out-dir", newOut);
            Assert.Equal(1, unpackBadNew.ExitCode);
            Assert.False(Directory.Exists(newOut));
            Assert.DoesNotContain("wrote", unpackBadNew.Stdout, StringComparison.Ordinal);

            string existingOut = Path.Combine(d, "existing_good");
            Assert.Equal(0, RunXuastcDec(d, "unpack", f, "--out-dir", existingOut, "-q").ExitCode);
            ulong hashBefore = Fnv1a64DirHash(existingOut);
            string[] namesBefore = Listing(existingOut);

            CliOutput unpackBadExisting = RunXuastcDec(d, "unpack", badLastPath, "--out-dir", existingOut);
            Assert.Equal(1, unpackBadExisting.ExitCode);
            Assert.Equal(namesBefore, Listing(existingOut));
            Assert.Equal(hashBefore, Fnv1a64DirHash(existingOut));
            AssertNoTempFiles(existingOut);

            // Mid-unpack write failure (blocker directory on L1_Y0_F0.png) -> exit 2 reporting 4 prior files
            string writeFailDir = Path.Combine(d, "write_fail");
            Directory.CreateDirectory(Path.Combine(writeFailDir, "L1_Y0_F0.png", "blocker"));
            CliOutput wf = RunXuastcDec(d, "unpack", f, "--out-dir", writeFailDir, "-q");
            Assert.Equal(2, wf.ExitCode);
            Assert.Contains("cannot write", wf.Stderr, StringComparison.Ordinal);
            Assert.Contains("L1_Y0_F0.png", wf.Stderr, StringComparison.Ordinal);
            Assert.Contains("4 complete file(s) were written before it", wf.Stderr, StringComparison.Ordinal);
            Assert.DoesNotContain("--help", wf.Stderr, StringComparison.Ordinal);
            AssertNoTempFiles(writeFailDir);
        }

        [Fact]
        public async Task XuastcDec_OutFile_SpecialFilesAndSymlinkPreservation()
        {
            // Direct special device check (NUL on Windows, /dev/null on Unix)
            string nullDev = RuntimeInformation.IsOSPlatform(OSPlatform.Windows) ? "NUL" : "/dev/null";
            Assert.True(OutFile.TryWriteAtomic(nullDev, Encoding.ASCII.GetBytes("discarded"), out string? devErr), devErr);

            if (RuntimeInformation.IsOSPlatform(OSPlatform.Windows))
                return;

            string d = MakeTempDir("xuastc_unix_outfile");

            // Symlink preservation through real xuastc-dec unpack!
            string realPng = Path.Combine(d, "real_l0.png");
            File.WriteAllBytes(realPng, Encoding.ASCII.GetBytes("stale"));
            string symPng = Path.Combine(d, "L0_Y0_F0.png");
            File.CreateSymbolicLink(symPng, "real_l0.png");

            // Dangling symlink preservation for L0_Y0_F0.astc!
            string dangleAstc = Path.Combine(d, "L0_Y0_F0.astc");
            string realAstc = Path.Combine(d, "created_l0.astc");
            File.CreateSymbolicLink(dangleAstc, "created_l0.astc");

            // Symlink to /dev/null for L0_Y0_F0.dds!
            string nullDdsLink = Path.Combine(d, "L0_Y0_F0.dds");
            File.CreateSymbolicLink(nullDdsLink, "/dev/null");

            string f = XuastcData("c_hybrid_8x8_primed.ktx2");
            CliOutput o = RunXuastcDec(d, "unpack", f, "--out-dir", d, "-q");
            Assert.Equal(0, o.ExitCode);

            Assert.Equal("real_l0.png", new FileInfo(symPng).LinkTarget);
            Assert.True(File.ReadAllBytes(realPng).AsSpan(0, 8).SequenceEqual(PngWriter.Signature));

            Assert.Equal("created_l0.astc", new FileInfo(dangleAstc).LinkTarget);
            Assert.True(File.Exists(realAstc));
            Assert.True(File.ReadAllBytes(realAstc).AsSpan(0, 4).SequenceEqual(AstcFile.Magic));

            Assert.Equal("/dev/null", new FileInfo(nullDdsLink).LinkTarget);

            // Direct OutFile FIFO test
            string fifo = Path.Combine(d, "out.fifo");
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

            byte[] payload = Encoding.ASCII.GetBytes("xuastc_outfile_fifo");
            Task<byte[]> reader = Task.Run(() => File.ReadAllBytes(fifo));
            await Task.Delay(50).ConfigureAwait(true);
            Assert.True(OutFile.TryWriteAtomic(fifo, payload, out string? fifoErr), fifoErr);
            Task completed = await Task.WhenAny(reader, Task.Delay(TimeSpan.FromSeconds(10))).ConfigureAwait(true);
            Assert.True(ReferenceEquals(completed, reader), "FIFO reader timed out");
            Assert.Equal(payload, await reader.ConfigureAwait(true));

            AssertNoTempFiles(d);
        }
    }
}
