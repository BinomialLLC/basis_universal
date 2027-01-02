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

//! Golden vectors from the C++ `basisu_rt_encode_image()`: `golden_cpp.txt` holds, per seeded case, whether the C++
//! accepted it and the FNV-1a 64 hash of the whole output buffer (sentinel bytes included). The case generator below is
//! a line-by-line mirror of the C++ generator that wrote the file (KEEP IN SYNC; one RNG draw per statement, so the
//! draw order is the same on every compiler).

// The generator mirrors the C++ line by line (its names and casts).
#![allow(
    clippy::many_single_char_names,
    clippy::needless_range_loop,
    clippy::cast_possible_truncation,
    clippy::cast_lossless
)]

use bc7f::bc7f::{
    C_PACK_BC7_FLAG_DEFAULT, C_PACK_BC7_FLAG_DEFAULT_FAST, C_PACK_BC7_FLAG_DEFAULT_FASTER,
    C_PACK_BC7_FLAG_DEFAULT_FASTEST, C_PACK_BC7_FLAG_DEFAULT_NON_ANALYTICAL,
    C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL,
};
use rt_encode::{Error, Format, Params, encode_image};

const GOLDEN: &str = include_str!("golden_cpp.txt");

/// PCG32 (the C++ generator's `pcg32`, stream 54).
struct Pcg32 {
    state: u64,
    inc: u64,
}

impl Pcg32 {
    fn new(seed: u64) -> Self {
        let mut r = Self { state: 0, inc: (54 << 1) | 1 };
        r.next();
        r.state = r.state.wrapping_add(seed);
        r.next();
        r
    }

    fn next(&mut self) -> u32 {
        let old = self.state;
        self.state = old.wrapping_mul(6_364_136_223_846_793_005).wrapping_add(self.inc);
        let xs = (((old >> 18) ^ old) >> 27) as u32;
        let rot = (old >> 59) as u32;
        xs.rotate_right(rot)
    }
}

fn gen_flags(r: &mut Pcg32) -> u32 {
    let idx = r.next() % 8;
    match idx {
        0 => return C_PACK_BC7_FLAG_DEFAULT,
        1 => return C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL,
        2 => return C_PACK_BC7_FLAG_DEFAULT_NON_ANALYTICAL,
        3 => return C_PACK_BC7_FLAG_DEFAULT_FASTEST,
        4 => return C_PACK_BC7_FLAG_DEFAULT_FASTER,
        5 => return C_PACK_BC7_FLAG_DEFAULT_FAST,
        6 => return 0,
        _ => {}
    }
    let mut f = r.next() & 0x7FFF;
    if f & 4 != 0 {
        f |= 1;
    }
    if f & 1024 != 0 {
        f |= 256;
    }
    if f & 2048 != 0 {
        f |= 512;
    }
    f
}

fn fnv1a(p: &[u8]) -> u64 {
    let mut h = 0xcbf2_9ce4_8422_2325u64;
    for &b in p {
        h ^= u64::from(b);
        h = h.wrapping_mul(0x0000_0100_0000_01b3);
    }
    h
}

/// One generated case, ready to call.
struct Case {
    fmt: Format,
    w: u32,
    h: u32,
    nc: u32,
    src_pitch: u32,
    dst_pitch: u32,
    params: Params,
    src: Vec<u8>,
    dst_bytes: usize,
    buf_bytes: usize,
    /// The error the injected fault must give (None: no fault, or a fault that didn't apply).
    expect: Option<Error>,
}

#[allow(clippy::too_many_lines)]
fn gen_case(case_index: u32) -> Case {
    let mut r = Pcg32::new(u64::from(case_index).wrapping_mul(2_654_435_761).wrapping_add(1));
    let mut fmt_sel = r.next() % 2;
    let big = r.next().is_multiple_of(8);
    let mut w = if big { 1 + r.next() % 300 } else { 1 + r.next() % 40 };
    let mut h = if big { 1 + r.next() % 300 } else { 1 + r.next() % 40 };
    let mut nc = 1 + r.next() % 4;
    if (1_000_000..2_000_000).contains(&case_index) {
        let k = ((case_index - 1_000_000) % 4) as usize;
        w = [512, 1024, 4096, 257][k];
        h = [512, 1024, 64, 1031][k];
    } else if case_index >= 2_000_000 {
        let k = case_index - 2_000_000;
        fmt_sel = k & 1;
        nc = 1 + ((k >> 1) & 3);
        w = 1 + (r.next() % 32);
        h = 1 + (r.next() % 32);
    }

    let mut p = Params::default();
    let swz_class = r.next() % 5;
    match swz_class {
        0 => {}
        1 => {
            for i in 0..4 {
                p.swizzle[i] = (r.next() % 4) as u8;
            }
        }
        2 => {
            let c = (r.next() % 4) as u8;
            p.swizzle = [c; 4];
        }
        3 => p.swizzle = [3, 2, 1, 0],
        _ => {
            for i in 0..3 {
                p.swizzle[i] = (r.next() % 4) as u8;
            }
            p.swizzle[3] = 3;
        }
    }
    if case_index >= 2_000_000 {
        const SWZ: [[u8; 4]; 8] = [
            [0xFF, 0xFF, 0xFF, 0xFF],
            [4, 0, 5, 3],
            [0xFF, 4, 5, 0xFF],
            [0, 1, 2, 5],
            [0, 1, 2, 4],
            [5, 5, 5, 5],
            [4, 4, 4, 4],
            [5, 4, 0xFF, 1],
        ];
        let k = case_index - 2_000_000;
        let si = if k < 8 { k >> 2 } else { k - 8 } as usize;
        p.swizzle = SWZ[si % 8];
    }

    let row_bytes = w * nc;
    let mut src_pitch = 0;
    if !r.next().is_multiple_of(2) {
        src_pitch = row_bytes + r.next() % 9;
    }
    let nbx = w.div_ceil(4);
    let nby = h.div_ceil(4);
    let mut dst_pitch = 0;
    let dsel = r.next() % 3;
    if dsel == 1 {
        dst_pitch = nbx;
    } else if dsel == 2 {
        dst_pitch = nbx + 1 + r.next() % 4;
    }

    p.bc7f_flags = gen_flags(&mut r);
    p.astc_bc7f_flags = gen_flags(&mut r);
    p.bc7_exact_opaque_alpha = r.next().is_multiple_of(4);
    if r.next().is_multiple_of(6) {
        let hq = !r.next().is_multiple_of(2);
        p.set_high_quality(hq);
    }

    let content = r.next() % 5;
    let mut vals = [0u32; 4];
    for v in &mut vals {
        *v = r.next() & 255;
    }
    let ga = r.next() % 16;
    let gb = r.next() % 16;

    let pitch_eff = if src_pitch != 0 { src_pitch } else { row_bytes };
    let src_size = (h as usize - 1) * pitch_eff as usize + row_bytes as usize;
    let mut src = vec![0u8; src_size];
    for (k, s) in src.iter_mut().enumerate() {
        let y = (k / pitch_eff as usize) as u32;
        let xb = (k % pitch_eff as usize) as u32;
        let x = xb / nc;
        let ch = (xb % nc) as usize;
        let v = match content {
            0 => r.next() & 255,
            1 => vals[ch],
            2 => {
                let v = r.next() & 255;
                if (nc == 2 && ch == 1) || (nc == 4 && ch == 3) { 255 } else { v }
            }
            3 => (x * ga + y * gb + ch as u32 * 40) & 255,
            _ => {
                let d = r.next() % 5;
                (vals[ch] + d) & 255
            }
        };
        *s = v as u8;
    }

    let dst_pitch_eff = if dst_pitch != 0 { dst_pitch } else { nbx };
    let needed = (nby - 1) * dst_pitch_eff + nbx;
    let mut buf_blocks = needed;

    let fault = if case_index < 2_000_000 && r.next().is_multiple_of(10) { 1 + r.next() % 10 } else { 0 };
    let mut expect = None;
    match fault {
        1 => {
            w = 0;
            expect = Some(Error::ZeroSize);
        }
        2 => {
            h = 0;
            expect = Some(Error::ZeroSize);
        }
        3 => {
            nc = 0;
            expect = Some(Error::NumComps);
        }
        4 => {
            nc = 5;
            expect = Some(Error::NumComps);
        }
        5 => {
            let i = (r.next() % 4) as usize;
            let v = 4 + r.next() % 252;
            p.swizzle[i] = v as u8;
            if v > 5 && v != 0xFF {
                expect = Some(Error::Swizzle);
            }
        }
        6 => {
            let b = 15 + r.next() % 17;
            p.bc7f_flags |= 1 << b;
            expect = Some(Error::Bc7fFlags);
        }
        7 => {
            p.astc_bc7f_flags = 4;
            expect = Some(Error::AstcBc7fFlags);
        }
        8 => {
            if row_bytes >= 2 {
                src_pitch = row_bytes - 1;
                expect = Some(Error::SrcPitch);
            }
        }
        9 => {
            if nbx >= 2 {
                dst_pitch = nbx - 1;
                expect = Some(Error::DstPitch);
            }
        }
        10 => {
            buf_blocks = needed - 1;
            expect = Some(Error::DstTooSmall);
        }
        _ => {}
    }

    let fmt = if fmt_sel != 0 { Format::AstcLdr4x4Rgba } else { Format::Bc7Rgba };
    Case {
        fmt,
        w,
        h,
        nc,
        src_pitch,
        dst_pitch,
        params: p,
        src,
        dst_bytes: needed as usize * 16 + 32,
        buf_bytes: buf_blocks as usize * 16,
        expect,
    }
}

/// Runs a case with `threads`: (accepted, hash of the whole buffer ^ accepted), checking the error class and that a
/// rejected call left the buffer untouched.
fn run_case(c: &Case, threads: usize) -> (bool, u64) {
    let mut dst = vec![0xA5u8; c.dst_bytes];
    let mut p = c.params.clone();
    p.threads = threads;
    let res = encode_image(&c.src, c.w, c.h, c.nc, c.src_pitch, &mut dst[..c.buf_bytes], c.fmt, &p, c.dst_pitch);
    match (&res, c.expect) {
        (Ok(()), None) => {}
        (Err(e), Some(x)) => {
            assert_eq!(*e, x);
            assert!(dst.iter().all(|&b| b == 0xA5), "dst written on error");
        }
        _ => panic!("result {res:?}, expected {:?}", c.expect),
    }
    let ok = res.is_ok();
    (ok, fnv1a(&dst) ^ u64::from(ok))
}

fn golden() -> Vec<(u32, bool, u64)> {
    GOLDEN
        .lines()
        .filter(|l| !l.starts_with('#') && !l.trim().is_empty())
        .map(|l| {
            let f: Vec<&str> = l.split_whitespace().collect();
            (f[0].parse().unwrap(), f[1] == "1", u64::from_str_radix(f[2], 16).unwrap())
        })
        .collect()
}

#[test]
fn golden_random_cases_match_cpp() {
    let g = golden();
    let small: Vec<_> = g.iter().filter(|e| e.0 < 1_000_000).collect();
    assert_eq!(small.len(), 2000);
    let (mut accepted, mut rejected) = (0, 0);
    for &&(i, ok, hash) in &small {
        let c = gen_case(i);
        for threads in [1, 4] {
            assert_eq!(run_case(&c, threads), (ok, hash), "case {i} threads {threads}");
        }
        if ok {
            accepted += 1;
        } else {
            rejected += 1;
        }
    }
    // Pinned: the generator's mix (a change means the generator or the file changed).
    assert_eq!((accepted, rejected), (1815, 185));
}

#[test]
fn golden_banding_sizes_match_cpp() {
    let g = golden();
    let big: Vec<_> = g.iter().filter(|e| (1_000_000..2_000_000).contains(&e.0)).collect();
    assert_eq!(big.len(), 12);
    for &&(i, ok, hash) in &big {
        let c = gen_case(i);
        for threads in [1, 4, 0] {
            assert_eq!(run_case(&c, threads), (ok, hash), "case {i} threads {threads}");
        }
    }
}

#[test]
fn golden_swizzle_constants_match_cpp() {
    let g = golden();
    let swz: Vec<_> = g.iter().filter(|e| e.0 >= 2_000_000).collect();
    assert_eq!(swz.len(), 16);
    for &&(i, ok, hash) in &swz {
        assert!(ok, "swizzle golden case {i} expected ok");
        let c = gen_case(i);
        for threads in [1, 4] {
            assert_eq!(run_case(&c, threads), (ok, hash), "case {i} threads {threads}");
        }
    }
}
