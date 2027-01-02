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

//! C++ oracle golden vectors for `GridWeightDct` covering all 87 valid ASTC `(gw, gh)` weight-grid dimensions
//! plus DC-only, dual-plane plane-1, and run-overflow reject edge cases: `golden_idct_cpp.txt` is generated
//! directly by the C++ transcoder oracle and verifies 0-ULP bit-exact `f32` IDCT outputs and final weights.

use std::collections::BTreeSet;
use xuastc_dec::xuastc::dct::{DctCoeff, DctPlaneParams, DctSyms, DctTrace, GridWeightDct, compute_level_scale};

const GOLDEN: &str = include_str!("golden_idct_cpp.txt");

fn hex_vec(s: &str) -> Vec<u8> {
    assert_eq!(s.len() % 2, 0, "odd hex length: {s}");
    let b = s.as_bytes();
    let mut out = Vec::with_capacity(s.len() / 2);
    for i in 0..s.len() / 2 {
        let hi = char::from(b[i * 2]).to_digit(16).expect("hex digit");
        let lo = char::from(b[i * 2 + 1]).to_digit(16).expect("hex digit");
        #[allow(clippy::cast_possible_truncation)]
        out.push(((hi << 4) | lo) as u8);
    }
    out
}

#[test]
fn matches_cpp_idct_0_ulp_all_87_grids() {
    let mut grids = BTreeSet::new();
    let mut total_records = 0usize;

    for (line_no, raw_line) in GOLDEN.lines().enumerate() {
        let line = raw_line.trim();
        if line.is_empty() || line.starts_with('#') {
            continue;
        }
        let cols: Vec<&str> = line.split_whitespace().collect();
        assert_eq!(cols.len(), 15, "line {}: bad column count", line_no + 1);

        let bw: u32 = cols[0].parse().expect("bw");
        let bh: u32 = cols[1].parse().expect("bh");
        let gw: u32 = cols[2].parse().expect("gw");
        let gh: u32 = cols[3].parse().expect("gh");
        let dual = cols[4] == "1";
        let plane: u32 = cols[5].parse().expect("plane");
        let wrange: u32 = cols[6].parse().expect("wrange");
        let int_q: u32 = cols[7].parse().expect("int_q");
        let span_bits = u32::from_str_radix(cols[8], 16).expect("span_bits");
        let dc_sym: u32 = cols[9].parse().expect("dc_sym");
        let coeffs: Vec<DctCoeff> = if cols[10] == "-" {
            Vec::new()
        } else {
            cols[10]
                .split(',')
                .map(|pair| {
                    let (r, c) = pair.split_once(':').expect("r:c");
                    DctCoeff { num_zeros: r.parse().expect("run"), coeff: c.parse().expect("coeff") }
                })
                .collect()
        };
        let want_ok = cols[11] == "1";
        let want_level_scale_bits = u32::from_str_radix(cols[12], 16).expect("level_scale_bits");

        #[allow(clippy::cast_precision_loss)]
        let q = (int_q as f32) / 2.0;
        let span_len = f32::from_bits(span_bits);
        assert_eq!(
            compute_level_scale(q, span_len, wrange).expect("valid weight range").to_bits(),
            want_level_scale_bits,
            "line {}: level_scale f32 bits mismatch",
            line_no + 1
        );

        let dct = GridWeightDct::new(bw, bh).expect("valid block size");
        let params = DctPlaneParams {
            grid_width: gw,
            grid_height: gh,
            dual_plane: dual,
            plane_index: plane,
            weight_ise_range: wrange,
            span_len,
        };
        let syms = DctSyms { dc_sym, coeffs: &coeffs };
        let stride = if dual { 2 } else { 1 };
        let mut weights = [0xEEu8; 64];
        let mut trace = DctTrace::default();
        let res = dct.decode_block_weights_traced(q, &params, &syms, &mut weights, Some(&mut trace));

        assert_eq!(res.is_ok(), want_ok, "line {}: verdict mismatch", line_no + 1);
        if want_ok {
            let n = (gw * gh) as usize;
            let want_vals = hex_vec(cols[13]);
            assert_eq!(want_vals.len(), n);
            let idct_raw = hex_vec(cols[14]);
            assert_eq!(idct_raw.len(), n * 4);

            assert_eq!(
                trace.level_scale.to_bits(),
                want_level_scale_bits,
                "line {}: trace level_scale mismatch",
                line_no + 1
            );
            for i in 0..n {
                let got_w = weights[i * stride + plane as usize];
                assert_eq!(
                    got_w,
                    want_vals[i],
                    "line {} ({bw}x{bh} grid {gw}x{gh}): weight[{i}] mismatch",
                    line_no + 1
                );
                let want_bits = u32::from_be_bytes([
                    idct_raw[i * 4],
                    idct_raw[i * 4 + 1],
                    idct_raw[i * 4 + 2],
                    idct_raw[i * 4 + 3],
                ]);
                assert_eq!(
                    trace.idct[i].to_bits(),
                    want_bits,
                    "line {} ({bw}x{bh} grid {gw}x{gh}): idct[{i}] f32 bits mismatch (got {:08x}, want {:08x})",
                    line_no + 1,
                    trace.idct[i].to_bits(),
                    want_bits
                );
            }
            if !coeffs.is_empty() {
                grids.insert((gw, gh));
            }
        }
        total_records += 1;
    }

    assert_eq!(grids.len(), 87, "expected all 87 valid ASTC (gw, gh) weight-grid dimensions");
    assert_eq!(total_records, 102, "expected 102 IDCT golden records");
}
