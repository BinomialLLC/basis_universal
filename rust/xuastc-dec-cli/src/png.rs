// png.rs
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

//! Zero-dependency PNG writer (no png / `miniz_oxide` crates).
//!
//! Output: PNG signature, `IHDR` (8-bit, colour type 6 RGBA or 2 RGB, no interlace), one or more `IDAT` chunks,
//! `IEND`. The image data is a zlib stream (RFC 1950) whose deflate payload (RFC 1951) uses only *stored*
//! (uncompressed, BTYPE = 00) blocks of at most 65535 bytes, so the file is about the raw image size. Every
//! scanline starts with filter byte 0 (None). CRC-32 (IEEE 802.3, as PNG requires) and Adler-32 are our own.
//!
//! The zlib stream is split across `IDAT` chunks of at most [`MAX_IDAT_LEN`] bytes; PNG readers concatenate them.
//! It is written straight into the output buffer, so encoding needs about one extra copy of the pixel data.
//!
//! No `sRGB`, `gAMA`, `cHRM` or `iCCP` chunk is written, on purpose: the pixels are raw decoder output bytes and
//! comparison tools must read them unmodified, with no colour management applied.

use std::fmt;
use std::path::Path;

/// The 8-byte PNG file signature.
pub const PNG_SIGNATURE: [u8; 8] = [0x89, b'P', b'N', b'G', 0x0D, 0x0A, 0x1A, 0x0A];

/// Largest payload of one stored deflate block (LEN is a 16-bit field).
pub const MAX_STORED_BLOCK: usize = 65535;

/// Largest `IDAT` chunk payload we write (1 MiB; PNG allows up to 2^31 - 1).
pub const MAX_IDAT_LEN: usize = 1 << 20;

/// Largest PNG width/height (PNG spec: 2^31 - 1).
pub const PNG_MAX_DIM: u32 = 0x7FFF_FFFF;

/// CRC-32 lookup table (reflected polynomial 0xEDB88320), built at compile time.
const CRC_TABLE: [u32; 256] = make_crc_table();

/// Builds the byte-wise CRC-32 table.
const fn make_crc_table() -> [u32; 256] {
    let mut table = [0u32; 256];
    let mut n: u32 = 0;
    while n < 256 {
        let mut c = n;
        let mut k = 0;
        while k < 8 {
            c = if c & 1 != 0 { 0xEDB8_8320 ^ (c >> 1) } else { c >> 1 };
            k += 1;
        }
        table[n as usize] = c;
        n += 1;
    }
    table
}

/// Incremental CRC-32 (IEEE), as used by PNG chunks and zip/gzip.
#[derive(Debug, Clone, Copy)]
pub struct Crc32(u32);

impl Crc32 {
    /// A fresh CRC state.
    pub const fn new() -> Self {
        Self(0xFFFF_FFFF)
    }

    /// Feeds bytes into the CRC.
    pub fn update(&mut self, data: &[u8]) {
        let mut c = self.0;
        for &b in data {
            // `& 0xFF` keeps the index in 0..256.
            c = CRC_TABLE[((c ^ u32::from(b)) & 0xFF) as usize] ^ (c >> 8);
        }
        self.0 = c;
    }

    /// The CRC of all bytes fed so far.
    pub const fn finish(self) -> u32 {
        self.0 ^ 0xFFFF_FFFF
    }
}

impl Default for Crc32 {
    fn default() -> Self {
        Self::new()
    }
}

/// CRC-32 of a byte slice.
pub fn crc32(data: &[u8]) -> u32 {
    let mut c = Crc32::new();
    c.update(data);
    c.finish()
}

/// Adler-32 modulus (largest prime below 2^16).
const ADLER_MOD: u32 = 65521;

/// Largest number of bytes that can be summed before `b` could overflow u32 (zlib's NMAX).
const ADLER_NMAX: usize = 5552;

/// Incremental Adler-32 (RFC 1950), the zlib stream checksum.
#[derive(Debug, Clone, Copy)]
pub struct Adler32 {
    /// Sum of bytes + 1, mod 65521.
    a: u32,
    /// Sum of the running `a` values, mod 65521.
    b: u32,
}

impl Adler32 {
    /// A fresh Adler-32 state (value 1).
    pub const fn new() -> Self {
        Self { a: 1, b: 0 }
    }

    /// Feeds bytes into the checksum.
    pub fn update(&mut self, data: &[u8]) {
        let (mut a, mut b) = (self.a, self.b);
        // At most NMAX bytes between reductions: 255 * n(n+1)/2 + (n+1)(65520) < 2^32 for n = 5552.
        for chunk in data.chunks(ADLER_NMAX) {
            for &x in chunk {
                a += u32::from(x);
                b += a;
            }
            a %= ADLER_MOD;
            b %= ADLER_MOD;
        }
        self.a = a;
        self.b = b;
    }

    /// The checksum of all bytes fed so far.
    pub const fn finish(self) -> u32 {
        (self.b << 16) | self.a
    }
}

impl Default for Adler32 {
    fn default() -> Self {
        Self::new()
    }
}

/// Adler-32 of a byte slice.
pub fn adler32(data: &[u8]) -> u32 {
    let mut a = Adler32::new();
    a.update(data);
    a.finish()
}

/// Pixel layout of the input buffer (8 bits per channel, tightly packed rows, top row first).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum PngColor {
    /// R, G, B (PNG colour type 2).
    Rgb8,
    /// R, G, B, A, straight alpha (PNG colour type 6).
    Rgba8,
}

impl PngColor {
    /// Bytes per pixel.
    pub const fn channels(self) -> usize {
        match self {
            Self::Rgb8 => 3,
            Self::Rgba8 => 4,
        }
    }

    /// The PNG IHDR colour type.
    const fn color_type(self) -> u8 {
        match self {
            Self::Rgb8 => 2,
            Self::Rgba8 => 6,
        }
    }
}

/// Why a PNG could not be written.
#[derive(Debug)]
pub enum PngError {
    /// Width or height is zero (PNG forbids empty images).
    ZeroDimension {
        /// Requested width.
        width: u32,
        /// Requested height.
        height: u32,
    },
    /// Width or height exceeds 2^31 - 1 (the PNG limit).
    DimensionTooLarge {
        /// Requested width.
        width: u32,
        /// Requested height.
        height: u32,
    },
    /// The pixel buffer length is not `width * height * channels`.
    PixelLength {
        /// Expected length in bytes (saturates at `u64::MAX`, never reached in practice).
        expected: u64,
        /// Actual length in bytes.
        actual: u64,
    },
    /// The image is too large to encode in memory on this target.
    TooLarge,
    /// The PNG file's buffer could not be allocated.
    OutOfMemory,
    /// Writing the file failed.
    Io(std::io::Error),
}

impl fmt::Display for PngError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::ZeroDimension { width, height } => write!(f, "cannot write a {width}x{height} PNG (zero dimension)"),
            Self::DimensionTooLarge { width, height } => {
                write!(f, "cannot write a {width}x{height} PNG (dimensions are limited to 2^31-1)")
            }
            Self::PixelLength { expected, actual } => {
                write!(f, "pixel buffer is {actual} bytes, expected {expected}")
            }
            Self::TooLarge => write!(f, "image too large to encode as PNG on this target"),
            Self::OutOfMemory => write!(f, "out of memory"),
            Self::Io(e) => write!(f, "I/O error: {e}"),
        }
    }
}

impl std::error::Error for PngError {}

/// Appends one complete small PNG chunk (length, type, data, CRC over type + data). Used for IHDR (13 bytes) and
/// IEND (0 bytes); IDAT data goes through [`IdatWriter`]. Debug builds check the chunk length bound.
fn push_chunk(out: &mut Vec<u8>, kind: [u8; 4], data: &[u8]) {
    debug_assert!(data.len() <= MAX_IDAT_LEN);
    // data.len() <= 13 at every call site, so the conversion cannot fail (the fallback is unreachable).
    let len = u32::try_from(data.len()).unwrap_or(0);
    out.extend_from_slice(&len.to_be_bytes());
    out.extend_from_slice(&kind);
    out.extend_from_slice(data);
    let mut crc = Crc32::new();
    crc.update(&kind);
    crc.update(data);
    out.extend_from_slice(&crc.finish().to_be_bytes());
}

/// Streams zlib bytes straight into `IDAT` chunks in the output buffer (no intermediate zlib or filtered-scanline
/// copy, so the only allocation is the output itself). A chunk is opened lazily, filled up to `limit` payload bytes,
/// then closed by patching its length field and appending the CRC over the bytes already in `out`.
struct IdatWriter<'a> {
    /// The PNG being built.
    out: &'a mut Vec<u8>,
    /// Maximum payload per IDAT chunk (1..=`MAX_IDAT_LEN`).
    limit: usize,
    /// Offset in `out` of the open chunk's length field, if a chunk is open.
    open: Option<usize>,
}

impl IdatWriter<'_> {
    /// Appends zlib bytes, opening and closing IDAT chunks as needed.
    fn write(&mut self, mut data: &[u8]) {
        while !data.is_empty() {
            let start = if let Some(s) = self.open {
                s
            } else {
                let s = self.out.len();
                self.out.extend_from_slice(&[0, 0, 0, 0]);
                self.out.extend_from_slice(b"IDAT");
                self.open = Some(s);
                s
            };
            // Invariant: an open chunk holds 8 header bytes + fewer than `limit` payload bytes.
            let used = self.out.len() - start - 8;
            let n = (self.limit - used).min(data.len());
            let (now, rest) = data.split_at(n);
            self.out.extend_from_slice(now);
            data = rest;
            if used + n == self.limit {
                self.close();
            }
        }
    }

    /// Closes the open IDAT chunk, if any: patches the length and appends the CRC over type + payload.
    fn close(&mut self) {
        if let Some(start) = self.open.take() {
            let payload = self.out.len() - start - 8;
            debug_assert!(payload <= MAX_IDAT_LEN);
            // payload <= limit <= MAX_IDAT_LEN (1 MiB), so the conversion cannot fail (the fallback is unreachable).
            let len = u32::try_from(payload).unwrap_or(0);
            if let Some(field) = self.out.get_mut(start..start + 4) {
                field.copy_from_slice(&len.to_be_bytes());
            }
            let crc = self.out.get(start + 4..).map_or(0, crc32);
            self.out.extend_from_slice(&crc.to_be_bytes());
        }
    }
}

/// Feeds bytes `[pos, end)` of the *virtual* filtered scanline stream (each row = filter byte 0 + `row_bytes` pixel
/// bytes) to `sink`, reading straight from `pixels` so the filtered stream is never materialized. The caller
/// guarantees `row_bytes >= 1`, `pixels.len() == row_bytes * rows` and `end <= (row_bytes + 1) * rows`.
fn emit_filtered(pixels: &[u8], row_bytes: usize, mut pos: usize, end: usize, sink: &mut impl FnMut(&[u8])) {
    let stride = row_bytes + 1;
    while pos < end {
        let (row, col) = (pos / stride, pos % stride);
        if col == 0 {
            sink(&[0]); // filter type 0 (None)
            pos += 1;
        } else {
            let n = (stride - col).min(end - pos);
            let off = row * row_bytes + col - 1;
            let Some(seg) = pixels.get(off..off + n) else {
                debug_assert!(false, "filtered range outside the pixel buffer");
                return;
            };
            sink(seg);
            pos += n;
        }
    }
}

/// Encodes an 8-bit RGB or RGBA image as PNG bytes, splitting the zlib stream into IDAT chunks of at most
/// `idat_len` bytes (tests use small values to force many chunks). Peak extra memory is the output buffer only
/// (the pixel data plus 1 byte per row and ~0.01% framing), allocated once at its exact final size.
fn encode_with_idat_len(
    width: u32,
    height: u32,
    color: PngColor,
    pixels: &[u8],
    idat_len: usize,
) -> Result<Vec<u8>, PngError> {
    if width == 0 || height == 0 {
        return Err(PngError::ZeroDimension { width, height });
    }
    if width > PNG_MAX_DIM || height > PNG_MAX_DIM {
        return Err(PngError::DimensionTooLarge { width, height });
    }
    let w = usize::try_from(width).map_err(|_| PngError::TooLarge)?;
    let h = usize::try_from(height).map_err(|_| PngError::TooLarge)?;
    let row_bytes = w.checked_mul(color.channels()).ok_or(PngError::TooLarge)?;
    let expected = row_bytes.checked_mul(h);
    if expected != Some(pixels.len()) {
        let expected = u64::from(width).saturating_mul(u64::from(height)).saturating_mul(color.channels() as u64);
        return Err(PngError::PixelLength { expected, actual: pixels.len() as u64 });
    }
    let limit = idat_len.clamp(1, MAX_IDAT_LEN);
    // Exact sizes, all checked: filtered data, zlib stream (2 header + 5 per stored block + data + 4 Adler), file
    // (signature 8 + IHDR 25 + 12 per IDAT + zlib + IEND 12).
    let raw_len = row_bytes.checked_add(1).and_then(|r| r.checked_mul(h)).ok_or(PngError::TooLarge)?;
    let blocks = raw_len.div_ceil(MAX_STORED_BLOCK);
    let z_len = blocks.checked_mul(5).and_then(|b| b.checked_add(raw_len)).and_then(|b| b.checked_add(6));
    let z_len = z_len.ok_or(PngError::TooLarge)?;
    let file_len =
        z_len.div_ceil(limit).checked_mul(12).and_then(|c| c.checked_add(z_len)).and_then(|c| c.checked_add(45));
    let file_len = file_len.ok_or(PngError::TooLarge)?;

    // Fallible (review 2026-11-24): `unpack` holds every output in memory, so the allocator may refuse this one.
    let mut out = Vec::new();
    out.try_reserve_exact(file_len).map_err(|_| PngError::OutOfMemory)?;
    out.extend_from_slice(&PNG_SIGNATURE);
    let mut ihdr = [0u8; 13];
    ihdr[0..4].copy_from_slice(&width.to_be_bytes());
    ihdr[4..8].copy_from_slice(&height.to_be_bytes());
    ihdr[8] = 8; // bit depth
    ihdr[9] = color.color_type();
    // ihdr[10..13]: compression 0 (deflate), filter method 0, interlace 0 (none).
    push_chunk(&mut out, *b"IHDR", &ihdr);

    let mut idat = IdatWriter { out: &mut out, limit, open: None };
    // CMF 0x78: deflate, 32 KiB window. FLG 0x01: FLEVEL 0 (fastest), no dictionary, FCHECK so 0x7801 % 31 == 0.
    idat.write(&[0x78, 0x01]);
    let mut adler = Adler32::new();
    let mut pos = 0;
    while pos < raw_len {
        let n = (raw_len - pos).min(MAX_STORED_BLOCK);
        // n <= MAX_STORED_BLOCK (65535), so the u16 conversion always succeeds (the fallback is unreachable).
        let len = u16::try_from(n).unwrap_or(0);
        let [l0, l1] = len.to_le_bytes();
        let [n0, n1] = (!len).to_le_bytes();
        // BFINAL in bit 0, BTYPE = 00 (stored) in bits 1-2; the remaining bits of the byte pad to the boundary.
        idat.write(&[u8::from(pos + n == raw_len), l0, l1, n0, n1]);
        emit_filtered(pixels, row_bytes, pos, pos + n, &mut |seg| {
            adler.update(seg);
            idat.write(seg);
        });
        pos += n;
    }
    idat.write(&adler.finish().to_be_bytes());
    idat.close();
    push_chunk(&mut out, *b"IEND", &[]);
    debug_assert_eq!(out.len(), file_len);
    Ok(out)
}

/// Encodes an 8-bit RGB or RGBA image (tightly packed rows, top row first) as PNG bytes.
pub fn encode_png(width: u32, height: u32, color: PngColor, pixels: &[u8]) -> Result<Vec<u8>, PngError> {
    encode_with_idat_len(width, height, color, pixels, MAX_IDAT_LEN)
}

/// Encodes an image (see [`encode_png`]) and writes it to `path` atomically (`tex_files::outfile`).
pub fn write_png_file(path: &Path, width: u32, height: u32, color: PngColor, pixels: &[u8]) -> Result<(), PngError> {
    let bytes = encode_png(width, height, color, pixels)?;
    tex_files::outfile::write_atomic(path, &bytes).map_err(PngError::Io)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn crc32_known_vectors() {
        assert_eq!(crc32(b""), 0);
        assert_eq!(crc32(b"123456789"), 0xCBF4_3926); // the standard check value
        assert_eq!(crc32(b"IEND"), 0xAE42_6082); // every PNG ends with this CRC
        let data: Vec<u8> = (0..40).flat_map(|_| 0..=255u8).collect();
        assert_eq!(crc32(&data), 0xBBCE_3B9D); // Python zlib.crc32(bytes(range(256)) * 40)
        // Incremental == one shot, at an odd split.
        let mut c = Crc32::new();
        c.update(&data[..1234]);
        c.update(&data[1234..]);
        assert_eq!(c.finish(), crc32(&data));
        // Table spot checks against the bitwise definition.
        assert_eq!(CRC_TABLE[1], 0x7707_3096);
        assert_eq!(CRC_TABLE[255], 0x2D02_EF8D);
    }

    #[test]
    fn adler32_known_vectors() {
        assert_eq!(adler32(b""), 1);
        assert_eq!(adler32(b"Wikipedia"), 0x11E6_0398);
        // Exercises the NMAX reduction (100000 bytes of 0xFF); Python zlib.adler32(b'\xff' * 100000).
        assert_eq!(adler32(&vec![0xFF; 100_000]), 0x149A_302C);
        let mut a = Adler32::new();
        a.update(&[0xFF; 777]);
        a.update(&vec![0xFF; 99_223]);
        assert_eq!(a.finish(), 0x149A_302C);
    }

    #[test]
    fn known_1x1_rgba_png() {
        // Built independently in Python (struct + zlib.crc32 + zlib.adler32).
        let expected: [u8; 73] = [
            0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00,
            0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1F, 0x15, 0xC4, 0x89, 0x00, 0x00, 0x00,
            0x10, 0x49, 0x44, 0x41, 0x54, 0x78, 0x01, 0x01, 0x05, 0x00, 0xFA, 0xFF, 0x00, 0x11, 0x22, 0x33, 0x44, 0x01,
            0x59, 0x00, 0xAB, 0x48, 0xCF, 0xFD, 0xF5, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60,
            0x82,
        ];
        assert_eq!(encode_png(1, 1, PngColor::Rgba8, &[0x11, 0x22, 0x33, 0x44]).unwrap(), expected);
    }

    /// Minimal PNG + zlib-stored parser used to check our own output: validates the signature, every chunk CRC,
    /// chunk order, the zlib header, every stored block's LEN/NLEN and BFINAL placement, the Adler-32, and returns
    /// (width, height, colour type, pixel bytes, IDAT count, stored-block count).
    fn parse(png: &[u8]) -> (u32, u32, u8, Vec<u8>, usize, usize) {
        assert_eq!(&png[..8], &PNG_SIGNATURE);
        let mut pos = 8;
        let (mut ihdr, mut z, mut idats, mut ended) = (None, Vec::new(), 0, false);
        while pos < png.len() {
            let len = u32::from_be_bytes(png[pos..pos + 4].try_into().unwrap()) as usize;
            let kind = &png[pos + 4..pos + 8];
            let data = &png[pos + 8..pos + 8 + len];
            let crc = u32::from_be_bytes(png[pos + 8 + len..pos + 12 + len].try_into().unwrap());
            assert_eq!(crc, crc32(&png[pos + 4..pos + 8 + len]));
            match kind {
                b"IHDR" => ihdr = Some(data.to_vec()),
                b"IDAT" => {
                    assert!(ihdr.is_some());
                    z.extend_from_slice(data);
                    idats += 1;
                }
                b"IEND" => {
                    assert_eq!(data, &[] as &[u8]);
                    ended = true;
                }
                _ => panic!("unexpected chunk"),
            }
            pos += 12 + len;
        }
        assert!(ended && pos == png.len());
        let ihdr = ihdr.unwrap();
        let w = u32::from_be_bytes(ihdr[0..4].try_into().unwrap());
        let h = u32::from_be_bytes(ihdr[4..8].try_into().unwrap());
        assert_eq!(&ihdr[8..9], &[8]);
        assert_eq!(&ihdr[10..13], &[0, 0, 0]);
        assert_eq!(&z[..2], &[0x78, 0x01]);
        assert_eq!((u32::from(z[0]) * 256 + u32::from(z[1])) % 31, 0);
        let (mut p, mut raw, mut blocks) = (2, Vec::new(), 0);
        loop {
            let hdr = z[p];
            let len = u16::from_le_bytes([z[p + 1], z[p + 2]]);
            let nlen = u16::from_le_bytes([z[p + 3], z[p + 4]]);
            assert_eq!(hdr & 0b110, 0, "stored blocks only");
            assert_eq!(nlen, !len);
            raw.extend_from_slice(&z[p + 5..p + 5 + len as usize]);
            p += 5 + len as usize;
            blocks += 1;
            if hdr & 1 == 1 {
                break;
            }
            assert_eq!(len as usize, MAX_STORED_BLOCK, "only the last block may be short");
        }
        assert_eq!(u32::from_be_bytes(z[p..p + 4].try_into().unwrap()), adler32(&raw));
        assert_eq!(p + 4, z.len());
        let ch = if ihdr[9] == 6 { 4 } else { 3 };
        let row = w as usize * ch + 1;
        assert_eq!(raw.len(), row * h as usize);
        let mut pixels = Vec::new();
        for r in raw.chunks_exact(row) {
            assert_eq!(r[0], 0, "filter byte 0");
            pixels.extend_from_slice(&r[1..]);
        }
        (w, h, ihdr[9], pixels, idats, blocks)
    }

    /// Deterministic test pattern with varied alpha.
    fn pattern(w: u32, h: u32, ch: usize) -> Vec<u8> {
        let n = w as usize * h as usize * ch;
        (0..n).map(|i| u8::try_from((i * 7 + i / 13) % 256).unwrap()).collect()
    }

    #[test]
    fn round_trip_sizes() {
        for color in [PngColor::Rgba8, PngColor::Rgb8] {
            let ch = color.channels();
            // 1x1, odd sizes, row > 65535 bytes (16384 RGBA = 65537-byte filtered rows), data exactly 1 and 2 stored
            // blocks (5461x3 / 5461x6 RGBA: (1 + 4 * 5461) * 3 = 65535).
            for (w, h) in [(1, 1), (7, 3), (3, 7), (4097, 3), (16384, 2), (5461, 3), (5461, 6), (1, 70000)] {
                let px = pattern(w, h, ch);
                let png = encode_png(w, h, color, &px).unwrap();
                let (pw, ph, ct, out, _, blocks) = parse(&png);
                assert_eq!((pw, ph, ct), (w, h, color.color_type()));
                assert_eq!(out, px);
                let raw = (w as usize * ch + 1) * h as usize;
                assert_eq!(blocks, raw.div_ceil(MAX_STORED_BLOCK));
                if color == PngColor::Rgba8 && w == 5461 {
                    assert_eq!(raw % MAX_STORED_BLOCK, 0);
                }
            }
        }
    }

    #[test]
    fn multiple_idat_chunks() {
        let px = pattern(300, 300, 4);
        for idat in [1, 7, 4096, 65535, 65536] {
            let png = encode_with_idat_len(300, 300, PngColor::Rgba8, &px, idat).unwrap();
            let (_, _, _, out, idats, _) = parse(&png);
            assert_eq!(out, px);
            let raw = 1201 * 300usize; // (1 + 300 * 4) bytes per filtered row
            let zlen = 2 + 5 * raw.div_ceil(65535) + raw + 4;
            assert_eq!(idats, zlen.div_ceil(idat));
        }
        // The default limit: a > 1 MiB image gets several IDATs.
        let px = pattern(1024, 300, 4);
        let (_, _, _, out, idats, _) = parse(&encode_png(1024, 300, PngColor::Rgba8, &px).unwrap());
        assert_eq!(out, px);
        assert_eq!(idats, 2);
    }

    #[test]
    fn rejects_bad_input() {
        assert!(matches!(encode_png(0, 1, PngColor::Rgba8, &[]), Err(PngError::ZeroDimension { .. })));
        assert!(matches!(encode_png(1, 0, PngColor::Rgb8, &[]), Err(PngError::ZeroDimension { .. })));
        assert!(matches!(encode_png(0x8000_0000, 1, PngColor::Rgba8, &[]), Err(PngError::DimensionTooLarge { .. })));
        assert!(matches!(encode_png(2, 2, PngColor::Rgba8, &[0; 15]), Err(PngError::PixelLength { .. })));
        assert!(matches!(encode_png(2, 2, PngColor::Rgba8, &[0; 17]), Err(PngError::PixelLength { .. })));
        assert!(matches!(encode_png(2, 2, PngColor::Rgb8, &[0; 16]), Err(PngError::PixelLength { .. })));
        // Huge dims with a tiny buffer: a clean error, no allocation.
        match encode_png(PNG_MAX_DIM, PNG_MAX_DIM, PngColor::Rgba8, &[0; 4]) {
            Err(PngError::PixelLength { expected, actual: 4 }) => {
                assert_eq!(expected, u64::from(PNG_MAX_DIM) * u64::from(PNG_MAX_DIM) * 4);
            }
            Err(PngError::TooLarge) => {}
            other => panic!("{other:?}"),
        }
        assert_ne!(PngError::TooLarge.to_string(), "");
    }

    /// External-reader gate (ignored by default): set `XDEC_PNG_OUT` to a directory and run
    /// `cargo test -p xuastc-dec-cli -- --ignored --nocapture png_write_samples`. Writes `<name>.png` plus the raw
    /// pixels `<name>.raw` and `<name>.txt` (`width height channels`) so an external script can check that other
    /// readers (Python/PIL, basisu -compare) decode exactly these pixels.
    #[test]
    #[ignore = "needs XDEC_PNG_OUT"]
    fn png_write_samples() {
        let dir = std::path::PathBuf::from(std::env::var_os("XDEC_PNG_OUT").expect("set XDEC_PNG_OUT"));
        std::fs::create_dir_all(&dir).unwrap();
        let mut count = 0;
        for color in [PngColor::Rgba8, PngColor::Rgb8] {
            let ch = color.channels();
            for (w, h) in [(1, 1), (7, 3), (3, 7), (4097, 3), (16384, 2), (5461, 3), (5461, 6), (640, 480), (1, 70000)]
            {
                for kind in ["pattern", "alpha0", "alpha255", "alphaxor"] {
                    if ch == 3 && kind != "pattern" {
                        continue;
                    }
                    let mut px = pattern(w, h, ch);
                    if ch == 4 {
                        for (i, p) in px.chunks_exact_mut(4).enumerate() {
                            match kind {
                                "alpha0" => p[3] = 0,
                                "alpha255" => p[3] = 255,
                                "alphaxor" => {
                                    p[3] = u8::try_from(((i % w as usize) ^ (i / w as usize)) & 0xFF).unwrap();
                                }
                                _ => {}
                            }
                        }
                    }
                    let name = format!("{}_{w}x{h}_{kind}", if ch == 4 { "rgba" } else { "rgb" });
                    write_png_file(&dir.join(format!("{name}.png")), w, h, color, &px).unwrap();
                    std::fs::write(dir.join(format!("{name}.raw")), &px).unwrap();
                    std::fs::write(dir.join(format!("{name}.txt")), format!("{w} {h} {ch}\n")).unwrap();
                    count += 1;
                }
            }
        }
        println!("png_write_samples: wrote {count} PNGs to {}", dir.display());
    }
}
