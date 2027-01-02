# xuastc-dec test data

Small XUASTC LDR `.ktx2` files for `tests/xuastc_level.rs`, one per level syntax, made with `basisu` (basis_universal
`bin/basisu.exe`, 2026-11-13) from `test_files/bicycle_alpha.qoi` (328x340, alpha; ArtsyBee, Pixabay #1181493,
https://pixabay.com/illustrations/bicycle-person-man-transport-1181493/, published 2016-02-07, pre-Jan 9, 2019 Pixabay
CC0-1.0):

| file | syntax | command |
|---|---|---|
| `l_arith_12x12_alpha_legacy.ktx2` | 0 legacy full arith | `-ldr_12x12i -xuastc_arith -xuastc_no_stripes -xuastc_no_model_priming` |
| `l_hybrid_12x12_alpha_legacy.ktx2` | 1 legacy hybrid | same with `-xuastc_hybrid` |
| `l_zstd_12x12_alpha_legacy.ktx2` | 2 legacy full Zstd | same with `-xuastc_zstd` |
| `s_arith_6x5_q50_stripes.ktx2` | 3 striped arith (5 stripes, primed) | `-ldr_6x5i -xuastc_arith -quality 50 -xuastc_force_stripes 5` |
| `s_hybrid_6x5_q50_stripes.ktx2` | 4 striped hybrid | same with `-xuastc_hybrid` |
| `s_zstd_6x5_q50_stripes.ktx2` | 5 striped full Zstd | same with `-xuastc_zstd` |
| `c_arith_8x8_mips_primed.ktx2` | 3 compact 1-stripe primed, mipmapped | `-ldr_8x8i -xuastc_arith -xuastc_no_stripes -quality 80 -mipmap` |
| `c_hybrid_8x8_primed.ktx2` | 4 compact 1-stripe primed | `-ldr_8x8i -xuastc_hybrid -xuastc_no_stripes -quality 80` |

`noalpha_lie_4x4_61x37.ktx2` and `noalpha_lie_6x6_96x64.ktx2` (for `tests/decoder.rs::bc7_noalpha_lie_is_opaque_without_asserts`)
are CRAFTED files that lie about having no alpha: RGBA noise PNGs (every texel random, alpha too, so no solid blocks; Python
`random.Random(seed)`, seeds 1 and 3, 61x37 and 96x64) encoded with `basisu -xuastc_ldr_4x4` / `-xuastc_ldr_6x6 -xuastc_zstd
-xuastc_no_stripes -linear` (syntax 2, basis_universal fb233800 + the noalpha fix, 2026-11-14), then the level header's has_alpha
bit (raw_bits bit 42, right after the 16-bit height) cleared and the DFD sample's channel id changed from 3 (RGBA) to 0 (RGB),
as an opaque encode writes it. No checksums to fix; the files are well formed apart from the lie, and their blocks still decode
alpha < 255. The C++ transcoder's BC7 output of them is byte-identical to `decode_bc7`'s across every decode-flag
combination.

The table's files: their decoded logical blocks are cross-checked against the C++ decoder; the golden hashes in the
test were taken after that verification. They also serve as seed inputs for whole-file fuzzing of `Decoder` (including
mutations inside the Zstd sections).

`zstd/`: Zstd frames for the `xuastc::zstd` unit tests, made offline with Python 3.14's `compression.zstd` (C zstd):
`sample.bin` (3002 bytes of word-like text) compressed at level 19 without (`sample.zst`) and with a content checksum
(`sample_checksum.zst`, `CompressionParameter.checksum_flag`). The tests cover OUR use of Zstd (round trips, skippable
frames, checksum compare, the output cap, truncated / garbage input -> error, random mutations -> no panic and never more
output than the cap), not the Zstd library itself.

`zstd/study/`: the 14 streams of the C++ Zstd study (made by `zstd/study/make_streams.py`, a copy of the study script, with
Python 3.14's `compression.zstd`), which pinned the C++ `zstd_decompress()` behaviour behind the declared-0 fix
(basis_universal 92bc7ee8). `std_*` and `cat_*` are real libzstd frames (with / without a declared content size, empty,
and concatenations of them); `EDITED_*` are hand-made TEST DATA, not produced by any encoder (a frame that declares 0
bytes but holds 16 raw bytes or an RLE block of 5000, a declared-0 frame followed by garbage, skippable frames). The
payload of every data frame is the same 1000 bytes, `((i * 7) ^ (i >> 3)) & 0xFF`. `zstd_tests.rs::cpp_study_streams`
lists the C++ verdict next to ours for each.
