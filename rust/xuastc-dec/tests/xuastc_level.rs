// xuastc_level.rs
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

//! Integration tests of the XUASTC LDR stream decoder (`xuastc_dec::xuastc::PreparedLevel`) on real files:
//! the two legacy v2.0 files of `basis_universal/test_files` and the small encodes in `tests/data` (one per syntax 0-5:
//! legacy arith / hybrid / full Zstd, striped arith / hybrid / full Zstd, plus compact 1-stripe primed containers; made
//! with `basisu` from `test_files/bicycle_alpha.qoi`, see `tests/data/README.md`).
//!
//! The golden hashes pin the decoded logical blocks; they were taken after C++ differential cross-checks showed
//! these exact blocks equal to the C++ decoder's (every integer field; the DCT weights too, scalar IDCT order). The
//! cross-check, not these hashes, is the proof of correctness: the hashes guard against regressions.
#![allow(clippy::many_single_char_names, clippy::format_push_string)]

use xuastc_dec::astc_helpers::{LogAstcBlock, get_num_cem_values, pack_astc_block_xuastc_ldr};
use xuastc_dec::ktx2::Ktx2;
use xuastc_dec::xuastc::{BlockMeta, BlockSink, DecodedLevel, ExpectedLayout, LevelInfo, PreparedLevel, XuastcError};

/// Validates a level stream and returns its facts.
fn inspect_level(d: &[u8]) -> Result<LevelInfo, XuastcError> {
    PreparedLevel::new(d, None, None).map(|p| *p.info())
}

/// Validates and decodes a level stream to logical blocks on up to `threads` threads.
fn decode(d: &[u8], expect: Option<&ExpectedLayout>, threads: u32) -> Result<DecodedLevel, XuastcError> {
    PreparedLevel::new(d, expect, None)?.decode_blocks(threads)
}

fn data_path(name: &str) -> std::path::PathBuf {
    let base = std::path::Path::new(env!("CARGO_MANIFEST_DIR"));
    if name.starts_with("lake_xuastc_") {
        base.join("../../test_files").join(name)
    } else {
        base.join("tests/data").join(name)
    }
}

/// (file, syntax of image 0, golden FNV-1a 64 of every image's meaningful block fields)
const FILES: [(&str, u8, u64); 10] = [
    ("lake_xuastc_arith.ktx2", 0, 0x0876_40A7_7B49_6D89),
    ("lake_xuastc_zstd.ktx2", 2, 0xCDD9_F2D2_AD66_296E),
    ("l_arith_12x12_alpha_legacy.ktx2", 0, 0xFAD7_320B_6C27_73B8),
    ("l_hybrid_12x12_alpha_legacy.ktx2", 1, 0xFAD7_320B_6C27_73B8),
    ("l_zstd_12x12_alpha_legacy.ktx2", 2, 0xFAD7_320B_6C27_73B8),
    ("s_arith_6x5_q50_stripes.ktx2", 3, 0xFC21_B8AF_1D6B_C4CF),
    ("s_hybrid_6x5_q50_stripes.ktx2", 4, 0x5A28_A821_B972_6D33),
    ("s_zstd_6x5_q50_stripes.ktx2", 5, 0x5A28_A821_B972_6D33),
    ("c_arith_8x8_mips_primed.ktx2", 3, 0xA5D9_0DAE_E2E1_2F5C),
    ("c_hybrid_8x8_primed.ktx2", 4, 0xCC44_1F16_5398_D826),
];

fn fnv(h: &mut u64, b: &[u8]) {
    for &x in b {
        *h ^= u64::from(x);
        *h = h.wrapping_mul(0x0000_0100_0000_01B3);
    }
}

/// Hashes the fields a decoder must reproduce (the same set the cross-check compares).
fn hash_block(h: &mut u64, b: &LogAstcBlock) {
    fnv(h, &[u8::from(b.solid_color_flag_ldr), u8::from(b.dual_plane), b.grid_width, b.grid_height]);
    if b.solid_color_flag_ldr {
        for c in b.solid_color {
            fnv(h, &c.to_le_bytes());
        }
        return;
    }
    fnv(h, &[b.weight_ise_range, b.endpoint_ise_range, b.color_component_selector, b.num_partitions]);
    fnv(h, &b.partition_id.to_le_bytes());
    fnv(h, &b.color_endpoint_modes);
    let ne = get_num_cem_values(u32::from(b.color_endpoint_modes[0])) as usize * usize::from(b.num_partitions);
    fnv(h, &b.endpoints[..ne]);
    let nw = usize::from(b.grid_width) * usize::from(b.grid_height) * if b.dual_plane { 2 } else { 1 };
    fnv(h, &b.weights[..nw]);
}

fn expected(img: &xuastc_dec::ktx2::Image<'_>) -> ExpectedLayout {
    ExpectedLayout {
        block_width: img.block_width,
        block_height: img.block_height,
        num_blocks_x: img.blocks_x,
        num_blocks_y: img.blocks_y,
    }
}

struct Collect(Vec<(u32, u32, LogAstcBlock, BlockMeta)>);

impl BlockSink for Collect {
    fn put(&mut self, bx: u32, by: u32, blk: &LogAstcBlock, meta: BlockMeta) -> Result<(), XuastcError> {
        self.0.push((bx, by, *blk, meta));
        Ok(())
    }
}

#[test]
fn decode_real_files_serial_parallel_sink_astc() {
    let mut report = String::new();
    for (name, syntax, golden) in FILES {
        let d = std::fs::read(data_path(name)).unwrap_or_else(|e| panic!("{name}: {e}"));
        let k = Ktx2::parse(&d).unwrap();
        let mut h = 0xCBF2_9CE4_8422_2325u64;
        for img in k.images() {
            let e = expected(&img);
            let info = inspect_level(img.data).unwrap();
            if img.index == 0 {
                assert_eq!(info.syntax, syntax, "{name}");
            }
            let ser = decode(img.data, Some(&e), 1).unwrap();
            let par = decode(img.data, Some(&e), 0).unwrap();
            assert_eq!(ser.info, par.info);
            assert_eq!(ser.meta, par.meta);
            assert!(ser.blocks.iter().zip(&par.blocks).all(|(a, b)| a == b && a.weights == b.weights));
            // One sink per stripe, serially: every block once, in decode order.
            let prep = PreparedLevel::new(img.data, Some(&e), None).unwrap();
            assert_eq!(*prep.info(), ser.info);
            let mut sinks: Vec<Collect> = prep.stripe_rows().iter().map(|_| Collect(Vec::new())).collect();
            prep.decode_with_sinks(1, &mut sinks).unwrap();
            let c: Vec<_> = sinks.into_iter().flat_map(|s| s.0).collect();
            assert_eq!(c.len(), ser.blocks.len());
            for (bx, by, blk, meta) in &c {
                let i = *by as usize * ser.info.num_blocks_x as usize + *bx as usize;
                assert_eq!(*blk, ser.blocks[i]);
                assert_eq!(*meta, ser.meta[i]);
            }
            for b in &ser.blocks {
                pack_astc_block_xuastc_ldr(b).unwrap();
                hash_block(&mut h, b);
            }
            // a wrong expected layout is R11
            let mut bad = e;
            bad.num_blocks_x += 1;
            assert!(matches!(decode(img.data, Some(&bad), 1), Err(XuastcError::Ktx2Mismatch { .. })));
        }
        report.push_str(&format!("(\"{name}\", {syntax}, 0x{h:016X}),\n"));
        if golden != 0 {
            assert_eq!(h, golden, "{name}: decoded blocks changed (hash 0x{h:016X})");
        }
    }
    println!("{report}");
}

/// Seeded corruptions of every image stream: the decoder must return (Ok or Err), never panic, and serial and
/// parallel decoding must agree on accept / reject and on the blocks.
#[test]
fn corrupted_streams_never_panic() {
    let mut x = 0x1234_5678_9ABC_DEF1u64;
    let mut next = move || {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        x
    };
    let mut accepted = 0u32;
    let mut rejected = 0u32;
    for (name, _, _) in FILES {
        let d = std::fs::read(data_path(name)).unwrap();
        let k = Ktx2::parse(&d).unwrap();
        for img in k.images() {
            let e = expected(&img);
            for it in 0..150 {
                let mut s = img.data.to_vec();
                #[allow(clippy::cast_possible_truncation)]
                match it % 4 {
                    0 => {
                        let i = (next() as usize) % s.len();
                        s[i] ^= 1 << (next() % 8);
                    }
                    1 => s.truncate((next() as usize) % s.len()),
                    2 => {
                        let i = (next() as usize) % s.len().min(64);
                        s[i] = next() as u8;
                    }
                    _ => {
                        for _ in 0..4 {
                            let i = (next() as usize) % s.len();
                            s[i] = next() as u8;
                        }
                    }
                }
                let a = decode(&s, Some(&e), 1);
                let b = decode(&s, Some(&e), 0);
                match (&a, &b) {
                    (Ok(x), Ok(y)) => {
                        accepted += 1;
                        assert!(x.blocks.iter().zip(&y.blocks).all(|(p, q)| p == q));
                    }
                    (Err(_), Err(_)) => rejected += 1,
                    _ => panic!("{name}: serial / parallel verdicts differ: {:?} vs {:?}", a.err(), b.err()),
                }
            }
        }
    }
    println!("corrupted streams: {accepted} accepted, {rejected} rejected");
    assert!(rejected > 0);
}

#[test]
fn rejects_basic_garbage() {
    assert_eq!(inspect_level(&[]).unwrap_err(), XuastcError::Empty);
    assert_eq!(inspect_level(&[6]).unwrap_err(), XuastcError::InvalidSyntax { syntax: 6 });
    assert_eq!(inspect_level(&[0, 1, 2]).unwrap_err(), XuastcError::ArithDataTooSmall);
    assert_eq!(inspect_level(&[1; 10]).unwrap_err(), XuastcError::LegacyHybridLayout);
    assert_eq!(inspect_level(&[2; 10]).unwrap_err(), XuastcError::LegacyZstdLayout);
    assert_eq!(inspect_level(&[3, 0x53, 2, 0]).unwrap_err(), XuastcError::StripedHeader);
    assert_eq!(inspect_level(&[3, 0x54, 1, 0]).unwrap_err(), XuastcError::StripedHeader); // 1 stripe needs priming
    assert_eq!(inspect_level(&[3, 0x54, 2, 2]).unwrap_err(), XuastcError::StripedHeader); // unknown flag
    assert_eq!(inspect_level(&[5, 0x54, 17]).unwrap_err(), XuastcError::StripedHeader);
    assert_eq!(inspect_level(&[4, 0x54, 2, 0]).unwrap_err(), XuastcError::StripedTables);
}
