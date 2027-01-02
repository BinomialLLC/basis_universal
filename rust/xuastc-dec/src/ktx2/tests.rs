// tests.rs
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

//! Unit tests of the KTX2 container parser: a synthetic file builder, one test per C++ check, the Rust-stricter
//! class, warnings, error kinds, iteration, the `DeblockFilterID` quirk, and no-panic sweeps (truncations, byte
//! flips, random mutations). The cross-check against the C++ over the corpus lives in the xcheck repo.

#![allow(clippy::cast_possible_truncation, clippy::many_single_char_names)]

use super::*;

/// A synthetic XUASTC LDR file, laid out like `basis_compressor::create_ktx2_file()` (`basisu_comp.cpp`) writes it.
#[derive(Clone)]
struct Spec {
    width: u32,
    height: u32,
    layers: u32,
    faces: u32,
    levels: u32,
    block: (u8, u8),
    scheme: u32,
    transfer: u8,
    chan: u8,
    kvs: Vec<(Vec<u8>, Vec<u8>)>,
    /// Raw bytes appended to the KVD after the last entry and its padding (counted in kvdByteLength).
    kvd_tail: Vec<u8>,
    /// Omit the padding after the last entry.
    kvd_no_final_pad: bool,
}

impl Default for Spec {
    fn default() -> Self {
        Self {
            width: 64,
            height: 32,
            layers: 0,
            faces: 1,
            levels: 1,
            block: (6, 6),
            scheme: SS_XUASTC_LDR,
            transfer: TRANSFER_SRGB,
            chan: CHANNEL_RGB,
            kvs: vec![(b"KTXwriter".to_vec(), b"test\0".to_vec())],
            kvd_tail: Vec::new(),
            kvd_no_final_pad: false,
        }
    }
}

/// Header field offsets.
const OFS_VK: usize = 12;
const OFS_TYPE: usize = 16;
const OFS_W: usize = 20;
const OFS_H: usize = 24;
const OFS_D: usize = 28;
const OFS_LAYERS: usize = 32;
const OFS_FACES: usize = 36;
const OFS_LEVELS: usize = 40;
const OFS_SCHEME: usize = 44;
const OFS_DFD_OFS: usize = 48;
const OFS_DFD_LEN: usize = 52;
const OFS_KVD_OFS: usize = 56;
const OFS_KVD_LEN: usize = 60;
const OFS_SGD_OFS: usize = 64;
const OFS_SGD_LEN: usize = 72;

fn put32(b: &mut [u8], o: usize, v: u32) {
    b[o..o + 4].copy_from_slice(&v.to_le_bytes());
}
fn put64(b: &mut [u8], o: usize, v: u64) {
    b[o..o + 8].copy_from_slice(&v.to_le_bytes());
}
fn get32(b: &[u8], o: usize) -> u32 {
    u32::from_le_bytes(b[o..o + 4].try_into().unwrap())
}
fn get64(b: &[u8], o: usize) -> u64 {
    u64::from_le_bytes(b[o..o + 8].try_into().unwrap())
}

/// Length of image `i`'s data (varied, >= 3).
fn image_len(i: u32) -> u32 {
    3 + (i % 5)
}

fn build(s: &Spec) -> Vec<u8> {
    let n = s.levels as usize;
    let ipl = s.layers.max(1) * s.faces;
    let images = ipl * s.levels;
    let desc_size: usize = if s.scheme == SS_BASISLZ { 8 } else { 12 };
    let mut f = vec![0u8; 80 + 24 * n];
    f[..12].copy_from_slice(&KTX2_IDENTIFIER);
    put32(&mut f, OFS_VK, 0);
    put32(&mut f, OFS_TYPE, 1);
    put32(&mut f, OFS_W, s.width);
    put32(&mut f, OFS_H, s.height);
    put32(&mut f, OFS_D, 0);
    put32(&mut f, OFS_LAYERS, s.layers);
    put32(&mut f, OFS_FACES, s.faces);
    put32(&mut f, OFS_LEVELS, s.levels);
    put32(&mut f, OFS_SCHEME, s.scheme);
    // DFD (basisu_comp.cpp template).
    let dfd_ofs = f.len();
    let words: [u32; 11] = [
        44,
        0,
        2 | (40 << 16),
        u32::from(DFD_MODEL_XUASTC_LDR) | (1 << 8) | (u32::from(s.transfer) << 16),
        u32::from(s.block.0 - 1) | (u32::from(s.block.1 - 1) << 8),
        16,
        0,
        0x007F_0000 | (u32::from(s.chan) << 24),
        0,
        0,
        0xFFFF_FFFF,
    ];
    for w in words {
        f.extend_from_slice(&w.to_le_bytes());
    }
    put32(&mut f, OFS_DFD_OFS, u32::try_from(dfd_ofs).unwrap());
    put32(&mut f, OFS_DFD_LEN, 44);
    // KVD.
    let kvd_ofs = f.len();
    for (i, (k, v)) in s.kvs.iter().enumerate() {
        let l = u32::try_from(k.len() + 1 + v.len()).unwrap();
        f.extend_from_slice(&l.to_le_bytes());
        f.extend_from_slice(k);
        f.push(0);
        f.extend_from_slice(v);
        if s.kvd_no_final_pad && i + 1 == s.kvs.len() {
            break;
        }
        while !f.len().is_multiple_of(4) {
            f.push(0);
        }
    }
    f.extend_from_slice(&s.kvd_tail);
    let kvd_len = f.len() - kvd_ofs;
    if kvd_len > 0 {
        put32(&mut f, OFS_KVD_OFS, u32::try_from(kvd_ofs).unwrap());
        put32(&mut f, OFS_KVD_LEN, u32::try_from(kvd_len).unwrap());
    }
    // SGD, 8-aligned.
    while !f.len().is_multiple_of(8) {
        f.push(0);
    }
    let sgd_ofs = f.len();
    let sgd_len = images as usize * desc_size;
    f.resize(sgd_ofs + sgd_len, 0);
    put64(&mut f, OFS_SGD_OFS, sgd_ofs as u64);
    put64(&mut f, OFS_SGD_LEN, sgd_len as u64);
    // Levels, smallest first, images tightly packed.
    for level in (0..s.levels).rev() {
        let level_ofs = f.len();
        for j in 0..ipl {
            let i = level * ipl + j;
            let rel = f.len() - level_ofs;
            let len = image_len(i);
            let syntax = u8::try_from(i % 6).unwrap();
            f.push(syntax);
            f.extend(std::iter::repeat_n(u8::try_from(i & 0xFF).unwrap(), len as usize - 1));
            let d = sgd_ofs + i as usize * desc_size;
            put32(&mut f, d, u32::try_from(rel).unwrap());
            put32(&mut f, d + 4, len);
            if desc_size == 12 {
                put32(&mut f, d + 8, 0x100 | u32::from(syntax));
            }
        }
        let li = 80 + 24 * level as usize;
        put64(&mut f, li, level_ofs as u64);
        let level_len = (f.len() - level_ofs) as u64;
        put64(&mut f, li + 8, level_len);
        put64(&mut f, li + 16, 0);
    }
    f
}

fn kv(k: &str, v: &[u8]) -> (Vec<u8>, Vec<u8>) {
    (k.as_bytes().to_vec(), v.to_vec())
}

fn parse_err(f: &[u8]) -> Ktx2Error {
    Ktx2::parse(f).expect_err("expected a rejection")
}

#[test]
fn minimal_file_parses_with_all_fields() {
    let f = build(&Spec::default());
    let k = Ktx2::parse(&f).unwrap();
    assert!(k.warnings().is_empty(), "{:?}", k.warnings());
    assert_eq!((k.width(), k.height(), k.levels(), k.layers(), k.faces()), (64, 32, 1, 0, 1));
    assert_eq!((k.block_width(), k.block_height()), (6, 6));
    assert_eq!(k.vk_format(), 0);
    assert_eq!(k.supercompression_scheme(), 5);
    assert_eq!(k.dfd_color_model(), 169);
    assert_eq!(k.dfd_color_primaries(), 1);
    assert_eq!(color_primaries_name(k.dfd_color_primaries()), "BT709");
    assert_eq!(k.dfd_transfer_func(), 2);
    assert!(k.is_srgb());
    assert_eq!(k.dfd_flags(), 0);
    assert_eq!(k.dfd_total_samples(), 1);
    assert_eq!((k.dfd_channel_id0(), k.dfd_channel_id1()), (0, 0));
    assert_eq!(channel_id_name(k.dfd_channel_id0()), "RGB");
    assert!(!k.has_alpha());
    assert!(!k.is_video());
    assert_eq!(k.anim_data(), None);
    assert_eq!(k.deblocking_filter_index(), 0);
    assert_eq!(k.key_values().len(), 1);
    assert_eq!(k.key_values()[0].key_str(), Some("KTXwriter"));
    assert_eq!(k.key_values()[0].value, b"test\0");
    assert_eq!(k.key_values()[0].value_str(), Some("test"));
    assert_eq!(k.find_key("KTXwriter"), Some(&b"test\0"[..]));
    assert_eq!(k.find_key("nope"), None);
    assert_eq!(k.image_table_kind(), ImageTableKind::Std);
    assert_eq!(k.image_count(), 1);
    let dfd = k.dfd();
    assert_eq!(dfd.bytes().len(), 44);
    assert_eq!(
        (dfd.vendor_id(), dfd.descriptor_type(), dfd.version_number(), dfd.descriptor_block_size()),
        (0, 0, 2, 40)
    );
    assert_eq!(dfd.texel_block_dimensions(), [6, 6, 1, 1]);
    assert_eq!(dfd.bytes_planes(), [16, 0, 0, 0, 0, 0, 0, 0]);
    let s = dfd.sample(0).unwrap();
    assert_eq!((s.bit_offset, s.bit_length(), s.channel_id(), s.qualifiers()), (0, 128, 0, 0));
    assert_eq!((s.sample_lower, s.sample_upper), (0, 0xFFFF_FFFF));
    assert_eq!(dfd.samples().count(), 1);
    assert!(dfd.sample(1).is_none());
    let img = k.image(0, 0, 0).unwrap();
    assert_eq!((img.width, img.height, img.blocks_x, img.blocks_y), (64, 32, 11, 6));
    assert_eq!(img.data.len(), 3);
    assert_eq!(img.data[0], 0);
    assert_eq!(img.profile, Some(0x100));
    let info = k.image_level_info(0, 0, 0).unwrap();
    assert_eq!((info.width, info.height, info.total_blocks), (66, 36, 66));
}

#[test]
fn iteration_order_and_offsets_mip_cube_array() {
    let s = Spec { width: 40, height: 40, layers: 2, faces: 6, levels: 4, ..Spec::default() };
    let f = build(&s);
    let k = Ktx2::parse(&f).unwrap();
    assert!(k.warnings().is_empty(), "{:?}", k.warnings());
    assert_eq!(k.images_per_level(), 12);
    assert_eq!(k.image_count(), 48);
    let imgs: Vec<Image<'_>> = k.images().collect();
    assert_eq!(imgs.len(), 48);
    for (i, img) in (0u32..).zip(&imgs) {
        assert_eq!(img.index, i);
        assert_eq!((img.level, img.layer, img.face), (i / 12, (i % 12) / 6, i % 6));
        assert_eq!(img.data.len() as u32, image_len(i));
        assert_eq!(img.data[0], u8::try_from(i % 6).unwrap());
        assert_eq!(img.width, (40u32 >> img.level).max(1));
        assert_eq!(k.image_index(img.level, img.layer, img.face).unwrap(), i);
        let lv = k.level_index()[img.level as usize];
        assert!(img.file_offset >= lv.byte_offset && img.file_offset < lv.byte_offset + lv.byte_length);
    }
    assert_eq!(k.image_descs().count(), 48);
    assert!(matches!(k.image(4, 0, 0), Err(Ktx2Error::IndexOutOfRange { .. })));
    assert!(matches!(k.image(0, 2, 0), Err(Ktx2Error::IndexOutOfRange { .. })));
    assert!(matches!(k.image(0, 0, 6), Err(Ktx2Error::IndexOutOfRange { .. })));
    assert!(k.image_level_info(3, 1, 5).is_ok());
}

#[test]
fn levels_clamp_to_1x1() {
    let s = Spec { width: 5, height: 3, levels: 3, block: (4, 4), ..Spec::default() };
    let f = build(&s);
    let k = Ktx2::parse(&f).unwrap();
    let i = k.image_level_info(2, 0, 0).unwrap();
    assert_eq!((i.orig_width, i.orig_height, i.num_blocks_x, i.num_blocks_y), (1, 1, 1, 1));
}

#[test]
fn header_checks_mirror_cpp() {
    let base = build(&Spec::default());
    let with = |o: usize, v: u32| {
        let mut f = base.clone();
        put32(&mut f, o, v);
        parse_err(&f)
    };
    assert!(matches!(parse_err(&base[..80]), Ktx2Error::FileTooSmall { len: 80 }));
    let mut bad_id = base.clone();
    bad_id[5] ^= 1;
    assert_eq!(parse_err(&bad_id), Ktx2Error::BadIdentifier);
    assert_eq!(with(OFS_VK, 157), Ktx2Error::UnsupportedVkFormat { vk_format: 157 });
    assert_eq!(with(OFS_TYPE, 4), Ktx2Error::BadTypeSize { type_size: 4 });
    assert!(matches!(with(OFS_W, 0), Ktx2Error::Not2d { .. }));
    assert!(matches!(with(OFS_D, 1), Ktx2Error::Not2d { .. }));
    assert!(matches!(with(OFS_H, 16385), Ktx2Error::TextureTooLarge { .. }));
    assert_eq!(with(OFS_FACES, 2), Ktx2Error::BadFaceCount { face_count: 2 });
    assert!(matches!(with(OFS_FACES, 6), Ktx2Error::CubemapNotSquare { .. }));
    assert_eq!(with(OFS_LEVELS, 0), Ktx2Error::LevelCountZero);
    assert_eq!(with(OFS_LEVELS, 17), Ktx2Error::LevelCountTooHigh { level_count: 17 });
    assert_eq!(with(OFS_LAYERS, 65536), Ktx2Error::TooManyLayers { layer_count: 65536 });
    assert_eq!(with(OFS_SCHEME, 3), Ktx2Error::UnsupportedScheme { scheme: 3 });
    assert_eq!(with(OFS_SCHEME, 7), Ktx2Error::UnsupportedScheme { scheme: 7 });
    assert_eq!(with(OFS_SCHEME, 0), Ktx2Error::NoImageTable { scheme: 0 });
    // Scheme 2 needs uncompressedByteLength != 0 first (basisu_transcoder.cpp).
    assert_eq!(with(OFS_SCHEME, 2), Ktx2Error::UncompressedLengthZero { level: 0 });
    assert!(matches!(with(OFS_DFD_LEN, 48), Ktx2Error::BadDfdLength { length: 48 }));
    assert!(matches!(with(OFS_DFD_OFS, 40), Ktx2Error::RegionOffsetTooLow { region: Region::Dfd, .. }));
    assert!(matches!(with(OFS_DFD_OFS, u32::MAX - 10), Ktx2Error::RegionOutOfBounds { region: Region::Dfd, .. }));
    assert!(matches!(with(OFS_KVD_OFS, 0), Ktx2Error::DfdKvdGap { .. }));
    let mut f = base.clone();
    put64(&mut f, OFS_SGD_OFS, 10);
    assert!(matches!(parse_err(&f), Ktx2Error::RegionOffsetTooLow { region: Region::Sgd, .. }));
    let mut f = base.clone();
    put64(&mut f, OFS_SGD_LEN, u64::MAX);
    assert!(matches!(parse_err(&f), Ktx2Error::RegionOutOfBounds { region: Region::Sgd, .. }));
    let mut f = base.clone();
    put64(&mut f, OFS_SGD_LEN, 0);
    assert!(matches!(parse_err(&f), Ktx2Error::SgdOffsetWithoutLength { .. }));
    // kvdByteLength 0 with sgdByteLength 0 and sgdByteOffset 0 hits RegionOffsetTooLow(Sgd).
    put64(&mut f, OFS_SGD_OFS, 0);
    assert!(matches!(parse_err(&f), Ktx2Error::RegionOffsetTooLow { region: Region::Sgd, offset: 0 }));
}

#[test]
fn level_index_checks_mirror_cpp() {
    let base = build(&Spec { levels: 2, ..Spec::default() });
    let li = 80;
    let mut f = base.clone();
    put64(&mut f, li, 79);
    assert!(matches!(parse_err(&f), Ktx2Error::RegionOffsetTooLow { region: Region::Level(0), .. }));
    let mut f = base.clone();
    put64(&mut f, li + 8, 0);
    assert_eq!(parse_err(&f), Ktx2Error::LevelZeroLength { level: 0 });
    let mut f = base.clone();
    put64(&mut f, li + 8, u64::MAX); // overflow-safe range check
    assert!(matches!(parse_err(&f), Ktx2Error::RegionOutOfBounds { region: Region::Level(0), .. }));
    let mut f = base.clone();
    put64(&mut f, li + 16, 1);
    assert_eq!(parse_err(&f), Ktx2Error::UncompressedLengthNotZero { level: 0, value: 1 });
    let mut f = base.clone();
    put64(&mut f, li + 16, 2048 << 20);
    assert_eq!(parse_err(&f), Ktx2Error::UncompressedLengthTooLarge { level: 0, value: 2048 << 20 });
    // The level index itself must fit (15 levels claimed, the most a 16384-wide base level allows: S7 is checked first).
    let mut f = build(&Spec::default());
    put32(&mut f, 20, 16384);
    put32(&mut f, OFS_LEVELS, 15);
    assert!(matches!(parse_err(&f), Ktx2Error::RegionOutOfBounds { region: Region::HeaderAndLevelIndex, .. }));
}

#[test]
fn dfd_checks_mirror_cpp() {
    let base = build(&Spec::default());
    let dfd = get32(&base, OFS_DFD_OFS) as usize;
    let mut f = base.clone();
    put32(&mut f, dfd, 60);
    assert!(matches!(parse_err(&f), Ktx2Error::DfdTotalSizeMismatch { total_size: 60, .. }));
    let mut f = base.clone();
    f[dfd + 14] = 3;
    assert_eq!(parse_err(&f), Ktx2Error::BadTransferFunction { transfer: 3 });
    let mut f = base.clone();
    f[dfd + 12] = 163; // ETC1S: the C++ accepts it as ETC1S, not as XUASTC
    assert_eq!(parse_err(&f), Ktx2Error::NotXuastcLdr { color_model: 163 });
    let mut f = base.clone();
    f[dfd + 16] = 6; // 7x6
    assert_eq!(parse_err(&f), Ktx2Error::BadBlockSize { block_width: 7, block_height: 6 });
    // Basic descriptor block header fields (KTX 2.0 section 3.10.5) are hard errors matching C++.
    let mut f = base.clone();
    put32(&mut f, dfd + 4, 1); // vendorId = 1
    assert_eq!(
        parse_err(&f),
        Ktx2Error::BadDfdHeader { vendor_id: 1, descriptor_type: 0, version_number: 2, descriptor_block_size: 40 }
    );
    let mut f = base.clone();
    put32(&mut f, dfd + 4, 256 << 17); // descriptorType = 256
    assert_eq!(
        parse_err(&f),
        Ktx2Error::BadDfdHeader { vendor_id: 0, descriptor_type: 256, version_number: 2, descriptor_block_size: 40 }
    );
    let mut f = base.clone();
    f[dfd + 8] = 3; // versionNumber = 3
    assert_eq!(
        parse_err(&f),
        Ktx2Error::BadDfdHeader { vendor_id: 0, descriptor_type: 0, version_number: 3, descriptor_block_size: 40 }
    );
    let mut f = base.clone();
    put32(&mut f, dfd + 8, 2 | (99 << 16)); // descriptorBlockSize = 99 != 40
    assert_eq!(
        parse_err(&f),
        Ktx2Error::BadDfdHeader { vendor_id: 0, descriptor_type: 0, version_number: 2, descriptor_block_size: 99 }
    );
    // Remaining odd DFD values are only warnings (C++ ignores them).
    let mut f = base.clone();
    f[dfd + 18] = 1; // texelBlockDimension2
    f[dfd + 31] = 0x15; // channel id 5 (RRRG) + linear qualifier
    let k = Ktx2::parse(&f).unwrap();
    assert!(k.has_alpha());
    assert_eq!(k.dfd_channel_id0(), 5);
    let fields: Vec<DfdField> = k
        .warnings()
        .iter()
        .filter_map(|w| match w {
            Warning::DfdUnusualValue { field, .. } => Some(*field),
            _ => None,
        })
        .collect();
    assert_eq!(fields, [DfdField::TexelBlockDimension2, DfdField::SampleChannelId, DfdField::SampleQualifiers]);
}

#[test]
fn alpha_and_linear() {
    let f = build(&Spec { chan: CHANNEL_RGBA, transfer: TRANSFER_LINEAR, ..Spec::default() });
    let k = Ktx2::parse(&f).unwrap();
    assert!(k.has_alpha());
    assert!(!k.is_srgb());
    assert!(k.image_level_info(0, 0, 0).unwrap().alpha_flag);
    assert_eq!(k.warnings().len(), 0);
}

#[test]
fn two_sample_dfd_is_accepted_with_warning() {
    // Rebuild with a 60-byte DFD: insert 16 bytes after the DFD and shift all later offsets.
    let base = build(&Spec::default());
    let dfd = get32(&base, OFS_DFD_OFS) as usize;
    let mut f = base[..dfd + 44].to_vec();
    f.extend_from_slice(&[0x00, 0x00, 0x7F, 0x07, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF]);
    f.extend_from_slice(&base[dfd + 44..]);
    // Shift by 16: keeps the 8-byte SGD alignment.
    put32(&mut f, dfd, 60);
    put32(&mut f, dfd + 8, 2 | (56 << 16)); // descriptorBlockSize = dfdTotalSize - 4 = 56
    put32(&mut f, OFS_DFD_LEN, 60);
    let (kvd_ofs, sgd_ofs, lvl_ofs) = (get32(&f, OFS_KVD_OFS), get64(&f, OFS_SGD_OFS), get64(&f, 80));
    put32(&mut f, OFS_KVD_OFS, kvd_ofs + 16);
    put64(&mut f, OFS_SGD_OFS, sgd_ofs + 16);
    put64(&mut f, 80, lvl_ofs + 16);
    let k = Ktx2::parse(&f).unwrap();
    assert_eq!(k.dfd().sample_count(), 2);
    assert_eq!(k.dfd().sample(1).unwrap().channel_id(), 7);
    assert_eq!(k.dfd_total_samples(), 1);
    assert_eq!(k.dfd_channel_id1(), 0);
    assert!(k.warnings().contains(&Warning::DfdTwoSamples));
    // With descriptorBlockSize still 40 on a 60-byte DFD, it is now rejected (BadDfdHeader).
    put32(&mut f, dfd + 8, 2 | (40 << 16));
    assert_eq!(
        parse_err(&f),
        Ktx2Error::BadDfdHeader { vendor_id: 0, descriptor_type: 0, version_number: 2, descriptor_block_size: 40 }
    );
}

#[test]
fn kvd_checks_mirror_cpp() {
    let base = build(&Spec::default());
    let kvd = get32(&base, OFS_KVD_OFS) as usize;
    let mut f = base.clone();
    put32(&mut f, kvd, 1);
    assert!(matches!(parse_err(&f), Ktx2Error::KvdEntryTooShort { length: 1, .. }));
    let mut f = base.clone();
    put32(&mut f, kvd, 100);
    assert!(matches!(parse_err(&f), Ktx2Error::KvdEntryTruncated { length: 100, .. }));
    let mut f = base.clone();
    f[kvd + 4 + 9] = b'x'; // the key's NUL; the value "test\0" then holds the first NUL, so the key just grows
    assert!(Ktx2::parse(&f).is_ok());
    let mut f = base.clone();
    put32(&mut f, kvd, 9); // "KTXwriter" without its NUL
    assert!(matches!(parse_err(&f), Ktx2Error::KvdKeyNotTerminated { .. }));
    // Padding: entry 9+1+5 = 15 bytes -> 1 pad byte; KVD length 20 = 4 + 15 + 1. Shrinking the KVD by 1 drops the pad.
    let mut f = base.clone();
    let kvd_len = get32(&f, OFS_KVD_LEN);
    put32(&mut f, OFS_KVD_LEN, kvd_len - 1);
    assert!(matches!(parse_err(&f), Ktx2Error::KvdPaddingTruncated { .. }));
    // kvdByteLength 0 with a nonzero offset (the DFD/KVD gap check is skipped then).
    let mut f = base.clone();
    put32(&mut f, OFS_KVD_LEN, 0);
    assert!(matches!(parse_err(&f), Ktx2Error::KvdOffsetWithoutLength { .. }));
    // Removing KVD cleanly (build with empty kvs) parses with 0 key/values.
    let no_kvd = build(&Spec { kvs: vec![], ..Spec::default() });
    assert_eq!(Ktx2::parse(&no_kvd).unwrap().key_values().len(), 0);
    // KVD offset inside the header (and the gap check made consistent by moving the DFD offset too is impossible:
    // check the order of the C++ checks instead, the gap check comes first).
    let mut f = base.clone();
    put32(&mut f, OFS_KVD_OFS, 8);
    assert!(matches!(parse_err(&f), Ktx2Error::DfdKvdGap { .. }));
}

/// The file with one byte inserted before the DFD, so the DFD and the key/value data start at unaligned offsets (the
/// DFD/KVD gap is unchanged), and the last `drop` bytes of the key/value data removed; the level offsets move with them.
fn shift_kvd(f: &[u8], drop: u32) -> Vec<u8> {
    let dfd = get32(f, OFS_DFD_OFS) as usize;
    let kvd = get32(f, OFS_KVD_OFS) as usize;
    let kvd_len = get32(f, OFS_KVD_LEN);
    let end = kvd + kvd_len as usize;
    let mut o = f[..dfd].to_vec();
    o.push(0);
    o.extend_from_slice(&f[dfd..end - drop as usize]);
    o.extend_from_slice(&f[end..]);
    put32(&mut o, OFS_DFD_OFS, u32::try_from(dfd + 1).unwrap());
    put32(&mut o, OFS_KVD_OFS, u32::try_from(kvd + 1).unwrap());
    put32(&mut o, OFS_KVD_LEN, kvd_len - drop);
    let levels = get32(f, 40).max(1) as usize;
    for i in 0..levels {
        let ofs = get32(f, 80 + i * 24);
        put32(&mut o, 80 + i * 24, ofs + 1 - drop);
    }
    let sgd = get32(f, OFS_SGD_OFS);
    put32(&mut o, OFS_SGD_OFS, sgd + 1 - drop);
    o
}

#[test]
fn kvd_padding_must_be_zero() {
    // KTX section 3.11.3: valuePadding "Contains between 0 and 3 bytes of value 0x00". "KTXwriter\0abc" is 13 bytes, so
    // 3 padding bytes follow it (at kvd + 17..20); "kk\0x" (4 bytes) after it needs none.
    let base = build(&Spec { kvs: vec![kv("KTXwriter", b"abc"), kv("kk", b"x")], ..Spec::default() });
    assert_eq!(Ktx2::parse(&base).unwrap().key_values().len(), 2); // control: zero padding
    let kvd = get32(&base, OFS_KVD_OFS);
    for (i, value) in [(0u32, 0x01u8), (1, 0x80), (2, 0xFF)] {
        let mut f = base.clone();
        f[(kvd + 17 + i) as usize] = value;
        assert_eq!(
            parse_err(&f),
            Ktx2Error::KvdPaddingNotZero { offset: kvd, padding_offset: kvd + 17 + i, value },
            "padding byte {i}"
        );
    }
    // A non-zero padding byte after a later entry: "kk\0xy" (5 bytes) is padded by 3.
    let f = build(&Spec { kvs: vec![kv("KTXwriter", b"abc"), kv("kk", b"xy")], ..Spec::default() });
    assert!(Ktx2::parse(&f).is_ok());
    let mut g = f.clone();
    let second = kvd + 20;
    g[(second + 4 + 5 + 2) as usize] = 7;
    assert_eq!(parse_err(&g), Ktx2Error::KvdPaddingNotZero { offset: second, padding_offset: second + 11, value: 7 });
    let msg = Ktx2Error::KvdPaddingNotZero { offset: 132, padding_offset: 149, value: 0xAB }.to_string();
    assert_eq!(msg, "key/value entry at 132: padding byte at 149 is 0xAB, not 0x00");
}

#[test]
fn kvd_unaligned_offset() {
    // Shifting the DFD by 1 byte now fails earlier at the DFD offset check (dfdByteOffset == 80 + 24 * levelCount).
    let base = build(&Spec { kvs: vec![kv("KTXwriter", b"abc")], ..Spec::default() });
    assert!(Ktx2::parse(&base).is_ok());
    let dfd = get32(&base, OFS_DFD_OFS);
    let kvd = get32(&base, OFS_KVD_OFS);
    assert_eq!(kvd % 4, 0);
    let f0 = shift_kvd(&base, 0);
    assert_eq!(parse_err(&f0), Ktx2Error::DfdOffsetMismatch { expected: dfd, actual: dfd + 1 });
    // Directly exercise kvd::parse at an unaligned offset to verify both KvdTrailingBytes and KvdLengthMismatch.
    let mut st = ParseState { warnings: Vec::new(), out_of_memory: false };
    assert_eq!(
        kvd::parse(&f0, kvd + 1, 20, &mut st),
        Err(Ktx2Error::KvdTrailingBytes { offset: kvd + 1 + 19, count: 1 })
    );
    let f1 = shift_kvd(&base, 1);
    assert_eq!(
        kvd::parse(&f1, kvd + 1, 19, &mut st),
        Err(Ktx2Error::KvdLengthMismatch { kvd_byte_offset: kvd + 1, kvd_byte_length: 19, expected: 20 })
    );
    let msg = Ktx2Error::KvdLengthMismatch { kvd_byte_offset: 133, kvd_byte_length: 19, expected: 20 }.to_string();
    assert_eq!(
        msg,
        "kvdByteLength 19 does not match its entries (20 bytes by KTX section 3.11): the key/value data starts at offset \
         133, not a multiple of 4"
    );
}

#[test]
fn kvd_trailing_bytes_duplicates_and_order() {
    // (Trailing bytes after the last entry: at the end of this test.)
    let s = Spec { kvs: vec![kv("b", b"1\0"), kv("a", b"2\0"), kv("c", b"3\0"), kv("Z", b"x\0")], ..Spec::default() };
    let f = build(&s);
    let k = Ktx2::parse(&f).unwrap();
    assert_eq!(k.key_values().len(), 4);
    assert_eq!(k.find_key("b"), Some(&b"1\0"[..]));
    assert_eq!(k.key_values()[3].key, b"Z");
    assert_eq!(k.key_values()[3].value, b"x\0");
    let w = k.warnings();
    assert_eq!(w, [Warning::KvdKeyOrder { index: 1 }, Warning::KvdKeyOrder { index: 3 }], "{w:?}");

    // Duplicate keys are an error (owner 2026-11-15), wherever the repeat is; the first repeat is reported.
    for (kvs, index) in [
        (vec![kv("a", b"1"), kv("a", b"1")], 1u32),
        (vec![kv("a", b"1"), kv("b", b"2"), kv("c", b"3"), kv("a", b"4")], 3),
        (vec![kv("KTXwriter", b"one"), kv("KTXwriter", b"two")], 1),
        (vec![kv("k", b""), kv("k", b""), kv("k", b"")], 1),
    ] {
        let f = build(&Spec { kvs, ..Spec::default() });
        let first_entry = get32(&f, OFS_KVD_OFS);
        match parse_err(&f) {
            Ktx2Error::KvdDuplicateKey { offset, index: i } => {
                assert_eq!(i, index);
                assert!(offset > first_entry);
            }
            e => panic!("{e:?}"),
        }
    }
    // An empty key (its NUL first) is an error whatever follows it (KTX section 3.11.1: "a 1 byte key plus its NUL
    // terminator"), alone, repeated, or after a valid entry. (A 1-byte entry, only the NUL, is KvdEntryTooShort.)
    for (kvs, nth) in [
        (vec![kv("", b"x")], 0usize),
        (vec![kv("", b"x"), kv("", b"y")], 0),
        (vec![kv("KTXwriter", b"abc"), kv("", b"xyz")], 1),
    ] {
        let f = build(&Spec { kvs, ..Spec::default() });
        let kvd = get32(&f, OFS_KVD_OFS);
        let offset = if nth == 0 { kvd } else { kvd + 20 };
        assert_eq!(parse_err(&f), Ktx2Error::KvdEmptyKey { offset });
    }
    // Keys that are prefixes of each other are distinct.
    let f = build(&Spec { kvs: vec![kv("a", b"1"), kv("ab", b"2"), kv("abc", b"3")], ..Spec::default() });
    assert_eq!(Ktx2::parse(&f).unwrap().key_values().len(), 3);

    let s = Spec { kvs: vec![kv("\u{ff}", b"")], ..Spec::default() };
    let mut f = build(&s);
    let kvd = get32(&f, OFS_KVD_OFS) as usize;
    f[kvd + 4] = 0xFF; // invalid UTF-8 key byte (the builder wrote U+00FF as 2 bytes; overwrite the first)
    f[kvd + 5] = 0xFE;
    let k = Ktx2::parse(&f).unwrap();
    assert!(k.warnings().contains(&Warning::KvdKeyNotUtf8 { index: 0 }));
    assert_eq!(k.key_values()[0].key_str(), None);

    // Trailing bytes: a shortened entry leaves 4 bytes ("c" + pad) over, an error (owner 2026-11-15).
    let s = Spec { kvs: vec![kv("KTXwriter", b"abc")], ..Spec::default() }; // 4 + 13 + 3 pad = 20
    let mut f = build(&s);
    let kvd = get32(&f, OFS_KVD_OFS);
    put32(&mut f, kvd as usize, 12); // entry is now 12 bytes ("KTXwriter\0ab"), pad 0, 4 bytes left over
    assert_eq!(parse_err(&f), Ktx2Error::KvdTrailingBytes { offset: kvd + 16, count: 4 });

    // 1-3 stray bytes and a lone 4-byte length after properly padded entries; the controls (no tail, an entry that
    // ends exactly at the KVD end, no KVD at all) parse.
    let two = vec![kv("KTXwriter", b"abc"), kv("kk", b"x")]; // 4 + 13 + 3 pad, 4 + 4: 28 bytes
    let tails: [&[u8]; 6] = [&[0], &[0, 0], &[0xAB, 0xCD, 0xEF], &[0, 0, 0, 0], &[8, 0, 0, 0], &[0xFF; 4]];
    for tail in tails {
        let f = build(&Spec { kvs: two.clone(), kvd_tail: tail.to_vec(), ..Spec::default() });
        let kvd = get32(&f, OFS_KVD_OFS);
        let count = u32::try_from(tail.len()).unwrap();
        assert_eq!(parse_err(&f), Ktx2Error::KvdTrailingBytes { offset: kvd + 28, count }, "{tail:?}");
    }
    // The message's plural.
    let one = Ktx2Error::KvdTrailingBytes { offset: 5, count: 1 }.to_string();
    assert_eq!(one, "1 stray byte at 5, after the last key/value entry");
    let three = Ktx2Error::KvdTrailingBytes { offset: 5, count: 3 }.to_string();
    assert_eq!(three, "3 stray bytes at 5, after the last key/value entry");
    let f = build(&Spec { kvs: two.clone(), ..Spec::default() });
    let k = Ktx2::parse(&f).unwrap();
    assert_eq!(k.key_values().len(), 2);
    assert_eq!(k.warnings().len(), 0);
    let f = build(&Spec { kvs: vec![], ..Spec::default() });
    assert_eq!(get32(&f, OFS_KVD_LEN), 0);
    assert_eq!(Ktx2::parse(&f).unwrap().key_values().len(), 0);
    // The last entry's padding missing: an error (it was before, too).
    let f = build(&Spec { kvs: vec![kv("KTXwriter", b"abc")], kvd_no_final_pad: true, ..Spec::default() });
    assert!(matches!(parse_err(&f), Ktx2Error::KvdPaddingTruncated { .. }));
}

#[test]
fn deblock_filter_id_quirk() {
    // C++: value[0] == '1' && value[1] == NUL after the appended NUL.
    let cases: [(&[u8], u32, bool); 9] = [
        (b"1", 1, false),
        (b"1\0", 1, false),
        (b"0", 0, false),
        (b"0\0", 0, false),
        (b"1\0\0", 1, true),
        (b"1\0junk", 1, true),
        (b"", 0, true),
        (b"11", 0, true),
        (b"2\0", 0, true),
    ];
    for (value, index, warns) in cases {
        assert_eq!(deblock_filter_index_from_value(value), index, "{value:?}");
        let s = Spec { kvs: vec![kv("DeblockFilterID", value), kv("KTXwriter", b"t\0")], ..Spec::default() };
        let f = build(&s);
        let k = Ktx2::parse(&f).unwrap();
        assert_eq!(k.deblocking_filter_index(), index, "{value:?}");
        let warned = k.warnings().iter().any(|w| matches!(w, Warning::UnusualDeblockFilterId { .. }));
        assert_eq!(warned, warns, "{value:?}");
    }
    // Two DeblockFilterID keys: a duplicate key, the file is rejected (owner 2026-11-15).
    let s = Spec { kvs: vec![kv("DeblockFilterID", b"0\0"), kv("DeblockFilterID", b"1\0")], ..Spec::default() };
    let k_bytes = build(&s);
    assert!(matches!(parse_err(&k_bytes), Ktx2Error::KvdDuplicateKey { index: 1, .. }));
}

#[test]
fn anim_data() {
    let mut v = Vec::new();
    for x in [1000u32, 30000, 0] {
        v.extend_from_slice(&x.to_le_bytes());
    }
    let s = Spec { layers: 3, kvs: vec![kv("KTXanimData", &v), kv("KTXwriter", b"t\0")], ..Spec::default() };
    let f = build(&s);
    let k = Ktx2::parse(&f).unwrap();
    assert!(k.is_video());
    assert_eq!(k.anim_data(), Some(AnimData { duration: 1000, timescale: 30000, loop_count: 0 }));
    assert!(k.warnings().is_empty(), "{:?}", k.warnings());
    // Wrong length, not an array: still a video (C++), two warnings, no typed value.
    let s = Spec { kvs: vec![kv("KTXanimData", b"short")], ..Spec::default() };
    let f = build(&s);
    let k = Ktx2::parse(&f).unwrap();
    assert!(k.is_video());
    assert_eq!(k.anim_data(), None);
    assert!(k.warnings().contains(&Warning::AnimDataLength { len: 5 }));
    assert!(k.warnings().contains(&Warning::AnimDataNotArray));
}

#[test]
fn schemes() {
    // Legacy scheme 1 with an 8-byte table.
    let f = build(&Spec { scheme: SS_BASISLZ, levels: 3, ..Spec::default() });
    let k = Ktx2::parse(&f).unwrap();
    assert_eq!(k.image_table_kind(), ImageTableKind::Legacy);
    assert!(k.images().all(|i| i.profile.is_none()));
    assert!(k.warnings().is_empty(), "{:?}", k.warnings());
    // Schemes 4 and 6: rejected for XUASTC LDR (hard error matching C++ check_layout).
    for scheme in [SS_UASTC_HDR_6X6I, SS_XUBC7] {
        let f = build(&Spec { scheme, ..Spec::default() });
        assert_eq!(parse_err(&f), Ktx2Error::SchemeModelMismatch { scheme });
    }
    // A scheme-5 file read with the legacy table size fails the exact-size check.
    let mut f = build(&Spec::default());
    put32(&mut f, OFS_SCHEME, 1);
    assert!(matches!(parse_err(&f), Ktx2Error::ImageTableLength { expected: 8, actual: 12 }));
}

#[test]
fn image_checks_and_rust_stricter_class() {
    let base = build(&Spec { levels: 2, ..Spec::default() });
    let sgd = get64(&base, OFS_SGD_OFS) as usize;
    // Image 0 (level 0) length 0.
    let mut f = base.clone();
    put32(&mut f, sgd + 4, 0);
    assert_eq!(parse_err(&f), Ktx2Error::ImageZeroLength { index: 0 });
    // Image 1 (level 1, stored first) extends into level 0: inside the file, outside its level.
    let mut f = base.clone();
    put32(&mut f, sgd + 12 + 4, image_len(1) + 1);
    match parse_err(&f) {
        Ktx2Error::ImageOutsideLevel { index: 1, level: 1, within_file: true, .. } => {}
        e => panic!("{e:?}"),
    }
    // Image 0 (level 0 ends at EOF) extends past the file: both decoders reject.
    let mut f = base.clone();
    put32(&mut f, sgd + 4, image_len(0) + 1);
    match parse_err(&f) {
        Ktx2Error::ImageOutsideLevel { index: 0, level: 0, within_file: false, .. } => {}
        e => panic!("{e:?}"),
    }
    // Profile mismatch: warning only.
    let mut f = base.clone();
    put32(&mut f, sgd + 8, 0x205);
    let k = Ktx2::parse(&f).unwrap();
    assert_eq!(k.warnings(), &[Warning::ProfileMismatch { index: 0, profile: 0x205, syntax: 0 }]);
}

#[test]
fn max_level_count_is_exact() {
    // floor(log2(max(w, h, d))) + 1 = the bit length of the largest dimension; depth 0 (2D) counts as 1.
    for (w, h, d, n) in [
        (1, 1, 0, 1),
        (2, 1, 0, 2),
        (1, 2, 0, 2),
        (3, 3, 0, 2),
        (4, 4, 0, 3),
        (5, 5, 0, 3),
        (7, 7, 0, 3),
        (8, 8, 0, 4),
        (255, 255, 0, 8),
        (256, 256, 0, 9),
        (257, 257, 0, 9),
        (511, 1, 0, 9),
        (512, 1, 0, 10),
        (16383, 16383, 0, 14),
        (16384, 16384, 0, 15),
        (1, 16384, 0, 15),
        (16384, 1, 0, 15),
        (61, 37, 0, 6),
        (4, 4, 1, 3),
        (4, 4, 16, 5),
        (1, 1, 1, 1),
        (0, 0, 0, 0),
        (u32::MAX, 1, 0, 32),
        (0x8000_0000, 0, 0, 32),
        (0x7FFF_FFFF, 0, 0, 31),
    ] {
        assert_eq!(max_level_count(w, h, d), n, "{w}x{h}x{d}");
        assert_eq!(max_level_count(h, w, d), n, "{h}x{w}x{d}");
        assert_eq!(max_level_count(d, h, w), n, "{d}x{h}x{w}");
    }
    // Against the definition, for every size up to 4096 (powers of 2 and their neighbours are the edges).
    for m in 1..=4096u32 {
        let mut floor_log2 = 0;
        while (2u64 << floor_log2) <= u64::from(m) {
            floor_log2 += 1;
        }
        assert_eq!(max_level_count(m, 1, 0), floor_log2 + 1, "{m}");
    }
}

#[test]
fn too_many_levels_is_an_error() {
    // S7 (KTX 3.7) is an error (owner, 2026-11-14): exactly the maximum parses, one more doesn't.
    for (w, h, block, max) in [
        (1, 1, (4, 4), 1),
        (4, 4, (4, 4), 3),
        (8, 8, (4, 4), 4),
        (5, 5, (4, 4), 3),
        (3, 3, (4, 4), 2),
        (61, 37, (6, 6), 6),
        (256, 1, (4, 4), 9),
        (1, 256, (4, 4), 9),
        (257, 257, (8, 8), 9),
    ] {
        let ok = build(&Spec { width: w, height: h, block, levels: max, ..Spec::default() });
        let k = Ktx2::parse(&ok).unwrap();
        assert!(k.warnings().is_empty(), "{w}x{h}: {:?}", k.warnings());
        assert_eq!(k.levels(), max);
        let f = build(&Spec { width: w, height: h, block, levels: max + 1, ..Spec::default() });
        match parse_err(&f) {
            Ktx2Error::TooManyLevels { level_count, max_levels } if level_count == max + 1 && max_levels == max => {}
            e => panic!("{w}x{h} with {} levels: {e:?}", max + 1),
        }
    }
    // A crafted 8x8 file declaring 5..16 levels (max 4) -> error, with its kind and message.
    for levels in 5..=MAX_SUPPORTED_LEVEL_COUNT {
        let f = build(&Spec { width: 8, height: 8, block: (4, 4), levels, ..Spec::default() });
        let e = parse_err(&f);
        assert_eq!(e, Ktx2Error::TooManyLevels { level_count: levels, max_levels: 4 });
        assert_eq!(e.kind(), crate::ErrorKind::InvalidContainer);
        assert!(e.to_string().contains(&format!("levelCount {levels} exceeds 4")), "{e}");
    }
    // Above 16 the existing limit error comes first.
    let mut f = build(&Spec { width: 8, height: 8, block: (4, 4), levels: 4, ..Spec::default() });
    f[40..44].copy_from_slice(&17u32.to_le_bytes());
    assert_eq!(parse_err(&f), Ktx2Error::LevelCountTooHigh { level_count: 17 });
    // Cubemaps and arrays: the base level's width/height decide, as for 2D.
    let ok = build(&Spec { width: 40, height: 40, layers: 2, faces: 6, levels: 6, ..Spec::default() });
    let k = Ktx2::parse(&ok).unwrap();
    assert_eq!(k.levels(), 6);
    let f = build(&Spec { width: 40, height: 40, layers: 2, faces: 6, levels: 7, ..Spec::default() });
    assert_eq!(parse_err(&f), Ktx2Error::TooManyLevels { level_count: 7, max_levels: 6 });
}

#[test]
fn conformance_warnings() {
    // Trailing bytes after level 0 remain allowed (C++ basisu_transcoder.cpp) with a warning.
    let mut f = build(&Spec::default());
    f.extend_from_slice(&[0; 3]);
    let k = Ktx2::parse(&f).unwrap();
    assert_eq!(k.warnings(), &[Warning::TrailingBytes { count: 3 }]);
    // Overlap: level 0 pointed at the SGD bytes is now a hard error (LevelOffsetMismatch).
    let mut f = build(&Spec::default());
    let sgd = get64(&f, OFS_SGD_OFS);
    let lvl_ofs = get64(&f, 80);
    put64(&mut f, 80, sgd);
    let lvl_len = get64(&f, 88);
    put64(&mut f, 88, lvl_ofs + lvl_len - sgd);
    assert_eq!(parse_err(&f), Ktx2Error::LevelOffsetMismatch { level: 0, expected: lvl_ofs, actual: sgd });
}

#[test]
fn container_layout_checks_mirror_cpp() {
    let base = build(&Spec { levels: 3, kvs: vec![kv("KTXwriter", b"test\0")], ..Spec::default() });
    assert_eq!(Ktx2::parse(&base).unwrap().warnings(), []);

    // 1. Gap before DFD (dfdByteOffset != 80 + 24 * levelCount)
    let dfd_ofs = get32(&base, OFS_DFD_OFS);
    let mut f = base[..dfd_ofs as usize].to_vec();
    f.extend_from_slice(&[0u8; 8]);
    f.extend_from_slice(&base[dfd_ofs as usize..]);
    put32(&mut f, OFS_DFD_OFS, dfd_ofs + 8);
    put32(&mut f, OFS_KVD_OFS, get32(&base, OFS_KVD_OFS) + 8);
    put64(&mut f, OFS_SGD_OFS, get64(&base, OFS_SGD_OFS) + 8);
    for lv in 0..3usize {
        put64(&mut f, 80 + 24 * lv, get64(&base, 80 + 24 * lv) + 8);
    }
    assert_eq!(parse_err(&f), Ktx2Error::DfdOffsetMismatch { expected: dfd_ofs, actual: dfd_ofs + 8 });

    // 2. SGD not on next 8-byte boundary (extra 8 bytes after KVD)
    let sgd_ofs = get64(&base, OFS_SGD_OFS);
    let mut f = base[..sgd_ofs as usize].to_vec();
    f.extend_from_slice(&[0u8; 8]);
    f.extend_from_slice(&base[sgd_ofs as usize..]);
    put64(&mut f, OFS_SGD_OFS, sgd_ofs + 8);
    for lv in 0..3usize {
        put64(&mut f, 80 + 24 * lv, get64(&base, 80 + 24 * lv) + 8);
    }
    assert_eq!(parse_err(&f), Ktx2Error::SgdOffsetMismatch { expected: sgd_ofs, actual: sgd_ofs + 8 });

    // 3. SGD misaligned by 4
    let mut f = base[..sgd_ofs as usize].to_vec();
    f.extend_from_slice(&[0u8; 4]);
    f.extend_from_slice(&base[sgd_ofs as usize..]);
    put64(&mut f, OFS_SGD_OFS, sgd_ofs + 4);
    for lv in 0..3usize {
        put64(&mut f, 80 + 24 * lv, get64(&base, 80 + 24 * lv) + 4);
    }
    assert_eq!(parse_err(&f), Ktx2Error::SgdOffsetMismatch { expected: sgd_ofs, actual: sgd_ofs + 4 });

    // 4. Non-zero sgdPadding byte (needs a file where meta_end % 8 != 0; no KVD -> DFD ends at 80+24*3+44 = 196, pad = 4 bytes)
    let pad_base = build(&Spec { levels: 3, kvs: vec![], ..Spec::default() });
    let pad_sgd = get64(&pad_base, OFS_SGD_OFS);
    let pad_dfd_end = u64::from(get32(&pad_base, OFS_DFD_OFS)) + u64::from(get32(&pad_base, OFS_DFD_LEN));
    assert_eq!(pad_sgd - pad_dfd_end, 4);
    assert!(Ktx2::parse(&pad_base).is_ok());
    let mut f = pad_base.clone();
    f[(pad_dfd_end + 2) as usize] = 0x5A;
    assert_eq!(parse_err(&f), Ktx2Error::SgdPaddingNotZero { padding_offset: pad_dfd_end + 2, value: 0x5A });

    // 5. Gap before smallest level (level 2)
    let lv2_ofs = get64(&base, 80 + 24 * 2);
    let mut f = base[..lv2_ofs as usize].to_vec();
    f.push(0);
    f.extend_from_slice(&base[lv2_ofs as usize..]);
    for lv in 0..3usize {
        put64(&mut f, 80 + 24 * lv, get64(&base, 80 + 24 * lv) + 1);
    }
    assert_eq!(parse_err(&f), Ktx2Error::LevelOffsetMismatch { level: 2, expected: lv2_ofs, actual: lv2_ofs + 1 });

    // 6. Gap before level 0
    let lv0_ofs = get64(&base, 80);
    let mut f = base[..lv0_ofs as usize].to_vec();
    f.extend_from_slice(&[0u8; 4]);
    f.extend_from_slice(&base[lv0_ofs as usize..]);
    put64(&mut f, 80, lv0_ofs + 4);
    assert_eq!(parse_err(&f), Ktx2Error::LevelOffsetMismatch { level: 0, expected: lv0_ofs, actual: lv0_ofs + 4 });

    // 7. Levels stored largest-first instead of smallest-first
    let mut f = base.clone();
    let lv0_len = get64(&base, 88);
    let lv1_len = get64(&base, 80 + 24 + 8);
    let lv2_len = get64(&base, 80 + 48 + 8);
    let data_start = lv2_ofs;
    put64(&mut f, 80, data_start);
    put64(&mut f, 80 + 24, data_start + lv0_len);
    put64(&mut f, 80 + 48, data_start + lv0_len + lv1_len);
    let _ = lv2_len;
    assert_eq!(
        parse_err(&f),
        Ktx2Error::LevelOffsetMismatch { level: 2, expected: data_start, actual: data_start + lv0_len + lv1_len }
    );

    // 8. Level overlap (level 1 starts 1 byte inside level 2)
    let mut f = base.clone();
    let lv1_ofs = get64(&base, 80 + 24);
    put64(&mut f, 80 + 24, lv1_ofs - 1);
    put64(&mut f, 80 + 24 + 8, lv1_len + 1);
    assert_eq!(parse_err(&f), Ktx2Error::LevelOffsetMismatch { level: 1, expected: lv1_ofs, actual: lv1_ofs - 1 });
}

#[test]
fn every_truncation_is_rejected_without_panic() {
    let f = build(&Spec { width: 40, height: 40, layers: 2, faces: 6, levels: 3, ..Spec::default() });
    assert!(Ktx2::parse(&f).is_ok());
    for n in 0..f.len() {
        assert!(Ktx2::parse(&f[..n]).is_err(), "truncated to {n}");
    }
}

#[test]
fn every_byte_flip_never_panics() {
    let f = build(&Spec { width: 40, height: 40, layers: 2, faces: 6, levels: 3, ..Spec::default() });
    let metadata_end = (get64(&f, OFS_SGD_OFS) + get64(&f, OFS_SGD_LEN)) as usize;
    for i in 0..metadata_end {
        for mask in [0x01u8, 0x80, 0xFF] {
            let mut g = f.clone();
            g[i] ^= mask;
            if let Ok(k) = Ktx2::parse(&g) {
                // Everything reachable stays consistent.
                for img in k.images() {
                    assert_ne!(img.data.len(), 0);
                }
                let _ = k.anim_data();
                let _ = k.dfd().samples().count();
            }
        }
    }
}

#[test]
fn random_mutations_never_panic() {
    let base = build(&Spec {
        width: 40,
        height: 20,
        layers: 3,
        levels: 2,
        kvs: vec![kv("KTXwriter", b"x\0")],
        ..Spec::default()
    });
    let mut state: u64 = 0x9E37_79B9_7F4A_7C15;
    let mut next = move || {
        state = state.wrapping_mul(6_364_136_223_846_793_005).wrapping_add(1_442_695_040_888_963_407);
        (state >> 33) as u32
    };
    let mut accepted = 0;
    for _ in 0..20_000 {
        let mut g = base.clone();
        let edits = 1 + next() % 4;
        for _ in 0..edits {
            let pos = next() as usize % g.len();
            let v = next();
            match v % 3 {
                0 => g[pos] = (v >> 8) as u8,
                1 => {
                    let p = pos & !3;
                    if p + 4 <= g.len() {
                        put32(&mut g, p, [0, 1, u32::MAX, 0x8000_0000, v >> 4][(v as usize >> 2) % 5]);
                    }
                }
                _ => g.truncate(pos.max(1)),
            }
        }
        if let Ok(k) = Ktx2::parse(&g) {
            accepted += 1;
            assert_eq!(k.images().count() as u32, k.image_count());
        }
    }
    assert!(accepted > 0);
}

#[test]
fn file_too_large_is_reported_not_truncated() {
    // Only the error mapping (allocating 4 GiB in a unit test is not an option). The length is a usize: 2^33 on 64-bit
    // targets, usize::MAX on 32-bit ones (where 2^33 does not fit).
    #[cfg(target_pointer_width = "64")]
    let len = 1usize << 33;
    #[cfg(not(target_pointer_width = "64"))]
    let len = usize::MAX;
    let e = Ktx2Error::FileTooLarge { len };
    assert!(e.to_string().contains("too large"));
}

#[test]
fn legacy_v2_test_files() {
    // `test_files/lake_xuastc_{arith,zstd}.ktx2` (basis_universal tree; scheme 5, 12-byte table, unstriped v2.5-compat streams).
    let dir = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../../test_files");
    // Missing files are a failure, unless explicitly skipped (e.g. a crate copy outside the basis_universal tree).
    if std::env::var_os("XUASTC_DEC_SKIP_TEST_FILES").is_some() {
        eprintln!("legacy_v2_test_files: skipped (XUASTC_DEC_SKIP_TEST_FILES is set)");
        return;
    }
    for name in ["lake_xuastc_arith.ktx2", "lake_xuastc_zstd.ktx2"] {
        let path = dir.join(name);
        let bytes = std::fs::read(&path)
            .unwrap_or_else(|e| panic!("{}: {e} (set XUASTC_DEC_SKIP_TEST_FILES=1 to skip this test)", path.display()));
        let k = Ktx2::parse(&bytes).unwrap();
        assert_eq!(k.supercompression_scheme(), SS_XUASTC_LDR, "{name}");
        assert_eq!(k.image_table_kind(), ImageTableKind::Std);
        assert!(k.warnings().is_empty(), "{name}: {:?}", k.warnings());
        assert_eq!(k.images().count() as u32, k.image_count());
    }
}

#[test]
fn stream_header_check() {
    let f = build(&Spec { chan: CHANNEL_RGBA, levels: 2, ..Spec::default() });
    let k = Ktx2::parse(&f).unwrap();
    assert_eq!(k.check_stream_header(1, true, true).unwrap().len(), 0);
    let w = k.check_stream_header(1, false, false).unwrap();
    assert_eq!(
        w,
        [
            Warning::StreamSrgbMismatch { index: 1, dfd_srgb: true, stream_srgb: false },
            Warning::StreamAlphaMismatch { index: 1, dfd_alpha: true, stream_has_alpha: false },
        ]
    );
    assert_eq!(
        k.check_stream_header(0, true, false).unwrap(),
        [Warning::StreamAlphaMismatch { index: 0, dfd_alpha: true, stream_has_alpha: false }]
    );
    assert!(matches!(k.check_stream_header(2, true, true), Err(Ktx2Error::IndexOutOfRange { level: 2, .. })));
}

#[test]
fn display_messages_are_nonempty() {
    let errs = [
        Ktx2Error::BadIdentifier,
        Ktx2Error::RegionOutOfBounds { region: Region::Level(3), offset: 1, length: 2, file_len: 3 },
        Ktx2Error::ImageOutsideLevel {
            index: 1,
            level: 0,
            slice_byte_offset: 0,
            slice_byte_length: 9,
            level_byte_length: 4,
            within_file: false,
        },
    ];
    for e in errs {
        assert_ne!(e.to_string().len(), 0);
    }
    assert!(Warning::ProfileMismatch { index: 0, profile: 0x203, syntax: 2 }.to_string().contains("variant 2"));
}

#[test]
fn kvd_entry_count_cap_and_duplicates() {
    // C++ BASISU_MAX_KEY_VALUE_ENTRIES = 4096: 4096 unique sorted keys succeed, 4097 fail with KvdTooManyEntries.
    let n = MAX_KEY_VALUE_ENTRIES as usize;
    let mut kvs: Vec<(Vec<u8>, Vec<u8>)> = (0..n).map(|i| (format!("k{i:07}").into_bytes(), Vec::new())).collect();
    let f = build(&Spec { kvs: kvs.clone(), ..Spec::default() });
    let k = Ktx2::parse(&f).unwrap();
    assert_eq!(k.key_values().len(), n);
    assert_eq!(k.warnings().len(), 0);

    // 4096 entries with a duplicate at the last index -> KvdDuplicateKey.
    let mut dup_kvs = kvs.clone();
    dup_kvs[n - 1] = (dup_kvs[5].0.clone(), b"d".to_vec());
    let f_dup = build(&Spec { kvs: dup_kvs, ..Spec::default() });
    let e_dup = parse_err(&f_dup);
    assert!(matches!(e_dup, Ktx2Error::KvdDuplicateKey { index, .. } if index as usize == n - 1), "{e_dup:?}");

    // 4097 entries -> KvdTooManyEntries (checked before duplicate check, matching C++ read_key_values).
    kvs.push((format!("k{n:07}").into_bytes(), Vec::new()));
    let f_over = build(&Spec { kvs, ..Spec::default() });
    let e_over = parse_err(&f_over);
    assert_eq!(e_over, Ktx2Error::KvdTooManyEntries { max_entries: MAX_KEY_VALUE_ENTRIES });
    assert_eq!(e_over.kind(), crate::ErrorKind::LimitExceeded);
}

#[test]
fn kvd_max_entries_non_utf8_and_oom_kind() {
    let n = MAX_KEY_VALUE_ENTRIES as usize;
    let key = |i: usize| vec![0xFF, 1 + (i >> 14) as u8, 1 + ((i >> 7) & 0x7F) as u8, 1 + (i & 0x7F) as u8];
    let mut kvs: Vec<(Vec<u8>, Vec<u8>)> = (0..n).map(|i| (key(i), Vec::new())).collect();
    let f = build(&Spec { kvs: kvs.clone(), ..Spec::default() });
    let k = Ktx2::parse(&f).unwrap();
    assert_eq!(k.key_values().len(), n);
    assert_eq!(k.warnings().len(), n);
    assert_eq!(k.warnings()[n - 1], Warning::KvdKeyNotUtf8 { index: (n - 1) as u32 });
    kvs.push((key(7), Vec::new()));
    let f_over = build(&Spec { kvs, ..Spec::default() });
    assert_eq!(parse_err(&f_over), Ktx2Error::KvdTooManyEntries { max_entries: MAX_KEY_VALUE_ENTRIES });
    assert_eq!(Ktx2Error::OutOfMemory.kind(), crate::ErrorKind::OutOfMemory);
    assert_eq!(crate::DecodeError::Ktx2(Ktx2Error::OutOfMemory).kind(), crate::ErrorKind::OutOfMemory);
}
