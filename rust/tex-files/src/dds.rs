// dds.rs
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

//! BC7 `.dds` writers, in two header flavours.
//!
//! **`basisu -unpack` flavour** ([`dds_header`], [`dds_file`]; used by `xuastc-dec unpack`, pinned by the xcheck
//! `bc7_dds` gate): byte for byte what `basisu -unpack` writes for BC7
//! (`encoder/basisu_gpu_texture.cpp` `write_dds_file()` -> `encoder/3rdparty/tinydds.h` `TinyDDS_WriteImage()`):
//!
//! * a 128-byte DDS header: flags `CAPS | HEIGHT | WIDTH | PIXELFORMAT | MIPMAPCOUNT`, the TRUE pixel width and height of
//!   the top level (not padded to a multiple of 4), pitch / linear size 0, depth 0, the mip count; a `DX10` FOURCC pixel
//!   format; caps1 `TEXTURE | COMPLEX | MIPMAP` (also for one level), caps2 `CUBEMAP | 0xFC000` for cubemaps (basisu's
//!   tinydds value of `CUBEMAP_ALL`, not the spec's `0xFC00`: kept for byte compatibility);
//! * the 20-byte DX10 header: `DXGI_FORMAT_BC7_UNORM_SRGB` (99) if the KTX2 DFD transfer function is sRGB, else
//!   `DXGI_FORMAT_BC7_UNORM` (98) (`basisu -unpack`'s `actual_ktx2_srgb_transfer_func`), `TEXTURE2D`, `TEXTURECUBE` for
//!   cubemaps, the array size (array elements: images, or cubes for cubemaps; 1 for a plain texture or one cube);
//! * the blocks: array element 0's levels top to bottom, then element 1's, ... (each level `ceil(w / 4) x ceil(h / 4)`
//!   blocks; level sizes `max(1, top >> level)` as in the KTX2 file).
//!
//! A top level whose size is not a multiple of 4 is written with its true size and `ceil(w / 4) x ceil(h / 4)` blocks,
//! like `basisu -unpack` and the DDS format allow (matching basisu). Direct3D 10/11 require BC
//! textures' top level to be a multiple of 4: applications loading such files into D3D may have to pad them. That
//! choice lives in [`dds_header`] alone.
//!
//! **`basisu_pack` flavour** ([`pack_dds_header`], [`pack_dds_file`]; used by `rt-pack`): byte for byte what
//! `basisu_pack` writes for one BC7 level (`encoder/basisu_tex_pack.cpp` `build_dx10_header()` via
//! `write_dds_from_packed()`): flags `CAPS | HEIGHT | WIDTH | PIXELFORMAT | LINEARSIZE` (no `MIPMAPCOUNT` for one level),
//! linear size `ceil(w / 4) * ceil(h / 4) * 16`, depth 0, mip count 1, caps1 `TEXTURE` only (no `COMPLEX` / `MIPMAP` for
//! one level), caps2 0; the same `DX10` header (`BC7_UNORM_SRGB` / `BC7_UNORM`, `TEXTURE2D`, misc 0, array size 1), then
//! the blocks. The width and height are the texture's (`basisu_pack` writes the true size; its
//! `-ensure_divisible_by_4_replicate` / `_resize` make it the padded or resized one).

use crate::WriteError;

/// One array element: its levels, top to bottom, each `(width, height, blocks)`.
pub type DdsElement<'a> = Vec<(u32, u32, &'a [u8])>;

/// `DXGI_FORMAT_BC7_UNORM`.
const DXGI_BC7_UNORM: u32 = 98;
/// `DXGI_FORMAT_BC7_UNORM_SRGB`.
const DXGI_BC7_UNORM_SRGB: u32 = 99;

const DDSD_CAPS: u32 = 0x1;
const DDSD_HEIGHT: u32 = 0x2;
const DDSD_WIDTH: u32 = 0x4;
const DDSD_PIXELFORMAT: u32 = 0x1000;
const DDSD_MIPMAPCOUNT: u32 = 0x2_0000;
const DDSD_LINEARSIZE: u32 = 0x8_0000;
const DDSCAPS_COMPLEX: u32 = 0x8;
const DDSCAPS_TEXTURE: u32 = 0x1000;
const DDSCAPS_MIPMAP: u32 = 0x40_0000;
const DDSCAPS2_CUBEMAP: u32 = 0x200;
// NOTE: basisu's tinydds.h defines TINYDDS_DDSCAPS2_CUBEMAP_ALL as 0x0000FC000 (= 0xFC000), not the DDS spec's
// 0xFC00 (DDSCAPS2_CUBEMAP_POSITIVEX .. NEGATIVEZ), so basisu -unpack's cubemaps carry caps2 0xFC200. Kept
// byte-compatible with basisu; DX10 readers use the TEXTURECUBE misc flag.
const DDSCAPS2_CUBEMAP_ALL: u32 = 0xF_C000;
const DDPF_FOURCC: u32 = 0x4;
const RESOURCE_DIMENSION_TEXTURE2D: u32 = 3;
const RESOURCE_MISC_TEXTURECUBE: u32 = 0x4;

/// The fields that differ between the two header flavours (everything else is the same: magic, size 124, depth 0, the
/// `DX10` pixel format, `TEXTURE2D`).
struct HeaderFields {
    flags: u32,
    width: u32,
    height: u32,
    pitch_or_linear_size: u32,
    levels: u32,
    caps: u32,
    caps2: u32,
    dxgi: u32,
    misc: u32,
    array_size: u32,
}

/// Serializes the 148-byte DDS magic + `DDS_HEADER` + `DDS_HEADER_DXT10`.
fn build_header(f: &HeaderFields) -> Vec<u8> {
    let mut words: Vec<u32> = Vec::with_capacity(37);
    words.push(u32::from_le_bytes(*b"DDS "));
    words.extend_from_slice(&[124, f.flags, f.height, f.width, f.pitch_or_linear_size, 0, f.levels]);
    words.extend_from_slice(&[0; 11]); // dwReserved1
    words.extend_from_slice(&[32, DDPF_FOURCC, u32::from_le_bytes(*b"DX10"), 0, 0, 0, 0, 0]);
    words.extend_from_slice(&[f.caps, f.caps2, 0, 0, 0]);
    words.extend_from_slice(&[f.dxgi, RESOURCE_DIMENSION_TEXTURE2D, f.misc, f.array_size, 0]);
    debug_assert_eq!(words.len(), 37);
    words.iter().flat_map(|v| v.to_le_bytes()).collect()
}

/// The BC7 DXGI format for an sRGB or UNORM label.
fn bc7_dxgi(srgb: bool) -> u32 {
    if srgb { DXGI_BC7_UNORM_SRGB } else { DXGI_BC7_UNORM }
}

/// The 148-byte DDS + DX10 header of a BC7 texture, `basisu -unpack` flavour (module docs).
#[must_use]
pub fn dds_header(width: u32, height: u32, levels: u32, array_size: u32, cubemap: bool, srgb: bool) -> Vec<u8> {
    build_header(&HeaderFields {
        flags: DDSD_CAPS | DDSD_PIXELFORMAT | DDSD_MIPMAPCOUNT | DDSD_WIDTH | DDSD_HEIGHT,
        width,
        height,
        pitch_or_linear_size: 0,
        levels,
        caps: DDSCAPS_TEXTURE | DDSCAPS_COMPLEX | DDSCAPS_MIPMAP,
        caps2: if cubemap { DDSCAPS2_CUBEMAP | DDSCAPS2_CUBEMAP_ALL } else { 0 },
        dxgi: bc7_dxgi(srgb),
        misc: if cubemap { RESOURCE_MISC_TEXTURECUBE } else { 0 },
        array_size: array_size.max(1),
    })
}

/// A whole BC7 `.dds` file, `basisu -unpack` flavour: `elements` are the array elements (6 per cube for a cubemap), all
/// with the same level count and sizes.
///
/// # Errors
/// [`WriteError::Inconsistent`] if the elements disagree or a level has the wrong size or block count (never for a
/// decoded KTX2 file), [`WriteError::TooLarge`] for counts that don't fit the header, [`WriteError::OutOfMemory`] if
/// the file's buffer cannot be allocated.
pub fn dds_file(elements: &[DdsElement<'_>], cubemap: bool, srgb: bool) -> Result<Vec<u8>, WriteError> {
    let first = elements.first().ok_or(WriteError::Inconsistent("no images"))?;
    let &(w, h, _) = first.first().ok_or(WriteError::Inconsistent("no levels"))?;
    let levels = u32::try_from(first.len()).map_err(|_| WriteError::TooLarge)?;
    if elements.iter().any(|e| e.len() != first.len() || e.first().map(|l| (l.0, l.1)) != Some((w, h))) {
        return Err(WriteError::Inconsistent("the array elements differ in size or level count"));
    }
    let n = u32::try_from(elements.len()).map_err(|_| WriteError::TooLarge)?;
    let slices = if cubemap {
        if n % 6 != 0 {
            return Err(WriteError::Inconsistent("a cubemap needs 6 faces per cube"));
        }
        n / 6
    } else {
        n
    };
    // Check every level first and sum the payload, so the whole file is reserved once, fallibly (review 2026-11-24:
    // `unpack` holds every output in memory, so the allocator may refuse it).
    let mut payload: usize = 0;
    for e in elements {
        for (i, &(lw, lh, blocks)) in e.iter().enumerate() {
            let i = u32::try_from(i).map_err(|_| WriteError::TooLarge)?;
            let (ew, eh) = ((w.checked_shr(i).unwrap_or(0)).max(1), (h.checked_shr(i).unwrap_or(0)).max(1));
            if (lw, lh) != (ew, eh) || blocks.len() as u64 != u64::from(ew.div_ceil(4)) * u64::from(eh.div_ceil(4)) * 16
            {
                return Err(WriteError::Inconsistent("a level's size or block count doesn't match its mip level"));
            }
            payload = payload.checked_add(blocks.len()).ok_or(WriteError::OutOfMemory)?;
        }
    }
    let mut out = dds_header(w, h, levels, slices, cubemap, srgb);
    out.try_reserve_exact(payload).map_err(|_| WriteError::OutOfMemory)?;
    for e in elements {
        for &(_, _, blocks) in e {
            out.extend_from_slice(blocks);
        }
    }
    Ok(out)
}

/// The 148-byte DDS + DX10 header of a one-level 2D BC7 texture, `basisu_pack` flavour (module docs): flags
/// `CAPS | HEIGHT | WIDTH | PIXELFORMAT | LINEARSIZE`, linear size `ceil(w / 4) * ceil(h / 4) * 16`, mip count 1, caps
/// `TEXTURE`, array size 1.
///
/// # Errors
/// [`WriteError::TooLarge`] if the linear size doesn't fit the 32-bit field (only for sizes far above 16384 x 16384,
/// where `basisu_pack`'s `uint32_t` would wrap).
pub fn pack_dds_header(width: u32, height: u32, srgb: bool) -> Result<Vec<u8>, WriteError> {
    let linear_size = width
        .div_ceil(4)
        .checked_mul(height.div_ceil(4))
        .and_then(|n| n.checked_mul(16))
        .ok_or(WriteError::TooLarge)?;
    Ok(build_header(&HeaderFields {
        flags: DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT | DDSD_LINEARSIZE,
        width,
        height,
        pitch_or_linear_size: linear_size,
        levels: 1,
        caps: DDSCAPS_TEXTURE,
        caps2: 0,
        dxgi: bc7_dxgi(srgb),
        misc: 0,
        array_size: 1,
    }))
}

/// A whole one-level 2D BC7 `.dds` file, `basisu_pack` flavour: [`pack_dds_header`] then `blocks`
/// (`ceil(w / 4) * ceil(h / 4)` 16-byte blocks in raster order).
///
/// # Errors
/// [`WriteError::ZeroDimension`], [`WriteError::BlockDataLength`], [`WriteError::TooLarge`] or
/// [`WriteError::OutOfMemory`].
pub fn pack_dds_file(width: u32, height: u32, srgb: bool, blocks: &[u8]) -> Result<Vec<u8>, WriteError> {
    crate::check_blocks(width, height, blocks.len())?;
    let mut out = pack_dds_header(width, height, srgb)?;
    out.try_reserve_exact(blocks.len()).map_err(|_| WriteError::OutOfMemory)?;
    out.extend_from_slice(blocks);
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn header_fields() {
        let h = dds_header(61, 37, 6, 1, false, true);
        assert_eq!(h.len(), 148);
        let d = |i: usize| u32::from_le_bytes(h[i * 4..i * 4 + 4].try_into().unwrap());
        assert_eq!(&h[0..4], b"DDS ");
        assert_eq!((d(1), d(2), d(3), d(4), d(5), d(6), d(7)), (124, 0x2_1007, 37, 61, 0, 0, 6));
        assert_eq!((d(19), d(20), &h[84..88]), (32, 4, &b"DX10"[..]));
        assert_eq!((d(27), d(28)), (0x40_1008, 0));
        assert_eq!((d(32), d(33), d(34), d(35), d(36)), (99, 3, 0, 1, 0));
        let c = dds_header(8, 8, 1, 2, true, false);
        let d = |i: usize| u32::from_le_bytes(c[i * 4..i * 4 + 4].try_into().unwrap());
        assert_eq!((d(28), d(32), d(34), d(35)), (0xF_C200, 98, 4, 2));
    }

    #[test]
    fn file_layout_and_checks() {
        let a = vec![1u8; 16 * 4];
        let b = vec![2u8; 16];
        let e: DdsElement<'_> = vec![(5, 7, &a), (2, 3, &b)];
        let f = dds_file(&[e.clone(), e.clone()], false, false).unwrap();
        assert_eq!(f.len(), 148 + 2 * (64 + 16));
        assert_eq!(&f[148..148 + 64], &a[..]);
        assert_eq!(&f[148 + 64..148 + 80], &b[..]);
        assert!(dds_file(std::slice::from_ref(&e), true, false).is_err(), "a cubemap needs 6 faces");
        let bad: DdsElement<'_> = vec![(5, 7, &a), (3, 3, &b)];
        assert!(dds_file(&[bad], false, false).is_err(), "malformed mip chain");
    }

    /// The `basisu_pack` flavour, field by field (`build_dx10_header()` for one BC7 level, 2D, array size 1).
    #[test]
    fn pack_header_fields() {
        let h = pack_dds_header(61, 37, true).unwrap();
        assert_eq!(h.len(), 148);
        let d = |i: usize| u32::from_le_bytes(h[i * 4..i * 4 + 4].try_into().unwrap());
        assert_eq!(&h[0..4], b"DDS ");
        // flags CAPS|HEIGHT|WIDTH|PIXELFORMAT|LINEARSIZE, linear size 16 * 10 * 16, depth 0, mip count 1
        assert_eq!((d(1), d(2), d(3), d(4), d(5), d(6), d(7)), (124, 0x8_1007, 37, 61, 16 * 10 * 16, 0, 1));
        assert!((8..19).all(|i| d(i) == 0));
        assert_eq!((d(19), d(20), &h[84..88], d(22), d(26)), (32, 4, &b"DX10"[..], 0, 0));
        assert_eq!((d(27), d(28), d(29), d(30), d(31)), (0x1000, 0, 0, 0, 0));
        assert_eq!((d(32), d(33), d(34), d(35), d(36)), (99, 3, 0, 1, 0));
        let u = pack_dds_header(1, 1, false).unwrap();
        assert_eq!((&u[20..24], &u[128..132]), (&16u32.to_le_bytes()[..], &98u32.to_le_bytes()[..]));
        assert_eq!(pack_dds_header(u32::MAX, u32::MAX, false), Err(WriteError::TooLarge));
    }

    #[test]
    fn pack_file_layout_and_checks() {
        let blocks: Vec<u8> = (0u8..96).collect();
        let f = pack_dds_file(9, 7, false, &blocks).unwrap();
        assert_eq!(f.len(), 148 + 96);
        assert_eq!(&f[..148], &pack_dds_header(9, 7, false).unwrap()[..]);
        assert_eq!(&f[148..], &blocks[..]);
        assert_eq!(
            pack_dds_file(9, 7, false, &blocks[..80]),
            Err(WriteError::BlockDataLength { expected: 96, actual: 80 })
        );
        assert!(matches!(pack_dds_file(0, 7, false, &[]), Err(WriteError::ZeroDimension { .. })));
        assert!(pack_dds_file(9, 0, false, &[]).is_err());
    }
}
