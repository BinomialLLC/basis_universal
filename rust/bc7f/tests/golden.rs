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

//! C++ oracle golden vectors for `bc7f` / `bc7u`: `golden_cpp.txt` is generated directly by the C++ transcoder oracle
//! from the frozen `transcoder/` oracle and shared with the C# port.

use bc7f::ColorRgba;
use bc7f::bc7f::{
    fast_pack_bc7_auto_rgb, fast_pack_bc7_auto_rgba, fast_pack_bc7_rgba_analytical,
    fast_pack_bc7_rgba_partial_analytical,
};
use bc7f::bc7u::{LogBc7Block, pack_bc7, unpack_bc7, unpack_bc7_log, unpack_bc7_log_to_pixels};

const GOLDEN: &str = include_str!("golden_cpp.txt");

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

fn to_pixels(raw: &[u8; 64]) -> [ColorRgba; 16] {
    let mut px = [[0u8; 4]; 16];
    for (i, p) in px.iter_mut().enumerate() {
        *p = [raw[i * 4], raw[i * 4 + 1], raw[i * 4 + 2], raw[i * 4 + 3]];
    }
    px
}

fn from_pixels(px: &[ColorRgba; 16]) -> [u8; 64] {
    let mut out = [0u8; 64];
    for (i, p) in px.iter().enumerate() {
        out[i * 4..i * 4 + 4].copy_from_slice(p);
    }
    out
}

#[test]
fn matches_cpp_bc7f_and_bc7u_goldens() {
    let mut dec_count = 0usize;
    let mut enc_count = 0usize;

    for (line_no, raw_line) in GOLDEN.lines().enumerate() {
        let line = raw_line.trim();
        if line.is_empty() || line.starts_with('#') {
            continue;
        }
        let cols: Vec<&str> = line.split_whitespace().collect();
        match cols.first().copied() {
            Some("DEC") => {
                assert_eq!(cols.len(), 9, "line {}: bad DEC column count", line_no + 1);
                let blk = hex_bytes::<16>(cols[1]);
                let want_ok = cols[2] == "1";
                let want_px = hex_bytes::<64>(cols[3]);
                let want_ok2 = cols[4] == "1";
                let want_ok3 = cols[5] == "1";
                let want_phys2 = hex_bytes::<16>(cols[6]);
                let want_ok4 = cols[7] == "1";
                let want_px2 = hex_bytes::<64>(cols[8]);

                let mut px = [[0u8; 4]; 16];
                let ok = unpack_bc7(&blk, &mut px);
                assert_eq!(ok, want_ok, "line {}: unpack_bc7 ok mismatch", line_no + 1);
                if ok {
                    assert_eq!(from_pixels(&px), want_px, "line {}: unpack_bc7 pixels mismatch", line_no + 1);
                }

                let mut log = LogBc7Block::default();
                let ok2 = unpack_bc7_log(&blk, &mut log);
                assert_eq!(ok2, want_ok2, "line {}: unpack_bc7_log ok mismatch", line_no + 1);
                if ok2 {
                    let mut phys2 = [0u8; 16];
                    let ok3 = pack_bc7(&log, &mut phys2);
                    assert_eq!(ok3, want_ok3, "line {}: pack_bc7 ok mismatch", line_no + 1);
                    if ok3 {
                        assert_eq!(phys2, want_phys2, "line {}: pack_bc7 bytes mismatch", line_no + 1);
                    }
                    let mut px2 = [[0u8; 4]; 16];
                    let ok4 = unpack_bc7_log_to_pixels(&log, &mut px2);
                    assert_eq!(ok4, want_ok4, "line {}: unpack_bc7_log_to_pixels ok mismatch", line_no + 1);
                    if ok4 {
                        assert_eq!(
                            from_pixels(&px2),
                            want_px2,
                            "line {}: unpack_bc7_log_to_pixels bytes mismatch",
                            line_no + 1
                        );
                    }
                }
                dec_count += 1;
            }
            Some("ENC") => {
                assert_eq!(cols.len(), 10, "line {}: bad ENC column count", line_no + 1);
                let px = to_pixels(&hex_bytes::<64>(cols[1]));
                let flags = u32::from_str_radix(cols[2], 16).expect("flags hex");
                let want_rgba = hex_bytes::<16>(cols[3]);
                let want_rgba_ret = u32::from_str_radix(cols[4], 16).expect("rgba ret hex");
                let want_rgb = hex_bytes::<16>(cols[5]);
                let want_rgb_ret = u32::from_str_radix(cols[6], 16).expect("rgb ret hex");
                let want_ana = hex_bytes::<16>(cols[7]);
                let want_pa = hex_bytes::<16>(cols[8]);
                let want_pa_ret = u32::from_str_radix(cols[9], 16).expect("pa ret hex");

                let mut blk = [0u8; 16];
                let r1 = fast_pack_bc7_auto_rgba(&mut blk, &px, flags);
                assert_eq!((blk, r1), (want_rgba, want_rgba_ret), "line {}: auto_rgba mismatch", line_no + 1);

                let mut rgb_px = px;
                for p in &mut rgb_px {
                    p[3] = 255;
                }
                blk = [0u8; 16];
                let r2 = fast_pack_bc7_auto_rgb(&mut blk, &rgb_px, flags);
                assert_eq!((blk, r2), (want_rgb, want_rgb_ret), "line {}: auto_rgb mismatch", line_no + 1);

                blk = [0u8; 16];
                fast_pack_bc7_rgba_analytical(&mut blk, &px, flags);
                assert_eq!(blk, want_ana, "line {}: rgba_analytical mismatch", line_no + 1);

                blk = [0u8; 16];
                let r4 = fast_pack_bc7_rgba_partial_analytical(&mut blk, &px, flags);
                assert_eq!((blk, r4), (want_pa, want_pa_ret), "line {}: rgba_partial_analytical mismatch", line_no + 1);

                enc_count += 1;
            }
            other => panic!("line {}: unexpected record kind {other:?}", line_no + 1),
        }
    }

    assert_eq!(dec_count, 64, "expected 64 DEC golden records");
    assert_eq!(enc_count, 272, "expected 272 ENC golden records");
}
