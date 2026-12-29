// Endpoints.cs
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

// C++: transcoder/basisu_astc_helpers.h (decode_endpoint, CEM predicates, blue contraction, bit transfer, encoder CEM helpers)
// Rust: rust/xuastc-dec/src/astc_helpers/endpoints.rs

using System;
using System.Diagnostics;
using System.Runtime.CompilerServices;

namespace BasisUniversal.AstcHelpers
{
    /// <summary>
    /// Colour endpoint modes (CEMs): predicates, <see cref="DecodeEndpoint"/> for all 16 LDR &amp; HDR CEMs,
    /// blue contraction, signed bit transfer, sign extension, and encoder-side CEM helpers.
    /// C++: <c>transcoder/basisu_astc_helpers.h</c> | Rust: <c>astc_helpers/endpoints.rs</c>
    /// </summary>
    public static class Endpoints
    {
        /// <summary>C++: function-local <c>s_shamts</c> in <c>decode_endpoint</c> CEM 7 (basisu_astc_helpers.h).</summary>
        private static readonly int[] DECODE_ENDPOINT_S_SHAMTS = { 1, 1, 2, 3, 4, 5 };

        /// <summary>C++: function-local <c>s_dbitstab</c> in <c>decode_endpoint</c> CEM 11/14/15 (basisu_astc_helpers.h).</summary>
        private static readonly int[] DECODE_ENDPOINT_S_DBITSTAB = { 7, 6, 7, 6, 5, 6, 5, 6 };

        /// <summary>
        /// True if the CEM is LDR: 0, 1, 4, 5, 6, 8, 9, 10, 12, 13 (every other value, including &gt; 15, is false).
        /// C++: <c>astc_helpers::is_cem_ldr</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>endpoints::is_cem_ldr</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool IsCemLdr(uint mode)
        {
            switch (mode)
            {
                case 0u:
                case 1u:
                case 4u:
                case 5u:
                case 6u:
                case 8u:
                case 9u:
                case 10u:
                case 12u:
                case 13u:
                    return true;
                default:
                    return false;
            }
        }

        /// <summary>
        /// <c>!IsCemLdr(mode)</c>: true for the HDR CEMs 2, 3, 7, 11, 14, 15 and for every value &gt; 15 (matches C++/Rust).
        /// C++: <c>astc_helpers::is_cem_hdr</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>endpoints::is_cem_hdr</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool IsCemHdr(uint mode) => !IsCemLdr(mode);

        /// <summary>
        /// True if the CEM carries alpha endpoints: 4, 5, 10, 12, 13, 14, 15.
        /// C++: <c>astc_helpers::does_cem_have_alpha</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>endpoints::does_cem_have_alpha</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool DoesCemHaveAlpha(uint mode)
        {
            switch (mode)
            {
                case 4u:
                case 5u:
                case 10u:
                case 12u:
                case 13u:
                case 14u:
                case 15u:
                    return true;
                default:
                    return false;
            }
        }

        /// <summary>
        /// True if any partition of <paramref name="logBlk"/> uses an HDR CEM (inspects <c>min(NumPartitions, 4)</c>).
        /// C++: <c>astc_helpers::block_has_any_hdr_cems</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>endpoints::block_has_any_hdr_cems</c>
        /// </summary>
        public static bool BlockHasAnyHdrCems(LogAstcBlock logBlk)
        {
            int n = Math.Min((int)logBlk.NumPartitions, (int)AstcConstants.MAX_PARTITIONS);
            byte[] cems = logBlk.ColorEndpointModes;
            for (int i = 0; i < n; i++)
            {
                if (IsCemHdr(cems[i]))
                    return true;
            }
            return false;
        }

        /// <summary>
        /// True if any partition of <paramref name="logBlk"/> uses an LDR CEM (inspects <c>min(NumPartitions, 4)</c>).
        /// C++: <c>astc_helpers::block_has_any_ldr_cems</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>endpoints::block_has_any_ldr_cems</c>
        /// </summary>
        public static bool BlockHasAnyLdrCems(LogAstcBlock logBlk)
        {
            int n = Math.Min((int)logBlk.NumPartitions, (int)AstcConstants.MAX_PARTITIONS);
            byte[] cems = logBlk.ColorEndpointModes;
            for (int i = 0; i < n; i++)
            {
                if (!IsCemHdr(cems[i]))
                    return true;
            }
            return false;
        }

        /// <summary>
        /// Blue contraction of two channels: <c>r = (r + b) &gt;&gt; 1</c>, <c>g = (g + b) &gt;&gt; 1</c> (wrapping two's-complement add).
        /// C++: <c>astc_helpers::blue_contract(int&amp;, int&amp;, int)</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>endpoints::blue_contract_rg</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void BlueContractRg(ref int r, ref int g, int b)
        {
            unchecked
            {
                r = (r + b) >> 1;
                g = (g + b) >> 1;
            }
        }

        /// <summary>
        /// Blue contraction: returns <c>((r + b) &gt;&gt; 1, (g + b) &gt;&gt; 1, b, a)</c> (wrapping two's-complement add).
        /// C++: <c>astc_helpers::blue_contract</c> (8-arg overload, <c>basisu_astc_helpers.h</c>) | Rust: <c>endpoints::blue_contract</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static (int R, int G, int B, int A) BlueContract(int r, int g, int b, int a)
        {
            unchecked
            {
                return ((r + b) >> 1, (g + b) >> 1, b, a);
            }
        }

        /// <summary>
        /// ASTC <c>bit_transfer_signed</c>: moves bit 7 of <paramref name="a"/> into <paramref name="b"/>
        /// (<c>b = (b &gt;&gt; 1) | (a &amp; 0x80)</c>) and converts <paramref name="a"/> into a signed 6-bit offset (-32..=31).
        /// C++: <c>astc_helpers::bit_transfer_signed</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>endpoints::bit_transfer_signed</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void BitTransferSigned(ref int a, ref int b)
        {
            unchecked
            {
                b >>= 1;
                b |= a & 0x80;
                a >>= 1;
                a &= 0x3F;
                if ((a & 0x20) != 0)
                    a -= 0x40;
            }
        }

        /// <summary>
        /// Clamps <paramref name="a"/> to <c>[l, h]</c> (<c>a &lt; l</c> checked first, matching C++/Rust).
        /// C++: <c>astc_helpers::clamp</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>endpoints::clamp</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int Clamp(int a, int l, int h)
        {
            if (a < l)
                return l;
            if (a > h)
                return h;
            return a;
        }

        /// <summary>
        /// Clamps <paramref name="a"/> to <c>[l, h]</c> using C++ comparisons: a NaN <paramref name="a"/> is returned unchanged.
        /// C++: <c>astc_helpers::clampf</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>endpoints::clampf</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static float ClampF(float a, float l, float h) => DetOps.ClampF(a, l, h);

        /// <summary>
        /// Sign-extends the low <paramref name="numSrcBits"/> bits of <paramref name="src"/> (valid for 2..=31 bits;
        /// Debug-asserts on out-of-range counts and returns <c>null</c> in Release).
        /// C++: <c>astc_helpers::sign_extend</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>endpoints::sign_extend</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int? SignExtend(int src, int numSrcBits)
        {
            Debug.Assert(
                numSrcBits >= 2 && numSrcBits <= 31,
                "SignExtend: caller parameter error: bit count outside 2..=31");
            return SignExtendQuiet(src, numSrcBits);
        }

        /// <summary>
        /// Non-asserting variant of <see cref="SignExtend"/> (returns <c>null</c> if <paramref name="numSrcBits"/> is outside 2..=31).
        /// C++: <c>astc_helpers::sign_extend</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>endpoints::sign_extend_quiet</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int? SignExtendQuiet(int src, int numSrcBits)
        {
            if (numSrcBits < 2 || numSrcBits > 31)
                return null;
            return SignExtendInRange(src, numSrcBits);
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static int SignExtendInRange(int src, int numSrcBits)
        {
            unchecked
            {
                int mask = (1 << numSrcBits) - 1;
                return (src & (1 << (numSrcBits - 1))) != 0 ? (src | ~mask) : (src & mask);
            }
        }

        /// <summary>
        /// Decodes the endpoints of one partition into <paramref name="endpoints8"/> (length &gt;= 8;
        /// <c>endpoints8[c * 2 + 0] = lo</c>, <c>endpoints8[c * 2 + 1] = hi</c> for <c>c = R, G, B, A</c>)
        /// from dequantized endpoint values <paramref name="e"/> (0..=255).
        /// Debug builds assert on caller errors; data-driven callers use <see cref="DecodeEndpointQuiet"/>.
        /// C++: <c>astc_helpers::decode_endpoint</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>endpoints::decode_endpoint</c>
        /// </summary>
        public static AstcError DecodeEndpoint(uint cemIndex, Span<int> endpoints8, ReadOnlySpan<byte> e)
        {
            AstcError r = DecodeEndpointQuiet(cemIndex, endpoints8, e);
            AstcConstants.AssertNoCallerError(r, nameof(DecodeEndpoint), static _ => true);
            return r;
        }

        /// <summary>
        /// Non-asserting variant of <see cref="DecodeEndpoint"/> (identical results, never Debug-asserts on its inputs).
        /// C++: <c>astc_helpers::decode_endpoint</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>endpoints::decode_endpoint_quiet</c>
        /// </summary>
        public static AstcError DecodeEndpointQuiet(uint cemIndex, Span<int> endpoints8, ReadOnlySpan<byte> e)
        {
            if (endpoints8.Length < 8)
                return AstcError.BufferTooSmall;
            if (cemIndex > AstcConstants.CEM_HDR_RGB_HDR_ALPHA)
            {
                // C++ default case (basisu_astc_helpers.h): Debug assert, then all endpoints 0.
                endpoints8.Slice(0, 8).Clear();
                return AstcError.InvalidCem;
            }
            int n = (int)AstcConstants.GetNumCemValues(cemIndex);
            if (e.Length < n)
                return AstcError.BufferTooSmall;

            int v0 = n > 0 ? e[0] : 0;
            int v1 = n > 1 ? e[1] : 0;
            int v2 = n > 2 ? e[2] : 0;
            int v3 = n > 3 ? e[3] : 0;
            int v4 = n > 4 ? e[4] : 0;
            int v5 = n > 5 ? e[5] : 0;
            int v6 = n > 6 ? e[6] : 0;
            int v7 = n > 7 ? e[7] : 0;

            switch (cemIndex)
            {
                // CEM_LDR_LUM_DIRECT
                case 0u:
                    SetEndpoints(endpoints8, v0, v0, v0, 0xFF, v1, v1, v1, 0xFF);
                    break;

                // CEM_LDR_LUM_BASE_PLUS_OFS
                case 1u:
                {
                    int l0 = (v0 >> 2) | (v1 & 0xC0);
                    int l1 = Math.Min(l0 + (v1 & 0x3F), 0xFF);
                    SetEndpoints(endpoints8, l0, l0, l0, 0xFF, l1, l1, l1, 0xFF);
                    break;
                }

                // CEM_HDR_LUM_LARGE_RANGE
                case 2u:
                {
                    int y0, y1;
                    if (v1 >= v0)
                    {
                        y0 = v0 << 4;
                        y1 = v1 << 4;
                    }
                    else
                    {
                        y0 = (v1 << 4) + 8;
                        y1 = (v0 << 4) - 8;
                    }
                    SetEndpoints(endpoints8, y0, y0, y0, 0x780, y1, y1, y1, 0x780);
                    break;
                }

                // CEM_HDR_LUM_SMALL_RANGE
                case 3u:
                {
                    int y0, d;
                    if ((v0 & 0x80) != 0)
                    {
                        y0 = ((v1 & 0xE0) << 4) | ((v0 & 0x7F) << 2);
                        d = (v1 & 0x1F) << 2;
                    }
                    else
                    {
                        y0 = ((v1 & 0xF0) << 4) | ((v0 & 0x7F) << 1);
                        d = (v1 & 0x0F) << 1;
                    }
                    int y1 = Math.Min(y0 + d, 0xFFF);
                    SetEndpoints(endpoints8, y0, y0, y0, 0x780, y1, y1, y1, 0x780);
                    break;
                }

                // CEM_LDR_LUM_ALPHA_DIRECT
                case 4u:
                    SetEndpoints(endpoints8, v0, v0, v0, v2, v1, v1, v1, v3);
                    break;

                // CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS
                case 5u:
                {
                    BitTransferSigned(ref v1, ref v0);
                    BitTransferSigned(ref v3, ref v2);
                    SetEndpoints(endpoints8, v0, v0, v0, v2, v0 + v1, v0 + v1, v0 + v1, v2 + v3);
                    ClampAll(endpoints8, 255);
                    break;
                }

                // CEM_LDR_RGB_BASE_SCALE
                case 6u:
                    SetEndpoints(endpoints8, (v0 * v3) >> 8, (v1 * v3) >> 8, (v2 * v3) >> 8, 0xFF, v0, v1, v2, 0xFF);
                    break;

                // CEM_HDR_RGB_BASE_SCALE
                case 7u:
                    DecodeCem7(endpoints8, v0, v1, v2, v3);
                    break;

                // CEM_LDR_RGB_DIRECT
                case 8u:
                {
                    if ((v1 + v3 + v5) >= (v0 + v2 + v4))
                    {
                        SetEndpoints(endpoints8, v0, v2, v4, 0xFF, v1, v3, v5, 0xFF);
                    }
                    else
                    {
                        (int r0, int g0, int b0, int a0) = BlueContract(v1, v3, v5, 0xFF);
                        (int r1, int g1, int b1, int a1) = BlueContract(v0, v2, v4, 0xFF);
                        SetEndpoints(endpoints8, r0, g0, b0, a0, r1, g1, b1, a1);
                    }
                    break;
                }

                // CEM_LDR_RGB_BASE_PLUS_OFFSET
                case 9u:
                {
                    BitTransferSigned(ref v1, ref v0);
                    BitTransferSigned(ref v3, ref v2);
                    BitTransferSigned(ref v5, ref v4);
                    if ((v1 + v3 + v5) >= 0)
                    {
                        SetEndpoints(endpoints8, v0, v2, v4, 0xFF, v0 + v1, v2 + v3, v4 + v5, 0xFF);
                    }
                    else
                    {
                        (int r0, int g0, int b0, int a0) = BlueContract(v0 + v1, v2 + v3, v4 + v5, 0xFF);
                        (int r1, int g1, int b1, int a1) = BlueContract(v0, v2, v4, 0xFF);
                        SetEndpoints(endpoints8, r0, g0, b0, a0, r1, g1, b1, a1);
                    }
                    ClampAll(endpoints8, 255);
                    break;
                }

                // CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A
                case 10u:
                    SetEndpoints(endpoints8, (v0 * v3) >> 8, (v1 * v3) >> 8, (v2 * v3) >> 8, v4, v0, v1, v2, v5);
                    break;

                // CEM_LDR_RGBA_DIRECT
                case 12u:
                {
                    if ((v1 + v3 + v5) >= (v0 + v2 + v4))
                    {
                        SetEndpoints(endpoints8, v0, v2, v4, v6, v1, v3, v5, v7);
                    }
                    else
                    {
                        (int r0, int g0, int b0, int a0) = BlueContract(v1, v3, v5, v7);
                        (int r1, int g1, int b1, int a1) = BlueContract(v0, v2, v4, v6);
                        SetEndpoints(endpoints8, r0, g0, b0, a0, r1, g1, b1, a1);
                    }
                    break;
                }

                // CEM_LDR_RGBA_BASE_PLUS_OFFSET
                case 13u:
                {
                    BitTransferSigned(ref v1, ref v0);
                    BitTransferSigned(ref v3, ref v2);
                    BitTransferSigned(ref v5, ref v4);
                    BitTransferSigned(ref v7, ref v6);
                    if ((v1 + v3 + v5) >= 0)
                    {
                        SetEndpoints(endpoints8, v0, v2, v4, v6, v0 + v1, v2 + v3, v4 + v5, v6 + v7);
                    }
                    else
                    {
                        (int r0, int g0, int b0, int a0) = BlueContract(v0 + v1, v2 + v3, v4 + v5, v6 + v7);
                        (int r1, int g1, int b1, int a1) = BlueContract(v0, v2, v4, v6);
                        SetEndpoints(endpoints8, r0, g0, b0, a0, r1, g1, b1, a1);
                    }
                    ClampAll(endpoints8, 255);
                    break;
                }

                // CEM_HDR_RGB (11), CEM_HDR_RGB_LDR_ALPHA (14), CEM_HDR_RGB_HDR_ALPHA (15)
                default:
                    DecodeCem11_14_15(cemIndex, endpoints8, v0, v1, v2, v3, v4, v5, v6, v7);
                    break;
            }

            return AstcError.None;
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static void SetEndpoints(
            Span<int> ep,
            int r0, int g0, int b0, int a0,
            int r1, int g1, int b1, int a1)
        {
            ep[0] = r0; ep[1] = r1;
            ep[2] = g0; ep[3] = g1;
            ep[4] = b0; ep[5] = b1;
            ep[6] = a0; ep[7] = a1;
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static void ClampAll(Span<int> ep, int h)
        {
            for (int i = 0; i < 8; i++)
                ep[i] = Clamp(ep[i], 0, h);
        }

        /// <summary>CEM 7 (<c>CEM_HDR_RGB_BASE_SCALE</c>, basisu_astc_helpers.h).</summary>
        private static void DecodeCem7(Span<int> ep, int v0, int v1, int v2, int v3)
        {
            int modeval = ((v0 & 0xC0) >> 6) | ((v1 & 0x80) >> 5) | ((v2 & 0x80) >> 4);
            int majcomp, mode;
            if ((modeval & 0xC) != 0xC)
            {
                majcomp = modeval >> 2;
                mode = modeval & 3;
            }
            else if (modeval != 0xF)
            {
                majcomp = modeval & 3;
                mode = 4;
            }
            else
            {
                majcomp = 0;
                mode = 5;
            }

            int red = v0 & 0x3F;
            int green = v1 & 0x1F;
            int blue = v2 & 0x1F;
            int scale = v3 & 0x1F;

            int x0 = (v1 >> 6) & 1;
            int x1 = (v1 >> 5) & 1;
            int x2 = (v2 >> 6) & 1;
            int x3 = (v2 >> 5) & 1;
            int x4 = (v3 >> 7) & 1;
            int x5 = (v3 >> 6) & 1;
            int x6 = (v3 >> 5) & 1;

            int ohm = 1 << mode;
            if ((ohm & 0x30) != 0) green |= x0 << 6;
            if ((ohm & 0x3A) != 0) green |= x1 << 5;
            if ((ohm & 0x30) != 0) blue |= x2 << 6;
            if ((ohm & 0x3A) != 0) blue |= x3 << 5;
            if ((ohm & 0x3D) != 0) scale |= x6 << 5;
            if ((ohm & 0x2D) != 0) scale |= x5 << 6;
            if ((ohm & 0x04) != 0) scale |= x4 << 7;
            if ((ohm & 0x3B) != 0) red |= x4 << 6;
            if ((ohm & 0x04) != 0) red |= x3 << 6;
            if ((ohm & 0x10) != 0) red |= x5 << 7;
            if ((ohm & 0x0F) != 0) red |= x2 << 7;
            if ((ohm & 0x05) != 0) red |= x1 << 8;
            if ((ohm & 0x0A) != 0) red |= x0 << 8;
            if ((ohm & 0x05) != 0) red |= x0 << 9;
            if ((ohm & 0x02) != 0) red |= x6 << 9;
            if ((ohm & 0x01) != 0) red |= x3 << 10;
            if ((ohm & 0x02) != 0) red |= x5 << 10;

            int shamt = DECODE_ENDPOINT_S_SHAMTS[mode];
            red <<= shamt;
            green <<= shamt;
            blue <<= shamt;
            scale <<= shamt;

            if (mode != 5)
            {
                green = red - green;
                blue = red - blue;
            }
            if (majcomp == 1)
            {
                int tmp = red;
                red = green;
                green = tmp;
            }
            if (majcomp == 2)
            {
                int tmp = red;
                red = blue;
                blue = tmp;
            }

            SetEndpoints(
                ep,
                Clamp(red - scale, 0, 0xFFF),
                Clamp(green - scale, 0, 0xFFF),
                Clamp(blue - scale, 0, 0xFFF),
                0x780,
                Clamp(red, 0, 0xFFF),
                Clamp(green, 0, 0xFFF),
                Clamp(blue, 0, 0xFFF),
                0x780);
        }

        /// <summary>CEMs 11 (<c>CEM_HDR_RGB</c>), 14 (<c>CEM_HDR_RGB_LDR_ALPHA</c>), and 15 (<c>CEM_HDR_RGB_HDR_ALPHA</c>) (basisu_astc_helpers.h).</summary>
        private static void DecodeCem11_14_15(
            uint cemIndex,
            Span<int> ep,
            int v0, int v1, int v2, int v3, int v4, int v5, int v6, int v7)
        {
            int majcomp = ((v4 & 0x80) >> 7) | ((v5 & 0x80) >> 6);
            int e0_0, e0_1, e0_2;
            int e1_0, e1_1, e1_2;

            if (majcomp == 3)
            {
                e0_0 = v0 << 4;
                e0_1 = v2 << 4;
                e0_2 = (v4 & 0x7F) << 5;
                e1_0 = v1 << 4;
                e1_1 = v3 << 4;
                e1_2 = (v5 & 0x7F) << 5;
            }
            else
            {
                int mode = ((v1 & 0x80) >> 7) | ((v2 & 0x80) >> 6) | ((v3 & 0x80) >> 5);
                int va = v0 | ((v1 & 0x40) << 2);
                int vb0 = v2 & 0x3F;
                int vb1 = v3 & 0x3F;
                int vc = v1 & 0x3F;

                int dbits = DECODE_ENDPOINT_S_DBITSTAB[mode];
                int vd0 = SignExtendInRange(v4 & 0x7F, dbits);
                int vd1 = SignExtendInRange(v5 & 0x7F, dbits);

                int x0 = (v2 >> 6) & 1;
                int x1 = (v3 >> 6) & 1;
                int x2 = (v4 >> 6) & 1;
                int x3 = (v5 >> 6) & 1;
                int x4 = (v4 >> 5) & 1;
                int x5 = (v5 >> 5) & 1;

                int ohm = 1 << mode;
                if ((ohm & 0xA4) != 0) va |= x0 << 9;
                if ((ohm & 0x08) != 0) va |= x2 << 9;
                if ((ohm & 0x50) != 0) va |= x4 << 9;
                if ((ohm & 0x50) != 0) va |= x5 << 10;
                if ((ohm & 0xA0) != 0) va |= x1 << 10;
                if ((ohm & 0xC0) != 0) va |= x2 << 11;
                if ((ohm & 0x04) != 0) vc |= x1 << 6;
                if ((ohm & 0xE8) != 0) vc |= x3 << 6;
                if ((ohm & 0x20) != 0) vc |= x2 << 7;
                if ((ohm & 0x5B) != 0) vb0 |= x0 << 6;
                if ((ohm & 0x5B) != 0) vb1 |= x1 << 6;
                if ((ohm & 0x12) != 0) vb0 |= x2 << 7;
                if ((ohm & 0x12) != 0) vb1 |= x3 << 7;

                // C++ `(uint32_t)x << shamt` (vd0 / vd1 may be negative): two's-complement shift.
                int shamt = (mode >> 1) ^ 3;
                unchecked
                {
                    va <<= shamt;
                    vb0 <<= shamt;
                    vb1 <<= shamt;
                    vc <<= shamt;
                    vd0 <<= shamt;
                    vd1 <<= shamt;
                }

                e1_0 = Clamp(va, 0, 0xFFF);
                e1_1 = Clamp(va - vb0, 0, 0xFFF);
                e1_2 = Clamp(va - vb1, 0, 0xFFF);
                e0_0 = Clamp(va - vc, 0, 0xFFF);
                e0_1 = Clamp(va - vb0 - vc - vd0, 0, 0xFFF);
                e0_2 = Clamp(va - vb1 - vc - vd1, 0, 0xFFF);

                if (majcomp == 1)
                {
                    int t0 = e0_0; e0_0 = e0_1; e0_1 = t0;
                    int t1 = e1_0; e1_0 = e1_1; e1_1 = t1;
                }
                else if (majcomp == 2)
                {
                    int t0 = e0_0; e0_0 = e0_2; e0_2 = t0;
                    int t1 = e1_0; e1_0 = e1_2; e1_2 = t1;
                }
            }

            int a0 = 0x780;
            int a1 = 0x780;
            if (cemIndex == AstcConstants.CEM_HDR_RGB_LDR_ALPHA)
            {
                a0 = v6;
                a1 = v7;
            }
            else if (cemIndex == AstcConstants.CEM_HDR_RGB_HDR_ALPHA)
            {
                // Extract the mode bits
                int mode = ((v6 >> 7) & 1) | ((v7 >> 6) & 2);
                v6 &= 0x7F;
                v7 &= 0x7F;
                if (mode == 3)
                {
                    a0 = v6 << 5;
                    a1 = v7 << 5;
                }
                else
                {
                    v6 |= (v7 << (mode + 1)) & 0x780;
                    v7 &= 0x3F >> mode;
                    v7 ^= 0x20 >> mode;
                    v7 -= 0x20 >> mode;
                    // C++ `((uint32_t)v) << (4 - mode)` (v7 may be negative): two's-complement shift.
                    int s = 4 - mode;
                    unchecked
                    {
                        v6 <<= s;
                        v7 <<= s;
                        v7 += v6;
                    }
                    v7 = Clamp(v7, 0, 0xFFF);
                    a0 = v6;
                    a1 = v7;
                }
            }
            else
            {
                Debug.Assert(cemIndex == AstcConstants.CEM_HDR_RGB);
            }

            SetEndpoints(ep, e0_0, e0_1, e0_2, a0, e1_0, e1_1, e1_2, a1);
        }

        /// <summary>
        /// True for the LDR direct CEMs 8 (RGB) and 12 (RGBA).
        /// C++: <c>astc_helpers::cem_is_ldr_direct</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>endpoints::cem_is_ldr_direct</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool CemIsLdrDirect(uint cemIndex) =>
            cemIndex == AstcConstants.CEM_LDR_RGB_DIRECT || cemIndex == AstcConstants.CEM_LDR_RGBA_DIRECT;

        /// <summary>
        /// True for the LDR base + scale CEMs 6 and 10.
        /// C++: <c>astc_helpers::cem_is_ldr_base_scale</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>endpoints::cem_is_ldr_base_scale</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool CemIsLdrBaseScale(uint cemIndex) =>
            cemIndex == AstcConstants.CEM_LDR_RGB_BASE_SCALE || cemIndex == AstcConstants.CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A;

        /// <summary>
        /// True for the LDR base + offset CEMs 9 and 13.
        /// C++: <c>astc_helpers::cem_is_ldr_base_plus_ofs</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>endpoints::cem_is_ldr_base_plus_ofs</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool CemIsLdrBasePlusOfs(uint cemIndex) =>
            cemIndex == AstcConstants.CEM_LDR_RGB_BASE_PLUS_OFFSET || cemIndex == AstcConstants.CEM_LDR_RGBA_BASE_PLUS_OFFSET;

        /// <summary>
        /// True for the CEMs that can use blue contraction: 8, 9, 12, 13.
        /// C++: <c>astc_helpers::cem_supports_bc</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>endpoints::cem_supports_bc</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool CemSupportsBc(uint cem) => cem == 8u || cem == 9u || cem == 12u || cem == 13u;

        /// <summary>
        /// Decoder-side bit transfer (identical to <see cref="BitTransferSigned"/>).
        /// C++: <c>astc_helpers::bit_transfer_signed_dec</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>endpoints::bit_transfer_signed_dec</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void BitTransferSignedDec(ref int a, ref int b) => BitTransferSigned(ref a, ref b);

        /// <summary>
        /// Encoder-side inverse of <see cref="BitTransferSignedDec"/>: <paramref name="a"/> (-32..=31) becomes
        /// <c>(a &amp; 0x3F) &lt;&lt; 1</c> with <paramref name="b"/>'s bit 7 in bit 7; <paramref name="b"/> becomes <c>(b &lt;&lt; 1) &amp; 0xFF</c>.
        /// C++: <c>astc_helpers::bit_transfer_signed_enc</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>endpoints::bit_transfer_signed_enc</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void BitTransferSignedEnc(ref int a, ref int b)
        {
            unchecked
            {
                bool bitToTransfer = (b & 0x80) != 0;
                b = (b << 1) & 0xFF;
                a &= 0x3F;
                a <<= 1;
                if (bitToTransfer)
                    a |= 0x80;
            }
        }

        private static bool TryDequant6(ReadOnlySpan<byte> endpointVals, uint endpointIseIndex, Span<int> dst6)
        {
            if (endpointIseIndex < AstcConstants.FIRST_VALID_ENDPOINT_ISE_RANGE
                || endpointIseIndex > AstcConstants.LAST_VALID_ENDPOINT_ISE_RANGE
                || endpointVals.Length < 6)
            {
                return false;
            }
            DequantTable? tab = AstcTables.G_DEQUANT_TABLES.GetEndpointTab(endpointIseIndex);
            if (tab is null)
                return false;
            byte[] iseToVal = tab._iseToVal;
            for (int i = 0; i < 6; i++)
            {
                byte v = endpointVals[i];
                if (v >= iseToVal.Length)
                    return false;
                dst6[i] = iseToVal[v];
            }
            return true;
        }

        /// <summary>
        /// Whether a CEM 8 / 12 block's endpoint ISE values decode with blue contraction (<c>s1 &lt; s0</c>).
        /// Returns <c>null</c> for invalid CEM, invalid endpoint ISE range, fewer than 6 values, or out-of-range symbol.
        /// C++: <c>astc_helpers::cem8_or_12_used_blue_contraction</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>endpoints::cem8_or_12_used_blue_contraction</c>
        /// </summary>
        public static bool? Cem8Or12UsedBlueContraction(uint cemIndex, ReadOnlySpan<byte> endpointVals, uint endpointIseIndex)
        {
            if (!CemIsLdrDirect(cemIndex))
                return null;
            Span<int> d = stackalloc int[6];
            if (!TryDequant6(endpointVals, endpointIseIndex, d))
                return null;
            return (d[1] + d[3] + d[5]) < (d[0] + d[2] + d[4]);
        }

        /// <summary>
        /// Whether a CEM 9 / 13 block's endpoint ISE values decode with blue contraction (negative offset sum after bit transfer).
        /// Returns <c>null</c> for invalid CEM, invalid endpoint ISE range, fewer than 6 values, or out-of-range symbol.
        /// C++: <c>astc_helpers::cem9_or_13_used_blue_contraction</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>endpoints::cem9_or_13_used_blue_contraction</c>
        /// </summary>
        public static bool? Cem9Or13UsedBlueContraction(uint cemIndex, ReadOnlySpan<byte> endpointVals, uint endpointIseIndex)
        {
            if (!CemIsLdrBasePlusOfs(cemIndex))
                return null;
            Span<int> d = stackalloc int[6];
            if (!TryDequant6(endpointVals, endpointIseIndex, d))
                return null;
            int d0 = d[0], d1 = d[1], d2 = d[2], d3 = d[3], d4 = d[4], d5 = d[5];
            BitTransferSignedDec(ref d1, ref d0);
            BitTransferSignedDec(ref d3, ref d2);
            BitTransferSignedDec(ref d5, ref d4);
            return (d1 + d3 + d5) < 0;
        }

        /// <summary>
        /// Whether an LDR CEM's endpoints use blue contraction (CEMs 8/12 and 9/13; false for every other LDR CEM; <c>null</c> on non-LDR CEM or invalid inputs).
        /// C++: <c>astc_helpers::used_blue_contraction</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>endpoints::used_blue_contraction</c>
        /// </summary>
        public static bool? UsedBlueContraction(uint cemIndex, ReadOnlySpan<byte> endpointVals, uint endpointIseIndex)
        {
            if (!IsCemLdr(cemIndex))
                return null;
            switch (cemIndex)
            {
                case 8u:
                case 12u:
                    return Cem8Or12UsedBlueContraction(cemIndex, endpointVals, endpointIseIndex);
                case 9u:
                case 13u:
                    return Cem9Or13UsedBlueContraction(cemIndex, endpointVals, endpointIseIndex);
                default:
                    return false;
            }
        }

        /// <summary>
        /// The CEM without its alpha channel: 4 -&gt; 0, 12 -&gt; 8, 10 -&gt; 6, 13 -&gt; 9; every other value unchanged.
        /// C++: <c>astc_helpers::get_base_cem_without_alpha</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>endpoints::get_base_cem_without_alpha</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint GetBaseCemWithoutAlpha(uint cem)
        {
            switch (cem)
            {
                case AstcConstants.CEM_LDR_LUM_ALPHA_DIRECT: return 0u;
                case AstcConstants.CEM_LDR_RGBA_DIRECT: return AstcConstants.CEM_LDR_RGB_DIRECT;
                case AstcConstants.CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A: return AstcConstants.CEM_LDR_RGB_BASE_SCALE;
                case AstcConstants.CEM_LDR_RGBA_BASE_PLUS_OFFSET: return AstcConstants.CEM_LDR_RGB_BASE_PLUS_OFFSET;
                default: return cem;
            }
        }

        /// <summary>
        /// Moves an endpoint ISE symbol by <paramref name="delta"/> ranks, clamped to <c>[0, levels - 1]</c>.
        /// <c>delta == 0</c> returns <paramref name="iseVal"/> unchanged without accessing any table.
        /// Returns <c>null</c> for a non-zero delta with an invalid endpoint range or <paramref name="iseVal"/> outside <c>0..levels</c>.
        /// C++: <c>astc_helpers::apply_delta_to_bise_endpoint_val</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>endpoints::apply_delta_to_bise_endpoint_val</c>
        /// </summary>
        public static int? ApplyDeltaToBiseEndpointVal(uint endpointIseRange, int iseVal, int delta)
        {
            if (delta == 0)
                return iseVal;
            if (endpointIseRange < AstcConstants.FIRST_VALID_ENDPOINT_ISE_RANGE
                || endpointIseRange > AstcConstants.LAST_VALID_ENDPOINT_ISE_RANGE)
            {
                return null;
            }
            uint? levelsOpt = AstcConstants.GetIseLevels(endpointIseRange);
            if (!levelsOpt.HasValue)
                return null;
            long levels = levelsOpt.Value;
            DequantTable? tab = AstcTables.G_DEQUANT_TABLES.GetEndpointTab(endpointIseRange);
            if (tab is null || iseVal < 0 || iseVal >= tab.IseToRank.Length)
                return null;
            long curRank = tab.IseToRank[iseVal];
            long newRank = curRank + delta;
            if (newRank < 0L)
                newRank = 0L;
            else if (newRank > levels - 1L)
                newRank = levels - 1L;
            if (newRank >= tab.RankToIse.Length)
                return null;
            return tab.RankToIse[(int)newRank];
        }
    }
}
