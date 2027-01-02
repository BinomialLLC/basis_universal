// decoder.rs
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

//! Integration tests of the image decoder (`xuastc_dec::Decoder`): ASTC and RGBA8 (deblocking on / off / file default)
//! on the small files of `tests/data` and the tracked `test_files` (two legacy + four synthetic coverage-gap fixtures), serial and threaded; the block budget and
//! expected-layout checks on tiny hostile level streams.
//!
//! The golden hashes are FNV-1a 64 over every image (KTX2 image order) of the C++ transcoder's output:
//! the `.astc` blocks, the `_db.png` pixels (`cDecodeFlagsForceDeblockFiltering`), and the `_nodb.png` pixels
//! (`cDecodeFlagsNoDeblockFiltering`). The Rust output was compared with those files byte for byte when the hashes
//! were taken.

use xuastc_dec::xuastc::{DecodedLevel, ExpectedLayout, LevelInfo, PreparedLevel, XuastcError};
use xuastc_dec::{Deblocking, DecodeError, DecodeParams, Decoder};

/// Validates a level stream (no budget given: the default) and returns its facts.
fn inspect(d: &[u8], expect: Option<&ExpectedLayout>) -> Result<LevelInfo, XuastcError> {
    PreparedLevel::new(d, expect, None).map(|p| *p.info())
}

/// Validates and decodes a level stream to logical blocks on up to `threads` threads.
fn decode(
    d: &[u8],
    expect: Option<&ExpectedLayout>,
    max_blocks: Option<u64>,
    threads: u32,
) -> Result<DecodedLevel, XuastcError> {
    PreparedLevel::new(d, expect, max_blocks)?.decode_blocks(threads)
}

fn data_path(name: &str) -> std::path::PathBuf {
    let base = std::path::Path::new(env!("CARGO_MANIFEST_DIR"));
    if name.starts_with("lake_xuastc_") || name.starts_with("xuastc_gap") {
        base.join("../../test_files").join(name)
    } else {
        base.join("tests/data").join(name)
    }
}

/// (file, images, astc hash, db hash, nodb hash, what the file-default decode equals)
#[rustfmt::skip]
const FILES: [(&str, u32, u64, u64, u64, &str); 14] = [
    ("lake_xuastc_arith.ktx2", 1, 0x8D01_0FF9_01C3_C9C8, 0x218F_D8A2_FD9A_F2CC, 0x0965_5BB6_37AC_D104, "nodb"),
    ("lake_xuastc_zstd.ktx2", 1, 0x788C_4BBB_617E_FD9A, 0x706D_AAC7_EEA7_5079, 0x2F67_BCAA_CDF3_B5AC, "nodb"),
    ("xuastc_gap1_halving_s0.ktx2", 1, 0xDEEE_9DF1_C2DA_0028, 0x2283_0488_DA07_AC99, 0xD683_BC01_2A04_05BB, "nodb"),
    ("xuastc_gap2_endpoints_all64_s0.ktx2", 1, 0x3A0D_00F7_6684_2945, 0x338E_2980_E4C6_AE29, 0x5AFB_BB93_1DAB_E5E5, "nodb"),
    ("xuastc_gap3_idct_order_q45_s0.ktx2", 1, 0x54CF_3B44_E736_BF08, 0xC94A_443D_15D4_645A, 0x706D_BA27_A3B5_CE63, "nodb"),
    ("xuastc_gap4_dct_mag256_q100_s2.ktx2", 1, 0xAC67_A97A_29F2_09E0, 0xE1FF_EB22_7AA0_8BF2, 0x7E58_DBE1_B1EB_91B2, "nodb"),
    ("c_arith_8x8_mips_primed.ktx2", 9, 0x355F_6A39_D6B8_C4A1, 0xE9A8_C147_E689_6640, 0xCD4F_050A_68B3_A506, "nodb"),
    ("c_hybrid_8x8_primed.ktx2", 1, 0x87C7_5168_E2EE_4AAC, 0x6932_3203_D2F9_4956, 0x318E_D806_D99D_C31C, "nodb"),
    ("l_arith_12x12_alpha_legacy.ktx2", 1, 0x9689_6C70_B9BC_E3C0, 0x79BF_5511_3BC8_1C0D, 0x6AE4_6F21_8AF5_C944, "db"),
    ("l_hybrid_12x12_alpha_legacy.ktx2", 1, 0x9689_6C70_B9BC_E3C0, 0x79BF_5511_3BC8_1C0D, 0x6AE4_6F21_8AF5_C944, "db"),
    ("l_zstd_12x12_alpha_legacy.ktx2", 1, 0x9689_6C70_B9BC_E3C0, 0x79BF_5511_3BC8_1C0D, 0x6AE4_6F21_8AF5_C944, "db"),
    ("s_arith_6x5_q50_stripes.ktx2", 1, 0x6562_FC8F_3C41_882E, 0x4721_2A77_0C53_50DB, 0xCCC1_4E9F_4A8A_0D0F, "nodb"),
    ("s_hybrid_6x5_q50_stripes.ktx2", 1, 0xCD47_10E8_CB71_F0BE, 0x7890_492A_13A2_C833, 0x1DB3_90C5_AB50_CDD9, "nodb"),
    ("s_zstd_6x5_q50_stripes.ktx2", 1, 0xCD47_10E8_CB71_F0BE, 0x7890_492A_13A2_C833, 0x1DB3_90C5_AB50_CDD9, "nodb"),
];

const FNV_BASIS: u64 = 0xCBF2_9CE4_8422_2325;

fn fnv(mut h: u64, b: &[u8]) -> u64 {
    for &x in b {
        h = (h ^ u64::from(x)).wrapping_mul(0x0000_0100_0000_01B3);
    }
    h
}

#[test]
fn golden_astc_and_rgba8_serial_and_threaded() {
    for (name, n_img, h_astc, h_db, h_nodb, def_is) in FILES {
        let data = std::fs::read(data_path(name)).unwrap();
        let dec = Decoder::new(&data).unwrap();
        assert_eq!(dec.image_ids().count(), n_img as usize, "{name}");
        assert_eq!(dec.will_deblock(Deblocking::FileDefault), def_is == "db", "{name}");
        assert!(dec.will_deblock(Deblocking::ForceOn) && !dec.will_deblock(Deblocking::ForceOff), "{name}");
        for threads in [1, 4] {
            let (mut ha, mut hd, mut hn) = (FNV_BASIS, FNV_BASIS, FNV_BASIS);
            let p = |deblocking| DecodeParams::new().with_deblocking(deblocking).with_threads(threads);
            for (l, y, f) in dec.image_ids() {
                let a = dec.decode_astc(l, y, f, &p(Deblocking::FileDefault)).unwrap();
                assert_eq!(a.blocks.len(), 16 * (a.num_blocks_x * a.num_blocks_y) as usize);
                ha = fnv(ha, &a.blocks);
                let db = dec.decode_rgba8(l, y, f, &p(Deblocking::ForceOn)).unwrap();
                let nodb = dec.decode_rgba8(l, y, f, &p(Deblocking::ForceOff)).unwrap();
                let def = dec.decode_rgba8(l, y, f, &p(Deblocking::FileDefault)).unwrap();
                assert!(db.deblocked && !nodb.deblocked, "{name}");
                assert_eq!(db.pixels.len(), (db.width * db.height * 4) as usize);
                assert_eq!(&def.pixels, if def_is == "db" { &db.pixels } else { &nodb.pixels }, "{name}");
                hd = fnv(hd, &db.pixels);
                hn = fnv(hn, &nodb.pixels);
            }
            assert_eq!(ha, h_astc, "{name} astc threads {threads}: {ha:#018X}");
            assert_eq!(hd, h_db, "{name} db threads {threads}: {hd:#018X}");
            assert_eq!(hn, h_nodb, "{name} nodb threads {threads}: {hn:#018X}");
        }
    }
}

#[test]
fn inspect_and_pixel_budget() {
    let data = std::fs::read(data_path("s_arith_6x5_q50_stripes.ktx2")).unwrap();
    let dec = Decoder::new(&data).unwrap();
    let info = dec.inspect(0, 0, 0).unwrap();
    assert_eq!((info.syntax, info.num_stripes), (3, 5));
    // 328x340 (the budget is on image pixels, not the 330x340 padded grid of 6x5 blocks).
    let p = DecodeParams::new().with_max_pixels(Some(328 * 340 - 1));
    assert_eq!(
        dec.decode_rgba8(0, 0, 0, &p).unwrap_err(),
        DecodeError::TooLarge { pixels: 328 * 340, max_pixels: 328 * 340 - 1 }
    );
    let p = DecodeParams::new().with_max_pixels(Some(328 * 340));
    assert!(dec.decode_astc(0, 0, 0, &p).is_ok());
}

/// A legacy full Zstd level (syntax 2) whose header claims `dim` x `dim` 4x4 blocks: a valid `raw_bits` header and an
/// empty Zstd frame as side 0, 102 bytes in all (the reviewer's denial-of-service probe). `side0` replaces the Zstd frame.
fn hostile_full_zstd(dim: u32, side0: &[u8]) -> Vec<u8> {
    // marker 1 (5 bits), block size index 0 (4x4, 4 bits), sRGB 0, width, height (16 bits each), alpha 0, DCT 0.
    let fields: [(u64, u32); 7] = [(1, 5), (0, 4), (0, 1), (u64::from(dim), 16), (u64::from(dim), 16), (0, 1), (0, 1)];
    let (mut acc, mut n) = (0u64, 0u32);
    for (v, b) in fields {
        acc |= v << n;
        n += b;
    }
    let mut raw = acc.to_le_bytes()[..6].to_vec();
    raw.push(0xAF);
    let mut d = vec![2u8];
    d.extend_from_slice(&u32::try_from(raw.len()).unwrap().to_le_bytes());
    let mut lens = [0u32; 19];
    lens[0] = u32::try_from(side0.len()).unwrap();
    for l in lens {
        d.extend_from_slice(&l.to_le_bytes());
    }
    d.resize(85, 0);
    d.extend_from_slice(&raw);
    d.extend_from_slice(side0);
    d
}

const EMPTY_ZSTD_FRAME: [u8; 10] = [0x28, 0xB5, 0x2F, 0xFD, 0x20, 0x01, 0x0B, 0x00, 0x00, 0x03];

#[test]
fn hostile_header_is_rejected_quickly_with_bounded_memory() {
    // M1: 65535 x 65535 texels = 16384^2 = 2^28 4x4 blocks: over the default budget, rejected before any side stream or output.
    let d = hostile_full_zstd(65535, &EMPTY_ZSTD_FRAME);
    assert_eq!(d.len(), 102);
    let e = decode(&d, None, None, 1).unwrap_err();
    assert!(matches!(e, XuastcError::TooManyBlocks { blocks: 268_435_456, .. }), "{e:?}");
    assert_eq!(e.kind(), xuastc_dec::ErrorKind::LimitExceeded);
    assert!(matches!(inspect(&d, None), Err(XuastcError::TooManyBlocks { .. })));
    // 8192 x 8192 (2^22 blocks) is within the default budget: the output grows with the decoded blocks, so the bad
    // stream fails after at most a row of output (it used to reserve and zero-fill ~460 MB first).
    let d = hostile_full_zstd(8192, &EMPTY_ZSTD_FRAME);
    let t = std::time::Instant::now();
    let e = decode(&d, None, None, 1).unwrap_err();
    assert!(!matches!(e, XuastcError::OutOfMemory | XuastcError::TooManyBlocks { .. }), "{e:?}");
    assert!(t.elapsed() < std::time::Duration::from_secs(10));
    // An explicit small budget rejects it before anything else.
    assert!(matches!(
        decode(&d, None, Some(1000), 1),
        Err(XuastcError::TooManyBlocks { blocks: 4_194_304, max_blocks: 1000 })
    ));
}

#[test]
fn expected_layout_checked_before_side_streams() {
    // M2: a corrupt Zstd side: without an expected layout the side stream error is reported; with a mismatching one
    // the layout error comes first (no decompression attempted).
    let d = hostile_full_zstd(64, &[0x28, 0xB5, 0x2F, 0xFD, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF]);
    let e = inspect(&d, None).unwrap_err();
    assert!(matches!(e, XuastcError::Zstd { .. }), "{e:?}");
    let expect = ExpectedLayout { block_width: 4, block_height: 4, num_blocks_x: 15, num_blocks_y: 16 };
    let e = inspect(&d, Some(&expect)).unwrap_err();
    assert!(matches!(e, XuastcError::Ktx2Mismatch { .. }), "{e:?}");
    let e = decode(&d, Some(&expect), None, 1).unwrap_err();
    assert!(matches!(e, XuastcError::Ktx2Mismatch { .. }), "{e:?}");
}

#[test]
fn caller_index_error_is_not_a_container_error() {
    let data = std::fs::read(data_path("c_hybrid_8x8_primed.ktx2")).unwrap();
    let dec = Decoder::new(&data).unwrap();
    // Debug builds debug_assert! on caller errors; release builds return the error.
    if !cfg!(debug_assertions) {
        let e = dec.decode_rgba8(1, 0, 0, &DecodeParams::new()).unwrap_err();
        assert_eq!(e, DecodeError::IndexOutOfRange { level: 1, layer: 0, face: 0 });
    }
    let e = Decoder::new(b"not a ktx2 file at all, but long enough to be checked as one: 0123456789012345678901234567")
        .unwrap_err();
    assert!(matches!(e, DecodeError::Ktx2(_)), "{e:?}");
}

#[test]
fn level_api_threads() {
    let data = std::fs::read(data_path("s_zstd_6x5_q50_stripes.ktx2")).unwrap();
    let k = xuastc_dec::ktx2::Ktx2::parse(&data).unwrap();
    let img = k.image(0, 0, 0).unwrap();
    let serial = decode(img.data, None, None, 1).unwrap();
    assert_eq!(serial.meta.len(), serial.blocks.len());
    for threads in [0, 2, 3, 16, 100] {
        let p = decode(img.data, None, None, threads).unwrap();
        assert_eq!(p.meta, serial.meta, "threads {threads}");
        assert_eq!(p.blocks, serial.blocks, "threads {threads}");
    }
}

/// A Zstd side section whose frame header declares more than the level's budget (64 x 64 texels = 256 4x4 blocks x
/// 1024 bytes = 262,144) is rejected from its header, before anything is decompressed (C++:
/// `xuastc_ldr_check_side_content_sizes`); the frame itself holds a single byte.
#[test]
fn declared_zstd_size_checked_before_decompressing() {
    // FHD 0x80 (4-byte content size, window descriptor follows), window 1 KiB, declares 1 MiB; one RLE block of 1 byte.
    let mut side = vec![0x28, 0xB5, 0x2F, 0xFD, 0x80, 0x00];
    side.extend_from_slice(&(1u32 << 20).to_le_bytes());
    side.extend_from_slice(&[0x0B, 0x00, 0x00, 0x03]);
    let d = hostile_full_zstd(64, &side);
    let e = inspect(&d, None).unwrap_err();
    assert_eq!(
        e,
        XuastcError::Zstd {
            side: 0,
            err: xuastc_dec::xuastc::zstd::ZstdError::DeclaredSizeTooLarge { declared: 1 << 20, room: 262_144 }
        }
    );
    assert_eq!(e.kind(), xuastc_dec::ErrorKind::LimitExceeded);
    // The same frame declaring exactly its 1 byte is fine as far as Zstd goes (the level then fails elsewhere).
    side[6..10].copy_from_slice(&1u32.to_le_bytes());
    let e = inspect(&hostile_full_zstd(64, &side), None);
    assert!(!matches!(e, Err(XuastcError::Zstd { .. })), "{e:?}");
}

/// Error categories through the facade: a non-KTX2 file, another format, a corrupt stream, a budget.
#[test]
fn error_kinds() {
    use xuastc_dec::ErrorKind;
    let e = Decoder::new(b"not a ktx2 file at all, but long enough to be checked as one: 0123456789012345678901234567")
        .unwrap_err();
    assert_eq!(e.kind(), ErrorKind::InvalidContainer);
    let mut k = std::fs::read(data_path("c_hybrid_8x8_primed.ktx2")).unwrap();
    let dfd = usize::try_from(u32::from_le_bytes(k[48..52].try_into().unwrap())).unwrap();
    k[dfd + 12] = 163; // DFD colour model: ETC1S
    assert_eq!(Decoder::new(&k).unwrap_err().kind(), ErrorKind::Unsupported);
    let data = std::fs::read(data_path("c_hybrid_8x8_primed.ktx2")).unwrap();
    let dec = Decoder::new(&data).unwrap();
    let p = DecodeParams::new().with_max_pixels(Some(10));
    assert_eq!(dec.decode_rgba8(0, 0, 0, &p).unwrap_err().kind(), ErrorKind::LimitExceeded);
    // a corrupted level stream (syntax byte 6)
    let img = dec.ktx2().image(0, 0, 0).unwrap();
    let mut bad = data.clone();
    bad[usize::try_from(img.file_offset).unwrap()] = 6;
    let e = Decoder::new(&bad).unwrap().decode_astc(0, 0, 0, &DecodeParams::new()).unwrap_err();
    assert_eq!(e.kind(), ErrorKind::CorruptData, "{e}");
    assert_eq!(ErrorKind::CorruptData.to_string(), "corrupt data");
}

/// (file, FNV-1a 64 of the C++ transcoder's `cTFBC7_RGBA` blocks of every image x the 12 decode-flag combinations, with
/// `cDecodeFlagXUASTCLDRDisableFastBC7Transcoding`).
/// Combination c: deblocking `c % 3` (file default / forced on / off), high quality `(c / 3) & 1`, exact opaque alpha
/// `c / 6`; hashed image-major (the `image_ids` order), then by c.
const BC7_FILES: [(&str, u64); 10] = [
    ("lake_xuastc_arith.ktx2", 0x908E_5F2B_8045_A103),
    ("lake_xuastc_zstd.ktx2", 0x52E1_F3C6_BC66_25CB),
    ("c_arith_8x8_mips_primed.ktx2", 0xC843_3552_1B93_4E51),
    ("c_hybrid_8x8_primed.ktx2", 0x5C02_9D94_5649_3DCD),
    ("l_arith_12x12_alpha_legacy.ktx2", 0x71CE_C872_752E_665F),
    ("l_hybrid_12x12_alpha_legacy.ktx2", 0x71CE_C872_752E_665F),
    ("l_zstd_12x12_alpha_legacy.ktx2", 0x71CE_C872_752E_665F),
    ("s_arith_6x5_q50_stripes.ktx2", 0xE9CE_9B16_B1B3_53A9),
    ("s_hybrid_6x5_q50_stripes.ktx2", 0xFBA1_B7CC_4A81_A599),
    ("s_zstd_6x5_q50_stripes.ktx2", 0xFBA1_B7CC_4A81_A599),
];

#[test]
fn golden_bc7_serial_and_threaded() {
    for (name, golden) in BC7_FILES {
        let data = std::fs::read(data_path(name)).unwrap();
        let dec = Decoder::new(&data).unwrap();
        for threads in [1, 3] {
            let mut h = FNV_BASIS;
            for (l, y, f) in dec.image_ids() {
                for c in 0..12u32 {
                    let deblocking = match c % 3 {
                        0 => Deblocking::FileDefault,
                        1 => Deblocking::ForceOn,
                        _ => Deblocking::ForceOff,
                    };
                    let p = DecodeParams::new()
                        .with_deblocking(deblocking)
                        .with_threads(threads)
                        .with_bc7_high_quality((c / 3) & 1 != 0)
                        .with_bc7_exact_opaque_alpha(c / 6 != 0);
                    let b = dec.decode_bc7(l, y, f, &p).unwrap();
                    assert_eq!((b.num_blocks_x, b.num_blocks_y), (b.width.div_ceil(4), b.height.div_ceil(4)));
                    assert_eq!(b.blocks.len(), 16 * (b.num_blocks_x * b.num_blocks_y) as usize);
                    assert_eq!(b.deblocked, dec.will_deblock(deblocking), "{name}");
                    h = fnv(h, &b.blocks);
                }
            }
            assert_eq!(h, golden, "{name} bc7 threads {threads}: {h:#018X}");
        }
    }
}

/// A file that lies about having no alpha: `tests/data/noalpha_lie_*.ktx2` are RGBA noise images encoded normally (RGBA
/// CEMs, decoded alpha < 255) whose level header `has_alpha` bit and DFD alpha channel id were then cleared (see
/// `tests/data/README.md`). `decode_bc7` sends a `has_alpha` = 0 level to bc7f's RGB-only encoder, whose RGB SSE checks
/// `debug_assert` that every A is 255; it forces A = 255 first (as the C++ does), so every decode must succeed (this test
/// runs in Debug: an assert would panic) and every texel decode A >= 254 (bc7f's mode 6 p-bit; 255 with
/// `bc7_exact_opaque_alpha`). The RGBA8 output keeps the coded alpha (else the test proves nothing).
#[test]
fn bc7_noalpha_lie_is_opaque_without_asserts() {
    for name in ["noalpha_lie_4x4_61x37.ktx2", "noalpha_lie_6x6_96x64.ktx2"] {
        let data = std::fs::read(data_path(name)).unwrap();
        let dec = Decoder::new(&data).unwrap();
        let rgba = dec.decode_rgba8(0, 0, 0, &DecodeParams::new()).unwrap();
        let non_opaque = rgba.pixels.chunks_exact(4).filter(|p| p[3] != 255).count();
        assert!(non_opaque > rgba.pixels.len() / 8, "{name}: the crafted file decodes (nearly) opaque: {non_opaque}");
        for threads in [1, 3] {
            for c in 0..12u32 {
                let deblocking = match c % 3 {
                    0 => Deblocking::FileDefault,
                    1 => Deblocking::ForceOn,
                    _ => Deblocking::ForceOff,
                };
                let exact = c / 6 != 0;
                let p = DecodeParams::new()
                    .with_deblocking(deblocking)
                    .with_threads(threads)
                    .with_bc7_high_quality((c / 3) & 1 != 0)
                    .with_bc7_exact_opaque_alpha(exact);
                let b = dec.decode_bc7(0, 0, 0, &p).unwrap();
                for blk in b.blocks.chunks_exact(16) {
                    let blk: &[u8; 16] = blk.try_into().unwrap();
                    let mut px = [[0u8; 4]; 16];
                    assert!(bc7f::bc7u::unpack_bc7(blk, &mut px), "{name}: invalid BC7 block");
                    for q in px {
                        assert!(
                            q[3] >= 254 && (!exact || q[3] == 255),
                            "{name} combo {c} threads {threads}: alpha {}",
                            q[3]
                        );
                    }
                }
            }
        }
    }
}
