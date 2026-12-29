// uint128.rs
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

//! The C++ `uint128` class: a faithful port of the full class surface. Storage is the C++ pair `lo` / `hi` of `u64`s (so `get_low_mut` / `get_high_mut` can hand out
//! `&mut u64` like the C++ reference overloads); arithmetic is computed on the equivalent `u128` with wrapping semantics,
//! which is bit-identical to the C++ (carry chains, the bit-serial `*=` and the restoring `divide` all compute the value
//! modulo 2^128). Nothing here panics, in Debug or Release, on any input:
//! * shifts take a C++ `int`: a negative shift leaves the value unchanged (C++ Debug-asserts, release returns it
//!   unchanged), a shift >= 128 gives 0;
//! * `get_bits64(bit_ofs, ..)` shifts by `(int)bit_ofs`: offsets 128..=2^31-1 read zero bits ("zero-fill past bit
//!   127"), offsets >= 2^31 become negative `int`s, so the value is NOT shifted and its low bits are read.
//!   C++ only Debug-asserts `bit_ofs < 128`; release builds behave exactly as described, and so does Rust;
//! * division by zero returns quotient = all ones and remainder = 0 (C++ `divide` after its Debug assert).
//!
//! PORTING NOTE: this class keeps the C++ shape (`lo` / `hi`, every method), but its arithmetic runs on the native
//! `u128`, so the limb algorithms are not here. A port without a native 128-bit integer (Go, JavaScript, C# before
//! .NET 7) must translate the C++ algorithms in `transcoder/basisu_astc_helpers.h`: the shifts (incl.
//! `signed_shift_right`), negate / increment / decrement, the carry add `+=`, the
//! borrow subtract `-=`, the bit-serial multiply `*=`, the restoring `divide`,
//! and `get_reversed_bits`. The unit test `arithmetic_matches_u128_and_never_panics`
//! is the oracle to replicate with the port's own reference (`BigInt`, Python `int`). `pack.rs` also calls the
//! native `u128::reverse_bits` directly (the same value as `get_reversed_bits`).
//!
//! `u128` conversions ([`Uint128::from_u128`], [`Uint128::to_u128`]) are Rust conveniences without a C++ counterpart.

use core::cmp::Ordering;
use core::ops::{
    Add, AddAssign, BitAnd, BitAndAssign, BitOr, BitOrAssign, BitXor, BitXorAssign, Div, DivAssign, Mul, MulAssign,
    Neg, Not, Rem, RemAssign, Shl, ShlAssign, Shr, ShrAssign, Sub, SubAssign,
};
use std::io::{self, Write};

use super::bise::rev_dword;

/// Unsigned 128-bit integer with some signed helpers.
///
/// C++: `astc_helpers::uint128` (`basisu_astc_helpers.h`)
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Hash)]
pub struct Uint128 {
    /// Low 64 bits. C++: `m_lo` (`basisu_astc_helpers.h`).
    lo: u64,
    /// High 64 bits. C++: `m_hi` (`basisu_astc_helpers.h`).
    hi: u64,
}

impl Uint128 {
    /// From the low and high 64-bit halves.
    ///
    /// C++: `astc_helpers::uint128::uint128(uint64_t, uint64_t)` (`basisu_astc_helpers.h`)
    #[must_use]
    pub const fn new(lo: u64, hi: u64) -> Self {
        Self { lo, hi }
    }

    /// From a 64-bit value (high half zero).
    ///
    /// C++: `astc_helpers::uint128::uint128(uint64_t)` (`basisu_astc_helpers.h`)
    #[must_use]
    pub const fn from_u64(lo: u64) -> Self {
        Self { lo, hi: 0 }
    }

    /// From a native `u128` (Rust convenience; no C++ counterpart).
    #[must_use]
    #[allow(clippy::cast_possible_truncation)] // splitting into halves
    pub const fn from_u128(v: u128) -> Self {
        Self { lo: v as u64, hi: (v >> 64) as u64 }
    }

    /// As a native `u128` (Rust convenience; no C++ counterpart).
    #[must_use]
    pub const fn to_u128(self) -> u128 {
        ((self.hi as u128) << 64) | self.lo as u128
    }

    /// Sets the value to `lo` sign-extended to 128 bits.
    ///
    /// C++: `astc_helpers::uint128::set_signed` (`basisu_astc_helpers.h`)
    #[allow(clippy::cast_sign_loss)] // two's-complement reinterpretation, as the C++ assignment
    pub fn set_signed(&mut self, lo: i64) -> &mut Self {
        self.lo = lo as u64;
        self.hi = if lo < 0 { u64::MAX } else { 0 };
        self
    }

    /// Sets the value to `lo` (high half zero).
    ///
    /// C++: `astc_helpers::uint128::set` (`basisu_astc_helpers.h`)
    pub fn set(&mut self, lo: u64) -> &mut Self {
        self.lo = lo;
        self.hi = 0;
        self
    }

    /// The low 8 bits (C++ `explicit operator uint8_t`).
    ///
    /// C++: `astc_helpers::uint128::operator uint8_t` (`basisu_astc_helpers.h`)
    #[must_use]
    #[allow(clippy::cast_possible_truncation)] // C++ truncating conversion
    pub const fn as_u8(&self) -> u8 {
        self.lo as u8
    }

    /// The low 16 bits (C++ `explicit operator uint16_t`).
    ///
    /// C++: `astc_helpers::uint128::operator uint16_t` (`basisu_astc_helpers.h`)
    #[must_use]
    #[allow(clippy::cast_possible_truncation)] // C++ truncating conversion
    pub const fn as_u16(&self) -> u16 {
        self.lo as u16
    }

    /// The low 32 bits (C++ `explicit operator uint32_t`).
    ///
    /// C++: `astc_helpers::uint128::operator uint32_t` (`basisu_astc_helpers.h`)
    #[must_use]
    #[allow(clippy::cast_possible_truncation)] // C++ truncating conversion
    pub const fn as_u32(&self) -> u32 {
        self.lo as u32
    }

    /// The low 64 bits (C++ `explicit operator uint64_t`).
    ///
    /// C++: `astc_helpers::uint128::operator uint64_t` (`basisu_astc_helpers.h`)
    #[must_use]
    pub const fn as_u64(&self) -> u64 {
        self.lo
    }

    /// The low 64 bits.
    ///
    /// C++: `astc_helpers::uint128::get_low` (const) (`basisu_astc_helpers.h`)
    #[must_use]
    pub const fn get_low(&self) -> u64 {
        self.lo
    }

    /// Mutable access to the low 64 bits (rule R9).
    ///
    /// C++: `astc_helpers::uint128::get_low` (reference) (`basisu_astc_helpers.h`)
    pub fn get_low_mut(&mut self) -> &mut u64 {
        &mut self.lo
    }

    /// The high 64 bits.
    ///
    /// C++: `astc_helpers::uint128::get_high` (const) (`basisu_astc_helpers.h`)
    #[must_use]
    pub const fn get_high(&self) -> u64 {
        self.hi
    }

    /// Mutable access to the high 64 bits (rule R9).
    ///
    /// C++: `astc_helpers::uint128::get_high` (reference) (`basisu_astc_helpers.h`)
    pub fn get_high_mut(&mut self) -> &mut u64 {
        &mut self.hi
    }

    /// True if the value is 0.
    ///
    /// C++: `astc_helpers::uint128::is_zero` (`basisu_astc_helpers.h`)
    #[must_use]
    pub const fn is_zero(&self) -> bool {
        self.lo == 0 && self.hi == 0
    }

    /// True if all 128 bits are set.
    ///
    /// C++: `astc_helpers::uint128::is_all_ones` (`basisu_astc_helpers.h`)
    #[must_use]
    pub const fn is_all_ones(&self) -> bool {
        self.lo == u64::MAX && self.hi == u64::MAX
    }

    /// True if the value is not 0 (also the C++ `explicit operator bool`, `basisu_astc_helpers.h`).
    ///
    /// C++: `astc_helpers::uint128::is_non_zero` (`basisu_astc_helpers.h`)
    #[must_use]
    pub const fn is_non_zero(&self) -> bool {
        self.lo != 0 || self.hi != 0
    }

    /// True if bit 127 is set (the value read as signed is negative).
    ///
    /// C++: `astc_helpers::uint128::is_signed` (`basisu_astc_helpers.h`)
    #[must_use]
    pub const fn is_signed(&self) -> bool {
        (self.hi >> 63) != 0
    }

    /// Two's-complement signed `<`.
    ///
    /// C++: `astc_helpers::uint128::signed_less` (`basisu_astc_helpers.h`)
    #[must_use]
    pub fn signed_less(&self, rhs: &Self) -> bool {
        let (l_signed, r_signed) = (self.is_signed(), rhs.is_signed());
        if l_signed == r_signed {
            return self < rhs;
        }
        l_signed && !r_signed
    }

    /// Two's-complement signed `>`.
    ///
    /// C++: `astc_helpers::uint128::signed_greater` (`basisu_astc_helpers.h`)
    #[must_use]
    pub fn signed_greater(&self, rhs: &Self) -> bool {
        rhs.signed_less(self)
    }

    /// Two's-complement signed `<=`.
    ///
    /// C++: `astc_helpers::uint128::signed_less_equal` (`basisu_astc_helpers.h`)
    #[must_use]
    pub fn signed_less_equal(&self, rhs: &Self) -> bool {
        !rhs.signed_less(self)
    }

    /// Two's-complement signed `>=`.
    ///
    /// C++: `astc_helpers::uint128::signed_greater_equal` (`basisu_astc_helpers.h`)
    #[must_use]
    pub fn signed_greater_equal(&self, rhs: &Self) -> bool {
        !self.signed_less(rhs)
    }

    /// The value as `f64`: `(double)hi * 2^64 + (double)lo` (C++ evaluation order; `pow(2.0f, 64.0f)` is exactly 2^64).
    ///
    /// C++: `astc_helpers::uint128::get_double` (`basisu_astc_helpers.h`)
    #[must_use]
    #[allow(clippy::cast_precision_loss)] // the C++ (double) conversions
    pub fn get_double(&self) -> f64 {
        let mut res = 0.0f64;
        if self.hi != 0 {
            res = self.hi as f64 * 18_446_744_073_709_551_616.0;
        }
        res += self.lo as f64;
        res
    }

    /// The value read as two's-complement signed, as `f64` (`-abs().get_double()` when negative).
    ///
    /// C++: `astc_helpers::uint128::get_signed_double` (`basisu_astc_helpers.h`)
    #[must_use]
    pub fn get_signed_double(&self) -> f64 {
        if self.is_signed() { -(self.abs().get_double()) } else { self.get_double() }
    }

    /// Two's-complement absolute value (the most negative value stays itself).
    ///
    /// C++: `astc_helpers::uint128::abs` (`basisu_astc_helpers.h`)
    #[must_use]
    pub fn abs(&self) -> Self {
        if self.is_signed() { -*self } else { *self }
    }

    /// Arithmetic shift right: `>>` (C++ shift semantics) then, for a negative value, the vacated high bits set.
    ///
    /// C++: `astc_helpers::uint128::signed_shift_right` (`basisu_astc_helpers.h`)
    #[must_use]
    pub fn signed_shift_right(&self, shift: i32) -> Self {
        let mut res = *self >> shift;
        if self.is_signed() {
            let x = !Self::from_u64(0) >> shift;
            res |= !x;
        }
        res
    }

    /// Prefix `++`: increments and returns the new value.
    ///
    /// C++: `astc_helpers::uint128::operator++()` (`basisu_astc_helpers.h`)
    #[allow(clippy::return_self_not_must_use)] // C++ `++x;` / `x--;` statements discard it
    pub fn inc(&mut self) -> Self {
        *self = Self::from_u128(self.to_u128().wrapping_add(1));
        *self
    }

    /// Postfix `++`: increments and returns the old value.
    ///
    /// C++: `astc_helpers::uint128::operator++(int)` (`basisu_astc_helpers.h`)
    #[allow(clippy::return_self_not_must_use)] // C++ `++x;` / `x--;` statements discard it
    pub fn post_inc(&mut self) -> Self {
        let res = *self;
        self.inc();
        res
    }

    /// Prefix `--`: decrements and returns the new value.
    ///
    /// C++: `astc_helpers::uint128::operator--()` (`basisu_astc_helpers.h`)
    #[allow(clippy::return_self_not_must_use)] // C++ `++x;` / `x--;` statements discard it
    pub fn dec(&mut self) -> Self {
        *self = Self::from_u128(self.to_u128().wrapping_sub(1));
        *self
    }

    /// Postfix `--`: decrements and returns the old value.
    ///
    /// C++: `astc_helpers::uint128::operator--(int)` (`basisu_astc_helpers.h`)
    #[allow(clippy::return_self_not_must_use)] // C++ `++x;` / `x--;` statements discard it
    pub fn post_dec(&mut self) -> Self {
        let res = *self;
        self.dec();
        res
    }

    /// The byte-reversed value (byte 0 <-> byte 15 of the little-endian layout). C++ permutes the object's bytes
    /// through a pointer, which is this result on little-endian hosts.
    ///
    /// C++: `astc_helpers::uint128::get_byteswapped` (`basisu_astc_helpers.h`)
    #[must_use]
    pub fn get_byteswapped(&self) -> Self {
        Self::from_u128(self.to_u128().swap_bytes())
    }

    /// The full 128-bit bit reversal. C++ reverses the four 32-bit words (`rev_dword`) in reverse word order through
    /// pointer aliasing, which is the full reversal on little-endian hosts (big-endian C++ hosts get a different
    /// permutation, a latent C++ bug; SPEC A.7.1). Rust computes the little-endian result on every host.
    ///
    /// C++: `astc_helpers::uint128::get_reversed_bits` (`basisu_astc_helpers.h`)
    #[must_use]
    #[allow(clippy::cast_possible_truncation)] // word extraction
    pub fn get_reversed_bits(&self) -> Self {
        let v = self.to_u128();
        let w = |i: u32| (v >> (32 * i)) as u32;
        // Destination words 0..3 = rev_dword of source words 3..0.
        let d = [rev_dword(w(3)), rev_dword(w(2)), rev_dword(w(1)), rev_dword(w(0))];
        Self::new(u64::from(d[0]) | (u64::from(d[1]) << 32), u64::from(d[2]) | (u64::from(d[3]) << 32))
    }

    /// `bit_len` bits starting at bit `bit_ofs`: `(self >> (int)bit_ofs) & mask`. Contract (C++ Debug asserts):
    /// `bit_ofs < 128`, `1 <= bit_len <= 64`, `bit_ofs + bit_len <= 128`. Out of contract, C++ release is well defined
    /// for `bit_len <= 64` and Rust reproduces it exactly: bits past 127 read as zero, `bit_len == 0` gives 0, and an
    /// offset >= 2^31 (a negative C++ `int` shift) leaves the value unshifted (module docs). `bit_len > 64` is UB in
    /// C++ (shift by >= 64); Rust treats it as 64 (Rust-defined).
    ///
    /// C++: `astc_helpers::uint128::get_bits64` (`basisu_astc_helpers.h`)
    #[must_use]
    #[allow(clippy::cast_possible_wrap)] // the C++ uint32_t -> int conversion, modular on every compiler
    pub fn get_bits64(&self, bit_ofs: u32, bit_len: u32) -> u64 {
        let res = *self >> (bit_ofs as i32);
        let bitmask = if bit_len >= 64 { u64::MAX } else { (1u64 << bit_len) - 1 };
        res.get_low() & bitmask
    }

    /// [`Uint128::get_bits64`] truncated to `u32` (C++ Debug-asserts `bit_len <= 32`; release truncates).
    ///
    /// C++: `astc_helpers::uint128::get_bits` (`basisu_astc_helpers.h`)
    #[must_use]
    #[allow(clippy::cast_possible_truncation)] // C++ (uint32_t) cast
    pub fn get_bits(&self, bit_ofs: u32, bit_len: u32) -> u32 {
        self.get_bits64(bit_ofs, bit_len) as u32
    }

    /// Reads `len` bits at `*bit_ofs` and advances `*bit_ofs` by `len` (u32 wrapping, as C++ unsigned arithmetic).
    ///
    /// C++: `astc_helpers::uint128::next_bits` (`basisu_astc_helpers.h`)
    pub fn next_bits(&self, bit_ofs: &mut u32, len: u32) -> u32 {
        let x = self.get_bits(*bit_ofs, len);
        *bit_ofs = bit_ofs.wrapping_add(len);
        x
    }

    /// Replaces `num_bits` bits at `bit_ofs` by `val`: `mask = ((1 << num_bits) - 1) << (int)bit_ofs; self = (self &
    /// !mask) | (val << (int)bit_ofs)`, all with the C++ shift semantics. C++ Debug-asserts `bit_ofs < 128`,
    /// `1 <= num_bits <= 64`, `bit_ofs + num_bits <= 128` and `val` fitting; release computes the formula for any input,
    /// and so does Rust.
    ///
    /// C++: `astc_helpers::uint128::set_bits` (`basisu_astc_helpers.h`)
    #[allow(clippy::cast_possible_wrap)] // the C++ uint32_t -> int conversions
    pub fn set_bits(&mut self, val: u64, bit_ofs: u32, num_bits: u32) -> &mut Self {
        let mut bitmask = Self::from_u64(1);
        bitmask = (bitmask << (num_bits as i32)) - Self::from_u64(1);
        bitmask <<= bit_ofs as i32;
        *self &= !bitmask;
        *self |= Self::from_u64(val) << (bit_ofs as i32); // C++: *this = *this | (uint128(val) << bit_ofs)
        self
    }

    /// Writes `0x` and the 32 lower-case hex digits (high half first; C++ `"0x%016llx%016llx"`).
    ///
    /// # Errors
    /// Errors of `w`.
    ///
    /// C++: `astc_helpers::uint128::print_hex` (`basisu_astc_helpers.h`; `FILE*` -> `std::io::Write`)
    pub fn print_hex(&self, w: &mut dyn Write) -> io::Result<()> {
        write!(w, "0x{:016x}{:016x}", self.hi, self.lo)
    }

    /// Appends the unsigned decimal representation to `res`.
    ///
    /// C++: `astc_helpers::uint128::format_unsigned` (`basisu_astc_helpers.h`)
    pub fn format_unsigned(&self, res: &mut String) {
        res.push_str(&self.to_u128().to_string());
    }

    /// Appends the two's-complement signed decimal representation (`-` and the negated value when bit 127 is set).
    ///
    /// C++: `astc_helpers::uint128::format_signed` (`basisu_astc_helpers.h`)
    pub fn format_signed(&self, res: &mut String) {
        let mut val = *self;
        if val.is_signed() {
            res.push('-');
            val = -val;
        }
        val.format_unsigned(res);
    }

    /// Writes the unsigned decimal representation.
    ///
    /// # Errors
    /// Errors of `w`.
    ///
    /// C++: `astc_helpers::uint128::print_unsigned` (`basisu_astc_helpers.h`)
    pub fn print_unsigned(&self, w: &mut dyn Write) -> io::Result<()> {
        let mut s = String::new();
        self.format_unsigned(&mut s);
        w.write_all(s.as_bytes())
    }

    /// Writes the signed decimal representation.
    ///
    /// # Errors
    /// Errors of `w`.
    ///
    /// C++: `astc_helpers::uint128::print_signed` (`basisu_astc_helpers.h`)
    pub fn print_signed(&self, w: &mut dyn Write) -> io::Result<()> {
        let mut s = String::new();
        self.format_signed(&mut s);
        w.write_all(s.as_bytes())
    }
}

/// Unsigned 128-bit division: `(quotient, remainder)`. A zero divisor gives `(all ones, 0)` (C++: Debug assert, then
/// `~uint128(0)` with remainder 0); never panics.
///
/// C++: `astc_helpers::divide` (friend of `uint128`, `basisu_astc_helpers.h`; remainder out-parameter -> tuple)
#[must_use]
pub fn divide(dividend: &Uint128, divisor: &Uint128) -> (Uint128, Uint128) {
    let (a, b) = (dividend.to_u128(), divisor.to_u128());
    match (a.checked_div(b), a.checked_rem(b)) {
        (Some(q), Some(r)) => (Uint128::from_u128(q), Uint128::from_u128(r)),
        _ => (Uint128::from_u128(u128::MAX), Uint128::from_u64(0)),
    }
}

impl From<u64> for Uint128 {
    /// C++: `astc_helpers::uint128::uint128(uint64_t)` / `operator=(uint64_t)` (`basisu_astc_helpers.h`)
    fn from(lo: u64) -> Self {
        Self::from_u64(lo)
    }
}

impl PartialOrd for Uint128 {
    fn partial_cmp(&self, other: &Self) -> Option<Ordering> {
        Some(self.cmp(other))
    }
}

impl Ord for Uint128 {
    /// Unsigned order: high halves first, then low halves.
    ///
    /// C++: `astc_helpers::uint128::operator<` / `>` / `<=` / `>=` (`basisu_astc_helpers.h`)
    fn cmp(&self, other: &Self) -> Ordering {
        (self.hi, self.lo).cmp(&(other.hi, other.lo))
    }
}

impl ShrAssign<i32> for Uint128 {
    /// C++ semantics: a negative shift leaves the value unchanged (after a Debug assert), >= 128 gives zero.
    ///
    /// C++: `astc_helpers::uint128::operator>>=` (`basisu_astc_helpers.h`)
    fn shr_assign(&mut self, shift: i32) {
        if let Ok(s) = u32::try_from(shift) {
            *self = Self::from_u128(self.to_u128().checked_shr(s).unwrap_or(0));
        }
    }
}

impl Shr<i32> for Uint128 {
    type Output = Self;
    /// C++: `astc_helpers::uint128::operator>>` (`basisu_astc_helpers.h`)
    fn shr(mut self, shift: i32) -> Self {
        self >>= shift;
        self
    }
}

impl ShlAssign<i32> for Uint128 {
    /// C++ semantics: a negative shift leaves the value unchanged (after a Debug assert), >= 128 gives zero.
    ///
    /// C++: `astc_helpers::uint128::operator<<=` (`basisu_astc_helpers.h`)
    fn shl_assign(&mut self, shift: i32) {
        if let Ok(s) = u32::try_from(shift) {
            *self = Self::from_u128(self.to_u128().checked_shl(s).unwrap_or(0));
        }
    }
}

impl Shl<i32> for Uint128 {
    type Output = Self;
    /// C++: `astc_helpers::uint128::operator<<` (`basisu_astc_helpers.h`)
    fn shl(mut self, shift: i32) -> Self {
        self <<= shift;
        self
    }
}

/// Implements a binary operator and its compound form on the `u128` value with the given (non-panicking) method.
macro_rules! uint128_binop {
    ($tr:ident, $f:ident, $tra:ident, $fa:ident, $op:ident, $doc:literal, $line:literal) => {
        impl $tra for Uint128 {
            #[doc = concat!("C++: `astc_helpers::uint128::operator", $doc, "=` (`basisu_astc_helpers.h:", $line, "`)")]
            fn $fa(&mut self, rhs: Self) {
                *self = Self::from_u128(self.to_u128().$op(rhs.to_u128()));
            }
        }
        impl $tr for Uint128 {
            type Output = Self;
            #[doc = concat!("C++: `astc_helpers::uint128::operator", $doc, "` (`basisu_astc_helpers.h:", $line, "`)")]
            fn $f(mut self, rhs: Self) -> Self {
                self.$fa(rhs);
                self
            }
        }
    };
}

uint128_binop!(BitOr, bitor, BitOrAssign, bitor_assign, bitor, "|", "4559");
uint128_binop!(BitAnd, bitand, BitAndAssign, bitand_assign, bitand, "&", "4562");
uint128_binop!(BitXor, bitxor, BitXorAssign, bitxor_assign, bitxor, "^", "4565");
uint128_binop!(Add, add, AddAssign, add_assign, wrapping_add, "+", "4608");
uint128_binop!(Sub, sub, SubAssign, sub_assign, wrapping_sub, "-", "4618");
uint128_binop!(Mul, mul, MulAssign, mul_assign, wrapping_mul, "*", "4629");

impl Not for Uint128 {
    type Output = Self;
    /// C++: `astc_helpers::uint128::operator~` (`basisu_astc_helpers.h`)
    fn not(self) -> Self {
        Self::new(!self.lo, !self.hi)
    }
}

impl Neg for Uint128 {
    type Output = Self;
    /// Two's-complement negation (wrapping).
    ///
    /// C++: `astc_helpers::uint128::operator-` (unary) (`basisu_astc_helpers.h`)
    fn neg(self) -> Self {
        Self::from_u128(self.to_u128().wrapping_neg())
    }
}

impl Div for Uint128 {
    type Output = Self;
    /// Quotient of [`divide`] (all ones for a zero divisor).
    ///
    /// C++: `astc_helpers::uint128::operator/` (`basisu_astc_helpers.h`)
    fn div(self, rhs: Self) -> Self {
        divide(&self, &rhs).0
    }
}

impl DivAssign for Uint128 {
    /// C++: `astc_helpers::uint128::operator/=` (`basisu_astc_helpers.h`; C++ returns the new value by value)
    fn div_assign(&mut self, rhs: Self) {
        *self = divide(self, &rhs).0;
    }
}

impl Rem for Uint128 {
    type Output = Self;
    /// Remainder of [`divide`] (0 for a zero divisor).
    ///
    /// C++: `astc_helpers::uint128::operator%` (`basisu_astc_helpers.h`)
    fn rem(self, rhs: Self) -> Self {
        divide(&self, &rhs).1
    }
}

impl RemAssign for Uint128 {
    /// C++: `astc_helpers::uint128::operator%=` (`basisu_astc_helpers.h`; C++ returns the new value by value)
    fn rem_assign(&mut self, rhs: Self) {
        *self = divide(self, &rhs).1;
    }
}

#[cfg(test)]
#[allow(
    clippy::cast_possible_wrap,
    clippy::cast_possible_truncation,
    clippy::cast_sign_loss,
    clippy::cast_precision_loss,
    clippy::float_cmp
)]
mod tests {
    use super::*;
    use crate::astc_helpers::test_util::Rng;

    const V: Uint128 = Uint128::new(0x0123_4567_89AB_CDEF, 0xFEDC_BA98_7654_3210);

    fn rnd(r: &mut Rng) -> Uint128 {
        let a = u64::from(r.next_u32()) | (u64::from(r.next_u32()) << 32);
        let b = u64::from(r.next_u32()) | (u64::from(r.next_u32()) << 32);
        Uint128::new(a, b)
    }

    #[test]
    fn halves_conversions_and_reversal() {
        assert_eq!((V.get_low(), V.get_high()), (0x0123_4567_89AB_CDEF, 0xFEDC_BA98_7654_3210));
        assert_eq!(Uint128::from(7u64), Uint128::new(7, 0));
        assert_eq!((V.as_u8(), V.as_u16(), V.as_u32(), V.as_u64()), (0xEF, 0xCDEF, 0x89AB_CDEF, V.get_low()));
        for x in [0u128, 1, u128::MAX, 1 << 127, V.to_u128(), 0x8000_0001 << 40] {
            let u = Uint128::from_u128(x);
            assert_eq!(u.to_u128(), x);
            assert_eq!(u.get_reversed_bits().to_u128(), x.reverse_bits());
            assert_eq!(u.get_byteswapped().to_u128(), x.swap_bytes());
        }
        let mut m = V;
        *m.get_low_mut() = 5;
        *m.get_high_mut() = 6;
        assert_eq!(m, Uint128::new(5, 6));
        assert_eq!(*m.set(9), Uint128::new(9, 0));
        assert_eq!(*m.set_signed(-2), Uint128::from_u128(-2i128 as u128));
        assert_eq!(*m.set_signed(3), Uint128::new(3, 0));
    }

    #[test]
    fn arithmetic_matches_u128_and_never_panics() {
        let mut r = Rng::new(5);
        let edges = [0u128, 1, 10, u128::MAX, 1 << 127, (1 << 64) - 1, 1 << 64];
        let mut vals: Vec<Uint128> = edges.iter().map(|&x| Uint128::from_u128(x)).collect();
        for _ in 0..200 {
            vals.push(rnd(&mut r));
        }
        for &a in &vals {
            for &b in &vals {
                let (x, y) = (a.to_u128(), b.to_u128());
                assert_eq!((a + b).to_u128(), x.wrapping_add(y));
                assert_eq!((a - b).to_u128(), x.wrapping_sub(y));
                assert_eq!((a * b).to_u128(), x.wrapping_mul(y));
                assert_eq!(((a | b).to_u128(), (a & b).to_u128(), (a ^ b).to_u128()), (x | y, x & y, x ^ y));
                let (q, rem) = divide(&a, &b);
                let want = x.checked_div(y).zip(x.checked_rem(y)).unwrap_or((u128::MAX, 0));
                assert_eq!((q.to_u128(), rem.to_u128()), want);
                assert_eq!((a / b, a % b), (q, rem));
                assert_eq!(a < b, x < y);
                assert_eq!(a.signed_less(&b), (x as i128) < (y as i128));
                assert_eq!(a.signed_greater_equal(&b), (x as i128) >= (y as i128));
                assert_eq!(a.signed_less_equal(&b), (x as i128) <= (y as i128));
                assert_eq!(a.signed_greater(&b), (x as i128) > (y as i128));
            }
            let x = a.to_u128();
            assert_eq!((-a).to_u128(), x.wrapping_neg());
            assert_eq!((!a).to_u128(), !x);
            assert_eq!(a.abs().to_u128(), (x as i128).unsigned_abs());
            assert_eq!(a.get_double(), x as f64);
            for s in [0, 1, 63, 64, 127, 128, 200, -1] {
                let want = if s < 0 {
                    x
                } else if s >= 128 {
                    if (x as i128) < 0 { u128::MAX } else { 0 }
                } else {
                    ((x as i128) >> s) as u128
                };
                assert_eq!(a.signed_shift_right(s).to_u128(), want, "{x:x} >> {s}");
            }
            let mut c = a;
            assert_eq!(c.post_inc(), a);
            assert_eq!(c.dec(), a);
            assert_eq!(c.post_dec(), a);
            assert_eq!(c.inc(), a);
            assert_eq!(a.is_zero(), x == 0);
            assert_eq!(a.is_non_zero(), x != 0);
            assert_eq!(a.is_all_ones(), x == u128::MAX);
        }
        assert_eq!(Uint128::from_u128(1 << 127).get_signed_double(), -(2f64.powi(127)));
        assert_eq!(Uint128::from_u128(-5i128 as u128).get_signed_double(), -5.0);
    }

    #[test]
    fn shifts_follow_cpp() {
        let x = V.to_u128();
        for s in 0..=200i32 {
            assert_eq!((V >> s).to_u128(), if s >= 128 { 0 } else { x >> s });
            assert_eq!((V << s).to_u128(), if s >= 128 { 0 } else { x << s });
        }
        for s in [-1, -64, i32::MIN] {
            assert_eq!(V >> s, V);
            assert_eq!(V << s, V);
        }
    }

    #[test]
    fn get_and_set_bits() {
        let x = V.to_u128();
        for ofs in 0..128u32 {
            for len in 1..=64u32.min(128 - ofs) {
                let mask = if len == 64 { u128::from(u64::MAX) } else { (1u128 << len) - 1 };
                assert_eq!(u128::from(V.get_bits64(ofs, len)), (x >> ofs) & mask);
                let val = 0x5A5A_5A5A_5A5A_5A5A_u64 & mask as u64;
                let mut w = V;
                w.set_bits(val, ofs, len);
                assert_eq!(w.to_u128(), (x & !(mask << ofs)) | (u128::from(val) << ofs));
            }
        }
        // Past bit 127: zero-fill; >= 2^31: negative C++ int shift, value unshifted.
        assert_eq!(u128::from(V.get_bits64(120, 64)), x >> 120);
        assert_eq!(V.get_bits64(128, 8), 0);
        assert_eq!(V.get_bits64(0x7FFF_FFFF, 8), 0);
        assert_eq!(V.get_bits64(0x8000_0000, 8), 0xEF);
        assert_eq!(V.get_bits64(u32::MAX, 16), 0xCDEF);
        assert_eq!(V.get_bits64(5, 0), 0);
        assert_eq!(V.get_bits64(0, 65), V.get_low());
        let mut ofs = u32::MAX - 3;
        assert_eq!(V.next_bits(&mut ofs, 8), 0xEF);
        assert_eq!(ofs, 4);
        assert_eq!(V.get_bits(4, 40), 0x789A_BCDE);
        // set_bits out of contract: no panic.
        let mut w = V;
        w.set_bits(u64::MAX, 200, 0).set_bits(1, u32::MAX, 300);
    }

    #[test]
    fn printing() {
        let mut out = Vec::new();
        V.print_hex(&mut out).unwrap();
        assert_eq!(out, b"0xfedcba98765432100123456789abcdef");
        let mut s = String::new();
        Uint128::from_u64(0).format_unsigned(&mut s);
        Uint128::from_u128(u128::MAX).format_signed(&mut s);
        Uint128::from_u128(1 << 127).format_signed(&mut s);
        Uint128::from_u128(u128::MAX).format_unsigned(&mut s);
        assert_eq!(s, format!("0-1-170141183460469231731687303715884105728{}", u128::MAX));
        let mut out = Vec::new();
        Uint128::from_u64(12345).print_unsigned(&mut out).unwrap();
        Uint128::from_u128(12345u128.wrapping_neg()).print_signed(&mut out).unwrap();
        assert_eq!(out, b"12345-12345");
    }
}
