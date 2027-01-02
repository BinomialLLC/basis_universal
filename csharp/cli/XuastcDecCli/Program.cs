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

// Rust: rust/xuastc-dec-cli/src/main.rs

using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using BasisUniversal.TexFiles;
using BasisUniversal.XuastcDec;
using BasisUniversal.XuastcDec.Ktx2;
using BasisUniversal.XuastcDec.Xuastc;
using BasisUniversal.XuastcDec.ZstdSharp;
using Decoder = BasisUniversal.XuastcDec.Decoder;

namespace BasisUniversal.XuastcDecCli
{
    /// <summary>
    /// <c>xuastc-dec</c>: command line tool for inspecting, validating, and decoding XUASTC LDR <c>.ktx2</c> files.
    /// 1-to-1 C# port of <c>rust/xuastc-dec-cli/src/main.rs</c>.
    /// </summary>
    internal static class Program
    {
        /// <summary>The CLI package version.</summary>
        private const string CliVersion = "0.1.0";

        /// <summary>The library version.</summary>
        private const string LibVersion = "0.1.0";

        /// <summary>The debug build banner (matches C++ <c>basisu_debug_build.h</c> and Rust <c>tex_files::DEBUG_BUILD_BANNER</c>).</summary>
        private const string DebugBuildBanner = "DEBUG build (assertions enabled)";

        /// <summary>The kinds of command failure; each has its exit code.</summary>
        private enum FailKind
        {
            /// <summary>No failure.</summary>
            None = 0,
            /// <summary>A command-line mistake: exit 2, plus the "run --help" hint.</summary>
            Usage = 1,
            /// <summary>A file system / I/O problem: exit 2, no hint.</summary>
            Io = 2,
            /// <summary>The file was rejected or an image failed to decode: exit 1.</summary>
            Rejected = 3,
            /// <summary>The reader of our stdout went away (broken pipe): stop quietly, exit 0.</summary>
            BrokenPipe = 4,
        }

        private static int ExitCodeFor(FailKind kind) => kind switch
        {
            FailKind.None => 0,
            FailKind.Usage => 2,
            FailKind.Io => 2,
            FailKind.Rejected => 1,
            FailKind.BrokenPipe => 0,
            _ => 2,
        };

        /// <summary>A command failure: its kind and message (printed to stderr, except for a broken pipe).</summary>
        private readonly struct Failure
        {
            public static readonly Failure Ok = default;

            public FailKind Kind { get; }
            public string Msg { get; }

            public bool IsOk => Kind == FailKind.None;

            public Failure(FailKind kind, string msg)
            {
                Kind = kind;
                Msg = msg;
            }
        }

        private static Failure Usage(string msg) => new Failure(FailKind.Usage, msg);
        private static Failure IoError(string msg) => new Failure(FailKind.Io, msg);
        private static Failure Fail(string msg) => new Failure(FailKind.Rejected, msg);

        private static bool IsBrokenPipe(IOException ex)
        {
            int hr = ex.HResult;
            int win32 = hr & 0xFFFF;
            if (RuntimeInformation.IsOSPlatform(OSPlatform.Windows))
                return win32 == 109 || win32 == 232; // ERROR_BROKEN_PIPE, ERROR_NO_DATA
            return hr == 32 || win32 == 32; // EPIPE
        }

        private static Failure WriteFailure(IOException ex)
        {
            if (IsBrokenPipe(ex))
                return new Failure(FailKind.BrokenPipe, string.Empty);
            return IoError(FormattableString.Invariant($"cannot write to stdout: {ex.Message}"));
        }

        private static bool TryOutLine(TextWriter w, out Failure failure)
        {
            try
            {
                w.WriteLine();
                failure = Failure.Ok;
                return true;
            }
            catch (IOException ex)
            {
                failure = WriteFailure(ex);
                return false;
            }
        }

        private static bool TryOutLine(TextWriter w, string text, out Failure failure)
        {
            try
            {
                w.WriteLine(text);
                failure = Failure.Ok;
                return true;
            }
            catch (IOException ex)
            {
                failure = WriteFailure(ex);
                return false;
            }
        }

        private static bool TryOut(TextWriter w, string text, out Failure failure)
        {
            try
            {
                w.Write(text);
                failure = Failure.Ok;
                return true;
            }
            catch (IOException ex)
            {
                failure = WriteFailure(ex);
                return false;
            }
        }

        private static bool TryFlush(TextWriter w, out Failure failure)
        {
            try
            {
                w.Flush();
                failure = Failure.Ok;
                return true;
            }
            catch (IOException ex)
            {
                failure = WriteFailure(ex);
                return false;
            }
        }

        private static void ErrLine(string text)
        {
            try
            {
                Console.Error.WriteLine(text);
            }
            catch (IOException)
            {
                // Ignore closed stderr, matching Rust's `let _ = writeln!(e, ...)`.
            }
        }

        /// <summary>Prints the usage text to stdout.</summary>
        private static bool TryPrintHelp(TextWriter w, out Failure failure)
        {
            if (!TryOutLine(w, FormattableString.Invariant($"xuastc-dec {CliVersion} - C# decoder for XUASTC LDR .ktx2 files (Basis Universal)"), out failure)) return false;
            if (!TryOutLine(w, out failure)) return false;
            if (!TryOutLine(w, "Usage:", out failure)) return false;
            if (!TryOutLine(w, "  xuastc-dec info FILE.ktx2", out failure)) return false;
            if (!TryOutLine(w, "  xuastc-dec validate FILE.ktx2 [--threads N] [--quiet]", out failure)) return false;
            if (!TryOutLine(w, "  xuastc-dec unpack FILE.ktx2 [--out-dir DIR] [--prefix] [--deblock default|on|off] [--threads N] [--quiet]", out failure)) return false;
            if (!TryOutLine(w, "                    [--no-astc] [--no-dds] [--dds-mip-chain] [--high-quality]", out failure)) return false;
            if (!TryOutLine(w, "  xuastc-dec --help | --version", out failure)) return false;
            if (!TryOutLine(w, out failure)) return false;
            if (!TryOutLine(w, "Commands:", out failure)) return false;
            if (!TryOutLine(w, "  info      print the container, DFD / key-value essentials and every image's XUASTC stream facts", out failure)) return false;
            if (!TryOutLine(w, "  validate  decode every image to ASTC blocks and RGBA8; exit 0 iff all decode", out failure)) return false;
            if (!TryOutLine(w, "  unpack    write DIR/L<level>_Y<layer>_F<face>.astc (native ASTC blocks), .png (RGBA8) and .dds (BC7)", out failure)) return false;
            if (!TryOutLine(w, "            per image, listing every file written (\"decode\" is accepted as an alias). Every image is", out failure)) return false;
            if (!TryOutLine(w, "            decoded in memory first: a decode error writes no file at all; each file is written", out failure)) return false;
            if (!TryOutLine(w, "            atomically (a temporary file renamed onto its name), never left partial", out failure)) return false;
            if (!TryOutLine(w, out failure)) return false;
            if (!TryOutLine(w, "Options:", out failure)) return false;
            if (!TryOutLine(w, "  --out-dir DIR      output directory for unpack (created if missing; default: the current directory)", out failure)) return false;
            if (!TryOutLine(w, "  --prefix           unpack: start each output name with the input file's name (FILE_L0_Y0_F0.png, ...)", out failure)) return false;
            if (!TryOutLine(w, "  --deblock MODE     RGBA8 / BC7 deblocking: default (the file's DeblockFilterID), on, off", out failure)) return false;
            if (!TryOutLine(w, "  --no-astc          unpack: don't write the .astc files", out failure)) return false;
            if (!TryOutLine(w, "  --no-dds           unpack: don't write the BC7 .dds files", out failure)) return false;
            if (!TryOutLine(w, "  --dds-mip-chain    unpack: one BC7 .dds per layer / face with all mip levels (Y<layer>_F<face>_mips.dds,", out failure)) return false;
            if (!TryOutLine(w, "                     plus Y<layer>_cube.dds / array.dds), instead of one .dds per level", out failure)) return false;
            if (!TryOutLine(w, "  --high-quality     unpack: BC7 encoder's higher quality (slower) mode", out failure)) return false;
            if (!TryOutLine(w, "  --threads N        1 = serial, N > 1 = threaded, 0 = all CPUs (default); same output either way", out failure)) return false;
            if (!TryOutLine(w, "  -q, --quiet        validate / unpack: no informational output (warnings and errors are still shown)", out failure)) return false;
            if (!TryOutLine(w, "  -h, --help         print this help", out failure)) return false;
            if (!TryOutLine(w, "  -V, --version      print the tool and library versions", out failure)) return false;
            if (!TryOutLine(w, out failure)) return false;
            if (!TryOutLine(w, "Exit codes: 0 success, 1 file rejected / decode failed, 2 usage or I/O error.", out failure)) return false;
            return true;
        }

        /// <summary>Prints the tool and library versions to stdout.</summary>
        private static bool TryPrintVersion(TextWriter w, out Failure failure)
        {
            return TryOutLine(w, FormattableString.Invariant($"xuastc-dec {CliVersion} (library xuastc_dec {LibVersion})"), out failure);
        }

        /// <summary>Parsed command line options.</summary>
        private sealed class Opts
        {
            public string Input = string.Empty;
            public string? OutDir;
            public Deblocking Deblocking = Deblocking.FileDefault;
            public uint Threads; // 0 = all CPUs (CLI default)
            public bool Prefix;
            public bool Quiet;
            public bool NoAstc;
            public bool NoDds;
            public bool HighQuality;
            public bool DdsMipChain;
        }

        private static bool TryParseOpts(
            string[] args,
            int startIndex,
            bool allowThreads,
            bool allowDecodeOpts,
            out Opts opts,
            out Failure failure)
        {
            opts = new Opts();
            string? input = null;
            failure = Failure.Ok;

            int i = startIndex;
            while (i < args.Length)
            {
                string a = args[i++];
                if (allowThreads && string.Equals(a, "--threads", StringComparison.Ordinal))
                {
                    if (i >= args.Length)
                    {
                        failure = Usage("--threads needs a value");
                        return false;
                    }
                    string v = args[i++];
                    if (!uint.TryParse(v, NumberStyles.None, CultureInfo.InvariantCulture, out uint parsedThreads))
                    {
                        failure = Usage(FormattableString.Invariant($"--threads: not a number: {v}"));
                        return false;
                    }
                    opts.Threads = parsedThreads;
                }
                else if (allowDecodeOpts && string.Equals(a, "--out-dir", StringComparison.Ordinal))
                {
                    if (i >= args.Length)
                    {
                        failure = Usage("--out-dir needs a value");
                        return false;
                    }
                    opts.OutDir = args[i++];
                }
                else if (allowDecodeOpts && string.Equals(a, "--prefix", StringComparison.Ordinal))
                {
                    opts.Prefix = true;
                }
                else if (allowDecodeOpts && string.Equals(a, "--no-astc", StringComparison.Ordinal))
                {
                    opts.NoAstc = true;
                }
                else if (allowDecodeOpts && string.Equals(a, "--no-dds", StringComparison.Ordinal))
                {
                    opts.NoDds = true;
                }
                else if (allowDecodeOpts && string.Equals(a, "--high-quality", StringComparison.Ordinal))
                {
                    opts.HighQuality = true;
                }
                else if (allowDecodeOpts && string.Equals(a, "--dds-mip-chain", StringComparison.Ordinal))
                {
                    opts.DdsMipChain = true;
                }
                else if (allowThreads && (string.Equals(a, "--quiet", StringComparison.Ordinal) || string.Equals(a, "-q", StringComparison.Ordinal)))
                {
                    opts.Quiet = true;
                }
                else if (allowDecodeOpts && string.Equals(a, "--deblock", StringComparison.Ordinal))
                {
                    if (i >= args.Length)
                    {
                        failure = Usage("--deblock needs a value");
                        return false;
                    }
                    string v = args[i++];
                    if (string.Equals(v, "default", StringComparison.Ordinal))
                    {
                        opts.Deblocking = Deblocking.FileDefault;
                    }
                    else if (string.Equals(v, "on", StringComparison.Ordinal))
                    {
                        opts.Deblocking = Deblocking.ForceOn;
                    }
                    else if (string.Equals(v, "off", StringComparison.Ordinal))
                    {
                        opts.Deblocking = Deblocking.ForceOff;
                    }
                    else
                    {
                        failure = Usage(FormattableString.Invariant($"--deblock: expected default, on or off, got {v}"));
                        return false;
                    }
                }
                else if (a.StartsWith('-'))
                {
                    failure = Usage(FormattableString.Invariant($"unknown option {a}"));
                    return false;
                }
                else
                {
                    if (input is not null)
                    {
                        failure = Usage(FormattableString.Invariant($"unexpected argument {a}"));
                        return false;
                    }
                    input = a;
                }
            }

            if (input is null)
            {
                failure = Usage("missing input .ktx2 file");
                return false;
            }

            opts.Input = input;
            return true;
        }

        private static bool TryReadInput(string path, out byte[] data, out Failure failure)
        {
            data = Array.Empty<byte>();
            failure = Failure.Ok;

            if (Directory.Exists(path))
            {
                failure = IoError(FormattableString.Invariant($"{path} is a directory, not a .ktx2 file"));
                return false;
            }

            try
            {
                data = File.ReadAllBytes(path);
                return true;
            }
            catch (FileNotFoundException)
            {
                failure = IoError(FormattableString.Invariant($"{path}: file not found"));
                return false;
            }
            catch (DirectoryNotFoundException)
            {
                failure = IoError(FormattableString.Invariant($"{path}: file not found"));
                return false;
            }
            catch (OutOfMemoryException)
            {
                failure = Fail(FormattableString.Invariant($"{path}: out of memory"));
                return false;
            }
            catch (Exception ex) when (ex is IOException
                || ex is UnauthorizedAccessException
                || ex is ArgumentException
                || ex is NotSupportedException)
            {
                failure = IoError(FormattableString.Invariant($"cannot read {path}: {ex.Message}"));
                return false;
            }
        }

        /// <summary>The name of a KTX2 DFD colour model that basisu writes (<c>KTX2_KDF_DF_MODEL_*</c>), for messages.</summary>
        private static string? DfdModelName(byte model) => model switch
        {
            162 => "ASTC",
            163 => "ETC1S",
            166 => "UASTC LDR 4x4",
            167 => "UASTC HDR 4x4",
            168 => "UASTC HDR 6x6 intermediate",
            170 => "XUBC7",
            _ => null,
        };

        /// <summary><c>FILE: &lt;reason&gt;</c> for a file the decoder rejected, naming the actual format when it is another KTX2 format.</summary>
        private static Failure Rejected(string input, DecodeError e)
        {
            if (e.Code == DecodeErrorCode.Ktx2 && e.Ktx2Error.Kind == Ktx2ErrorKind.NotXuastcLdr)
            {
                byte colorModel = e.Ktx2Error.ColorModel;
                string? name = DfdModelName(colorModel);
                if (name is not null)
                {
                    return Fail(FormattableString.Invariant(
                        $"{input}: this .ktx2 file is {name}, not XUASTC LDR; use basisu_unpack (or basisu -unpack) for it"));
                }
                return Fail(FormattableString.Invariant(
                    $"{input}: not an XUASTC LDR .ktx2 file (DFD colour model {colorModel}); use basisu_unpack for other formats"));
            }

            if (e.ErrorKind == DecodeErrorKind.Unsupported)
            {
                return Fail(FormattableString.Invariant(
                    $"{input}: {e}; use basisu_unpack for formats other than XUASTC LDR"));
            }

            return Fail(FormattableString.Invariant($"{input}: {e}"));
        }

        private static string YesNo(bool b) => b ? "yes" : "no";

        private static string ImageTableKindName(ImageTableKind kind) => kind switch
        {
            ImageTableKind.Std => "Std",
            ImageTableKind.Legacy => "Legacy",
            _ => "Unknown",
        };

        /// <summary>Key/value value as printable text (trailing NULs dropped) or <c>hex:...</c>.</summary>
        private static string KvText(ReadOnlySpan<byte> v)
        {
            int end = v.Length;
            while (end > 0 && v[end - 1] == 0)
                end--;

            ReadOnlySpan<byte> trimmed = v.Slice(0, end);
            bool allPrintable = true;
            for (int i = 0; i < trimmed.Length; i++)
            {
                byte c = trimmed[i];
                if (c < 0x20 || c > 0x7E)
                {
                    allPrintable = false;
                    break;
                }
            }

            if (allPrintable)
            {
                char[] chars = new char[trimmed.Length];
                for (int i = 0; i < trimmed.Length; i++)
                    chars[i] = (char)trimmed[i];
                return new string(chars);
            }

            var sb = new StringBuilder(4 + trimmed.Length * 2);
            sb.Append("hex:");
            const string hex = "0123456789abcdef";
            for (int i = 0; i < trimmed.Length; i++)
            {
                byte c = trimmed[i];
                sb.Append(hex[c >> 4]);
                sb.Append(hex[c & 0x0F]);
            }
            return sb.ToString();
        }

        private static bool TryCmdInfo(Opts o, TextWriter w, out Failure failure)
        {
            if (!TryReadInput(o.Input, out byte[] data, out failure))
                return false;

            if (!Decoder.TryOpen(data, out Decoder? dec, out DecodeError openErr, zstd: ZstdSharpDecompressor.Instance) || dec is null)
            {
                failure = Rejected(o.Input, openErr);
                return false;
            }

            Ktx2 k = dec.Ktx2;
            Ktx2Header h = k.Header;

            if (!TryOutLine(w, FormattableString.Invariant($"File: {o.Input} ({data.Length} bytes)"), out failure)) return false;
            if (!TryOutLine(w, FormattableString.Invariant($"Format: XUASTC LDR {k.BlockWidth}x{k.BlockHeight}"), out failure)) return false;
            if (!TryOutLine(w, FormattableString.Invariant($"Dimensions: {k.Width} x {k.Height}, levels {k.Levels}, layers {k.Layers}, faces {k.Faces}"), out failure)) return false;
            if (!TryOutLine(w, FormattableString.Invariant($"vkFormat: {h.VkFormat}, typeSize: {h.TypeSize}, supercompressionScheme: {h.SupercompressionScheme}"), out failure)) return false;
            if (!TryOutLine(w, FormattableString.Invariant($"Image table: {ImageTableKindName(k.ImageTableKind)}, {k.ImageCount} images"), out failure)) return false;
            if (!TryOutLine(w, FormattableString.Invariant(
                $"DFD: color model {k.DfdColorModel}, primaries {k.DfdColorPrimaries} ({Dfd.ColorPrimariesName(k.DfdColorPrimaries)}), transfer {k.DfdTransferFunc} ({(k.IsSrgb ? "sRGB" : "linear")}), flags {k.DfdFlags}, samples {k.DfdTotalSamples}, channel0 {k.DfdChannelId0} ({Dfd.ChannelIdName(k.DfdChannelId0)})"), out failure))
                return false;
            if (!TryOutLine(w, FormattableString.Invariant($"Has alpha (DFD): {YesNo(k.HasAlpha)}, video: {YesNo(k.IsVideo)}"), out failure)) return false;

            AnimData? anim = k.AnimData;
            if (anim.HasValue)
            {
                AnimData a = anim.Value;
                if (!TryOutLine(w, FormattableString.Invariant($"KTXanimData: duration {a.Duration}, timescale {a.Timescale}, loop count {a.LoopCount}"), out failure)) return false;
            }

            if (!TryOutLine(w, FormattableString.Invariant(
                $"DeblockFilterID index: {k.DeblockingFilterIndex} (RGBA8 default: {(dec.WillDeblock(Deblocking.FileDefault) ? "deblocked" : "not deblocked")})"), out failure))
                return false;

            IReadOnlyList<Ktx2KeyValue> kvs = k.KeyValues;
            if (!TryOutLine(w, FormattableString.Invariant($"Key/value pairs: {kvs.Count}"), out failure)) return false;
            for (int i = 0; i < kvs.Count; i++)
            {
                Ktx2KeyValue kv = kvs[i];
                if (!TryOutLine(w, FormattableString.Invariant($"  {KvText(kv.Key.Span)}: {KvText(kv.Value.Span)}"), out failure)) return false;
            }

            IReadOnlyList<Ktx2Warning> warnings = k.Warnings;
            for (int i = 0; i < warnings.Count; i++)
            {
                if (!TryOutLine(w, FormattableString.Invariant($"Warning: {warnings[i]}"), out failure)) return false;
            }

            uint bad = 0u;
            foreach ((uint l, uint y, uint f) in dec.GetImageIds())
            {
                if (!k.TryGetImage(l, y, f, out Ktx2Image img, out Ktx2Error imgErr))
                {
                    failure = Fail(imgErr.ToString());
                    return false;
                }

                if (!TryOut(w, FormattableString.Invariant(
                    $"Image L{l} Y{y} F{f}: {img.Width}x{img.Height}, {img.BlocksX}x{img.BlocksY} blocks, offset {img.FileOffset}, {img.Data.Length} bytes"), out failure))
                    return false;

                if (dec.TryInspect(l, y, f, out LevelInfo info, out DecodeError inspectErr))
                {
                    LevelHeader hd = info.Header;
                    string dctStr = hd.UseDct
                        ? FormattableString.Invariant($"q {hd.DctQ}")
                        : "off";
                    if (!TryOutLine(w, FormattableString.Invariant(
                        $", syntax {info.Syntax}, stripes {info.NumStripes}, primed {YesNo(info.PrimedModels)}, {(hd.SrgbDecodeProfile ? "sRGB" : "linear")} decode profile, alpha {YesNo(hd.HasAlpha)}, DCT {dctStr}"), out failure))
                        return false;

                    if (k.TryCheckStreamHeader(img.Index, hd.SrgbDecodeProfile, hd.HasAlpha, out List<Ktx2Warning> streamWarnings, out _))
                    {
                        for (int wi = 0; wi < streamWarnings.Count; wi++)
                        {
                            if (!TryOutLine(w, FormattableString.Invariant($"  Warning: {streamWarnings[wi]}"), out failure)) return false;
                        }
                    }
                }
                else
                {
                    bad++;
                    if (!TryOutLine(w, FormattableString.Invariant($", INVALID: {inspectErr}"), out failure)) return false;
                }
            }

            if (bad > 0u)
            {
                failure = Fail(FormattableString.Invariant($"{bad} image(s) have invalid XUASTC streams"));
                return false;
            }

            return true;
        }

        private static DecodeParams BuildDecodeParams(Opts o)
        {
            int threads = o.Threads == 0u
                ? 0
                : (int)Math.Min(o.Threads, (uint)int.MaxValue);
            return DecodeParams.CreateDefault()
                .WithDeblocking(o.Deblocking)
                .WithThreads(threads)
                .WithBc7HighQuality(o.HighQuality);
        }

        /// <summary>The container's warnings: always printed (stdout, repository rule), also under --quiet.</summary>
        private static bool TryPrintWarnings(Opts o, Decoder dec, TextWriter w, out Failure failure)
        {
            failure = Failure.Ok;
            IReadOnlyList<Ktx2Warning> warnings = dec.Ktx2.Warnings;
            for (int i = 0; i < warnings.Count; i++)
            {
                if (!TryOutLine(w, FormattableString.Invariant($"{o.Input}: Warning: {warnings[i]}"), out failure))
                    return false;
            }
            return true;
        }

        /// <summary>Options that have no effect with the others given: always printed (stdout, repository rule), also under --quiet.</summary>
        private static bool TryPrintOptionWarnings(Opts o, TextWriter w, out Failure failure)
        {
            failure = Failure.Ok;
            if (o.NoDds)
            {
                if (o.DdsMipChain)
                {
                    if (!TryOutLine(w, "Warning: --dds-mip-chain has no effect with --no-dds", out failure))
                        return false;
                }
                if (o.HighQuality)
                {
                    if (!TryOutLine(w, "Warning: --high-quality has no effect with --no-dds", out failure))
                        return false;
                }
            }
            return true;
        }

        private static bool TryCmdValidate(Opts o, TextWriter w, out Failure failure)
        {
            if (!TryReadInput(o.Input, out byte[] data, out failure))
                return false;

            if (!Decoder.TryOpen(data, out Decoder? dec, out DecodeError openErr, zstd: ZstdSharpDecompressor.Instance) || dec is null)
            {
                failure = Rejected(o.Input, openErr);
                return false;
            }

            if (!TryPrintWarnings(o, dec, w, out failure))
                return false;

            DecodeParams p = BuildDecodeParams(o);
            uint n = 0u;
            foreach ((uint l, uint y, uint f) in dec.GetImageIds())
            {
                if (!dec.TryDecodeAstc(l, y, f, in p, out _, out DecodeError astcErr))
                {
                    failure = Fail(FormattableString.Invariant($"{o.Input}: {astcErr}"));
                    return false;
                }
                if (!dec.TryDecodeRgba8(l, y, f, in p, out _, out DecodeError rgbaErr))
                {
                    failure = Fail(FormattableString.Invariant($"{o.Input}: {rgbaErr}"));
                    return false;
                }
                n++;
            }

            if (!o.Quiet)
            {
                if (!TryOutLine(w, FormattableString.Invariant($"{o.Input}: OK ({n} image{(n == 1u ? string.Empty : "s")})"), out failure))
                    return false;
            }

            return true;
        }

        /// <summary>Extracts the input file's stem matching Rust <c>Path::file_stem</c> (or <c>"out"</c> if empty).</summary>
        private static string FileStemOrOut(string path)
        {
            string fileName = Path.GetFileName(path);
            if (string.IsNullOrEmpty(fileName))
                return "out";
            int dot = fileName.LastIndexOf('.');
            if (dot <= 0)
                return fileName;
            return fileName.Substring(0, dot);
        }

        /// <summary>The path of output <c>name.ext</c> in <paramref name="outDir"/>, with the optional <c>--prefix</c> stem.</summary>
        private static string OutPath(string outDir, string? stem, string name, string ext)
        {
            string file = stem is not null
                ? FormattableString.Invariant($"{stem}_{name}.{ext}")
                : FormattableString.Invariant($"{name}.{ext}");
            return Path.Combine(outDir, file);
        }

        /// <summary>A written file's name as listed: without <c>--out-dir</c> the bare file name (not <c>.\L0_Y0_F0.png</c>).</summary>
        private static string Shown(Opts o, string path)
        {
            if (o.OutDir is not null)
                return path;
            string fileName = Path.GetFileName(path);
            return string.IsNullOrEmpty(fileName) ? path : fileName;
        }

        /// <summary>One output file of <c>unpack</c>, complete in memory; written only after every image decoded.</summary>
        private readonly struct Pending
        {
            public readonly string Path;
            public readonly byte[] Bytes;
            public readonly string What;

            public Pending(string path, byte[] bytes, string what)
            {
                Path = path;
                Bytes = bytes;
                What = what;
            }
        }

        private static bool TryPushFile(Opts o, List<Pending> files, Pending p, out Failure failure)
        {
            failure = Failure.Ok;
            try
            {
                files.Add(p);
                return true;
            }
            catch (OutOfMemoryException)
            {
                failure = Fail(FormattableString.Invariant($"{o.Input}: out of memory"));
                return false;
            }
        }

        /// <summary>
        /// Writes every pending file atomically (<see cref="OutFile.TryWriteAtomic"/>), in order, listing each one.
        /// A write error after earlier files were written says which ones (each complete); they are not removed.
        /// </summary>
        private static bool TryWriteAll(Opts o, List<Pending> files, TextWriter w, out Failure failure)
        {
            failure = Failure.Ok;
            List<string> written;
            try
            {
                written = new List<string>(files.Count);
            }
            catch (OutOfMemoryException)
            {
                failure = Fail(FormattableString.Invariant($"{o.Input}: out of memory; no files were written"));
                return false;
            }

            for (int i = 0; i < files.Count; i++)
            {
                Pending f = files[i];
                if (!OutFile.TryWriteAtomic(f.Path, f.Bytes, out string? writeErr))
                {
                    string done = written.Count == 0
                        ? "no files were written"
                        : FormattableString.Invariant($"{written.Count} complete file(s) were written before it: {string.Join(", ", written)}");
                    failure = IoError(FormattableString.Invariant($"cannot write {f.Path}: {writeErr}; {done}"));
                    return false;
                }

                string displayName = Shown(o, f.Path);
                if (!o.Quiet)
                {
                    if (!TryOutLine(w, FormattableString.Invariant($"  wrote {displayName}  ({f.What})"), out failure))
                        return false;
                }
                written.Add(displayName);
            }

            return true;
        }

        private static bool TryCmdDecode(Opts o, TextWriter w, out Failure failure)
        {
            string outDir = o.OutDir ?? ".";
            if (!TryReadInput(o.Input, out byte[] data, out failure))
                return false;

            if (!Decoder.TryOpen(data, out Decoder? dec, out DecodeError openErr, zstd: ZstdSharpDecompressor.Instance) || dec is null)
            {
                failure = Rejected(o.Input, openErr);
                return false;
            }

            DecodeParams p = BuildDecodeParams(o);
            string? stem = o.Prefix ? FileStemOrOut(o.Input) : null;

            if (!TryPrintWarnings(o, dec, w, out failure))
                return false;
            if (!TryPrintOptionWarnings(o, w, out failure))
                return false;

            if (!o.Quiet)
            {
                if (!TryOutLine(w, FormattableString.Invariant($"{o.Input}: unpacking to {outDir}"), out failure))
                    return false;
            }

            Ktx2 k = dec.Ktx2;
            uint levels = k.Levels;
            uint layers = k.Layers > 0u ? k.Layers : 1u;
            uint faces = k.Faces;
            bool srgb = k.IsSrgb;

            var files = new List<Pending>();
            bool mipChain = !o.NoDds && o.DdsMipChain;

            List<DdsLevel>[]? bc7 = null;
            if (mipChain)
            {
                ulong slots64 = (ulong)layers * (ulong)faces;
                if (slots64 > (ulong)int.MaxValue)
                {
                    failure = Fail(FormattableString.Invariant($"{o.Input}: out of memory"));
                    return false;
                }
                try
                {
                    int slots = (int)slots64;
                    bc7 = new List<DdsLevel>[slots];
                    for (int s = 0; s < slots; s++)
                        bc7[s] = new List<DdsLevel>();
                }
                catch (OutOfMemoryException)
                {
                    failure = Fail(FormattableString.Invariant($"{o.Input}: out of memory"));
                    return false;
                }
            }

            uint n = 0u;
            foreach ((uint l, uint y, uint f) in dec.GetImageIds())
            {
                string name = FormattableString.Invariant($"L{l}_Y{y}_F{f}");

                if (!o.NoAstc)
                {
                    if (!dec.TryDecodeAstc(l, y, f, in p, out AstcImage? a, out DecodeError astcErr) || a is null)
                    {
                        failure = Fail(FormattableString.Invariant($"{o.Input}: {astcErr}"));
                        return false;
                    }
                    string what = FormattableString.Invariant($"{a.Width}x{a.Height}, ASTC {a.BlockWidth}x{a.BlockHeight} blocks");
                    if (!a.TryToAstcFile(out byte[] astcBytes, out DecodeError fileErr))
                    {
                        failure = Fail(FormattableString.Invariant($"{o.Input}: {fileErr}"));
                        return false;
                    }
                    if (!TryPushFile(o, files, new Pending(OutPath(outDir, stem, name, "astc"), astcBytes, what), out failure))
                        return false;
                }

                if (!dec.TryDecodeRgba8(l, y, f, in p, out Rgba8Image? r, out DecodeError rgbaErr) || r is null)
                {
                    failure = Fail(FormattableString.Invariant($"{o.Input}: {rgbaErr}"));
                    return false;
                }
                string pngPath = OutPath(outDir, stem, name, "png");
                if (!PngWriter.TryEncodePng(r.Width, r.Height, PngColor.Rgba8, r.Pixels, out byte[] pngBytes, out PngError pngErr))
                {
                    failure = Fail(FormattableString.Invariant($"{o.Input}: cannot encode {pngPath}: {pngErr}"));
                    return false;
                }
                if (!TryPushFile(o, files, new Pending(pngPath, pngBytes, FormattableString.Invariant($"{r.Width}x{r.Height} RGBA8")), out failure))
                    return false;

                if (!o.NoDds)
                {
                    if (!dec.TryDecodeBc7(l, y, f, in p, out Bc7Image? b, out DecodeError bc7Err) || b is null)
                    {
                        failure = Fail(FormattableString.Invariant($"{o.Input}: {bc7Err}"));
                        return false;
                    }

                    if (mipChain)
                    {
                        ulong slotIdx64 = (ulong)y * (ulong)faces + (ulong)f;
                        if (bc7 is null || slotIdx64 >= (ulong)(uint)bc7.Length)
                        {
                            failure = Fail(FormattableString.Invariant($"{o.Input}: image index out of range (L{l} Y{y} F{f})"));
                            return false;
                        }
                        try
                        {
                            bc7[(int)slotIdx64].Add(new DdsLevel(b.Width, b.Height, b.Blocks));
                        }
                        catch (OutOfMemoryException)
                        {
                            failure = Fail(FormattableString.Invariant($"{o.Input}: out of memory"));
                            return false;
                        }
                    }
                    else
                    {
                        string ddsPath = OutPath(outDir, stem, name, "dds");
                        string what = FormattableString.Invariant($"{b.Width}x{b.Height} BC7, {b.Blocks.Length / 16} blocks");
                        IReadOnlyList<DdsLevel>[] elements = { new[] { new DdsLevel(b.Width, b.Height, b.Blocks) } };
                        if (!DdsFile.TryWriteDds(elements, cubemap: false, srgb: srgb, out byte[] ddsBytes, out TexWriteError ddsErr))
                        {
                            failure = Fail(FormattableString.Invariant($"{o.Input}: {ddsPath}: {ddsErr}"));
                            return false;
                        }
                        if (!TryPushFile(o, files, new Pending(ddsPath, ddsBytes, what), out failure))
                            return false;
                    }
                }

                n++;
            }

            if (mipChain && bc7 is not null)
            {
                string levelsS = FormattableString.Invariant($"{levels} level{(levels == 1u ? string.Empty : "s")}");

                // Whole mip chain of every layer / face.
                for (uint y = 0u; y < layers; y++)
                {
                    for (uint f = 0u; f < faces; f++)
                    {
                        string path = OutPath(outDir, stem, FormattableString.Invariant($"Y{y}_F{f}_mips"), "dds");
                        IReadOnlyList<DdsLevel>[] elements = { bc7[(int)(y * faces + f)] };
                        if (!DdsFile.TryWriteDds(elements, cubemap: false, srgb: srgb, out byte[] ddsBytes, out TexWriteError ddsErr))
                        {
                            failure = Fail(FormattableString.Invariant($"{o.Input}: {path}: {ddsErr}"));
                            return false;
                        }
                        if (!TryPushFile(o, files, new Pending(path, ddsBytes, FormattableString.Invariant($"BC7, {levelsS}")), out failure))
                            return false;
                    }
                }

                bool cube = faces == 6u;

                // Each cubemap layer.
                if (cube)
                {
                    for (uint y = 0u; y < layers; y++)
                    {
                        var cubeElements = new IReadOnlyList<DdsLevel>[6];
                        for (uint f = 0u; f < 6u; f++)
                            cubeElements[f] = bc7[(int)(y * 6u + f)];

                        string path = OutPath(outDir, stem, FormattableString.Invariant($"Y{y}_cube"), "dds");
                        if (!DdsFile.TryWriteDds(cubeElements, cubemap: true, srgb: srgb, out byte[] ddsBytes, out TexWriteError ddsErr))
                        {
                            failure = Fail(FormattableString.Invariant($"{o.Input}: {path}: {ddsErr}"));
                            return false;
                        }
                        if (!TryPushFile(o, files, new Pending(path, ddsBytes, FormattableString.Invariant($"BC7 cubemap, {levelsS}")), out failure))
                            return false;
                    }
                }

                // Texture array (every layer, x 6 faces for cubemap arrays).
                if (layers > 1u)
                {
                    IReadOnlyList<DdsLevel>[] arrayElements;
                    try
                    {
                        int totalElements = (int)(layers * faces);
                        arrayElements = new IReadOnlyList<DdsLevel>[totalElements];
                        for (int idx = 0; idx < totalElements; idx++)
                            arrayElements[idx] = bc7[idx];
                    }
                    catch (OutOfMemoryException)
                    {
                        failure = Fail(FormattableString.Invariant($"{o.Input}: out of memory"));
                        return false;
                    }

                    string path = OutPath(outDir, stem, "array", "dds");
                    string what = FormattableString.Invariant($"BC7 {(cube ? "cubemap " : string.Empty)}array, {layers} layers, {levelsS}");
                    if (!DdsFile.TryWriteDds(arrayElements, cubemap: cube, srgb: srgb, out byte[] ddsBytes, out TexWriteError ddsErr))
                    {
                        failure = Fail(FormattableString.Invariant($"{o.Input}: {path}: {ddsErr}"));
                        return false;
                    }
                    if (!TryPushFile(o, files, new Pending(path, ddsBytes, what), out failure))
                        return false;
                }
            }

            bc7 = null;

            // Everything decoded: only now create the output directory and write the files.
            try
            {
                Directory.CreateDirectory(outDir);
            }
            catch (Exception ex) when (ex is IOException
                || ex is UnauthorizedAccessException
                || ex is ArgumentException
                || ex is NotSupportedException)
            {
                failure = IoError(FormattableString.Invariant($"cannot create output directory {outDir}: {ex.Message}; no files were written"));
                return false;
            }

            int count = files.Count;
            if (!TryWriteAll(o, files, w, out failure))
                return false;

            if (!o.Quiet)
            {
                if (!TryOutLine(w, FormattableString.Invariant(
                    $"{o.Input}: wrote {n} image{(n == 1u ? string.Empty : "s")} ({count} files) to {outDir}"), out failure))
                    return false;
            }

            return true;
        }

        private static bool TryRun(string[] args, TextWriter w, out Failure failure)
        {
            if (args.Length == 0)
                return TryPrintHelp(w, out failure);

            string c = args[0];
            if ((string.Equals(c, "-h", StringComparison.Ordinal) || string.Equals(c, "--help", StringComparison.Ordinal)) && args.Length == 1)
                return TryPrintHelp(w, out failure);

            if ((string.Equals(c, "-V", StringComparison.Ordinal) || string.Equals(c, "--version", StringComparison.Ordinal)) && args.Length == 1)
                return TryPrintVersion(w, out failure);

            if (string.Equals(c, "info", StringComparison.Ordinal))
            {
                if (!TryParseOpts(args, 1, allowThreads: false, allowDecodeOpts: false, out Opts opts, out failure))
                    return false;
                return TryCmdInfo(opts, w, out failure);
            }

            if (string.Equals(c, "validate", StringComparison.Ordinal))
            {
                if (!TryParseOpts(args, 1, allowThreads: true, allowDecodeOpts: false, out Opts opts, out failure))
                    return false;
                return TryCmdValidate(opts, w, out failure);
            }

            if (string.Equals(c, "unpack", StringComparison.Ordinal) || string.Equals(c, "decode", StringComparison.Ordinal))
            {
                if (!TryParseOpts(args, 1, allowThreads: true, allowDecodeOpts: true, out Opts opts, out failure))
                    return false;
                return TryCmdDecode(opts, w, out failure);
            }

            failure = Usage(FormattableString.Invariant($"unrecognized arguments: {string.Join(" ", args)}"));
            return false;
        }

        public static int Main(string[] args)
        {
            TextWriter stdout = Console.Out;
            Failure failure = Failure.Ok;

            bool ok = true;
#if DEBUG
            ok = TryOutLine(stdout, DebugBuildBanner, out failure) && TryFlush(stdout, out failure);
#endif
            if (ok)
                ok = TryRun(args, stdout, out failure);
            if (ok)
                ok = TryFlush(stdout, out failure);

            if (ok)
                return 0;

            if (failure.Kind == FailKind.BrokenPipe)
                return ExitCodeFor(FailKind.BrokenPipe);

            // Flush what was printed before the error (ignoring a broken pipe), then report on stderr.
            try
            {
                stdout.Flush();
            }
            catch (IOException)
            {
                // Ignore broken pipe on final flush before error output.
            }

            ErrLine(FormattableString.Invariant($"xuastc-dec: error: {failure.Msg}"));
            if (failure.Kind == FailKind.Usage)
                ErrLine("xuastc-dec: run 'xuastc-dec --help' for usage");

            return ExitCodeFor(failure.Kind);
        }
    }
}
