// Options.cs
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

// Rust: rust/rt-pack-cli/src/options.rs

using System;
using System.Collections.Generic;
using System.Runtime.CompilerServices;

[assembly: InternalsVisibleTo("BasisUniversal.Tests")]

namespace BasisUniversal.RtPackCli
{
    /// <summary>
    /// The output containers <c>basisu_pack</c> knows (<c>g_container_names</c>); rt-pack writes three of them.
    /// Rust: <c>options::Container</c>
    /// </summary>
    internal enum Container
    {
        /// <summary><c>.dds</c>.</summary>
        Dds,
        /// <summary><c>.ktx</c> (KTX1): not supported by rt-pack.</summary>
        Ktx,
        /// <summary><c>.ktx2</c> (the default).</summary>
        Ktx2,
        /// <summary><c>.astc</c>.</summary>
        Astc,
        /// <summary><c>.pvr</c>: reserved in <c>basisu_pack</c> too.</summary>
        Pvr,
    }

    internal static class ContainerExtensions
    {
        private static readonly Container[] s_allContainers =
        {
            Container.Dds,
            Container.Ktx,
            Container.Ktx2,
            Container.Astc,
            Container.Pvr,
        };

        /// <summary><c>basisu_pack</c>'s container name.</summary>
        public static string Name(this Container container)
        {
            return container switch
            {
                Container.Dds => "dds",
                Container.Ktx => "ktx",
                Container.Ktx2 => "ktx2",
                Container.Astc => "astc",
                Container.Pvr => "pvr",
                _ => "ktx2",
            };
        }

        /// <summary><c>parse_container()</c>: an optional leading dot, any ASCII case.</summary>
        public static bool TryParse(string s, out Container container)
        {
            if (s.Length > 0 && s[0] == '.')
                s = s.Substring(1);

            for (int i = 0; i < s_allContainers.Length; i++)
            {
                Container c = s_allContainers[i];
                if (OptionsParser.EqualsIgnoreAsciiCase(c.Name(), s))
                {
                    container = c;
                    return true;
                }
            }

            container = default;
            return false;
        }
    }

    /// <summary>
    /// The header label hint (<c>-out_srgb</c> / <c>-out_linear</c>; C++ <c>dds_srgb_hint</c>).
    /// Rust: <c>options::SrgbHint</c>
    /// </summary>
    internal enum SrgbHint
    {
        /// <summary>Follow the source data setting (<c>-srgb</c> / <c>-linear</c>).</summary>
        FollowSource,
        /// <summary><c>-out_linear</c>.</summary>
        Linear,
        /// <summary><c>-out_srgb</c>.</summary>
        Srgb,
    }

    /// <summary>
    /// What parsing asks the caller to do next.
    /// Rust: <c>options::Parsed</c>
    /// </summary>
    internal enum ParsedKind
    {
        /// <summary>Run with parsed options.</summary>
        Run,
        /// <summary><c>-help</c> / <c>-h</c> / <c>-?</c>: print the usage, then exit successfully.</summary>
        Help,
        /// <summary><c>-version</c>: exit successfully now (the banner is already printed).</summary>
        Version,
    }

    /// <summary>
    /// The parsed command line (<c>basisu_pack</c>'s <c>pack_options</c>, the supported fields).
    /// Rust: <c>options::Options</c>
    /// </summary>
    internal sealed class Options
    {
        /// <summary>Source images (positional and <c>-file</c>), in order.</summary>
        public List<string> Inputs { get; } = new List<string>();

        /// <summary><c>-output_file</c>.</summary>
        public string? OutputFile { get; set; }

        /// <summary><c>-output_path</c>.</summary>
        public string? OutputPath { get; set; }

        /// <summary><c>-format</c> / <c>-dds_format</c> as given (null: not given).</summary>
        public string? FormatToken { get; set; }

        /// <summary><c>-container</c>, <c>-ktx2</c>, <c>-dds</c>.</summary>
        public Container? Container { get; set; }

        /// <summary><c>-srgb</c> / <c>-photo</c> (true, the default) or <c>-linear</c> / <c>-normal_map</c> / <c>-texture</c> (false).</summary>
        public bool SrgbSource { get; set; } = true;

        /// <summary><c>-out_srgb</c> / <c>-out_linear</c>.</summary>
        public SrgbHint SrgbHint { get; set; } = SrgbHint.FollowSource;

        /// <summary><c>-y_flip</c>.</summary>
        public bool YFlip { get; set; }

        /// <summary><c>-ensure_divisible_by_4_replicate</c> (alias: <c>-ensure_divisible_by_4</c>).</summary>
        public bool EnsureDivisibleBy4Replicate { get; set; }

        /// <summary><c>-swizzle</c> / <c>-separate_rg_to_color_alpha</c>.</summary>
        public byte[] Swizzle { get; } = { 0, 1, 2, 3 };

        /// <summary><c>-no_alpha</c> (C++ <c>m_check_for_alpha = false</c>).</summary>
        public bool NoAlpha { get; set; }

        /// <summary><c>-force_alpha</c>.</summary>
        public bool ForceAlpha { get; set; }

        /// <summary><c>-bc7f_level</c> (0-2; default 1).</summary>
        public uint Bc7fLevel { get; set; } = 1u;

        /// <summary><c>-bc7f_flags</c> (overrides the level).</summary>
        public uint? Bc7fFlags { get; set; }

        /// <summary><c>-bc7_exact_opaque_alpha</c>.</summary>
        public bool Bc7ExactOpaqueAlpha { get; set; }

        /// <summary><c>-astc_rt</c> (or implied by <c>-astc_rt_bc7f_flags</c>).</summary>
        public bool AstcRt { get; set; }

        /// <summary><c>-astc_rt_bc7f_flags</c> (default 0 = <c>fast_pack_astc</c>'s default set, as <c>basisu_pack</c>).</summary>
        public uint AstcRtBc7fFlags { get; set; }

        /// <summary>False with <c>-no_multithreading</c>.</summary>
        public bool Multithreading { get; set; } = true;

        /// <summary><c>-max_threads</c> (1-1024; default 1024 as <c>basisu_pack</c>).</summary>
        public uint MaxThreads { get; set; } = 1024u;

        /// <summary>False with <c>-quiet</c> / <c>-no_status_output</c>.</summary>
        public bool StatusOutput { get; set; } = true;

        /// <summary><c>-debug</c>.</summary>
        public bool Debug { get; set; }

        /// <summary>Parameter key -&gt; the option that last set it (the <c>-debug</c> dump; "default" if absent).</summary>
        public SortedDictionary<string, string> Sources { get; } = new SortedDictionary<string, string>(StringComparer.Ordinal);

        /// <summary>The option that last set <paramref name="key"/>, or "default".</summary>
        public string SourceOf(string key)
        {
            return Sources.TryGetValue(key, out string? src) ? src : "default";
        }
    }

    /// <summary>
    /// Command-line parser mirroring <c>rust/rt-pack-cli/src/options.rs</c>.
    /// </summary>
    internal static class OptionsParser
    {
        /// <summary>The options rt-pack supports, as listed in "not supported" messages.</summary>
        public const string SUPPORTED_SUMMARY =
            "-file -format -output_file -output_path -container -ktx2 -dds -ktx2_no_zstandard " +
            "-srgb -photo -linear -normal_map -out_srgb -out_linear -y_flip -ensure_divisible_by_4_replicate -swizzle " +
            "-separate_rg_to_color_alpha -no_alpha -force_alpha -bc7f -bc7f_level -bc7f_flags -bc7_exact_opaque_alpha -astc_rt " +
            "-astc_rt_bc7f_flags -max_threads -no_multithreading -quiet -debug -help -version";

        /// <summary>Every other option <c>basisu_pack</c> has: rejected as "not supported by rt-pack".</summary>
        private static readonly string[] s_unsupportedPackOptions =
        {
            "-alpha_file",
            "-multifile_printf",
            "-multifile_first",
            "-multifile_num",
            "-ktx",
            "-dev_ktx1_legacy_writer",
            "-ktx2_zstandard_level",
            "-tex_type",
            "-cubemap",
            "-tex_array",
            "-texarray",
            "-resample",
            "-resample_factor",
            "-renorm",
            "-ts",
            "-tl",
            "-hdr_ldr_no_srgb_to_linear",
            "-hdr_ldr_upconversion_no_srgb_to_linear",
            "-hdr_ldr_upconversion_black_bias",
            "-hdr_ldr_upconversion_nit_multiplier",
            "-mipmap",
            "-mip_scale",
            "-mip_filter",
            "-mip_renorm",
            "-mip_clamp",
            "-mip_fast",
            "-mip_slow",
            "-mip_smallest",
            "-mip_srgb",
            "-mip_linear",
            "-verbose",
            "-stats",
            "-image_stats",
            "-unpack_png",
            "-no_stats",
            "-quality",
            "-effort",
            "-bc1_quality",
            "-bc7e_scalar",
            "-bc7e",
            "-dds_bc7e_scalar",
            "-dds_bc7e",
            "-bc7e_scalar_level",
            "-dds_bc7e_scalar_level",
            "-xuastc_use_auto_comp",
            "-xuastc_ldr_use_auto_comp",
            "-xuastc_use_basisu",
            "-xuastc_ldr_use_basisu",
            "-xuastc_use_astcf",
            "-xuastc_ldr_use_astcf",
            "-xuastc_merge_astcf",
            "-xuastc_ldr_merge_astcf",
            "-xuastc_blurring",
            "-xuastc_ldr_blurring",
            "-xuastc_no_blurring",
            "-xuastc_ldr_no_blurring",
            "-xuastc_no_deblocking",
            "-xuastc_ldr_no_deblocking",
            "-xuastc_deblocking_largest",
            "-xuastc_ldr_deblocking_largest",
            "-xuastc_deblocking_all",
            "-xuastc_ldr_deblocking_all",
            "-xuastc_deblocking_scd_no_filtering",
            "-xuastc_ldr_deblocking_scd_no_filtering",
            "-xuastc_deblocking_no_scd_filtering_largest",
            "-xuastc_ldr_deblocking_no_scd_filtering_largest",
            "-xuastc_deblocking_no_scd_filtering_all",
            "-xuastc_ldr_deblocking_no_scd_filtering_all",
            "-xuastc_deblocking_num_passes",
            "-xuastc_ldr_deblocking_num_passes",
            "-xuastc_sharpen",
            "-xuastc_ldr_sharpen",
            "-xuastc_no_sharpen",
            "-xuastc_ldr_no_sharpen",
            "-weights",
            "-xuastc_weights",
            "-xuastc_ldr_weights",
            "-xuastc_heavy_subset_usage",
            "-xuastc_ldr_heavy_subset_usage",
            "-xuastc_no_heavy_subset_usage",
            "-xuastc_ldr_no_heavy_subset_usage",
            "-xuastc_no_self_validate",
            "-xuastc_ldr_no_self_validate",
            "-xs",
            "-xsu",
            "-xp",
            "-xpu",
            "-xuastc_debug_block",
            "-etc2_hq",
            "-eac_hq",
            "-etc2_no_full",
            "-etc_fast",
            "-uastc_level",
            "-hdr_uber_mode",
            "-hdr_ultra_quant",
            "-hdr_favor_astc",
            "-lambda",
            "-hdr_6x6_level",
            "-hdr_6x6_jnd",
            "-hdr_6x6_extra_pats",
            "-hdr_6x6_brute_force_pats",
            "-hdr_6x6_comp_levels",
            "-hdr_6x6_no_gaussian",
            "-hdr_6x6_gaussian1",
            "-hdr_6x6_gaussian2",
            "-rec_2020",
            "-astc_hdr_4x4_encoder",
            "-astc_hdr_rt_ls_passes",
            "-astc_hdr_rt_log_bias",
            "-astc_hdr_rt_weights",
            "-astc_hdr_rt_no_refine",
            "-astc_hdr_rt_full_submode",
            "-bc6h_diff_modes",
            "-bc6h_2subset_pats",
            "-bc6h_no_hq_ls",
            "-bc6h_brute_force_w4",
        };

        /// <summary>basisu's own supercompression / mode options, rejected with a specific message.</summary>
        private static readonly string[] s_rejectedExact =
        {
            "-etc1s",
            "-xubc7",
            "-q",
            "-comp_level",
            "-max_endpoints",
            "-max_selectors",
            "-no_selector_rdo",
            "-no_endpoint_rdo",
            "-basis",
            "-unpack",
            "-info",
            "-validate",
            "-compare",
            "-compare_hdr",
            "-rt_encode",
            "-xy",
            "-xyd",
            "-individual",
            "-parallel",
            "-userdata0",
            "-userdata1",
            "-framerate",
        };

        private static readonly string[] s_rejectedPrefixes =
        {
            "-uastc",
            "-ldr_",
            "-astc_ldr_",
            "-xuastc",
            "-hdr",
            "-lrdo",
            "-ktx2_animdata",
            "-export_",
            "-xs",
            "-xd",
            "-etc1s_",
        };

        private static readonly (string Canonical, string[] Aliases)[] s_supported =
        {
            ("-file", Array.Empty<string>()),
            ("-format", new[] { "-dds_format" }),
            ("-container", Array.Empty<string>()),
            ("-dds", Array.Empty<string>()),
            ("-ktx2", Array.Empty<string>()),
            ("-output_file", new[] { "-out_file" }),
            ("-output_path", new[] { "-out_path" }),
            ("-out_srgb", Array.Empty<string>()),
            ("-out_linear", Array.Empty<string>()),
            ("-ktx2_no_zstandard", Array.Empty<string>()),
            ("-y_flip", Array.Empty<string>()),
            ("-swizzle", Array.Empty<string>()),
            ("-separate_rg_to_color_alpha", new[] { "-seperate_rg_to_color_alpha" }),
            ("-ensure_divisible_by_4_replicate", new[] { "-ensure_divisible_by_4" }),
            ("-no_alpha", Array.Empty<string>()),
            ("-force_alpha", Array.Empty<string>()),
            ("-srgb", Array.Empty<string>()),
            ("-photo", Array.Empty<string>()),
            ("-linear", Array.Empty<string>()),
            ("-normal_map", new[] { "-texture" }),
            ("-no_multithreading", new[] { "-no_threading", "-no_threads" }),
            ("-max_threads", Array.Empty<string>()),
            ("-no_status_output", new[] { "-quiet" }),
            ("-debug", Array.Empty<string>()),
            ("-bc7f", new[] { "-dds_bc7f" }),
            ("-bc7f_level", new[] { "-dds_bc7f_level" }),
            ("-bc7f_flags", Array.Empty<string>()),
            ("-bc7_exact_opaque_alpha", Array.Empty<string>()),
            ("-astc_rt", Array.Empty<string>()),
            ("-astc_rt_bc7f_flags", Array.Empty<string>()),
        };

        private static readonly string[] s_keysFormat = { "format" };
        private static readonly string[] s_keysContainer = { "container" };
        private static readonly string[] s_keysSrgbHint = { "srgb_hint" };
        private static readonly string[] s_keysKtx2Zstd = { "ktx2_zstd" };
        private static readonly string[] s_keysYFlip = { "y_flip" };
        private static readonly string[] s_keysSwizzle = { "swizzle" };
        private static readonly string[] s_keysEnsureDiv4 = { "ensure_divisible_by_4_replicate" };
        private static readonly string[] s_keysCheckAlpha = { "check_for_alpha" };
        private static readonly string[] s_keysForceAlpha = { "force_alpha" };
        private static readonly string[] s_keysSrgb = { "srgb" };
        private static readonly string[] s_keysMultithreading = { "multithreading" };
        private static readonly string[] s_keysMaxThreads = { "max_threads" };
        private static readonly string[] s_keysStatusOutput = { "status_output" };
        private static readonly string[] s_keysDebug = { "debug" };
        private static readonly string[] s_keysBc7Encoder = { "bc7_encoder" };
        private static readonly string[] s_keysBc7Level = { "bc7_encoder", "bc7f_level" };
        private static readonly string[] s_keysBc7Flags = { "bc7_encoder", "bc7f_flags" };
        private static readonly string[] s_keysBc7ExactOpaque = { "bc7_exact_opaque_alpha" };
        private static readonly string[] s_keysAstcRt = { "astc_rt" };
        private static readonly string[] s_keysAstcRtFlags = { "astc_rt", "astc_rt_bc7f_flags" };

        /// <summary>ASCII-only case-insensitive equality (matches Rust <c>eq_ignore_ascii_case</c>).</summary>
        public static bool EqualsIgnoreAsciiCase(string a, string b)
        {
            if (a.Length != b.Length)
                return false;
            for (int i = 0; i < a.Length; i++)
            {
                char ca = a[i];
                char cb = b[i];
                if (ca == cb)
                    continue;
                if (ca >= 'A' && ca <= 'Z')
                    ca = (char)(ca + ('a' - 'A'));
                if (cb >= 'A' && cb <= 'Z')
                    cb = (char)(cb + ('a' - 'A'));
                if (ca != cb)
                    return false;
            }
            return true;
        }

        private static bool StartsWithIgnoreAsciiCase(string text, string prefix)
        {
            if (text.Length < prefix.Length)
                return false;
            for (int i = 0; i < prefix.Length; i++)
            {
                char ca = text[i];
                char cb = prefix[i];
                if (ca == cb)
                    continue;
                if (ca >= 'A' && ca <= 'Z')
                    ca = (char)(ca + ('a' - 'A'));
                if (cb >= 'A' && cb <= 'Z')
                    cb = (char)(cb + ('a' - 'A'));
                if (ca != cb)
                    return false;
            }
            return true;
        }

        /// <summary><c>opt_match()</c>: ASCII case-insensitive, and <c>--name</c> matches <c>-name</c>.</summary>
        public static bool OptMatch(string arg, string name)
        {
            if (EqualsIgnoreAsciiCase(arg, name))
                return true;
            if (arg.StartsWith("--", StringComparison.Ordinal))
                return EqualsIgnoreAsciiCase(arg.Substring(1), name);
            return false;
        }

        private static bool IsRejectedBasisuOption(string arg)
        {
            string name = arg.StartsWith("--", StringComparison.Ordinal) ? arg.Substring(1) : arg;
            for (int i = 0; i < s_rejectedExact.Length; i++)
            {
                if (EqualsIgnoreAsciiCase(name, s_rejectedExact[i]))
                    return true;
            }
            for (int i = 0; i < s_rejectedPrefixes.Length; i++)
            {
                if (StartsWithIgnoreAsciiCase(name, s_rejectedPrefixes[i]))
                    return true;
            }
            return false;
        }

        /// <summary><c>numparse_magnitude()</c>: <c>[ws*] [+|-] digit+</c> (base 10, or 16 with optional 0x/0X), nothing else, no overflow.</summary>
        internal static bool TryParseMagnitude(string s, uint radix, out bool neg, out ulong mag)
        {
            neg = false;
            mag = 0ul;

            int pos = 0;
            while (pos < s.Length)
            {
                char c = s[pos];
                if (c == ' ' || c == '\t' || c == '\n' || c == '\u000B' || c == '\u000C' || c == '\r')
                    pos++;
                else
                    break;
            }

            if (pos < s.Length)
            {
                if (s[pos] == '+')
                {
                    pos++;
                }
                else if (s[pos] == '-')
                {
                    neg = true;
                    pos++;
                }
            }

            if (radix == 16u && pos + 1 < s.Length && s[pos] == '0' && (s[pos + 1] == 'x' || s[pos + 1] == 'X'))
                pos += 2;

            if (pos >= s.Length)
                return false;

            ulong acc = 0ul;
            for (int i = pos; i < s.Length; i++)
            {
                char c = s[i];
                uint d;
                if (c >= '0' && c <= '9')
                    d = (uint)(c - '0');
                else if (radix == 16u && c >= 'a' && c <= 'f')
                    d = (uint)(10 + (c - 'a'));
                else if (radix == 16u && c >= 'A' && c <= 'F')
                    d = (uint)(10 + (c - 'A'));
                else
                    return false;

                if (d >= radix)
                    return false;
                if (acc > (ulong.MaxValue - d) / radix)
                    return false;
                acc = acc * radix + d;
            }

            mag = acc;
            return true;
        }

        /// <summary><c>parse_opt_int()</c> for the ranges rt-pack uses.</summary>
        internal static bool TryParseInt(string opt, string s, long lo, long hi, out long value, out string? error)
        {
            value = 0L;
            if (TryParseMagnitude(s, 10u, out bool neg, out ulong mag) && mag <= (ulong)long.MaxValue)
            {
                long v = neg ? -(long)mag : (long)mag;
                if (v >= lo && v <= hi)
                {
                    value = v;
                    error = null;
                    return true;
                }
            }

            error = FormattableString.Invariant($"{opt}: expected an integer in [{lo},{hi}], got \"{s}\"");
            return false;
        }

        /// <summary><c>parse_opt_uint32(..., 0, UINT32_MAX, ..., 16)</c>.</summary>
        internal static bool TryParseHexU32(string opt, string s, out uint value, out string? error)
        {
            value = 0u;
            if (TryParseMagnitude(s, 16u, out bool neg, out ulong mag) && !neg && mag <= uint.MaxValue)
            {
                value = (uint)mag;
                error = null;
                return true;
            }

            error = FormattableString.Invariant($"{opt}: expected a hex value, got \"{s}\"");
            return false;
        }

        private static int NumArgs(string canonical)
        {
            return canonical switch
            {
                "-file" => 1,
                "-format" => 1,
                "-container" => 1,
                "-output_file" => 1,
                "-output_path" => 1,
                "-swizzle" => 1,
                "-bc7f_level" => 1,
                "-bc7f_flags" => 1,
                "-astc_rt_bc7f_flags" => 1,
                "-max_threads" => 1,
                _ => 0,
            };
        }

        private static bool TryApply(Options o, string canonical, string opt, string value, out string[] keys, out string? error)
        {
            error = null;
            switch (canonical)
            {
                case "-format":
                    o.FormatToken = value.Length > 0 ? value : null;
                    keys = s_keysFormat;
                    return true;
                case "-container":
                    if (!ContainerExtensions.TryParse(value, out Container c))
                    {
                        keys = Array.Empty<string>();
                        error = FormattableString.Invariant($"{opt}: unknown container \"{value}\" (valid: dds ktx ktx2 astc pvr)");
                        return false;
                    }
                    o.Container = c;
                    keys = s_keysContainer;
                    return true;
                case "-dds":
                    o.Container = Container.Dds;
                    keys = s_keysContainer;
                    return true;
                case "-ktx2":
                    o.Container = Container.Ktx2;
                    keys = s_keysContainer;
                    return true;
                case "-out_srgb":
                    o.SrgbHint = SrgbHint.Srgb;
                    keys = s_keysSrgbHint;
                    return true;
                case "-out_linear":
                    o.SrgbHint = SrgbHint.Linear;
                    keys = s_keysSrgbHint;
                    return true;
                case "-ktx2_no_zstandard":
                    keys = s_keysKtx2Zstd;
                    return true;
                case "-y_flip":
                    o.YFlip = true;
                    keys = s_keysYFlip;
                    return true;
                case "-swizzle":
                    if (value.Length != 4)
                    {
                        keys = Array.Empty<string>();
                        error = FormattableString.Invariant($"{opt} requires exactly 4 characters (each one of [rgba] or [0123])");
                        return false;
                    }
                    for (int k = 0; k < 4; k++)
                    {
                        char ch = value[k];
                        if (ch >= 'A' && ch <= 'Z')
                            ch = (char)(ch + ('a' - 'A'));
                        switch (ch)
                        {
                            case 'r':
                            case '0':
                                o.Swizzle[k] = 0;
                                break;
                            case 'g':
                            case '1':
                                o.Swizzle[k] = 1;
                                break;
                            case 'b':
                            case '2':
                                o.Swizzle[k] = 2;
                                break;
                            case 'a':
                            case '3':
                                o.Swizzle[k] = 3;
                                break;
                            default:
                                keys = Array.Empty<string>();
                                error = FormattableString.Invariant($"{opt} characters must be one of [rgba] or [0123]");
                                return false;
                        }
                    }
                    keys = s_keysSwizzle;
                    return true;
                case "-separate_rg_to_color_alpha":
                    o.Swizzle[0] = 0;
                    o.Swizzle[1] = 0;
                    o.Swizzle[2] = 0;
                    o.Swizzle[3] = 1;
                    keys = s_keysSwizzle;
                    return true;
                case "-ensure_divisible_by_4_replicate":
                    o.EnsureDivisibleBy4Replicate = true;
                    keys = s_keysEnsureDiv4;
                    return true;
                case "-no_alpha":
                    o.NoAlpha = true;
                    keys = s_keysCheckAlpha;
                    return true;
                case "-force_alpha":
                    o.ForceAlpha = true;
                    keys = s_keysForceAlpha;
                    return true;
                case "-srgb":
                case "-photo":
                    o.SrgbSource = true;
                    keys = s_keysSrgb;
                    return true;
                case "-linear":
                case "-normal_map":
                    o.SrgbSource = false;
                    keys = s_keysSrgb;
                    return true;
                case "-no_multithreading":
                    o.Multithreading = false;
                    keys = s_keysMultithreading;
                    return true;
                case "-max_threads":
                    if (!TryParseInt(opt, value, 1L, 1024L, out long mt, out error))
                    {
                        keys = Array.Empty<string>();
                        return false;
                    }
                    o.MaxThreads = (uint)mt;
                    keys = s_keysMaxThreads;
                    return true;
                case "-no_status_output":
                    o.StatusOutput = false;
                    keys = s_keysStatusOutput;
                    return true;
                case "-debug":
                    o.Debug = true;
                    keys = s_keysDebug;
                    return true;
                case "-bc7f":
                    keys = s_keysBc7Encoder;
                    return true;
                case "-bc7f_level":
                    if (!TryParseInt(opt, value, 0L, 2L, out long lvl, out error))
                    {
                        keys = Array.Empty<string>();
                        return false;
                    }
                    o.Bc7fLevel = (uint)lvl;
                    keys = s_keysBc7Level;
                    return true;
                case "-bc7f_flags":
                    if (!TryParseHexU32(opt, value, out uint flags, out error))
                    {
                        keys = Array.Empty<string>();
                        return false;
                    }
                    o.Bc7fFlags = flags;
                    keys = s_keysBc7Flags;
                    return true;
                case "-bc7_exact_opaque_alpha":
                    o.Bc7ExactOpaqueAlpha = true;
                    keys = s_keysBc7ExactOpaque;
                    return true;
                case "-astc_rt":
                    o.AstcRt = true;
                    keys = s_keysAstcRt;
                    return true;
                case "-astc_rt_bc7f_flags":
                    if (!TryParseHexU32(opt, value, out uint astcFlags, out error))
                    {
                        keys = Array.Empty<string>();
                        return false;
                    }
                    o.AstcRtBc7fFlags = astcFlags;
                    o.AstcRt = true;
                    keys = s_keysAstcRtFlags;
                    return true;
                default:
                    keys = Array.Empty<string>();
                    error = FormattableString.Invariant($"internal error: unhandled option {opt}");
                    return false;
            }
        }

        private static string? FindSupportedCanonical(string arg)
        {
            for (int i = 0; i < s_supported.Length; i++)
            {
                if (OptMatch(arg, s_supported[i].Canonical))
                    return s_supported[i].Canonical;
                string[] aliases = s_supported[i].Aliases;
                for (int j = 0; j < aliases.Length; j++)
                {
                    if (OptMatch(arg, aliases[j]))
                        return s_supported[i].Canonical;
                }
            }
            return null;
        }

        private static bool IsUnsupportedPackOption(string arg)
        {
            for (int i = 0; i < s_unsupportedPackOptions.Length; i++)
            {
                if (OptMatch(arg, s_unsupportedPackOptions[i]))
                    return true;
            }
            return false;
        }

        /// <summary>
        /// Parses the arguments after the program name (<c>parse_command_line()</c>).
        /// On failure, <paramref name="error"/> is the message for stderr (without the "ERROR: " prefix).
        /// </summary>
        public static bool TryParse(string[] args, out ParsedKind kind, out Options? options, out string? error)
        {
            var o = new Options();
            kind = ParsedKind.Run;
            options = null;
            error = null;

            int i = 0;
            while (i < args.Length)
            {
                string arg = args[i] ?? string.Empty;
                if (OptMatch(arg, "-help") || OptMatch(arg, "-h") || string.Equals(arg, "-?", StringComparison.Ordinal))
                {
                    kind = ParsedKind.Help;
                    return true;
                }
                if (OptMatch(arg, "-version"))
                {
                    kind = ParsedKind.Version;
                    return true;
                }

                if (!arg.StartsWith("-", StringComparison.Ordinal))
                {
                    if (arg.StartsWith("@", StringComparison.Ordinal))
                    {
                        error = FormattableString.Invariant($"{arg}: @listfile input lists are not supported by rt-pack (one input image)");
                        return false;
                    }
                    o.Inputs.Add(arg);
                    o.Sources["inputs"] = "positional";
                    i++;
                    continue;
                }

                string? canonical = FindSupportedCanonical(arg);
                if (canonical is null)
                {
                    if (IsUnsupportedPackOption(arg))
                    {
                        error = OptMatch(arg, "-ktx2_zstandard_level")
                            ? FormattableString.Invariant($"{arg}: not supported: no Zstandard (rt-pack writes uncompressed .ktx2 files only)")
                            : FormattableString.Invariant($"{arg}: not supported by rt-pack (supported: {SUPPORTED_SUMMARY})");
                        return false;
                    }
                    if (IsRejectedBasisuOption(arg))
                    {
                        error = FormattableString.Invariant($"\"{arg}\" is a basisu supercompression or mode option; rt-pack writes standard GPU formats (use -format)");
                        return false;
                    }
                    error = FormattableString.Invariant($"Unrecognized command line option: {arg}");
                    return false;
                }

                int n = NumArgs(canonical);
                if (args.Length - (i + 1) < n)
                {
                    error = FormattableString.Invariant($"Expected {n} value(s) to follow {arg}!");
                    return false;
                }

                if (canonical == "-file" || canonical == "-output_file" || canonical == "-output_path")
                {
                    string v = args[i + 1] ?? string.Empty;
                    string? given = v.Length > 0 ? v : null;
                    if (canonical == "-file")
                    {
                        if (v.StartsWith("@", StringComparison.Ordinal))
                        {
                            error = FormattableString.Invariant($"{v}: @listfile input lists are not supported by rt-pack (one input image)");
                            return false;
                        }
                        o.Inputs.Add(v);
                        o.Sources["inputs"] = arg;
                    }
                    else if (canonical == "-output_file")
                    {
                        o.OutputFile = given;
                        o.Sources["output_file"] = arg;
                    }
                    else
                    {
                        o.OutputPath = given;
                        o.Sources["output_path"] = arg;
                    }
                }
                else
                {
                    string val = n == 1 ? (args[i + 1] ?? string.Empty) : string.Empty;
                    if (!TryApply(o, canonical, arg, val, out string[] keys, out error))
                        return false;
                    for (int k = 0; k < keys.Length; k++)
                        o.Sources[keys[k]] = arg;
                }

                i += 1 + n;
            }

            options = o;
            return true;
        }
    }
}
