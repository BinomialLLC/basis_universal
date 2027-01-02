// Bc7Types.cs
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

// C++: transcoder/basisu_transcoder_internal.h (cPackBC7Flag*, color_rgba, bc7_block)
//      & transcoder/basisu_rt_encode.inl (bc7f_flags_valid, rt_encode_params)
// Rust: rust/bc7f/src/lib.rs & rust/bc7f/src/bc7f/mod.rs

using System;
using System.Buffers.Binary;
using System.Runtime.CompilerServices;
using BasisUniversal.AstcHelpers;

namespace BasisUniversal.Bc7f
{
    /// <summary>
    /// An 8-bit RGBA color, <c>(R, G, B, A)</c>.
    /// C++: <c>basist::color_rgba</c> / <c>color32</c> | Rust: <c>tables::ColorRgba</c> (<c>[u8; 4]</c>)
    /// </summary>
    public readonly struct ColorRgba : IEquatable<ColorRgba>
    {
        /// <summary>Red channel (index 0).</summary>
        public readonly byte R;
        /// <summary>Green channel (index 1).</summary>
        public readonly byte G;
        /// <summary>Blue channel (index 2).</summary>
        public readonly byte B;
        /// <summary>Alpha channel (index 3).</summary>
        public readonly byte A;

        /// <summary>Creates an RGBA8 color.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public ColorRgba(byte r, byte g, byte b, byte a)
        {
            R = r;
            G = g;
            B = b;
            A = a;
        }

        /// <summary>Gets channel <paramref name="ch"/> (0 = R, 1 = G, 2 = B, 3 = A).</summary>
        public byte this[int ch]
        {
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            get => ch switch
            {
                0 => R,
                1 => G,
                2 => B,
                3 => A,
                _ => throw new ArgumentOutOfRangeException(nameof(ch)),
            };
        }

        /// <summary>Reads 4 RGBA bytes from <paramref name="bytes"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static ColorRgba FromBytes(ReadOnlySpan<byte> bytes)
        {
            if (bytes.Length < 4)
                throw new ArgumentException("Source span must have length >= 4.", nameof(bytes));
            return new ColorRgba(bytes[0], bytes[1], bytes[2], bytes[3]);
        }

        /// <summary>Writes the 4 RGBA bytes into <paramref name="dst"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public void CopyTo(Span<byte> dst)
        {
            if (dst.Length < 4)
                throw new ArgumentException("Destination span must have length >= 4.", nameof(dst));
            dst[0] = R;
            dst[1] = G;
            dst[2] = B;
            dst[3] = A;
        }

        /// <summary>Returns a copy of this color with channel <paramref name="ch"/> replaced by <paramref name="value"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public ColorRgba WithChannel(int ch, byte value)
        {
            return ch switch
            {
                0 => new ColorRgba(value, G, B, A),
                1 => new ColorRgba(R, value, B, A),
                2 => new ColorRgba(R, G, value, A),
                3 => new ColorRgba(R, G, B, value),
                _ => throw new ArgumentOutOfRangeException(nameof(ch)),
            };
        }

        /// <summary>Returns a copy of this color with channels <paramref name="ch0"/> and <paramref name="ch1"/> swapped.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public ColorRgba SwapChannels(int ch0, int ch1)
        {
            if (ch0 == ch1)
                return this;
            byte v0 = this[ch0];
            byte v1 = this[ch1];
            return WithChannel(ch0, v1).WithChannel(ch1, v0);
        }

        /// <summary>Returns a copy of this color with Alpha replaced by <paramref name="a"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public ColorRgba WithAlpha(byte a) => new ColorRgba(R, G, B, a);

        /// <inheritdoc />
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public bool Equals(ColorRgba other) => R == other.R && G == other.G && B == other.B && A == other.A;

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is ColorRgba other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode() => HashCode.Combine(R, G, B, A);

        /// <inheritdoc />
        public override string ToString() => FormattableString.Invariant($"({R}, {G}, {B}, {A})");

        public static bool operator ==(ColorRgba a, ColorRgba b) => a.Equals(b);
        public static bool operator !=(ColorRgba a, ColorRgba b) => !a.Equals(b);
    }

    /// <summary>
    /// A 16-byte physical BC7 block stored as two little-endian 64-bit halves (<see cref="Lo"/>, <see cref="Hi"/>)
    /// for zero-GC, zero-<c>unsafe</c> value semantics. Bit <c>k</c> is bit <c>k &amp; 7</c> of byte <c>k &gt;&gt; 3</c>.
    /// C++: <c>basist::bc7_block</c> / <c>bc7u::phys_bc7_block</c> | Rust: <c>tables::Bc7Block</c> (<c>[u8; 16]</c>)
    /// </summary>
    public struct Bc7Block : IEquatable<Bc7Block>
    {
        /// <summary>Low 8 bytes (bytes 0..7 in little-endian layout).</summary>
        public ulong Lo;
        /// <summary>High 8 bytes (bytes 8..15 in little-endian layout).</summary>
        public ulong Hi;

        /// <summary>Creates a block from its two little-endian 64-bit halves.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public Bc7Block(ulong lo, ulong hi)
        {
            Lo = lo;
            Hi = hi;
        }

        /// <summary>Reads 16 bytes in little-endian order into a <see cref="Bc7Block"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static Bc7Block FromBytes(ReadOnlySpan<byte> bytes)
        {
            if (bytes.Length < 16)
                throw new ArgumentException("Source span must have length >= 16.", nameof(bytes));
            return new Bc7Block(
                BinaryPrimitives.ReadUInt64LittleEndian(bytes),
                BinaryPrimitives.ReadUInt64LittleEndian(bytes.Slice(8)));
        }

        /// <summary>Constructs a <see cref="Bc7Block"/> from a <see cref="Uint128"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static Bc7Block FromUint128(Uint128 bits) => new Bc7Block(bits.Lo, bits.Hi);

        /// <summary>Views this block as a <see cref="Uint128"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly Uint128 ToUint128() => new Uint128(Lo, Hi);

        /// <summary>Writes the 16 block bytes in little-endian order into <paramref name="dst"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly void CopyTo(Span<byte> dst)
        {
            if (dst.Length < 16)
                throw new ArgumentException("Destination span must have length >= 16.", nameof(dst));
            BinaryPrimitives.WriteUInt64LittleEndian(dst, Lo);
            BinaryPrimitives.WriteUInt64LittleEndian(dst.Slice(8), Hi);
        }

        /// <summary>Returns a newly allocated 16-byte array copy of this block.</summary>
        public readonly byte[] ToArray()
        {
            byte[] dst = new byte[16];
            CopyTo(dst);
            return dst;
        }

        /// <summary>Clears all 16 bytes to zero.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public void Clear()
        {
            Lo = 0ul;
            Hi = 0ul;
        }

        /// <summary>Gets or sets byte <paramref name="index"/> (0..15) of the physical block.</summary>
        public byte this[int index]
        {
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            readonly get
            {
                if (index < 0 || index >= 16)
                    throw new ArgumentOutOfRangeException(nameof(index));
                unchecked
                {
                    return index < 8
                        ? (byte)(Lo >> (index * 8))
                        : (byte)(Hi >> ((index - 8) * 8));
                }
            }
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            set
            {
                if (index < 0 || index >= 16)
                    throw new ArgumentOutOfRangeException(nameof(index));
                unchecked
                {
                    if (index < 8)
                    {
                        int shift = index * 8;
                        Lo = (Lo & ~(0xFFul << shift)) | ((ulong)value << shift);
                    }
                    else
                    {
                        int shift = (index - 8) * 8;
                        Hi = (Hi & ~(0xFFul << shift)) | ((ulong)value << shift);
                    }
                }
            }
        }

        /// <inheritdoc />
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly bool Equals(Bc7Block other) => Lo == other.Lo && Hi == other.Hi;

        /// <inheritdoc />
        public readonly override bool Equals(object? obj) => obj is Bc7Block other && Equals(other);

        /// <inheritdoc />
        public readonly override int GetHashCode() => HashCode.Combine(Lo, Hi);

        public static bool operator ==(Bc7Block a, Bc7Block b) => a.Lo == b.Lo && a.Hi == b.Hi;
        public static bool operator !=(Bc7Block a, Bc7Block b) => a.Lo != b.Lo || a.Hi != b.Hi;
    }

    /// <summary>
    /// Low-level BC7 encoder configuration flags and validation helpers.
    /// C++: <c>bc7f::cPackBC7Flag*</c> (<c>basisu_transcoder_internal.h</c>)
    /// &amp; <c>bc7f_flags_valid()</c> (<c>basisu_rt_encode.inl</c>) | Rust: <c>bc7f/mod.rs</c>
    /// </summary>
    public static class Bc7Flags
    {
        /// <summary>C++ <c>cPackBC7FlagUse2SubsetsRGB</c>: use mode 1/3 for RGB blocks.</summary>
        public const uint C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB = 1u;
        /// <summary>C++ <c>cPackBC7FlagUse2SubsetsRGBA</c>: use mode 7 for RGBA blocks.</summary>
        public const uint C_PACK_BC7_FLAG_USE_2_SUBSETS_RGBA = 2u;
        /// <summary>C++ <c>cPackBC7FlagUse3SubsetsRGB</c>: also use mode 0/2 (needs <see cref="C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB"/>).</summary>
        public const uint C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB = 4u;
        /// <summary>C++ <c>cPackBC7FlagUseDualPlaneRGB</c>: mode 4/5 for RGB blocks.</summary>
        public const uint C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGB = 8u;
        /// <summary>C++ <c>cPackBC7FlagUseDualPlaneRGBA</c>: mode 4/5 for RGBA blocks.</summary>
        public const uint C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGBA = 16u;
        /// <summary>C++ <c>cPackBC7FlagPBitOpt</c>: p-bit optimization on some modes.</summary>
        public const uint C_PACK_BC7_FLAG_PBIT_OPT = 32u;
        /// <summary>
        /// C++ <c>cPackBC7FlagPBitOptMode6</c>: p-bit optimization on mode 6
        /// (opaque alpha may decode as 254, see <see cref="C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA"/>).
        /// </summary>
        public const uint C_PACK_BC7_FLAG_PBIT_OPT_MODE6 = 64u;
        /// <summary>C++ <c>cPackBC7FlagUseTrivialMode6</c>: trivial mode 6 encoder on very low variance blocks.</summary>
        public const uint C_PACK_BC7_FLAG_USE_TRIVIAL_MODE6 = 128u;
        /// <summary>C++ <c>cPackBC7FlagPartiallyAnalyticalRGB</c>.</summary>
        public const uint C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB = 256u;
        /// <summary>C++ <c>cPackBC7FlagPartiallyAnalyticalRGBA</c>.</summary>
        public const uint C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA = 512u;
        /// <summary>C++ <c>cPackBC7FlagNonAnalyticalRGB</c> (needs <see cref="C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB"/>).</summary>
        public const uint C_PACK_BC7_FLAG_NON_ANALYTICAL_RGB = 1024u;
        /// <summary>C++ <c>cPackBC7FlagNonAnalyticalRGBA</c> (needs <see cref="C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA"/>).</summary>
        public const uint C_PACK_BC7_FLAG_NON_ANALYTICAL_RGBA = 2048u;
        /// <summary>C++ <c>cPackBC7FlagASTCCompatible</c>: only 2/3-subset patterns in common with ASTC LDR 4x4.</summary>
        public const uint C_PACK_BC7_FLAG_ASTC_COMPATIBLE = 4096u;
        /// <summary>C++ <c>cPackBC7FlagDisableRGBDualPlane</c>: no RGB dual plane channels (A is OK).</summary>
        public const uint C_PACK_BC7_FLAG_DISABLE_RGB_DUAL_PLANE = 8192u;
        /// <summary>C++ <c>cPackBC7FlagExactOpaqueAlpha</c>: every opaque input block decodes with alpha 255 exactly (basisu_transcoder_internal.h).</summary>
        public const uint C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA = 16384u;

        /// <summary>C++ <c>cPackBC7FlagDefaultFastest</c>.</summary>
        public const uint C_PACK_BC7_FLAG_DEFAULT_FASTEST = C_PACK_BC7_FLAG_USE_TRIVIAL_MODE6;

        /// <summary>C++ <c>cPackBC7FlagDefaultFaster</c>.</summary>
        public const uint C_PACK_BC7_FLAG_DEFAULT_FASTER =
            C_PACK_BC7_FLAG_PBIT_OPT | C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGBA | C_PACK_BC7_FLAG_USE_TRIVIAL_MODE6;

        /// <summary>C++ <c>cPackBC7FlagDefaultFast</c>.</summary>
        public const uint C_PACK_BC7_FLAG_DEFAULT_FAST =
            C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB
            | C_PACK_BC7_FLAG_USE_2_SUBSETS_RGBA
            | C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGBA
            | C_PACK_BC7_FLAG_PBIT_OPT
            | C_PACK_BC7_FLAG_USE_TRIVIAL_MODE6;

        /// <summary>C++ <c>cPackBC7FlagDefault</c> (the transcoder's default BC7 flags).</summary>
        public const uint C_PACK_BC7_FLAG_DEFAULT =
            (C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB | C_PACK_BC7_FLAG_USE_2_SUBSETS_RGBA | C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB)
            | (C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGB | C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGBA)
            | (C_PACK_BC7_FLAG_PBIT_OPT | C_PACK_BC7_FLAG_PBIT_OPT_MODE6)
            | C_PACK_BC7_FLAG_USE_TRIVIAL_MODE6;

        /// <summary>C++ <c>cPackBC7FlagDefaultPartiallyAnalytical</c> (the transcoder's <c>cDecodeFlagsHighQuality</c> BC7 flags).</summary>
        public const uint C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL =
            C_PACK_BC7_FLAG_DEFAULT
            | (C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB | C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA);

        /// <summary>C++ <c>cPackBC7FlagDefaultNonAnalytical</c>.</summary>
        public const uint C_PACK_BC7_FLAG_DEFAULT_NON_ANALYTICAL =
            (C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL
            | (C_PACK_BC7_FLAG_NON_ANALYTICAL_RGB | C_PACK_BC7_FLAG_NON_ANALYTICAL_RGBA))
            & ~C_PACK_BC7_FLAG_USE_TRIVIAL_MODE6;

        /// <summary>
        /// Maps the two high-level real-time encoder options (<paramref name="highQuality"/>,
        /// <paramref name="exactOpaqueAlpha"/>) to the <c>bc7f</c> flag bitmask.
        /// C++: <c>basist::rt_encode_params</c> (<c>basisu_rt_encode.inl</c>) | Rust: <c>bc7f::rt_encode_bc7f_flags</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint RtEncodeBc7fFlags(bool highQuality, bool exactOpaqueAlpha)
        {
            return (highQuality ? C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL : C_PACK_BC7_FLAG_DEFAULT)
                | (exactOpaqueAlpha ? C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA : 0u);
        }

        /// <summary>
        /// Validates a <c>bc7f</c> flag bitmask: only known <c>C_PACK_BC7_FLAG_*</c> bits,
        /// <see cref="C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB"/> requires <see cref="C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB"/>,
        /// and <c>NON_ANALYTICAL_RGB(A)</c> requires <c>PARTIALLY_ANALYTICAL_RGB(A)</c>.
        /// C++: <c>bc7f_flags_valid()</c> (<c>basisu_rt_encode.inl</c>) | Rust: <c>bc7f::bc7f_flags_valid</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool Bc7fFlagsValid(uint flags)
        {
            unchecked
            {
                if ((flags & ~((C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA << 1) - 1u)) != 0u)
                    return false;
            }
            if ((flags & C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB) != 0u && (flags & C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB) == 0u)
                return false;
            if ((flags & C_PACK_BC7_FLAG_NON_ANALYTICAL_RGB) != 0u && (flags & C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB) == 0u)
                return false;
            if ((flags & C_PACK_BC7_FLAG_NON_ANALYTICAL_RGBA) != 0u && (flags & C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA) == 0u)
                return false;
            return true;
        }
    }
}
