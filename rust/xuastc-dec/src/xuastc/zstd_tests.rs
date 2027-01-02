// zstd_tests.rs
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

//! Unit tests of `xuastc::zstd`: round trips of stored frames (made offline with Python's `compression.zstd`, see
//! `tests/data/README.md`, and one real XUASTC side section), checksum verification, the output cap, the declared
//! content size rules (incl. the C++ zstd study streams, `tests/data/zstd/study`), and never panicking on bad input.

use super::*;

/// A real XUASTC Zstd side section (KTX2 corpus): one compressed block with 4-stream Huffman literals and sequences.
/// 204 bytes -> 508 bytes; [`fnv`] of the output from the C zstd reference run of the ruzstd study.
#[rustfmt::skip]
const REAL: [u8; 204] = [
    0x28, 0xB5, 0x2F, 0xFD, 0x60, 0xFC, 0x00, 0x15, 0x06, 0x00, 0x26, 0xD3, 0x1D, 0x0F, 0xA0, 0x17,
    0x24, 0x8D, 0x01, 0xFF, 0xFF, 0x79, 0x81, 0x58, 0xDB, 0xC8, 0x96, 0x32, 0x05, 0x18, 0x00, 0x17,
    0x00, 0x1A, 0x00, 0x59, 0x05, 0x83, 0xF3, 0x2E, 0x20, 0xE4, 0x42, 0x92, 0x9A, 0x17, 0x5E, 0x0F,
    0x20, 0x93, 0x7C, 0xA6, 0x20, 0xE7, 0xA7, 0x00, 0xBF, 0x17, 0x1A, 0x37, 0x97, 0x12, 0x83, 0xB3,
    0x5F, 0x88, 0x7C, 0xB7, 0x0B, 0x5D, 0xA6, 0x54, 0x72, 0xA1, 0x20, 0x4F, 0xF5, 0x82, 0xAE, 0xE2,
    0x2E, 0x67, 0x09, 0xB3, 0x9A, 0xFD, 0x22, 0xC0, 0x30, 0x81, 0xF1, 0x4B, 0xA2, 0x90, 0x15, 0x4D,
    0x37, 0xB2, 0x81, 0x41, 0xE6, 0x45, 0x4F, 0x15, 0x66, 0xF9, 0x00, 0x0E, 0x4B, 0x16, 0x31, 0x53,
    0xCD, 0x22, 0xBD, 0x5C, 0x84, 0xEE, 0x0E, 0x99, 0x91, 0x3C, 0x7B, 0xA3, 0xF2, 0x2D, 0x17, 0x41,
    0xB2, 0xE4, 0x29, 0x0B, 0x1F, 0x28, 0x50, 0x22, 0x21, 0x24, 0xF5, 0x01, 0x10, 0x10, 0xC2, 0x56,
    0x1D, 0x58, 0x45, 0xA0, 0x02, 0x44, 0x57, 0x91, 0x2C, 0x63, 0x17, 0x83, 0x4B, 0xFD, 0x00, 0x1A,
    0x12, 0x1B, 0x9D, 0x11, 0x0C, 0x30, 0x80, 0xC8, 0x3C, 0xDC, 0xA8, 0x87, 0xCF, 0x3E, 0x12, 0x40,
    0x39, 0xE9, 0x86, 0x8B, 0xFD, 0x2F, 0xA4, 0x05, 0x0B, 0x93, 0x65, 0x43, 0xD4, 0x61, 0x29, 0x2B,
    0x0E, 0xD6, 0xD3, 0x3A, 0x08, 0xA1, 0x5A, 0x6D, 0x69, 0xAE, 0xE2, 0x78];
const REAL_LEN: usize = 508;
const REAL_FNV: u64 = 0x50A9_74C8_072C_7A33;

fn fnv(p: &[u8]) -> u64 {
    // the ruzstd study's FNV-1a variant: offset basis 1469598103934665603 (one digit short of the standard one)
    p.iter().fold(1_469_598_103_934_665_603u64, |h, &b| (h ^ u64::from(b)).wrapping_mul(0x0100_0000_01B3))
}

const SAMPLE: &[u8] = include_bytes!("../../tests/data/zstd/sample.bin");
const SAMPLE_ZST: &[u8] = include_bytes!("../../tests/data/zstd/sample.zst");
const SAMPLE_CHECKSUM_ZST: &[u8] = include_bytes!("../../tests/data/zstd/sample_checksum.zst");

#[test]
fn round_trips() {
    assert_eq!(zstd_decompress(SAMPLE_ZST, SAMPLE.len()).unwrap(), SAMPLE);
    assert_eq!(zstd_decompress(SAMPLE_CHECKSUM_ZST, SAMPLE.len()).unwrap(), SAMPLE);
    let real = zstd_decompress(&REAL, usize::MAX).unwrap();
    assert_eq!((real.len(), fnv(&real)), (REAL_LEN, REAL_FNV));
    assert_eq!(zstd_decompress(&[], 0).unwrap(), Vec::<u8>::new());
}

/// Skippable frames (RFC 8878 §3.1.2): a skippable frame is a magic number (`0x184D2A50..=0x184D2A5F`), a
/// little-endian payload length, then the payload. Matching C++ (`ZSTD_getFrameContentSize` on frame 0):
/// - skippable-only -> `Ok(empty)`
/// - data followed by skippable frame(s) and/or empty frame(s) -> `Ok(data)`
/// - skippable-first followed by data -> rejected (`ContentSizeMismatch`, frame 0 declares 0)
/// - truncated skippable header or payload -> rejected
#[test]
fn skippable_frames_are_skipped() {
    let skip = |magic_low: u8, payload: &[u8]| {
        let mut f = vec![0x50 | magic_low, 0x2A, 0x4D, 0x18];
        f.extend_from_slice(&u32::try_from(payload.len()).unwrap().to_le_bytes());
        f.extend_from_slice(payload);
        f
    };
    // Skippable-only succeeds with empty output (C++ parity).
    assert_eq!(zstd_decompress(&skip(3, b"only"), 0).unwrap(), Vec::<u8>::new());
    // Multiple skippable frames only -> empty output.
    let mut two_skips = skip(0, b"hello");
    two_skips.extend(skip(0xF, &[]));
    assert_eq!(zstd_decompress(&two_skips, 0).unwrap(), Vec::<u8>::new());
    // Data followed by skippable frame(s) succeeds (z_05 parity).
    let mut after = SAMPLE_ZST.to_vec();
    after.extend(skip(0, b"hello"));
    after.extend(skip(0xF, &[]));
    assert_eq!(zstd_decompress(&after, SAMPLE.len()).unwrap(), SAMPLE);
    // Data followed by empty frame and skippable frame succeeds (z_02 + z_05 parity).
    let mut after_empty = SAMPLE_CHECKSUM_ZST.to_vec();
    after_empty.extend_from_slice(&study("std_empty_fcs0.zst"));
    after_empty.extend(skip(7, b"tail"));
    assert_eq!(zstd_decompress(&after_empty, SAMPLE.len()).unwrap(), SAMPLE);
    // Skippable-first followed by data is rejected (z_04 parity: frame 0 declares 0).
    let mut before = skip(0, b"hello");
    before.extend_from_slice(SAMPLE_ZST);
    assert_eq!(
        zstd_decompress(&before, 1 << 20),
        Err(ZstdError::ContentSizeMismatch { declared: 0, actual: SAMPLE.len() as u64 })
    );
    // A skippable frame whose header or payload runs past the input is an error, not a panic.
    let mut t = skip(0, b"abc");
    t.truncate(t.len() - 1);
    assert!(zstd_decompress(&t, 100).is_err());
    assert!(zstd_declared_size(&t).is_err());
    assert!(zstd_declared_size(&t[..7]).is_err());
    assert!(zstd_decompress(&t[..7], 100).is_err());
}

#[test]
fn checksum_verified() {
    let flipped = |i: usize, bit: u8| {
        let mut m = SAMPLE_CHECKSUM_ZST.to_vec();
        m[i] ^= bit;
        zstd_decompress(&m, 1 << 20)
    };
    let n = SAMPLE_CHECKSUM_ZST.len();
    for i in n - 4..n {
        assert_eq!(flipped(i, 1), Err(ZstdError::ChecksumMismatch), "checksum byte {i}");
    }
    for i in [n / 4, n / 2, 3 * n / 4] {
        for b in 0..8 {
            assert!(flipped(i, 1 << b).is_err(), "content byte {i} bit {b}");
        }
    }
    // Empty frame with content checksum (FHD 0x24 = single-segment + checksum, FCS=0, last empty raw block, xxh64("")&0xFFFFFFFF = 0x51D8E999).
    let mut empty_cksum = vec![0x28, 0xB5, 0x2F, 0xFD, 0x24, 0x00, 0x01, 0x00, 0x00];
    empty_cksum.extend_from_slice(&0x51D8_E999u32.to_le_bytes());
    assert_eq!(zstd_decompress(&empty_cksum, 0).unwrap(), Vec::<u8>::new());
    let last = empty_cksum.len() - 1;
    empty_cksum[last] ^= 1;
    assert_eq!(zstd_decompress(&empty_cksum, 0), Err(ZstdError::ChecksumMismatch));
}

#[test]
fn output_cap() {
    // These frames declare their content size: rejected from frame 0's header, before anything is decompressed.
    let declared_too_large = |src: &[u8], max_output: usize, declared: usize| {
        let room = max_output as u64;
        assert_eq!(
            zstd_decompress(src, max_output),
            Err(ZstdError::DeclaredSizeTooLarge { declared: declared as u64, room })
        );
        assert_eq!(zstd_decompress(src, max_output).unwrap_err().kind(), ErrorKind::LimitExceeded);
    };
    declared_too_large(SAMPLE_ZST, SAMPLE.len() - 1, SAMPLE.len());
    declared_too_large(SAMPLE_CHECKSUM_ZST, 0, SAMPLE.len());
    declared_too_large(&REAL, REAL_LEN - 1, REAL_LEN);
    // Repeated data frames: frame 0 declares SAMPLE.len(), so frame 1 fails immediately without decoding the rest.
    assert_eq!(
        zstd_decompress(&SAMPLE_ZST.repeat(10_000), 4 * SAMPLE.len()),
        Err(ZstdError::ContentSizeMismatch { declared: SAMPLE.len() as u64, actual: (2 * SAMPLE.len()) as u64 })
    );
    // A first frame without a declared content size is rejected immediately (C++ ZSTD_CONTENTSIZE_UNKNOWN parity).
    let nofcs = study("std_flag0_data1000_nofcs.zst");
    assert!(matches!(zstd_decompress(&nofcs, 1 << 20), Err(ZstdError::Decode(_))));
    assert_eq!(zstd_decompress(&nofcs, 1 << 20).unwrap_err().kind(), ErrorKind::CorruptData);
}

/// One of the C++ Zstd study's streams (`tests/data/zstd/study`, see `tests/data/README.md`).
fn study(name: &str) -> Vec<u8> {
    let p = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("tests/data/zstd/study").join(name);
    std::fs::read(&p).unwrap_or_else(|e| panic!("{}: {e}", p.display()))
}

/// The study's 1000-byte payload (`make_streams.py`).
fn study_data() -> Vec<u8> {
    #[allow(clippy::cast_possible_truncation)] // masked to 8 bits
    (0..1000usize).map(|i| (((i * 7) ^ (i >> 3)) & 0xFF) as u8).collect()
}

/// Every stream of the C++ Zstd study (`tests/data/zstd/study`): exact 14/14 parity with C++ `zstd_decompress_into()`
/// and `xuastc_ldr_check_side_content_sizes()` (`ZSTD_getFrameContentSize()` on frame 0 + exact total length).
#[test]
fn cpp_study_streams() {
    let data = study_data();
    // (file, our output length or None = rejected, C++ accepts)
    let cases: [(&str, Option<usize>, bool); 14] = [
        ("EDITED_declared0_raw16.zst", None, false),
        ("EDITED_declared0_rle5000.zst", None, false),
        ("EDITED_empty_fcs0+garbage12.zst", None, false),
        ("EDITED_skippable+data1000.zst", None, false),
        ("EDITED_skippable_only.zst", Some(0), true),
        ("cat_data1000+empty_fcs0.zst", Some(1000), true),
        ("cat_empty_fcs0+data1000.zst", None, false),
        ("cat_flag0empty_nofcs+data1000.zst", None, false),
        ("std_data1000_fcs.zst", Some(1000), true),
        ("std_empty_fcs0.zst", Some(0), true),
        ("std_flag0_data1000_nofcs.zst", None, false),
        ("std_flag0_empty_nofcs.zst", None, false),
        ("std_stream_data1000_nofcs.zst", None, false),
        ("std_stream_empty.zst", None, false),
    ];
    for (name, want, cpp) in cases {
        assert_eq!(want.is_some(), cpp, "{name}: table must match C++");
        let r = zstd_decompress(&study(name), 1 << 20);
        match (want, &r) {
            (Some(n), Ok(v)) => {
                assert_eq!(v.len(), n, "{name}");
                assert!(n == 0 || *v == data, "{name}: wrong output");
            }
            (None, Err(e)) => assert_eq!(e.kind(), ErrorKind::CorruptData, "{name}: {e}"),
            _ => panic!("{name}: want {want:?}, got {r:?}"),
        }
    }
}

/// A hand-made frame (test data only, RFC 8878 section 3.1.1): frame header descriptor `fhd`, the window descriptor
/// when not single-segment, the content size field `fcs`, then one last raw block holding `payload`.
fn raw_frame(fhd: u8, window: Option<u8>, fcs: &[u8], payload: &[u8]) -> Vec<u8> {
    let mut f = vec![0x28, 0xB5, 0x2F, 0xFD, fhd];
    f.extend(window);
    f.extend_from_slice(fcs);
    let bh = (u32::try_from(payload.len()).unwrap() << 3) | 1; // raw block, last
    f.extend_from_slice(&bh.to_le_bytes()[..3]);
    f.extend_from_slice(payload);
    f
}

#[test]
fn declared_sizes() {
    // FHD 0x40: 2-byte content size field (value + 256), window descriptor 0 (1 KiB window), no checksum.
    let fcs2 = |n: u16| (n - 256).to_le_bytes();
    let payload = [0xABu8; 300];
    // declares exactly what it holds
    assert_eq!(zstd_decompress(&raw_frame(0x40, Some(0), &fcs2(300), &payload), 1000).unwrap(), payload);
    // declares more than it holds: the frame ends short
    assert_eq!(
        zstd_decompress(&raw_frame(0x40, Some(0), &fcs2(400), &payload), 1000),
        Err(ZstdError::ContentSizeMismatch { declared: 400, actual: 300 })
    );
    // declares less than it holds: decoding stops one byte past the declared size
    assert_eq!(
        zstd_decompress(&raw_frame(0x40, Some(0), &fcs2(256), &payload), 1000),
        Err(ZstdError::ContentSizeMismatch { declared: 256, actual: 257 })
    );
    // FHD 0x80: 4-byte field. A huge claim is rejected from the header (the frame holds only 300 bytes).
    let huge = raw_frame(0x80, Some(0), &0xFFFF_FFF0u32.to_le_bytes(), &payload);
    assert_eq!(
        zstd_decompress(&huge, 1 << 20),
        Err(ZstdError::DeclaredSizeTooLarge { declared: 0xFFFF_FFF0, room: 1 << 20 })
    );
    assert_eq!(zstd_declared_size(&huge).unwrap(), 0xFFFF_FFF0);
    // Declared 0 in the single-segment form (FHD 0x20, 1-byte field 0): data is rejected, empty is accepted.
    assert!(zstd_decompress(&raw_frame(0x20, None, &[0], &payload), 1000).is_err());
    assert_eq!(zstd_decompress(&raw_frame(0x20, None, &[0], &[]), 1000).unwrap(), Vec::<u8>::new());
    // Explicit 4-byte or 8-byte content size of 0 with a window descriptor: now distinguished from missing FCS
    // (RFC 8878 §3.1.1.1.1) and rejected when holding data, accepted when empty (C++ parity).
    let zero4 = raw_frame(0x80, Some(0), &[0; 4], &payload);
    assert_eq!(zstd_declared_size(&zero4).unwrap(), 0);
    assert_eq!(zstd_decompress(&zero4, 1000), Err(ZstdError::ContentSizeMismatch { declared: 0, actual: 1 }));
    assert_eq!(zstd_decompress(&raw_frame(0x80, Some(0), &[0; 4], &[]), 1000).unwrap(), Vec::<u8>::new());
    let zero8 = raw_frame(0xC0, Some(0), &[0; 8], &payload);
    assert_eq!(zstd_declared_size(&zero8).unwrap(), 0);
    assert_eq!(zstd_decompress(&zero8, 1000), Err(ZstdError::ContentSizeMismatch { declared: 0, actual: 1 }));
    assert_eq!(zstd_decompress(&raw_frame(0xC0, Some(0), &[0; 8], &[]), 1000).unwrap(), Vec::<u8>::new());
    // Reserved bit (FHD bit 3, 0x08) MUST be rejected per RFC 8878 §3.1.1.1.1.
    let reserved = raw_frame(0x48, Some(0), &fcs2(300), &payload);
    assert!(matches!(zstd_declared_size(&reserved), Err(ZstdError::Decode(_))));
    assert!(matches!(zstd_decompress(&reserved, 1000), Err(ZstdError::Decode(_))));
    // Dictionary_ID_Flag (bits 1..0) shifts Frame_Content_Size by [0, 1, 2, 4] bytes (RFC 8878 §3.1.1.1).
    for (flag, dict_len) in [(1u8, 1usize), (2, 2), (3, 4)] {
        let mut hdr = vec![0x28, 0xB5, 0x2F, 0xFD, 0x80 | flag, 0x00];
        hdr.extend(std::iter::repeat_n(0x11, dict_len));
        hdr.extend_from_slice(&1234u32.to_le_bytes());
        assert_eq!(zstd_declared_size(&hdr).unwrap(), 1234);
        // Truncating 1 byte off the header fails cleanly.
        assert!(matches!(zstd_declared_size(&hdr[..hdr.len() - 1]), Err(ZstdError::Decode(_))));
    }
    // Frame 0 declares 600 but only holds 300, followed by frame 1 holding 300: rejected (per-frame FCS mismatch).
    let mut split = raw_frame(0x40, Some(0), &fcs2(600), &payload);
    split.extend(raw_frame(0x40, Some(0), &fcs2(300), &payload));
    assert_eq!(zstd_decompress(&split, 1000), Err(ZstdError::ContentSizeMismatch { declared: 600, actual: 300 }));
    // zstd_declared_size: empty, skippable, valid FCS, missing FCS (rejected), garbage (rejected).
    assert_eq!(zstd_declared_size(&[]).unwrap(), 0);
    assert_eq!(zstd_declared_size(&study("EDITED_skippable+data1000.zst")).unwrap(), 0);
    assert_eq!(zstd_declared_size(&study("std_data1000_fcs.zst")).unwrap(), 1000);
    assert!(matches!(zstd_declared_size(&study("std_flag0_data1000_nofcs.zst")), Err(ZstdError::Decode(_))));
    assert!(matches!(zstd_declared_size(b"garbage"), Err(ZstdError::Decode(_))));
}

#[test]
fn error_kinds_and_messages() {
    for (e, k) in [
        (ZstdError::Decode("x".into()), ErrorKind::CorruptData),
        (ZstdError::ChecksumMismatch, ErrorKind::CorruptData),
        (ZstdError::ContentSizeMismatch { declared: 1, actual: 2 }, ErrorKind::CorruptData),
        (ZstdError::OutputTooLarge { max_output: 1 }, ErrorKind::LimitExceeded),
        (ZstdError::DeclaredSizeTooLarge { declared: 2, room: 1 }, ErrorKind::LimitExceeded),
    ] {
        assert_eq!(e.kind(), k);
        assert_ne!(e.to_string(), "");
    }
}

#[test]
fn garbage_and_truncated_input() {
    assert!(matches!(zstd_decompress(b"not zstd at all", 1 << 20), Err(ZstdError::Decode(_))));
    assert!(matches!(zstd_decompress(&[0x28, 0xB5, 0x2F, 0xFD], 1 << 20), Err(ZstdError::Decode(_))));
    for src in [SAMPLE_ZST, SAMPLE_CHECKSUM_ZST, &REAL[..]] {
        for n in 1..src.len() {
            assert!(zstd_decompress(&src[..n], 1 << 20).is_err(), "truncated to {n}");
        }
    }
    // trailing garbage after a valid frame (z_06 parity)
    assert!(zstd_decompress(&[SAMPLE_ZST, b"x"].concat(), 1 << 20).is_err());
}

/// Thousands of random mutations of valid sections: never a panic, never more output than the cap.
#[test]
fn mutations_never_panic() {
    let mut x = 0x9E37_79B9_7F4A_7C15u64;
    let mut next = move || {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        x
    };
    let cap = 1 << 16;
    for src in [SAMPLE_ZST, SAMPLE_CHECKSUM_ZST, &REAL[..]] {
        for _ in 0..3000 {
            let mut m = src.to_vec();
            for _ in 0..=next() % 4 {
                #[allow(clippy::cast_possible_truncation)] // < m.len()
                let i = (next() % m.len() as u64) as usize;
                m[i] ^= 1 << (next() % 8);
            }
            if let Ok(v) = zstd_decompress(&m, cap) {
                assert!(v.len() <= cap);
            }
        }
    }
}

/// A frame of `blocks` RLE blocks of 128 KiB of `byte` each (FHD `fhd`, 128 KiB window, content size field `fcs`):
/// output larger than the 16 KiB read chunk of [`zstd_decompress`] from a few bytes of input.
fn rle_frame(fhd: u8, fcs: &[u8], blocks: usize, byte: u8) -> Vec<u8> {
    let mut f = vec![0x28, 0xB5, 0x2F, 0xFD, fhd, 0x38];
    f.extend_from_slice(fcs);
    for i in 0..blocks {
        let bh = (131_072u32 << 3) | (1 << 1) | u32::from(i + 1 == blocks); // RLE block, last flag
        f.extend_from_slice(&bh.to_le_bytes()[..3]);
        f.push(byte);
    }
    f
}

/// Output past the read limit (frame cap + 1), across many 16 KiB read chunks.
#[test]
fn output_past_limit_multi_chunk() {
    let total = 3 * 131_072;
    let nofcs = rle_frame(0x00, &[], 3, 0x5A);
    assert!(matches!(zstd_decompress(&nofcs, total), Err(ZstdError::Decode(_))));
    // FHD 0x80: 4-byte content size field.
    let fcs = |n: u32| rle_frame(0x80, &n.to_le_bytes(), 3, 0xC3);
    assert_eq!(zstd_decompress(&fcs(393_216), total).unwrap(), vec![0xC3; total]);
    assert_eq!(
        zstd_decompress(&fcs(393_216), total - 1),
        Err(ZstdError::DeclaredSizeTooLarge { declared: 393_216, room: (total - 1) as u64 })
    );
    assert_eq!(
        zstd_decompress(&fcs(100_000), total),
        Err(ZstdError::ContentSizeMismatch { declared: 100_000, actual: 100_001 })
    );
    assert_eq!(
        zstd_decompress(&fcs(393_217), 1 << 20),
        Err(ZstdError::ContentSizeMismatch { declared: 393_217, actual: 393_216 })
    );
    // Two data frames: frame 0 declares `total`, so frame 1 exceeds total output and is rejected.
    let two = [fcs(393_216), fcs(393_216)].concat();
    assert_eq!(
        zstd_decompress(&two, 2 * total),
        Err(ZstdError::ContentSizeMismatch { declared: total as u64, actual: (2 * total) as u64 })
    );
    // Data frame followed by a no-FCS data frame: stopped 1 byte past frame 0's declared total.
    let fcs_plus_nofcs = [fcs(393_216), nofcs].concat();
    assert_eq!(
        zstd_decompress(&fcs_plus_nofcs, 2 * total),
        Err(ZstdError::ContentSizeMismatch { declared: total as u64, actual: total as u64 + 1 })
    );
}

/// A frame declaring an enormous size (e.g. `usize::MAX` or 2 GiB) inside `max_output` must NOT reserve that full
/// size up front (initial reservation is capped at 1 MiB); instead it decodes within bounded memory and reports the
/// mismatch, while [`ZstdError::OutOfMemory`] maps to [`ErrorKind::OutOfMemory`] with a non-empty message.
#[test]
fn huge_declared_size_is_capped_and_oom_error_metadata() {
    let f = rle_frame(0xC0, &(usize::MAX as u64).to_le_bytes(), 1, 0);
    assert_eq!(
        zstd_decompress(&f, usize::MAX),
        Err(ZstdError::ContentSizeMismatch { declared: usize::MAX as u64, actual: 131_072 })
    );
    let two_gib: u32 = 0x7FFF_FFFF;
    let f_2g = rle_frame(0x80, &two_gib.to_le_bytes(), 1, 0);
    assert_eq!(
        zstd_decompress(&f_2g, usize::MAX),
        Err(ZstdError::ContentSizeMismatch { declared: u64::from(two_gib), actual: 131_072 })
    );
    assert_eq!(ZstdError::OutOfMemory.kind(), ErrorKind::OutOfMemory);
    assert_ne!(ZstdError::OutOfMemory.to_string(), "");
}
