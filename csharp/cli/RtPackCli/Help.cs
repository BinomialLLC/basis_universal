// Help.cs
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

// Rust: rust/rt-pack-cli/src/help.rs

namespace BasisUniversal.RtPackCli
{
    /// <summary>
    /// The <c>-help</c> text: <c>basisu_pack_tool_help.h</c>'s wording for the options rt-pack supports
    /// (lines under 80 columns), plus what isn't supported.
    /// Rust: <c>help</c>
    /// </summary>
    internal static class Help
    {
        /// <summary>The usage line, printed before <see cref="TEXT"/>.</summary>
        public const string USAGE = "\nUsage: rt-pack filename <options>\n";

        /// <summary>The help text (LF line endings, lines under 80 columns).</summary>
        public const string TEXT =
            "Turns one image into one standard GPU texture file (.ktx2, .dds or .astc)\n" +
            "holding BC7 or ASTC LDR 4x4 blocks, made by Basis Universal's real-time\n" +
            "encoders (BasisUniversal.RtEncode). Its options are basisu_pack's, cut down\n" +
            "to the ones it supports; they work the same way here. For every other format,\n" +
            "mipmaps, arrays and cubemaps use basisu_pack.\n" +
            "\n" +
            "Examples:\n" +
            "  rt-pack albedo.png                     (writes albedo.ktx2, BC7)\n" +
            "  rt-pack -format BC7 -output_file albedo.dds albedo.png\n" +
            "  rt-pack -format ASTC_4x4 -astc_rt -output_file albedo.astc albedo.png\n" +
            "  rt-pack -format BC7 -linear -y_flip -ensure_divisible_by_4_replicate mask.png\n" +
            "\n" +
            "Input: one image (.png .jpg .jpeg .jfif .tga .bmp), picked by its\n" +
            "extension, at most 16384 x 16384.\n" +
            "\n" +
            "Output format, -format <name> (any case; alias -dds_format; default BC7, with\n" +
            "a warning):\n" +
            "  BC7       the bc7f encoder.\n" +
            "  ASTC_4x4  the real-time ASTC 4x4 encoder (built on bc7f): needs -astc_rt.\n" +
            "\n" +
            "Output file:\n" +
            " -output_file <file> (alias -out_file): the file to write. Its extension\n" +
            "  (.ktx2 .dds .astc) picks the container; any other extension gets .ktx2\n" +
            "  data. Default: the input's name with the container's extension (.ktx2\n" +
            "  unless -container says otherwise), in the current directory.\n" +
            " -output_path <dir> (alias -out_path): the directory for that default name\n" +
            "  (ignored with -output_file: put the directory in its path instead).\n" +
            " -container <ktx2|dds|astc> (or -ktx2, -dds): the file type, when the\n" +
            "  extension doesn't say. Which formats each one holds:\n" +
            "    ktx2  BC7 and ASTC_4x4 (the default container)\n" +
            "    dds   BC7\n" +
            "    astc  ASTC_4x4\n" +
            "  (.ktx and .pvr are basisu_pack containers that rt-pack doesn't write.)\n" +
            " -ktx2_no_zstandard: accepted; rt-pack always writes uncompressed .ktx2\n" +
            "  files (no Zstandard).\n" +
            " The file is written only if everything succeeded (a temporary file, then\n" +
            " renamed), and never over the input.\n" +
            "\n" +
            "Color or data (pick one; later presets override earlier ones):\n" +
            " -srgb (default): the image is color: photos, albedo, UI. -photo is the\n" +
            "  same (identical output).\n" +
            " -linear: the image is data (roughness, masks, heights, AO).\n" +
            " -normal_map (alias -texture): normal maps; the same as -linear here.\n" +
            "  What they change: the file's sRGB/UNORM label.\n" +
            " -out_srgb / -out_linear: change only the sRGB/UNORM label stored in the\n" +
            "  file (the texels never change). By default the label follows -srgb/-linear.\n" +
            "  They have no effect on .astc files (the format has no sRGB field).\n" +
            "\n" +
            "Image prep:\n" +
            " -ensure_divisible_by_4_replicate: enlarge the image so its width and height\n" +
            "  are divisible by 4, by duplicating the right/bottom edge pixels (e.g. 61x37\n" +
            "  -> 64x40; the output is the bigger size). Some D3D10/11/12 devices require\n" +
            "  a BC texture's top mip level to be divisible by 4. Order: -y_flip, then the\n" +
            "  padding (on the right and at the end of the stored rows). Off by default.\n" +
            "  The old name -ensure_divisible_by_4 still works (an alias).\n" +
            "  basisu_pack's -ensure_divisible_by_4_resize (resample to a multiple of 4)\n" +
            "  is not supported by rt-pack (it has no resampler): use basisu_pack for it.\n" +
            " -y_flip: flip the image upside down, for loaders/APIs that expect the\n" +
            "  bottom row first. .ktx2 files record it with the KTXorientation key \"ru\".\n" +
            " -swizzle <xyzw>: rearrange or copy channels. The 4 letters, each r, g, b or\n" +
            "  a, say which input channel goes into output R, G, B and A. E.g. bgra swaps\n" +
            "  red and blue; rgbr copies red into alpha. (0 1 2 3 also mean r g b a.)\n" +
            "  Default rgba.\n" +
            " -separate_rg_to_color_alpha: same as -swizzle rrrg: red goes to R, G and B,\n" +
            "  green goes to alpha (two-channel normal maps).\n" +
            " -no_alpha: ignore the input's alpha: every pixel is treated as fully opaque\n" +
            "  (alpha 255), after the swizzle. A swizzle that fills alpha from another\n" +
            "  channel keeps it.\n" +
            " -force_alpha: override -no_alpha, and treat the image as having alpha.\n" +
            "\n" +
            "Encoder settings:\n" +
            "- BC7 (-format BC7): bc7f.\n" +
            "  -bc7f (default; alias -dds_bc7f): the fast encoder (the only one here).\n" +
            "   -bc7f_level <0-2> (alias -dds_bc7f_level): 0 = fastest, 1 = default,\n" +
            "   2 = slowest and best.\n" +
            "  -bc7_exact_opaque_alpha: every fully opaque 4x4 block decodes to alpha\n" +
            "   255 exactly (without it some pixels decode to 254), at a slight cost in\n" +
            "   RGB quality.\n" +
            "  -bc7f_flags <hex>: experts only: bc7f's exact flag bits (bc7f::\n" +
            "   cPackBC7Flag* in the source); overrides -bc7f_level.\n" +
            "- ASTC LDR 4x4 (-format ASTC_4x4):\n" +
            "  -astc_rt (required): the real-time ASTC 4x4 encoder (built on bc7f). It\n" +
            "   always encodes for the linear ASTC decode profile; an sRGB file keeps its\n" +
            "   sRGB label (a slight difference; a warning says so).\n" +
            "   .ktx2 output with alpha is marked RGBA in the DFD like basisu_pack's\n" +
            "   (channel id 3, non-standard: ktx validate rejects it).\n" +
            "   -astc_rt_bc7f_flags <hex>: experts only: its exact bc7f flag bits\n" +
            "   (implies -astc_rt).\n" +
            "\n" +
            "Other:\n" +
            " -quiet (alias -no_status_output): print only warnings and errors.\n" +
            " -debug: print every setting the tool ended up using (and which option set\n" +
            "  it).\n" +
            " -max_threads <n>: use at most n threads (default: all CPU threads).\n" +
            " -no_multithreading (aliases -no_threading, -no_threads): use one thread.\n" +
            " -help (or -h, -?): this text. -version: print the version and exit.\n" +
            "\n" +
            "Not supported (basisu_pack options rt-pack rejects with an error): other\n" +
            "formats, more than one input, @listfiles and -multifile_*, -alpha_file,\n" +
            "-tex_type/-cubemap/-tex_array, -mipmap and -mip_*, -resample*, -renorm,\n" +
            "-ts/-tl, HDR options, -bc7e_scalar*, -bc1_quality, ASTC LDR encoder options\n" +
            "(-effort, -quality, -weights, -xuastc_*, -xs/-xp, ...), ETC/BC6H/ASTC HDR\n" +
            "options, -ktx/-container ktx/pvr, -ktx2_zstandard_level, -stats, -verbose,\n" +
            "-unpack_png. basisu's .basis/.ktx2 format and mode options (-etc1s, -uastc,\n" +
            "-q, ...) are rejected too: pick the format with -format.\n";
    }
}
