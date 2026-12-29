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

// Rust: rust/rt-pack-cli/src/main.rs

using System;
using System.Collections.Generic;
using System.IO;
using System.Runtime.InteropServices;
using BasisUniversal.Bc7f;
using BasisUniversal.RtEncode;
using BasisUniversal.TexFiles;

namespace BasisUniversal.RtPackCli
{
    internal static class Program
    {
        /// <summary>The tool version (mirrors workspace version).</summary>
        public const string VERSION = "0.1.0";

        /// <summary>The message for an invalid flag set (<c>validate_dds_export_params()</c>).</summary>
        private const string FLAGS_RULES =
            "(unknown bits, 3-subset without 2-subset, or non-analytical without partially analytical)";

        /// <summary>Every <c>-format</c> name <c>basisu_pack</c> accepts, for "not supported" versus "invalid".</summary>
        private static readonly string[] s_packFormats =
        {
            "bc1",
            "bc2",
            "bc3",
            "bc4",
            "bc5",
            "bc7",
            "a8r8g8b8",
            "a8b8g8r8",
            "r8",
            "r8g8",
            "r5g6b5",
            "a1r5g5b5",
            "a4r4g4b4",
            "bc6h",
            "astc_4x4",
            "astc_5x4",
            "astc_5x5",
            "astc_6x5",
            "astc_6x6",
            "astc_8x5",
            "astc_8x6",
            "astc_8x8",
            "astc_10x5",
            "astc_10x6",
            "astc_10x8",
            "astc_10x10",
            "astc_12x10",
            "astc_12x12",
            "etc1",
            "etc2_rgb",
            "etc2_rgba",
            "eac_r11",
            "eac_rg11",
            "astc_hdr_4x4",
            "astc_hdr_6x6",
            "rgba16f",
            "rgb16f",
            "rgba32f",
            "rgb32f",
            "rgb9e5",
            "pvrtc1_rgb",
            "pvrtc1_rgba",
            "rgba8",
            "bgra8",
            "rg8",
        };

        private const int MaxSymlinkHops = 40;

        /// <summary>Write line to stdout, ignoring broken-pipe I/O errors (like Rust <c>outln!</c>).</summary>
        private static void OutLine(string line)
        {
            try
            {
                Console.Out.WriteLine(line);
            }
            catch (IOException)
            {
                // Ignore closed pipe (e.g. `| head`), matching C printf / Rust outln!.
            }
        }

        /// <summary>Write line to stderr, ignoring broken-pipe I/O errors (like Rust <c>errln!</c>).</summary>
        private static void ErrLine(string line)
        {
            try
            {
                Console.Error.WriteLine(line);
            }
            catch (IOException)
            {
                // Ignore closed pipe.
            }
        }

        /// <summary>Prints a warning (stdout, always: also under <c>-quiet</c>).</summary>
        private static void Warn(string msg)
        {
            OutLine(FormattableString.Invariant($"Warning: {msg}"));
        }

        private static string FormatName(RtFormat fmt)
        {
            return fmt == RtFormat.AstcLdr4x4Rgba ? "astc_4x4" : "bc7";
        }

        private static void PrintUsage()
        {
            OutLine(Help.USAGE);
            OutLine(Help.TEXT.TrimEnd('\n'));
        }

        public static int Main(string[] args)
        {
#if DEBUG
            OutLine("DEBUG build (assertions enabled)");
#endif
            OutLine(FormattableString.Invariant($"rt-pack v{VERSION} (Basis Universal real-time BC7 / ASTC LDR 4x4 encoders, C#)"));
            OutLine("Copyright (C) 2019-2026 Binomial LLC, All rights reserved");

            if (args.Length == 0)
            {
                PrintUsage();
                return 1;
            }

            if (!OptionsParser.TryParse(args, out ParsedKind kind, out Options? options, out string? parseError))
            {
                ErrLine(FormattableString.Invariant($"ERROR: {parseError}"));
                return 1;
            }

            if (kind == ParsedKind.Help)
            {
                PrintUsage();
                return 0;
            }

            if (kind == ParsedKind.Version)
                return 0;

            if (!TryPack(options!, out string? packError))
            {
                ErrLine(FormattableString.Invariant($"ERROR: {packError}"));
                return 1;
            }

            return 0;
        }

        private static bool TryResolveFormat(Options o, out RtFormat fmt, out string? error)
        {
            error = null;
            if (o.FormatToken is null)
            {
                Warn("no -format specified; defaulting to BC7");
                fmt = RtFormat.Bc7Rgba;
                return true;
            }

            string tok = o.FormatToken;
            if (OptionsParser.EqualsIgnoreAsciiCase(tok, "bc7"))
            {
                fmt = RtFormat.Bc7Rgba;
                return true;
            }
            if (OptionsParser.EqualsIgnoreAsciiCase(tok, "astc_4x4"))
            {
                fmt = RtFormat.AstcLdr4x4Rgba;
                return true;
            }

            for (int i = 0; i < s_packFormats.Length; i++)
            {
                if (OptionsParser.EqualsIgnoreAsciiCase(s_packFormats[i], tok))
                {
                    fmt = default;
                    error = FormattableString.Invariant($"-format {tok}: not supported by rt-pack (supported: BC7 ASTC_4x4)");
                    return false;
                }
            }

            fmt = default;
            error = FormattableString.Invariant($"Invalid -format \"{tok}\". Valid: BC7 ASTC_4x4");
            return false;
        }

        private static Container ResolveContainer(Options o)
        {
            string? outExt = o.OutputFile is not null ? ImageLoader.BasisuExtension(o.OutputFile) : null;
            if (!o.Container.HasValue)
            {
                if (outExt is null)
                    return Container.Ktx2;
                if (outExt.Length == 0)
                {
                    Warn(FormattableString.Invariant(
                        $"-output_file \"{o.OutputFile}\" has no extension; writing KTX2 data (use -container to pick another)"));
                    return Container.Ktx2;
                }
                if (ContainerExtensions.TryParse(outExt, out Container parsed))
                    return parsed;

                Warn(FormattableString.Invariant(
                    $"-output_file extension \".{outExt}\" isn't a texture container (.ktx2 .ktx .dds .astc); writing KTX2 data (use -container to pick another)"));
                return Container.Ktx2;
            }

            Container c = o.Container.Value;
            if (!string.IsNullOrEmpty(outExt) && ContainerExtensions.TryParse(outExt, out Container other) && other != c)
            {
                Warn(FormattableString.Invariant(
                    $"-output_file extension \".{outExt}\" doesn't match -container {c.Name()}; writing {c.Name()} data anyway"));
            }
            return c;
        }

        /// <summary><c>basisu</c>'s <c>string_remove_extension()</c> on a file name: everything before its last <c>'.'</c>.</summary>
        internal static string BeforeLastDot(string name)
        {
            int dot = name.LastIndexOf('.');
            return dot < 0 ? name : name.Substring(0, dot);
        }

        private static string ExtractFileName(string path)
        {
            int sep = RuntimeInformation.IsOSPlatform(OSPlatform.Windows)
                ? path.LastIndexOfAny(new[] { '\\', '/' })
                : path.LastIndexOf('/');
            return sep < 0 ? path : path.Substring(sep + 1);
        }

        private static bool TryOutputName(Options o, string input, Container container, out string output, out string? error)
        {
            output = string.Empty;
            error = null;

            if (o.OutputFile is not null)
            {
                if (o.OutputPath is not null)
                {
                    Warn(FormattableString.Invariant(
                        $"-output_path \"{o.OutputPath}\" is ignored because -output_file is given; writing \"{o.OutputFile}\" (put the directory in the -output_file path instead)"));
                }
                if (container == Container.Astc
                    && !OptionsParser.EqualsIgnoreAsciiCase(ImageLoader.BasisuExtension(o.OutputFile), "astc"))
                {
                    error = "-output_file for the .astc container must end in .astc";
                    return false;
                }
                output = o.OutputFile;
                return true;
            }

            string file = FormattableString.Invariant($"{BeforeLastDot(ExtractFileName(input))}.{container.Name()}");
            if (o.OutputPath is null)
            {
                output = file;
                return true;
            }

            string dir = o.OutputPath;
            try
            {
                if (!Directory.Exists(dir))
                {
                    error = FormattableString.Invariant($"-output_path \"{dir}\" isn't an existing directory");
                    return false;
                }
            }
            catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException || ex is ArgumentException || ex is NotSupportedException)
            {
                error = FormattableString.Invariant($"-output_path \"{dir}\": {ex.Message}");
                return false;
            }

            bool isWindows = RuntimeInformation.IsOSPlatform(OSPlatform.Windows);
            bool endsWithSep = dir.Length > 0 && (dir[dir.Length - 1] == '/' || (isWindows && dir[dir.Length - 1] == '\\'));
            output = (dir.Length > 0 && !endsWithSep)
                ? FormattableString.Invariant($"{dir}{Path.DirectorySeparatorChar}{file}")
                : FormattableString.Invariant($"{dir}{file}");
            return true;
        }

        private static uint Bc7FlagsFor(Options o)
        {
            if (o.Bc7fFlags.HasValue)
                return o.Bc7fFlags.Value;
            return o.Bc7fLevel switch
            {
                0u => Bc7Flags.C_PACK_BC7_FLAG_DEFAULT,
                2u => Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_NON_ANALYTICAL,
                _ => Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL,
            };
        }

        private static int ThreadsFor(Options o)
        {
            if (!o.Multithreading)
                return 1;
            int hw = Math.Max(1, Environment.ProcessorCount);
            int max = (int)Math.Min(o.MaxThreads, (uint)int.MaxValue);
            return Math.Max(1, Math.Min(hw, max));
        }

        private static void DumpSettings(Options o, RtFormat fmt, Container container, string output, bool srgb, int nthreads)
        {
            const string rgba = "rgba";
            char[] swzChars = new char[4];
            for (int i = 0; i < 4; i++)
                swzChars[i] = rgba[o.Swizzle[i] & 3];
            string swz = new string(swzChars);

            string boolStr(bool b) => b ? "true" : "false";

            OutLine("rt-pack: resolved parameters [source]");
            OutLine(FormattableString.Invariant($" Input: \"{(o.Inputs.Count > 0 ? o.Inputs[0] : string.Empty)}\" [{o.SourceOf("inputs")}]"));
            OutLine(" Output:");
            string fmtSrc = o.FormatToken is not null ? o.SourceOf("format") : "default, with warning";
            OutLine(FormattableString.Invariant($"  format: {FormatName(fmt)} [{fmtSrc}]"));
            OutLine(FormattableString.Invariant($"  container: {container.Name()} [{o.SourceOf("container")}]"));
            OutLine(FormattableString.Invariant($"  output file: \"{output}\" [{o.SourceOf("output_file")}]"));
            OutLine(FormattableString.Invariant($"  output path: \"{o.OutputPath ?? string.Empty}\" [{o.SourceOf("output_path")}]"));

            string hint = o.SrgbHint switch
            {
                SrgbHint.Srgb => "sRGB (-out_srgb)",
                SrgbHint.Linear => "UNORM/linear (-out_linear)",
                _ => "follow the source data setting",
            };
            string resolved = container == Container.Astc
                ? "none (.astc has no label)"
                : (srgb ? "sRGB" : "UNORM");
            OutLine(FormattableString.Invariant($"  header sRGB hint: {hint} [{o.SourceOf("srgb_hint")}]; resolves to: {resolved}"));
            OutLine(FormattableString.Invariant($"  ktx2: uncompressed, no Zstandard [{o.SourceOf("ktx2_zstd")}]"));

            OutLine(" Source prep:");
            OutLine(FormattableString.Invariant($"  y_flip: {boolStr(o.YFlip)} [{o.SourceOf("y_flip")}]"));
            OutLine(FormattableString.Invariant($"  swizzle: {swz} [{o.SourceOf("swizzle")}]"));
            OutLine(FormattableString.Invariant(
                $"  ensure_divisible_by_4_replicate: {boolStr(o.EnsureDivisibleBy4Replicate)} [{o.SourceOf("ensure_divisible_by_4_replicate")}]"));
            OutLine(FormattableString.Invariant(
                $"  check_for_alpha: {boolStr(!o.NoAlpha)} [{o.SourceOf("check_for_alpha")}], force_alpha: {boolStr(o.ForceAlpha)} [{o.SourceOf("force_alpha")}]"));
            OutLine(FormattableString.Invariant($"  source data sRGB: {boolStr(o.SrgbSource)} [{o.SourceOf("srgb")}]"));

            OutLine(" Encoders:");
            string flagsSrc = o.Bc7fFlags.HasValue
                ? FormattableString.Invariant($"0x{o.Bc7fFlags.Value:X}")
                : "from the level";
            OutLine(FormattableString.Invariant(
                $"  bc7f level: {o.Bc7fLevel} [{o.SourceOf("bc7f_level")}], bc7f flags: {flagsSrc} [{o.SourceOf("bc7f_flags")}] (used: 0x{Bc7FlagsFor(o):X}), exact opaque alpha: {boolStr(o.Bc7ExactOpaqueAlpha)} [{o.SourceOf("bc7_exact_opaque_alpha")}]"));
            OutLine(FormattableString.Invariant(
                $"  astc encoder: {(o.AstcRt ? "real-time bc7f->ASTC 4x4 (-astc_rt)" : "not selected")} [{o.SourceOf("astc_rt")}], astc_rt bc7f flags: 0x{o.AstcRtBc7fFlags:X} [{o.SourceOf("astc_rt_bc7f_flags")}] (0 = the encoder's default set)"));

            OutLine(" Misc:");
            OutLine(FormattableString.Invariant(
                $"  threads: {nthreads} (multithreading: {boolStr(o.Multithreading)} [{o.SourceOf("multithreading")}], max_threads: {o.MaxThreads} [{o.SourceOf("max_threads")}])"));
            OutLine(FormattableString.Invariant(
                $"  status output: {boolStr(o.StatusOutput)} [{o.SourceOf("status_output")}], debug: {boolStr(o.Debug)} [{o.SourceOf("debug")}]"));
        }

        /// <summary>True if <paramref name="output"/> names the same existing file as <paramref name="input"/> (fails open).</summary>
        internal static bool SameFile(string output, string input)
        {
            try
            {
                if (!File.Exists(output) || !File.Exists(input))
                    return false;

                string fullOut = ResolveCanonicalPath(output);
                string fullIn = ResolveCanonicalPath(input);
                StringComparison cmp = RuntimeInformation.IsOSPlatform(OSPlatform.Windows)
                    ? StringComparison.OrdinalIgnoreCase
                    : StringComparison.Ordinal;
                return string.Equals(fullOut, fullIn, cmp);
            }
            catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException || ex is ArgumentException || ex is NotSupportedException)
            {
                return false;
            }
        }

        private static string StripWindowsDevicePrefix(string path)
        {
            if (RuntimeInformation.IsOSPlatform(OSPlatform.Windows)
                && path.Length >= 6
                && (path.StartsWith(@"\\?\", StringComparison.Ordinal) || path.StartsWith(@"\??\", StringComparison.Ordinal))
                && path[5] == ':')
            {
                return path.Substring(4);
            }
            return path;
        }

        private static string? TryGetLinkTarget(string path)
        {
            try
            {
                // DirectoryInfo.LinkTarget resolves both directory symlinks and Windows junctions (mklink /J);
                // FileInfo.LinkTarget resolves file symlinks.
                var di = new DirectoryInfo(path);
                if (di.LinkTarget is not null)
                    return StripWindowsDevicePrefix(di.LinkTarget);
                var fi = new FileInfo(path);
                if (fi.LinkTarget is not null)
                    return StripWindowsDevicePrefix(fi.LinkTarget);
                return null;
            }
            catch (Exception ex) when (ex is IOException
                || ex is UnauthorizedAccessException
                || ex is ArgumentException
                || ex is NotSupportedException)
            {
                return null;
            }
        }

        /// <summary>
        /// Walks every existing path component from root down, resolving all file symlinks, directory symlinks,
        /// and Windows directory junctions so aliased paths to the same file canonicalize identically.
        /// </summary>
        internal static string ResolveCanonicalPath(string path)
        {
            string full = Path.GetFullPath(path);
            string? root = Path.GetPathRoot(full);
            if (string.IsNullOrEmpty(root))
                return full;

            char[] seps = { Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar };
            string rest = full.Substring(root.Length);
            string[] initialParts = rest.Split(seps, StringSplitOptions.RemoveEmptyEntries);

            var queue = new Queue<string>(initialParts);
            string current = root;
            int totalHops = 0;

            while (queue.Count > 0)
            {
                string part = queue.Dequeue();
                if (part == ".")
                    continue;
                if (part == "..")
                {
                    string trimmed = current.TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar);
                    string? parent = Path.GetDirectoryName(trimmed);
                    if (!string.IsNullOrEmpty(parent))
                        current = parent;
                    continue;
                }

                string next = Path.Combine(current, part);
                string? linkTarget = TryGetLinkTarget(next);
                if (linkTarget is not null)
                {
                    totalHops++;
                    if (totalHops > MaxSymlinkHops)
                        return Path.GetFullPath(next);

                    string resolved = Path.IsPathRooted(linkTarget)
                        ? Path.GetFullPath(linkTarget)
                        : Path.GetFullPath(Path.Combine(current, linkTarget));

                    string? resolvedRoot = Path.GetPathRoot(resolved);
                    if (string.IsNullOrEmpty(resolvedRoot))
                        return resolved;

                    string resolvedRest = resolved.Substring(resolvedRoot.Length);
                    string[] resolvedParts = resolvedRest.Split(seps, StringSplitOptions.RemoveEmptyEntries);

                    var nextQueue = new Queue<string>(resolvedParts.Length + queue.Count);
                    for (int i = 0; i < resolvedParts.Length; i++)
                        nextQueue.Enqueue(resolvedParts[i]);
                    while (queue.Count > 0)
                        nextQueue.Enqueue(queue.Dequeue());

                    current = resolvedRoot;
                    queue = nextQueue;
                }
                else
                {
                    current = next;
                }
            }

            return Path.GetFullPath(current);
        }

        /// <summary>
        /// Writes <paramref name="bytes"/> to <paramref name="path"/> atomically using the shared
        /// <see cref="AtomicFile"/> writer in <c>BasisUniversal.TexFiles</c>.
        /// </summary>
        internal static bool TryWriteAtomic(string path, byte[] bytes, out string? errorMessage) =>
            AtomicFile.TryWriteAllBytes(path, bytes, out errorMessage);

        private static string LoadFailed(string inName, string first)
        {
            return FormattableString.Invariant(
                $"{first}\nERROR: Failed reading source image: {inName}\nERROR: Failed loading/preparing source images (error code 2)");
        }

        /// <summary>The whole run (<c>basisu_pack_tool.cpp</c> <c>pack()</c> / Rust <c>main.rs</c> <c>pack()</c>).</summary>
        private static bool TryPack(Options o, out string? error)
        {
            error = null;

            if (o.Inputs.Count == 0)
            {
                error = "No input image file(s) specified (use -file or list them on the command line)";
                return false;
            }
            if (o.Inputs.Count > 1)
            {
                error = FormattableString.Invariant(
                    $"rt-pack takes exactly one input image ({o.Inputs.Count} given): arrays, cubemaps and multiple inputs are not supported");
                return false;
            }
            string input = o.Inputs[0];

            // ---- Output format, then both flag sets, validated whatever the format.
            if (!TryResolveFormat(o, out RtFormat fmt, out error))
                return false;

            if (o.Bc7fFlags.HasValue && !RtEncoder.IsBc7fFlagsValid(o.Bc7fFlags.Value))
            {
                error = FormattableString.Invariant($"invalid bc7f flags {FLAGS_RULES}");
                return false;
            }
            if (!RtEncoder.IsBc7fFlagsValid(o.AstcRtBc7fFlags))
            {
                error = FormattableString.Invariant($"invalid ASTC rt bc7f flags {FLAGS_RULES}");
                return false;
            }

            // ---- Container and format pairs.
            Container container = ResolveContainer(o);
            if (container == Container.Ktx || container == Container.Pvr)
            {
                error = FormattableString.Invariant(
                    $"The {container.Name()} container is not supported by rt-pack; use -container ktx2, dds or astc");
                return false;
            }

            bool isAstc = fmt == RtFormat.AstcLdr4x4Rgba;
            if (o.AstcRt && !isAstc)
            {
                error = "-astc_rt (the real-time bc7f->ASTC encoder) only does -format ASTC_4x4";
                return false;
            }
            if (isAstc && !o.AstcRt)
            {
                error = "rt-pack only has the real-time ASTC 4x4 encoder: add -astc_rt";
                return false;
            }
            if (container == Container.Dds && isAstc)
            {
                error = FormattableString.Invariant(
                    $"Format {FormatName(fmt)} can't be written to DDS; use -container ktx2 or astc");
                return false;
            }
            if (container == Container.Astc && !isAstc)
            {
                error = FormattableString.Invariant(
                    $"The .astc container holds ASTC formats only (format {FormatName(fmt)}); use -container dds or ktx2");
                return false;
            }

            // ---- The header label, and basisu_pack's ASTC label warnings.
            bool srgb = o.SrgbHint switch
            {
                SrgbHint.FollowSource => o.SrgbSource,
                SrgbHint.Srgb => true,
                SrgbHint.Linear => false,
                _ => o.SrgbSource,
            };

            if (isAstc)
            {
                if (container == Container.Astc)
                {
                    if (o.SrgbHint != SrgbHint.FollowSource)
                        Warn("-out_srgb/-out_linear have no effect on .astc files (the format has no sRGB field)");
                }
                else if (srgb)
                {
                    Warn("-astc_rt always encodes ASTC blocks for the linear ASTC decode profile; this sRGB file will be decoded with the sRGB profile (a slight difference)");
                }
            }

            int nthreads = ThreadsFor(o);

            // ---- Output file name, checked up front.
            if (!TryOutputName(o, input, container, out string output, out error))
                return false;

            if (SameFile(output, input))
            {
                error = FormattableString.Invariant(
                    $"Output file \"{output}\" is the input file \"{input}\": not overwriting an input (choose another output name)");
                return false;
            }

            if (o.Debug)
                DumpSettings(o, fmt, container, output, srgb, nthreads);

            // ---- Load.
            InputFormat? imageFormatOpt = ImageLoader.FormatFor(input);
            if (!imageFormatOpt.HasValue)
            {
                error = LoadFailed(input, FormattableString.Invariant(
                    $"Failed loading image \"{input}\": unsupported file type (rt-pack reads .png .jpg .jpeg .jfif .tga .bmp)"));
                return false;
            }
            InputFormat imageFormat = imageFormatOpt.Value;

            try
            {
                var fi = new FileInfo(input);
                if (fi.Exists && (ulong)fi.Length > ImageLoader.MAX_ALLOC)
                {
                    error = LoadFailed(input, FormattableString.Invariant(
                        $"Failed loading image \"{input}\" (the file is {fi.Length} bytes, over rt-pack's {ImageLoader.MAX_ALLOC} byte input limit)"));
                    return false;
                }
            }
            catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException || ex is ArgumentException || ex is NotSupportedException)
            {
                // Fall through to File.ReadAllBytes error below.
            }

            byte[] inputBytes;
            try
            {
                inputBytes = File.ReadAllBytes(input);
            }
            catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException || ex is ArgumentException || ex is NotSupportedException)
            {
                string who = imageFormat == InputFormat.Png ? "load_png: " : string.Empty;
                error = LoadFailed(input, FormattableString.Invariant($"{who}Failed reading file \"{input}\"!"));
                return false;
            }

            if (!ImageLoader.TryDecode(inputBytes, imageFormat, out Raster? raster, out string? decodeError))
            {
                error = LoadFailed(input, FormattableString.Invariant($"Failed loading image \"{input}\" ({decodeError})"));
                return false;
            }

            // ---- Prep.
            if (o.YFlip)
                raster!.FlipY();

            RtEncodeParams encParams = RtEncodeParams.CreateDefault()
                .WithThreads(nthreads)
                .WithBc7fFlags(Bc7FlagsFor(o))
                .WithBc7ExactOpaqueAlpha(o.Bc7ExactOpaqueAlpha)
                .WithAstcBc7fFlags(o.AstcRtBc7fFlags);

            bool noAlpha = o.NoAlpha && !o.ForceAlpha && o.Swizzle[3] == 3;
            if (noAlpha)
            {
                if (!raster!.TryMakeRgbaSwizzledOpaque(o.Swizzle, out string? prepErr))
                {
                    error = FormattableString.Invariant($"Failed preparing the image: {prepErr}");
                    return false;
                }
            }
            else
            {
                encParams = encParams.WithSwizzle(o.Swizzle[0], o.Swizzle[1], o.Swizzle[2], o.Swizzle[3]);
            }

            bool hasAlpha = o.ForceAlpha || o.Swizzle[3] != 3 || (!o.NoAlpha && raster!.HasAlpha());

            // ---- Encode in memory.
            uint w = raster!.Width;
            uint h = raster.Height;
            RtEncodeError sizeErr = RtEncoder.OutputSizeInBytes(fmt, w, h, 0u, out long outSize);
            if (sizeErr != RtEncodeError.None)
            {
                error = FormattableString.Invariant($"encode failed: {RtEncoder.GetErrorMessage(sizeErr)}");
                return false;
            }
            if (outSize > int.MaxValue)
            {
                error = "encode failed: output size exceeds managed array limit";
                return false;
            }

            byte[] blocks;
            try
            {
                blocks = new byte[(int)outSize];
            }
            catch (OutOfMemoryException)
            {
                error = "encode failed: out of memory";
                return false;
            }

            RtEncodeError encErr = RtEncoder.EncodeImage(fmt, raster.Data, w, h, raster.NumComps, 0u, blocks, 0u, in encParams);
            if (encErr != RtEncodeError.None)
            {
                error = FormattableString.Invariant($"encode failed: {RtEncoder.GetErrorMessage(encErr)}");
                return false;
            }

            (uint tw, uint th) = o.EnsureDivisibleBy4Replicate
                ? RtEncoder.PaddedDimensions(w, h)
                : (w, h);

            // ---- Build container and write atomically.
            int writtenFileBytes;
            if (container == Container.Astc)
            {
                if (!AstcFile.TryCreate(4, 4, tw, th, blocks, out AstcFile? astcFile, out AstcFileError astcErr))
                {
                    error = FormattableString.Invariant($"Failed building the {container.Name()} file: {astcErr}");
                    return false;
                }
                byte[] astcBytes;
                try
                {
                    astcBytes = astcFile!.ToBytes();
                }
                catch (OutOfMemoryException)
                {
                    error = FormattableString.Invariant($"Failed building the {container.Name()} file: out of memory");
                    return false;
                }
                if (!TryWriteAtomic(output, astcBytes, out string? ioErr))
                {
                    error = FormattableString.Invariant($"Failed writing output file \"{output}\" ({ioErr})");
                    return false;
                }
                writtenFileBytes = astcBytes.Length;
            }
            else if (container == Container.Dds)
            {
                if (!DdsFile.TryWritePackDds(tw, th, srgb, blocks, out byte[] ddsBytes, out TexWriteError ddsErr))
                {
                    error = FormattableString.Invariant($"Failed building the {container.Name()} file: {ddsErr}");
                    return false;
                }
                if (!TryWriteAtomic(output, ddsBytes, out string? ioErr))
                {
                    error = FormattableString.Invariant($"Failed writing output file \"{output}\" ({ioErr})");
                    return false;
                }
                writtenFileBytes = ddsBytes.Length;
            }
            else
            {
                Ktx2BlockFormat kf = isAstc ? Ktx2BlockFormat.Astc4x4 : Ktx2BlockFormat.Bc7;
                string writer = FormattableString.Invariant($"rt-pack v{VERSION}");
                if (!Ktx2File.TryWriteKtx2(kf, tw, th, srgb, hasAlpha, o.YFlip, writer, blocks, out byte[] ktx2Bytes, out TexWriteError ktxErr))
                {
                    error = FormattableString.Invariant($"Failed building the {container.Name()} file: {ktxErr}");
                    return false;
                }
                if (!TryWriteAtomic(output, ktx2Bytes, out string? ioErr))
                {
                    error = FormattableString.Invariant($"Failed writing output file \"{output}\" ({ioErr})");
                    return false;
                }
                writtenFileBytes = ktx2Bytes.Length;
            }

            if (o.StatusOutput)
            {
                if (container == Container.Astc)
                {
                    OutLine(FormattableString.Invariant(
                        $"Wrote 1 .astc file(s) (format {FormatName(fmt)}, {tw}x{th}, 1 level(s), 1 layer(s), 1 face(s)):\n  \"{output}\""));
                }
                else
                {
                    OutLine(FormattableString.Invariant(
                        $"Wrote {container.Name()} file \"{output}\": {writtenFileBytes} bytes, format {FormatName(fmt)} {(srgb ? "(sRGB)" : "(UNORM)")}, {tw}x{th}, 1 level(s), 1 layer(s), 1 face(s)"));
                }
            }

            return true;
        }
    }
}
