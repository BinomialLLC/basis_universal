// ktx2.rs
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

//! Uncompressed `.ktx2` writer for one 2D level of BC7 or ASTC LDR 4x4 blocks: byte for byte what `basisu_pack
//! -ktx2_no_zstandard` writes for these formats (`encoder/basisu_tex_pack_containers.cpp` `write_ktx2_from_packed()`),
//! except the `KTXwriter` value, which is the caller's.
//!
//! Layout (all fields little-endian):
//!
//! | offset | bytes | contents |
//! |---|---|---|
//! | 0 | 12 | the KTX2 identifier `AB 4B 54 58 20 32 30 BB 0D 0A 1A 0A` |
//! | 12 | 36 | vkFormat, typeSize 1, pixelWidth, pixelHeight, pixelDepth 0, layerCount 0, faceCount 1, levelCount 1, supercompressionScheme 0 |
//! | 48 | 32 | dfdByteOffset 104, dfdByteLength 44, kvdByteOffset 148, kvdByteLength, sgdByteOffset 0, sgdByteLength 0 |
//! | 80 | 24 | the level index: byteOffset, byteLength, uncompressedByteLength (both the block data size) |
//! | 104 | 44 | the DFD (below) |
//! | 148 | kvdByteLength | key/value data sorted by key, each entry `u32 length` + `key\0value`, padded to 4 bytes |
//! | aligned to 16 | | the blocks (`mipPadding` to lcm(16, 4) = 16, zero bytes) |
//!
//! vkFormat: `VK_FORMAT_BC7_UNORM_BLOCK` (145) / `_SRGB_BLOCK` (146), `VK_FORMAT_ASTC_4x4_UNORM_BLOCK` (157) /
//! `_SRGB_BLOCK` (158).
//!
//! The DFD bytes are the ones our C++ writes (`build_ktx2_dfd()` and its `g_ktx2_formats` rows for BC7 and `ASTC_4x4`):
//! dfdTotalSize 44; vendorId 0 / descriptorType 0; versionNumber 2, descriptorBlockSize 40; colorModel
//! `KHR_DF_MODEL_BC7` (134) or `KHR_DF_MODEL_ASTC` (162), colorPrimaries BT709 (1), transferFunction sRGB (2) or linear
//! (1), flags 0; texelBlockDimension 3, 3, 0, 0; bytesPlane0 16; one sample: bitOffset 0, bitLength 127, channel 0
//! (color; 3 for ASTC with alpha, see below), no qualifiers, samplePosition 0, sampleLower 0, sampleUpper `0xFFFFFFFF`.
//!
//! **ASTC with alpha** is marked with channel id 3 (RGBA, `KTX2_DF_CHANNEL_UASTC_RGBA`), as `basisu` and `basisu_pack` do,
//! so basisu's transcoder knows the file has alpha (ASTC itself has no RGB/RGBA distinction). This is deliberate and
//! non-standard: the KTX2 spec requires 0, and `ktx validate` rejects these files.
//!
//! Keys: `KTXorientation` = `"ru\0"` when the image was flipped vertically (`-y_flip`), and `KTXwriter` = the writer
//! string plus its NUL. Sorted by key in byte order, so `KTXorientation` comes first.

use crate::WriteError;

/// The block formats this writer handles.
#[non_exhaustive]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Ktx2BlockFormat {
    /// BC7 (`VK_FORMAT_BC7_*_BLOCK`).
    Bc7,
    /// ASTC LDR 4x4 (`VK_FORMAT_ASTC_4x4_*_BLOCK`).
    Astc4x4,
}

impl Ktx2BlockFormat {
    /// The vkFormat for an sRGB or UNORM label.
    #[must_use]
    pub fn vk_format(self, srgb: bool) -> u32 {
        match (self, srgb) {
            (Self::Bc7, false) => 145,
            (Self::Bc7, true) => 146,
            (Self::Astc4x4, false) => 157,
            (Self::Astc4x4, true) => 158,
        }
    }

    /// The DFD colour model (`KHR_DF_MODEL_BC7` / `KHR_DF_MODEL_ASTC`).
    fn color_model(self) -> u32 {
        match self {
            Self::Bc7 => 134,
            Self::Astc4x4 => 162,
        }
    }
}

/// The KTX2 file identifier.
pub const KTX2_IDENTIFIER: [u8; 12] = [0xAB, 0x4B, 0x54, 0x58, 0x20, 0x32, 0x30, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A];

/// Bytes per block of both formats (also the level data alignment: lcm(16, 4)).
const BLOCK_BYTES: usize = 16;

/// The 44-byte data format descriptor (module docs). `has_alpha` only affects ASTC: its channel id is then 3, not 0.
#[must_use]
pub fn dfd(format: Ktx2BlockFormat, srgb: bool, has_alpha: bool) -> Vec<u8> {
    const NUM_SAMPLES: u32 = 1;
    let channel: u32 = if has_alpha && format == Ktx2BlockFormat::Astc4x4 { 3 } else { 0 };
    let block_size = 24 + 16 * NUM_SAMPLES;
    let transfer: u32 = if srgb { 2 } else { 1 };
    let primaries: u32 = 1;
    let words: [u32; 11] = [
        4 + block_size,                                             // dfdTotalSize
        0,                                                          // vendorId 0 (KHR), descriptorType 0 (basic)
        2 | (block_size << 16),                                     // versionNumber 2, descriptorBlockSize
        format.color_model() | (primaries << 8) | (transfer << 16), // colorModel, colorPrimaries, transferFunction, flags 0
        3 | (3 << 8),                                               // texelBlockDimension0..3: 4x4x1x1 (minus 1)
        16,                                                         // bytesPlane0..3
        0,                                                          // bytesPlane4..7
        (127 << 16) | (channel << 24), // bitOffset 0, bitLength 128 - 1, channel, no qualifiers
        0,                             // samplePosition0..3
        0,                             // sampleLower
        0xFFFF_FFFF,                   // sampleUpper
    ];
    words.iter().flat_map(|w| w.to_le_bytes()).collect()
}

/// Appends a little-endian u32.
fn put_u32(out: &mut Vec<u8>, v: u32) {
    out.extend_from_slice(&v.to_le_bytes());
}

/// Appends a little-endian u64.
fn put_u64(out: &mut Vec<u8>, v: u64) {
    out.extend_from_slice(&v.to_le_bytes());
}

/// The key/value data: `KTXorientation` "ru" (when `y_flipped`) and `KTXwriter`, sorted by key, each entry padded to 4.
/// Errors if the writer string contains a NUL (it must be one NUL-terminated UTF-8 string) or is absurdly long.
fn key_value_data(writer: &str, y_flipped: bool) -> Result<Vec<u8>, WriteError> {
    if writer.as_bytes().contains(&0) {
        return Err(WriteError::WriterContainsNul);
    }
    let mut kvs: Vec<(&[u8], Vec<u8>)> = Vec::with_capacity(2);
    let mut w = writer.as_bytes().to_vec();
    w.push(0);
    kvs.push((b"KTXwriter", w));
    if y_flipped {
        kvs.push((b"KTXorientation", b"ru\0".to_vec()));
    }
    kvs.sort_by(|a, b| a.0.cmp(b.0));
    let mut kvd = Vec::new();
    for (k, v) in &kvs {
        let len = u32::try_from(k.len() + 1 + v.len()).map_err(|_| WriteError::TooLarge)?;
        put_u32(&mut kvd, len);
        kvd.extend_from_slice(k);
        kvd.push(0);
        kvd.extend_from_slice(v);
        while kvd.len() % 4 != 0 {
            kvd.push(0);
        }
    }
    Ok(kvd)
}

/// A whole uncompressed `.ktx2` file holding one 2D level of `format` blocks (module docs): `width` x `height` texels,
/// `blocks` = `ceil(w / 4) * ceil(h / 4)` 16-byte blocks in raster order, the sRGB or UNORM vkFormat, the RGBA mark if
/// `has_alpha` (ASTC only), `KTXorientation` "ru" if `y_flipped`, and `KTXwriter` = `writer`.
///
/// # Errors
/// [`WriteError::ZeroDimension`], [`WriteError::BlockDataLength`], [`WriteError::WriterContainsNul`], or
/// [`WriteError::TooLarge`] if a size doesn't fit the header fields.
#[allow(clippy::too_many_arguments)] // the file's header fields, one caller
pub fn ktx2_file(
    format: Ktx2BlockFormat,
    width: u32,
    height: u32,
    srgb: bool,
    has_alpha: bool,
    y_flipped: bool,
    writer: &str,
    blocks: &[u8],
) -> Result<Vec<u8>, WriteError> {
    crate::check_blocks(width, height, blocks.len())?;
    let kvd = key_value_data(writer, y_flipped)?;
    let dfd = dfd(format, srgb, has_alpha);

    let dfd_ofs: u32 = 48 + 32 + 24; // header, index, one level index entry
    let too_large = |_| WriteError::TooLarge;
    let dfd_len = u32::try_from(dfd.len()).map_err(too_large)?;
    let kvd_ofs = dfd_ofs.checked_add(dfd_len).ok_or(WriteError::TooLarge)?;
    let kvd_len = u32::try_from(kvd.len()).map_err(too_large)?;
    let data_start = kvd_ofs.checked_add(kvd_len).ok_or(WriteError::TooLarge)? as usize;
    let level_ofs = data_start.checked_next_multiple_of(BLOCK_BYTES).ok_or(WriteError::TooLarge)?;
    let level_len = blocks.len() as u64;

    let mut out = Vec::with_capacity(level_ofs.checked_add(blocks.len()).ok_or(WriteError::TooLarge)?);
    out.extend_from_slice(&KTX2_IDENTIFIER);
    put_u32(&mut out, format.vk_format(srgb));
    put_u32(&mut out, 1); // typeSize
    put_u32(&mut out, width);
    put_u32(&mut out, height);
    put_u32(&mut out, 0); // pixelDepth
    put_u32(&mut out, 0); // layerCount (0: not an array)
    put_u32(&mut out, 1); // faceCount
    put_u32(&mut out, 1); // levelCount
    put_u32(&mut out, 0); // supercompressionScheme: none
    put_u32(&mut out, dfd_ofs);
    put_u32(&mut out, dfd_len);
    put_u32(&mut out, kvd_ofs); // kvd is never empty (KTXwriter)
    put_u32(&mut out, kvd_len);
    put_u64(&mut out, 0); // sgdByteOffset
    put_u64(&mut out, 0); // sgdByteLength
    put_u64(&mut out, level_ofs as u64);
    put_u64(&mut out, level_len); // byteLength
    put_u64(&mut out, level_len); // uncompressedByteLength
    debug_assert_eq!(out.len(), dfd_ofs as usize);
    out.extend_from_slice(&dfd);
    out.extend_from_slice(&kvd);
    out.resize(level_ofs, 0);
    out.extend_from_slice(blocks);
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn u32_at(b: &[u8], ofs: usize) -> u32 {
        u32::from_le_bytes(b[ofs..ofs + 4].try_into().unwrap())
    }

    fn u64_at(b: &[u8], ofs: usize) -> u64 {
        u64::from_le_bytes(b[ofs..ofs + 8].try_into().unwrap())
    }

    #[test]
    fn dfd_bytes() {
        // BC7 sRGB: model 134, BT709, sRGB transfer.
        let d = dfd(Ktx2BlockFormat::Bc7, true, false);
        let want: Vec<u32> =
            vec![44, 0, 2 | (40 << 16), 0x86 | (1 << 8) | (2 << 16), 0x303, 16, 0, 127 << 16, 0, 0, u32::MAX];
        assert_eq!(d, want.iter().flat_map(|w| w.to_le_bytes()).collect::<Vec<u8>>());
        assert_eq!(dfd(Ktx2BlockFormat::Bc7, true, true), d, "BC7 never marks alpha");
        let a = dfd(Ktx2BlockFormat::Astc4x4, false, false);
        assert_eq!(u32_at(&a, 12), 0xA2 | (1 << 8) | (1 << 16));
        assert_eq!(a.len(), 44);
        // ASTC with alpha: only the channel id changes, 0 -> 3 (basisu_pack's bytes).
        let mut want = a.clone();
        want[31] = 3;
        assert_eq!(dfd(Ktx2BlockFormat::Astc4x4, false, true), want);
    }

    #[test]
    fn layout_and_keys() {
        let blocks: Vec<u8> = (0u8..=255).cycle().take(16 * 3 * 2).collect();
        for (fmt, srgb, vk) in [
            (Ktx2BlockFormat::Bc7, false, 145),
            (Ktx2BlockFormat::Bc7, true, 146),
            (Ktx2BlockFormat::Astc4x4, false, 157),
            (Ktx2BlockFormat::Astc4x4, true, 158),
        ] {
            for flip in [false, true] {
                let f = ktx2_file(fmt, 9, 5, srgb, false, flip, "rt-pack v0.1.0", &blocks).unwrap();
                assert_eq!(&f[..12], &KTX2_IDENTIFIER);
                let hdr: Vec<u32> = (0..9).map(|i| u32_at(&f, 12 + 4 * i)).collect();
                assert_eq!(hdr, vec![vk, 1, 9, 5, 0, 0, 1, 1, 0]);
                assert_eq!((u32_at(&f, 48), u32_at(&f, 52), u32_at(&f, 56)), (104, 44, 148));
                assert_eq!((u64_at(&f, 64), u64_at(&f, 72)), (0, 0));
                let kvd_len = u32_at(&f, 60) as usize;
                let kvd = &f[148..148 + kvd_len];
                let mut want = Vec::new();
                if flip {
                    want.extend_from_slice(&18u32.to_le_bytes());
                    want.extend_from_slice(b"KTXorientation\0ru\0\0\0");
                }
                want.extend_from_slice(&25u32.to_le_bytes());
                want.extend_from_slice(b"KTXwriter\0rt-pack v0.1.0\0\0\0\0");
                assert_eq!(kvd, &want[..]);
                let ofs = usize::try_from(u64_at(&f, 80)).unwrap();
                assert_eq!(ofs % 16, 0);
                assert!(ofs >= 148 + kvd_len && ofs < 148 + kvd_len + 16);
                assert!(f[148 + kvd_len..ofs].iter().all(|&b| b == 0));
                assert_eq!((u64_at(&f, 88), u64_at(&f, 96)), (96, 96));
                assert_eq!(&f[ofs..], &blocks[..]);
            }
        }
    }

    #[test]
    fn rejects_bad_arguments() {
        let b = [0u8; 16];
        assert!(ktx2_file(Ktx2BlockFormat::Bc7, 4, 4, false, false, false, "w", &b).is_ok());
        assert!(ktx2_file(Ktx2BlockFormat::Bc7, 0, 4, false, false, false, "w", &[]).is_err());
        assert!(ktx2_file(Ktx2BlockFormat::Bc7, 4, 0, false, false, false, "w", &[]).is_err());
        assert!(ktx2_file(Ktx2BlockFormat::Bc7, 5, 4, false, false, false, "w", &b).is_err(), "needs 2 blocks");
        assert!(ktx2_file(Ktx2BlockFormat::Bc7, 4, 4, false, false, false, "w\0x", &b).is_err(), "NUL in writer");
        assert!(ktx2_file(Ktx2BlockFormat::Astc4x4, u32::MAX, u32::MAX, false, false, false, "w", &b).is_err());
    }
}
