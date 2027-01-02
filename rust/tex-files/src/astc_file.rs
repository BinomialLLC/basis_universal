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

//! Reader and writer for `.astc` files (the ARM / astcenc container: a 16-byte header followed by raw 16-byte
//! physical ASTC blocks).
//!
//! Header layout (all multi-byte fields little-endian):
//!
//! | offset | size | field |
//! |---|---|---|
//! | 0 | 4 | magic `13 AB A1 5C` (0x5CA1AB13 as a little-endian u32) |
//! | 4 | 1 | block width (texels) |
//! | 5 | 1 | block height |
//! | 6 | 1 | block depth (1 for 2D) |
//! | 7 | 3 | image width (24-bit) |
//! | 10 | 3 | image height (24-bit) |
//! | 13 | 3 | image depth (24-bit, 1 for 2D) |
//!
//! The blocks follow in raster order (x fastest, then y, then z), `ceil(w / bw) * ceil(h / bh) * ceil(d / bd)` of
//! them. This tool handles 2D ASTC only: the block size must be one of the 14 2D sizes, and both the block depth
//! and the image depth must be 1. The data length must match the header exactly (no truncation, no trailing bytes).
//!
//! Nothing here panics on bad input: every problem is returned as an [`AstcFileError`]. The reader validates the
//! sizes against the actual byte count before allocating anything, so a hostile header cannot trigger a huge
//! allocation.

use std::fmt;
use std::path::Path;

/// The `.astc` magic, as stored on disk (0x5CA1AB13 little-endian).
pub const ASTC_MAGIC: [u8; 4] = [0x13, 0xAB, 0xA1, 0x5C];

/// Size of the `.astc` header in bytes.
pub const ASTC_HEADER_SIZE: usize = 16;

/// Size of one physical ASTC block in bytes.
pub const ASTC_BLOCK_SIZE: usize = 16;

/// Largest value a 24-bit header dimension field can hold.
pub const ASTC_MAX_DIM: u32 = 0x00FF_FFFF;

/// The 14 valid 2D ASTC block sizes (width, height), as listed in the ASTC specification.
pub const ASTC_2D_BLOCK_SIZES: [(u8, u8); 14] = [
    (4, 4),
    (5, 4),
    (5, 5),
    (6, 5),
    (6, 6),
    (8, 5),
    (8, 6),
    (8, 8),
    (10, 5),
    (10, 6),
    (10, 8),
    (10, 10),
    (12, 10),
    (12, 12),
];

/// Returns true if `(w, h)` is one of the 14 valid 2D ASTC block sizes.
#[must_use]
pub fn is_valid_2d_block_size(w: u8, h: u8) -> bool {
    ASTC_2D_BLOCK_SIZES.contains(&(w, h))
}

/// Why an `.astc` file (or an [`AstcFile::new`] request) was rejected.
#[non_exhaustive]
#[derive(Debug)]
pub enum AstcFileError {
    /// The file is shorter than the 16-byte header.
    TooShort {
        /// Actual file length in bytes.
        len: usize,
    },
    /// The first four bytes are not the `.astc` magic.
    BadMagic {
        /// The bytes found.
        found: [u8; 4],
    },
    /// The block size is not one of the 14 2D ASTC block sizes (this includes every 3D block size, depth != 1).
    InvalidBlockSize {
        /// Block width.
        width: u8,
        /// Block height.
        height: u8,
        /// Block depth.
        depth: u8,
    },
    /// The image width or height is zero.
    ZeroDimension {
        /// Image width.
        width: u32,
        /// Image height.
        height: u32,
    },
    /// The image depth is not 1 (0 is invalid, >1 is a 3D image, which this tool does not support).
    UnsupportedDepth {
        /// Image depth from the header.
        depth: u32,
    },
    /// A dimension does not fit the 24-bit header field ([`AstcFile::new`] only; the reader cannot see this).
    DimensionTooLarge {
        /// Image width.
        width: u32,
        /// Image height.
        height: u32,
    },
    /// The block data length does not match the header (truncated file, trailing bytes, or wrong buffer size).
    DataLength {
        /// Expected block data length in bytes (from the header).
        expected: u64,
        /// Actual block data length in bytes.
        actual: u64,
    },
    /// Reading or writing the file failed.
    Io(std::io::Error),
}

impl fmt::Display for AstcFileError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::TooShort { len } => {
                write!(f, "file is {len} bytes, shorter than the {ASTC_HEADER_SIZE}-byte .astc header")
            }
            Self::BadMagic { found } => write!(
                f,
                "bad .astc magic {:02X} {:02X} {:02X} {:02X} (expected 13 AB A1 5C)",
                found[0], found[1], found[2], found[3]
            ),
            Self::InvalidBlockSize { width, height, depth } => write!(
                f,
                "unsupported ASTC block size {width}x{height}x{depth} (only the 14 2D sizes, depth 1, are supported)"
            ),
            Self::ZeroDimension { width, height } => write!(f, "invalid image size {width}x{height} (zero dimension)"),
            Self::UnsupportedDepth { depth } => {
                write!(f, "unsupported image depth {depth} (only 2D images, depth 1, are supported)")
            }
            Self::DimensionTooLarge { width, height } => {
                write!(f, "image size {width}x{height} does not fit the 24-bit .astc header fields")
            }
            Self::DataLength { expected, actual } => {
                if actual < expected {
                    write!(f, "truncated .astc block data: {actual} bytes, expected {expected}")
                } else {
                    write!(f, ".astc block data is {actual} bytes, expected {expected} (trailing or wrong-size data)")
                }
            }
            Self::Io(e) => write!(f, "I/O error: {e}"),
        }
    }
}

impl std::error::Error for AstcFileError {}

/// A validated 2D `.astc` image: header fields plus the raw physical blocks.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct AstcFile {
    /// Block width in texels (one of the 2D ASTC sizes).
    block_width: u8,
    /// Block height in texels.
    block_height: u8,
    /// Image width in texels (1..=`ASTC_MAX_DIM`).
    width: u32,
    /// Image height in texels (1..=`ASTC_MAX_DIM`).
    height: u32,
    /// `blocks_x() * blocks_y()` physical blocks, 16 bytes each, raster order.
    blocks: Vec<u8>,
}

/// Number of blocks needed to cover `dim` texels with blocks of `block` texels (`block` >= 1).
fn blocks_for(dim: u32, block: u8) -> u32 {
    debug_assert!(block >= 1);
    dim.div_ceil(u32::from(block))
}

/// Expected block data size in bytes for the given (already validated) sizes. u64: 24-bit dims cannot overflow it
/// (at most 2^24 * 2^24 blocks * 16 bytes = 2^52).
fn expected_data_len(block_width: u8, block_height: u8, width: u32, height: u32) -> u64 {
    u64::from(blocks_for(width, block_width)) * u64::from(blocks_for(height, block_height)) * ASTC_BLOCK_SIZE as u64
}

/// Reads a 24-bit little-endian value.
fn read_u24(b: [u8; 3]) -> u32 {
    u32::from(b[0]) | (u32::from(b[1]) << 8) | (u32::from(b[2]) << 16)
}

/// Validates the block size and image size fields shared by the reader and [`AstcFile::new`].
fn validate_dims(block_width: u8, block_height: u8, width: u32, height: u32) -> Result<(), AstcFileError> {
    if !is_valid_2d_block_size(block_width, block_height) {
        return Err(AstcFileError::InvalidBlockSize { width: block_width, height: block_height, depth: 1 });
    }
    if width == 0 || height == 0 {
        return Err(AstcFileError::ZeroDimension { width, height });
    }
    if width > ASTC_MAX_DIM || height > ASTC_MAX_DIM {
        return Err(AstcFileError::DimensionTooLarge { width, height });
    }
    Ok(())
}

impl AstcFile {
    /// Builds an image from its parts, validating the block size, the image size (1..=2^24-1 each) and that
    /// `blocks` holds exactly `blocks_x * blocks_y` 16-byte blocks.
    ///
    /// # Errors
    /// [`AstcFileError::InvalidBlockSize`], [`AstcFileError::ZeroDimension`], [`AstcFileError::DimensionTooLarge`] or
    /// [`AstcFileError::DataLength`].
    pub fn new(
        block_width: u8,
        block_height: u8,
        width: u32,
        height: u32,
        blocks: Vec<u8>,
    ) -> Result<Self, AstcFileError> {
        validate_dims(block_width, block_height, width, height)?;
        let expected = expected_data_len(block_width, block_height, width, height);
        let actual = blocks.len() as u64; // usize -> u64 is lossless on every supported target
        if actual != expected {
            return Err(AstcFileError::DataLength { expected, actual });
        }
        Ok(Self { block_width, block_height, width, height, blocks })
    }

    /// Parses an in-memory `.astc` file. Checks, in order: header length, magic, block size (2D sizes only, block
    /// depth 1), image depth (must be 1), non-zero width/height, and the exact block data length.
    ///
    /// # Errors
    /// The first check that fails, as an [`AstcFileError`].
    pub fn parse(bytes: &[u8]) -> Result<Self, AstcFileError> {
        let Some((header, data)) = bytes.split_first_chunk::<ASTC_HEADER_SIZE>() else {
            return Err(AstcFileError::TooShort { len: bytes.len() });
        };
        let [m0, m1, m2, m3, bw, bh, bd, x0, x1, x2, y0, y1, y2, z0, z1, z2] = *header;
        let magic = [m0, m1, m2, m3];
        if magic != ASTC_MAGIC {
            return Err(AstcFileError::BadMagic { found: magic });
        }
        if bd != 1 || !is_valid_2d_block_size(bw, bh) {
            return Err(AstcFileError::InvalidBlockSize { width: bw, height: bh, depth: bd });
        }
        let (width, height, depth) = (read_u24([x0, x1, x2]), read_u24([y0, y1, y2]), read_u24([z0, z1, z2]));
        if depth != 1 {
            return Err(AstcFileError::UnsupportedDepth { depth });
        }
        validate_dims(bw, bh, width, height)?;
        let expected = expected_data_len(bw, bh, width, height);
        let actual = data.len() as u64; // usize -> u64 is lossless on every supported target
        if actual != expected {
            return Err(AstcFileError::DataLength { expected, actual });
        }
        // Allocation happens only now, bounded by the real input size.
        Ok(Self { block_width: bw, block_height: bh, width, height, blocks: data.to_vec() })
    }

    /// Reads and parses an `.astc` file from disk.
    ///
    /// # Errors
    /// [`AstcFileError::Io`] if the file can't be read, else as [`AstcFile::parse`].
    pub fn read_file(path: &Path) -> Result<Self, AstcFileError> {
        let bytes = std::fs::read(path).map_err(AstcFileError::Io)?;
        Self::parse(&bytes)
    }

    /// Serializes the image to `.astc` bytes (header + blocks). `parse(to_bytes(f)) == f` for every valid `f`.
    #[must_use]
    pub fn to_bytes(&self) -> Vec<u8> {
        let mut out = Vec::with_capacity(ASTC_HEADER_SIZE + self.blocks.len());
        out.extend_from_slice(&ASTC_MAGIC);
        out.extend_from_slice(&[self.block_width, self.block_height, 1]);
        // Width/height were validated to fit 24 bits; take the low 3 little-endian bytes.
        out.extend_from_slice(&self.width.to_le_bytes()[..3]);
        out.extend_from_slice(&self.height.to_le_bytes()[..3]);
        out.extend_from_slice(&[1, 0, 0]); // image depth 1
        out.extend_from_slice(&self.blocks);
        out
    }

    /// Writes the image to disk as an `.astc` file, atomically (`crate::outfile`).
    ///
    /// # Errors
    /// [`AstcFileError::Io`]: the write or rename error (the destination is untouched).
    pub fn write_file(&self, path: &Path) -> Result<(), AstcFileError> {
        crate::outfile::write_atomic(path, &self.to_bytes()).map_err(AstcFileError::Io)
    }

    /// Block width in texels.
    #[must_use]
    pub fn block_width(&self) -> u8 {
        self.block_width
    }

    /// Block height in texels.
    #[must_use]
    pub fn block_height(&self) -> u8 {
        self.block_height
    }

    /// Image width in texels.
    #[must_use]
    pub fn width(&self) -> u32 {
        self.width
    }

    /// Image height in texels.
    #[must_use]
    pub fn height(&self) -> u32 {
        self.height
    }

    /// Number of block columns.
    #[must_use]
    pub fn blocks_x(&self) -> u32 {
        blocks_for(self.width, self.block_width)
    }

    /// Number of block rows.
    #[must_use]
    pub fn blocks_y(&self) -> u32 {
        blocks_for(self.height, self.block_height)
    }

    /// The raw physical block data (`blocks_x * blocks_y * 16` bytes, raster order).
    #[must_use]
    pub fn blocks(&self) -> &[u8] {
        &self.blocks
    }

    /// Iterates over all blocks in raster order (x fastest), yielding `(bx, by, block)`.
    pub fn iter_blocks(&self) -> impl Iterator<Item = (u32, u32, &[u8; ASTC_BLOCK_SIZE])> + '_ {
        // blocks_x() >= 1 (width >= 1 was validated), so the division is safe. The u64 counter cannot wrap, and
        // i % bx < blocks_x and i / bx < blocks_y both fit u32, so the conversions never fail.
        let bx_count = u64::from(self.blocks_x());
        self.blocks.chunks_exact(ASTC_BLOCK_SIZE).zip(0u64..).filter_map(move |(chunk, i)| {
            Some((u32::try_from(i % bx_count).ok()?, u32::try_from(i / bx_count).ok()?, chunk.try_into().ok()?))
        })
    }

    /// Consumes the image, returning `(block_width, block_height, width, height, blocks)`.
    #[must_use]
    pub fn into_parts(self) -> (u8, u8, u32, u32, Vec<u8>) {
        (self.block_width, self.block_height, self.width, self.height, self.blocks)
    }

    /// Consumes the image, returning only the raw block data.
    #[must_use]
    pub fn into_blocks(self) -> Vec<u8> {
        self.blocks
    }

    /// The 16-byte physical block at block coordinates `(bx, by)`, or `None` if out of range.
    #[must_use]
    pub fn block(&self, bx: u32, by: u32) -> Option<&[u8; ASTC_BLOCK_SIZE]> {
        if bx >= self.blocks_x() || by >= self.blocks_y() {
            return None;
        }
        let index = usize::try_from(u64::from(by) * u64::from(self.blocks_x()) + u64::from(bx)).ok()?;
        let start = index.checked_mul(ASTC_BLOCK_SIZE)?;
        self.blocks.get(start..start.checked_add(ASTC_BLOCK_SIZE)?)?.try_into().ok()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Builds a header with the given fields.
    fn header(bw: u8, bh: u8, bd: u8, w: u32, h: u32, d: u32) -> Vec<u8> {
        let mut v = ASTC_MAGIC.to_vec();
        v.extend_from_slice(&[bw, bh, bd]);
        v.extend_from_slice(&w.to_le_bytes()[..3]);
        v.extend_from_slice(&h.to_le_bytes()[..3]);
        v.extend_from_slice(&d.to_le_bytes()[..3]);
        v
    }

    /// A valid file with distinct block contents.
    fn sample(bw: u8, bh: u8, w: u32, h: u32) -> Vec<u8> {
        let mut v = header(bw, bh, 1, w, h, 1);
        let n = expected_data_len(bw, bh, w, h);
        v.extend((0..n).map(|i| (i % 251) as u8));
        v
    }

    #[test]
    fn known_header_bytes() {
        // 4x4 blocks, 7x3 image: 2x1 blocks.
        let f = AstcFile::new(4, 4, 7, 3, vec![0xAA; 32]).unwrap();
        let b = f.to_bytes();
        assert_eq!(&b[..16], &[0x13, 0xAB, 0xA1, 0x5C, 4, 4, 1, 7, 0, 0, 3, 0, 0, 1, 0, 0]);
        assert_eq!(b.len(), 48);
        // 24-bit field byte order.
        let f = AstcFile::new(12, 12, 0x01_0203, 1, vec![0; 16 * usize::try_from(0x01_0203u32.div_ceil(12)).unwrap()])
            .unwrap();
        assert_eq!(&f.to_bytes()[7..10], &[0x03, 0x02, 0x01]);
    }

    #[test]
    fn round_trip_all_block_sizes() {
        for &(bw, bh) in &ASTC_2D_BLOCK_SIZES {
            for &(w, h) in &[(1, 1), (7, 3), (u32::from(bw), u32::from(bh)), (u32::from(bw) + 1, 33), (4097, 3)] {
                let bytes = sample(bw, bh, w, h);
                let f = AstcFile::parse(&bytes).unwrap();
                assert_eq!((f.block_width(), f.block_height(), f.width(), f.height()), (bw, bh, w, h));
                assert_eq!(u64::from(f.blocks_x()) * u64::from(f.blocks_y()) * 16, f.blocks().len() as u64);
                assert_eq!(f.to_bytes(), bytes);
                let last = f.block(f.blocks_x() - 1, f.blocks_y() - 1).unwrap();
                assert_eq!(&last[..], &bytes[bytes.len() - 16..]);
                assert!(f.block(f.blocks_x(), 0).is_none());
                let mut count = 0u64;
                for (bx, by, blk) in f.iter_blocks() {
                    assert_eq!(Some(blk), f.block(bx, by));
                    assert_eq!(u64::from(by) * u64::from(f.blocks_x()) + u64::from(bx), count);
                    count += 1;
                }
                assert_eq!(count, u64::from(f.blocks_x()) * u64::from(f.blocks_y()));
                assert_eq!(f.clone().into_blocks(), &bytes[16..]);
                let (pbw, pbh, pw, ph, pblocks) = f.clone().into_parts();
                assert_eq!(AstcFile::new(pbw, pbh, pw, ph, pblocks).unwrap(), f);
                assert!(f.block(0, f.blocks_y()).is_none());
            }
        }
    }

    #[test]
    fn rejects_malformed() {
        let good = sample(6, 6, 13, 7);
        assert!(AstcFile::parse(&good).is_ok());
        // Every truncation, including inside the header.
        for len in 0..good.len() {
            assert!(AstcFile::parse(&good[..len]).is_err(), "truncated to {len}");
        }
        for len in 0..16 {
            assert!(matches!(AstcFile::parse(&good[..len]), Err(AstcFileError::TooShort { .. })));
        }
        // Trailing data.
        let mut t = good.clone();
        t.push(0);
        assert!(matches!(AstcFile::parse(&t), Err(AstcFileError::DataLength { .. })));
        // Magic.
        for i in 0..4 {
            let mut m = good.clone();
            m[i] ^= 0x01;
            assert!(matches!(AstcFile::parse(&m), Err(AstcFileError::BadMagic { .. })));
        }
        // Block sizes: 3D, invalid 2D, zero.
        for (bw, bh, bd) in [(4, 4, 4), (6, 6, 6), (4, 4, 0), (4, 4, 2), (3, 3, 1), (4, 5, 1), (0, 0, 1), (12, 11, 1)] {
            let mut v = header(bw, bh, bd, 4, 4, 1);
            v.extend_from_slice(&[0; 16]);
            assert!(matches!(AstcFile::parse(&v), Err(AstcFileError::InvalidBlockSize { .. })), "{bw}x{bh}x{bd}");
        }
        // Image depth.
        for d in [0, 2, 0xFF_FFFF] {
            let mut v = header(4, 4, 1, 4, 4, d);
            v.extend_from_slice(&[0; 16]);
            assert!(matches!(AstcFile::parse(&v), Err(AstcFileError::UnsupportedDepth { .. })));
        }
        // Zero width / height.
        for (w, h) in [(0, 4), (4, 0), (0, 0)] {
            let v = header(4, 4, 1, w, h, 1);
            assert!(matches!(AstcFile::parse(&v), Err(AstcFileError::ZeroDimension { .. })));
        }
        // Huge header with tiny data: rejected without allocating.
        let v = header(4, 4, 1, ASTC_MAX_DIM, ASTC_MAX_DIM, 1);
        match AstcFile::parse(&v) {
            Err(AstcFileError::DataLength { expected, actual: 0 }) => {
                assert_eq!(expected, u64::from(ASTC_MAX_DIM.div_ceil(4)).pow(2) * 16);
            }
            other => panic!("{other:?}"),
        }
        // Every error formats.
        for e in [
            AstcFile::parse(&[]).unwrap_err(),
            AstcFile::parse(&t).unwrap_err(),
            AstcFile::parse(&good[..20]).unwrap_err(),
        ] {
            assert_ne!(e.to_string(), "");
        }
    }

    #[test]
    fn new_validates() {
        assert!(AstcFile::new(4, 4, 4, 4, vec![0; 16]).is_ok());
        assert!(matches!(AstcFile::new(4, 4, 4, 4, vec![0; 15]), Err(AstcFileError::DataLength { .. })));
        assert!(matches!(AstcFile::new(4, 4, 4, 4, vec![0; 32]), Err(AstcFileError::DataLength { .. })));
        assert!(matches!(AstcFile::new(3, 3, 4, 4, vec![0; 16]), Err(AstcFileError::InvalidBlockSize { .. })));
        assert!(matches!(AstcFile::new(4, 4, 0, 4, vec![]), Err(AstcFileError::ZeroDimension { .. })));
        assert!(matches!(
            AstcFile::new(12, 12, ASTC_MAX_DIM + 1, 1, vec![]),
            Err(AstcFileError::DimensionTooLarge { .. })
        ));
    }

    /// Corpus gate (ignored by default): set `XDEC_ASTC_CORPUS` to a directory (e.g. a local `.astc` test corpus) and run
    /// `cargo test -p tex-files -- --ignored --nocapture astc_corpus`. Every `.astc` below it must parse and
    /// re-serialize byte-identically; a fixed set of corrupted variants of each must be rejected.
    #[test]
    #[ignore = "needs XDEC_ASTC_CORPUS"]
    fn astc_corpus() {
        let root = std::env::var_os("XDEC_ASTC_CORPUS").expect("set XDEC_ASTC_CORPUS");
        let mut stack = vec![std::path::PathBuf::from(root)];
        let (mut files, mut identical, mut variants, mut rejected) = (0u32, 0u32, 0u32, 0u32);
        let mut failures = Vec::new();
        while let Some(dir) = stack.pop() {
            for entry in std::fs::read_dir(&dir).unwrap() {
                let path = entry.unwrap().path();
                if path.is_dir() {
                    stack.push(path);
                    continue;
                }
                if !path.extension().is_some_and(|e| e.eq_ignore_ascii_case("astc")) {
                    continue;
                }
                files += 1;
                let bytes = std::fs::read(&path).unwrap();
                match AstcFile::parse(&bytes) {
                    Ok(f) if f.to_bytes() == bytes => identical += 1,
                    Ok(_) => failures.push(format!("{}: round trip differs", path.display())),
                    Err(e) => failures.push(format!("{}: {e}", path.display())),
                }
                // A valid file has a header and at least one block; anything smaller already failed parse above
                // (reported in `failures`), and the variant slicing below needs that minimum length.
                if bytes.len() < ASTC_HEADER_SIZE + ASTC_BLOCK_SIZE {
                    continue;
                }
                // Corrupted variants: every one must be rejected.
                let mut bad: Vec<Vec<u8>> = vec![
                    bytes[..0].to_vec(),
                    bytes[..15].to_vec(),
                    bytes[..16].to_vec(),
                    bytes[..bytes.len() - 1].to_vec(),
                    bytes[..bytes.len() - 16].to_vec(),
                    [bytes.as_slice(), &[0]].concat(),
                    [bytes.as_slice(), &[0; 16]].concat(),
                ];
                for (i, v) in [(0usize, 0x00u8), (3, 0x00), (4, 3), (5, 0), (6, 2), (6, 0), (13, 2), (13, 0)] {
                    let mut m = bytes.clone();
                    m[i] = v;
                    bad.push(m);
                }
                for v in bad {
                    variants += 1;
                    if AstcFile::parse(&v).is_err() {
                        rejected += 1;
                    } else {
                        failures.push(format!("{}: corrupted variant accepted", path.display()));
                    }
                }
            }
        }
        println!(
            "astc_corpus: {files} files, {identical} byte-identical round trips, {rejected}/{variants} corrupted variants rejected"
        );
        assert!(failures.is_empty(), "{failures:#?}");
        assert!(files > 0);
    }
}
