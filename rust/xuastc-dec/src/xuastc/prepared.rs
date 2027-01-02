// prepared.rs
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

//! [`PreparedLevel`], the XUASTC LDR level stream API: [`PreparedLevel::new`] validates a level (container, stripe
//! headers, Zstd side streams), then [`PreparedLevel::decode_with_sinks`] hands its blocks to one caller-provided sink
//! per stripe (the image decoder, [`crate::decoder`], writes texels into its own per-stripe row bands this way) and
//! [`PreparedLevel::decode_blocks`] collects the logical blocks; both decode serially or on a capped number of threads
//! with identical output. Container validation, side-stream decompression and the stripe decoder are those of
//! [`super::level`], and `run_stripes` is the one stripe scheduler.
//!
//! C++: `xuastc_decoded_image::decode` with `allow_parallel_decoding` (`basisu_transcoder.cpp`): the init callback check, then each
//! stripe's blocks in raster order, stripes possibly concurrent.

use super::block_dec::{BlockSink, STOPPED};
use super::error::XuastcError;
use super::level::{DecodedLevel, ExpectedLayout, LevelInfo, Limits, Plan, collect_blocks, plan};
use std::sync::Mutex;
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};

/// The block rows `[first_row, end_row)` one stripe decodes. Stripes are consecutive and cover every row.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct StripeRows {
    /// First block row.
    pub first_row: u32,
    /// One past the last block row.
    pub end_row: u32,
}

/// A level whose container, stripe headers and Zstd side streams are validated (and decompressed), ready to decode.
///
/// To inspect a level without decoding it, use `PreparedLevel::new(data, None, None)?.info()`. Most callers want the
/// image-level [`crate::Decoder`] instead, which finds the levels in a `.ktx2` file and outputs ASTC blocks or RGBA8.
///
/// C++: the validation part of `astc_ldr_t::xuastc_ldr_decompress_image` (`basisu_transcoder.cpp`) up to the init callback, then
/// `xuastc_decoded_image::decode` (`basisu_transcoder.cpp`) with the block callback.
pub struct PreparedLevel<'a> {
    plan: Plan<'a>,
    info: LevelInfo,
    rows: Vec<StripeRows>,
}

impl core::fmt::Debug for PreparedLevel<'_> {
    fn fmt(&self, f: &mut core::fmt::Formatter<'_>) -> core::fmt::Result {
        f.debug_struct("PreparedLevel").field("info", &self.info).field("rows", &self.rows).finish_non_exhaustive()
    }
}

/// One stripe's sink and result, shared with the worker that takes the stripe.
type Slot<'s, S> = Mutex<(&'s mut S, Option<Result<(), XuastcError>>)>;

// PORTING NOTE: threading is optional; serial is the reference. The output never depends on the thread count.
/// Decodes every stripe of `plan` into `sinks[i]`: serially for `threads <= 1` or a single stripe, else on
/// `min(threads, stripes)` threads (the calling thread included) that take the stripes in order. If the OS refuses a
/// thread the others (and the calling thread) do its share. The blocks a sink receives never depend on `threads`.
/// Returns the first error in stripe order (stripes stopped because another failed are skipped).
pub(super) fn run_stripes<S: BlockSink + Send>(
    plan: &Plan<'_>,
    threads: u32,
    sinks: &mut [S],
) -> Result<(), XuastcError> {
    let n = sinks.len();
    if n != plan.stripes.len() {
        debug_assert!(false, "run_stripes: {n} sinks for {} stripes", plan.stripes.len());
        return Err(XuastcError::InvalidArgument("one sink per stripe required"));
    }
    let workers = (threads as usize).min(n);
    if workers <= 1 {
        for (i, s) in sinks.iter_mut().enumerate() {
            plan.decode_stripe(i, None, s)?;
        }
        return Ok(());
    }
    let stop = AtomicBool::new(false);
    let next = AtomicUsize::new(0);
    let slots: Vec<Slot<'_, S>> = sinks.iter_mut().map(|s| Mutex::new((s, None))).collect();
    let work = || {
        loop {
            let i = next.fetch_add(1, Ordering::Relaxed);
            let Some(slot) = slots.get(i) else { break };
            let Ok(mut g) = slot.lock() else { break };
            let r = plan.decode_stripe(i, Some(&stop), &mut *g.0);
            if r.is_err() {
                stop.store(true, Ordering::Release);
            }
            g.1 = Some(r);
        }
    };
    std::thread::scope(|sc| {
        let handles: Vec<_> =
            (1..workers).filter_map(|_| std::thread::Builder::new().spawn_scoped(sc, work).ok()).collect();
        work();
        for h in handles {
            // A panicking worker leaves its stripe's result unset: reported below.
            let _ = h.join();
        }
    });
    let mut stopped = false;
    for slot in slots {
        let r = slot.into_inner().map_err(|_| XuastcError::Internal("stripe thread panicked"))?.1;
        match r {
            Some(Err(e)) if e == STOPPED => stopped = true,
            Some(Err(e)) => return Err(e),
            Some(Ok(())) => {}
            None => return Err(XuastcError::Internal("stripe not decoded (thread panicked)")),
        }
    }
    if stopped {
        return Err(XuastcError::Internal("stripes stopped without an error"));
    }
    Ok(())
}

impl<'a> PreparedLevel<'a> {
    /// Validates the level stream `data`. The expected layout (C++: the transcoder's init callback, `basisu_transcoder.cpp`)
    /// and the block budget `max_blocks` (`None` = [`super::level::DEFAULT_MAX_BLOCKS`]) are checked as soon as the level
    /// header is known, before any side stream is decompressed.
    ///
    /// # Errors
    /// Every C++ container / header / side stream rejection; [`XuastcError::Ktx2Mismatch`];
    /// [`XuastcError::TooManyBlocks`].
    pub fn new(data: &'a [u8], expect: Option<&ExpectedLayout>, max_blocks: Option<u64>) -> Result<Self, XuastcError> {
        let max_blocks = max_blocks.unwrap_or(super::level::DEFAULT_MAX_BLOCKS);
        let plan = plan(data, &Limits { expect, max_blocks })?;
        let info = plan.info();
        let rows = (0..plan.stripes.len())
            .map(|i| {
                let (first_row, end_row) = plan.stripe_rows(i);
                StripeRows { first_row, end_row }
            })
            .collect();
        Ok(Self { plan, info, rows })
    }

    /// The level's container facts and header.
    #[must_use]
    pub fn info(&self) -> &LevelInfo {
        &self.info
    }

    /// The block rows of each stripe, in stripe order.
    #[must_use]
    pub fn stripe_rows(&self) -> &[StripeRows] {
        &self.rows
    }

    /// Decodes every stripe into its own sink (`sinks[i]` gets stripe i's blocks, in raster order, each block once),
    /// on the calling thread for `threads <= 1`, else on up to `threads` threads (at most one per stripe). The blocks
    /// each sink receives do not depend on `threads`. After an error some sinks may have received some blocks.
    ///
    /// Determinism: the output and the accept / reject decision never depend on `threads`. Only WHICH error is
    /// returned for a level with several bad stripes may: in parallel, a stripe stops at its next block row once
    /// another has failed, so a lower stripe that would have failed later may be stopped first (the first real error
    /// in stripe order among the stripes that got that far is returned; serially it is always the lowest bad stripe's).
    ///
    /// # Errors
    /// The first error in stripe order (a stream error or one a sink returned); caller error: `sinks.len()` differs
    /// from the stripe count ([`XuastcError::InvalidArgument`], `debug_assert!`).
    pub fn decode_with_sinks<S: BlockSink + Send>(&self, threads: u32, sinks: &mut [S]) -> Result<(), XuastcError> {
        run_stripes(&self.plan, threads, sinks)
    }

    /// Decodes the whole level to logical ASTC blocks and their [`super::BlockMeta`], row-major, with
    /// [`Self::decode_with_sinks`]'s threading (`threads <= 1` = serial; the output never depends on it). The output
    /// grows as blocks are decoded (nothing is reserved from the header up front).
    ///
    /// # Errors
    /// As [`Self::decode_with_sinks`]; [`XuastcError::OutOfMemory`].
    pub fn decode_blocks(&self, threads: u32) -> Result<DecodedLevel, XuastcError> {
        collect_blocks(&self.plan, threads)
    }
}
