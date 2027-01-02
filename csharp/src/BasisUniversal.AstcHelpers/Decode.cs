// Decode.cs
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

// C++: transcoder/basisu_astc_helpers.h (decode_block, weight_interpolate, channel_interpolate, float/half/qlog16/RGB9E5, write_error_block)
// Rust: rust/xuastc-dec/src/astc_helpers/decode.rs

using System;
using System.Diagnostics;
using System.Runtime.CompilerServices;

namespace BasisUniversal.AstcHelpers
{
    /// <summary>
    /// Pixel format discriminator of <see cref="PixelsMut"/>.
    /// </summary>
    public enum PixelFormatKind
    {
        /// <summary>SRGB8 / LDR8: 4 bytes RGBA per texel.</summary>
        Rgba8 = 0,
        /// <summary>HDR16: 4 IEEE-754 binary16 half floats (<see cref="ushort"/>) RGBA per texel.</summary>
        Half = 1,
        /// <summary>RGB9E5: 1 packed <see cref="uint"/> per texel.</summary>
        Rgb9e5 = 2,
    }

    /// <summary>
    /// Zero-GC tagged output span for <see cref="Decode.DecodeBlock(LogAstcBlock, PixelsMut, uint, uint, DecodeMode)"/>:
    /// 4 bytes RGBA per texel for SRGB8 / LDR8, 4 halves RGBA per texel for HDR16, or 1 packed word per texel for RGB9E5.
    /// C++: <c>void* pPixels</c> of <c>astc_helpers::decode_block</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>decode::PixelsMut</c>
    /// </summary>
    public ref struct PixelsMut
    {
        /// <summary>Active output format.</summary>
        public readonly PixelFormatKind Kind;
        /// <summary>RGBA8 output buffer when <see cref="Kind"/> is <see cref="PixelFormatKind.Rgba8"/>.</summary>
        public Span<byte> Rgba8;
        /// <summary>RGBA16F output buffer when <see cref="Kind"/> is <see cref="PixelFormatKind.Half"/>.</summary>
        public Span<ushort> Half;
        /// <summary>RGB9E5 output buffer when <see cref="Kind"/> is <see cref="PixelFormatKind.Rgb9e5"/>.</summary>
        public Span<uint> Rgb9e5;

        private PixelsMut(PixelFormatKind kind, Span<byte> rgba8, Span<ushort> half, Span<uint> rgb9e5)
        {
            Kind = kind;
            Rgba8 = rgba8;
            Half = half;
            Rgb9e5 = rgb9e5;
        }

        /// <summary>Creates an RGBA8 output view (<c>DECODE_MODE_SRGB8</c> / <c>DECODE_MODE_LDR8</c>).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static PixelsMut FromRgba8(Span<byte> pixels) =>
            new PixelsMut(PixelFormatKind.Rgba8, pixels, Span<ushort>.Empty, Span<uint>.Empty);

        /// <summary>Creates an RGBA16F output view (<c>DECODE_MODE_HDR16</c>).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static PixelsMut FromHalf(Span<ushort> pixels) =>
            new PixelsMut(PixelFormatKind.Half, Span<byte>.Empty, pixels, Span<uint>.Empty);

        /// <summary>Creates an RGB9E5 output view (<c>DECODE_MODE_RGB9E5</c>).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static PixelsMut FromRgb9e5(Span<uint> pixels) =>
            new PixelsMut(PixelFormatKind.Rgb9e5, Span<byte>.Empty, Span<ushort>.Empty, pixels);
    }

    /// <summary>
    /// ASTC texel decoder, interpolation helpers, IEEE-754 binary16 / qlog16 / RGB9E5 conversions, and error-colour writers.
    /// All floating-point paths use explicit single-precision (<see cref="float"/>) operations in C++ order.
    /// C++: <c>transcoder/basisu_astc_helpers.h</c> | Rust: <c>astc_helpers/decode.rs</c>
    /// </summary>
    public static class Decode
    {
        static Decode() => DetOps.EnsureFpEnvironmentChecked();

        /// <summary>RGB9E5 exponent bits. C++: <c>astc_helpers::RGB9E5_EXPONENT_BITS</c> (<c>basisu_astc_helpers.h</c>).</summary>
        public const int RGB9E5_EXPONENT_BITS = 5;
        /// <summary>RGB9E5 mantissa bits. C++: <c>astc_helpers::RGB9E5_MANTISSA_BITS</c> (<c>basisu_astc_helpers.h</c>).</summary>
        public const int RGB9E5_MANTISSA_BITS = 9;
        /// <summary>RGB9E5 exponent bias. C++: <c>astc_helpers::RGB9E5_EXP_BIAS</c> (<c>basisu_astc_helpers.h</c>).</summary>
        public const int RGB9E5_EXP_BIAS = 15;
        /// <summary>Largest valid biased exponent. C++: <c>astc_helpers::RGB9E5_MAX_VALID_BIASED_EXP</c> (<c>basisu_astc_helpers.h</c>).</summary>
        public const int RGB9E5_MAX_VALID_BIASED_EXP = 31;
        /// <summary>Largest unbiased exponent. C++: <c>astc_helpers::MAX_RGB9E5_EXP</c> (<c>basisu_astc_helpers.h</c>).</summary>
        public const int MAX_RGB9E5_EXP = RGB9E5_MAX_VALID_BIASED_EXP - RGB9E5_EXP_BIAS;
        /// <summary>Mantissa value count (512). C++: <c>astc_helpers::RGB9E5_MANTISSA_VALUES</c> (<c>basisu_astc_helpers.h</c>).</summary>
        public const int RGB9E5_MANTISSA_VALUES = 1 << RGB9E5_MANTISSA_BITS;
        /// <summary>Largest mantissa (511). C++: <c>astc_helpers::MAX_RGB9E5_MANTISSA</c> (<c>basisu_astc_helpers.h</c>).</summary>
        public const int MAX_RGB9E5_MANTISSA = RGB9E5_MANTISSA_VALUES - 1;
        /// <summary><c>(int)((1 / 512.0f) / 32768.0f)</c>, truncates to 0. C++: <c>astc_helpers::EPSILON_RGB9E5</c> (<c>basisu_astc_helpers.h</c>).</summary>
        public const int EPSILON_RGB9E5 = 0;

        /// <summary>RGB9E5 error colour: <c>PackRgb9e5(1.0f, 0.0f, 1.0f)</c> (magenta).</summary>
        public const uint RGB9E5_ERROR_COLOR = 0x84000100u;

        /// <summary>
        /// <c>(l * (64 - w) + h * w + 32) &gt;&gt; 6</c> in wrapping 32-bit unsigned arithmetic.
        /// C++: <c>astc_helpers::weight_interpolate</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>decode::weight_interpolate</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint WeightInterpolate(uint l, uint h, uint w)
        {
            unchecked
            {
                return (l * (64u - w) + h * w + 32u) >> 6;
            }
        }

        /// <summary>
        /// 8-bit endpoint interpolation: expands endpoints to 16 bits as <c>(x &lt;&lt; 8) | 0x80</c> (sRGB) or
        /// <c>(x &lt;&lt; 8) | x</c> (linear), interpolates with <see cref="WeightInterpolate"/>, then shifts right by 8.
        /// C++: <c>astc_helpers::channel_interpolate</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>decode::channel_interpolate</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int ChannelInterpolate(int le, int he, int w, bool astcSrgbDecode)
        {
            unchecked
            {
                int l, h;
                if (astcSrgbDecode)
                {
                    l = (le << 8) | 0x80;
                    h = (he << 8) | 0x80;
                }
                else
                {
                    l = (le << 8) | le;
                    h = (he << 8) | he;
                }
                return (int)(WeightInterpolate((uint)l, (uint)h, (uint)w) >> 8);
            }
        }

        /// <summary>
        /// IEEE-754 binary32 to binary16 conversion matching Intel GPU F32TO16:
        /// NaN -&gt; quiet NaN <c>0x7C01 | sign</c>, overflow -&gt; infinity, half denormals from <c>(1 &lt;&lt; 24) * |val|</c>,
        /// float denormals -&gt; signed zero; <paramref name="towardZero"/> truncates mantissa, else rounds to nearest even.
        /// C++: <c>astc_helpers::float_to_half</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>decode::float_to_half</c>
        /// </summary>
        public static ushort FloatToHalf(float val, bool towardZero)
        {
            uint bits = DetOps.SingleToUInt32Bits(val);
            int fltM = (int)(bits & 0x7FFFFFu);
            int fltE = (int)((bits >> 23) & 0xFFu);
            int s = (int)(bits >> 31);
            int e = 0;
            int m = 0;

            if (fltE == 0xFF)
            {
                // inf / NaN
                e = 31;
                if (fltM != 0)
                    m = 1;
            }
            else if (fltE != 0)
            {
                // not zero or denormal
                int newExp = fltE - 127;
                if (newExp > 15)
                {
                    e = 31;
                }
                else if (newExp < -14)
                {
                    // (1 << 24) * |val| < 1024.0f: exact power-of-two scaling, then 0..=1024
                    float scaled = (float)(16777216.0f * (float)MathF.Abs(val));
                    float rounded = towardZero
                        ? (float)MathF.Truncate(scaled)
                        : (float)MathF.Round(scaled, MidpointRounding.ToEven);
                    m = DetOps.F32ToI32Sat(rounded);
                }
                else
                {
                    e = newExp + 15;
                    // fltM / 8192 is exact; 0..=1024 after rounding
                    float scaled = (float)((float)fltM * (1.0f / 8192.0f));
                    float rounded = towardZero
                        ? (float)MathF.Truncate(scaled)
                        : (float)MathF.Round(scaled, MidpointRounding.ToEven);
                    m = DetOps.F32ToI32Sat(rounded);
                }
            }

            Debug.Assert(m >= 0 && m <= 1024);
            if (m == 1024)
            {
                e += 1;
                m = 0;
            }
            unchecked
            {
                return (ushort)((s << 15) | (e << 10) | m);
            }
        }

        /// <summary>
        /// IEEE-754 binary16 to binary32 via pure bit manipulation (denormals normalized; NaN payloads preserved).
        /// C++: <c>astc_helpers::half_to_float</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>decode::half_to_float</c>
        /// </summary>
        public static float HalfToFloat(ushort hval)
        {
            unchecked
            {
                uint h = hval;
                uint s = (h >> 15) & 1u;
                uint e = (h >> 10) & 0x1Fu;
                uint m = h & 0x3FFu;
                if (e == 0u)
                {
                    if (m == 0u)
                        return DetOps.UInt32BitsToSingle(s << 31);
                    // Denormalized: unsigned exponent wraps below zero and back via modular arithmetic.
                    while ((m & 0x400u) == 0u)
                    {
                        m <<= 1;
                        e -= 1u;
                    }
                    e += 1u;
                    m &= ~0x400u;
                }
                else if (e == 31u)
                {
                    // +-inf (m == 0) or NaN
                    return DetOps.UInt32BitsToSingle((s << 31) | 0x7F800000u | (m << 13));
                }
                e += 127u - 15u;
                m <<= 13;
                return DetOps.UInt32BitsToSingle(m | (e << 23) | (s << 31));
            }
        }

        /// <summary>
        /// Converts a 16-bit logarithmic HDR value (<c>qlog16</c>) to an IEEE-754 binary16 half float.
        /// C++: <c>astc_helpers::qlog16_to_half</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>decode::qlog16_to_half</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static ushort Qlog16ToHalf(int k)
        {
            unchecked
            {
                int e = (k & 0xF800) >> 11;
                int m = k & 0x7FF;
                int mt;
                if (m < 512)
                    mt = 3 * m;
                else if (m >= 1536)
                    mt = 5 * m - 2048;
                else
                    mt = 4 * m - 512;
                return (ushort)((e << 10) + (mt >> 3));
            }
        }

        /// <summary>Exact <c>2^n</c> as <see cref="float"/> for <c>-126 &lt;= n &lt;= 127</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static float Pow2(int n)
        {
            Debug.Assert(n >= -126 && n <= 127);
            int clamped = Endpoints.Clamp(n, -126, 127);
            return DetOps.UInt32BitsToSingle((uint)(clamped + 127) << 23);
        }

        /// <summary>
        /// Unpacks an RGB9E5 word into three floats: each 9-bit mantissa times <c>2^(exponent - 24)</c>.
        /// C++: <c>astc_helpers::unpack_rgb9e5</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>decode::unpack_rgb9e5</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static (float R, float G, float B) UnpackRgb9e5(uint packed)
        {
            int x = (int)(packed & 511u);
            int y = (int)((packed >> 9) & 511u);
            int z = (int)((packed >> 18) & 511u);
            int w = (int)((packed >> 27) & 31u);
            float scale = Pow2(w - RGB9E5_EXP_BIAS - RGB9E5_MANTISSA_BITS);
            return ((float)((float)x * scale), (float)((float)y * scale), (float)((float)z * scale));
        }

        /// <summary>
        /// Unbiased IEEE-754 binary32 exponent field: <c>((bits &gt;&gt; 23) &amp; 0xFF) - 127</c>.
        /// C++: <c>astc_helpers::floor_log2</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>decode::floor_log2</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int FloorLog2(float x) => (int)((DetOps.SingleToUInt32Bits(x) >> 23) & 0xFFu) - 127;

        /// <summary>
        /// <c>a &gt; b ? a : b</c>.
        /// C++: <c>astc_helpers::maximumi</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>decode::maximumi</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int MaximumI(int a, int b) => a > b ? a : b;

        /// <summary>
        /// <c>a &gt; b ? a : b</c> (returns <paramref name="b"/> if either operand is NaN, matching C++/Rust).
        /// C++: <c>astc_helpers::maximumf</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>decode::maximumf</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static float MaximumF(float a, float b) => DetOps.MaximumF(a, b);

        /// <summary>
        /// Packs three floats into RGB9E5 (clamped to 0..=65408; NaN packed as 0.0f).
        /// C++: <c>astc_helpers::pack_rgb9e5</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>decode::pack_rgb9e5</c>
        /// </summary>
        public static uint PackRgb9e5(float r, float g, float b)
        {
            float max = (float)AstcConstants.MAX_RGB9E5; // 65408.0f, exact
            r = DetOps.ClampF(float.IsNaN(r) ? 0.0f : r, 0.0f, max);
            g = DetOps.ClampF(float.IsNaN(g) ? 0.0f : g, 0.0f, max);
            b = DetOps.ClampF(float.IsNaN(b) ? 0.0f : b, 0.0f, max);

            float maxrgb = DetOps.MaximumF(DetOps.MaximumF(r, g), b);
            int expShared = MaximumI(-RGB9E5_EXP_BIAS - 1, FloorLog2(maxrgb)) + 1 + RGB9E5_EXP_BIAS;
            Debug.Assert(expShared >= 0 && expShared <= RGB9E5_MAX_VALID_BIASED_EXP);

            float denom = Pow2(expShared - RGB9E5_EXP_BIAS - RGB9E5_MANTISSA_BITS);
            int maxm = DetOps.F32ToI32Sat((float)MathF.Floor((float)(((float)(maxrgb / denom)) + 0.5f)));
            if (maxm == MAX_RGB9E5_MANTISSA + 1)
            {
                denom = (float)(denom * 2.0f);
                expShared += 1;
                Debug.Assert(expShared <= RGB9E5_MAX_VALID_BIASED_EXP);
            }
            else
            {
                Debug.Assert(maxm <= MAX_RGB9E5_MANTISSA);
            }

            uint rm = (uint)DetOps.F32ToI32Sat((float)MathF.Floor((float)(((float)(r / denom)) + 0.5f)));
            uint gm = (uint)DetOps.F32ToI32Sat((float)MathF.Floor((float)(((float)(g / denom)) + 0.5f)));
            uint bm = (uint)DetOps.F32ToI32Sat((float)MathF.Floor((float)(((float)(b / denom)) + 0.5f)));
            unchecked
            {
                return rm | (gm << 9) | (bm << 18) | ((uint)expShared << 27);
            }
        }

        /// <summary>
        /// Leading zeros of the low 17 bits of <paramref name="x"/> (returns 17 for 0).
        /// C++: <c>astc_helpers::clz17</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>decode::clz17</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int Clz17(uint x)
        {
            uint v = x & 0x1FFFFu;
            return v == 0u ? 17 : DetOps.Clz32(v) - 15;
        }

        /// <summary>
        /// Packs three UNORM16 interpolation results (0..=0xFFFF) into RGB9E5 per ASTC LDR -&gt; RGB9E5 decode
        /// (truncating; 0xFFFF becomes 1.0 exactly).
        /// C++: <c>astc_helpers::pack_rgb9e5_ldr_astc</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>decode::pack_rgb9e5_ldr_astc</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint PackRgb9e5LdrAstc(int cr, int cg, int cb)
        {
            unchecked
            {
                int lz = Clz17((uint)(cr | cg | cb | 1));
                if (cr == 65535) { cr = 65536; lz = 0; }
                if (cg == 65535) { cg = 65536; lz = 0; }
                if (cb == 65535) { cb = 65536; lz = 0; }
                int r = ((cr << lz) >> 8) & 0x1FF;
                int g = ((cg << lz) >> 8) & 0x1FF;
                int b = ((cb << lz) >> 8) & 0x1FF;
                uint exponent = 16u - (uint)lz;
                return (exponent << 27) | ((uint)b << 18) | ((uint)g << 9) | (uint)r;
            }
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static int HdrAstcFix(int c) => c > 0x7C00 ? 0 : (c == 0x7C00 ? 0x7BFF : c);

        /// <summary>
        /// Packs three half-float bit patterns into RGB9E5 per ASTC HDR decode (truncating; negative/NaN &gt; 0x7C00 -&gt; 0, Inf -&gt; 0x7BFF).
        /// C++: <c>astc_helpers::pack_rgb9e5_hdr_astc</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>decode::pack_rgb9e5_hdr_astc</c>
        /// </summary>
        public static uint PackRgb9e5HdrAstc(int cr, int cg, int cb)
        {
            unchecked
            {
                cr = HdrAstcFix(cr);
                cg = HdrAstcFix(cg);
                cb = HdrAstcFix(cb);

                int re = (cr >> 10) & 0x1F;
                int ge = (cg >> 10) & 0x1F;
                int be = (cb >> 10) & 0x1F;
                int rex = re == 0 ? 1 : re;
                int gex = ge == 0 ? 1 : ge;
                int bex = be == 0 ? 1 : be;
                int xm = ((cr | cg | cb) & 0x200) >> 9;
                int xe = re | ge | be;

                int expo, rshift, gshift, bshift;
                if (xe == 0)
                {
                    expo = xm; rshift = xm; gshift = xm; bshift = xm;
                }
                else if (re >= ge && re >= be)
                {
                    expo = rex + 1; rshift = 2; gshift = rex - gex + 2; bshift = rex - bex + 2;
                }
                else if (ge >= be)
                {
                    expo = gex + 1; rshift = gex - rex + 2; gshift = 2; bshift = gex - bex + 2;
                }
                else
                {
                    expo = bex + 1; rshift = bex - rex + 2; gshift = bex - gex + 2; bshift = 2;
                }

                uint rm = DetOps.Shr32((uint)((cr & 0x3FF) | (re == 0 ? 0 : 0x400)), rshift) & 0x1FFu;
                uint gm = DetOps.Shr32((uint)((cg & 0x3FF) | (ge == 0 ? 0 : 0x400)), gshift) & 0x1FFu;
                uint bm = DetOps.Shr32((uint)((cb & 0x3FF) | (be == 0 ? 0 : 0x400)), bshift) & 0x1FFu;
                return ((uint)expo << 27) | (bm << 18) | (gm << 9) | rm;
            }
        }

        /// <summary>
        /// UNORM16 -&gt; binary16 half float per ASTC LDR endpoint / LDR void-extent decode:
        /// 0xFFFF -&gt; 1.0 (0x3C00), else <c>FloatToHalf(k / 65536.0f, towardZero: true)</c>.
        /// Rust: <c>decode::unorm16_to_half</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static ushort Unorm16ToHalf(uint k) =>
            k == 0xFFFFu ? (ushort)0x3C00 : FloatToHalf((float)((float)k * (1.0f / 65536.0f)), true);

        /// <summary>
        /// Writes the block error colour into the first <paramref name="numBlkPixels"/> texels of <paramref name="pixels"/>:
        /// HDR16 -&gt; 0xFFFF (NaN), RGB9E5 -&gt; <see cref="RGB9E5_ERROR_COLOR"/>, RGBA8 -&gt; FF 00 FF FF.
        /// C++: <c>astc_helpers::write_error_block</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>decode::write_error_block</c>
        /// </summary>
        public static void WriteErrorBlock(PixelsMut pixels, uint numBlkPixels)
        {
            switch (pixels.Kind)
            {
                case PixelFormatKind.Half:
                    WriteErrorBlock(pixels.Half, numBlkPixels);
                    break;
                case PixelFormatKind.Rgb9e5:
                    WriteErrorBlock(pixels.Rgb9e5, numBlkPixels);
                    break;
                case PixelFormatKind.Rgba8:
                    WriteErrorBlock(pixels.Rgba8, numBlkPixels);
                    break;
            }
        }

        /// <summary>Writes the RGBA8 error colour (FF 00 FF FF) into up to <paramref name="numBlkPixels"/> texels.</summary>
        public static void WriteErrorBlock(Span<byte> pixelsRgba8, uint numBlkPixels)
        {
            int maxTexels = (int)Math.Min((ulong)numBlkPixels, (ulong)(pixelsRgba8.Length / 4));
            for (int i = 0; i < maxTexels; i++)
            {
                int o = i * 4;
                pixelsRgba8[o] = 0xFF;
                pixelsRgba8[o + 1] = 0x00;
                pixelsRgba8[o + 2] = 0xFF;
                pixelsRgba8[o + 3] = 0xFF;
            }
        }

        /// <summary>Writes the HDR16 error colour (0xFFFF NaN in all 4 channels) into up to <paramref name="numBlkPixels"/> texels.</summary>
        public static void WriteErrorBlock(Span<ushort> pixelsHalf, uint numBlkPixels)
        {
            int count = (int)Math.Min((ulong)numBlkPixels * 4ul, (ulong)pixelsHalf.Length);
            pixelsHalf.Slice(0, count).Fill(0xFFFF);
        }

        /// <summary>Writes the RGB9E5 error colour (<see cref="RGB9E5_ERROR_COLOR"/>) into up to <paramref name="numBlkPixels"/> texels.</summary>
        public static void WriteErrorBlock(Span<uint> pixelsRgb9e5, uint numBlkPixels)
        {
            int count = (int)Math.Min((ulong)numBlkPixels, (ulong)pixelsRgb9e5.Length);
            pixelsRgb9e5.Slice(0, count).Fill(RGB9E5_ERROR_COLOR);
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static ushort HdrTexel(uint le, uint he, uint w)
        {
            unchecked
            {
                ushort o = Qlog16ToHalf((int)WeightInterpolate(le << 4, he << 4, w));
                return BlockMode.IsHalfInfOrNan(o) ? (ushort)0x7BFF : o;
            }
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static AstcError Fail(PixelsMut pixels, uint numBlkPixels, AstcError err)
        {
            WriteErrorBlock(pixels, numBlkPixels);
            return err;
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static bool IsDecodeCallerError(AstcError e) =>
            e == AstcError.InvalidBlockSize
            || e == AstcError.SinglePlaneCcs
            || e == AstcError.ConflictingSolidFlags
            || e == AstcError.InvalidDecodeMode
            || e == AstcError.BufferTooSmall
            || e == AstcError.InvalidWeightCount;

        /// <summary>
        /// Decodes a logical ASTC block into <c>blkWidth x blkHeight</c> texels of <paramref name="pixels"/> in mode <paramref name="decMode"/>.
        /// Implements all D0-D20 validation checks bit-identically to C++ and Rust.
        /// Debug builds assert on caller parameter errors; data-driven callers use <see cref="DecodeBlockQuiet(LogAstcBlock, PixelsMut, uint, uint, DecodeMode)"/>.
        /// C++: <c>astc_helpers::decode_block</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>decode::decode_block</c>
        /// </summary>
        public static AstcError DecodeBlock(
            LogAstcBlock logBlk,
            PixelsMut pixels,
            uint blkWidth,
            uint blkHeight,
            DecodeMode decMode)
        {
            AstcError r = DecodeBlockQuiet(logBlk, pixels, blkWidth, blkHeight, decMode);
            AstcConstants.AssertNoCallerError(r, nameof(DecodeBlock), IsDecodeCallerError);
            return r;
        }

        /// <summary>Typed RGBA8 overload of <see cref="DecodeBlock(LogAstcBlock, PixelsMut, uint, uint, DecodeMode)"/>.</summary>
        public static AstcError DecodeBlock(
            LogAstcBlock logBlk,
            Span<byte> pixelsRgba8,
            uint blkWidth,
            uint blkHeight,
            DecodeMode decMode) =>
            DecodeBlock(logBlk, PixelsMut.FromRgba8(pixelsRgba8), blkWidth, blkHeight, decMode);

        /// <summary>Typed RGBA16F overload of <see cref="DecodeBlock(LogAstcBlock, PixelsMut, uint, uint, DecodeMode)"/>.</summary>
        public static AstcError DecodeBlock(
            LogAstcBlock logBlk,
            Span<ushort> pixelsHalf,
            uint blkWidth,
            uint blkHeight,
            DecodeMode decMode = DecodeMode.DECODE_MODE_HDR16) =>
            DecodeBlock(logBlk, PixelsMut.FromHalf(pixelsHalf), blkWidth, blkHeight, decMode);

        /// <summary>Typed RGB9E5 overload of <see cref="DecodeBlock(LogAstcBlock, PixelsMut, uint, uint, DecodeMode)"/>.</summary>
        public static AstcError DecodeBlock(
            LogAstcBlock logBlk,
            Span<uint> pixelsRgb9e5,
            uint blkWidth,
            uint blkHeight,
            DecodeMode decMode = DecodeMode.DECODE_MODE_RGB9E5) =>
            DecodeBlock(logBlk, PixelsMut.FromRgb9e5(pixelsRgb9e5), blkWidth, blkHeight, decMode);

        /// <summary>Typed RGBA8 overload of <see cref="DecodeBlockQuiet(LogAstcBlock, PixelsMut, uint, uint, DecodeMode)"/>.</summary>
        public static AstcError DecodeBlockQuiet(
            LogAstcBlock logBlk,
            Span<byte> pixelsRgba8,
            uint blkWidth,
            uint blkHeight,
            DecodeMode decMode) =>
            DecodeBlockQuiet(logBlk, PixelsMut.FromRgba8(pixelsRgba8), blkWidth, blkHeight, decMode);

        /// <summary>Typed RGBA16F overload of <see cref="DecodeBlockQuiet(LogAstcBlock, PixelsMut, uint, uint, DecodeMode)"/>.</summary>
        public static AstcError DecodeBlockQuiet(
            LogAstcBlock logBlk,
            Span<ushort> pixelsHalf,
            uint blkWidth,
            uint blkHeight,
            DecodeMode decMode = DecodeMode.DECODE_MODE_HDR16) =>
            DecodeBlockQuiet(logBlk, PixelsMut.FromHalf(pixelsHalf), blkWidth, blkHeight, decMode);

        /// <summary>Typed RGB9E5 overload of <see cref="DecodeBlockQuiet(LogAstcBlock, PixelsMut, uint, uint, DecodeMode)"/>.</summary>
        public static AstcError DecodeBlockQuiet(
            LogAstcBlock logBlk,
            Span<uint> pixelsRgb9e5,
            uint blkWidth,
            uint blkHeight,
            DecodeMode decMode = DecodeMode.DECODE_MODE_RGB9E5) =>
            DecodeBlockQuiet(logBlk, PixelsMut.FromRgb9e5(pixelsRgb9e5), blkWidth, blkHeight, decMode);

        /// <summary>
        /// Non-asserting variant of <see cref="DecodeBlock(LogAstcBlock, PixelsMut, uint, uint, DecodeMode)"/>
        /// (identical results and output, never Debug-asserts on its inputs).
        /// C++: <c>astc_helpers::decode_block</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>decode::decode_block_quiet</c>
        /// </summary>
        public static AstcError DecodeBlockQuiet(
            LogAstcBlock logBlk,
            PixelsMut pixels,
            uint blkWidth,
            uint blkHeight,
            DecodeMode decMode)
        {
            // D0 (basisu_astc_helpers.h, C++ Debug assert)
            if (!BlockMode.IsValidBlockSize(blkWidth, blkHeight))
                return AstcError.InvalidBlockSize;

            // D0b, D0c: contradictory logical-block parameters are caller errors, nothing written.
            if (!logBlk.DualPlane && logBlk.ColorComponentSelector != 0)
                return AstcError.SinglePlaneCcs;
            if (logBlk.SolidColorFlagLdr && logBlk.SolidColorFlagHdr)
                return AstcError.ConflictingSolidFlags;

            uint numBlkPixels = blkWidth * blkHeight;
            int n = (int)numBlkPixels;

            // D20 / Q9: mode and buffer kind must agree; then check buffer length.
            bool lenOk;
            if (pixels.Kind == PixelFormatKind.Rgba8
                && (decMode == DecodeMode.DECODE_MODE_SRGB8 || decMode == DecodeMode.DECODE_MODE_LDR8))
            {
                lenOk = pixels.Rgba8.Length >= n * 4;
            }
            else if (pixels.Kind == PixelFormatKind.Half && decMode == DecodeMode.DECODE_MODE_HDR16)
            {
                lenOk = pixels.Half.Length >= n * 4;
            }
            else if (pixels.Kind == PixelFormatKind.Rgb9e5 && decMode == DecodeMode.DECODE_MODE_RGB9E5)
            {
                lenOk = pixels.Rgb9e5.Length >= n;
            }
            else
            {
                return AstcError.InvalidDecodeMode;
            }

            if (!lenOk)
                return AstcError.BufferTooSmall;

            // D1 (tables not initialized) cannot happen: tables are lazily initialized on demand.

            // D2
            if (logBlk.ErrorFlag)
                return Fail(pixels, numBlkPixels, AstcError.ErrorFlagSet);

            // D3: LDR solid block
            if (logBlk.SolidColorFlagLdr)
            {
                ushort[] sc = logBlk.SolidColor;
                switch (pixels.Kind)
                {
                    case PixelFormatKind.Half:
                    {
                        ushort h0 = Unorm16ToHalf(sc[0]);
                        ushort h1 = Unorm16ToHalf(sc[1]);
                        ushort h2 = Unorm16ToHalf(sc[2]);
                        ushort h3 = Unorm16ToHalf(sc[3]);
                        Span<ushort> p = pixels.Half;
                        for (int i = 0; i < n; i++)
                        {
                            int o = i * 4;
                            p[o] = h0;
                            p[o + 1] = h1;
                            p[o + 2] = h2;
                            p[o + 3] = h3;
                        }
                        break;
                    }
                    case PixelFormatKind.Rgb9e5:
                    {
                        float f0 = sc[0] == 0xFFFF ? 1.0f : (float)((float)sc[0] * (1.0f / 65536.0f));
                        float f1 = sc[1] == 0xFFFF ? 1.0f : (float)((float)sc[1] * (1.0f / 65536.0f));
                        float f2 = sc[2] == 0xFFFF ? 1.0f : (float)((float)sc[2] * (1.0f / 65536.0f));
                        uint packed = PackRgb9e5(f0, f1, f2);
                        pixels.Rgb9e5.Slice(0, n).Fill(packed);
                        break;
                    }
                    case PixelFormatKind.Rgba8:
                    {
                        byte b0 = (byte)(sc[0] >> 8);
                        byte b1 = (byte)(sc[1] >> 8);
                        byte b2 = (byte)(sc[2] >> 8);
                        byte b3 = (byte)(sc[3] >> 8);
                        Span<byte> p = pixels.Rgba8;
                        for (int i = 0; i < n; i++)
                        {
                            int o = i * 4;
                            p[o] = b0;
                            p[o + 1] = b1;
                            p[o + 2] = b2;
                            p[o + 3] = b3;
                        }
                        break;
                    }
                }
                return AstcError.None;
            }

            // D4: HDR solid block
            if (logBlk.SolidColorFlagHdr)
            {
                ushort[] sc = logBlk.SolidColor;
                switch (pixels.Kind)
                {
                    case PixelFormatKind.Half:
                    {
                        ushort h0 = sc[0], h1 = sc[1], h2 = sc[2], h3 = sc[3];
                        Span<ushort> p = pixels.Half;
                        for (int i = 0; i < n; i++)
                        {
                            int o = i * 4;
                            p[o] = h0;
                            p[o + 1] = h1;
                            p[o + 2] = h2;
                            p[o + 3] = h3;
                        }
                        break;
                    }
                    case PixelFormatKind.Rgb9e5:
                    {
                        uint packed = PackRgb9e5(HalfToFloat(sc[0]), HalfToFloat(sc[1]), HalfToFloat(sc[2]));
                        pixels.Rgb9e5.Slice(0, n).Fill(packed);
                        break;
                    }
                    case PixelFormatKind.Rgba8:
                        return Fail(pixels, numBlkPixels, AstcError.HdrInLdrMode);
                }
                return AstcError.None;
            }

            uint gw = logBlk.GridWidth;
            uint gh = logBlk.GridHeight;

            // D5, D6
            if (gw < 2u || gh < 2u)
                return Fail(pixels, numBlkPixels, AstcError.InvalidGrid);
            if (gw > blkWidth || gh > blkHeight)
                return Fail(pixels, numBlkPixels, AstcError.GridExceedsBlock);

            uint er = logBlk.EndpointIseRange;
            uint wr = logBlk.WeightIseRange;

            // D7, D8
            if (er < AstcConstants.FIRST_VALID_ENDPOINT_ISE_RANGE || er > AstcConstants.LAST_VALID_ENDPOINT_ISE_RANGE)
                return Fail(pixels, numBlkPixels, AstcError.InvalidEndpointRange);
            if (wr > AstcConstants.LAST_VALID_WEIGHT_ISE_RANGE)
                return Fail(pixels, numBlkPixels, AstcError.InvalidWeightRange);

            uint numParts = logBlk.NumPartitions;

            // D9, D10
            if (numParts < 1u || numParts > AstcConstants.MAX_PARTITIONS)
                return Fail(pixels, numBlkPixels, AstcError.InvalidPartitionCount);
            if (logBlk.DualPlane && numParts > AstcConstants.MAX_DUAL_PLANE_PARTITIONS)
                return Fail(pixels, numBlkPixels, AstcError.DualPlaneFourPartitions);

            // D11, D12
            uint pid = logBlk.PartitionId;
            if (pid >= AstcConstants.NUM_PARTITION_PATTERNS || (numParts == 1u && pid > 0u))
                return Fail(pixels, numBlkPixels, AstcError.InvalidPartitionId);

            // D13
            if (logBlk.ColorComponentSelector > 3)
                return Fail(pixels, numBlkPixels, AstcError.InvalidCcs);

            uint totalEndpointLevels = AstcConstants.GetIseLevels(er) ?? 0u;
            uint totalWeightLevels = AstcConstants.GetIseLevels(wr) ?? 0u;

            // D14, D15
            Span<bool> isLdrEndpoints = stackalloc bool[(int)AstcConstants.MAX_PARTITIONS];
            uint totalCemVals = 0u;
            for (int i = 0; i < (int)numParts; i++)
            {
                byte cem = logBlk.ColorEndpointModes[i];
                if (cem > 15)
                    return Fail(pixels, numBlkPixels, AstcError.InvalidCem);
                totalCemVals += AstcConstants.GetNumCemValues(cem);
                isLdrEndpoints[i] = Endpoints.IsCemLdr(cem);
            }
            if (totalCemVals > AstcConstants.MAX_ENDPOINT_VALS)
                return Fail(pixels, numBlkPixels, AstcError.TooManyEndpointValues);

            // D16: dequantize endpoints to 0..=255
            DequantTable? endpointTab = AstcTables.G_DEQUANT_TABLES.GetEndpointTab(er);
            if (endpointTab is null)
                return Fail(pixels, numBlkPixels, AstcError.InvalidEndpointRange);
            byte[] endpointDequant = endpointTab._iseToVal;
            Span<byte> dequantizedEndpoints = stackalloc byte[(int)AstcConstants.MAX_ENDPOINT_VALS];
            for (int i = 0; i < (int)totalCemVals; i++)
            {
                byte v = logBlk.Endpoints[i];
                if (v >= totalEndpointLevels || v >= endpointDequant.Length)
                    return Fail(pixels, numBlkPixels, AstcError.ValueOutOfRange);
                dequantizedEndpoints[i] = endpointDequant[v];
            }

            // D18: weight count <= 64
            uint totalWeightVals = (logBlk.DualPlane ? 2u : 1u) * gw * gh;
            if (totalWeightVals > AstcConstants.MAX_GRID_WEIGHTS)
                return Fail(pixels, numBlkPixels, AstcError.InvalidWeightCount);

            // D17: dequantize weights to 0..=64, planes split by i & 1 for dual plane
            DequantTable? weightTab = AstcTables.G_DEQUANT_TABLES.GetWeightTab(wr);
            if (weightTab is null)
                return Fail(pixels, numBlkPixels, AstcError.InvalidWeightRange);
            byte[] weightDequant = weightTab._iseToVal;
            Span<byte> dequantizedWeights0 = stackalloc byte[144];
            Span<byte> dequantizedWeights1 = stackalloc byte[144];
            for (int i = 0; i < (int)totalWeightVals; i++)
            {
                byte v = logBlk.Weights[i];
                if (v >= totalWeightLevels || v >= weightDequant.Length)
                    return Fail(pixels, numBlkPixels, AstcError.ValueOutOfRange);
                byte q = weightDequant[v];
                if (logBlk.DualPlane)
                {
                    if ((i & 1) == 0)
                        dequantizedWeights0[i >> 1] = q;
                    else
                        dequantizedWeights1[i >> 1] = q;
                }
                else
                {
                    dequantizedWeights0[i] = q;
                }
            }

            // Upsample weight grid(s)
            Span<byte> upsampledWeights0 = stackalloc byte[144];
            Span<byte> upsampledWeights1 = stackalloc byte[144];
            if (Weights.UpsampleWeightGridQuiet(blkWidth, blkHeight, gw, gh, dequantizedWeights0, upsampledWeights0) != AstcError.None)
                return Fail(pixels, numBlkPixels, AstcError.InvalidGrid);
            if (logBlk.DualPlane
                && Weights.UpsampleWeightGridQuiet(blkWidth, blkHeight, gw, gh, dequantizedWeights1, upsampledWeights1) != AstcError.None)
            {
                return Fail(pixels, numBlkPixels, AstcError.InvalidGrid);
            }

            // Decode CEMs: endpoints[subset * 8 + c * 2 + 0/1]
            Span<int> endpoints = stackalloc int[4 * 8];
            int endpointValIndex = 0;
            for (int subset = 0; subset < (int)numParts; subset++)
            {
                uint cem = logBlk.ColorEndpointModes[subset];
                if (Endpoints.DecodeEndpointQuiet(cem, endpoints.Slice(subset * 8, 8), dequantizedEndpoints.Slice(endpointValIndex)) != AstcError.None)
                    return Fail(pixels, numBlkPixels, AstcError.InvalidCem);
                endpointValIndex += (int)AstcConstants.GetNumCemValues(cem);
            }

            // Decode texels
            bool smallBlock = numBlkPixels < 31u;
            bool usePrecomputed = numParts == 2u || numParts == 3u;
            uint ccs = logBlk.DualPlane ? (uint)logBlk.ColorComponentSelector : uint.MaxValue;
            bool isSrgb = decMode == DecodeMode.DECODE_MODE_SRGB8;
            bool success = true;

            for (uint y = 0u; y < blkHeight; y++)
            {
                for (uint x = 0u; x < blkWidth; x++)
                {
                    int idx = (int)(x + y * blkWidth);
                    int s;
                    if (numParts == 1u)
                    {
                        s = 0;
                    }
                    else if (usePrecomputed)
                    {
                        s = Partition.GetPrecomputedTexelPartition(blkWidth, blkHeight, pid, x, y, numParts) ?? 0;
                    }
                    else
                    {
                        s = Partition.ComputeTexelPartition(pid, x, y, 0u, (int)numParts, smallBlock);
                    }
                    if (s < 0) s = 0;
                    else if (s > 3) s = 3;

                    bool ldr = isLdrEndpoints[s];
                    int epBase = s * 8;

                    switch (pixels.Kind)
                    {
                        case PixelFormatKind.Rgb9e5:
                        {
                            int comp0, comp1, comp2;
                            {
                                uint w0 = (0u == ccs) ? upsampledWeights1[idx] : upsampledWeights0[idx];
                                uint le0 = (uint)endpoints[epBase];
                                uint he0 = (uint)endpoints[epBase + 1];
                                comp0 = ldr
                                    ? (int)WeightInterpolate((le0 << 8) | le0, (he0 << 8) | he0, w0)
                                    : HdrTexel(le0, he0, w0);

                                uint w1 = (1u == ccs) ? upsampledWeights1[idx] : upsampledWeights0[idx];
                                uint le1 = (uint)endpoints[epBase + 2];
                                uint he1 = (uint)endpoints[epBase + 3];
                                comp1 = ldr
                                    ? (int)WeightInterpolate((le1 << 8) | le1, (he1 << 8) | he1, w1)
                                    : HdrTexel(le1, he1, w1);

                                uint w2 = (2u == ccs) ? upsampledWeights1[idx] : upsampledWeights0[idx];
                                uint le2 = (uint)endpoints[epBase + 4];
                                uint he2 = (uint)endpoints[epBase + 5];
                                comp2 = ldr
                                    ? (int)WeightInterpolate((le2 << 8) | le2, (he2 << 8) | he2, w2)
                                    : HdrTexel(le2, he2, w2);
                            }
                            pixels.Rgb9e5[idx] = ldr
                                ? PackRgb9e5LdrAstc(comp0, comp1, comp2)
                                : PackRgb9e5HdrAstc(comp0, comp1, comp2);
                            break;
                        }

                        case PixelFormatKind.Half:
                        {
                            uint cem = logBlk.ColorEndpointModes[s];
                            int dstBase = idx * 4;
                            for (int c = 0; c < 4; c++)
                            {
                                uint w = ((uint)c == ccs) ? upsampledWeights1[idx] : upsampledWeights0[idx];
                                uint le = (uint)endpoints[epBase + c * 2];
                                uint he = (uint)endpoints[epBase + c * 2 + 1];
                                ushort o = (ldr || (cem == AstcConstants.CEM_HDR_RGB_LDR_ALPHA && c == 3))
                                    ? Unorm16ToHalf(WeightInterpolate((le << 8) | le, (he << 8) | he, w))
                                    : HdrTexel(le, he, w);
                                pixels.Half[dstBase + c] = o;
                            }
                            break;
                        }

                        case PixelFormatKind.Rgba8:
                        {
                            int dstBase = idx * 4;
                            if (!ldr)
                            {
                                // D19: HDR CEM in LDR8/SRGB8 writes magenta for this texel and sets failure flag.
                                pixels.Rgba8[dstBase] = 0xFF;
                                pixels.Rgba8[dstBase + 1] = 0x00;
                                pixels.Rgba8[dstBase + 2] = 0xFF;
                                pixels.Rgba8[dstBase + 3] = 0xFF;
                                success = false;
                                break;
                            }
                            for (int c = 0; c < 4; c++)
                            {
                                uint w = ((uint)c == ccs) ? upsampledWeights1[idx] : upsampledWeights0[idx];
                                uint le = (uint)endpoints[epBase + c * 2];
                                uint he = (uint)endpoints[epBase + c * 2 + 1];
                                if (isSrgb)
                                {
                                    le = (le << 8) | 0x80u;
                                    he = (he << 8) | 0x80u;
                                }
                                else
                                {
                                    le = (le << 8) | le;
                                    he = (he << 8) | he;
                                }
                                pixels.Rgba8[dstBase + c] = (byte)(WeightInterpolate(le, he, w) >> 8);
                            }
                            break;
                        }
                    }
                }
            }

            return success ? AstcError.None : AstcError.HdrInLdrMode;
        }
    }
}
