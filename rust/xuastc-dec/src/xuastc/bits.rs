// bits.rs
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

//! Port of the two plain bit readers the XUASTC LDR decoders use:
//! * [`BitwiseDecoder`]: C++ `basist::bitwise_decoder` (`basisu_transcoder_internal.h`), the full Zstd profile's
//!   `raw_bits` reader (LSB first, multi-bit fields, reads past the end return 0 bits);
//! * [`SimplifiedBitwiseDecoder`]: C++ `basist::simplified_bitwise_decoder` (`basisu_transcoder_internal.h`),
//!   the side-stream reader (1/2/4-bit codes within a byte, or whole bytes; reads past the end set `overrun`).
//!
//! Only the methods the XUASTC decoders call are ported (`get_bits`, `decode_truncated_binary`, `at_end`,
//! `get_bits_remaining`; `get_bits1/2/4/8`, `overrun`). Not ported: `bitwise_decoder::decode_rice`, `decode_vlc`,
//! `decode_huffman`, `read_huffman_table` (ETC1S / UASTC paths only). Nothing here can panic on any input.

use super::arith::floor_log2i;

/// LSB-first bit reader over a byte slice. Reads past the end return 0 bits and never fail.
///
/// C++: `basist::bitwise_decoder` (`basisu_transcoder_internal.h`). The C++ pointers become the offset `pos`.
#[derive(Debug, Clone)]
pub struct BitwiseDecoder<'a> {
    /// The data (`m_pBuf_start`, `m_buf_size`).
    buf: &'a [u8],
    /// Offset of the next byte to fetch (`m_pBuf - m_pBuf_start`), in `0..=buf.len()`.
    pos: usize,
    /// Buffered bits, LSB first (`m_bit_buf`).
    bit_buf: u32,
    /// Number of buffered bits (`m_bit_buf_size`), <= 32.
    bit_buf_size: u32,
}

impl<'a> BitwiseDecoder<'a> {
    /// A reader at the start of `buf`.
    ///
    /// C++: `bitwise_decoder::init` (`basisu_transcoder_internal.h`; its only failure, a null pointer with a
    /// non-zero size, cannot happen with a slice).
    #[must_use]
    pub fn new(buf: &'a [u8]) -> Self {
        Self { buf, pos: 0, bit_buf: 0, bit_buf_size: 0 }
    }

    /// The next `num_bits` bits without consuming them, fetching whole bytes (0 past the end) as needed.
    /// `num_bits` must be <= 25 (C++: Debug assert); larger values are clamped to 25.
    ///
    /// C++: `bitwise_decoder::peek_bits` (`basisu_transcoder_internal.h`).
    pub fn peek_bits(&mut self, num_bits: u32) -> u32 {
        if num_bits == 0 {
            return 0;
        }
        let num_bits = num_bits.min(25);
        while self.bit_buf_size < num_bits {
            let c = match self.buf.get(self.pos) {
                Some(&b) => {
                    self.pos += 1;
                    u32::from(b)
                }
                None => 0,
            };
            // PORTING NOTE: u32 result (up to 2^32 - 1). JS: `(c << s) >>> 0` (JS `<<` yields a signed int32).
            self.bit_buf |= c << self.bit_buf_size; // bit_buf_size <= 24 here
            self.bit_buf_size += 8;
        }
        self.bit_buf & ((1_u32 << num_bits) - 1)
    }

    /// Drops `num_bits` buffered bits (at most the buffered count; C++: Debug assert, clamped here).
    ///
    /// C++: `bitwise_decoder::remove_bits` (`basisu_transcoder_internal.h`).
    pub fn remove_bits(&mut self, num_bits: u32) {
        let n = num_bits.min(self.bit_buf_size);
        // PORTING NOTE: n may be 32 and must give 0. JS/C# mask the shift count (x >>> 32 == x): branch on n >= 32.
        self.bit_buf = self.bit_buf.checked_shr(n).unwrap_or(0);
        self.bit_buf_size -= n;
    }

    /// Reads `num_bits` (0..=32) bits, low bit first; 26..=32 are read as 25 + the rest. `num_bits` > 32 (C++: Debug
    /// assert) is clamped to 32.
    ///
    /// C++: `bitwise_decoder::get_bits` (`basisu_transcoder_internal.h`).
    pub fn get_bits(&mut self, num_bits: u32) -> u32 {
        let num_bits = num_bits.min(32);
        if num_bits > 25 {
            let bits0 = self.peek_bits(25);
            self.remove_bits(25);
            let rest = num_bits - 25;
            let bits = self.peek_bits(rest);
            self.remove_bits(rest);
            return bits0 | (bits << 25);
        }
        let bits = self.peek_bits(num_bits);
        self.remove_bits(num_bits);
        bits
    }

    /// A truncated binary code for `0..n`: `k = floor_log2(n)`, `u = 2^(k+1) - n`, `r = get_bits(k)`, and if `r >= u`
    /// one more bit: `r = ((r << 1) | get_bits(1)) - u`. (`n` < 2: C++ Debug assert; the result is then 0.)
    ///
    /// C++: `bitwise_decoder::decode_truncated_binary` (`basisu_transcoder_internal.h`).
    pub fn decode_truncated_binary(&mut self, n: u32) -> u32 {
        let k = floor_log2i(n);
        #[allow(clippy::cast_possible_truncation)] // 2^(k+1) - n < 2^32 for n >= 2^k (u64: no C++ UB at k = 31)
        let u = ((1_u64 << (k + 1)) - u64::from(n)) as u32;
        let mut result = self.get_bits(k);
        if result >= u {
            let b = self.get_bits(1);
            result = (result.wrapping_shl(1) | b).wrapping_sub(u);
        }
        result
    }

    /// Bytes not fetched yet x 8, plus the buffered bits.
    ///
    /// C++: `bitwise_decoder::get_bits_remaining` (`basisu_transcoder_internal.h`).
    #[must_use]
    pub fn get_bits_remaining(&self) -> usize {
        (self.buf.len() - self.pos) * 8 + self.bit_buf_size as usize
    }

    /// True if every byte has been fetched (bits may remain buffered).
    ///
    /// C++: `bitwise_decoder::at_end` (`basisu_transcoder_internal.h`).
    #[must_use]
    pub fn at_end(&self) -> bool {
        self.pos == self.buf.len()
    }

    /// Offset of the next byte to fetch (state inspection: cross-checks and tests).
    #[must_use]
    pub fn pos(&self) -> usize {
        self.pos
    }
    /// The bit buffer (state inspection).
    #[must_use]
    pub fn bit_buf(&self) -> u32 {
        self.bit_buf
    }
    /// The buffered bit count (state inspection).
    #[must_use]
    pub fn bit_buf_size(&self) -> u32 {
        self.bit_buf_size
    }
}

/// Side-stream reader: 1/2/4-bit codes that never cross bytes (LSB first within a byte), or whole bytes. Every stream
/// uses exactly one code width. Past the end it reads 0 and sets [`Self::overrun`].
///
/// C++: `basist::simplified_bitwise_decoder` (`basisu_transcoder_internal.h`).
#[derive(Debug, Clone)]
pub struct SimplifiedBitwiseDecoder<'a> {
    /// The data.
    buf: &'a [u8],
    /// Offset of the next byte (`m_pBuf - start`), in `0..=buf.len()`.
    pos: usize,
    /// Bit buffer with a sentinel 1 above the remaining bits (`m_bit_buf`); <= 1 means empty. Starts at 1.
    bit_buf: u32,
    /// Something was read past the end (`m_overrun`).
    overrun: bool,
}

impl<'a> SimplifiedBitwiseDecoder<'a> {
    /// A reader at the start of `buf`.
    ///
    /// C++: `simplified_bitwise_decoder::init` (`basisu_transcoder_internal.h`; its only failure, a null pointer
    /// with a non-zero size, cannot happen with a slice).
    #[must_use]
    pub fn new(buf: &'a [u8]) -> Self {
        Self { buf, pos: 0, bit_buf: 1, overrun: false }
    }

    /// The next byte, or 0 (setting `overrun`) past the end.
    ///
    /// C++: `simplified_bitwise_decoder::get_next_byte` (`basisu_transcoder_internal.h`).
    pub fn get_next_byte(&mut self) -> u32 {
        if let Some(&b) = self.buf.get(self.pos) {
            self.pos += 1;
            return u32::from(b);
        }
        self.overrun = true;
        0
    }

    /// True if anything was read past the end (corrupt input).
    ///
    /// C++: `simplified_bitwise_decoder::overrun` (`basisu_transcoder_internal.h`).
    #[must_use]
    pub fn overrun(&self) -> bool {
        self.overrun
    }

    /// True if every byte has been fetched.
    ///
    /// C++: `simplified_bitwise_decoder::at_end` (`basisu_transcoder_internal.h`).
    #[must_use]
    pub fn at_end(&self) -> bool {
        self.pos == self.buf.len()
    }

    /// Reads a `num_bits` code (1, 2, 4 or 8; codes cannot cross bytes): refills a byte when the buffer is empty.
    /// Other widths are not reachable (C++: Debug assert when the buffer runs dry inside a code); they behave like the
    /// release C++ (`num_bits` >= 32 reads the whole buffer and empties it).
    ///
    /// C++: `simplified_bitwise_decoder::get_bits` (`basisu_transcoder_internal.h`).
    pub fn get_bits(&mut self, num_bits: u32) -> u32 {
        if self.bit_buf <= 1 {
            self.bit_buf = 256 | self.get_next_byte();
        }
        // PORTING NOTE: num_bits may be 32 -> mask = all ones. JS/C# take the shift count mod 32: branch on n >= 32.
        let mask = 1_u32.checked_shl(num_bits).map_or(u32::MAX, |b| b - 1);
        let res = self.bit_buf & mask;
        // PORTING NOTE: num_bits may be 32 and must give 0 (JS/C#: branch on n >= 32, as above).
        self.bit_buf = self.bit_buf.checked_shr(num_bits).unwrap_or(0);
        res
    }

    /// C++: `simplified_bitwise_decoder::get_bits1` (`basisu_transcoder_internal.h`).
    pub fn get_bits1(&mut self) -> u32 {
        self.get_bits(1)
    }

    /// C++: `simplified_bitwise_decoder::get_bits2` (`basisu_transcoder_internal.h`).
    pub fn get_bits2(&mut self) -> u32 {
        self.get_bits(2)
    }

    /// C++: `simplified_bitwise_decoder::get_bits4` (`basisu_transcoder_internal.h`).
    pub fn get_bits4(&mut self) -> u32 {
        self.get_bits(4)
    }

    /// The next byte, bypassing the bit buffer (streams that use bytes never use the bit buffer).
    ///
    /// C++: `simplified_bitwise_decoder::get_bits8` (`basisu_transcoder_internal.h`).
    pub fn get_bits8(&mut self) -> u32 {
        self.get_next_byte()
    }

    /// Offset of the next byte (state inspection: cross-checks and tests).
    #[must_use]
    pub fn pos(&self) -> usize {
        self.pos
    }
    /// The bit buffer incl. its sentinel (state inspection).
    #[must_use]
    pub fn bit_buf(&self) -> u32 {
        self.bit_buf
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn bitwise_lsb_first_and_past_end() {
        let mut d = BitwiseDecoder::new(&[0b1010_0110, 0xFF]);
        assert_eq!(d.get_bits(3), 0b110);
        assert_eq!(d.get_bits(0), 0);
        assert_eq!(d.get_bits(7), 0b111_0100);
        assert!(d.at_end());
        assert_eq!(d.get_bits_remaining(), 6);
        assert_eq!(d.get_bits(32), 0x3F);
        assert_eq!(d.get_bits(32), 0);
        assert_eq!(d.get_bits_remaining(), 6); // zero bits fetched past the end stay buffered
    }

    #[test]
    fn bitwise_32_bit_reads() {
        let bytes = [0x78, 0x56, 0x34, 0x12, 0xEF, 0xCD, 0xAB, 0x89];
        let mut d = BitwiseDecoder::new(&bytes);
        assert_eq!(d.get_bits(32), 0x1234_5678);
        assert_eq!(d.get_bits(32), 0x89AB_CDEF);
        let mut d = BitwiseDecoder::new(&bytes);
        assert_eq!(d.get_bits(4), 8);
        assert_eq!(d.get_bits(28), 0x0123_4567);
    }

    #[test]
    fn truncated_binary() {
        // n = 5: k = 2, u = 3: values 0..2 in 2 bits, 3 and 4 in 3 bits.
        let mut d = BitwiseDecoder::new(&[0b0000_0011, 0b0000_0111]);
        assert_eq!(d.decode_truncated_binary(5), 3); // r = 3 >= 3: (3 << 1 | 0) - 3
        let mut d = BitwiseDecoder::new(&[0b0000_0111]);
        assert_eq!(d.decode_truncated_binary(5), 4); // (3 << 1 | 1) - 3
        let mut d = BitwiseDecoder::new(&[0b10]);
        assert_eq!(d.decode_truncated_binary(5), 2);
        assert_eq!(BitwiseDecoder::new(&[0xFF; 8]).decode_truncated_binary(0), 0);
        assert_eq!(BitwiseDecoder::new(&[0xFF; 8]).decode_truncated_binary(1), 0);
        let _ = BitwiseDecoder::new(&[0xFF; 8]).decode_truncated_binary(u32::MAX);
    }

    #[test]
    fn simplified_codes_and_overrun() {
        let mut d = SimplifiedBitwiseDecoder::new(&[0b1110_0100]);
        assert_eq!((d.get_bits2(), d.get_bits2(), d.get_bits2(), d.get_bits2()), (0, 1, 2, 3));
        assert!(d.at_end() && !d.overrun());
        assert_eq!(d.get_bits2(), 0);
        assert!(d.overrun());
        let mut d = SimplifiedBitwiseDecoder::new(&[0xA5, 7]);
        assert_eq!((d.get_bits4(), d.get_bits4()), (5, 0xA));
        assert_eq!(d.get_bits(4), 7);
        let mut d = SimplifiedBitwiseDecoder::new(&[9]);
        assert_eq!(d.get_bits8(), 9);
        assert_eq!(d.get_bits8(), 0);
        assert!(d.overrun());
        // Unreachable widths never panic.
        let mut d = SimplifiedBitwiseDecoder::new(&[0xFF; 4]);
        for n in [0, 3, 9, 31, 32, 33, u32::MAX] {
            let _ = d.get_bits(n);
        }
    }
}
