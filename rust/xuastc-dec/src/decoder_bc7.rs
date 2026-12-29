// decoder_bc7.rs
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

//! XUASTC LDR -> BC7 ([`Decoder::decode_bc7`]): decode the image to RGBA8, deblock it if the policy says so, then
//! encode every 4x4 block with the `bc7f` crate's real-time BC7 encoder. No direct ("latent") ASTC -> BC7 transcode.
//!
//! This is the C++ `basisu_lowlevel_xuastc_ldr_transcoder::transcode_slice` for `block_format::cBC7`
//! (`cTFBC7_RGBA`) with `cDecodeFlagXUASTCLDRDisableFastBC7Transcoding` (1024) set, which turns off the C++'s direct
//! XUASTC -> BC7 fast paths (taken for 4x4 single-subset blocks and for 6x6, 8x6, 8x8 and 12x12 without deblocking
//! and without `cDecodeFlagsHighQuality`). The paths left, all decode -> (deblock) -> bc7f, are reproduced exactly:
//!
//! | C++ path (TC) | when | 4x4 input of destination block (x, y) |
//! |---|---|---|
//! | 4x4 direct (`basisu_transcoder.cpp`) | 4x4 blocks, no deblocking | void-extent block: `bc7f::pack_mode5_solid(solid_color >> 8)`; else the block's decoded texels |
//! | general (`basisu_transcoder.cpp`) | deblocking | deblocked padded image `P(min(x, pw - 1), min(y, ph - 1))` |
//! | row-buffered (`basisu_transcoder.cpp`) | otherwise | padded image `P(min(x, pw - 1), min(y, height - 1))` (rows clamped at the IMAGE height, columns at the padded width) |
//!
//! `pw` x `ph` is the padded block grid (`num_blocks_x * block_width` x `num_blocks_y * block_height`); the output is
//! `ceil(width / 4) x ceil(height / 4)` blocks. The encoder flags are the C++'s (`basisu_transcoder.cpp`): `cPackBC7FlagDefault`, or
//! `cPackBC7FlagDefaultPartiallyAnalytical` with `cDecodeFlagsHighQuality` ([`DecodeParams::bc7_high_quality`]),
//! plus `cPackBC7FlagExactOpaqueAlpha` with `cDecodeFlagsBC7ExactOpaqueAlpha`
//! ([`DecodeParams::bc7_exact_opaque_alpha`]). Every path calls `fast_pack_bc7_auto_rgba` if the level's stream
//! header says `has_alpha`, else `fast_pack_bc7_auto_rgb` (`basisu_transcoder.cpp`, the C++ `has_alpha` from the stream header
//! in all three paths); for the RGB encoder every texel's A is forced to 255 first, as the C++ does, so a file whose
//! header lies about having no alpha can't trip bc7f's Debug asserts (lossless for an honest no-alpha file: A is
//! already 255). Void-extent blocks keep their coded alpha (`pack_mode5_solid`). Threading: the destination block rows are encoded in contiguous bands on up to
//! [`DecodeParams::threads`] threads (capped at [`MAX_DEBLOCK_THREADS`], the calling thread included; if the OS
//! refuses a thread the others encode its bands); the output never depends on the thread count.

use super::{DecodeError, DecodeParams, Decoder, RgbaSink, alloc_bytes, concat_bands, deblock_padded};
use crate::astc_helpers::{DECODE_MODE_LDR8, DECODE_MODE_SRGB8, LogAstcBlock};
use crate::xuastc::deblock::MAX_DEBLOCK_THREADS;
use crate::xuastc::{BlockMeta, BlockSink, LevelInfo, StripeRows, XuastcError};
use std::sync::Mutex;
use std::sync::atomic::{AtomicUsize, Ordering};

/// An image encoded to BC7.
#[derive(Debug, Clone, PartialEq)]
#[non_exhaustive]
pub struct Bc7Image {
    /// Image width in pixels (the level's KTX2 width).
    pub width: u32,
    /// Image height in pixels.
    pub height: u32,
    /// Blocks per row: `ceil(width / 4)`.
    pub num_blocks_x: u32,
    /// Block rows: `ceil(height / 4)`.
    pub num_blocks_y: u32,
    /// `num_blocks_x * num_blocks_y` 16-byte BC7 blocks, raster order.
    pub blocks: Vec<u8>,
    /// The deblocking filter was applied before encoding.
    pub deblocked: bool,
    /// The `bc7f` flags used (`C_PACK_BC7_FLAG_*`).
    pub bc7f_flags: u32,
    /// The level stream's facts and header (`has_alpha` chose the RGBA or the RGB encoder).
    pub level_info: LevelInfo,
}

/// [`RgbaSink`] plus, for the 4x4 direct path, each block's void-extent color (C++ `m_solid_color_flag_ldr`,
/// `m_solid_color[c] >> 8`), one entry per block of the stripe in raster order.
struct Bc7Sink {
    rgba: RgbaSink,
    solid: Option<Vec<Option<[u8; 4]>>>,
}

impl BlockSink for Bc7Sink {
    fn put(&mut self, bx: u32, by: u32, blk: &LogAstcBlock, meta: BlockMeta) -> Result<(), XuastcError> {
        self.rgba.put(bx, by, blk, meta)?;
        if let Some(solid) = &mut self.solid {
            solid.try_reserve(1).map_err(|_| XuastcError::OutOfMemory)?;
            solid.push(if blk.solid_color_flag_ldr {
                #[allow(clippy::cast_possible_truncation)] // u16 >> 8 fits u8
                Some(blk.solid_color.map(|c| (c >> 8) as u8))
            } else {
                None
            });
        }
        Ok(())
    }
}

/// How the 4x4 encoder input is taken from the padded decoded image (module docs table).
#[derive(Clone, Copy)]
enum Fetch {
    /// 4x4 source, no deblocking: the source block itself (or `pack_mode5_solid` for a void extent).
    Direct4x4,
    /// Clamp rows at this height (the image height for the row-buffered path, the padded height for the general one).
    Clamped { max_y: u32 },
}

/// Encodes destination block rows `[row0, row1)` into `out` (exactly their bytes).
#[allow(clippy::too_many_arguments)]
fn encode_rows(
    out: &mut [u8],
    padded: &[u8],
    pw: u32,
    nbx: u32,
    row0: u32,
    row1: u32,
    fetch: Fetch,
    solid: &[Option<[u8; 4]>],
    has_alpha: bool,
    flags: u32,
) -> Result<(), DecodeError> {
    let internal = || DecodeError::Internal("bc7 encode index");
    let ph = u32::try_from(padded.len() / 4 / pw.max(1) as usize).map_err(|_| internal())?;
    for by in row0..row1 {
        for bx in 0..nbx {
            let o = ((by - row0) as usize * nbx as usize + bx as usize) * 16;
            let dst: &mut [u8; 16] = out.get_mut(o..o + 16).and_then(|s| s.try_into().ok()).ok_or_else(internal)?;
            if let Fetch::Direct4x4 = fetch {
                let si = by as usize * nbx as usize + bx as usize;
                if let Some(Some(c)) = solid.get(si) {
                    bc7f::bc7f::pack::pack_mode5_solid(dst, c);
                    continue;
                }
            }
            let mut px = [[0u8; 4]; 16];
            for y in 0..4u32 {
                for x in 0..4u32 {
                    let (sx, sy) = match fetch {
                        Fetch::Direct4x4 => (bx * 4 + x, by * 4 + y),
                        Fetch::Clamped { max_y } => ((bx * 4 + x).min(pw - 1), (by * 4 + y).min(max_y - 1)),
                    };
                    if sy >= ph {
                        return Err(internal());
                    }
                    let s = (sy as usize * pw as usize + sx as usize) * 4;
                    let p = padded.get(s..s + 4).ok_or_else(internal)?;
                    px.get_mut((y * 4 + x) as usize).ok_or_else(internal)?.copy_from_slice(p);
                }
            }
            if has_alpha {
                bc7f::bc7f::fast_pack_bc7_auto_rgba(dst, &px, flags);
            } else {
                // The stream header says it has no alpha, so bc7f's RGB-only encoder is used, which assumes A = 255 (its
                // RGB SSE checks `debug_assert` on it). Nothing checks that such a stream codes only RGB CEMs, so a
                // malformed/crafted file can lie and decode A < 255: force A = 255 to prevent bc7f's (Debug) asserts if
                // the file lied. For an honest no-alpha file A is already 255, so this is lossless.
                // PORTING NOTE: the C++ transcoder does the same (xuastc_bc7f_force_opaque_4x4() before every XUASTC
                // LDR -> BC7 bc7f RGB encode). Void-extent (solid) blocks still go to pack_mode5_solid with their coded
                // alpha, as in the C++.
                for p in &mut px {
                    p[3] = 255;
                }
                bc7f::bc7f::fast_pack_bc7_auto_rgb(dst, &px, flags);
            }
        }
    }
    Ok(())
}

/// One band's output rows and result, shared with the worker that takes the band.
type BandSlot<'s> = Mutex<(&'s mut [u8], Option<Result<(), DecodeError>>)>;

/// Encodes all `nby` destination block rows into `out` in `threads` (2..=[`MAX_DEBLOCK_THREADS`]) contiguous bands on
/// up to `threads` threads, the calling thread included, which take the bands in order. If the OS refuses a thread the
/// others (and the calling thread) encode its bands. Each band is encoded exactly as [`encode_rows`] serially, so the
/// output never depends on `threads`. Returns the first error in band order.
#[allow(clippy::too_many_arguments)]
fn encode_bands(
    out: &mut [u8],
    padded: &[u8],
    pw: u32,
    nbx: u32,
    nby: u32,
    threads: u32,
    fetch: Fetch,
    solid: &[Option<[u8; 4]>],
    has_alpha: bool,
    flags: u32,
) -> Result<(), DecodeError> {
    let rows_per_band = nby.div_ceil(threads.max(1));
    let band_bytes = (rows_per_band as usize * nbx as usize * 16).max(1);
    let slots: Vec<BandSlot<'_>> = out.chunks_mut(band_bytes).map(|c| Mutex::new((c, None))).collect();
    let next = AtomicUsize::new(0);
    let work = || {
        loop {
            let i = next.fetch_add(1, Ordering::Relaxed);
            let Some(slot) = slots.get(i) else { break };
            let Ok(mut g) = slot.lock() else { break };
            let row0 = u32::try_from(i).unwrap_or(u32::MAX).saturating_mul(rows_per_band).min(nby);
            let row1 = row0.saturating_add(rows_per_band).min(nby);
            let r = encode_rows(g.0, padded, pw, nbx, row0, row1, fetch, solid, has_alpha, flags);
            g.1 = Some(r);
        }
    };
    let helpers = (threads as usize).min(slots.len()).saturating_sub(1);
    std::thread::scope(|sc| {
        let handles: Vec<_> =
            (0..helpers).filter_map(|_| std::thread::Builder::new().spawn_scoped(sc, work).ok()).collect();
        work();
        for h in handles {
            // A panicking worker leaves its band's result unset: reported below.
            let _ = h.join();
        }
    });
    for slot in slots {
        match slot.into_inner().map_err(|_| DecodeError::Internal("bc7 encode thread panicked"))?.1 {
            Some(r) => r?,
            None => return Err(DecodeError::Internal("bc7 band not encoded (thread panicked)")),
        }
    }
    Ok(())
}

impl Decoder<'_> {
    /// Decodes image (level, layer, face) to RGBA8, deblocks it per `params.deblocking` (the same policy as
    /// [`Self::decode_rgba8`]) and encodes it to BC7 with the `bc7f` real-time encoder (module docs), byte-identical
    /// to the C++ transcoder's `cTFBC7_RGBA` output with `cDecodeFlagXUASTCLDRDisableFastBC7Transcoding`.
    /// `params.threads`, `params.max_pixels`, `params.bc7_high_quality` and `params.bc7_exact_opaque_alpha` apply.
    ///
    /// # Errors
    /// [`DecodeError::IndexOutOfRange`] (caller error), [`DecodeError::TooLarge`], [`DecodeError::Stream`],
    /// [`DecodeError::BlockDecode`], [`DecodeError::Deblock`], [`DecodeError::OutOfMemory`],
    /// [`DecodeError::Internal`] (an internal consistency check failed, e.g. a BC7 encode band was not produced).
    ///
    /// Memory: this decodes the whole padded block grid (`pw * ph * 4` bytes, plus a second copy when deblocking),
    /// while `params.max_pixels` budgets `width * height`, so a thin image with large blocks can use up to about 12x
    /// the budget's bytes. An allocation that cannot be made is [`DecodeError::OutOfMemory`], never a panic.
    pub fn decode_bc7(
        &self,
        level: u32,
        layer: u32,
        face: u32,
        params: &DecodeParams,
    ) -> Result<Bc7Image, DecodeError> {
        let img = self.image(level, layer, face)?;
        let prep = Self::prepare(&img, params.pixel_budget())?;
        let info = *prep.info();
        let deblock = self.will_deblock(params.deblocking);
        let (bw, bh) = (img.block_width, img.block_height);
        let pw = img.blocks_x.checked_mul(bw).ok_or(DecodeError::OutOfMemory)?;
        let ph = img.blocks_y.checked_mul(bh).ok_or(DecodeError::OutOfMemory)?;
        let direct4x4 = !deblock && bw == 4 && bh == 4;
        let mode = if info.header.srgb_decode_profile { DECODE_MODE_SRGB8 } else { DECODE_MODE_LDR8 };

        // Decode the whole padded block grid (the C++ paths read real decoded padding texels).
        let mut sinks: Vec<Bc7Sink> = prep
            .stripe_rows()
            .iter()
            .map(|&StripeRows { first_row, end_row }| {
                let y0 = u64::from(first_row) * u64::from(bh);
                let y1 = u64::from(end_row) * u64::from(bh);
                let cap = usize::try_from((y1 - y0) * u64::from(pw) * 4).unwrap_or(usize::MAX);
                #[allow(clippy::cast_possible_truncation)] // y0 <= ph
                Bc7Sink {
                    rgba: RgbaSink {
                        out: Vec::new(),
                        cap,
                        y0: y0 as u32,
                        canvas_w: pw,
                        canvas_h: ph,
                        bw,
                        bh,
                        mode,
                        err: None,
                    },
                    solid: if direct4x4 { Some(Vec::new()) } else { None },
                }
            })
            .collect();
        Self::run(&img, &prep, params.effective_threads(), &mut sinks, |s| s.rgba.err, false)?;
        let mut solid: Vec<Option<[u8; 4]>> = Vec::new();
        let mut bands = Vec::with_capacity(sinks.len());
        for s in sinks {
            if let Some(mut v) = s.solid {
                solid.try_reserve(v.len()).map_err(|_| DecodeError::OutOfMemory)?;
                solid.append(&mut v);
            }
            bands.push(s.rgba.out);
        }
        let mut padded = concat_bands(bands, u64::from(pw) * u64::from(ph) * 4)?;
        if direct4x4 && solid.len() as u64 != u64::from(img.blocks_x) * u64::from(img.blocks_y) {
            return Err(DecodeError::Internal("bc7: solid block list does not cover the level"));
        }
        if deblock {
            padded = deblock_padded(&img, &info, &padded, params.effective_threads())?;
        }

        let nbx = img.width.div_ceil(4);
        let nby = img.height.div_ceil(4);
        let fetch = if deblock {
            Fetch::Clamped { max_y: ph }
        } else if direct4x4 {
            Fetch::Direct4x4
        } else {
            Fetch::Clamped { max_y: img.height }
        };
        // The C++ flags (basisu_transcoder.cpp).
        let flags = bc7f::bc7f::rt_encode_bc7f_flags(params.bc7_high_quality, params.bc7_exact_opaque_alpha);
        let has_alpha = info.header.has_alpha;
        let mut out = alloc_bytes(u64::from(nbx) * u64::from(nby) * 16)?;

        let threads = params.effective_threads().min(MAX_DEBLOCK_THREADS).clamp(1, nby.max(1));
        if threads <= 1 {
            encode_rows(&mut out, &padded, pw, nbx, 0, nby, fetch, &solid, has_alpha, flags)?;
        } else {
            encode_bands(&mut out, &padded, pw, nbx, nby, threads, fetch, &solid, has_alpha, flags)?;
        }

        Ok(Bc7Image {
            width: img.width,
            height: img.height,
            num_blocks_x: nbx,
            num_blocks_y: nby,
            blocks: out,
            deblocked: deblock,
            bc7f_flags: flags,
            level_info: info,
        })
    }
}
