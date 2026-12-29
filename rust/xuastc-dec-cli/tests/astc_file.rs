// astc_file.rs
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

//! The library's `.astc` output checked with the shared `.astc` reader / writer (`tex_files::astc_file`). This test moved
//! here from `astc_file.rs` with the module (tex-files has no dependencies, so it can't use `xuastc_dec` itself).

use tex_files::astc_file::AstcFile;

/// The library's `.astc` output (`AstcImage::to_astc_file`; `unpack` writes `try_to_astc_file`'s identical bytes) is a valid file for this
/// reader, with the image's sizes, and equals this module's writer byte for byte.
#[test]
fn library_astc_output_round_trips() {
    let p =
        std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../xuastc-dec/tests/data/c_arith_8x8_mips_primed.ktx2");
    let data = std::fs::read(&p).unwrap();
    let dec = xuastc_dec::Decoder::new(&data).unwrap();
    let mut n = 0;
    for (l, y, f) in dec.image_ids() {
        let img = dec.decode_astc(l, y, f, &xuastc_dec::DecodeParams::new()).unwrap();
        let bytes = img.to_astc_file();
        assert_eq!(img.try_to_astc_file().unwrap(), bytes, "the fallible path unpack uses gives the same bytes");
        let a = AstcFile::parse(&bytes).unwrap();
        assert_eq!((a.block_width(), a.block_height()), (8, 8));
        let mine = AstcFile::new(8, 8, img.width, img.height, img.blocks.clone()).unwrap().to_bytes();
        assert_eq!(bytes, mine, "level {l}");
        n += 1;
    }
    assert_eq!(n, 9);
}
