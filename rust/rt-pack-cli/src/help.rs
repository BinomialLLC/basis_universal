// help.rs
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

//! The `-help` text: `basisu_pack_tool_help.h`'s wording for the options rt-pack supports (keep lines under 80
//! columns), plus what isn't supported.

/// The usage line, printed before [`HELP`].
pub const USAGE: &str = "\nUsage: rt-pack filename <options>\n";

/// The help text.
pub const HELP: &str = "\
Turns one image into one standard GPU texture file (.ktx2, .dds or .astc)
holding BC7 or ASTC LDR 4x4 blocks, made by Basis Universal's real-time
encoders (the Rust rt-encode crate). Its options are basisu_pack's, cut down
to the ones it supports; they work the same way here. For every other format,
mipmaps, arrays and cubemaps use basisu_pack.

Examples:
  rt-pack albedo.png                     (writes albedo.ktx2, BC7)
  rt-pack -format BC7 -output_file albedo.dds albedo.png
  rt-pack -format ASTC_4x4 -astc_rt -output_file albedo.astc albedo.png
  rt-pack -format BC7 -linear -y_flip -ensure_divisible_by_4_replicate mask.png

Input: one image (.png .jpg .jpeg .jfif .tga .qoi .webp .bmp), picked by its
extension, at most 16384 x 16384.

Output format, -format <name> (any case; alias -dds_format; default BC7, with
a warning):
  BC7       the bc7f encoder.
  ASTC_4x4  the real-time ASTC 4x4 encoder (built on bc7f): needs -astc_rt.

Output file:
 -output_file <file> (alias -out_file): the file to write. Its extension
  (.ktx2 .dds .astc) picks the container; any other extension gets .ktx2
  data. Default: the input's name with the container's extension (.ktx2
  unless -container says otherwise), in the current directory.
 -output_path <dir> (alias -out_path): the directory for that default name
  (ignored with -output_file: put the directory in its path instead).
 -container <ktx2|dds|astc> (or -ktx2, -dds): the file type, when the
  extension doesn't say. Which formats each one holds:
    ktx2  BC7 and ASTC_4x4 (the default container)
    dds   BC7
    astc  ASTC_4x4
  (.ktx and .pvr are basisu_pack containers that rt-pack doesn't write.)
 -ktx2_no_zstandard: accepted; rt-pack always writes uncompressed .ktx2
  files (no Zstandard).
 The file is written only if everything succeeded (a temporary file, then
 renamed), and never over the input.

Color or data (pick one; later presets override earlier ones):
 -srgb (default): the image is color: photos, albedo, UI. -photo is the
  same (identical output).
 -linear: the image is data (roughness, masks, heights, AO).
 -normal_map (alias -texture): normal maps; the same as -linear here.
  What they change: the file's sRGB/UNORM label.
 -out_srgb / -out_linear: change only the sRGB/UNORM label stored in the
  file (the texels never change). By default the label follows -srgb/-linear.
  They have no effect on .astc files (the format has no sRGB field).

Image prep:
 -ensure_divisible_by_4_replicate: enlarge the image so its width and height
  are divisible by 4, by duplicating the right/bottom edge pixels (e.g. 61x37
  -> 64x40; the output is the bigger size). Some D3D10/11/12 devices require
  a BC texture's top mip level to be divisible by 4. Order: -y_flip, then the
  padding (on the right and at the end of the stored rows). Off by default.
  The old name -ensure_divisible_by_4 still works (an alias).
  basisu_pack's -ensure_divisible_by_4_resize (resample to a multiple of 4)
  is not supported by rt-pack (it has no resampler): use basisu_pack for it.
 -y_flip: flip the image upside down, for loaders/APIs that expect the
  bottom row first. .ktx2 files record it with the KTXorientation key \"ru\".
 -swizzle <xyzw>: rearrange or copy channels. The 4 letters, each r, g, b or
  a, say which input channel goes into output R, G, B and A. E.g. bgra swaps
  red and blue; rgbr copies red into alpha. (0 1 2 3 also mean r g b a.)
  Default rgba.
 -separate_rg_to_color_alpha: same as -swizzle rrrg: red goes to R, G and B,
  green goes to alpha (two-channel normal maps).
 -no_alpha: ignore the input's alpha: every pixel is treated as fully opaque
  (alpha 255), after the swizzle. A swizzle that fills alpha from another
  channel keeps it.
 -force_alpha: override -no_alpha, and treat the image as having alpha.

Encoder settings:
- BC7 (-format BC7): bc7f.
  -bc7f (default; alias -dds_bc7f): the fast encoder (the only one here).
   -bc7f_level <0-2> (alias -dds_bc7f_level): 0 = fastest, 1 = default,
   2 = slowest and best.
  -bc7_exact_opaque_alpha: every fully opaque 4x4 block decodes to alpha
   255 exactly (without it some pixels decode to 254), at a slight cost in
   RGB quality.
  -bc7f_flags <hex>: experts only: bc7f's exact flag bits (bc7f::
   cPackBC7Flag* in the source); overrides -bc7f_level.
- ASTC LDR 4x4 (-format ASTC_4x4):
  -astc_rt (required): the real-time ASTC 4x4 encoder (built on bc7f). It
   always encodes for the linear ASTC decode profile; an sRGB file keeps its
   sRGB label (a slight difference; a warning says so).
   .ktx2 output with alpha is marked RGBA in the DFD like basisu_pack's
   (channel id 3, non-standard: ktx validate rejects it).
   -astc_rt_bc7f_flags <hex>: experts only: its exact bc7f flag bits
   (implies -astc_rt).

Other:
 -quiet (alias -no_status_output): print only warnings and errors.
 -debug: print every setting the tool ended up using (and which option set
  it).
 -max_threads <n>: use at most n threads (default: all CPU threads).
 -no_multithreading (aliases -no_threading, -no_threads): use one thread.
 -help (or -h, -?): this text. -version: print the version and exit.

Not supported (basisu_pack options rt-pack rejects with an error): other
formats, more than one input, @listfiles and -multifile_*, -alpha_file,
-tex_type/-cubemap/-tex_array, -mipmap and -mip_*, -resample*, -renorm,
-ts/-tl, HDR options, -bc7e_scalar*, -bc1_quality, ASTC LDR encoder options
(-effort, -quality, -weights, -xuastc_*, -xs/-xp, ...), ETC/BC6H/ASTC HDR
options, -ktx/-container ktx/pvr, -ktx2_zstandard_level, -stats, -verbose,
-unpack_png. basisu's .basis/.ktx2 format and mode options (-etc1s, -uastc,
-q, ...) are rejected too: pick the format with -format.
";

#[cfg(test)]
mod tests {
    #[test]
    fn lines_fit_80_columns() {
        for l in super::HELP.lines() {
            assert!(l.chars().count() < 80, "{l}");
        }
    }
}
