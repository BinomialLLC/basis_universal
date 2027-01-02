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

//! Anti-drift guard against the frozen C++ `transcoder/` oracle: hashes the watched C++ files (LF-normalized
//! SHA-256) and compares them to `rust/PORT_SYNC.json`. Skips gracefully only when `../../transcoder` is absent
//! (e.g. a standalone packaged crate outside the monorepo).

use std::path::Path;

const PORT_SYNC_JSON: &str = include_str!("../../PORT_SYNC.json");

#[allow(clippy::unreadable_literal, clippy::many_single_char_names)]
fn sha256_hex(data: &[u8]) -> String {
    const K: [u32; 64] = [
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98,
        0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
        0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8,
        0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
        0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819,
        0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
        0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
        0xc67178f2,
    ];
    let mut h: [u32; 8] =
        [0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19];
    let bit_len = (data.len() as u64) * 8;
    let mut msg = Vec::with_capacity(data.len() + 72);
    msg.extend_from_slice(data);
    msg.push(0x80);
    while (msg.len() % 64) != 56 {
        msg.push(0);
    }
    msg.extend_from_slice(&bit_len.to_be_bytes());

    for chunk in msg.chunks_exact(64) {
        let mut w = [0u32; 64];
        for i in 0..16 {
            w[i] = u32::from_be_bytes([chunk[i * 4], chunk[i * 4 + 1], chunk[i * 4 + 2], chunk[i * 4 + 3]]);
        }
        for i in 16..64 {
            let s0 = w[i - 15].rotate_right(7) ^ w[i - 15].rotate_right(18) ^ (w[i - 15] >> 3);
            let s1 = w[i - 2].rotate_right(17) ^ w[i - 2].rotate_right(19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16].wrapping_add(s0).wrapping_add(w[i - 7]).wrapping_add(s1);
        }
        let [mut a, mut b, mut c, mut d, mut e, mut f, mut g, mut hh] = h;
        for i in 0..64 {
            let s1 = e.rotate_right(6) ^ e.rotate_right(11) ^ e.rotate_right(25);
            let ch = (e & f) ^ ((!e) & g);
            let t1 = hh.wrapping_add(s1).wrapping_add(ch).wrapping_add(K[i]).wrapping_add(w[i]);
            let s0 = a.rotate_right(2) ^ a.rotate_right(13) ^ a.rotate_right(22);
            let maj = (a & b) ^ (a & c) ^ (b & c);
            let t2 = s0.wrapping_add(maj);
            hh = g;
            g = f;
            f = e;
            e = d.wrapping_add(t1);
            d = c;
            c = b;
            b = a;
            a = t1.wrapping_add(t2);
        }
        for (dst, add) in h.iter_mut().zip([a, b, c, d, e, f, g, hh]) {
            *dst = dst.wrapping_add(add);
        }
    }

    let mut out = String::with_capacity(64);
    for word in h {
        use core::fmt::Write as _;
        write!(out, "{word:08x}").expect("hex format");
    }
    out
}

fn normalize_lf(raw: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(raw.len());
    let mut i = 0;
    while i < raw.len() {
        if raw[i] == b'\r' && raw.get(i + 1) == Some(&b'\n') {
            out.push(b'\n');
            i += 2;
        } else {
            out.push(raw[i]);
            i += 1;
        }
    }
    out
}

/// Minimal parser for `PORT_SYNC.json`'s `watched_files` entries (zero external crate dependencies).
fn parse_watched_files(json: &str) -> Vec<(String, usize, String)> {
    let mut entries = Vec::new();
    let mut cur_path: Option<String> = None;
    let mut cur_bytes: Option<usize> = None;
    for raw_line in json.lines() {
        let line = raw_line.trim();
        if line.starts_with("\"transcoder/") && line.ends_with('{') {
            let end = line[1..].find('"').expect("closing quote") + 1;
            cur_path = Some(line[1..end].to_owned());
            cur_bytes = None;
        } else if let Some(rest) = line.strip_prefix("\"bytes_lf\":") {
            let val = rest.trim().trim_end_matches(',');
            cur_bytes = Some(val.parse().expect("bytes_lf"));
        } else if let Some(rest) = line.strip_prefix("\"sha256_lf\":") {
            let hash = rest.trim().trim_end_matches(',').trim_matches('"').to_owned();
            let path = cur_path.take().expect("path before sha256_lf");
            let bytes = cur_bytes.take().expect("bytes_lf before sha256_lf");
            entries.push((path, bytes, hash));
        }
    }
    entries
}

#[test]
fn cpp_oracle_files_match_port_sync() {
    let entries = parse_watched_files(PORT_SYNC_JSON);
    assert_eq!(entries.len(), 12, "PORT_SYNC.json must list 12 watched C++ oracle files");

    let repo_root = Path::new(env!("CARGO_MANIFEST_DIR")).join("../..");
    if !repo_root.join("transcoder/basisu_transcoder.cpp").is_file() {
        // Standalone crate build outside the basis_universal monorepo.
        return;
    }

    let mut diffs = Vec::new();
    for (rel, want_bytes, want_sha) in entries {
        let full = repo_root.join(&rel);
        let raw = std::fs::read(&full).unwrap_or_else(|e| panic!("failed to read {}: {e}", full.display()));
        let norm = normalize_lf(&raw);
        let got_sha = sha256_hex(&norm);
        if norm.len() != want_bytes || got_sha != want_sha {
            diffs.push(format!(
                "{rel}: got {got_sha} ({} B), PORT_SYNC.json pins {want_sha} ({want_bytes} B)",
                norm.len()
            ));
        }
    }
    assert!(
        diffs.is_empty(),
        "C++ oracle changed since last port sync — review & port changes to rust/ and csharp/, then update rust/PORT_SYNC.json:\n{}",
        diffs.join("\n")
    );
}
