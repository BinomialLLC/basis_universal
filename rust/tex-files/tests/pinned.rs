// pinned.rs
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

//! The `basisu_pack` writers against real `basisu_pack` output: `tests/data/pack_1x1_bc7.{dds,ktx2}` and
//! `pack_1x1_bc7_yflip_linear.ktx2` were written by `basisu_pack` v2.60.0 (x64 Release, built from this tree) from a
//! generated 1x1 RGBA PNG (200, 100, 50, 128):
//!
//! ```text
//! basisu_pack -format BC7 -output_file pack_1x1_bc7.dds px1.png
//! basisu_pack -format BC7 -ktx2_no_zstandard -output_file pack_1x1_bc7.ktx2 px1.png
//! basisu_pack -format BC7 -ktx2_no_zstandard -y_flip -linear -output_file pack_1x1_bc7_yflip_linear.ktx2 px1.png
//! ```
//!
//! The block bytes are taken from those files; the writers must rebuild every other byte.

use tex_files::dds::pack_dds_file;
use tex_files::ktx2::{Ktx2BlockFormat, ktx2_file};

fn data(name: &str) -> Vec<u8> {
    std::fs::read(std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("tests/data").join(name)).unwrap()
}

fn u32_at(b: &[u8], ofs: usize) -> u32 {
    u32::from_le_bytes(b[ofs..ofs + 4].try_into().unwrap())
}

fn u64_at(b: &[u8], ofs: usize) -> usize {
    usize::try_from(u64::from_le_bytes(b[ofs..ofs + 8].try_into().unwrap())).unwrap()
}

/// The key/value entries of a `.ktx2` file, in file order.
fn kv_entries(file: &[u8]) -> Vec<(Vec<u8>, Vec<u8>)> {
    let (ofs, len) = (u32_at(file, 56) as usize, u32_at(file, 60) as usize);
    let kvd = &file[ofs..ofs + len];
    let mut out = Vec::new();
    let mut pos = 0;
    while pos < kvd.len() {
        let len = u32_at(kvd, pos) as usize;
        let entry = &kvd[pos + 4..pos + 4 + len];
        let key_end = entry.iter().position(|&b| b == 0).unwrap();
        out.push((entry[..key_end].to_vec(), entry[key_end + 1..].to_vec()));
        pos += 4 + len.next_multiple_of(4);
    }
    out
}

#[test]
fn dds_1x1_bc7_equals_basisu_pack() {
    let want = data("pack_1x1_bc7.dds");
    assert_eq!(want.len(), 148 + 16);
    let got = pack_dds_file(1, 1, true, &want[148..]).unwrap();
    assert_eq!(got, want);
}

#[test]
fn ktx2_1x1_bc7_equals_basisu_pack() {
    for (name, srgb, flip) in [("pack_1x1_bc7.ktx2", true, false), ("pack_1x1_bc7_yflip_linear.ktx2", false, true)] {
        let want = data(name);
        let ofs = u64_at(&want, 80);
        let blocks = &want[ofs..ofs + 16];
        assert_eq!(want.len(), ofs + 16, "{name}");
        // With basisu_pack's own writer string the file is byte-identical.
        let same = ktx2_file(Ktx2BlockFormat::Bc7, 1, 1, srgb, true, flip, "basisu_pack v2.60.0", blocks).unwrap();
        assert_eq!(same, want, "{name}");
        // With another writer string, only the KTXwriter value and what it shifts differ: kvdByteLength, the level
        // offset (and so the padding before the level).
        let ours = ktx2_file(Ktx2BlockFormat::Bc7, 1, 1, srgb, true, flip, "rt-pack v0.1.0", blocks).unwrap();
        assert_eq!(ours[..60], want[..60], "{name}: identifier, header, dfd/kvd offsets");
        assert_eq!(ours[64..80], want[64..80], "{name}: sgd");
        assert_eq!(ours[88..148], want[88..148], "{name}: level lengths, DFD");
        let (ko, kw) = (kv_entries(&ours), kv_entries(&want));
        let strip = |v: &[(Vec<u8>, Vec<u8>)]| v.iter().filter(|e| e.0 != b"KTXwriter").cloned().collect::<Vec<_>>();
        assert_eq!(strip(&ko), strip(&kw), "{name}: every key but KTXwriter");
        assert_eq!(
            ko.iter().map(|e| e.0.clone()).collect::<Vec<_>>(),
            kw.iter().map(|e| e.0.clone()).collect::<Vec<_>>()
        );
        let o_ofs = u64_at(&ours, 80);
        assert_eq!(o_ofs % 16, 0);
        assert_eq!(&ours[o_ofs..], blocks, "{name}: level data");
    }
}
