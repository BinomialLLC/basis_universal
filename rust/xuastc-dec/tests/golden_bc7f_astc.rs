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

//! C++ oracle golden vectors for `bc7f_astc` (`fast_pack_astc` and `fast_pack_astc_from_bc7`):
//! `golden_bc7f_astc_cpp.txt` is generated directly by the C++ transcoder oracle and shared with the C# port.

use xuastc_dec::bc7f_astc::{fast_pack_astc, fast_pack_astc_from_bc7};

const GOLDEN: &str = include_str!("golden_bc7f_astc_cpp.txt");

fn hex_bytes<const N: usize>(s: &str) -> [u8; N] {
    assert_eq!(s.len(), N * 2, "bad hex length for {N} bytes: {s}");
    let mut out = [0u8; N];
    let b = s.as_bytes();
    for i in 0..N {
        let hi = char::from(b[i * 2]).to_digit(16).expect("hex digit");
        let lo = char::from(b[i * 2 + 1]).to_digit(16).expect("hex digit");
        #[allow(clippy::cast_possible_truncation)]
        {
            out[i] = ((hi << 4) | lo) as u8;
        }
    }
    out
}

#[test]
fn matches_cpp_bc7f_astc_goldens() {
    let mut px_count = 0usize;
    let mut bc7_count = 0usize;

    for (line_no, raw_line) in GOLDEN.lines().enumerate() {
        let line = raw_line.trim();
        if line.is_empty() || line.starts_with('#') {
            continue;
        }
        let cols: Vec<&str> = line.split_whitespace().collect();
        assert_eq!(cols.len(), 5, "line {}: bad column count", line_no + 1);
        let flags = u32::from_str_radix(cols[2], 16).expect("flags hex");
        let want_ok = cols[3] == "1";
        let want_astc = hex_bytes::<16>(cols[4]);

        match cols.first().copied() {
            Some("PX") => {
                let raw = hex_bytes::<64>(cols[1]);
                let mut px = [[0u8; 4]; 16];
                for (i, p) in px.iter_mut().enumerate() {
                    *p = [raw[i * 4], raw[i * 4 + 1], raw[i * 4 + 2], raw[i * 4 + 3]];
                }
                let mut astc = [0u8; 16];
                let ok = fast_pack_astc(&mut astc, &px, flags);
                assert_eq!((ok, astc), (want_ok, want_astc), "line {}: fast_pack_astc(px) mismatch", line_no + 1);
                px_count += 1;
            }
            Some("BC7") => {
                let bc7 = hex_bytes::<16>(cols[1]);
                let mut astc = [0u8; 16];
                let ok = fast_pack_astc_from_bc7(&mut astc, &bc7, flags);
                assert_eq!((ok, astc), (want_ok, want_astc), "line {}: fast_pack_astc_from_bc7 mismatch", line_no + 1);
                bc7_count += 1;
            }
            other => panic!("line {}: unexpected record kind {other:?}", line_no + 1),
        }
    }

    assert_eq!(px_count, 192, "expected 192 PX golden records");
    assert_eq!(bc7_count, 192, "expected 192 BC7 golden records");
}
