// arith.rs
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

//! Port of the XUASTC LDR range (arithmetic) decoder and its adaptive models: C++ namespace `basist::arith` in
//! `transcoder/basisu_transcoder_internal.h` (constants, `arith_bit_model`, `arith_gamma_contexts`, `arith_data_model`,
//! `arith_dec`). Spec: wiki `XUASTC-LDR-Range-Coding.md`.
//!
//! Only the decoder side is ported (no `arith_enc`, no price functions). Decoder-only items left out on purpose:
//! * `arith_dec::decode_rice`: never reached by the transcoder (`corrupt()`);
//! * the per-model decoder lookup tables (`ArithUseDecTables`, `update_dec_table`, `decode_sym_table`): a speed-up that
//!   decodes exactly the symbols of the binary search and is not part of a model's coding state (`hash_state` skips it).
//!   [`ArithDec::decode_sym`] implements the one rule
//!   all four C++ paths (<= 8 symbols, 9..16, > 16 binary search, table) share; the cross-check runs the C++ with the
//!   tables both on and off.
//!
//! Corrupt input: the C++ relies on u32 wrap-around (e.g. `value >= length` after a corrupt start, `basisu_transcoder_internal.h`). Every
//! operation here uses wrapping u32 arithmetic in the C++ order, so Rust accepts and rejects exactly what the C++
//! does, and nothing here can panic on any input bytes.
//!
//! Caller contract (later tracks): never call [`ArithDec::decode_sym`] on an uninitialized (0-symbol) model, and
//! never let stream data select one (e.g. a hybrid stripe's weight-side models). The C++ has undefined behaviour
//! there; this port returns symbol 0 and leaves the decoder and the model untouched (defined, never a panic, also in
//! Debug builds), but that result has no meaning in the format.

use core::fmt;

/// C++: `arith::ArithMaxSyms` (`basisu_transcoder_internal.h`). Largest data model alphabet.
pub const ARITH_MAX_SYMS: u32 = 2048;
/// C++: `arith::DMLenShift` (`basisu_transcoder_internal.h`). Data model probability precision (bits).
pub const DM_LEN_SHIFT: u32 = 15;
/// C++: `arith::DMMaxCount` (`basisu_transcoder_internal.h`). Data model total-count limit (halving threshold).
pub const DM_MAX_COUNT: u32 = 1 << DM_LEN_SHIFT;
/// C++: `arith::BMLenShift` (`basisu_transcoder_internal.h`). Bit model probability precision (bits).
pub const BM_LEN_SHIFT: u32 = 13;
/// C++: `arith::BMMaxCount` (`basisu_transcoder_internal.h`). Bit model count limit (halving threshold).
pub const BM_MAX_COUNT: u32 = 1 << BM_LEN_SHIFT;
/// C++: `arith::ArithMinLen` (`basisu_transcoder_internal.h`). Renormalisation threshold of the range length.
pub const ARITH_MIN_LEN: u32 = 1 << 24;
/// C++: `arith::ArithMaxLen` (`basisu_transcoder_internal.h`). The initial range length.
pub const ARITH_MAX_LEN: u32 = u32::MAX;
/// C++: `arith::ArithMinExpectedDataBufSize` (`basisu_transcoder_internal.h`). Shortest stream `init` accepts.
pub const ARITH_MIN_EXPECTED_DATA_BUF_SIZE: usize = 5;
/// C++: `arith::cARITH_GAMMA_MAX_TAIL_CTX` (`basisu_transcoder_internal.h`).
pub const ARITH_GAMMA_MAX_TAIL_CTX: usize = 4;
/// C++: `arith::cARITH_GAMMA_MAX_PREFIX_CTX` (`basisu_transcoder_internal.h`).
pub const ARITH_GAMMA_MAX_PREFIX_CTX: usize = 3;
/// C++: `arith_dec::cMaxGetBitsLen` (`basisu_transcoder_internal.h`). Largest `get_bits` width.
pub const MAX_GET_BITS_LEN: u32 = 20;

// PORTING NOTE: keep this nonstandard basis exactly (never "fix" it to the standard one). JS: BigInt (cold).
/// The priming self-check's FNV-1a 64 start value, exactly as the C++ writes it: `1469598103934665603ull`
/// (`basisu_transcoder.cpp`) = `0x1465_0FB0_739D_0383`. NOTE: this is NOT the standard FNV-1a 64 offset basis
/// (14695981039346656037 = `0xCBF2_9CE4_8422_2325`, which the wiki states): the C++ literal drops its last digit. The
/// golden hash `0xAD08C07FA7083F41` is defined with this value (spec correction flagged).
pub const FNV1A_64_OFFSET_BASIS: u64 = 1_469_598_103_934_665_603;
/// FNV-1a 64 prime (`basisu_transcoder_internal.h`).
pub const FNV1A_64_PRIME: u64 = 1_099_511_628_211;

/// One FNV-1a 64 step per byte of `v`, little endian (the same hash on every platform).
///
/// C++: `arith::fnv1a_u32` (`basisu_transcoder_internal.h`).
#[must_use]
pub fn fnv1a_u32(mut h: u64, v: u32) -> u64 {
    for b in v.to_le_bytes() {
        h ^= u64::from(b);
        h = h.wrapping_mul(FNV1A_64_PRIME);
    }
    h
}

/// `basisu::floor_log2i` (`transcoder/basisu.h`): the highest set bit's position; 0 for 0 and 1.
#[must_use]
pub const fn floor_log2i(v: u32) -> u32 {
    if v <= 1 { 0 } else { v.ilog2() }
}

/// Model setup errors (all caller errors: the XUASTC decoder only builds models with constant parameters).
///
/// C++: no equivalent type; the C++ only Debug-asserts these preconditions (noted per variant).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
#[non_exhaustive]
pub enum ArithError {
    /// `ArithDec::init`: the stream is shorter than [`ARITH_MIN_EXPECTED_DATA_BUF_SIZE`] (C++ returns false, `basisu_transcoder_internal.h`).
    BufferTooSmall,
    /// `ArithDataModel::init`: the alphabet size is outside `2..=ARITH_MAX_SYMS` (C++ Debug assert `basisu_transcoder_internal.h`).
    InvalidNumSyms,
    /// `ArithDataModel::prime` on a model with no symbols (C++ Debug assert `basisu_transcoder_internal.h`).
    ModelNotInitialized,
    /// `ArithDataModel::prime`: the count slice length differs from the alphabet size (C++ reads `n` counts).
    PrimeCountsLength,
    /// `ArithDataModel::prime`: a count outside `1..=DM_MAX_COUNT / 4` (C++ Debug assert `basisu_transcoder_internal.h`).
    PrimeCountOutOfRange,
    /// `ArithBitModel::prime`: `c0 == 0`, `c1 == 0` or `c0 + c1 >= BM_MAX_COUNT` (C++ Debug assert `basisu_transcoder_internal.h`).
    PrimeBitCounts,
    /// `xuastc_ldr_prime_models`: a model slice's length differs from its family's model count (C++: pointers, no
    /// check possible).
    PrimeFamilySize,
    /// `xuastc_ldr_prime_models`: an initialized model's alphabet differs from the prior table's (C++ returns false,
    /// `basisu_transcoder.cpp`).
    PrimeAlphabetMismatch,
    /// `xuastc_ldr_prime_models`: the priming self-check (golden hash) failed (C++ returns false,
    /// `basisu_transcoder.cpp`).
    PrimeSelfCheckFailed,
}

impl fmt::Display for ArithError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(match self {
            Self::BufferTooSmall => "range coder stream shorter than 5 bytes",
            Self::InvalidNumSyms => "data model alphabet size outside 2..=2048",
            Self::ModelNotInitialized => "data model not initialized",
            Self::PrimeCountsLength => "prime counts length differs from the alphabet size",
            Self::PrimeCountOutOfRange => "prime count outside 1..=8192",
            Self::PrimeBitCounts => "bit model prime counts invalid",
            Self::PrimeFamilySize => "model priming: a model array has the wrong length",
            Self::PrimeAlphabetMismatch => "model priming: a model's alphabet size differs from the prior's",
            Self::PrimeSelfCheckFailed => "model priming self-check failed",
        })
    }
}

impl std::error::Error for ArithError {}

/// Adaptive binary model.
///
/// C++: `arith::arith_bit_model` (`basisu_transcoder_internal.h`).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct ArithBitModel {
    /// Probability of a 0, scaled to `BM_MAX_COUNT` (snapshot made at the last update). Always in `1..BM_MAX_COUNT`.
    bit0_prob: u32,
    /// Live count of 0 bits.
    bit0_count: u32,
    /// Live count of all bits (always > `bit0_count`).
    bit_count: u32,
    /// Countdown to the next update (C++ `int`).
    bits_until_update: i32,
    /// Bits between updates.
    update_interval: u32,
}

impl Default for ArithBitModel {
    /// C++: `arith_bit_model::arith_bit_model` (`basisu_transcoder_internal.h`): a reset model.
    fn default() -> Self {
        Self {
            bit0_prob: 1 << (BM_LEN_SHIFT - 1),
            bit0_count: 1,
            bit_count: 2,
            bits_until_update: 4,
            update_interval: 4,
        }
    }
}

// PORTING NOTE: u32 `wrapping_*` = mod 2^32. JS: `Math.imul(a, b) >>> 0`, `(a + b) >>> 0`; Python: `& 0xFFFFFFFF`.
impl ArithBitModel {
    /// A reset model (same as `Default`).
    ///
    /// C++: `arith_bit_model::arith_bit_model` (`basisu_transcoder_internal.h`).
    #[must_use]
    pub fn new() -> Self {
        Self::default()
    }

    /// C++: `arith_bit_model::init` (`basisu_transcoder_internal.h`): same as [`Self::reset`].
    pub fn init(&mut self) {
        self.reset();
    }

    /// Resets to the flat 1:1 state: `bit0_count` 1, `bit_count` 2, `bit0_prob` 4096, interval and countdown 4.
    ///
    /// C++: `arith_bit_model::reset` (`basisu_transcoder_internal.h`).
    pub fn reset(&mut self) {
        *self = Self::default();
    }

    /// Model priming: `reset`, then start from `c0` zeros and `c1` ones (the update schedule stays reset's).
    ///
    /// C++: `arith_bit_model::prime` (`basisu_transcoder_internal.h`).
    ///
    /// # Errors
    /// [`ArithError::PrimeBitCounts`] unless `c0 >= 1`, `c1 >= 1` and `c0 + c1 < BM_MAX_COUNT` (C++: Debug assert only).
    /// The model is unchanged on error.
    pub fn prime(&mut self, c0: u32, c1: u32) -> Result<(), ArithError> {
        if c0 == 0 || c1 == 0 || c0.saturating_add(c1) >= BM_MAX_COUNT {
            return Err(ArithError::PrimeBitCounts);
        }
        self.reset();
        self.bit0_count = c0;
        self.bit_count = c0 + c1; // < BM_MAX_COUNT (checked above)
        let scale = 0x8000_0000_u32 / self.bit_count; // bit_count >= 2
        self.bit0_prob = self.bit0_count.wrapping_mul(scale) >> (31 - BM_LEN_SHIFT);
        Ok(())
    }

    /// FNV-1a 64 of the complete state: `bit0_prob`, `bit0_count`, `bit_count`, `bits_until_update`, `update_interval`.
    ///
    /// C++: `arith_bit_model::hash_state` (`basisu_transcoder_internal.h`).
    #[must_use]
    pub fn hash_state(&self, h: u64) -> u64 {
        let h = fnv1a_u32(h, self.bit0_prob);
        let h = fnv1a_u32(h, self.bit0_count);
        let h = fnv1a_u32(h, self.bit_count);
        #[allow(clippy::cast_sign_loss)] // C++ `(uint32_t)m_bits_until_update`: the same bit pattern
        let h = fnv1a_u32(h, self.bits_until_update as u32);
        fnv1a_u32(h, self.update_interval)
    }

    /// Halves the counts at `BM_MAX_COUNT`, recomputes `bit0_prob` and grows the update interval (x 1.25, 4..=128).
    ///
    /// C++: `arith_bit_model::update` (`basisu_transcoder_internal.h`).
    pub fn update(&mut self) {
        debug_assert!(self.bit_count >= 2 && self.bit0_count < self.bit_count);
        if self.bit_count >= BM_MAX_COUNT {
            self.bit_count = self.bit_count.wrapping_add(1) >> 1;
            self.bit0_count = self.bit0_count.wrapping_add(1) >> 1;
            if self.bit0_count == self.bit_count {
                self.bit_count = self.bit_count.wrapping_add(1);
            }
        }
        // bit_count >= 2 always holds (reset/prime/decode_bit only grow it; halving keeps it > bit0_count >= 1).
        // max(1): defensive only, so a broken invariant can never divide by zero.
        let scale = 0x8000_0000_u32 / self.bit_count.max(1);
        self.bit0_prob = self.bit0_count.wrapping_mul(scale) >> (31 - BM_LEN_SHIFT);
        self.update_interval = ((5 * self.update_interval) >> 2).clamp(4, 128);
        #[allow(clippy::cast_possible_wrap)] // <= 128
        let interval = self.update_interval as i32;
        self.bits_until_update = interval;
    }

    /// `bit0_prob` (state inspection: cross-checks and tests).
    #[must_use]
    pub fn bit0_prob(&self) -> u32 {
        self.bit0_prob
    }
    /// `bit0_count` (state inspection).
    #[must_use]
    pub fn bit0_count(&self) -> u32 {
        self.bit0_count
    }
    /// `bit_count` (state inspection).
    #[must_use]
    pub fn bit_count(&self) -> u32 {
        self.bit_count
    }
    /// `bits_until_update` (state inspection).
    #[must_use]
    pub fn bits_until_update(&self) -> i32 {
        self.bits_until_update
    }
    /// `update_interval` (state inspection).
    #[must_use]
    pub fn update_interval(&self) -> u32 {
        self.update_interval
    }
}

/// The adaptive contexts of a gamma code: 3 for the unary prefix, 4 for the binary tail.
///
/// C++: `arith::arith_gamma_contexts` (`basisu_transcoder_internal.h`).
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Hash)]
pub struct ArithGammaContexts {
    /// C++ `m_ctx_prefix`: the unary "continue" bits, context `min(k, 2)`.
    pub ctx_prefix: [ArithBitModel; ARITH_GAMMA_MAX_PREFIX_CTX],
    /// C++ `m_ctx_tail`: the binary suffix bits, context `min(i, 3)`.
    pub ctx_tail: [ArithBitModel; ARITH_GAMMA_MAX_TAIL_CTX],
}

/// Adaptive multi-symbol model (2..=2048 symbols).
///
/// C++: `arith::arith_data_model` (`basisu_transcoder_internal.h`), without the optional decoder table (see the
/// module docs). `Default` is the C++ default constructor: an uninitialized model with 0 symbols.
#[derive(Debug, Clone, Default, PartialEq, Eq, Hash)]
pub struct ArithDataModel {
    /// Alphabet size (0: not initialized).
    num_data_syms: u32,
    /// Live histogram (`num_data_syms` entries, each >= 1).
    sym_freqs: Vec<u32>,
    /// Sum of `sym_freqs` (always live).
    total_sym_freq: u32,
    /// `num_data_syms + 1` cumulative frequencies scaled to `DM_MAX_COUNT`, snapshot from the last update: strictly
    /// increasing from 0, last entry `DM_MAX_COUNT`.
    cum_sym_freqs: Vec<u32>,
    /// Symbols between updates.
    update_interval: u32,
    /// Countdown to the next update (C++ `int`).
    num_syms_until_next_update: i32,
}

// PORTING NOTE: u32 `wrapping_*` = mod 2^32. JS: `Math.imul(a, b) >>> 0`, `(a + b) >>> 0`; Python: `& 0xFFFFFFFF`.
impl ArithDataModel {
    /// A model initialized with `num_syms` symbols.
    ///
    /// C++: `arith_data_model::arith_data_model(num_syms, faster_update)` (`basisu_transcoder_internal.h`).
    ///
    /// # Errors
    /// [`ArithError::InvalidNumSyms`] if `num_syms` is outside `2..=ARITH_MAX_SYMS`.
    pub fn new(num_syms: u32, faster_update: bool) -> Result<Self, ArithError> {
        let mut m = Self::default();
        m.init(num_syms, faster_update)?;
        Ok(m)
    }

    /// Back to the uninitialized state (0 symbols).
    ///
    /// C++: `arith_data_model::clear` (`basisu_transcoder_internal.h`).
    pub fn clear(&mut self) {
        *self = Self::default();
    }

    /// Sets the alphabet size and resets to flat counts.
    ///
    /// C++: `arith_data_model::init` (`basisu_transcoder_internal.h`).
    ///
    /// # Errors
    /// [`ArithError::InvalidNumSyms`] if `num_syms` is outside `2..=ARITH_MAX_SYMS` (C++: Debug assert only). The
    /// model is unchanged on error.
    pub fn init(&mut self, num_syms: u32, faster_update: bool) -> Result<(), ArithError> {
        if !(2..=ARITH_MAX_SYMS).contains(&num_syms) {
            return Err(ArithError::InvalidNumSyms);
        }
        self.num_data_syms = num_syms;
        let n = num_syms as usize; // <= 2048
        self.sym_freqs.clear();
        self.sym_freqs.resize(n, 0);
        self.cum_sym_freqs.clear();
        self.cum_sym_freqs.resize(n + 1, 0);
        self.reset(faster_update);
        Ok(())
    }

    /// Flat counts (1 each), then `update` (builds the cumulative frequencies; the interval becomes
    /// `clamp(5n / 4, 4, (n + 6) * 8)`). `faster_update`: the interval becomes `clamp((n + 7) / 8, 4, (n + 6) * 8)`.
    /// No-op on an uninitialized model.
    ///
    /// C++: `arith_data_model::reset` (`basisu_transcoder_internal.h`).
    pub fn reset(&mut self, faster_update: bool) {
        if self.num_data_syms == 0 {
            return;
        }
        self.sym_freqs.iter_mut().for_each(|f| *f = 1);
        self.total_sym_freq = self.num_data_syms;
        self.update_interval = self.num_data_syms;
        self.num_syms_until_next_update = 0;
        self.update();
        if faster_update {
            let n = self.num_data_syms;
            self.update_interval = n.div_ceil(8).clamp(4, (n + 6) << 3); // C++ (n + 7) / 8
            #[allow(clippy::cast_possible_wrap)] // <= (2048 + 6) * 8
            let interval = self.update_interval as i32;
            self.num_syms_until_next_update = interval;
        }
    }

    /// Model priming on an initialized model: the counts become `counts` (one per symbol), the cumulative frequencies
    /// are rebuilt, and the update schedule stays the one `init` set.
    ///
    /// C++: `arith_data_model::prime` (`basisu_transcoder_internal.h`).
    ///
    /// # Errors
    /// [`ArithError::ModelNotInitialized`], [`ArithError::PrimeCountsLength`] or [`ArithError::PrimeCountOutOfRange`]
    /// (each count must be in `1..=DM_MAX_COUNT / 4`); C++: Debug asserts only. The model is unchanged on error.
    pub fn prime(&mut self, counts: &[u16]) -> Result<(), ArithError> {
        if self.num_data_syms == 0 {
            return Err(ArithError::ModelNotInitialized);
        }
        if counts.len() != self.sym_freqs.len() {
            return Err(ArithError::PrimeCountsLength);
        }
        if counts.iter().any(|&c| c == 0 || u32::from(c) > DM_MAX_COUNT / 4) {
            return Err(ArithError::PrimeCountOutOfRange);
        }
        self.total_sym_freq = 0;
        for (f, &c) in self.sym_freqs.iter_mut().zip(counts) {
            *f = u32::from(c);
            // <= 2048 * 8192 = 2^24: no overflow.
            self.total_sym_freq = self.total_sym_freq.wrapping_add(u32::from(c));
        }
        // update() rebuilds the cumulative frequencies but also advances the schedule: keep init's (basisu_transcoder_internal.h).
        let update_interval = self.update_interval;
        let num_syms_until_next_update = self.num_syms_until_next_update;
        self.update();
        self.update_interval = update_interval;
        self.num_syms_until_next_update = num_syms_until_next_update;
        Ok(())
    }

    /// Halves the counts while their total is >= `DM_MAX_COUNT`, rebuilds the cumulative frequencies and grows the
    /// update interval (x 1.25, `4..=(n + 6) * 8`). No-op on an uninitialized model.
    ///
    /// C++: `arith_data_model::update` (`basisu_transcoder_internal.h`; the encoder-only flag is not ported).
    pub fn update(&mut self) {
        if self.num_data_syms == 0 {
            return;
        }
        while self.total_sym_freq >= DM_MAX_COUNT {
            self.total_sym_freq = 0;
            for f in &mut self.sym_freqs {
                *f = f.wrapping_add(1) >> 1;
                self.total_sym_freq = self.total_sym_freq.wrapping_add(*f);
            }
        }
        // total >= n >= 2 (every count stays >= 1). max(1): defensive only.
        let scale = 0x8000_0000_u32 / self.total_sym_freq.max(1);
        let mut sum: u32 = 0;
        for (cum, &f) in self.cum_sym_freqs.iter_mut().zip(&self.sym_freqs) {
            // scale * sum <= 2^31 (sum < total), as the C++ asserts (basisu_transcoder_internal.h): u32, no wrap.
            *cum = scale.wrapping_mul(sum) >> (31 - DM_LEN_SHIFT);
            sum = sum.wrapping_add(f);
        }
        debug_assert_eq!(sum, self.total_sym_freq);
        if let Some(last) = self.cum_sym_freqs.last_mut() {
            *last = DM_MAX_COUNT;
        }
        let n = self.num_data_syms;
        self.update_interval = ((5 * self.update_interval) >> 2).clamp(4, (n + 6) << 3);
        #[allow(clippy::cast_possible_wrap)] // <= (2048 + 6) * 8
        let interval = self.update_interval as i32;
        self.num_syms_until_next_update = interval;
    }

    /// The alphabet size (0: not initialized).
    ///
    /// C++: `arith_data_model::get_num_data_syms` (`basisu_transcoder_internal.h`).
    #[must_use]
    pub fn get_num_data_syms(&self) -> u32 {
        self.num_data_syms
    }

    /// FNV-1a 64 of the complete coding state: `num_data_syms`, every count, the total, the `n + 1` cumulative
    /// frequencies, `update_interval` and `num_syms_until_next_update`.
    ///
    /// C++: `arith_data_model::hash_state` (`basisu_transcoder_internal.h`).
    #[must_use]
    pub fn hash_state(&self, h: u64) -> u64 {
        let mut h = fnv1a_u32(h, self.num_data_syms);
        for &f in &self.sym_freqs {
            h = fnv1a_u32(h, f);
        }
        h = fnv1a_u32(h, self.total_sym_freq);
        for &c in &self.cum_sym_freqs {
            h = fnv1a_u32(h, c);
        }
        h = fnv1a_u32(h, self.update_interval);
        #[allow(clippy::cast_sign_loss)] // C++ `(uint32_t)m_num_syms_until_next_update`: the same bit pattern
        let until = self.num_syms_until_next_update as u32;
        fnv1a_u32(h, until)
    }

    /// The live counts (state inspection: cross-checks and tests).
    #[must_use]
    pub fn sym_freqs(&self) -> &[u32] {
        &self.sym_freqs
    }
    /// The live total (state inspection).
    #[must_use]
    pub fn total_sym_freq(&self) -> u32 {
        self.total_sym_freq
    }
    /// The `n + 1` cumulative frequencies (state inspection).
    #[must_use]
    pub fn cum_sym_freqs(&self) -> &[u32] {
        &self.cum_sym_freqs
    }
    /// `update_interval` (state inspection).
    #[must_use]
    pub fn update_interval(&self) -> u32 {
        self.update_interval
    }
    /// `num_syms_until_next_update` (state inspection).
    #[must_use]
    pub fn num_syms_until_next_update(&self) -> i32 {
        self.num_syms_until_next_update
    }
}

/// The range decoder over one byte stream.
///
/// C++: `arith::arith_dec` (`basisu_transcoder_internal.h`). The C++ pointers become offsets: `cur` is
/// `m_pData_buf_cur - m_pData_buf`, in `4..=buf.len()`. Past the end, renormalisation reads 0 bytes and never advances.
#[derive(Debug, Clone)]
pub struct ArithDec<'a> {
    /// The whole stream (`m_pData_buf`, `m_data_buf_size`).
    buf: &'a [u8],
    /// Offset of the next byte to shift in.
    cur: usize,
    /// The code value (`m_value`). With corrupt input it can be >= `length`; the C++ then keeps going with wrapping
    /// arithmetic, and so does this port.
    value: u32,
    /// The range length (`m_length`), >= `ARITH_MIN_LEN` between operations.
    length: u32,
}

// PORTING NOTE: all u32 math in the range decoder wraps mod 2^32 (corrupt streams rely on it, module docs).
// JS: `Math.imul(a, b) >>> 0` and `>>> 0` after add/sub; Python: `& 0xFFFFFFFF`; Go: uint32; C#: uint.
impl<'a> ArithDec<'a> {
    /// Starts decoding `buf`: `value` = big-endian bytes 0..4, `length` = `ARITH_MAX_LEN`, next byte 4.
    ///
    /// C++: `arith_dec::init` (`basisu_transcoder_internal.h`).
    ///
    /// # Errors
    /// [`ArithError::BufferTooSmall`] if `buf` has fewer than [`ARITH_MIN_EXPECTED_DATA_BUF_SIZE`] bytes.
    pub fn init(buf: &'a [u8]) -> Result<Self, ArithError> {
        let Some(&[b0, b1, b2, b3, _]) = buf.first_chunk::<5>() else {
            return Err(ArithError::BufferTooSmall);
        };
        Ok(Self { buf, cur: 4, value: u32::from_be_bytes([b0, b1, b2, b3]), length: ARITH_MAX_LEN })
    }

    /// The next stream byte, or 0 past the end (without advancing).
    #[inline]
    fn next_byte(&mut self) -> u32 {
        match self.buf.get(self.cur) {
            Some(&b) => {
                self.cur += 1;
                u32::from(b)
            }
            None => 0,
        }
    }

    /// Shifts in bytes until `length >= ARITH_MIN_LEN` (at least one byte: only called when it's below).
    ///
    /// C++: `arith_dec::renorm` (`basisu_transcoder_internal.h`).
    #[inline]
    fn renorm(&mut self) {
        loop {
            let b = self.next_byte();
            self.value = (self.value << 8) | b;
            self.length <<= 8;
            if self.length >= ARITH_MIN_LEN {
                break;
            }
        }
    }

    /// C++: `arith_dec::renorm_01` (`basisu_transcoder_internal.h`), which is exactly
    /// `if (m_length < ArithMinLen) renorm();` (`basisu_transcoder_internal.h`).
    #[inline]
    fn renorm_01(&mut self) {
        if self.length < ARITH_MIN_LEN {
            self.renorm();
        }
    }

    /// One equiprobable bit: halves the range.
    ///
    /// C++: `arith_dec::get_bit` (`basisu_transcoder_internal.h`).
    pub fn get_bit(&mut self) -> u32 {
        self.length >>= 1;
        let bit = u32::from(self.value >= self.length);
        if bit != 0 {
            self.value = self.value.wrapping_sub(self.length);
        }
        self.renorm_01();
        bit
    }

    /// `num_bits` (1..=20) equiprobable bits. With corrupt input the result can be >= `2^num_bits` (not clamped: the
    /// callers' range checks decide). `num_bits` outside 1..=20 returns 0 without touching the state (C++: Debug
    /// assert, then the same; never reached by the decoders).
    ///
    /// C++: `arith_dec::get_bits` (`basisu_transcoder_internal.h`).
    pub fn get_bits(&mut self, num_bits: u32) -> u32 {
        if !(1..=MAX_GET_BITS_LEN).contains(&num_bits) {
            return 0;
        }
        self.length >>= num_bits; // >= 2^24 >> 20 = 16: never 0
        let v = self.value / self.length.max(1);
        // PORTING NOTE: u32 wrapping multiply, then subtract. JS: `length * v` can exceed 2^53: use `Math.imul`.
        self.value = self.value.wrapping_sub(self.length.wrapping_mul(v));
        if self.length < ARITH_MIN_LEN {
            self.renorm();
        }
        v
    }

    /// A truncated binary code for `0..n`: `k = floor_log2(n)`, `u = 2^(k+1) - n`, `r = get_bits(k)`, and if `r >= u`
    /// one more bit: `r = ((r << 1) | get_bits(1)) - u`. (`n` < 2: C++ Debug assert; here `k` = 0, so `get_bits(0)`
    /// = 0 and the result is 0, as in release C++.)
    ///
    /// C++: `arith_dec::decode_truncated_binary` (`basisu_transcoder_internal.h`).
    pub fn decode_truncated_binary(&mut self, n: u32) -> u32 {
        let k = floor_log2i(n);
        // u64: k = 31 would overflow the C++ `1 << (k + 1)` (UB there; unreachable: n <= 2^21 in the decoders).
        #[allow(clippy::cast_possible_truncation)] // 2^(k+1) - n < 2^32 for n >= 2^k
        let u = ((1_u64 << (k + 1)) - u64::from(n)) as u32;
        let mut result = self.get_bits(k);
        if result >= u {
            let b = self.get_bits(1);
            result = ((result << 1) | b).wrapping_sub(u);
        }
        result
    }

    /// One bit with the adaptive model `dm`: splits the range at `bit0_prob * (length >> 13)`, then counts the bit and
    /// updates the model when its countdown runs out.
    ///
    /// C++: `arith_dec::decode_bit` (`basisu_transcoder_internal.h`).
    pub fn decode_bit(&mut self, dm: &mut ArithBitModel) -> u32 {
        let x = dm.bit0_prob.wrapping_mul(self.length >> BM_LEN_SHIFT);
        let bit = u32::from(self.value >= x);
        if bit == 0 {
            self.length = x;
            dm.bit0_count = dm.bit0_count.wrapping_add(1);
        } else {
            // PORTING NOTE: u32 wrap (corrupt input); Python/JS: mask to u32 after the subtract.
            self.value = self.value.wrapping_sub(x);
            self.length = self.length.wrapping_sub(x);
        }
        dm.bit_count = dm.bit_count.wrapping_add(1);
        self.renorm_01();
        // PORTING NOTE: i32 wrap. Python: `((x + 2**31) & 0xFFFFFFFF) - 2**31`; JS: `| 0`; Go int32; C# int.
        dm.bits_until_update = dm.bits_until_update.wrapping_sub(1);
        if dm.bits_until_update <= 0 {
            dm.update();
        }
        bit
    }

    /// An adaptive Elias gamma code (>= 1): unary prefix `k` with contexts `min(k, 2)`, then `k` tail bits MSB first
    /// with contexts `min(i, 3)`. Returns 0 (corrupt input; the caller rejects it) if the prefix exceeds 16.
    ///
    /// C++: `arith_dec::decode_gamma` (`basisu_transcoder_internal.h`).
    pub fn decode_gamma(&mut self, ctxs: &mut ArithGammaContexts) -> u32 {
        let mut k: u32 = 0;
        loop {
            let ci = (k as usize).min(ARITH_GAMMA_MAX_PREFIX_CTX - 1);
            let Some(m) = ctxs.ctx_prefix.get_mut(ci) else { return 0 };
            if self.decode_bit(m) == 0 {
                break;
            }
            k += 1;
            if k > 16 {
                return 0;
            }
        }
        let mut n: u32 = 1 << k;
        for i in (0..k).rev() {
            let ci = (i as usize).min(ARITH_GAMMA_MAX_TAIL_CTX - 1);
            let Some(m) = ctxs.ctx_tail.get_mut(ci) else { return 0 };
            let bit = self.decode_bit(m);
            n |= bit << i;
        }
        n
    }

    /// One symbol with the adaptive model `dm`: the largest `s` in `0..n` with `(length >> 15) * cum[s] <= value`.
    /// Its range is `[l * cum[s], l * cum[s + 1])`, except the last symbol's, which ends at the full `length`. Then the
    /// symbol is counted and the model updated when its countdown runs out.
    ///
    /// This one rule is what all four C++ paths compute (<= 8 symbols, 9..16, the > 16 binary search,
    /// and the table path in `basisu_transcoder_internal.h`): `cum` is strictly increasing, so "count of boundaries <= value", the binary
    /// search and the table lookup all find the same `s` (with corrupt `value >= length`: the last symbol).
    /// An uninitialized model (0 symbols; C++: Debug assert, then undefined behaviour) returns symbol 0 and changes
    /// neither the decoder nor the model, in every build (no assert, no panic). Callers must never reach this from
    /// stream data (see the module docs).
    ///
    /// C++: `arith_dec::decode_sym` (`basisu_transcoder_internal.h`).
    pub fn decode_sym(&mut self, dm: &mut ArithDataModel) -> u32 {
        let n = dm.cum_sym_freqs.len().saturating_sub(1);
        if n == 0 || dm.sym_freqs.len() != n {
            return 0; // uninitialized model: defined no-op (see the doc comment)
        }
        let l = self.length >> DM_LEN_SHIFT;
        let cum = &dm.cum_sym_freqs;
        let at = |i: usize| -> u32 { l.wrapping_mul(cum.get(i).copied().unwrap_or(DM_MAX_COUNT)) };
        // Binary search: invariant at(lo) <= value (at(0) = 0), and hi == n or at(hi) > value.
        let (mut lo, mut hi) = (0_usize, n);
        while hi - lo > 1 {
            let mid = usize::midpoint(lo, hi); // (lo + hi) >> 1
            if at(mid) > self.value {
                hi = mid;
            } else {
                lo = mid;
            }
        }
        let x = at(lo);
        let y = if lo + 1 == n { self.length } else { at(lo + 1) };
        // PORTING NOTE: u32 wrap (corrupt input); Python/JS: mask to u32 after the subtract (`& 0xFFFFFFFF` / `>>> 0`).
        self.value = self.value.wrapping_sub(x);
        self.length = y.wrapping_sub(x);
        self.renorm_01();
        if let Some(f) = dm.sym_freqs.get_mut(lo) {
            *f = f.wrapping_add(1);
        }
        dm.total_sym_freq = dm.total_sym_freq.wrapping_add(1);
        // PORTING NOTE: i32 wrap. Python: `((x + 2**31) & 0xFFFFFFFF) - 2**31`; JS: `| 0`; Go int32; C# int.
        dm.num_syms_until_next_update = dm.num_syms_until_next_update.wrapping_sub(1);
        if dm.num_syms_until_next_update <= 0 {
            dm.update();
        }
        #[allow(clippy::cast_possible_truncation)] // lo < n <= 2048
        let sym = lo as u32;
        sym
    }

    /// The code value `m_value` (state inspection: cross-checks and tests).
    #[must_use]
    pub fn value(&self) -> u32 {
        self.value
    }
    /// The range length `m_length` (state inspection).
    #[must_use]
    pub fn length(&self) -> u32 {
        self.length
    }
    /// Offset of the next byte to read (`m_pData_buf_cur - m_pData_buf`; state inspection).
    #[must_use]
    pub fn cur_ofs(&self) -> usize {
        self.cur
    }
    /// The stream length.
    #[must_use]
    pub fn buf_size(&self) -> usize {
        self.buf.len()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn fnv_and_log2() {
        // The published FNV-1a 64 test vector for "a" (standard offset basis) checks the prime.
        assert_eq!(fnv_bytes(0xCBF2_9CE4_8422_2325, b"a"), 0xAF63_DC4C_8601_EC8C);
        // The C++ start value is the standard basis' decimal digits without the last one (see FNV1A_64_OFFSET_BASIS).
        assert_eq!(FNV1A_64_OFFSET_BASIS, 0xCBF2_9CE4_8422_2325 / 10);
        for v in [0, 1, 0x1234_5678, u32::MAX] {
            assert_eq!(fnv1a_u32(FNV1A_64_OFFSET_BASIS, v), fnv_bytes(FNV1A_64_OFFSET_BASIS, &v.to_le_bytes()));
        }
        assert_eq!(floor_log2i(0), 0);
        assert_eq!(floor_log2i(1), 0);
        assert_eq!(floor_log2i(2), 1);
        assert_eq!(floor_log2i(0xFFFF_FFFF), 31);
    }

    /// Byte-wise reference FNV-1a 64.
    fn fnv_bytes(basis: u64, bytes: &[u8]) -> u64 {
        let mut h = basis;
        for &b in bytes {
            h ^= u64::from(b);
            h = h.wrapping_mul(FNV1A_64_PRIME);
        }
        h
    }

    #[test]
    fn data_model_init_state() {
        let m = ArithDataModel::new(6, false).unwrap();
        assert_eq!(m.sym_freqs(), &[1; 6]);
        assert_eq!(m.total_sym_freq(), 6);
        // scale = 2^31 / 6 = 357913941; cum[i] = scale * i >> 16
        let scale = 0x8000_0000_u32 / 6;
        for i in 0..6_u32 {
            assert_eq!(m.cum_sym_freqs()[i as usize], (scale * i) >> 16);
        }
        assert_eq!(m.cum_sym_freqs()[6], DM_MAX_COUNT);
        assert_eq!(m.update_interval(), 7); // clamp(30 >> 2 = 7, 4, 96)
        assert_eq!(m.num_syms_until_next_update(), 7);
        let f = ArithDataModel::new(256, true).unwrap();
        assert_eq!(f.update_interval(), 32); // (256 + 7) / 8
        assert_eq!(f.num_syms_until_next_update(), 32);
        assert_eq!(ArithDataModel::new(1, false), Err(ArithError::InvalidNumSyms));
        assert_eq!(ArithDataModel::new(2049, false), Err(ArithError::InvalidNumSyms));
        assert!(ArithDataModel::new(2048, true).is_ok());
    }

    #[test]
    fn prime_errors_leave_model_unchanged() {
        let mut m = ArithDataModel::new(3, false).unwrap();
        let before = m.clone();
        assert_eq!(m.prime(&[1, 2]), Err(ArithError::PrimeCountsLength));
        assert_eq!(m.prime(&[1, 0, 2]), Err(ArithError::PrimeCountOutOfRange));
        assert_eq!(m.prime(&[1, 8193, 2]), Err(ArithError::PrimeCountOutOfRange));
        assert_eq!(m, before);
        assert_eq!(ArithDataModel::default().prime(&[]), Err(ArithError::ModelNotInitialized));
        m.prime(&[1, 8192, 2]).unwrap();
        assert_eq!(m.update_interval(), before.update_interval());
        assert_eq!(m.total_sym_freq(), 8195);
        let mut b = ArithBitModel::new();
        assert_eq!(b.prime(0, 1), Err(ArithError::PrimeBitCounts));
        assert_eq!(b.prime(4096, 4096), Err(ArithError::PrimeBitCounts));
        b.prime(13, 3).unwrap();
        assert_eq!((b.bit0_count(), b.bit_count(), b.bits_until_update()), (13, 16, 4));
        assert_eq!(b.bit0_prob(), (13 * (0x8000_0000_u32 / 16)) >> 18);
    }

    #[test]
    fn init_rejects_short_streams() {
        for len in 0..5 {
            assert_eq!(ArithDec::init(&[0; 8][..len]).err(), Some(ArithError::BufferTooSmall));
        }
        let d = ArithDec::init(&[1, 2, 3, 4, 5]).unwrap();
        assert_eq!((d.value(), d.length(), d.cur_ofs()), (0x0102_0304, u32::MAX, 4));
    }

    #[test]
    fn corrupt_streams_never_panic() {
        // value == length at the start (FF FF FF FF): the C++ keeps decoding with wrapping arithmetic.
        let all_ff = [0xFF_u8; 64];
        let all_00 = [0_u8; 64];
        for buf in [&all_ff[..], &all_00[..], &all_ff[..5]] {
            let mut d = ArithDec::init(buf).unwrap();
            let mut dm = ArithDataModel::new(37, false).unwrap();
            let mut dm_small = ArithDataModel::new(5, true).unwrap();
            let mut bm = ArithBitModel::new();
            let mut g = ArithGammaContexts::default();
            for i in 0..10_000_u32 {
                let _ = d.decode_sym(&mut dm);
                let _ = d.decode_sym(&mut dm_small);
                let _ = d.decode_bit(&mut bm);
                let _ = d.get_bit();
                let _ = d.get_bits(1 + i % 20);
                let _ = d.decode_truncated_binary(2 + i);
                let _ = d.decode_gamma(&mut g);
                assert!(d.length() >= ARITH_MIN_LEN);
                assert!(d.cur_ofs() <= buf.len());
            }
        }
        // Out-of-range arguments are harmless too.
        let mut d = ArithDec::init(&all_ff).unwrap();
        assert_eq!(d.get_bits(0), 0);
        assert_eq!(d.get_bits(21), 0);
        assert_eq!(d.decode_truncated_binary(0), 0);
        assert_eq!(d.decode_truncated_binary(1), 0);
        let _ = d.decode_truncated_binary(u32::MAX);
    }

    #[test]
    fn decode_sym_on_uninitialized_model_is_a_no_op() {
        let mut d = ArithDec::init(&[0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC]).unwrap();
        let before = d.clone();
        let mut dm = ArithDataModel::default();
        assert_eq!(d.decode_sym(&mut dm), 0);
        assert_eq!((d.value(), d.length(), d.cur_ofs()), (before.value(), before.length(), before.cur_ofs()));
        assert_eq!(dm, ArithDataModel::default());
        let mut cleared = ArithDataModel::new(9, false).unwrap();
        cleared.clear();
        assert_eq!(d.decode_sym(&mut cleared), 0);
    }

    #[test]
    fn all_ff_gamma_returns_zero() {
        // A stream of 1 bits: the prefix never ends.
        let mut d = ArithDec::init(&[0xFF; 32]).unwrap();
        let mut g = ArithGammaContexts::default();
        assert_eq!(d.decode_gamma(&mut g), 0);
    }

    #[test]
    fn all_zero_decodes_symbol_zero() {
        let mut d = ArithDec::init(&[0; 32]).unwrap();
        let mut dm = ArithDataModel::new(100, false).unwrap();
        for _ in 0..1000 {
            assert_eq!(d.decode_sym(&mut dm), 0);
        }
        // The halving kept the total below DM_MAX_COUNT.
        assert!(dm.total_sym_freq() < DM_MAX_COUNT + 2054 * 8);
    }
}
