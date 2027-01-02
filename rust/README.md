# xuastc-dec

This workspace holds an independent, safe-Rust decoder for **XUASTC LDR** `.ktx2` files produced by
[Basis Universal](https://github.com/BinomialLLC/basis_universal). It decodes to ASTC LDR blocks or to uncompressed
RGBA8 (deblocked per the file's deblocking ID), bit-exact with the C++ Basis Universal transcoder; and, next to it, a
clone of the C++ real-time BC7 / ASTC LDR 4x4 encode API (`rt-encode`), the texture file writers the tools share
(`tex-files`) and an encoding tool with `basisu_pack`'s options (`rt-pack`), described in
[Real-time encoding](#real-time-encoding-rt-encode-tex-files-and-rt-pack).

**Status: landed on basis_universal master, under test.** The whole pipeline decodes: the KTX2 container (incl. the
legacy v2.0 layout, DFD essentials, key/value data), every XUASTC LDR level syntax (0-5: legacy and striped full
arith, hybrid and full Zstd; primed or not; serial or stripe-threaded), ASTC physical blocks, and RGBA8 with the
deblocking filter (file default, forced on or off). It is cross-checked bit-exact against the C++ transcoder across
the full `astc_helpers` port (exhaustive / random enumerations and the 16,339,452-configuration ASTC enumeration),
the KTX2 parser, the range coder, the DCT, the deblocking filter, the Zstd wrapper, the level stream decoder (logical
blocks), and end-to-end internal KTX2 regression corpora (spanning every block size, profile, stripe layout, priming
mode, mip chain, sRGB/linear profile, DCT, and deblocking configuration, plus randomized encoder inputs), serial and
threaded. On corrupted or mutated input the two decoders are not required to agree (no spec covers invalid streams),
but neither may crash, hang or allocate without bound.

## At a glance

Rust 1.87+. Every entry below is detailed in the sections that follow.

| Input -> output | Crate | Function / type | CLI |
|---|---|---|---|
| XUASTC LDR `.ktx2` -> ASTC LDR blocks | `xuastc-dec` | `Decoder::decode_astc` | `xuastc-dec unpack` (`.astc`) |
| XUASTC LDR `.ktx2` -> RGBA8 (deblocked per the file, or forced on / off) | `xuastc-dec` | `Decoder::decode_rgba8`, `DecodeParams::with_deblocking` | `xuastc-dec unpack` (`.png`) |
| XUASTC LDR `.ktx2` -> BC7 | `xuastc-dec` | `Decoder::decode_bc7` (`DecodeParams::with_bc7_high_quality` / `with_bc7_exact_opaque_alpha`) | `xuastc-dec unpack` (`.dds`, `--dds-mip-chain`) |
| `.ktx2` metadata (no Zstd) | `xuastc-dec` | `Decoder::new`, `ktx2()`, `ktx2().image()`, `image_ids()` | |
| Stream diagnostics | `xuastc-dec` | `Decoder::inspect` | `xuastc-dec info` (`validate` does a full decode) |
| RGBA8 / RGB / gray(+alpha) raster -> BC7 or ASTC LDR 4x4 (real time) | `rt-encode` | `encode_image` with `Format::Bc7Rgba` / `Format::AstcLdr4x4Rgba` | `rt-pack` |
| 4x4 pixels or BC7 blocks -> ASTC LDR 4x4 blocks | `xuastc-dec` | `bc7f_astc::fast_pack_astc` / `fast_pack_astc_from_bc7` / `bc7_to_astc_4x4_blocks` | |
| 4x4 pixels -> BC7 blocks | `bc7f` | `bc7f::bc7f::fast_pack_bc7_auto_rgba` (and the other `fast_pack_bc7_*`) | |
| `.astc` / `.dds` / uncompressed `.ktx2` files | `tex-files` | `astc_file`, `dds`, `ktx2` | |

Transcode an XUASTC LDR file to BC7:

```rust
use xuastc_dec::{DecodeParams, Decoder};

let data = std::fs::read("in.ktx2")?;
let dec = Decoder::new(&data)?;
let bc7 = dec.decode_bc7(0, 0, 0, &DecodeParams::new())?;  // level 0, layer 0, face 0
// bc7.blocks: num_blocks_x * num_blocks_y 16-byte BC7 blocks, raster order
```

Encode an RGBA8 image to ASTC LDR 4x4 in real time:

```rust
use rt_encode::{Format, Params, encode_image, output_size_in_bytes};

let (w, h) = (64u32, 64u32);
let rgba: Vec<u8> = vec![255; (w * h * 4) as usize];  // tight rows
let mut astc = vec![0u8; output_size_in_bytes(Format::AstcLdr4x4Rgba, w, h, 0)?];
encode_image(&rgba, w, h, 4, 0, &mut astc, Format::AstcLdr4x4Rgba, &Params::default(), 0)?;
```

## Library

```rust
use xuastc_dec::{Deblocking, DecodeParams, Decoder};

let data = std::fs::read("in.ktx2")?;
let dec = Decoder::new(&data)?;                    // C++-parity KTX2 parse (oddities become ktx2().warnings())
let params = DecodeParams::new().with_threads(4);  // default: serial, file-default deblocking, default pixel budget
for (level, layer, face) in dec.image_ids() {
    let astc = dec.decode_astc(level, layer, face, &params)?;   // 16-byte blocks, the native ASTC passthrough
    let rgba = dec.decode_rgba8(level, layer, face, &params)?;  // deblocked per the file's DeblockFilterID
    let plain = dec.decode_rgba8(level, layer, face, &params.with_deblocking(Deblocking::ForceOff))?;
    // astc.blocks: 16-byte ASTC blocks; rgba.pixels / plain.pixels: width * height * 4 bytes
}
```

BC7: `dec.decode_bc7(level, layer, face, &params)` decodes the image to RGBA8, deblocks it when the policy says so (the
same `DecodeParams::deblocking` rule as `decode_rgba8`) and encodes every 4x4 block with the real-time BC7 encoder of the
`bc7f` crate (`Bc7Image::blocks`: `ceil(width / 4) x ceil(height / 4)` 16-byte BC7 blocks). The output is byte-identical
to the C++ transcoder's `cTFBC7_RGBA` with `cDecodeFlagXUASTCLDRDisableFastBC7Transcoding`: there is no direct ("latent")
ASTC -> BC7 transcode here, so for 4x4, 6x6, 8x6, 8x8 and 12x12 files decoded without deblocking it differs from the C++
default, which transcodes those blocks directly. `DecodeParams::bc7_high_quality` (the C++ `cDecodeFlagsHighQuality`: the
partially analytical bc7f mode) and `bc7_exact_opaque_alpha` (`cDecodeFlagsBC7ExactOpaqueAlpha`: opaque blocks always
decode with alpha 255) select the encoder flags; `threads` encodes in row bands (same output). When the stream header
says the level has no alpha, every block goes to bc7f's RGB encoder with A forced to 255 first (as the C++ does), so a
file that lies about having no alpha transcodes to opaque BC7 instead of tripping bc7f's Debug asserts; for an honest
no-alpha file A is already 255, so this changes nothing.

ASTC LDR 4x4 (library only; the decoder has no ASTC LDR 4x4 re-encode target): the block-level encoders are public in `xuastc_dec::bc7f_astc` (the C++
`bc7f::fast_pack_astc` family): `fast_pack_astc` (16 RGBA8 pixels -> one ASTC LDR 4x4 block, real-time encoding: solid
blocks become void extents, else via the `bc7f` encoder in its ASTC-compatible mode) and `fast_pack_astc_from_bc7`
(one BC7 block -> one ASTC LDR 4x4 block, mostly a direct "latent" transcode), plus `bc7_to_astc_4x4_blocks` over an
array of BC7 blocks.

`Decoder::new` accepts what the C++ `ktx2_transcoder` accepts (plus the Rust-only per-level image bounds check);
Khronos conformance problems the C++ tolerates are reported in `dec.ktx2().warnings()` and never reject a file (callers
wanting strict validation can inspect `dec.ktx2().warnings()`). `AstcImage::to_astc_file()` gives the `.astc` file
bytes (16-byte header + blocks) the CLI writes (`try_to_astc_file()`: the same bytes, `DecodeError::OutOfMemory` instead of
aborting when the buffer cannot be allocated; the CLI uses it).
The decode profile (sRGB or linear ASTC decode) comes from each level's stream header, like the C++ transcoder, not from
the DFD transfer function. `DecodeParams`: `deblocking` (`FileDefault`, `ForceOn` / `ForceOff` = the C++
`cDecodeFlagsForceDeblockFiltering` / `cDecodeFlagsNoDeblockFiltering`), `threads` (1 = serial, the default; N > 1 = up
to N threads for stripes, deblocking bands and BC7 encode bands; 0 = all CPUs; the output never depends on it), `max_pixels` (a budget
on width x height checked before anything is allocated; `None` = 16384 x 16384, the largest level the C++ accepts; it
bounds the output, while deblocking works on the padded block grid, so thin or small images can need several times
that, see the `DecodeParams::max_pixels` docs; 32-bit builds may return `OutOfMemory` on the largest images).

Errors: every error type (`DecodeError`, `ktx2::Ktx2Error`, `xuastc::XuastcError`, `xuastc::zstd::ZstdError`,
`xuastc::deblock::DeblockError`) keeps its detailed variants and messages and has a `kind()` returning one of a few
stable categories, `xuastc_dec::ErrorKind` (`#[non_exhaustive]`): `InvalidContainer` (not a valid KTX2 file),
`Unsupported` (a KTX2 file of another format), `CorruptData` (the XUASTC data is rejected), `LimitExceeded` (a caller
budget or a size bound of the format), `OutOfMemory`, `InvalidArgument` (caller error), `Internal` (a bug). The
library does no I/O; the CLI reports I/O errors itself (exit code 2).

Lower levels (ports that mirror the C++ and may change before 1.0): `xuastc_dec::ktx2` (container),
`xuastc_dec::xuastc::PreparedLevel` (one level stream: `PreparedLevel::new(data, expected_layout, max_blocks)`
validates it, incl. its Zstd sections, and returns its facts via `info()`; `decode_with_sinks(threads, sinks)` hands
the blocks to one sink per stripe, `decode_blocks(threads)` collects the logical blocks; the block budget
`DEFAULT_MAX_BLOCKS` = 2^24 is checked before any side stream is decompressed), `xuastc_dec::astc_helpers` (ASTC block
pack / unpack / decode; one function per C++ function, which `debug_assert!`s on caller parameter errors like the C++
Debug build and returns the error).

### Zstd

Hybrid and full-Zstd levels store some sections Zstd-compressed. To keep the entire workspace **pure safe Rust**
(`#![forbid(unsafe_code)]`, zero C/FFI build or link dependencies), `xuastc::zstd::zstd_decompress(src, max_output)`
wraps `ruzstd` (MIT, pinned `=0.9.1`, default features) with RFC 8878 §3.1.1 / §3.1.2 first-frame header validation
matching C++ `ZSTD_getFrameContentSize()` and `ZSTD_decompress()`:

* **First-frame header & declared-size parity (RFC 8878 §3.1.1 / §3.1.2):** `zstd_declared_size` parses frame 0's
  header before anything is decompressed. A standard Zstd frame (`0xFD2FB528`) must clear the reserved bit
  (`Frame_Header_Descriptor` bit 3) and carry an explicit `Frame_Content_Size` field (a first frame without a declared
  size — C++ `ZSTD_CONTENTSIZE_UNKNOWN` — is rejected). A skippable frame (`0x184D2A50..=0x184D2A5F`) must fit within
  `src` and declares `0` bytes (matching C++ `ZSTD_getFrameContentSize()`). Unknown magic or truncated headers are
  rejected.
* **Pre-decompression budget checks:** frame 0's declared size is checked against `max_output` before any decompression
  starts. The level decoder sets the cap from the XUASTC size limits (at most `num_blocks x 1024` bytes for full Zstd
  or `x 576` for hybrid, per level) and, like C++ `xuastc_ldr_check_side_content_sizes()`, sums all Zstd sections'
  frame-0 declared sizes against that budget before decompressing any section. Striped containers (syntaxes 3-5) also
  require each side stream to be consumed exactly.
* **Exact-length & checksum verification:** every frame in `src` (standard and skippable) is decoded through `ruzstd`'s
  `StreamingDecoder`, trailing junk is rejected, per-frame content checksums are verified when present via `ruzstd`'s
  public checksum getters, each frame with an explicit `Frame_Content_Size` (including explicit 4- or 8-byte `0`) must
  produce exactly its declared length, and the total output across all frames must equal frame 0's declared size.

Everything else about the Zstd format (blocks, windows, corrupt payloads) is left to `ruzstd`. On valid streams the
output equals C `libzstd`'s; on corrupt streams `ruzstd` may accept or reject differently from C `libzstd` (any
decompressed garbage is then rejected or decoded safely by the XUASTC decoder). Memory: a level's decompressed Zstd
side sections are held at once and bounded by the per-level limit above (matching the C++ transcoder), plus `ruzstd`'s
own window buffer (at most 128 MiB per frame by its default limit, matching `libzstd`'s default window limit).

### Tables

Tables the C++ ships as static data are embedded (e.g. `xuastc/astc_cfgs.bin`, from `basisu_astc_cfgs.inl`); tables
the C++ computes at start-up are computed on first use (`OnceLock`) with the same algorithm and CRC-tested, e.g. the
147 KB texel partition table (`astc_helpers::texel_partitions()`, C++ `precompute_texel_partitions`).

## Command line

```
xuastc-dec info FILE.ktx2
xuastc-dec validate FILE.ktx2 [--threads N] [--quiet]
xuastc-dec unpack FILE.ktx2 [--out-dir DIR] [--prefix] [--deblock default|on|off] [--threads N] [--quiet]   # default DIR: current directory
                  [--no-astc] [--no-dds] [--dds-mip-chain] [--high-quality]
```

`info` prints the container, DFD and key/value data and per image the level facts (syntax, stripes, priming);
`validate` decodes every image without writing anything; `unpack` (matching basisu's `-unpack` / `basisu_unpack`
terminology; `decode` is accepted as an alias) writes `L<level>_Y<layer>_F<face>.astc`, `.png`
(RGBA8, stored-deflate PNG writer, no dependencies) and `.dds` (BC7, from `decode_bc7`, one level each) per image;
with `--dds-mip-chain` the BC7 output is instead `.dds` files with every level: `Y<layer>_F<face>_mips.dds` per layer /
face, `Y<layer>_cube.dds` per cubemap layer and `array.dds` for arrays (cubemap arrays as cubes). All are laid out
exactly like `basisu -unpack`'s BC7 `.dds` files (DX10 header,
`DXGI_FORMAT_BC7_UNORM_SRGB` iff the DFD transfer function is sRGB, the true pixel width / height of the top level with
`ceil(w / 4) x ceil(h / 4)` blocks per level, also when that is not a multiple of 4: valid DDS and readable by basisu and
DirectXTex, but Direct3D 10/11 require a BC texture's top level to be a multiple of 4, so applications may have to pad
such textures). `--no-astc` / `--no-dds` skip the `.astc` / `.dds` files (the PNGs are always written; with `--no-dds`,
`--dds-mip-chain` and `--high-quality` have no effect and each prints a warning);
`--high-quality` = the C++ `cDecodeFlagsHighQuality` BC7 mode; `--prefix` starts each name with the input file's name
(`FILE_L0_Y0_F0.png`, ...) so several inputs can be unpacked into one directory without overwriting each other. `--threads` as in the library, but the CLI default is 0
(all CPUs). `--quiet` / `-q` (validate, unpack) drops the informational lines; warnings and errors are still printed.
`unpack` writes a valid file or no file: it first decodes every image and builds every output file in memory (so its
peak memory is the sum of all its outputs: fine for a test tool), and writes only if all of them succeeded; any decode
error (exit 1) writes nothing, not even the output directory. Each file is written atomically (a new `<name>.tmp-<pid>-<n>`
file in the same directory, flushed to disk, renamed onto its name; replacing an existing file works on every
platform; see `tex_files::outfile`), so no partial file ever appears under an output name and no temporary file is left
behind (unless the process is killed between the create and the rename). If a write fails after earlier files of
the run were written (e.g. a full disk), the error (exit 2) names the file and lists the complete files written before it.
Exit codes: 0 OK, 1 rejected / decode failed (any library error), 2 usage or I/O. A KTX2 file of another format
(`ErrorKind::Unsupported`) is named in the error with a pointer to `basisu_unpack`. The CLI uses only the library's
public API (`Decoder`, `DecodeParams`, `AstcImage::try_to_astc_file`, `DecodeError::kind`); its own code is argument
parsing, file I/O, the PNG writer and the messages.

## Real-time encoding: `rt-encode`, `tex-files` and `rt-pack`

Three more crates live in this workspace: a small encoder library, the container writers the
tools share, and a test / demo tool on top of both.

### `rt-encode` (library)

A straight clone of the C++ real-time raster encode API (`basisu_rt_encode_image()` / `rt_encode_params`,
`transcoder/basisu_transcoder.h`, `transcoder/basisu_rt_encode.inl`), limited for now to **BC7 RGBA** and **ASTC LDR
4x4 RGBA**: byte-exact with the C++ for every valid input, and the same caller errors, in the same order, for every
invalid one. It adds no encoder code: BC7 goes to the `bc7f` crate, ASTC LDR 4x4 to `xuastc_dec::bc7f_astc`.

```rust
use rt_encode::{Format, Params, encode_image, output_size_in_bytes};

let (w, h) = (6u32, 5u32);                              // a 6x5 RGB image, tight rows
let src: Vec<u8> = vec![128; (w * h * 3) as usize];
let mut dst = vec![0u8; output_size_in_bytes(Format::Bc7Rgba, w, h, 0)?];   // 2x2 blocks of 16 bytes
encode_image(&src, w, h, 3, 0, &mut dst, Format::Bc7Rgba, &Params::default(), 0)?;
```

`num_comps` 1-4 (gray, gray+alpha, RGB, RGBA; expanded to RGBA as the C++ does), any source row pitch (0 = tight), any
destination block-row pitch (0 = tight; only the output blocks are written), `Params::swizzle`, the bc7f flags of both
formats, `bc7_exact_opaque_alpha`, `set_high_quality()`, and `threads` (1 = serial, the default; N; 0 = all CPUs; the
output never depends on it: the C++ banding, with scoped threads). `padded_dimensions()` gives the multiple-of-4 size
of basisu's and rt-pack's `-ensure_divisible_by_4_replicate`: the blocks of the padded image equal those of the original (the edge fetch is clamped), so
only the stated size changes. Every caller error is an `Err` before anything is written (`rt_encode::Error`: one
variant per C++ caller-error class, checked in the C++ order: `ZeroSize`, `NumComps`, `Swizzle`, `Bc7fFlags`,
`AstcBc7fFlags`, `SrcPitch`, `SrcSizeOverflow`, `SrcTooSmall`, `DstPitch`, `DstBlocksOverflow`, `DstSizeOverflow`,
`DstTooSmall`; `Unsupported` exists for future formats). No initialization call is needed (the C++
`basisu_transcoder_init()` has no equivalent: the tables are built on first use). `#![forbid(unsafe_code)]`; it never
panics on any input. The rustdoc has the details.

### `tex-files` (library)

The GPU texture file writers shared by `xuastc-dec` and `rt-pack`, no dependencies:

* `tex_files::astc_file`: the `.astc` reader and writer (16-byte header, raw blocks; 2D, the 14 block sizes);
* `tex_files::dds`: BC7 `.dds` files in two header flavours: `dds_header` / `dds_file` are `basisu -unpack`'s (what
  `xuastc-dec unpack` writes; mip chains, arrays, cubemaps), `pack_dds_header` / `pack_dds_file` are `basisu_pack`'s
  for one 2D level (`LINEARSIZE` instead of `MIPMAPCOUNT`, caps `TEXTURE` only);
* `tex_files::ktx2`: an uncompressed `.ktx2` writer for one 2D level of BC7 or ASTC LDR 4x4 blocks, byte for byte what
  `basisu_pack -ktx2_no_zstandard` writes (`write_ktx2_from_packed()`: the vkFormat, the DFD of our C++
  `build_ktx2_dfd()`, including its non-standard RGBA mark (channel id 3) for ASTC with alpha, key/value
  data sorted by key with `KTXorientation` "ru" for a Y flipped image and `KTXwriter`,
  level data aligned to 16), except the `KTXwriter` value, which the caller passes;
* `tex_files::outfile`: atomic file output (`write_atomic`: a new `<name>.tmp-<pid>-<n>` file next to the
  destination, created with `create_new`, flushed with `sync_all`, renamed onto it; on any error the destination is
  untouched and only the temporary file this call created is removed). Devices (`NUL`, `/dev/null`) are written
  directly, a symbolic link is kept (the file is written next to its target), and a read-only or directory
  destination is an error up front. A kill between the create and the rename can leave a temporary file behind.
* The writers return `Result<_, tex_files::WriteError>` (why a file couldn't be built).

### `rt-pack` (command line, package `rt-pack-cli`)

```
rt-pack [options] image.(png|jpg|jpeg|jfif|tga|qoi|webp|bmp)
```

One image in, one texture file out, through `rt-encode`. Its options are **`basisu_pack`'s**, cut down to what the tool
supports, with `basisu_pack`'s names, aliases (any case, `--name` too), defaults, value ranges, messages, output naming
and exit codes (0 success, 1 failure); `rt-pack -help` lists them in `basisu_pack`'s words. For the same lossless input
and options, its `.dds` and `.astc` files are byte-identical to `basisu_pack`'s (ASTC with `-astc_rt`), and its `.ktx2`
files to `basisu_pack -ktx2_no_zstandard`'s except the `KTXwriter` value.

| Option | Meaning |
|---|---|
| `<file>`, `-file <file>` | the source image; exactly one (no arrays, cubemaps or `@listfile`s) |
| `-format BC7` \| `ASTC_4x4` (alias `-dds_format`, any case) | default BC7, with `basisu_pack`'s warning; ASTC_4x4 needs `-astc_rt` (rt-pack has only the real-time ASTC encoder) |
| `-output_file <f>` (`-out_file`), `-output_path <dir>` (`-out_path`) | as `basisu_pack`: the extension picks the container, any other extension gets KTX2 data (a warning); default name = the input's base name with the container's extension, in the current directory or `-output_path` (which must exist); never the input file |
| `-container ktx2\|dds\|astc`, `-ktx2`, `-dds` | default `.ktx2`. BC7 goes to `.ktx2` / `.dds`, ASTC_4x4 to `.ktx2` / `.astc`; other pairs, `.ktx` and `.pvr` are errors |
| `-ktx2_no_zstandard` | accepted: the `.ktx2` files are always uncompressed (`-ktx2_zstandard_level` is an error) |
| `-srgb` (default; `-photo`), `-linear`, `-normal_map` (`-texture`), `-out_srgb`, `-out_linear` | the file's sRGB / UNORM label (the blocks never change); ASTC with an sRGB label gets `basisu_pack`'s `-astc_rt` warning |
| `-y_flip` | flip vertically (`.ktx2`: `KTXorientation` "ru") |
| `-ensure_divisible_by_4_replicate` | the output has the size padded to multiples of 4 (edge pixels duplicated; after `-y_flip`). The name `basisu` / `basisu_pack` use; the old name `-ensure_divisible_by_4` still works here as an alias. `basisu_pack`'s `-ensure_divisible_by_4_resize` (resample to a multiple of 4) is not supported by rt-pack (it has no resampler; an unknown option here): use `basisu_pack` for it |
| `-swizzle <xyzw>`, `-separate_rg_to_color_alpha` | channel swizzle (`rgba` letters or `0123`) |
| `-no_alpha`, `-force_alpha` | alpha forced to 255 after the swizzle, unless the swizzle writes alpha from another channel or `-force_alpha` |
| `-bc7f` (`-dds_bc7f`), `-bc7f_level <0-2>` (`-dds_bc7f_level`; default 1), `-bc7f_flags <hex>`, `-bc7_exact_opaque_alpha` | the BC7 encoder settings |
| `-astc_rt`, `-astc_rt_bc7f_flags <hex>` (implies `-astc_rt`) | the real-time ASTC 4x4 encoder and its bc7f flags |
| `-max_threads <1-1024>`, `-no_multithreading` (`-no_threading`, `-no_threads`) | threads (default: all CPU threads) |
| `-quiet` (`-no_status_output`), `-debug`, `-help` (`-h`, `-?`), `-version` | as `basisu_pack` (`-debug` prints every setting and which option set it) |

Every other `basisu_pack` option is an error (most say "not supported by rt-pack"; a few newer ones —
`-ensure_divisible_by_4_resize`, `-mip_wrap`, `-resample_filter`, and `-resample_filter_scale` — report "Unrecognized
command line option"), and so are basisu's own format / mode options, as in
`basisu_pack`. Output: warnings go to stdout, also under `-quiet` (a deliberate difference: `basisu_pack`
hides some of them under `-quiet`); errors go to stderr with an `ERROR: ` prefix. "A valid file or no file": the image
is decoded and encoded in memory, then the file is written atomically (`tex_files::outfile`), so any error leaves no
output file.

Examples:

```
rt-pack albedo.png                                          # albedo.ktx2, BC7 sRGB, with the default-format warning
rt-pack -format BC7 -linear -output_file mask.dds mask.png
rt-pack -format ASTC_4x4 -astc_rt -output_file albedo.astc albedo.png
rt-pack -format BC7 -y_flip -ensure_divisible_by_4_replicate -output_path out photo.jpg
```

Images are loaded with the stock `image` crate loaders, as-is (pinned `=0.25.9`, its public `ImageReader` API only):
rt-pack never parses or inspects the input file's bytes itself. The format is chosen from the file
name's extension, like basisu (never by sniffing the contents); `image::Limits` cap the size at 16384 x 16384 (basisu's
limit) and the decoder's allocations at about 3 GiB; a panic inside the library is caught and reported as an error with
no output. Pixels come from `image`'s stock conversions (`into_luma8`, `into_luma_alpha8`, `into_rgb8`,
`into_rgba8`), keeping 1-4 channels (gray, gray+alpha, RGB, RGBA). No colour management. basisu decodes with [Wuffs](https://github.com/google/wuffs), so
**loader differences from basisu are expected** and not bugs: which files are accepted or rejected (truncated or
malformed files, TGA variants, valid files Wuffs rejects), and some pixels (lossy JPEG / WebP, 16-bit samples rounded
instead of truncated, PNG colour-key pixels, 16-bit BMP). They can also change the RGBA mark of an ASTC `.ktx2` file (a
16-bit alpha that rounds to 255 counts as opaque). basisu can't read BMP.

## Layout

| path | what |
|---|---|
| `xuastc-dec/` | library package `xuastc-dec` (crate `xuastc_dec`); `tests/` integration tests, `tests/data/` small test files |
| `xuastc-dec-cli/` | command line package `xuastc-dec-cli` (binary `xuastc-dec`) |
| `rt-encode/` | library package `rt-encode` (crate `rt_encode`): the real-time BC7 / ASTC LDR 4x4 encode API clone; `tests/` C++ golden vectors |
| `tex-files/` | library package `tex-files` (crate `tex_files`): `.astc`, `.dds` and `.ktx2` writers, atomic file output |
| `rt-pack-cli/` | command line package `rt-pack-cli` (binary `rt-pack`); `tests/` end-to-end tests |
| `bc7f/` | package `bc7f`: the real-time analytical BC7 encoder (C++ `bc7f`) and the BC7 decoder (C++ `bc7u`), standalone (`bc7f/README.md`) |

## Principles

* Safe Rust only: `#![forbid(unsafe_code)]` in every crate.
* Never panics on input: invalid data gives an error (debug assertions only for caller parameter errors and internal
  invariants).
* Minimal dependencies, never GPL/LGPL, no vendored (copied) third-party code: crates come from crates.io through
  `Cargo.toml` / `Cargo.lock` only. The libraries have one direct external dependency, `ruzstd` (MIT, pinned `=0.9.1`,
  default features; its only dependency is `twox-hash` 2.1.5, MIT), used by `xuastc-dec` only through its standard
  streaming decoder plus its public checksum getters (`rt-encode` reaches it through `xuastc-dec`, accepted for now: a
  future split may move `bc7f_astc` out). `bc7f` and `tex-files` have no dependencies. The one other direct external
  dependency is `image` (pinned `=0.25.9`, six decoders), used only by the `rt-pack` tool to read its input image; it
  brings 20 more crates (one of them, `autocfg`, a build dependency). The full list is in
  [Third-party crates and their licenses](#third-party-crates-and-their-licenses).
* The C++ transcoder is the authority; this crate ports it (spec / code divergences are reported against the spec).

## Building and testing

Requires Rust 1.87 or newer (edition 2024; MSRV checked with `cargo +1.87 test --locked`).

```
cargo build --release --locked
cargo test --locked                       # unit + integration tests (also --release, and --target i686-... for 32-bit)
cargo clippy --locked --all-targets -- -D warnings
cargo clippy --locked --all-targets --features xuastc-dec/xcheck-internals -- -D warnings
cargo fmt --all --check
RUSTDOCFLAGS="-D warnings" cargo doc --locked --no-deps -p xuastc-dec -p bc7f -p rt-encode -p tex-files
```

### Putting the CLIs into `bin`

Like the C++ tools, the CLIs (`xuastc-dec`, `rt-pack`) belong in the repository's `bin` directory. The simplest way
is the build script in `rust`, which builds both in Release (`--locked`) and copies them into `../bin`:

* Windows (cmd or PowerShell): `build.bat`
* Linux / macOS / WSL: `./build.sh` (it refuses to run from Git Bash / MSYS / Cygwin on Windows, see below)

They take no arguments (for other targets or profiles, run cargo yourself) and follow `CARGO_TARGET_DIR` if it is set. They also set
`XUASTC_DEC_BUILD_DATE` (today, UTC), which `xuastc-dec --help` shows as "Built YYYY-MM-DD (UTC)"; a plain `cargo build`
shows no date.

To do it by hand (`rt-pack` the same way, with `-p rt-pack-cli` and `rt-pack.exe` / `rt-pack`), build it, then copy it
with the platform's own shell (from `rust`):

Windows (cmd or PowerShell):

```
cargo build --release --locked -p xuastc-dec-cli
copy target\release\xuastc-dec.exe ..\bin\
```

Linux / macOS / WSL:

```
cargo build --release --locked -p xuastc-dec-cli
cp target/release/xuastc-dec ../bin/
```

Do not copy the Linux binary from Git Bash (MSYS) on Windows: there, a path like `../bin/xuastc-dec` silently refers to
`../bin/xuastc-dec.exe` when that file exists, so the Windows binary gets overwritten. Use WSL (or a Linux shell) for the
Linux copy. Quick check: `bin\xuastc-dec.exe` starts with the bytes `MZ`, `bin/xuastc-dec` with `\x7fELF`.

The feature `xcheck-internals` (off by default, not part of the decoding API) exposes test support for the
cross-check harness only. To keep build output out of the source tree, set `CARGO_TARGET_DIR` (for example to a
scratch directory). Use separate target directories for Windows and WSL/Linux builds of the same tree.

## Third-party crates and their licenses

Every external crate in `Cargo.lock` that the workspace builds with, including transitive and build dependencies
(derived from `cargo metadata` / `cargo tree --target all -e all` on `Cargo.lock`). All come from crates.io; none is
vendored. None is GPL or LGPL, and none may be. Any dependency change updates this table in the same commit. Where a
crate offers a choice of licenses, the list is the crate's own.

| Crate | Version | License | Pulled in by | Used for |
|---|---|---|---|---|
| `ruzstd` | 0.9.1 (pinned `=0.9.1`) | MIT | `xuastc-dec` | Zstandard decoding of supercompressed KTX2 levels |
| `twox-hash` | 2.1.5 | MIT | `ruzstd` | Zstd frame checksums (XXH64) |
| `image` | 0.25.9 (pinned `=0.25.9`; features `png jpeg webp tga bmp qoi`) | MIT OR Apache-2.0 | `rt-pack-cli` | reading rt-pack's input image (stock loaders); writing the test images |
| `png` | 0.18.1 | MIT OR Apache-2.0 | `image` | PNG decoding |
| `fdeflate` | 0.3.7 | MIT OR Apache-2.0 | `png` | fast zlib (deflate) decompression of PNG data |
| `flate2` | 1.1.11 | MIT OR Apache-2.0 | `png` | deflate (the `miniz_oxide` back end) |
| `miniz_oxide` | 0.8.9 | MIT OR Zlib OR Apache-2.0 | `png` | deflate decompression |
| `miniz_oxide` | 0.9.1 | MIT OR Zlib OR Apache-2.0 | `flate2` | deflate (`flate2`'s back end) |
| `adler2` | 2.0.1 | 0BSD OR MIT OR Apache-2.0 | `miniz_oxide` | Adler-32 checksums (zlib) |
| `simd-adler32` | 0.3.10 | MIT | `fdeflate`, `miniz_oxide` | Adler-32 checksums (zlib) |
| `crc32fast` | 1.5.5 | MIT OR Apache-2.0 | `png`, `flate2` | CRC-32 (PNG chunk checksums) |
| `cfg-if` | 1.0.5 | MIT OR Apache-2.0 | `crc32fast` | compile-time configuration macro |
| `bitflags` | 2.13.2 | MIT OR Apache-2.0 | `png` | flag types |
| `zune-jpeg` | 0.5.15 | MIT OR Apache-2.0 OR Zlib | `image` | JPEG decoding |
| `zune-core` | 0.5.3 | MIT OR Apache-2.0 OR Zlib | `image`, `zune-jpeg` | shared types of the zune decoders |
| `image-webp` | 0.2.4 | MIT OR Apache-2.0 | `image` | WebP decoding (lossy and lossless) |
| `quick-error` | 2.0.1 | MIT/Apache-2.0 | `image-webp` | error type macro |
| `byteorder-lite` | 0.1.0 | Unlicense OR MIT | `image`, `image-webp` | little/big-endian reads |
| `qoi` | 0.4.1 | MIT/Apache-2.0 | `image` | QOI decoding |
| `bytemuck` | 1.25.2 | Zlib OR Apache-2.0 OR MIT | `image`, `qoi` | safe casts between plain data types |
| `num-traits` | 0.2.19 | MIT OR Apache-2.0 | `image`, `moxcms` | numeric traits |
| `autocfg` | 1.5.1 | Apache-2.0 OR MIT | `num-traits` (build dependency) | compiler feature detection in `num-traits`' build script |
| `moxcms` | 0.7.11 | BSD-3-Clause OR Apache-2.0 | `image` | colour management: linked by `image`, never called (rt-pack does no colour management, like basisu) |
| `pxfm` | 0.1.30 | BSD-3-Clause OR Apache-2.0 | `moxcms` | math functions for `moxcms` |

`Cargo.lock` also lists `zlib-rs` 0.6.8 (Zlib), an optional back end of `flate2` whose feature is off: it is never built.

The workspace's own crates (`bc7f`, `xuastc-dec`, `xuastc-dec-cli`, `rt-encode`, `tex-files`, `rt-pack-cli`) are
Apache-2.0. The libraries `bc7f`, `xuastc-dec`, `rt-encode` and `tex-files` have no external build or dev dependencies;
`autocfg` (above) is the one external build dependency, and it reaches only `rt-pack` (through `image`). The tests
of `rt-pack-cli` use `image` (a normal dependency of the tool) to make their test images.

## License

Copyright (C) 2019-2026 Binomial LLC. All Rights Reserved.

Licensed under the Apache License, Version 2.0, the same as Basis Universal (see `LICENSE`, or
http://www.apache.org/licenses/LICENSE-2.0). Every source file carries the same copyright and license header as the
C++ code.
