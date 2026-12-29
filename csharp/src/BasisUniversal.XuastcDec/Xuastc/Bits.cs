// Bits.cs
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

// C++: transcoder/basisu_transcoder_internal.h (basist::bitwise_decoder, basist::simplified_bitwise_decoder)
// Rust: rust/xuastc-dec/src/xuastc/bits.rs

using System;
using System.Runtime.CompilerServices;

namespace BasisUniversal.XuastcDec.Xuastc
{
    /// <summary>
    /// LSB-first bit reader over a byte span (full Zstd <c>raw_bits</c> reader). Reads past the end return 0 bits
    /// and never fail or throw.
    /// C++: <c>basist::bitwise_decoder</c> (basisu_transcoder_internal.h) | Rust: <c>BitwiseDecoder&lt;'a&gt;</c>
    /// </summary>
    public ref struct BitwiseDecoder
    {
        private readonly ReadOnlySpan<byte> _buf;
        private int _pos;
        private uint _bitBuf;
        private uint _bitBufSize;

        /// <summary>A reader at the start of <paramref name="buf"/>. C++: <c>bitwise_decoder::init</c> (basisu_transcoder_internal.h).</summary>
        public BitwiseDecoder(ReadOnlySpan<byte> buf)
        {
            _buf = buf;
            _pos = 0;
            _bitBuf = 0u;
            _bitBufSize = 0u;
        }

        /// <summary>
        /// The next <paramref name="numBits"/> bits without consuming them, fetching whole bytes (0 past the end) as
        /// needed. Values &gt; 25 are clamped to 25.
        /// C++: <c>bitwise_decoder::peek_bits</c> (basisu_transcoder_internal.h)
        /// </summary>
        public uint PeekBits(uint numBits)
        {
            if (numBits == 0u)
                return 0u;
            if (numBits > 25u)
                numBits = 25u;
            unchecked
            {
                while (_bitBufSize < numBits)
                {
                    uint c;
                    if ((uint)_pos < (uint)_buf.Length)
                        c = _buf[_pos++];
                    else
                        c = 0u;
                    _bitBuf |= c << (int)_bitBufSize; // _bitBufSize <= 24 here
                    _bitBufSize += 8u;
                }
                return _bitBuf & ((1u << (int)numBits) - 1u);
            }
        }

        /// <summary>
        /// Drops <paramref name="numBits"/> buffered bits (clamped to buffered count).
        /// C++: <c>bitwise_decoder::remove_bits</c> (basisu_transcoder_internal.h)
        /// </summary>
        public void RemoveBits(uint numBits)
        {
            uint n = numBits < _bitBufSize ? numBits : _bitBufSize;
            // C# masks shift count mod 32: branch on n >= 32 so shifting by 32 yields 0.
            _bitBuf = n >= 32u ? 0u : (_bitBuf >> (int)n);
            unchecked
            {
                _bitBufSize -= n;
            }
        }

        /// <summary>
        /// Reads <paramref name="numBits"/> (0..=32) bits, LSB first; 26..=32 are read as 25 + the rest.
        /// Values &gt; 32 are clamped to 32.
        /// C++: <c>bitwise_decoder::get_bits</c> (basisu_transcoder_internal.h)
        /// </summary>
        public uint GetBits(uint numBits)
        {
            if (numBits > 32u)
                numBits = 32u;
            if (numBits > 25u)
            {
                uint bits0 = PeekBits(25u);
                RemoveBits(25u);
                uint rest = numBits - 25u;
                uint bits = PeekBits(rest);
                RemoveBits(rest);
                return unchecked(bits0 | (bits << 25));
            }
            uint res = PeekBits(numBits);
            RemoveBits(numBits);
            return res;
        }

        /// <summary>
        /// Truncated binary code for <c>0..n</c>.
        /// C++: <c>bitwise_decoder::decode_truncated_binary</c> (basisu_transcoder_internal.h)
        /// </summary>
        public uint DecodeTruncatedBinary(uint n)
        {
            unchecked
            {
                uint k = Arith.FloorLog2I(n);
                uint u = (uint)((1ul << (int)(k + 1u)) - (ulong)n);
                uint result = GetBits(k);
                if (result >= u)
                {
                    uint b = GetBits(1u);
                    result = ((result << 1) | b) - u;
                }
                return result;
            }
        }

        /// <summary>Bytes not fetched yet x 8, plus buffered bits. C++: <c>get_bits_remaining</c> (basisu_transcoder_internal.h).</summary>
        public readonly long GetBitsRemaining() => (long)(_buf.Length - _pos) * 8L + _bitBufSize;

        /// <summary>True if every byte has been fetched (bits may remain buffered). C++: <c>at_end</c> (basisu_transcoder_internal.h).</summary>
        public readonly bool AtEnd => _pos == _buf.Length;

        /// <summary>Offset of the next byte to fetch (state inspection).</summary>
        public readonly int Pos => _pos;
        /// <summary>The bit buffer (state inspection).</summary>
        public readonly uint BitBuf => _bitBuf;
        /// <summary>The buffered bit count (state inspection).</summary>
        public readonly uint BitBufSize => _bitBufSize;
    }

    /// <summary>
    /// Side-stream reader: 1/2/4-bit codes that never cross bytes (LSB first within a byte), or whole bytes.
    /// Past the end it reads 0 and sets <see cref="Overrun"/>.
    /// <para>
    /// Stored as a regular value type over <see cref="ReadOnlyMemory{T}"/> so callers can hold arrays of 9 (hybrid)
    /// or 19 (full Zstd) side decoders without heap-boxing.
    /// </para>
    /// C++: <c>basist::simplified_bitwise_decoder</c> (basisu_transcoder_internal.h) | Rust: <c>SimplifiedBitwiseDecoder&lt;'a&gt;</c>
    /// </summary>
    public struct SimplifiedBitwiseDecoder
    {
        private readonly ReadOnlyMemory<byte> _buf;
        private int _pos;
        private uint _bitBuf;
        private bool _overrun;

        /// <summary>A reader at the start of <paramref name="buf"/>. C++: <c>simplified_bitwise_decoder::init</c> (basisu_transcoder_internal.h).</summary>
        public SimplifiedBitwiseDecoder(ReadOnlyMemory<byte> buf)
        {
            _buf = buf;
            _pos = 0;
            _bitBuf = 1u;
            _overrun = false;
        }

        /// <summary>A reader at the start of <paramref name="buf"/>.</summary>
        public SimplifiedBitwiseDecoder(byte[]? buf)
            : this(buf is null ? ReadOnlyMemory<byte>.Empty : new ReadOnlyMemory<byte>(buf))
        {
        }

        /// <summary>A reader over a slice of <paramref name="buf"/>.</summary>
        public SimplifiedBitwiseDecoder(byte[] buf, int offset, int count)
            : this(new ReadOnlyMemory<byte>(buf, offset, count))
        {
        }

        /// <summary>The next byte, or 0 (setting <see cref="Overrun"/>) past the end. C++: <c>get_next_byte</c> (basisu_transcoder_internal.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public uint GetNextByte()
        {
            ReadOnlySpan<byte> span = _buf.Span;
            if ((uint)_pos < (uint)span.Length)
                return span[_pos++];
            _overrun = true;
            return 0u;
        }

        /// <summary>True if anything was read past the end (corrupt input). C++: <c>overrun</c> (basisu_transcoder_internal.h).</summary>
        public readonly bool Overrun => _overrun;

        /// <summary>True if every byte has been fetched. C++: <c>at_end</c> (basisu_transcoder_internal.h).</summary>
        public readonly bool AtEnd => _pos == _buf.Length;

        /// <summary>
        /// Reads a <paramref name="numBits"/> code (1, 2, 4, or 8; codes cannot cross bytes): refills a byte when
        /// the buffer is empty.
        /// C++: <c>simplified_bitwise_decoder::get_bits</c> (basisu_transcoder_internal.h)
        /// </summary>
        public uint GetBits(uint numBits)
        {
            if (_bitBuf <= 1u)
                _bitBuf = 256u | GetNextByte();
            // C# masks shift count mod 32: branch on numBits >= 32.
            uint mask = numBits >= 32u ? uint.MaxValue : unchecked((1u << (int)numBits) - 1u);
            uint res = _bitBuf & mask;
            _bitBuf = numBits >= 32u ? 0u : (_bitBuf >> (int)numBits);
            return res;
        }

        /// <summary>C++: <c>simplified_bitwise_decoder::get_bits1</c> (basisu_transcoder_internal.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public uint GetBits1() => GetBits(1u);

        /// <summary>C++: <c>simplified_bitwise_decoder::get_bits2</c> (basisu_transcoder_internal.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public uint GetBits2() => GetBits(2u);

        /// <summary>C++: <c>simplified_bitwise_decoder::get_bits4</c> (basisu_transcoder_internal.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public uint GetBits4() => GetBits(4u);

        /// <summary>The next byte, bypassing the bit buffer. C++: <c>simplified_bitwise_decoder::get_bits8</c> (basisu_transcoder_internal.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public uint GetBits8() => GetNextByte();

        /// <summary>Offset of the next byte (state inspection).</summary>
        public readonly int Pos => _pos;
        /// <summary>The bit buffer including its sentinel bit (state inspection).</summary>
        public readonly uint BitBuf => _bitBuf;
    }
}
