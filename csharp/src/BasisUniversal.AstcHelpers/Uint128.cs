// Uint128.cs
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

// C++: astc_helpers::uint128 & divide (transcoder/basisu_astc_helpers.h)
// Rust: rust/xuastc-dec/src/astc_helpers/uint128.rs

using System;
using System.Buffers.Binary;
using System.Globalization;
using System.Runtime.CompilerServices;
using System.Text;

namespace BasisUniversal.AstcHelpers
{
    /// <summary>
    /// Unsigned 128-bit integer with signed helpers, built on two 64-bit limbs (<see cref="Lo"/>, <see cref="Hi"/>)
    /// for <c>netstandard2.1</c> / C# 9.0 compatibility. All arithmetic wraps modulo 2^128 inside explicit
    /// <c>unchecked</c> blocks; never throws on any input.
    /// C++: <c>astc_helpers::uint128</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>uint128::Uint128</c>
    /// </summary>
    public readonly struct Uint128 : IEquatable<Uint128>, IComparable<Uint128>
    {
        /// <summary>Low 64 bits. C++: <c>m_lo</c> (basisu_astc_helpers.h).</summary>
        public readonly ulong Lo;
        /// <summary>High 64 bits. C++: <c>m_hi</c> (basisu_astc_helpers.h).</summary>
        public readonly ulong Hi;

        /// <summary>Zero (0).</summary>
        public static Uint128 Zero => default;
        /// <summary>One (1).</summary>
        public static Uint128 One => new Uint128(1ul, 0ul);
        /// <summary>All ones (2^128 - 1).</summary>
        public static Uint128 MaxValue => new Uint128(ulong.MaxValue, ulong.MaxValue);

        /// <summary>Constructs from a 64-bit value (high half zero). C++: <c>uint128(uint64_t)</c> (basisu_astc_helpers.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public Uint128(ulong lo)
        {
            Lo = lo;
            Hi = 0ul;
        }

        /// <summary>Constructs from low and high 64-bit halves. C++: <c>uint128(uint64_t, uint64_t)</c> (basisu_astc_helpers.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public Uint128(ulong lo, ulong hi)
        {
            Lo = lo;
            Hi = hi;
        }

        /// <summary>From a 64-bit value (high half zero). Rust: <c>Uint128::from_u64</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static Uint128 FromU64(ulong lo) => new Uint128(lo, 0ul);

        /// <summary>From a signed 64-bit value sign-extended to 128 bits. C++: <c>set_signed</c> (basisu_astc_helpers.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static Uint128 FromSigned(long lo) => new Uint128(unchecked((ulong)lo), lo < 0L ? ulong.MaxValue : 0ul);

        /// <summary>Reads 16 little-endian bytes into a <see cref="Uint128"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static Uint128 FromLeBytes(ReadOnlySpan<byte> bytes)
        {
            if (bytes.Length < 16)
                throw new ArgumentException("Source span must have length >= 16.", nameof(bytes));
            ulong lo = BinaryPrimitives.ReadUInt64LittleEndian(bytes);
            ulong hi = BinaryPrimitives.ReadUInt64LittleEndian(bytes.Slice(8));
            return new Uint128(lo, hi);
        }

        /// <summary>Writes this value as 16 little-endian bytes into <paramref name="dst"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public void ToLeBytes(Span<byte> dst)
        {
            if (dst.Length < 16)
                throw new ArgumentException("Destination span must have length >= 16.", nameof(dst));
            BinaryPrimitives.WriteUInt64LittleEndian(dst, Lo);
            BinaryPrimitives.WriteUInt64LittleEndian(dst.Slice(8), Hi);
        }

        /// <summary>Returns this value as a newly allocated 16-byte little-endian array.</summary>
        public byte[] ToLeBytes()
        {
            byte[] dst = new byte[16];
            ToLeBytes(dst);
            return dst;
        }

        /// <summary>Implicit widening conversion from <see cref="ulong"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static implicit operator Uint128(ulong lo) => new Uint128(lo, 0ul);

        /// <summary>Low 8 bits. C++: <c>operator uint8_t</c> (basisu_astc_helpers.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public byte AsU8() => unchecked((byte)Lo);

        /// <summary>Low 16 bits. C++: <c>operator uint16_t</c> (basisu_astc_helpers.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public ushort AsU16() => unchecked((ushort)Lo);

        /// <summary>Low 32 bits. C++: <c>operator uint32_t</c> (basisu_astc_helpers.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public uint AsU32() => unchecked((uint)Lo);

        /// <summary>Low 64 bits. C++: <c>operator uint64_t</c> (basisu_astc_helpers.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public ulong AsU64() => Lo;

        /// <summary>Low 64 bits. C++: <c>get_low</c> (basisu_astc_helpers.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public ulong GetLow() => Lo;

        /// <summary>High 64 bits. C++: <c>get_high</c> (basisu_astc_helpers.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public ulong GetHigh() => Hi;

        /// <summary>True if 0. C++: <c>is_zero</c> (basisu_astc_helpers.h).</summary>
        public bool IsZero => Lo == 0ul && Hi == 0ul;

        /// <summary>True if all 128 bits are 1. C++: <c>is_all_ones</c> (basisu_astc_helpers.h).</summary>
        public bool IsAllOnes => Lo == ulong.MaxValue && Hi == ulong.MaxValue;

        /// <summary>True if not 0. C++: <c>is_non_zero</c> (basisu_astc_helpers.h).</summary>
        public bool IsNonZero => Lo != 0ul || Hi != 0ul;

        /// <summary>True if bit 127 is set (negative in two's complement). C++: <c>is_signed</c> (basisu_astc_helpers.h).</summary>
        public bool IsSigned => (Hi >> 63) != 0ul;

        /// <summary>Two's-complement signed <c>&lt;</c>. C++: <c>signed_less</c> (basisu_astc_helpers.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public bool SignedLess(Uint128 rhs)
        {
            bool lSigned = IsSigned;
            bool rSigned = rhs.IsSigned;
            if (lSigned == rSigned)
                return this < rhs;
            return lSigned && !rSigned;
        }

        /// <summary>Two's-complement signed <c>&gt;</c>. C++: <c>signed_greater</c> (basisu_astc_helpers.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public bool SignedGreater(Uint128 rhs) => rhs.SignedLess(this);

        /// <summary>Two's-complement signed <c>&lt;=</c>. C++: <c>signed_less_equal</c> (basisu_astc_helpers.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public bool SignedLessEqual(Uint128 rhs) => !rhs.SignedLess(this);

        /// <summary>Two's-complement signed <c>&gt;=</c>. C++: <c>signed_greater_equal</c> (basisu_astc_helpers.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public bool SignedGreaterEqual(Uint128 rhs) => !SignedLess(rhs);

        /// <summary>Value as <see cref="double"/>: <c>(double)Hi * 2^64 + (double)Lo</c>. C++: <c>get_double</c> (basisu_astc_helpers.h).</summary>
        public double GetDouble()
        {
            DetOps.EnsureFpEnvironmentChecked();
            double res = 0.0;
            if (Hi != 0ul)
                res = DetOps.U64ToDouble(Hi) * 18446744073709551616.0;
            res += DetOps.U64ToDouble(Lo);
            return res;
        }

        /// <summary>Two's-complement signed value as <see cref="double"/>. C++: <c>get_signed_double</c> (basisu_astc_helpers.h).</summary>
        public double GetSignedDouble() => IsSigned ? -Abs().GetDouble() : GetDouble();

        /// <summary>Two's-complement absolute value. C++: <c>abs</c> (basisu_astc_helpers.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public Uint128 Abs() => IsSigned ? -this : this;

        /// <summary>
        /// Logical left shift: negative shifts leave the value unchanged, shifts &gt;= 128 yield 0.
        /// C++: <c>operator&lt;&lt;=</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>Shl</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public Uint128 Shl(int shift)
        {
            if (shift <= 0)
                return this;
            if (shift >= 128)
                return Zero;
            if (shift >= 64)
                return new Uint128(0ul, Lo << (shift - 64));
            return new Uint128(Lo << shift, (Hi << shift) | (Lo >> (64 - shift)));
        }

        /// <summary>
        /// Logical right shift: negative shifts leave the value unchanged, shifts &gt;= 128 yield 0.
        /// C++: <c>operator&gt;&gt;=</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>Shr</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public Uint128 Shr(int shift)
        {
            if (shift <= 0)
                return this;
            if (shift >= 128)
                return Zero;
            if (shift >= 64)
                return new Uint128(Hi >> (shift - 64), 0ul);
            return new Uint128((Lo >> shift) | (Hi << (64 - shift)), Hi >> shift);
        }

        /// <summary>
        /// Arithmetic shift right.
        /// C++: <c>signed_shift_right</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>signed_shift_right</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public Uint128 SignedShiftRight(int shift)
        {
            Uint128 res = Shr(shift);
            if (IsSigned)
            {
                Uint128 x = (~Zero).Shr(shift);
                res |= ~x;
            }
            return res;
        }

        /// <summary>Byte-reversed value (byte 0 &lt;-&gt; byte 15). C++: <c>get_byteswapped</c> (basisu_astc_helpers.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public Uint128 GetByteswapped() =>
            new Uint128(BinaryPrimitives.ReverseEndianness(Hi), BinaryPrimitives.ReverseEndianness(Lo));

        /// <summary>Full 128-bit bit reversal. C++: <c>get_reversed_bits</c> (basisu_astc_helpers.h) | Rust: <c>get_reversed_bits</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public Uint128 GetReversedBits() => new Uint128(DetOps.BitReverse64(Hi), DetOps.BitReverse64(Lo));

        /// <summary>Alias for <see cref="GetReversedBits"/> (128-bit reversal).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public Uint128 ReverseBits() => GetReversedBits();

        /// <summary>
        /// Extracts <paramref name="bitLen"/> bits starting at <paramref name="bitOfs"/>: <c>(this &gt;&gt; (int)bitOfs) &amp; mask</c>.
        /// Matches C++ release and Rust behavior for all inputs (past bit 127 reads 0; offsets &gt;= 2^31 do not shift).
        /// C++: <c>get_bits64</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>get_bits64</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public ulong GetBits64(uint bitOfs, uint bitLen)
        {
            unchecked
            {
                Uint128 res = Shr((int)bitOfs);
                ulong bitmask = bitLen >= 64u ? ulong.MaxValue : ((1ul << (int)bitLen) - 1ul);
                return res.Lo & bitmask;
            }
        }

        /// <summary>
        /// <see cref="GetBits64"/> truncated to <see cref="uint"/>.
        /// C++: <c>get_bits</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>get_bits</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public uint GetBits(uint bitOfs, uint bitLen) => unchecked((uint)GetBits64(bitOfs, bitLen));

        /// <summary>
        /// Reads <paramref name="len"/> bits at <paramref name="bitOfs"/> and advances <paramref name="bitOfs"/> by <paramref name="len"/> (wrapping).
        /// C++: <c>next_bits</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>next_bits</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public uint NextBits(ref uint bitOfs, uint len)
        {
            uint x = GetBits(bitOfs, len);
            bitOfs = unchecked(bitOfs + len);
            return x;
        }

        /// <summary>
        /// Returns a copy with <paramref name="numBits"/> bits at <paramref name="bitOfs"/> replaced by <paramref name="val"/>.
        /// C++: <c>set_bits</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>set_bits</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public Uint128 SetBits(ulong val, uint bitOfs, uint numBits)
        {
            unchecked
            {
                Uint128 bitmask = (One << (int)numBits) - One;
                bitmask <<= (int)bitOfs;
                return (this & ~bitmask) | (FromU64(val) << (int)bitOfs);
            }
        }

        /// <summary>
        /// Unsigned 128-bit division returning <c>(Quot, Rem)</c>. Division by zero yields <c>(MaxValue, Zero)</c>.
        /// C++: <c>astc_helpers::divide</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>uint128::divide</c>
        /// </summary>
        public static (Uint128 Quot, Uint128 Rem) Divide(Uint128 dividend, Uint128 divisor)
        {
            if (divisor.IsZero)
                return (MaxValue, Zero);

            Uint128 quotient = Zero;
            Uint128 remainder = Zero;
            Uint128 one = One;

            for (int i = 127; i >= 0; i--)
            {
                remainder = (remainder << 1) | ((dividend >> i) & one);
                if (remainder >= divisor)
                {
                    remainder -= divisor;
                    quotient |= one << i;
                }
            }

            return (quotient, remainder);
        }

        /// <summary>Formats as <c>0x</c> followed by 32 lowercase hex digits. C++: <c>print_hex</c> (basisu_astc_helpers.h).</summary>
        public string ToHexString() => string.Format(CultureInfo.InvariantCulture, "0x{0:x16}{1:x16}", Hi, Lo);

        /// <summary>Formats unsigned decimal representation. C++: <c>format_unsigned</c> (basisu_astc_helpers.h).</summary>
        public string FormatUnsigned()
        {
            Span<char> digits = stackalloc char[40];
            int count = 0;
            Uint128 k = this;
            Uint128 ten = FromU64(10ul);
            do
            {
                (Uint128 q, Uint128 r) = Divide(k, ten);
                digits[count++] = (char)('0' + r.AsU8());
                k = q;
            } while (k.IsNonZero);

            var sb = new StringBuilder(count);
            for (int i = count - 1; i >= 0; i--)
                sb.Append(digits[i]);
            return sb.ToString();
        }

        /// <summary>Formats two's-complement signed decimal representation. C++: <c>format_signed</c> (basisu_astc_helpers.h).</summary>
        public string FormatSigned()
        {
            if (IsSigned)
                return "-" + (-this).FormatUnsigned();
            return FormatUnsigned();
        }

        /// <inheritdoc />
        public override string ToString() => FormatUnsigned();

        // ---------------------------------------------------------------------
        // Operators (all wrap modulo 2^128 inside explicit unchecked blocks)

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static Uint128 operator <<(Uint128 v, int shift) => v.Shl(shift);

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static Uint128 operator >>(Uint128 v, int shift) => v.Shr(shift);

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static Uint128 operator |(Uint128 a, Uint128 b) => new Uint128(a.Lo | b.Lo, a.Hi | b.Hi);

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static Uint128 operator &(Uint128 a, Uint128 b) => new Uint128(a.Lo & b.Lo, a.Hi & b.Hi);

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static Uint128 operator ^(Uint128 a, Uint128 b) => new Uint128(a.Lo ^ b.Lo, a.Hi ^ b.Hi);

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static Uint128 operator ~(Uint128 v) => new Uint128(~v.Lo, ~v.Hi);

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static Uint128 operator -(Uint128 v)
        {
            unchecked
            {
                ulong lo = ~v.Lo + 1ul;
                ulong hi = ~v.Hi + (lo == 0ul ? 1ul : 0ul);
                return new Uint128(lo, hi);
            }
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static Uint128 operator ++(Uint128 v)
        {
            unchecked
            {
                ulong lo = v.Lo + 1ul;
                ulong hi = v.Hi + (lo == 0ul ? 1ul : 0ul);
                return new Uint128(lo, hi);
            }
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static Uint128 operator --(Uint128 v)
        {
            unchecked
            {
                ulong lo = v.Lo - 1ul;
                ulong hi = v.Hi - (lo > v.Lo ? 1ul : 0ul);
                return new Uint128(lo, hi);
            }
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static Uint128 operator +(Uint128 a, Uint128 b)
        {
            unchecked
            {
                ulong lo = a.Lo + b.Lo;
                ulong hi = a.Hi + b.Hi + (lo < a.Lo ? 1ul : 0ul);
                return new Uint128(lo, hi);
            }
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static Uint128 operator -(Uint128 a, Uint128 b)
        {
            unchecked
            {
                ulong lo = a.Lo - b.Lo;
                ulong hi = a.Hi - b.Hi - (lo > a.Lo ? 1ul : 0ul);
                return new Uint128(lo, hi);
            }
        }

        /// <summary>Wrapping 128-bit multiplication (exact mod 2^128 via 32-bit partial products).</summary>
        public static Uint128 operator *(Uint128 a, Uint128 b)
        {
            unchecked
            {
                ulong a0 = a.Lo & 0xFFFFFFFFul;
                ulong a1 = a.Lo >> 32;
                ulong b0 = b.Lo & 0xFFFFFFFFul;
                ulong b1 = b.Lo >> 32;

                ulong p00 = a0 * b0;
                ulong p01 = a0 * b1;
                ulong p10 = a1 * b0;
                ulong p11 = a1 * b1;

                ulong mid = (p00 >> 32) + (p01 & 0xFFFFFFFFul) + (p10 & 0xFFFFFFFFul);
                ulong lo = (p00 & 0xFFFFFFFFul) | (mid << 32);
                ulong hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32) + (a.Lo * b.Hi) + (a.Hi * b.Lo);
                return new Uint128(lo, hi);
            }
        }

        public static Uint128 operator /(Uint128 a, Uint128 b) => Divide(a, b).Quot;

        public static Uint128 operator %(Uint128 a, Uint128 b) => Divide(a, b).Rem;

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool operator ==(Uint128 a, Uint128 b) => a.Lo == b.Lo && a.Hi == b.Hi;

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool operator !=(Uint128 a, Uint128 b) => a.Lo != b.Lo || a.Hi != b.Hi;

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool operator <(Uint128 a, Uint128 b) => a.Hi < b.Hi || (a.Hi == b.Hi && a.Lo < b.Lo);

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool operator >(Uint128 a, Uint128 b) => b < a;

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool operator <=(Uint128 a, Uint128 b) => !(b < a);

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool operator >=(Uint128 a, Uint128 b) => !(a < b);

        /// <inheritdoc />
        public bool Equals(Uint128 other) => Lo == other.Lo && Hi == other.Hi;

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is Uint128 other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode() => HashCode.Combine(Lo, Hi);

        /// <inheritdoc />
        public int CompareTo(Uint128 other)
        {
            int c = Hi.CompareTo(other.Hi);
            return c != 0 ? c : Lo.CompareTo(other.Lo);
        }
    }
}
