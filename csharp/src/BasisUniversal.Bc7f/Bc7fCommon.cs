// Bc7fCommon.cs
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

// C++: transcoder/basisu_transcoder.cpp (namespace bc7f: constants, popcount32, fast_roundf_pos_int,
//      fast_floorf_int, from_N/to_N, fast_opt_*, m1_pvote, m7_pdist, init() tables & fast p-bit LUTs,
//      compute_least_squares_endpoints_1D/3D/4D, bc7_sse, eval_weights_* / eval_weights_*_sse,
//      analytical_quant_est_sse, compute_pca_3d/4d, estimate_slam_to_line_sse_3D/4D, calc_sse)
// Rust: rust/bc7f/src/bc7f/common.rs

using System;
using System.Diagnostics;
using System.Runtime.CompilerServices;
using BasisUniversal.AstcHelpers;

namespace BasisUniversal.Bc7f
{
    /// <summary>
    /// A 4-component single-precision float vector (<c>X, Y, Z, W</c>) with zero-GC value semantics and
    /// channel indexer <c>this[int]</c>.
    /// C++: <c>basisu::vec4F</c> (<c>basisu::vec&lt;4, float&gt;</c>) | Rust: <c>common::Vec4F</c> (<c>[f32; 4]</c>)
    /// </summary>
    public struct Vec4F : IEquatable<Vec4F>
    {
        /// <summary>Component 0 (R / X).</summary>
        public float X;
        /// <summary>Component 1 (G / Y).</summary>
        public float Y;
        /// <summary>Component 2 (B / Z).</summary>
        public float Z;
        /// <summary>Component 3 (A / W).</summary>
        public float W;

        /// <summary>Creates a 4-component float vector.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public Vec4F(float x, float y, float z, float w)
        {
            X = x;
            Y = y;
            Z = z;
            W = w;
        }

        /// <summary>Gets or sets component <paramref name="index"/> (0 = X, 1 = Y, 2 = Z, 3 = W).</summary>
        public float this[int index]
        {
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            readonly get => index switch
            {
                0 => X,
                1 => Y,
                2 => Z,
                3 => W,
                _ => throw new ArgumentOutOfRangeException(nameof(index)),
            };
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            set
            {
                switch (index)
                {
                    case 0: X = value; break;
                    case 1: Y = value; break;
                    case 2: Z = value; break;
                    case 3: W = value; break;
                    default: throw new ArgumentOutOfRangeException(nameof(index));
                }
            }
        }

        /// <inheritdoc />
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly bool Equals(Vec4F other) =>
            X == other.X && Y == other.Y && Z == other.Z && W == other.W;

        /// <inheritdoc />
        public readonly override bool Equals(object? obj) => obj is Vec4F other && Equals(other);

        /// <inheritdoc />
        public readonly override int GetHashCode() => HashCode.Combine(X, Y, Z, W);

        /// <inheritdoc />
        public readonly override string ToString() => FormattableString.Invariant($"({X}, {Y}, {Z}, {W})");

        public static bool operator ==(Vec4F a, Vec4F b) => a.Equals(b);
        public static bool operator !=(Vec4F a, Vec4F b) => !a.Equals(b);
    }

    /// <summary>
    /// Shared <c>bc7f</c> encoder helpers: constants, endpoint (de)quantizers, fast p-bit LUTs,
    /// least-squares endpoint solvers, weight evaluators, PCA 3D/4D, analytical quantization estimators,
    /// slam-to-line variance estimators, and block SSE calculation.
    /// C++: <c>namespace bc7f</c> (<c>transcoder/basisu_transcoder.cpp</c>) | Rust: <c>rust/bc7f/src/bc7f/common.rs</c>
    /// </summary>
    public static class Bc7fCommon
    {
        /// <summary>C++ <c>bc7f::MAX_PATTERNS2_TO_CHECK</c> (basisu_transcoder.cpp) | Rust: <c>MAX_PATTERNS2_TO_CHECK</c>.</summary>
        public const uint MAX_PATTERNS2_TO_CHECK = 64u;

        /// <summary>C++ <c>bc7f::MAX_PATTERNS3_TO_CHECK</c> (basisu_transcoder.cpp) | Rust: <c>MAX_PATTERNS3_TO_CHECK</c>.</summary>
        public const uint MAX_PATTERNS3_TO_CHECK = 64u;

        /// <summary>C++ <c>bc7f::UNIQUE_PBIT_DISCOUNT</c> (basisu_transcoder.cpp) | Rust: <c>UNIQUE_PBIT_DISCOUNT</c>.</summary>
        public const float UNIQUE_PBIT_DISCOUNT = 0.85f;

        /// <summary>C++ <c>bc7f::SHARED_PBIT_DISCOUNT</c> (basisu_transcoder.cpp) | Rust: <c>SHARED_PBIT_DISCOUNT</c>.</summary>
        public const float SHARED_PBIT_DISCOUNT = 0.95f;

        /// <summary>C++ <c>basisu::SMALL_FLOAT_VAL</c> (<c>basisu.h</c>) | Rust: <c>SMALL_FLOAT_VAL</c>.</summary>
        public const float SMALL_FLOAT_VAL = 0.0000125f;

        // =====================================================================
        // Internal scalar math helpers matching C++ basisu::* exact comparisons
        // =====================================================================

        /// <summary>C++ <c>basisu::clamp&lt;int&gt;</c> | Rust: <c>clampi</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        internal static int ClampI(int value, int low, int high)
        {
            if (value < low)
                return low;
            if (value > high)
                return high;
            return value;
        }

        /// <summary>C++ <c>basisu::maximum&lt;float&gt;(a, b)</c> (<c>(a &gt; b) ? a : b</c>) | Rust: <c>maximumf2</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        internal static float MaximumF2(float a, float b) => a > b ? a : b;

        /// <summary>C++ <c>basisu::maximum&lt;float&gt;(a, b, c)</c> | Rust: <c>maximumf3</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        internal static float MaximumF3(float a, float b, float c) => MaximumF2(MaximumF2(a, b), c);

        /// <summary>C++ <c>basisu::maximum&lt;float&gt;(a, b, c, d)</c> | Rust: <c>maximumf4</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        internal static float MaximumF4(float a, float b, float c, float d) => MaximumF2(MaximumF2(MaximumF2(a, b), c), d);

        /// <summary>C++ <c>basisu::clamp&lt;float&gt;</c> (a NaN passes through, matching C++/Rust) | Rust: <c>clampf</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        internal static float ClampF(float value, float low, float high)
        {
            if (value < low)
                return low;
            if (value > high)
                return high;
            return value;
        }

        // =====================================================================
        // Small integer & float helpers (basisu_transcoder.cpp)
        // =====================================================================

        /// <summary>C++ <c>bc7f::popcount32</c> (basisu_transcoder.cpp) | Rust: <c>popcount32</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int Popcount32(uint x) => DetOps.PopCount32(x);

        /// <summary>C++ <c>bc7f::fast_roundf_pos_int</c> (basisu_transcoder.cpp) | Rust: <c>fast_roundf_pos_int</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int FastRoundfPosInt(float x)
        {
            Debug.Assert(x >= 0.0f);
            return DetOps.F32ToI32Sat((float)(x + 0.5f));
        }

        /// <summary>C++ <c>bc7f::fast_floorf_int</c> (basisu_transcoder.cpp) | Rust: <c>fast_floorf_int</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int FastFloorfInt(float x)
        {
            int xi = DetOps.F32ToI32Sat(x); // Truncate towards zero
            return (x < 0.0f && x != (float)xi) ? unchecked(xi - 1) : xi;
        }

        // =====================================================================
        // Endpoint (de)quantizers & fast p-bit selection (basisu_transcoder.cpp)
        // =====================================================================

        /// <summary>C++ <c>bc7f::from_7(uint32_t v)</c> (basisu_transcoder.cpp): 7-bit -&gt; 8-bit by bit replication | Rust: <c>from_7</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint From7(uint v)
        {
            Debug.Assert(v < 128u);
            return unchecked((v << 1) | (v >> 6));
        }

        /// <summary>C++ <c>bc7f::from_7(uint32_t v, uint32_t p)</c> (basisu_transcoder.cpp): 7-bit + p-bit -&gt; 8-bit | Rust: <c>from_7_p</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint From7P(uint v, uint p)
        {
            Debug.Assert(v < 128u && p <= 1u);
            return unchecked((v << 1) | p);
        }

        /// <summary>C++ <c>bc7f::to_7(int c8, int pbit)</c> (basisu_transcoder.cpp) | Rust: <c>to_7_pbit</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int To7Pbit(int c8, int pbit)
        {
            Debug.Assert(c8 >= 0 && c8 <= 255 && pbit >= 0 && pbit <= 1);
            unchecked
            {
                uint e = ((uint)c8 + (uint)(pbit ^ 1)) >> 1;
                return (int)(127u < e ? 127u : e);
            }
        }

        /// <summary>C++ <c>bc7f::to_7(int c8)</c> (basisu_transcoder.cpp) | Rust: <c>to_7</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int To7(int c8)
        {
            Debug.Assert(c8 >= 0 && c8 <= 255);
            return unchecked((c8 * 127 + 127) / 255);
        }

        /// <summary>
        /// C++ <c>bc7f::to_7(float c, int pbit)</c> (direct quantization to <c>(2*q + pbit)</c> grid) | Rust: <c>to_7_f</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int To7F(float c, int pbit)
        {
            Debug.Assert(c >= 0.0f && c <= 255.0f && pbit >= 0 && pbit <= 1);
            int q = DetOps.F32ToI32Sat((float)(((float)(c + (float)(1 - pbit))) * 0.5f));
            return q > 127 ? 127 : q;
        }

        /// <summary>C++ <c>bc7f::to_7_clamp(float c, int pbit)</c> (basisu_transcoder.cpp) | Rust: <c>to_7_clamp</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int To7Clamp(float c, int pbit)
        {
            Debug.Assert(pbit >= 0 && pbit <= 1);
            float cc = ClampF(c, 0.0f, 255.0f);
            int q = DetOps.F32ToI32Sat((float)(((float)(cc + (float)(1 - pbit))) * 0.5f));
            return q > 127 ? 127 : q;
        }

        /// <summary>
        /// C++ <c>bc7f::fast_opt_q7_int_rgb</c>: exact 7+1 p-bit &amp; endpoint quantization for integer RGB (3-op bitwise majority)
        /// | Rust: <c>fast_opt_q7_int_rgb</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void FastOptQ7IntRgb(ColorRgba c, out int qr, out int qg, out int qb, out int p)
        {
            unchecked
            {
                int pv = ((c.R & c.G) | (c.G & c.B) | (c.R & c.B)) & 1;
                p = pv;
                uint add = (uint)(pv ^ 1);
                uint r = ((uint)c.R + add) >> 1;
                uint g = ((uint)c.G + add) >> 1;
                uint b = ((uint)c.B + add) >> 1;
                qr = (int)(127u < r ? 127u : r);
                qg = (int)(127u < g ? 127u : g);
                qb = (int)(127u < b ? 127u : b);
            }
        }

        /// <summary>
        /// C++ <c>bc7f::fast_opt_q7_int_rgba</c>: exact 7+1 p-bit &amp; endpoint quantization for integer RGBA
        /// | Rust: <c>fast_opt_q7_int_rgba</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void FastOptQ7IntRgba(ColorRgba c, out int qr, out int qg, out int qb, out int qa, out int p)
        {
            unchecked
            {
                int s = (c.R & 1) + (c.G & 1) + (c.B & 1) + (c.A & 1);
                int pv = (s > 2 || (s == 2 && c.A >= 128)) ? 1 : 0;
                p = pv;
                uint add = (uint)(pv ^ 1);
                uint r = ((uint)c.R + add) >> 1;
                uint g = ((uint)c.G + add) >> 1;
                uint b = ((uint)c.B + add) >> 1;
                uint a = ((uint)c.A + add) >> 1;
                qr = (int)(127u < r ? 127u : r);
                qg = (int)(127u < g ? 127u : g);
                qb = (int)(127u < b ? 127u : b);
                qa = (int)(127u < a ? 127u : a);
            }
        }

        /// <summary>
        /// C++ <c>bc7f::fast_opt_q7_flt_rgba</c>: exact 7+1 p-bit &amp; endpoint quantization for float RGBA
        /// | Rust: <c>fast_opt_q7_flt_rgba</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void FastOptQ7FltRgba(
            float r,
            float g,
            float b,
            float a,
            out int qr,
            out int qg,
            out int qb,
            out int qa,
            out int p)
        {
            unchecked
            {
                float cr = ClampF(r, 0.0f, 255.0f);
                float cg = ClampF(g, 0.0f, 255.0f);
                float cb = ClampF(b, 0.0f, 255.0f);
                float ca = ClampF(a, 0.0f, 255.0f);
                int q0r = Math.Min(127, DetOps.F32ToI32Sat((float)(((float)(cr + 1.0f)) * 0.5f)));
                int q0g = Math.Min(127, DetOps.F32ToI32Sat((float)(((float)(cg + 1.0f)) * 0.5f)));
                int q0b = Math.Min(127, DetOps.F32ToI32Sat((float)(((float)(cb + 1.0f)) * 0.5f)));
                int q0a = Math.Min(127, DetOps.F32ToI32Sat((float)(((float)(ca + 1.0f)) * 0.5f)));
                float d0 = (float)((float)((float)((float)MathF.Abs((float)(cr - (float)(q0r << 1)))
                    + (float)MathF.Abs((float)(cg - (float)(q0g << 1))))
                    + (float)MathF.Abs((float)(cb - (float)(q0b << 1))))
                    + (float)MathF.Abs((float)(ca - (float)(q0a << 1))));
                if (d0 > 2.0f || (d0 == 2.0f && ca >= 128.0f))
                {
                    p = 1;
                    qr = Math.Min(127, DetOps.F32ToI32Sat((float)(cr * 0.5f)));
                    qg = Math.Min(127, DetOps.F32ToI32Sat((float)(cg * 0.5f)));
                    qb = Math.Min(127, DetOps.F32ToI32Sat((float)(cb * 0.5f)));
                    qa = Math.Min(127, DetOps.F32ToI32Sat((float)(ca * 0.5f)));
                }
                else
                {
                    p = 0;
                    qr = q0r;
                    qg = q0g;
                    qb = q0b;
                    qa = q0a;
                }
            }
        }

        /// <summary>
        /// C++ <c>bc7f::fast_opt_q7_ls_rgb</c>: zero-pixel-loop LS normal-equation p-bit selection for 7+1 RGB endpoints
        /// | Rust: <c>fast_opt_q7_ls_rgb</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void FastOptQ7LsRgb(
            float slr,
            float slg,
            float slb,
            float shr,
            float shg,
            float shb,
            float z11,
            float z00,
            float z10,
            out int qlr,
            out int qlg,
            out int qlb,
            out int qhr,
            out int qhg,
            out int qhb,
            out int p0,
            out int p1)
        {
            unchecked
            {
                float clr = ClampF(slr, 0.0f, 255.0f);
                float clg = ClampF(slg, 0.0f, 255.0f);
                float clb = ClampF(slb, 0.0f, 255.0f);
                float chr = ClampF(shr, 0.0f, 255.0f);
                float chg = ClampF(shg, 0.0f, 255.0f);
                float chb = ClampF(shb, 0.0f, 255.0f);

                Span<int> lq = stackalloc int[6];
                lq[0] = Math.Min(127, DetOps.F32ToI32Sat((float)(((float)(clr + 1.0f)) * 0.5f)));
                lq[1] = Math.Min(127, DetOps.F32ToI32Sat((float)(((float)(clg + 1.0f)) * 0.5f)));
                lq[2] = Math.Min(127, DetOps.F32ToI32Sat((float)(((float)(clb + 1.0f)) * 0.5f)));
                lq[3] = Math.Min(127, DetOps.F32ToI32Sat((float)(clr * 0.5f)));
                lq[4] = Math.Min(127, DetOps.F32ToI32Sat((float)(clg * 0.5f)));
                lq[5] = Math.Min(127, DetOps.F32ToI32Sat((float)(clb * 0.5f)));

                Span<int> hq = stackalloc int[6];
                hq[0] = Math.Min(127, DetOps.F32ToI32Sat((float)(((float)(chr + 1.0f)) * 0.5f)));
                hq[1] = Math.Min(127, DetOps.F32ToI32Sat((float)(((float)(chg + 1.0f)) * 0.5f)));
                hq[2] = Math.Min(127, DetOps.F32ToI32Sat((float)(((float)(chb + 1.0f)) * 0.5f)));
                hq[3] = Math.Min(127, DetOps.F32ToI32Sat((float)(chr * 0.5f)));
                hq[4] = Math.Min(127, DetOps.F32ToI32Sat((float)(chg * 0.5f)));
                hq[5] = Math.Min(127, DetOps.F32ToI32Sat((float)(chb * 0.5f)));

                Span<float> dl = stackalloc float[6];
                Span<float> dh = stackalloc float[6];
                Span<float> nl2 = stackalloc float[2];
                Span<float> nh2 = stackalloc float[2];

                for (int p = 0; p < 2; p++)
                {
                    int o = p * 3;
                    dl[o + 0] = (float)((float)((lq[o + 0] << 1) | p) - slr);
                    dl[o + 1] = (float)((float)((lq[o + 1] << 1) | p) - slg);
                    dl[o + 2] = (float)((float)((lq[o + 2] << 1) | p) - slb);
                    dh[o + 0] = (float)((float)((hq[o + 0] << 1) | p) - shr);
                    dh[o + 1] = (float)((float)((hq[o + 1] << 1) | p) - shg);
                    dh[o + 2] = (float)((float)((hq[o + 2] << 1) | p) - shb);
                    nl2[p] = (float)(z11 * ((float)((float)((float)(dl[o + 0] * dl[o + 0]) + (float)(dl[o + 1] * dl[o + 1])) + (float)(dl[o + 2] * dl[o + 2]))));
                    nh2[p] = (float)(z00 * ((float)((float)((float)(dh[o + 0] * dh[o + 0]) + (float)(dh[o + 1] * dh[o + 1])) + (float)(dh[o + 2] * dh[o + 2]))));
                }

                float tz10 = (float)(2.0f * z10);
                float e00 = (float)((float)(nl2[0] + nh2[0]) + (float)(tz10 * ((float)((float)((float)(dl[0] * dh[0]) + (float)(dl[1] * dh[1])) + (float)(dl[2] * dh[2])))));
                float e01 = (float)((float)(nl2[0] + nh2[1]) + (float)(tz10 * ((float)((float)((float)(dl[0] * dh[3]) + (float)(dl[1] * dh[4])) + (float)(dl[2] * dh[5])))));
                float e10 = (float)((float)(nl2[1] + nh2[0]) + (float)(tz10 * ((float)((float)((float)(dl[3] * dh[0]) + (float)(dl[4] * dh[1])) + (float)(dl[5] * dh[2])))));
                float e11 = (float)((float)(nl2[1] + nh2[1]) + (float)(tz10 * ((float)((float)((float)(dl[3] * dh[3]) + (float)(dl[4] * dh[4])) + (float)(dl[5] * dh[5])))));

                float be = e00;
                int bp0 = 0;
                int bp1 = 0;
                if (e01 < be)
                {
                    be = e01;
                    bp0 = 0;
                    bp1 = 1;
                }
                if (e10 < be)
                {
                    be = e10;
                    bp0 = 1;
                    bp1 = 0;
                }
                if (e11 < be)
                {
                    bp0 = 1;
                    bp1 = 1;
                }

                p0 = bp0;
                p1 = bp1;
                qlr = lq[bp0 * 3 + 0];
                qlg = lq[bp0 * 3 + 1];
                qlb = lq[bp0 * 3 + 2];
                qhr = hq[bp1 * 3 + 0];
                qhg = hq[bp1 * 3 + 1];
                qhb = hq[bp1 * 3 + 2];
            }
        }

        /// <summary>
        /// C++ <c>bc7f::fast_opt_m1_flt</c>: zero-pixel-loop LS normal-equation shared p-bit selection for mode 1 (6+1 RGB)
        /// | Rust: <c>fast_opt_m1_flt</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void FastOptM1Flt(
            float slr,
            float slg,
            float slb,
            float shr,
            float shg,
            float shb,
            float z11,
            float z00,
            float z10,
            out uint qlr,
            out uint qlg,
            out uint qlb,
            out uint qhr,
            out uint qhg,
            out uint qhb,
            out uint pbit)
        {
            InitTables tables = InitTablesHolder.Instance;
            byte[][] q512 = tables.PbitM1Q512;
            byte[][] deq = tables.PbitM1Deq;

            int ilr = Math.Min(510, DetOps.F32ToI32Sat((float)(ClampF(slr, 0.0f, 255.0f) * 2.0f)));
            int ilg = Math.Min(510, DetOps.F32ToI32Sat((float)(ClampF(slg, 0.0f, 255.0f) * 2.0f)));
            int ilb = Math.Min(510, DetOps.F32ToI32Sat((float)(ClampF(slb, 0.0f, 255.0f) * 2.0f)));
            int ihr = Math.Min(510, DetOps.F32ToI32Sat((float)(ClampF(shr, 0.0f, 255.0f) * 2.0f)));
            int ihg = Math.Min(510, DetOps.F32ToI32Sat((float)(ClampF(shg, 0.0f, 255.0f) * 2.0f)));
            int ihb = Math.Min(510, DetOps.F32ToI32Sat((float)(ClampF(shb, 0.0f, 255.0f) * 2.0f)));

            byte l0r = q512[0][ilr];
            byte l0g = q512[0][ilg];
            byte l0b = q512[0][ilb];
            byte h0r = q512[0][ihr];
            byte h0g = q512[0][ihg];
            byte h0b = q512[0][ihb];

            byte l1r = q512[1][ilr];
            byte l1g = q512[1][ilg];
            byte l1b = q512[1][ilb];
            byte h1r = q512[1][ihr];
            byte h1g = q512[1][ihg];
            byte h1b = q512[1][ihb];

            float dl0r = (float)((float)deq[0][l0r] - slr);
            float dl0g = (float)((float)deq[0][l0g] - slg);
            float dl0b = (float)((float)deq[0][l0b] - slb);
            float dh0r = (float)((float)deq[0][h0r] - shr);
            float dh0g = (float)((float)deq[0][h0g] - shg);
            float dh0b = (float)((float)deq[0][h0b] - shb);

            float dl1r = (float)((float)deq[1][l1r] - slr);
            float dl1g = (float)((float)deq[1][l1g] - slg);
            float dl1b = (float)((float)deq[1][l1b] - slb);
            float dh1r = (float)((float)deq[1][h1r] - shr);
            float dh1g = (float)((float)deq[1][h1g] - shg);
            float dh1b = (float)((float)deq[1][h1b] - shb);

            float e0 = (float)((float)((float)(z11 * ((float)((float)((float)(dl0r * dl0r) + (float)(dl0g * dl0g)) + (float)(dl0b * dl0b))))
                + (float)(z00 * ((float)((float)((float)(dh0r * dh0r) + (float)(dh0g * dh0g)) + (float)(dh0b * dh0b)))))
                + (float)(((float)(2.0f * z10)) * ((float)((float)((float)(dl0r * dh0r) + (float)(dl0g * dh0g)) + (float)(dl0b * dh0b)))));
            float e1 = (float)((float)((float)(z11 * ((float)((float)((float)(dl1r * dl1r) + (float)(dl1g * dl1g)) + (float)(dl1b * dl1b))))
                + (float)(z00 * ((float)((float)((float)(dh1r * dh1r) + (float)(dh1g * dh1g)) + (float)(dh1b * dh1b)))))
                + (float)(((float)(2.0f * z10)) * ((float)((float)((float)(dl1r * dh1r) + (float)(dl1g * dh1g)) + (float)(dl1b * dh1b)))));

            if (e1 < e0)
            {
                pbit = 1u;
                qlr = l1r;
                qlg = l1g;
                qlb = l1b;
                qhr = h1r;
                qhg = h1g;
                qhb = h1b;
            }
            else
            {
                pbit = 0u;
                qlr = l0r;
                qlg = l0g;
                qlb = l0b;
                qhr = h0r;
                qhg = h0g;
                qhb = h0b;
            }
        }

        /// <summary>
        /// C++ <c>bc7f::fast_opt_m0_flt</c>: zero-pixel-loop LS normal-equation unique p-bit selection for mode 0 (4+1 RGB)
        /// | Rust: <c>fast_opt_m0_flt</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void FastOptM0Flt(
            float slr,
            float slg,
            float slb,
            float shr,
            float shg,
            float shb,
            float z11,
            float z00,
            float z10,
            out uint qlr,
            out uint qlg,
            out uint qlb,
            out uint qhr,
            out uint qhg,
            out uint qhb,
            out uint p0,
            out uint p1)
        {
            InitTables tables = InitTablesHolder.Instance;
            byte[][] q512 = tables.PbitM0Q512;
            byte[][] deq = tables.PbitM0Deq;

            int ilr = Math.Min(510, DetOps.F32ToI32Sat((float)(ClampF(slr, 0.0f, 255.0f) * 2.0f)));
            int ilg = Math.Min(510, DetOps.F32ToI32Sat((float)(ClampF(slg, 0.0f, 255.0f) * 2.0f)));
            int ilb = Math.Min(510, DetOps.F32ToI32Sat((float)(ClampF(slb, 0.0f, 255.0f) * 2.0f)));
            int ihr = Math.Min(510, DetOps.F32ToI32Sat((float)(ClampF(shr, 0.0f, 255.0f) * 2.0f)));
            int ihg = Math.Min(510, DetOps.F32ToI32Sat((float)(ClampF(shg, 0.0f, 255.0f) * 2.0f)));
            int ihb = Math.Min(510, DetOps.F32ToI32Sat((float)(ClampF(shb, 0.0f, 255.0f) * 2.0f)));

            Span<byte> lq = stackalloc byte[6];
            lq[0] = q512[0][ilr];
            lq[1] = q512[0][ilg];
            lq[2] = q512[0][ilb];
            lq[3] = q512[1][ilr];
            lq[4] = q512[1][ilg];
            lq[5] = q512[1][ilb];

            Span<byte> hq = stackalloc byte[6];
            hq[0] = q512[0][ihr];
            hq[1] = q512[0][ihg];
            hq[2] = q512[0][ihb];
            hq[3] = q512[1][ihr];
            hq[4] = q512[1][ihg];
            hq[5] = q512[1][ihb];

            Span<float> dl = stackalloc float[6];
            Span<float> dh = stackalloc float[6];
            Span<float> nl2 = stackalloc float[2];
            Span<float> nh2 = stackalloc float[2];

            for (int p = 0; p < 2; p++)
            {
                int o = p * 3;
                byte[] deqP = deq[p];
                dl[o + 0] = (float)((float)deqP[lq[o + 0]] - slr);
                dl[o + 1] = (float)((float)deqP[lq[o + 1]] - slg);
                dl[o + 2] = (float)((float)deqP[lq[o + 2]] - slb);
                dh[o + 0] = (float)((float)deqP[hq[o + 0]] - shr);
                dh[o + 1] = (float)((float)deqP[hq[o + 1]] - shg);
                dh[o + 2] = (float)((float)deqP[hq[o + 2]] - shb);
                nl2[p] = (float)(z11 * ((float)((float)((float)(dl[o + 0] * dl[o + 0]) + (float)(dl[o + 1] * dl[o + 1])) + (float)(dl[o + 2] * dl[o + 2]))));
                nh2[p] = (float)(z00 * ((float)((float)((float)(dh[o + 0] * dh[o + 0]) + (float)(dh[o + 1] * dh[o + 1])) + (float)(dh[o + 2] * dh[o + 2]))));
            }

            float tz10 = (float)(2.0f * z10);
            float e00 = (float)((float)(nl2[0] + nh2[0]) + (float)(tz10 * ((float)((float)((float)(dl[0] * dh[0]) + (float)(dl[1] * dh[1])) + (float)(dl[2] * dh[2])))));
            float e01 = (float)((float)(nl2[0] + nh2[1]) + (float)(tz10 * ((float)((float)((float)(dl[0] * dh[3]) + (float)(dl[1] * dh[4])) + (float)(dl[2] * dh[5])))));
            float e10 = (float)((float)(nl2[1] + nh2[0]) + (float)(tz10 * ((float)((float)((float)(dl[3] * dh[0]) + (float)(dl[4] * dh[1])) + (float)(dl[5] * dh[2])))));
            float e11 = (float)((float)(nl2[1] + nh2[1]) + (float)(tz10 * ((float)((float)((float)(dl[3] * dh[3]) + (float)(dl[4] * dh[4])) + (float)(dl[5] * dh[5])))));

            float be = e00;
            int bp0 = 0;
            int bp1 = 0;
            if (e01 < be)
            {
                be = e01;
                bp0 = 0;
                bp1 = 1;
            }
            if (e10 < be)
            {
                be = e10;
                bp0 = 1;
                bp1 = 0;
            }
            if (e11 < be)
            {
                bp0 = 1;
                bp1 = 1;
            }

            p0 = unchecked((uint)bp0);
            p1 = unchecked((uint)bp1);
            qlr = lq[bp0 * 3 + 0];
            qlg = lq[bp0 * 3 + 1];
            qlb = lq[bp0 * 3 + 2];
            qhr = hq[bp1 * 3 + 0];
            qhg = hq[bp1 * 3 + 1];
            qhb = hq[bp1 * 3 + 2];
        }

        /// <summary>
        /// C++ <c>bc7f::fast_opt_m7_flt</c>: zero-pixel-loop LS normal-equation unique p-bit selection for mode 7 (5+1 RGBA)
        /// | Rust: <c>fast_opt_m7_flt</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void FastOptM7Flt(
            float slr,
            float slg,
            float slb,
            float sla,
            float shr,
            float shg,
            float shb,
            float sha,
            float z11,
            float z00,
            float z10,
            out uint qlr,
            out uint qlg,
            out uint qlb,
            out uint qla,
            out uint qhr,
            out uint qhg,
            out uint qhb,
            out uint qha,
            out uint p0,
            out uint p1)
        {
            InitTables tables = InitTablesHolder.Instance;
            byte[][] q512 = tables.PbitM7Q512;
            byte[][] deq = tables.PbitM7Deq;

            int ilr = Math.Min(510, DetOps.F32ToI32Sat((float)(ClampF(slr, 0.0f, 255.0f) * 2.0f)));
            int ilg = Math.Min(510, DetOps.F32ToI32Sat((float)(ClampF(slg, 0.0f, 255.0f) * 2.0f)));
            int ilb = Math.Min(510, DetOps.F32ToI32Sat((float)(ClampF(slb, 0.0f, 255.0f) * 2.0f)));
            int ila = Math.Min(510, DetOps.F32ToI32Sat((float)(ClampF(sla, 0.0f, 255.0f) * 2.0f)));
            int ihr = Math.Min(510, DetOps.F32ToI32Sat((float)(ClampF(shr, 0.0f, 255.0f) * 2.0f)));
            int ihg = Math.Min(510, DetOps.F32ToI32Sat((float)(ClampF(shg, 0.0f, 255.0f) * 2.0f)));
            int ihb = Math.Min(510, DetOps.F32ToI32Sat((float)(ClampF(shb, 0.0f, 255.0f) * 2.0f)));
            int iha = Math.Min(510, DetOps.F32ToI32Sat((float)(ClampF(sha, 0.0f, 255.0f) * 2.0f)));

            Span<byte> lq = stackalloc byte[8];
            lq[0] = q512[0][ilr];
            lq[1] = q512[0][ilg];
            lq[2] = q512[0][ilb];
            lq[3] = q512[0][ila];
            lq[4] = q512[1][ilr];
            lq[5] = q512[1][ilg];
            lq[6] = q512[1][ilb];
            lq[7] = q512[1][ila];

            Span<byte> hq = stackalloc byte[8];
            hq[0] = q512[0][ihr];
            hq[1] = q512[0][ihg];
            hq[2] = q512[0][ihb];
            hq[3] = q512[0][iha];
            hq[4] = q512[1][ihr];
            hq[5] = q512[1][ihg];
            hq[6] = q512[1][ihb];
            hq[7] = q512[1][iha];

            Span<float> dl = stackalloc float[8];
            Span<float> dh = stackalloc float[8];
            Span<float> nl2 = stackalloc float[2];
            Span<float> nh2 = stackalloc float[2];

            for (int p = 0; p < 2; p++)
            {
                int o = p * 4;
                byte[] deqP = deq[p];
                dl[o + 0] = (float)((float)deqP[lq[o + 0]] - slr);
                dl[o + 1] = (float)((float)deqP[lq[o + 1]] - slg);
                dl[o + 2] = (float)((float)deqP[lq[o + 2]] - slb);
                dl[o + 3] = (float)((float)deqP[lq[o + 3]] - sla);
                dh[o + 0] = (float)((float)deqP[hq[o + 0]] - shr);
                dh[o + 1] = (float)((float)deqP[hq[o + 1]] - shg);
                dh[o + 2] = (float)((float)deqP[hq[o + 2]] - shb);
                dh[o + 3] = (float)((float)deqP[hq[o + 3]] - sha);
                nl2[p] = (float)(z11 * ((float)((float)((float)((float)(dl[o + 0] * dl[o + 0]) + (float)(dl[o + 1] * dl[o + 1])) + (float)(dl[o + 2] * dl[o + 2])) + (float)(dl[o + 3] * dl[o + 3]))));
                nh2[p] = (float)(z00 * ((float)((float)((float)((float)(dh[o + 0] * dh[o + 0]) + (float)(dh[o + 1] * dh[o + 1])) + (float)(dh[o + 2] * dh[o + 2])) + (float)(dh[o + 3] * dh[o + 3]))));
            }

            float tz10 = (float)(2.0f * z10);
            float e00 = (float)((float)(nl2[0] + nh2[0]) + (float)(tz10 * ((float)((float)((float)((float)(dl[0] * dh[0]) + (float)(dl[1] * dh[1])) + (float)(dl[2] * dh[2])) + (float)(dl[3] * dh[3])))));
            float e01 = (float)((float)(nl2[0] + nh2[1]) + (float)(tz10 * ((float)((float)((float)((float)(dl[0] * dh[4]) + (float)(dl[1] * dh[5])) + (float)(dl[2] * dh[6])) + (float)(dl[3] * dh[7])))));
            float e10 = (float)((float)(nl2[1] + nh2[0]) + (float)(tz10 * ((float)((float)((float)((float)(dl[4] * dh[0]) + (float)(dl[5] * dh[1])) + (float)(dl[6] * dh[2])) + (float)(dl[7] * dh[3])))));
            float e11 = (float)((float)(nl2[1] + nh2[1]) + (float)(tz10 * ((float)((float)((float)((float)(dl[4] * dh[4]) + (float)(dl[5] * dh[5])) + (float)(dl[6] * dh[6])) + (float)(dl[7] * dh[7])))));

            float be = e00;
            int bp0 = 0;
            int bp1 = 0;
            if (e01 < be)
            {
                be = e01;
                bp0 = 0;
                bp1 = 1;
            }
            if (e10 < be)
            {
                be = e10;
                bp0 = 1;
                bp1 = 0;
            }
            if (e11 < be)
            {
                bp0 = 1;
                bp1 = 1;
            }

            p0 = unchecked((uint)bp0);
            p1 = unchecked((uint)bp1);
            qlr = lq[bp0 * 4 + 0];
            qlg = lq[bp0 * 4 + 1];
            qlb = lq[bp0 * 4 + 2];
            qla = lq[bp0 * 4 + 3];
            qhr = hq[bp1 * 4 + 0];
            qhg = hq[bp1 * 4 + 1];
            qhb = hq[bp1 * 4 + 2];
            qha = hq[bp1 * 4 + 3];
        }

        /// <summary>C++ <c>bc7f::to_5(int c8)</c> (basisu_transcoder.cpp) | Rust: <c>to_5</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int To5(int c8)
        {
            Debug.Assert(c8 >= 0 && c8 <= 255);
            return unchecked((c8 * 31 + 127) / 255);
        }

        /// <summary>C++ <c>bc7f::to_5_clamp(float c)</c> (basisu_transcoder.cpp) | Rust: <c>to_5_clamp</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int To5Clamp(float c) => ClampI(Bc7fPack.FastRoundfInt((float)(c * (31.0f / 255.0f))), 0, 31);

        /// <summary>C++ <c>bc7f::to_6(int c8)</c> (basisu_transcoder.cpp) | Rust: <c>to_6</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int To6(int c8)
        {
            Debug.Assert(c8 >= 0 && c8 <= 255);
            return unchecked((c8 * 63 + 127) / 255);
        }

        /// <summary>
        /// C++ <c>bc7f::to_6(int c8, int pbit)</c> (basisu_transcoder.cpp): nearest 7-bit level with low bit <paramref name="pbit"/>, then <c>&gt;&gt; 1</c>
        /// | Rust: <c>to_6_pbit</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int To6Pbit(int c8, int pbit)
        {
            Debug.Assert(c8 >= 0 && c8 <= 255);
            Debug.Assert(pbit == 0 || pbit == 1);

            unchecked
            {
                int q7 = (c8 * 127 + 127) / 255;

                if ((q7 & 1) != pbit)
                {
                    int lhs = c8 * 127;
                    int rhs = 255 * q7;

                    if (lhs >= rhs)
                        q7 = q7 < 127 ? q7 + 1 : q7 - 1;
                    else
                        q7 = q7 > 0 ? q7 - 1 : q7 + 1;
                }

                return q7 >> 1;
            }
        }

        /// <summary>
        /// C++ <c>bc7f::m1_pvote(int c)</c>: BC7 mode 1 p-bit vote of one 8-bit channel (+1 if p=1 exact, -1 if p=0 exact, 0 if tie)
        /// | Rust: <c>m1_pvote</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int M1Pvote(int c)
        {
            unchecked
            {
                int k = (c ^ (c >> 7)) & 3;
                return (k == 2 ? 1 : 0) - (k == 0 ? 1 : 0);
            }
        }

        /// <summary>
        /// C++ <c>bc7f::m7_pdist(int c)</c>: BC7 mode 7 distance (0..4) of an 8-bit channel from the nearest p=1 point
        /// | Rust: <c>m7_pdist</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int M7Pdist(int c)
        {
            unchecked
            {
                int x = (c - (c >> 6)) & 7;
                return x >= 4 ? x - 4 : 4 - x;
            }
        }

        /// <summary>C++ <c>bc7f::to_6_clamp(float c, int pbit)</c> (basisu_transcoder.cpp) | Rust: <c>to_6_clamp</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int To6Clamp(float c, int pbit) => To6Pbit(ClampI(Bc7fPack.FastRoundfInt(c), 0, 255), pbit);

        /// <summary>C++ <c>bc7f::from_6(uint32_t v, uint32_t p)</c> (basisu_transcoder.cpp): 6-bit + p-bit -&gt; 8-bit | Rust: <c>from_6_p</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint From6P(uint v, uint p)
        {
            Debug.Assert(v < 64u && p <= 1u);
            unchecked
            {
                v = (v << 1) | p;
                return (v << 1) | (v >> 6);
            }
        }

        /// <summary>C++ <c>bc7f::from_4(uint32_t v, uint32_t p)</c> (basisu_transcoder.cpp): 4-bit + p-bit -&gt; 8-bit | Rust: <c>from_4</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint From4(uint v, uint p)
        {
            Debug.Assert(v < 16u && p <= 1u);
            unchecked
            {
                v = (v << 1) | p;
                return (v << 3) | (v >> 2);
            }
        }

        /// <summary>C++ <c>bc7f::from_5(uint32_t v)</c> (basisu_transcoder.cpp): 5-bit -&gt; 8-bit | Rust: <c>from_5</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint From5(uint v)
        {
            Debug.Assert(v < 32u);
            return unchecked((v << 3) | (v >> 2));
        }

        /// <summary>C++ <c>bc7f::from_5(uint32_t v, uint32_t p)</c> (basisu_transcoder.cpp): 5-bit + p-bit -&gt; 8-bit | Rust: <c>from_5_p</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint From5P(uint v, uint p)
        {
            Debug.Assert(v < 32u && p <= 1u);
            unchecked
            {
                v = (v << 1) | p;
                return (v << 2) | (v >> 4);
            }
        }

        /// <summary>C++ <c>bc7f::from_6(uint32_t v)</c> (basisu_transcoder.cpp): 6-bit -&gt; 8-bit | Rust: <c>from_6</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint From6(uint v)
        {
            Debug.Assert(v < 64u);
            return unchecked((v << 2) | (v >> 4));
        }

        /// <summary>
        /// C++ <c>bc7f::to_5(int c8, int pbit)</c> (basisu_transcoder.cpp): nearest 6-bit level with low bit <paramref name="pbit"/>, then <c>&gt;&gt; 1</c>
        /// | Rust: <c>to_5_pbit</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int To5Pbit(int c8, int pbit)
        {
            Debug.Assert(c8 >= 0 && c8 <= 255);
            Debug.Assert(pbit == 0 || pbit == 1);

            unchecked
            {
                int q6 = (c8 * 63 + 127) / 255;

                if ((q6 & 1) != pbit)
                {
                    int lhs = c8 * 63;
                    int rhs = 255 * q6;

                    if (lhs >= rhs)
                        q6 = q6 < 63 ? q6 + 1 : q6 - 1;
                    else
                        q6 = q6 > 0 ? q6 - 1 : q6 + 1;
                }

                return q6 >> 1;
            }
        }

        /// <summary>C++ <c>bc7f::to_5_clamp(float c, uint32_t pbit)</c> (basisu_transcoder.cpp) | Rust: <c>to_5_clamp_pbit</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int To5ClampPbit(float c, uint pbit) =>
            To5Pbit(ClampI(Bc7fPack.FastRoundfInt(c), 0, 255), unchecked((int)pbit));

        // =====================================================================
        // Lazy, lock-free init() tables & fast p-bit LUTs (basisu_transcoder.cpp)
        // =====================================================================

        private sealed class InitTables
        {
            internal readonly Vec4F[] Bc72BitLsTab = new Vec4F[4];
            internal readonly Vec4F[] Bc73BitLsTab = new Vec4F[8];
            internal readonly Vec4F[] Bc74BitLsTab = new Vec4F[16];
            internal readonly ushort[] Bc7Part2Bitmasks = new ushort[64];
            internal readonly uint[] Part3Bitmasks = new uint[64];
            internal readonly sbyte[] PbitM0Diff = new sbyte[256];
            internal readonly sbyte[] PbitM7Diff = new sbyte[256];
            internal readonly sbyte[] PbitM1Diff = new sbyte[256];
            internal readonly byte[][] PbitM0Q512 = { new byte[512], new byte[512] };
            internal readonly byte[][] PbitM7Q512 = { new byte[512], new byte[512] };
            internal readonly byte[][] PbitM1Q512 = { new byte[512], new byte[512] };
            internal readonly byte[][] PbitM0Deq = { new byte[16], new byte[16] };
            internal readonly byte[][] PbitM7Deq = { new byte[32], new byte[32] };
            internal readonly byte[][] PbitM1Deq = { new byte[64], new byte[64] };

            public InitTables()
            {
                DetOps.EnsureFpEnvironmentChecked();
                unchecked
                {
                    for (int i = 0; i < 4; i++)
                    {
                        float w = (float)((float)Bc7Tables.G_BC7_WEIGHTS2[i] * (1.0f / 64.0f));
                        Bc72BitLsTab[i] = new Vec4F((float)(w * w), (float)(((float)(1.0f - w)) * w), (float)(((float)(1.0f - w)) * ((float)(1.0f - w))), w);
                    }

                    for (int i = 0; i < 8; i++)
                    {
                        float w = (float)((float)Bc7Tables.G_BC7_WEIGHTS3[i] * (1.0f / 64.0f));
                        Bc73BitLsTab[i] = new Vec4F((float)(w * w), (float)(((float)(1.0f - w)) * w), (float)(((float)(1.0f - w)) * ((float)(1.0f - w))), w);
                    }

                    for (int i = 0; i < 16; i++)
                    {
                        float w = (float)((float)Bc7Tables.G_BC7_WEIGHTS4[i] * (1.0f / 64.0f));
                        Bc74BitLsTab[i] = new Vec4F((float)(w * w), (float)(((float)(1.0f - w)) * w), (float)(((float)(1.0f - w)) * ((float)(1.0f - w))), w);
                    }

                    for (int i = 0; i < 64; i++)
                    {
                        ushort y = 0;
                        int baseIdx = i * 16;
                        for (int x = 0; x < 16; x++)
                        {
                            y |= (ushort)((uint)Bc7Tables.G_BC7_PARTITION2[baseIdx + x] << x);
                        }
                        Bc7Part2Bitmasks[i] = y;
                    }

                    for (int i = 0; i < 64; i++)
                    {
                        int baseIdx = i * 16;
                        uint mask = 0u;
                        for (int j = 0; j < 16; j++)
                        {
                            uint s = Bc7Tables.G_BC7_PARTITION3[baseIdx + j];
                            if (s == 0u)
                                mask |= 1u << j;
                            else if (s == 1u)
                                mask |= 0x10000u << j;
                        }
                        Part3Bitmasks[i] = mask;
                    }

                    FillFastPbitMode(4, PbitM0Diff, PbitM0Q512, PbitM0Deq[0], PbitM0Deq[1]);
                    FillFastPbitMode(5, PbitM7Diff, PbitM7Q512, PbitM7Deq[0], PbitM7Deq[1]);
                    FillFastPbitMode(6, PbitM1Diff, PbitM1Q512, PbitM1Deq[0], PbitM1Deq[1]);
                }
            }

            private static void FillFastPbitMode(
                int compBits,
                sbyte[] diff256,
                byte[][] q512,
                byte[] deq0,
                byte[] deq1)
            {
                unchecked
                {
                    int totalBits = compBits + 1;
                    int maxQ = (1 << compBits) - 1;
                    for (int p = 0; p < 2; p++)
                    {
                        byte[] deq = p != 0 ? deq1 : deq0;
                        for (int q = 0; q <= maxQ; q++)
                        {
                            int v = (q << 1) | p;
                            int s = v << (8 - totalBits);
                            deq[q] = (byte)(s | (s >> totalBits));
                        }
                        byte[] q512P = q512[p];
                        for (int idx = 0; idx < 512; idx++)
                        {
                            float x = (float)(((float)((float)idx + 0.5f)) * 0.5f);
                            int bestQ = 0;
                            float bestE = 1e30f;
                            for (int q = 0; q <= maxQ; q++)
                            {
                                float d = (float)((float)deq[q] - x);
                                float e = (float)(d * d);
                                if (e < bestE)
                                {
                                    bestE = e;
                                    bestQ = q;
                                }
                            }
                            q512P[idx] = (byte)bestQ;
                        }
                    }

                    byte[] q512_0 = q512[0];
                    byte[] q512_1 = q512[1];
                    for (int c = 0; c < 256; c++)
                    {
                        int d0 = (int)deq0[q512_0[c << 1]] - c;
                        int d1 = (int)deq1[q512_1[c << 1]] - c;
                        diff256[c] = (sbyte)(d1 * d1 - d0 * d0);
                    }
                }
            }
        }

        private static class InitTablesHolder
        {
            internal static readonly InitTables Instance = new InitTables();
        }

        /// <summary>
        /// C++ <c>bc7f::init()</c> (basisu_transcoder.cpp): idempotently forces lazy initialization of <c>bc7f</c> tables
        /// and <see cref="Bc7Tables.OptimalEndpoints"/>, and runs the once-per-process IEEE-754 FP determinism check
        /// (<see cref="DetOps.EnsureFpEnvironmentChecked"/>). Thread-safe and lock-free.
        /// </summary>
        public static void Init()
        {
            DetOps.EnsureFpEnvironmentChecked();
            _ = InitTablesHolder.Instance;
            _ = Bc7Tables.OptimalEndpoints;
        }

        // Internal zero-overhead direct array accessors for assembly-internal hot paths.
        internal static Vec4F[] Bc72BitLsTabArray => InitTablesHolder.Instance.Bc72BitLsTab;
        internal static Vec4F[] Bc73BitLsTabArray => InitTablesHolder.Instance.Bc73BitLsTab;
        internal static Vec4F[] Bc74BitLsTabArray => InitTablesHolder.Instance.Bc74BitLsTab;
        internal static ushort[] Bc7Part2BitmasksArray => InitTablesHolder.Instance.Bc7Part2Bitmasks;
        internal static uint[] Part3BitmasksArray => InitTablesHolder.Instance.Part3Bitmasks;
        internal static sbyte[] PbitM0DiffArray => InitTablesHolder.Instance.PbitM0Diff;
        internal static sbyte[] PbitM7DiffArray => InitTablesHolder.Instance.PbitM7Diff;
        internal static sbyte[] PbitM1DiffArray => InitTablesHolder.Instance.PbitM1Diff;
        internal static byte[][] PbitM0Q512Array => InitTablesHolder.Instance.PbitM0Q512;
        internal static byte[][] PbitM7Q512Array => InitTablesHolder.Instance.PbitM7Q512;
        internal static byte[][] PbitM1Q512Array => InitTablesHolder.Instance.PbitM1Q512;

        /// <summary>C++ <c>bc7f::g_bc7_2bit_ls_tab</c> (basisu_transcoder.cpp) | Rust: <c>g_bc7_2bit_ls_tab</c>.</summary>
        public static ReadOnlySpan<Vec4F> G_BC7_2BIT_LS_TAB => InitTablesHolder.Instance.Bc72BitLsTab;

        /// <summary>C++ <c>bc7f::g_bc7_3bit_ls_tab</c> (basisu_transcoder.cpp) | Rust: <c>g_bc7_3bit_ls_tab</c>.</summary>
        public static ReadOnlySpan<Vec4F> G_BC7_3BIT_LS_TAB => InitTablesHolder.Instance.Bc73BitLsTab;

        /// <summary>C++ <c>bc7f::g_bc7_4bit_ls_tab</c> (basisu_transcoder.cpp) | Rust: <c>g_bc7_4bit_ls_tab</c>.</summary>
        public static ReadOnlySpan<Vec4F> G_BC7_4BIT_LS_TAB => InitTablesHolder.Instance.Bc74BitLsTab;

        /// <summary>C++ <c>bc7f::g_bc7_part2_bitmasks</c> (basisu_transcoder.cpp) | Rust: <c>g_bc7_part2_bitmasks</c>.</summary>
        public static ReadOnlySpan<ushort> G_BC7_PART2_BITMASKS => InitTablesHolder.Instance.Bc7Part2Bitmasks;

        /// <summary>C++ <c>bc7f::g_part3_bitmasks</c> (basisu_transcoder.cpp) | Rust: <c>g_part3_bitmasks</c>.</summary>
        public static ReadOnlySpan<uint> G_PART3_BITMASKS => InitTablesHolder.Instance.Part3Bitmasks;

        /// <summary>C++ <c>bc7f::g_pbit_m0_diff</c> | Rust: <c>g_pbit_m0_diff</c>.</summary>
        public static ReadOnlySpan<sbyte> G_PBIT_M0_DIFF => InitTablesHolder.Instance.PbitM0Diff;

        /// <summary>C++ <c>bc7f::g_pbit_m7_diff</c> | Rust: <c>g_pbit_m7_diff</c>.</summary>
        public static ReadOnlySpan<sbyte> G_PBIT_M7_DIFF => InitTablesHolder.Instance.PbitM7Diff;

        /// <summary>C++ <c>bc7f::g_pbit_m1_diff</c> | Rust: <c>g_pbit_m1_diff</c>.</summary>
        public static ReadOnlySpan<sbyte> G_PBIT_M1_DIFF => InitTablesHolder.Instance.PbitM1Diff;

        /// <summary>C++ <c>bc7f::g_pbit_m0_q512[pbit]</c> | Rust: <c>g_pbit_m0_q512</c> (<paramref name="pbit"/> = 0 or 1).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static ReadOnlySpan<byte> GetPbitM0Q512(int pbit) => InitTablesHolder.Instance.PbitM0Q512[pbit];

        /// <summary>C++ <c>bc7f::g_pbit_m7_q512[pbit]</c> | Rust: <c>g_pbit_m7_q512</c> (<paramref name="pbit"/> = 0 or 1).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static ReadOnlySpan<byte> GetPbitM7Q512(int pbit) => InitTablesHolder.Instance.PbitM7Q512[pbit];

        /// <summary>C++ <c>bc7f::g_pbit_m1_q512[pbit]</c> | Rust: <c>g_pbit_m1_q512</c> (<paramref name="pbit"/> = 0 or 1).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static ReadOnlySpan<byte> GetPbitM1Q512(int pbit) => InitTablesHolder.Instance.PbitM1Q512[pbit];

        /// <summary>C++ <c>bc7f::g_pbit_m0_deq[pbit]</c> | Rust: <c>g_pbit_m0_deq</c> (<paramref name="pbit"/> = 0 or 1).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static ReadOnlySpan<byte> GetPbitM0Deq(int pbit) => InitTablesHolder.Instance.PbitM0Deq[pbit];

        /// <summary>C++ <c>bc7f::g_pbit_m7_deq[pbit]</c> | Rust: <c>g_pbit_m7_deq</c> (<paramref name="pbit"/> = 0 or 1).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static ReadOnlySpan<byte> GetPbitM7Deq(int pbit) => InitTablesHolder.Instance.PbitM7Deq[pbit];

        /// <summary>C++ <c>bc7f::g_pbit_m1_deq[pbit]</c> | Rust: <c>g_pbit_m1_deq</c> (<paramref name="pbit"/> = 0 or 1).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static ReadOnlySpan<byte> GetPbitM1Deq(int pbit) => InitTablesHolder.Instance.PbitM1Deq[pbit];

        // =====================================================================
        // Least-squares endpoint solvers (basisu_transcoder.cpp)
        // =====================================================================

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static Vec4F LsTabEntry(ReadOnlySpan<Vec4F> selectorWeights, int sel)
        {
            return (uint)sel < (uint)selectorWeights.Length ? selectorWeights[sel] : default;
        }

        /// <summary>
        /// C++ <c>bc7f::compute_least_squares_endpoints_1D</c> (basisu_transcoder.cpp)
        /// | Rust: <c>compute_least_squares_endpoints_1d</c>.
        /// Returns false (outputs untouched) for a singular system.
        /// </summary>
        public static bool ComputeLeastSquaresEndpoints1D(
            uint n,
            ReadOnlySpan<byte> weights,
            uint numWeights,
            ReadOnlySpan<Vec4F> selectorWeights,
            ref float xl,
            ref float xh,
            ReadOnlySpan<ColorRgba> colors,
            uint compIndex,
            float tR)
        {
            Debug.Assert(n <= (uint)weights.Length && n <= (uint)colors.Length && compIndex <= 3u);
            int count = (int)Math.Min(n, (uint)Math.Min(weights.Length, colors.Length));
            int ci = unchecked((int)(compIndex & 3u));

            float z00 = 0.0f;
            float z10 = 0.0f;
            float z11 = 0.0f;
            float q00R = 0.0f;

            for (int i = 0; i < count; i++)
            {
                uint sel = weights[i];
                Debug.Assert(sel < numWeights);
                Vec4F sw = LsTabEntry(selectorWeights, unchecked((int)sel));

                z00 = (float)(z00 + sw.X);
                z10 = (float)(z10 + sw.Y);
                z11 = (float)(z11 + sw.Z);

                float w = sw.W;
                q00R = (float)(q00R + (float)(w * (float)colors[i][ci]));
            }

            float q10R = (float)(tR - q00R);
            float z01 = z10;

            float det = (float)((float)(z00 * z11) - (float)(z01 * z10));
            if ((float)MathF.Abs(det) < 1e-8f)
                return false;

            det = (float)(1.0f / det);

            float iz00 = (float)(z11 * det);
            float iz01 = (float)(-z01 * det);
            float iz10 = (float)(-z10 * det);
            float iz11 = (float)(z00 * det);

            xh = ClampF((float)((float)(iz00 * q00R) + (float)(iz01 * q10R)), 0.0f, 255.0f);
            xl = ClampF((float)((float)(iz10 * q00R) + (float)(iz11 * q10R)), 0.0f, 255.0f);

            return true;
        }

        /// <summary>
        /// C++ <c>bc7f::compute_least_squares_endpoints_3D</c> (basisu_transcoder.cpp)
        /// | Rust: <c>compute_least_squares_endpoints_3d</c>.
        /// Returns false (outputs untouched) for a singular system.
        /// </summary>
        public static bool ComputeLeastSquaresEndpoints3D(
            uint n,
            ReadOnlySpan<byte> weights,
            uint numWeights,
            ReadOnlySpan<Vec4F> selectorWeights,
            ref Vec4F xl,
            ref Vec4F xh,
            ReadOnlySpan<ColorRgba> colors,
            float tR,
            float tG,
            float tB)
        {
            Debug.Assert(n <= (uint)weights.Length && n <= (uint)colors.Length);
            int count = (int)Math.Min(n, (uint)Math.Min(weights.Length, colors.Length));

            float z00 = 0.0f;
            float z10 = 0.0f;
            float z11 = 0.0f;
            float q00R = 0.0f;
            float q00G = 0.0f;
            float q00B = 0.0f;

            for (int i = 0; i < count; i++)
            {
                uint sel = weights[i];
                Debug.Assert(sel < numWeights);
                Vec4F sw = LsTabEntry(selectorWeights, unchecked((int)sel));

                z00 = (float)(z00 + sw.X);
                z10 = (float)(z10 + sw.Y);
                z11 = (float)(z11 + sw.Z);

                float w = sw.W;
                ColorRgba c = colors[i];
                q00R = (float)(q00R + (float)(w * (float)c.R));
                q00G = (float)(q00G + (float)(w * (float)c.G));
                q00B = (float)(q00B + (float)(w * (float)c.B));
            }

            float q10R = (float)(tR - q00R);
            float q10G = (float)(tG - q00G);
            float q10B = (float)(tB - q00B);

            float z01 = z10;

            float det = (float)((float)(z00 * z11) - (float)(z01 * z10));
            if ((float)MathF.Abs(det) < 1e-8f)
                return false;

            det = (float)(1.0f / det);

            float iz00 = (float)(z11 * det);
            float iz01 = (float)(-z01 * det);
            float iz10 = (float)(-z10 * det);
            float iz11 = (float)(z00 * det);

            xh.X = ClampF((float)((float)(iz00 * q00R) + (float)(iz01 * q10R)), 0.0f, 255.0f);
            xl.X = ClampF((float)((float)(iz10 * q00R) + (float)(iz11 * q10R)), 0.0f, 255.0f);

            xh.Y = ClampF((float)((float)(iz00 * q00G) + (float)(iz01 * q10G)), 0.0f, 255.0f);
            xl.Y = ClampF((float)((float)(iz10 * q00G) + (float)(iz11 * q10G)), 0.0f, 255.0f);

            xh.Z = ClampF((float)((float)(iz00 * q00B) + (float)(iz01 * q10B)), 0.0f, 255.0f);
            xl.Z = ClampF((float)((float)(iz10 * q00B) + (float)(iz11 * q10B)), 0.0f, 255.0f);

            xh.W = 0.0f;
            xl.W = 0.0f;

            return true;
        }

        /// <summary>
        /// C++ <c>bc7f::compute_least_squares_endpoints_3D&lt;true&gt;</c>
        /// | Rust: <c>compute_least_squares_endpoints_3d_z</c>.
        /// Also returns the Gram entries (<paramref name="z00Out"/>, <paramref name="z10Out"/>, <paramref name="z11Out"/>)
        /// and unclamped continuous LS optimum (<paramref name="unclampedXl"/>, <paramref name="unclampedXh"/>).
        /// Returns false (outputs untouched) for a singular system.
        /// </summary>
        public static bool ComputeLeastSquaresEndpoints3DZ(
            uint n,
            ReadOnlySpan<byte> weights,
            uint numWeights,
            ReadOnlySpan<Vec4F> selectorWeights,
            ref Vec4F xl,
            ref Vec4F xh,
            ReadOnlySpan<ColorRgba> colors,
            float tR,
            float tG,
            float tB,
            ref float z00Out,
            ref float z10Out,
            ref float z11Out,
            ref Vec4F unclampedXl,
            ref Vec4F unclampedXh)
        {
            Debug.Assert(n <= (uint)weights.Length && n <= (uint)colors.Length);
            int count = (int)Math.Min(n, (uint)Math.Min(weights.Length, colors.Length));

            float z00 = 0.0f;
            float z10 = 0.0f;
            float z11 = 0.0f;
            float q00R = 0.0f;
            float q00G = 0.0f;
            float q00B = 0.0f;

            for (int i = 0; i < count; i++)
            {
                uint sel = weights[i];
                Debug.Assert(sel < numWeights);
                Vec4F sw = LsTabEntry(selectorWeights, unchecked((int)sel));

                z00 = (float)(z00 + sw.X);
                z10 = (float)(z10 + sw.Y);
                z11 = (float)(z11 + sw.Z);

                float w = sw.W;
                ColorRgba c = colors[i];
                q00R = (float)(q00R + (float)(w * (float)c.R));
                q00G = (float)(q00G + (float)(w * (float)c.G));
                q00B = (float)(q00B + (float)(w * (float)c.B));
            }

            float q10R = (float)(tR - q00R);
            float q10G = (float)(tG - q00G);
            float q10B = (float)(tB - q00B);

            float z01 = z10;

            float det = (float)((float)(z00 * z11) - (float)(z01 * z10));
            if ((float)MathF.Abs(det) < 1e-8f)
                return false;

            det = (float)(1.0f / det);

            float iz00 = (float)(z11 * det);
            float iz01 = (float)(-z01 * det);
            float iz10 = (float)(-z10 * det);
            float iz11 = (float)(z00 * det);

            float uhr = (float)((float)(iz00 * q00R) + (float)(iz01 * q10R));
            float ulr = (float)((float)(iz10 * q00R) + (float)(iz11 * q10R));
            float uhg = (float)((float)(iz00 * q00G) + (float)(iz01 * q10G));
            float ulg = (float)((float)(iz10 * q00G) + (float)(iz11 * q10G));
            float uhb = (float)((float)(iz00 * q00B) + (float)(iz01 * q10B));
            float ulb = (float)((float)(iz10 * q00B) + (float)(iz11 * q10B));

            xh.X = ClampF(uhr, 0.0f, 255.0f);
            xl.X = ClampF(ulr, 0.0f, 255.0f);

            xh.Y = ClampF(uhg, 0.0f, 255.0f);
            xl.Y = ClampF(ulg, 0.0f, 255.0f);

            xh.Z = ClampF(uhb, 0.0f, 255.0f);
            xl.Z = ClampF(ulb, 0.0f, 255.0f);

            z00Out = z00;
            z10Out = z10;
            z11Out = z11;
            unclampedXh.X = uhr;
            unclampedXl.X = ulr;
            unclampedXh.Y = uhg;
            unclampedXl.Y = ulg;
            unclampedXh.Z = uhb;
            unclampedXl.Z = ulb;

            xh.W = 0.0f;
            xl.W = 0.0f;

            return true;
        }

        /// <summary>
        /// C++ <c>bc7f::compute_least_squares_endpoints_4D</c> (basisu_transcoder.cpp)
        /// | Rust: <c>compute_least_squares_endpoints_4d</c>.
        /// Returns false (outputs untouched) for a singular system.
        /// </summary>
        public static bool ComputeLeastSquaresEndpoints4D(
            uint n,
            ReadOnlySpan<byte> weights,
            uint numWeights,
            ReadOnlySpan<Vec4F> selectorWeights,
            ref Vec4F xl,
            ref Vec4F xh,
            ReadOnlySpan<ColorRgba> colors,
            float tR,
            float tG,
            float tB,
            float tA)
        {
            Debug.Assert(n <= (uint)weights.Length && n <= (uint)colors.Length);
            int count = (int)Math.Min(n, (uint)Math.Min(weights.Length, colors.Length));

            float z00 = 0.0f;
            float z10 = 0.0f;
            float z11 = 0.0f;
            float q00R = 0.0f;
            float q00G = 0.0f;
            float q00B = 0.0f;
            float q00A = 0.0f;

            for (int i = 0; i < count; i++)
            {
                uint sel = weights[i];
                Debug.Assert(sel < numWeights);
                Vec4F sw = LsTabEntry(selectorWeights, unchecked((int)sel));

                z00 = (float)(z00 + sw.X);
                z10 = (float)(z10 + sw.Y);
                z11 = (float)(z11 + sw.Z);

                float w = sw.W;
                ColorRgba c = colors[i];
                q00R = (float)(q00R + (float)(w * (float)c.R));
                q00G = (float)(q00G + (float)(w * (float)c.G));
                q00B = (float)(q00B + (float)(w * (float)c.B));
                q00A = (float)(q00A + (float)(w * (float)c.A));
            }

            float q10R = (float)(tR - q00R);
            float q10G = (float)(tG - q00G);
            float q10B = (float)(tB - q00B);
            float q10A = (float)(tA - q00A);

            float z01 = z10;

            float det = (float)((float)(z00 * z11) - (float)(z01 * z10));
            if ((float)MathF.Abs(det) < 1e-8f)
                return false;

            det = (float)(1.0f / det);

            float iz00 = (float)(z11 * det);
            float iz01 = (float)(-z01 * det);
            float iz10 = (float)(-z10 * det);
            float iz11 = (float)(z00 * det);

            xh.X = ClampF((float)((float)(iz00 * q00R) + (float)(iz01 * q10R)), 0.0f, 255.0f);
            xl.X = ClampF((float)((float)(iz10 * q00R) + (float)(iz11 * q10R)), 0.0f, 255.0f);

            xh.Y = ClampF((float)((float)(iz00 * q00G) + (float)(iz01 * q10G)), 0.0f, 255.0f);
            xl.Y = ClampF((float)((float)(iz10 * q00G) + (float)(iz11 * q10G)), 0.0f, 255.0f);

            xh.Z = ClampF((float)((float)(iz00 * q00B) + (float)(iz01 * q10B)), 0.0f, 255.0f);
            xl.Z = ClampF((float)((float)(iz10 * q00B) + (float)(iz11 * q10B)), 0.0f, 255.0f);

            xh.W = ClampF((float)((float)(iz00 * q00A) + (float)(iz01 * q10A)), 0.0f, 255.0f);
            xl.W = ClampF((float)((float)(iz10 * q00A) + (float)(iz11 * q10A)), 0.0f, 255.0f);

            return true;
        }

        // =====================================================================
        // Single-pixel BC7 interpolation SSE helpers (basisu_transcoder.cpp)
        // =====================================================================

        /// <summary>C++ <c>bc7f::bc7_sse(pr, lr, dr, w)</c> (basisu_transcoder.cpp) | Rust: <c>bc7_sse_1</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint Bc7Sse1(int pr, int lr, int dr, int w)
        {
            Debug.Assert(w >= 0 && w <= 64);
            unchecked
            {
                int re = pr - (lr + ((dr * w + 32) >> 6));
                return (uint)(re * re);
            }
        }

        /// <summary>C++ <c>bc7f::bc7_sse(pr..pb, lr..lb, dr..db, w)</c> (basisu_transcoder.cpp) | Rust: <c>bc7_sse_3</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint Bc7Sse3(int pr, int pg, int pb, int lr, int lg, int lb, int dr, int dg, int db, int w)
        {
            Debug.Assert(w >= 0 && w <= 64);
            unchecked
            {
                int re = pr - (lr + ((dr * w + 32) >> 6));
                int ge = pg - (lg + ((dg * w + 32) >> 6));
                int be = pb - (lb + ((db * w + 32) >> 6));
                return (uint)((re * re) + (ge * ge) + (be * be));
            }
        }

        /// <summary>C++ <c>bc7f::bc7_sse(pr..pa, lr..la, dr..da, w)</c> (basisu_transcoder.cpp) | Rust: <c>bc7_sse_4</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint Bc7Sse4(
            int pr, int pg, int pb, int pa,
            int lr, int lg, int lb, int la,
            int dr, int dg, int db, int da,
            int w)
        {
            Debug.Assert(w >= 0 && w <= 64);
            unchecked
            {
                int re = pr - (lr + ((dr * w + 32) >> 6));
                int ge = pg - (lg + ((dg * w + 32) >> 6));
                int be = pb - (lb + ((db * w + 32) >> 6));
                int ae = pa - (la + ((da * w + 32) >> 6));
                return (uint)((re * re) + (ge * ge) + (be * be) + (ae * ae));
            }
        }

        // =====================================================================
        // Scalar weight evaluators (basisu_transcoder.cpp)
        // NOTE: Every branchless clamp keeps `sel` as signed `int` so `(~sel >> 31)`
        // performs an arithmetic sign-extending right shift (0 / -1), NEVER logical!
        // =====================================================================

        /// <summary>C++ <c>bc7f::eval_weights_mode6_rgb</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode6_rgb</c>.</summary>
        public static void EvalWeightsMode6Rgb(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights,
            int lr, int lg, int lb,
            int hr, int hg, int hb,
            uint p0, uint p1)
        {
            Debug.Assert(pixels.Length >= 16 && weights.Length >= 16);
            unchecked
            {
                lr = (int)From7P((uint)lr, p0);
                lg = (int)From7P((uint)lg, p0);
                lb = (int)From7P((uint)lb, p0);
                hr = (int)From7P((uint)hr, p1);
                hg = (int)From7P((uint)hg, p1);
                hb = (int)From7P((uint)hb, p1);

                int dr = hr - lr;
                int dg = hg - lg;
                int db = hb - lb;

                float f = (float)(15.0f / ((float)((float)(dr * dr + dg * dg + db * db) + 0.00000125f)));
                int sofs = -(lr * dr + lg * dg + lb * db);

                for (int i = 0; i < 16; i += 4)
                {
                    int sel0 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i].R * dr + (int)pixels[i].G * dg + (int)pixels[i].B * db + sofs) * f) + 0.5f));
                    int sel1 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 1].R * dr + (int)pixels[i + 1].G * dg + (int)pixels[i + 1].B * db + sofs) * f) + 0.5f));
                    int sel2 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 2].R * dr + (int)pixels[i + 2].G * dg + (int)pixels[i + 2].B * db + sofs) * f) + 0.5f));
                    int sel3 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 3].R * dr + (int)pixels[i + 3].G * dg + (int)pixels[i + 3].B * db + sofs) * f) + 0.5f));

                    if ((uint)sel0 > 15u) sel0 = (~sel0 >> 31) & 15;
                    if ((uint)sel1 > 15u) sel1 = (~sel1 >> 31) & 15;
                    if ((uint)sel2 > 15u) sel2 = (~sel2 >> 31) & 15;
                    if ((uint)sel3 > 15u) sel3 = (~sel3 >> 31) & 15;

                    weights[i] = (byte)sel0;
                    weights[i + 1] = (byte)sel1;
                    weights[i + 2] = (byte)sel2;
                    weights[i + 3] = (byte)sel3;
                }
            }
        }

        /// <summary>C++ <c>bc7f::eval_weights_mode6_rgb_sse</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode6_rgb_sse</c>.</summary>
        public static uint EvalWeightsMode6RgbSse(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights,
            int lr, int lg, int lb,
            int hr, int hg, int hb,
            uint p0, uint p1)
        {
            Debug.Assert(pixels.Length >= 16 && weights.Length >= 16);
            unchecked
            {
                lr = (int)From7P((uint)lr, p0);
                lg = (int)From7P((uint)lg, p0);
                lb = (int)From7P((uint)lb, p0);
                hr = (int)From7P((uint)hr, p1);
                hg = (int)From7P((uint)hg, p1);
                hb = (int)From7P((uint)hb, p1);

                // assumes packed a's are always 127
                int la = (int)From7P(127u, p0);
                int ha = (int)From7P(127u, p1);
                int da = ha - la;

                int dr = hr - lr;
                int dg = hg - lg;
                int db = hb - lb;

                float f = (float)(15.0f / ((float)((float)(dr * dr + dg * dg + db * db) + 0.00000125f)));
                int sofs = -(lr * dr + lg * dg + lb * db);

                uint sse = 0u;
                uint[] w4 = Bc7Tables.s_bc7Weights4;

                for (int i = 0; i < 16; i += 4)
                {
                    int sel0 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i].R * dr + (int)pixels[i].G * dg + (int)pixels[i].B * db + sofs) * f) + 0.5f));
                    int sel1 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 1].R * dr + (int)pixels[i + 1].G * dg + (int)pixels[i + 1].B * db + sofs) * f) + 0.5f));
                    int sel2 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 2].R * dr + (int)pixels[i + 2].G * dg + (int)pixels[i + 2].B * db + sofs) * f) + 0.5f));
                    int sel3 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 3].R * dr + (int)pixels[i + 3].G * dg + (int)pixels[i + 3].B * db + sofs) * f) + 0.5f));

                    if ((uint)sel0 > 15u) sel0 = (~sel0 >> 31) & 15;
                    if ((uint)sel1 > 15u) sel1 = (~sel1 >> 31) & 15;
                    if ((uint)sel2 > 15u) sel2 = (~sel2 >> 31) & 15;
                    if ((uint)sel3 > 15u) sel3 = (~sel3 >> 31) & 15;

                    weights[i] = (byte)sel0;
                    weights[i + 1] = (byte)sel1;
                    weights[i + 2] = (byte)sel2;
                    weights[i + 3] = (byte)sel3;

                    sse += Bc7Sse4(pixels[i].R, pixels[i].G, pixels[i].B, pixels[i].A, lr, lg, lb, la, dr, dg, db, da, (int)w4[sel0]);
                    sse += Bc7Sse4(pixels[i + 1].R, pixels[i + 1].G, pixels[i + 1].B, pixels[i + 1].A, lr, lg, lb, la, dr, dg, db, da, (int)w4[sel1]);
                    sse += Bc7Sse4(pixels[i + 2].R, pixels[i + 2].G, pixels[i + 2].B, pixels[i + 2].A, lr, lg, lb, la, dr, dg, db, da, (int)w4[sel2]);
                    sse += Bc7Sse4(pixels[i + 3].R, pixels[i + 3].G, pixels[i + 3].B, pixels[i + 3].A, lr, lg, lb, la, dr, dg, db, da, (int)w4[sel3]);
                }

                return sse;
            }
        }

        /// <summary>C++ <c>bc7f::eval_weights_mode6_rgba</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode6_rgba</c>.</summary>
        public static void EvalWeightsMode6Rgba(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights,
            int lr, int lg, int lb, int la, int p0,
            int hr, int hg, int hb, int ha, int p1)
        {
            Debug.Assert(pixels.Length >= 16 && weights.Length >= 16);
            unchecked
            {
                lr = (int)From7P((uint)lr, (uint)p0);
                lg = (int)From7P((uint)lg, (uint)p0);
                lb = (int)From7P((uint)lb, (uint)p0);
                la = (int)From7P((uint)la, (uint)p0);
                hr = (int)From7P((uint)hr, (uint)p1);
                hg = (int)From7P((uint)hg, (uint)p1);
                hb = (int)From7P((uint)hb, (uint)p1);
                ha = (int)From7P((uint)ha, (uint)p1);

                int dr = hr - lr;
                int dg = hg - lg;
                int db = hb - lb;
                int da = ha - la;

                float f = (float)(15.0f / ((float)((float)(dr * dr + dg * dg + db * db + da * da) + 0.00000125f)));
                int sofs = -(lr * dr + lg * dg + lb * db + la * da);

                for (int i = 0; i < 16; i += 4)
                {
                    int sel0 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i].R * dr + (int)pixels[i].G * dg + (int)pixels[i].B * db + (int)pixels[i].A * da + sofs) * f) + 0.5f));
                    int sel1 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 1].R * dr + (int)pixels[i + 1].G * dg + (int)pixels[i + 1].B * db + (int)pixels[i + 1].A * da + sofs) * f) + 0.5f));
                    int sel2 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 2].R * dr + (int)pixels[i + 2].G * dg + (int)pixels[i + 2].B * db + (int)pixels[i + 2].A * da + sofs) * f) + 0.5f));
                    int sel3 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 3].R * dr + (int)pixels[i + 3].G * dg + (int)pixels[i + 3].B * db + (int)pixels[i + 3].A * da + sofs) * f) + 0.5f));

                    if ((uint)sel0 > 15u) sel0 = (~sel0 >> 31) & 15;
                    if ((uint)sel1 > 15u) sel1 = (~sel1 >> 31) & 15;
                    if ((uint)sel2 > 15u) sel2 = (~sel2 >> 31) & 15;
                    if ((uint)sel3 > 15u) sel3 = (~sel3 >> 31) & 15;

                    weights[i] = (byte)sel0;
                    weights[i + 1] = (byte)sel1;
                    weights[i + 2] = (byte)sel2;
                    weights[i + 3] = (byte)sel3;
                }
            }
        }

        /// <summary>C++ <c>bc7f::eval_weights_mode6_rgba_sse</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode6_rgba_sse</c>.</summary>
        public static uint EvalWeightsMode6RgbaSse(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights,
            int lr, int lg, int lb, int la, int p0,
            int hr, int hg, int hb, int ha, int p1)
        {
            Debug.Assert(pixels.Length >= 16 && weights.Length >= 16);
            unchecked
            {
                lr = (int)From7P((uint)lr, (uint)p0);
                lg = (int)From7P((uint)lg, (uint)p0);
                lb = (int)From7P((uint)lb, (uint)p0);
                la = (int)From7P((uint)la, (uint)p0);
                hr = (int)From7P((uint)hr, (uint)p1);
                hg = (int)From7P((uint)hg, (uint)p1);
                hb = (int)From7P((uint)hb, (uint)p1);
                ha = (int)From7P((uint)ha, (uint)p1);

                int dr = hr - lr;
                int dg = hg - lg;
                int db = hb - lb;
                int da = ha - la;

                float f = (float)(15.0f / ((float)((float)(dr * dr + dg * dg + db * db + da * da) + 0.00000125f)));
                int sofs = -(lr * dr + lg * dg + lb * db + la * da);

                uint sse = 0u;
                uint[] w4 = Bc7Tables.s_bc7Weights4;

                for (int i = 0; i < 16; i += 4)
                {
                    int sel0 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i].R * dr + (int)pixels[i].G * dg + (int)pixels[i].B * db + (int)pixels[i].A * da + sofs) * f) + 0.5f));
                    int sel1 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 1].R * dr + (int)pixels[i + 1].G * dg + (int)pixels[i + 1].B * db + (int)pixels[i + 1].A * da + sofs) * f) + 0.5f));
                    int sel2 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 2].R * dr + (int)pixels[i + 2].G * dg + (int)pixels[i + 2].B * db + (int)pixels[i + 2].A * da + sofs) * f) + 0.5f));
                    int sel3 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 3].R * dr + (int)pixels[i + 3].G * dg + (int)pixels[i + 3].B * db + (int)pixels[i + 3].A * da + sofs) * f) + 0.5f));

                    if ((uint)sel0 > 15u) sel0 = (~sel0 >> 31) & 15;
                    if ((uint)sel1 > 15u) sel1 = (~sel1 >> 31) & 15;
                    if ((uint)sel2 > 15u) sel2 = (~sel2 >> 31) & 15;
                    if ((uint)sel3 > 15u) sel3 = (~sel3 >> 31) & 15;

                    weights[i] = (byte)sel0;
                    weights[i + 1] = (byte)sel1;
                    weights[i + 2] = (byte)sel2;
                    weights[i + 3] = (byte)sel3;

                    sse += Bc7Sse4(pixels[i].R, pixels[i].G, pixels[i].B, pixels[i].A, lr, lg, lb, la, dr, dg, db, da, (int)w4[sel0]);
                    sse += Bc7Sse4(pixels[i + 1].R, pixels[i + 1].G, pixels[i + 1].B, pixels[i + 1].A, lr, lg, lb, la, dr, dg, db, da, (int)w4[sel1]);
                    sse += Bc7Sse4(pixels[i + 2].R, pixels[i + 2].G, pixels[i + 2].B, pixels[i + 2].A, lr, lg, lb, la, dr, dg, db, da, (int)w4[sel2]);
                    sse += Bc7Sse4(pixels[i + 3].R, pixels[i + 3].G, pixels[i + 3].B, pixels[i + 3].A, lr, lg, lb, la, dr, dg, db, da, (int)w4[sel3]);
                }

                return sse;
            }
        }

        /// <summary>C++ <c>bc7f::eval_weights_mode1_rgb</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode1_rgb</c>.</summary>
        public static void EvalWeightsMode1Rgb(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights,
            ReadOnlySpan<uint> blr, ReadOnlySpan<uint> blg, ReadOnlySpan<uint> blb,
            ReadOnlySpan<uint> bhr, ReadOnlySpan<uint> bhg, ReadOnlySpan<uint> bhb,
            ReadOnlySpan<uint> pbits,
            uint subsetBitmask)
        {
            Debug.Assert(pixels.Length >= 16 && weights.Length >= 16);
            Debug.Assert(blr.Length >= 2 && blg.Length >= 2 && blb.Length >= 2);
            Debug.Assert(bhr.Length >= 2 && bhg.Length >= 2 && bhb.Length >= 2 && pbits.Length >= 2);
            unchecked
            {
                Span<int> lr = stackalloc int[2];
                Span<int> lg = stackalloc int[2];
                Span<int> lb = stackalloc int[2];
                Span<int> hr = stackalloc int[2];
                Span<int> hg = stackalloc int[2];
                Span<int> hb = stackalloc int[2];
                Span<int> dr = stackalloc int[2];
                Span<int> dg = stackalloc int[2];
                Span<int> db = stackalloc int[2];

                for (int s = 0; s < 2; s++)
                {
                    lr[s] = (int)From6P(blr[s], pbits[s]);
                    lg[s] = (int)From6P(blg[s], pbits[s]);
                    lb[s] = (int)From6P(blb[s], pbits[s]);

                    hr[s] = (int)From6P(bhr[s], pbits[s]);
                    hg[s] = (int)From6P(bhg[s], pbits[s]);
                    hb[s] = (int)From6P(bhb[s], pbits[s]);

                    dr[s] = hr[s] - lr[s];
                    dg[s] = hg[s] - lg[s];
                    db[s] = hb[s] - lb[s];
                }

                Span<float> f = stackalloc float[2];
                f[0] = (float)(7.0f / ((float)((float)(dr[0] * dr[0] + dg[0] * dg[0] + db[0] * db[0]) + 0.00000125f)));
                f[1] = (float)(7.0f / ((float)((float)(dr[1] * dr[1] + dg[1] * dg[1] + db[1] * db[1]) + 0.00000125f)));

                Span<int> sofs = stackalloc int[2];
                sofs[0] = lr[0] * dr[0] + lg[0] * dg[0] + lb[0] * db[0];
                sofs[1] = lr[1] * dr[1] + lg[1] * dg[1] + lb[1] * db[1];

                for (int i = 0; i < 16; i++)
                {
                    int subsetIndex = (int)((subsetBitmask >> i) & 1u);

                    int sel = DetOps.F32ToI32Sat(
                        (float)((float)((float)((int)pixels[i].R * dr[subsetIndex]
                            + (int)pixels[i].G * dg[subsetIndex]
                            + (int)pixels[i].B * db[subsetIndex]
                            - sofs[subsetIndex]) * f[subsetIndex]) + 0.5f));

                    if ((uint)sel > 7u)
                        sel = (~sel >> 31) & 7;

                    weights[i] = (byte)sel;
                }
            }
        }

        /// <summary>C++ <c>bc7f::eval_weights_mode1_rgb_sse</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode1_rgb_sse</c>.</summary>
        public static uint EvalWeightsMode1RgbSse(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights,
            ReadOnlySpan<uint> blr, ReadOnlySpan<uint> blg, ReadOnlySpan<uint> blb,
            ReadOnlySpan<uint> bhr, ReadOnlySpan<uint> bhg, ReadOnlySpan<uint> bhb,
            ReadOnlySpan<uint> pbits,
            uint subsetBitmask)
        {
            Debug.Assert(pixels.Length >= 16 && weights.Length >= 16);
            Debug.Assert(blr.Length >= 2 && blg.Length >= 2 && blb.Length >= 2);
            Debug.Assert(bhr.Length >= 2 && bhg.Length >= 2 && bhb.Length >= 2 && pbits.Length >= 2);
            unchecked
            {
                Span<int> lr = stackalloc int[2];
                Span<int> lg = stackalloc int[2];
                Span<int> lb = stackalloc int[2];
                Span<int> hr = stackalloc int[2];
                Span<int> hg = stackalloc int[2];
                Span<int> hb = stackalloc int[2];
                Span<int> dr = stackalloc int[2];
                Span<int> dg = stackalloc int[2];
                Span<int> db = stackalloc int[2];

                for (int s = 0; s < 2; s++)
                {
                    lr[s] = (int)From6P(blr[s], pbits[s]);
                    lg[s] = (int)From6P(blg[s], pbits[s]);
                    lb[s] = (int)From6P(blb[s], pbits[s]);

                    hr[s] = (int)From6P(bhr[s], pbits[s]);
                    hg[s] = (int)From6P(bhg[s], pbits[s]);
                    hb[s] = (int)From6P(bhb[s], pbits[s]);

                    dr[s] = hr[s] - lr[s];
                    dg[s] = hg[s] - lg[s];
                    db[s] = hb[s] - lb[s];
                }

                Span<float> f = stackalloc float[2];
                f[0] = (float)(7.0f / ((float)((float)(dr[0] * dr[0] + dg[0] * dg[0] + db[0] * db[0]) + 0.00000125f)));
                f[1] = (float)(7.0f / ((float)((float)(dr[1] * dr[1] + dg[1] * dg[1] + db[1] * db[1]) + 0.00000125f)));

                Span<int> sofs = stackalloc int[2];
                sofs[0] = lr[0] * dr[0] + lg[0] * dg[0] + lb[0] * db[0];
                sofs[1] = lr[1] * dr[1] + lg[1] * dg[1] + lb[1] * db[1];

                uint sse = 0u;
                uint[] w3 = Bc7Tables.s_bc7Weights3;

                for (int i = 0; i < 16; i++)
                {
                    int subsetIndex = (int)((subsetBitmask >> i) & 1u);

                    int sel = DetOps.F32ToI32Sat(
                        (float)((float)((float)((int)pixels[i].R * dr[subsetIndex]
                            + (int)pixels[i].G * dg[subsetIndex]
                            + (int)pixels[i].B * db[subsetIndex]
                            - sofs[subsetIndex]) * f[subsetIndex]) + 0.5f));

                    if ((uint)sel > 7u)
                        sel = (~sel >> 31) & 7;

                    weights[i] = (byte)sel;

                    sse += Bc7Sse3(
                        pixels[i].R, pixels[i].G, pixels[i].B,
                        lr[subsetIndex], lg[subsetIndex], lb[subsetIndex],
                        dr[subsetIndex], dg[subsetIndex], db[subsetIndex],
                        (int)w3[sel]);
                }

                return sse;
            }
        }

        /// <summary>C++ <c>bc7f::eval_weights_mode7_rgba</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode7_rgba</c>.</summary>
        public static void EvalWeightsMode7Rgba(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights,
            ReadOnlySpan<uint> blr, ReadOnlySpan<uint> blg, ReadOnlySpan<uint> blb, ReadOnlySpan<uint> bla,
            ReadOnlySpan<uint> bhr, ReadOnlySpan<uint> bhg, ReadOnlySpan<uint> bhb, ReadOnlySpan<uint> bha,
            ReadOnlySpan<uint> pbits,
            uint subsetBitmask)
        {
            Debug.Assert(pixels.Length >= 16 && weights.Length >= 16);
            Debug.Assert(blr.Length >= 2 && blg.Length >= 2 && blb.Length >= 2 && bla.Length >= 2);
            Debug.Assert(bhr.Length >= 2 && bhg.Length >= 2 && bhb.Length >= 2 && bha.Length >= 2 && pbits.Length >= 4);
            unchecked
            {
                Span<int> lr = stackalloc int[2];
                Span<int> lg = stackalloc int[2];
                Span<int> lb = stackalloc int[2];
                Span<int> la = stackalloc int[2];
                Span<int> hr = stackalloc int[2];
                Span<int> hg = stackalloc int[2];
                Span<int> hb = stackalloc int[2];
                Span<int> ha = stackalloc int[2];
                Span<int> dr = stackalloc int[2];
                Span<int> dg = stackalloc int[2];
                Span<int> db = stackalloc int[2];
                Span<int> da = stackalloc int[2];

                for (int s = 0; s < 2; s++)
                {
                    uint lPbit = pbits[s * 2];
                    uint hPbit = pbits[s * 2 + 1];

                    lr[s] = (int)From5P(blr[s], lPbit);
                    lg[s] = (int)From5P(blg[s], lPbit);
                    lb[s] = (int)From5P(blb[s], lPbit);
                    la[s] = (int)From5P(bla[s], lPbit);

                    hr[s] = (int)From5P(bhr[s], hPbit);
                    hg[s] = (int)From5P(bhg[s], hPbit);
                    hb[s] = (int)From5P(bhb[s], hPbit);
                    ha[s] = (int)From5P(bha[s], hPbit);

                    dr[s] = hr[s] - lr[s];
                    dg[s] = hg[s] - lg[s];
                    db[s] = hb[s] - lb[s];
                    da[s] = ha[s] - la[s];
                }

                Span<float> f = stackalloc float[2];
                f[0] = (float)(3.0f / ((float)((float)(dr[0] * dr[0] + dg[0] * dg[0] + db[0] * db[0] + da[0] * da[0]) + 0.00000125f)));
                f[1] = (float)(3.0f / ((float)((float)(dr[1] * dr[1] + dg[1] * dg[1] + db[1] * db[1] + da[1] * da[1]) + 0.00000125f)));

                Span<int> sofs = stackalloc int[2];
                sofs[0] = lr[0] * dr[0] + lg[0] * dg[0] + lb[0] * db[0] + la[0] * da[0];
                sofs[1] = lr[1] * dr[1] + lg[1] * dg[1] + lb[1] * db[1] + la[1] * da[1];

                for (int i = 0; i < 16; i++)
                {
                    int subsetIndex = (int)((subsetBitmask >> i) & 1u);

                    int sel = DetOps.F32ToI32Sat(
                        (float)((float)((float)((int)pixels[i].R * dr[subsetIndex]
                            + (int)pixels[i].G * dg[subsetIndex]
                            + (int)pixels[i].B * db[subsetIndex]
                            + (int)pixels[i].A * da[subsetIndex]
                            - sofs[subsetIndex]) * f[subsetIndex]) + 0.5f));

                    if ((uint)sel > 3u)
                        sel = (~sel >> 31) & 3;

                    weights[i] = (byte)sel;
                }
            }
        }

        /// <summary>C++ <c>bc7f::eval_weights_mode7_rgba_sse</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode7_rgba_sse</c>.</summary>
        public static uint EvalWeightsMode7RgbaSse(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights,
            ReadOnlySpan<uint> blr, ReadOnlySpan<uint> blg, ReadOnlySpan<uint> blb, ReadOnlySpan<uint> bla,
            ReadOnlySpan<uint> bhr, ReadOnlySpan<uint> bhg, ReadOnlySpan<uint> bhb, ReadOnlySpan<uint> bha,
            ReadOnlySpan<uint> pbits,
            uint subsetBitmask)
        {
            Debug.Assert(pixels.Length >= 16 && weights.Length >= 16);
            Debug.Assert(blr.Length >= 2 && blg.Length >= 2 && blb.Length >= 2 && bla.Length >= 2);
            Debug.Assert(bhr.Length >= 2 && bhg.Length >= 2 && bhb.Length >= 2 && bha.Length >= 2 && pbits.Length >= 4);
            unchecked
            {
                Span<int> lr = stackalloc int[2];
                Span<int> lg = stackalloc int[2];
                Span<int> lb = stackalloc int[2];
                Span<int> la = stackalloc int[2];
                Span<int> hr = stackalloc int[2];
                Span<int> hg = stackalloc int[2];
                Span<int> hb = stackalloc int[2];
                Span<int> ha = stackalloc int[2];
                Span<int> dr = stackalloc int[2];
                Span<int> dg = stackalloc int[2];
                Span<int> db = stackalloc int[2];
                Span<int> da = stackalloc int[2];

                for (int s = 0; s < 2; s++)
                {
                    uint lPbit = pbits[s * 2];
                    uint hPbit = pbits[s * 2 + 1];

                    lr[s] = (int)From5P(blr[s], lPbit);
                    lg[s] = (int)From5P(blg[s], lPbit);
                    lb[s] = (int)From5P(blb[s], lPbit);
                    la[s] = (int)From5P(bla[s], lPbit);

                    hr[s] = (int)From5P(bhr[s], hPbit);
                    hg[s] = (int)From5P(bhg[s], hPbit);
                    hb[s] = (int)From5P(bhb[s], hPbit);
                    ha[s] = (int)From5P(bha[s], hPbit);

                    dr[s] = hr[s] - lr[s];
                    dg[s] = hg[s] - lg[s];
                    db[s] = hb[s] - lb[s];
                    da[s] = ha[s] - la[s];
                }

                Span<float> f = stackalloc float[2];
                f[0] = (float)(3.0f / ((float)((float)(dr[0] * dr[0] + dg[0] * dg[0] + db[0] * db[0] + da[0] * da[0]) + 0.00000125f)));
                f[1] = (float)(3.0f / ((float)((float)(dr[1] * dr[1] + dg[1] * dg[1] + db[1] * db[1] + da[1] * da[1]) + 0.00000125f)));

                Span<int> sofs = stackalloc int[2];
                sofs[0] = lr[0] * dr[0] + lg[0] * dg[0] + lb[0] * db[0] + la[0] * da[0];
                sofs[1] = lr[1] * dr[1] + lg[1] * dg[1] + lb[1] * db[1] + la[1] * da[1];

                uint sse = 0u;
                uint[] w2 = Bc7Tables.s_bc7Weights2;

                for (int i = 0; i < 16; i++)
                {
                    int subsetIndex = (int)((subsetBitmask >> i) & 1u);

                    int sel = DetOps.F32ToI32Sat(
                        (float)((float)((float)((int)pixels[i].R * dr[subsetIndex]
                            + (int)pixels[i].G * dg[subsetIndex]
                            + (int)pixels[i].B * db[subsetIndex]
                            + (int)pixels[i].A * da[subsetIndex]
                            - sofs[subsetIndex]) * f[subsetIndex]) + 0.5f));

                    if ((uint)sel > 3u)
                        sel = (~sel >> 31) & 3;

                    weights[i] = (byte)sel;

                    sse += Bc7Sse4(
                        pixels[i].R, pixels[i].G, pixels[i].B, pixels[i].A,
                        lr[subsetIndex], lg[subsetIndex], lb[subsetIndex], la[subsetIndex],
                        dr[subsetIndex], dg[subsetIndex], db[subsetIndex], da[subsetIndex],
                        (int)w2[sel]);
                }

                return sse;
            }
        }

        /// <summary>C++ <c>bc7f::eval_weights_mode3_rgb</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode3_rgb</c>.</summary>
        public static void EvalWeightsMode3Rgb(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights,
            ReadOnlySpan<uint> blr, ReadOnlySpan<uint> blg, ReadOnlySpan<uint> blb,
            ReadOnlySpan<uint> bhr, ReadOnlySpan<uint> bhg, ReadOnlySpan<uint> bhb,
            ReadOnlySpan<uint> pbits,
            uint subsetBitmask)
        {
            Debug.Assert(pixels.Length >= 16 && weights.Length >= 16);
            Debug.Assert(blr.Length >= 2 && blg.Length >= 2 && blb.Length >= 2);
            Debug.Assert(bhr.Length >= 2 && bhg.Length >= 2 && bhb.Length >= 2 && pbits.Length >= 4);
            unchecked
            {
                Span<int> lr = stackalloc int[2];
                Span<int> lg = stackalloc int[2];
                Span<int> lb = stackalloc int[2];
                Span<int> hr = stackalloc int[2];
                Span<int> hg = stackalloc int[2];
                Span<int> hb = stackalloc int[2];
                Span<int> dr = stackalloc int[2];
                Span<int> dg = stackalloc int[2];
                Span<int> db = stackalloc int[2];

                for (int s = 0; s < 2; s++)
                {
                    lr[s] = (int)From7P(blr[s], pbits[s * 2]);
                    lg[s] = (int)From7P(blg[s], pbits[s * 2]);
                    lb[s] = (int)From7P(blb[s], pbits[s * 2]);

                    hr[s] = (int)From7P(bhr[s], pbits[s * 2 + 1]);
                    hg[s] = (int)From7P(bhg[s], pbits[s * 2 + 1]);
                    hb[s] = (int)From7P(bhb[s], pbits[s * 2 + 1]);

                    dr[s] = hr[s] - lr[s];
                    dg[s] = hg[s] - lg[s];
                    db[s] = hb[s] - lb[s];
                }

                Span<float> f = stackalloc float[2];
                f[0] = (float)(3.0f / ((float)((float)(dr[0] * dr[0] + dg[0] * dg[0] + db[0] * db[0]) + 0.00000125f)));
                f[1] = (float)(3.0f / ((float)((float)(dr[1] * dr[1] + dg[1] * dg[1] + db[1] * db[1]) + 0.00000125f)));

                Span<int> sofs = stackalloc int[2];
                sofs[0] = lr[0] * dr[0] + lg[0] * dg[0] + lb[0] * db[0];
                sofs[1] = lr[1] * dr[1] + lg[1] * dg[1] + lb[1] * db[1];

                for (int i = 0; i < 16; i++)
                {
                    int subsetIndex = (int)((subsetBitmask >> i) & 1u);

                    int sel = DetOps.F32ToI32Sat(
                        (float)((float)((float)((int)pixels[i].R * dr[subsetIndex]
                            + (int)pixels[i].G * dg[subsetIndex]
                            + (int)pixels[i].B * db[subsetIndex]
                            - sofs[subsetIndex]) * f[subsetIndex]) + 0.5f));

                    if ((uint)sel > 3u)
                        sel = (~sel >> 31) & 3;

                    weights[i] = (byte)sel;
                }
            }
        }

        /// <summary>C++ <c>bc7f::eval_weights_mode3_rgb_sse</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode3_rgb_sse</c>.</summary>
        public static uint EvalWeightsMode3RgbSse(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights,
            ReadOnlySpan<uint> blr, ReadOnlySpan<uint> blg, ReadOnlySpan<uint> blb,
            ReadOnlySpan<uint> bhr, ReadOnlySpan<uint> bhg, ReadOnlySpan<uint> bhb,
            ReadOnlySpan<uint> pbits,
            uint subsetBitmask)
        {
            Debug.Assert(pixels.Length >= 16 && weights.Length >= 16);
            Debug.Assert(blr.Length >= 2 && blg.Length >= 2 && blb.Length >= 2);
            Debug.Assert(bhr.Length >= 2 && bhg.Length >= 2 && bhb.Length >= 2 && pbits.Length >= 4);
            unchecked
            {
                Span<int> lr = stackalloc int[2];
                Span<int> lg = stackalloc int[2];
                Span<int> lb = stackalloc int[2];
                Span<int> hr = stackalloc int[2];
                Span<int> hg = stackalloc int[2];
                Span<int> hb = stackalloc int[2];
                Span<int> dr = stackalloc int[2];
                Span<int> dg = stackalloc int[2];
                Span<int> db = stackalloc int[2];

                for (int s = 0; s < 2; s++)
                {
                    lr[s] = (int)From7P(blr[s], pbits[s * 2]);
                    lg[s] = (int)From7P(blg[s], pbits[s * 2]);
                    lb[s] = (int)From7P(blb[s], pbits[s * 2]);

                    hr[s] = (int)From7P(bhr[s], pbits[s * 2 + 1]);
                    hg[s] = (int)From7P(bhg[s], pbits[s * 2 + 1]);
                    hb[s] = (int)From7P(bhb[s], pbits[s * 2 + 1]);

                    dr[s] = hr[s] - lr[s];
                    dg[s] = hg[s] - lg[s];
                    db[s] = hb[s] - lb[s];
                }

                Span<float> f = stackalloc float[2];
                f[0] = (float)(3.0f / ((float)((float)(dr[0] * dr[0] + dg[0] * dg[0] + db[0] * db[0]) + 0.00000125f)));
                f[1] = (float)(3.0f / ((float)((float)(dr[1] * dr[1] + dg[1] * dg[1] + db[1] * db[1]) + 0.00000125f)));

                Span<int> sofs = stackalloc int[2];
                sofs[0] = lr[0] * dr[0] + lg[0] * dg[0] + lb[0] * db[0];
                sofs[1] = lr[1] * dr[1] + lg[1] * dg[1] + lb[1] * db[1];

                uint sse = 0u;
                uint[] w2 = Bc7Tables.s_bc7Weights2;

                for (int i = 0; i < 16; i++)
                {
                    int subsetIndex = (int)((subsetBitmask >> i) & 1u);

                    int sel = DetOps.F32ToI32Sat(
                        (float)((float)((float)((int)pixels[i].R * dr[subsetIndex]
                            + (int)pixels[i].G * dg[subsetIndex]
                            + (int)pixels[i].B * db[subsetIndex]
                            - sofs[subsetIndex]) * f[subsetIndex]) + 0.5f));

                    if ((uint)sel > 3u)
                        sel = (~sel >> 31) & 3;

                    weights[i] = (byte)sel;

                    sse += Bc7Sse3(
                        pixels[i].R, pixels[i].G, pixels[i].B,
                        lr[subsetIndex], lg[subsetIndex], lb[subsetIndex],
                        dr[subsetIndex], dg[subsetIndex], db[subsetIndex],
                        (int)w2[sel]);
                }

                return sse;
            }
        }

        /// <summary>C++ <c>bc7f::eval_weights_mode0_rgb</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode0_rgb</c>.</summary>
        public static void EvalWeightsMode0Rgb(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights,
            ReadOnlySpan<uint> blr, ReadOnlySpan<uint> blg, ReadOnlySpan<uint> blb,
            ReadOnlySpan<uint> bhr, ReadOnlySpan<uint> bhg, ReadOnlySpan<uint> bhb,
            ReadOnlySpan<uint> pbits,
            uint patIndex)
        {
            Debug.Assert(pixels.Length >= 16 && weights.Length >= 16);
            Debug.Assert(blr.Length >= 3 && blg.Length >= 3 && blb.Length >= 3);
            Debug.Assert(bhr.Length >= 3 && bhg.Length >= 3 && bhb.Length >= 3 && pbits.Length >= 6);
            Debug.Assert(patIndex <= 15u);
            unchecked
            {
                Span<int> lr = stackalloc int[3];
                Span<int> lg = stackalloc int[3];
                Span<int> lb = stackalloc int[3];
                Span<int> hr = stackalloc int[3];
                Span<int> hg = stackalloc int[3];
                Span<int> hb = stackalloc int[3];
                Span<int> dr = stackalloc int[3];
                Span<int> dg = stackalloc int[3];
                Span<int> db = stackalloc int[3];

                for (int s = 0; s < 3; s++)
                {
                    lr[s] = (int)From4(blr[s], pbits[s * 2]);
                    lg[s] = (int)From4(blg[s], pbits[s * 2]);
                    lb[s] = (int)From4(blb[s], pbits[s * 2]);

                    hr[s] = (int)From4(bhr[s], pbits[s * 2 + 1]);
                    hg[s] = (int)From4(bhg[s], pbits[s * 2 + 1]);
                    hb[s] = (int)From4(bhb[s], pbits[s * 2 + 1]);

                    dr[s] = hr[s] - lr[s];
                    dg[s] = hg[s] - lg[s];
                    db[s] = hb[s] - lb[s];
                }

                Span<float> f = stackalloc float[3];
                f[0] = (float)(7.0f / ((float)((float)(dr[0] * dr[0] + dg[0] * dg[0] + db[0] * db[0]) + 0.00000125f)));
                f[1] = (float)(7.0f / ((float)((float)(dr[1] * dr[1] + dg[1] * dg[1] + db[1] * db[1]) + 0.00000125f)));
                f[2] = (float)(7.0f / ((float)((float)(dr[2] * dr[2] + dg[2] * dg[2] + db[2] * db[2]) + 0.00000125f)));

                Span<int> sofs = stackalloc int[3];
                sofs[0] = lr[0] * dr[0] + lg[0] * dg[0] + lb[0] * db[0];
                sofs[1] = lr[1] * dr[1] + lg[1] * dg[1] + lb[1] * db[1];
                sofs[2] = lr[2] * dr[2] + lg[2] * dg[2] + lb[2] * db[2];

                int partMapOfs = (int)((patIndex & 63u) * 16u);
                byte[] part3 = Bc7Tables.s_bc7Partition3;

                for (int i = 0; i < 16; i++)
                {
                    int subsetIndex = part3[partMapOfs + i];

                    int sel = DetOps.F32ToI32Sat(
                        (float)((float)((float)((int)pixels[i].R * dr[subsetIndex]
                            + (int)pixels[i].G * dg[subsetIndex]
                            + (int)pixels[i].B * db[subsetIndex]
                            - sofs[subsetIndex]) * f[subsetIndex]) + 0.5f));

                    if ((uint)sel > 7u)
                        sel = (~sel >> 31) & 7;

                    weights[i] = (byte)sel;
                }
            }
        }

        /// <summary>C++ <c>bc7f::eval_weights_mode0_rgb_sse</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode0_rgb_sse</c>.</summary>
        public static uint EvalWeightsMode0RgbSse(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights,
            ReadOnlySpan<uint> blr, ReadOnlySpan<uint> blg, ReadOnlySpan<uint> blb,
            ReadOnlySpan<uint> bhr, ReadOnlySpan<uint> bhg, ReadOnlySpan<uint> bhb,
            ReadOnlySpan<uint> pbits,
            uint patIndex)
        {
            Debug.Assert(pixels.Length >= 16 && weights.Length >= 16);
            Debug.Assert(blr.Length >= 3 && blg.Length >= 3 && blb.Length >= 3);
            Debug.Assert(bhr.Length >= 3 && bhg.Length >= 3 && bhb.Length >= 3 && pbits.Length >= 6);
            Debug.Assert(patIndex <= 15u);
            unchecked
            {
                Span<int> lr = stackalloc int[3];
                Span<int> lg = stackalloc int[3];
                Span<int> lb = stackalloc int[3];
                Span<int> hr = stackalloc int[3];
                Span<int> hg = stackalloc int[3];
                Span<int> hb = stackalloc int[3];
                Span<int> dr = stackalloc int[3];
                Span<int> dg = stackalloc int[3];
                Span<int> db = stackalloc int[3];

                for (int s = 0; s < 3; s++)
                {
                    lr[s] = (int)From4(blr[s], pbits[s * 2]);
                    lg[s] = (int)From4(blg[s], pbits[s * 2]);
                    lb[s] = (int)From4(blb[s], pbits[s * 2]);

                    hr[s] = (int)From4(bhr[s], pbits[s * 2 + 1]);
                    hg[s] = (int)From4(bhg[s], pbits[s * 2 + 1]);
                    hb[s] = (int)From4(bhb[s], pbits[s * 2 + 1]);

                    dr[s] = hr[s] - lr[s];
                    dg[s] = hg[s] - lg[s];
                    db[s] = hb[s] - lb[s];
                }

                Span<float> f = stackalloc float[3];
                f[0] = (float)(7.0f / ((float)((float)(dr[0] * dr[0] + dg[0] * dg[0] + db[0] * db[0]) + 0.00000125f)));
                f[1] = (float)(7.0f / ((float)((float)(dr[1] * dr[1] + dg[1] * dg[1] + db[1] * db[1]) + 0.00000125f)));
                f[2] = (float)(7.0f / ((float)((float)(dr[2] * dr[2] + dg[2] * dg[2] + db[2] * db[2]) + 0.00000125f)));

                Span<int> sofs = stackalloc int[3];
                sofs[0] = lr[0] * dr[0] + lg[0] * dg[0] + lb[0] * db[0];
                sofs[1] = lr[1] * dr[1] + lg[1] * dg[1] + lb[1] * db[1];
                sofs[2] = lr[2] * dr[2] + lg[2] * dg[2] + lb[2] * db[2];

                int partMapOfs = (int)((patIndex & 63u) * 16u);
                byte[] part3 = Bc7Tables.s_bc7Partition3;
                uint[] w3 = Bc7Tables.s_bc7Weights3;
                uint sse = 0u;

                for (int i = 0; i < 16; i++)
                {
                    int subsetIndex = part3[partMapOfs + i];

                    int sel = DetOps.F32ToI32Sat(
                        (float)((float)((float)((int)pixels[i].R * dr[subsetIndex]
                            + (int)pixels[i].G * dg[subsetIndex]
                            + (int)pixels[i].B * db[subsetIndex]
                            - sofs[subsetIndex]) * f[subsetIndex]) + 0.5f));

                    if ((uint)sel > 7u)
                        sel = (~sel >> 31) & 7;

                    weights[i] = (byte)sel;

                    sse += Bc7Sse3(
                        pixels[i].R, pixels[i].G, pixels[i].B,
                        lr[subsetIndex], lg[subsetIndex], lb[subsetIndex],
                        dr[subsetIndex], dg[subsetIndex], db[subsetIndex],
                        (int)w3[sel]);
                }

                return sse;
            }
        }

        /// <summary>C++ <c>bc7f::eval_weights_mode2_rgb</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode2_rgb</c>.</summary>
        public static void EvalWeightsMode2Rgb(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights,
            ReadOnlySpan<uint> blr, ReadOnlySpan<uint> blg, ReadOnlySpan<uint> blb,
            ReadOnlySpan<uint> bhr, ReadOnlySpan<uint> bhg, ReadOnlySpan<uint> bhb,
            uint patIndex)
        {
            Debug.Assert(pixels.Length >= 16 && weights.Length >= 16);
            Debug.Assert(blr.Length >= 3 && blg.Length >= 3 && blb.Length >= 3);
            Debug.Assert(bhr.Length >= 3 && bhg.Length >= 3 && bhb.Length >= 3);
            unchecked
            {
                Span<int> lr = stackalloc int[3];
                Span<int> lg = stackalloc int[3];
                Span<int> lb = stackalloc int[3];
                Span<int> hr = stackalloc int[3];
                Span<int> hg = stackalloc int[3];
                Span<int> hb = stackalloc int[3];
                Span<int> dr = stackalloc int[3];
                Span<int> dg = stackalloc int[3];
                Span<int> db = stackalloc int[3];

                for (int s = 0; s < 3; s++)
                {
                    lr[s] = (int)From5(blr[s]);
                    lg[s] = (int)From5(blg[s]);
                    lb[s] = (int)From5(blb[s]);

                    hr[s] = (int)From5(bhr[s]);
                    hg[s] = (int)From5(bhg[s]);
                    hb[s] = (int)From5(bhb[s]);

                    dr[s] = hr[s] - lr[s];
                    dg[s] = hg[s] - lg[s];
                    db[s] = hb[s] - lb[s];
                }

                Span<float> f = stackalloc float[3];
                f[0] = (float)(3.0f / ((float)((float)(dr[0] * dr[0] + dg[0] * dg[0] + db[0] * db[0]) + 0.00000125f)));
                f[1] = (float)(3.0f / ((float)((float)(dr[1] * dr[1] + dg[1] * dg[1] + db[1] * db[1]) + 0.00000125f)));
                f[2] = (float)(3.0f / ((float)((float)(dr[2] * dr[2] + dg[2] * dg[2] + db[2] * db[2]) + 0.00000125f)));

                Span<int> sofs = stackalloc int[3];
                sofs[0] = lr[0] * dr[0] + lg[0] * dg[0] + lb[0] * db[0];
                sofs[1] = lr[1] * dr[1] + lg[1] * dg[1] + lb[1] * db[1];
                sofs[2] = lr[2] * dr[2] + lg[2] * dg[2] + lb[2] * db[2];

                int partMapOfs = (int)((patIndex & 63u) * 16u);
                byte[] part3 = Bc7Tables.s_bc7Partition3;

                for (int i = 0; i < 16; i++)
                {
                    int subsetIndex = part3[partMapOfs + i];

                    int sel = DetOps.F32ToI32Sat(
                        (float)((float)((float)((int)pixels[i].R * dr[subsetIndex]
                            + (int)pixels[i].G * dg[subsetIndex]
                            + (int)pixels[i].B * db[subsetIndex]
                            - sofs[subsetIndex]) * f[subsetIndex]) + 0.5f));

                    if ((uint)sel > 3u)
                        sel = (~sel >> 31) & 3;

                    weights[i] = (byte)sel;
                }
            }
        }

        /// <summary>C++ <c>bc7f::eval_weights_mode2_rgb_sse</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode2_rgb_sse</c>.</summary>
        public static uint EvalWeightsMode2RgbSse(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights,
            ReadOnlySpan<uint> blr, ReadOnlySpan<uint> blg, ReadOnlySpan<uint> blb,
            ReadOnlySpan<uint> bhr, ReadOnlySpan<uint> bhg, ReadOnlySpan<uint> bhb,
            uint patIndex)
        {
            Debug.Assert(pixels.Length >= 16 && weights.Length >= 16);
            Debug.Assert(blr.Length >= 3 && blg.Length >= 3 && blb.Length >= 3);
            Debug.Assert(bhr.Length >= 3 && bhg.Length >= 3 && bhb.Length >= 3);
            unchecked
            {
                Span<int> lr = stackalloc int[3];
                Span<int> lg = stackalloc int[3];
                Span<int> lb = stackalloc int[3];
                Span<int> hr = stackalloc int[3];
                Span<int> hg = stackalloc int[3];
                Span<int> hb = stackalloc int[3];
                Span<int> dr = stackalloc int[3];
                Span<int> dg = stackalloc int[3];
                Span<int> db = stackalloc int[3];

                for (int s = 0; s < 3; s++)
                {
                    lr[s] = (int)From5(blr[s]);
                    lg[s] = (int)From5(blg[s]);
                    lb[s] = (int)From5(blb[s]);

                    hr[s] = (int)From5(bhr[s]);
                    hg[s] = (int)From5(bhg[s]);
                    hb[s] = (int)From5(bhb[s]);

                    dr[s] = hr[s] - lr[s];
                    dg[s] = hg[s] - lg[s];
                    db[s] = hb[s] - lb[s];
                }

                Span<float> f = stackalloc float[3];
                f[0] = (float)(3.0f / ((float)((float)(dr[0] * dr[0] + dg[0] * dg[0] + db[0] * db[0]) + 0.00000125f)));
                f[1] = (float)(3.0f / ((float)((float)(dr[1] * dr[1] + dg[1] * dg[1] + db[1] * db[1]) + 0.00000125f)));
                f[2] = (float)(3.0f / ((float)((float)(dr[2] * dr[2] + dg[2] * dg[2] + db[2] * db[2]) + 0.00000125f)));

                Span<int> sofs = stackalloc int[3];
                sofs[0] = lr[0] * dr[0] + lg[0] * dg[0] + lb[0] * db[0];
                sofs[1] = lr[1] * dr[1] + lg[1] * dg[1] + lb[1] * db[1];
                sofs[2] = lr[2] * dr[2] + lg[2] * dg[2] + lb[2] * db[2];

                int partMapOfs = (int)((patIndex & 63u) * 16u);
                byte[] part3 = Bc7Tables.s_bc7Partition3;
                uint[] w2 = Bc7Tables.s_bc7Weights2;
                uint sse = 0u;

                for (int i = 0; i < 16; i++)
                {
                    int subsetIndex = part3[partMapOfs + i];

                    int sel = DetOps.F32ToI32Sat(
                        (float)((float)((float)((int)pixels[i].R * dr[subsetIndex]
                            + (int)pixels[i].G * dg[subsetIndex]
                            + (int)pixels[i].B * db[subsetIndex]
                            - sofs[subsetIndex]) * f[subsetIndex]) + 0.5f));

                    if ((uint)sel > 3u)
                        sel = (~sel >> 31) & 3;

                    weights[i] = (byte)sel;

                    sse += Bc7Sse3(
                        pixels[i].R, pixels[i].G, pixels[i].B,
                        lr[subsetIndex], lg[subsetIndex], lb[subsetIndex],
                        dr[subsetIndex], dg[subsetIndex], db[subsetIndex],
                        (int)w2[sel]);
                }

                return sse;
            }
        }

        /// <summary>C++ <c>bc7f::eval_weights_mode4_3bit_rgb</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode4_3bit_rgb</c>.</summary>
        public static void EvalWeightsMode4_3BitRgb(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights0,
            int lr, int lg, int lb,
            int hr, int hg, int hb)
        {
            Debug.Assert(pixels.Length >= 16 && weights0.Length >= 16);
            unchecked
            {
                lr = (int)From5((uint)lr);
                lg = (int)From5((uint)lg);
                lb = (int)From5((uint)lb);
                hr = (int)From5((uint)hr);
                hg = (int)From5((uint)hg);
                hb = (int)From5((uint)hb);

                int dr = hr - lr;
                int dg = hg - lg;
                int db = hb - lb;

                float f = (float)(7.0f / ((float)((float)(dr * dr + dg * dg + db * db) + 0.00000125f)));
                int sofs = lr * dr + lg * dg + lb * db;

                for (int i = 0; i < 16; i += 4)
                {
                    int sel0 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i].R * dr + (int)pixels[i].G * dg + (int)pixels[i].B * db - sofs) * f) + 0.5f));
                    int sel1 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 1].R * dr + (int)pixels[i + 1].G * dg + (int)pixels[i + 1].B * db - sofs) * f) + 0.5f));
                    int sel2 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 2].R * dr + (int)pixels[i + 2].G * dg + (int)pixels[i + 2].B * db - sofs) * f) + 0.5f));
                    int sel3 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 3].R * dr + (int)pixels[i + 3].G * dg + (int)pixels[i + 3].B * db - sofs) * f) + 0.5f));

                    if ((uint)sel0 > 7u) sel0 = (~sel0 >> 31) & 7;
                    if ((uint)sel1 > 7u) sel1 = (~sel1 >> 31) & 7;
                    if ((uint)sel2 > 7u) sel2 = (~sel2 >> 31) & 7;
                    if ((uint)sel3 > 7u) sel3 = (~sel3 >> 31) & 7;

                    weights0[i] = (byte)sel0;
                    weights0[i + 1] = (byte)sel1;
                    weights0[i + 2] = (byte)sel2;
                    weights0[i + 3] = (byte)sel3;
                }
            }
        }

        /// <summary>C++ <c>bc7f::eval_weights_mode4_3bit_rgb_sse</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode4_3bit_rgb_sse</c>.</summary>
        public static uint EvalWeightsMode4_3BitRgbSse(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights0,
            int lr, int lg, int lb,
            int hr, int hg, int hb)
        {
            Debug.Assert(pixels.Length >= 16 && weights0.Length >= 16);
            unchecked
            {
                lr = (int)From5((uint)lr);
                lg = (int)From5((uint)lg);
                lb = (int)From5((uint)lb);
                hr = (int)From5((uint)hr);
                hg = (int)From5((uint)hg);
                hb = (int)From5((uint)hb);

                int dr = hr - lr;
                int dg = hg - lg;
                int db = hb - lb;

                float f = (float)(7.0f / ((float)((float)(dr * dr + dg * dg + db * db) + 0.00000125f)));
                int sofs = lr * dr + lg * dg + lb * db;

                uint sse = 0u;
                uint[] w3 = Bc7Tables.s_bc7Weights3;

                for (int i = 0; i < 16; i += 4)
                {
                    int sel0 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i].R * dr + (int)pixels[i].G * dg + (int)pixels[i].B * db - sofs) * f) + 0.5f));
                    int sel1 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 1].R * dr + (int)pixels[i + 1].G * dg + (int)pixels[i + 1].B * db - sofs) * f) + 0.5f));
                    int sel2 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 2].R * dr + (int)pixels[i + 2].G * dg + (int)pixels[i + 2].B * db - sofs) * f) + 0.5f));
                    int sel3 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 3].R * dr + (int)pixels[i + 3].G * dg + (int)pixels[i + 3].B * db - sofs) * f) + 0.5f));

                    if ((uint)sel0 > 7u) sel0 = (~sel0 >> 31) & 7;
                    if ((uint)sel1 > 7u) sel1 = (~sel1 >> 31) & 7;
                    if ((uint)sel2 > 7u) sel2 = (~sel2 >> 31) & 7;
                    if ((uint)sel3 > 7u) sel3 = (~sel3 >> 31) & 7;

                    weights0[i] = (byte)sel0;
                    weights0[i + 1] = (byte)sel1;
                    weights0[i + 2] = (byte)sel2;
                    weights0[i + 3] = (byte)sel3;

                    sse += Bc7Sse3(pixels[i].R, pixels[i].G, pixels[i].B, lr, lg, lb, dr, dg, db, (int)w3[sel0]);
                    sse += Bc7Sse3(pixels[i + 1].R, pixels[i + 1].G, pixels[i + 1].B, lr, lg, lb, dr, dg, db, (int)w3[sel1]);
                    sse += Bc7Sse3(pixels[i + 2].R, pixels[i + 2].G, pixels[i + 2].B, lr, lg, lb, dr, dg, db, (int)w3[sel2]);
                    sse += Bc7Sse3(pixels[i + 3].R, pixels[i + 3].G, pixels[i + 3].B, lr, lg, lb, dr, dg, db, (int)w3[sel3]);
                }

                return sse;
            }
        }

        /// <summary>C++ <c>bc7f::eval_weights_mode4_2bit_rgb</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode4_2bit_rgb</c>.</summary>
        public static void EvalWeightsMode4_2BitRgb(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights0,
            int lr, int lg, int lb,
            int hr, int hg, int hb)
        {
            Debug.Assert(pixels.Length >= 16 && weights0.Length >= 16);
            unchecked
            {
                lr = (int)From5((uint)lr);
                lg = (int)From5((uint)lg);
                lb = (int)From5((uint)lb);
                hr = (int)From5((uint)hr);
                hg = (int)From5((uint)hg);
                hb = (int)From5((uint)hb);

                int dr = hr - lr;
                int dg = hg - lg;
                int db = hb - lb;

                float f = (float)(3.0f / ((float)((float)(dr * dr + dg * dg + db * db) + 0.00000125f)));
                int sofs = lr * dr + lg * dg + lb * db;

                for (int i = 0; i < 16; i += 4)
                {
                    int sel0 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i].R * dr + (int)pixels[i].G * dg + (int)pixels[i].B * db - sofs) * f) + 0.5f));
                    int sel1 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 1].R * dr + (int)pixels[i + 1].G * dg + (int)pixels[i + 1].B * db - sofs) * f) + 0.5f));
                    int sel2 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 2].R * dr + (int)pixels[i + 2].G * dg + (int)pixels[i + 2].B * db - sofs) * f) + 0.5f));
                    int sel3 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 3].R * dr + (int)pixels[i + 3].G * dg + (int)pixels[i + 3].B * db - sofs) * f) + 0.5f));

                    if ((uint)sel0 > 3u) sel0 = (~sel0 >> 31) & 3;
                    if ((uint)sel1 > 3u) sel1 = (~sel1 >> 31) & 3;
                    if ((uint)sel2 > 3u) sel2 = (~sel2 >> 31) & 3;
                    if ((uint)sel3 > 3u) sel3 = (~sel3 >> 31) & 3;

                    weights0[i] = (byte)sel0;
                    weights0[i + 1] = (byte)sel1;
                    weights0[i + 2] = (byte)sel2;
                    weights0[i + 3] = (byte)sel3;
                }
            }
        }

        /// <summary>C++ <c>bc7f::eval_weights_mode4_2bit_rgb_sse</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode4_2bit_rgb_sse</c>.</summary>
        public static uint EvalWeightsMode4_2BitRgbSse(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights0,
            int lr, int lg, int lb,
            int hr, int hg, int hb)
        {
            Debug.Assert(pixels.Length >= 16 && weights0.Length >= 16);
            unchecked
            {
                lr = (int)From5((uint)lr);
                lg = (int)From5((uint)lg);
                lb = (int)From5((uint)lb);
                hr = (int)From5((uint)hr);
                hg = (int)From5((uint)hg);
                hb = (int)From5((uint)hb);

                int dr = hr - lr;
                int dg = hg - lg;
                int db = hb - lb;

                float f = (float)(3.0f / ((float)((float)(dr * dr + dg * dg + db * db) + 0.00000125f)));
                int sofs = lr * dr + lg * dg + lb * db;

                uint sse = 0u;
                uint[] w2 = Bc7Tables.s_bc7Weights2;

                for (int i = 0; i < 16; i += 4)
                {
                    int sel0 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i].R * dr + (int)pixels[i].G * dg + (int)pixels[i].B * db - sofs) * f) + 0.5f));
                    int sel1 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 1].R * dr + (int)pixels[i + 1].G * dg + (int)pixels[i + 1].B * db - sofs) * f) + 0.5f));
                    int sel2 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 2].R * dr + (int)pixels[i + 2].G * dg + (int)pixels[i + 2].B * db - sofs) * f) + 0.5f));
                    int sel3 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 3].R * dr + (int)pixels[i + 3].G * dg + (int)pixels[i + 3].B * db - sofs) * f) + 0.5f));

                    if ((uint)sel0 > 3u) sel0 = (~sel0 >> 31) & 3;
                    if ((uint)sel1 > 3u) sel1 = (~sel1 >> 31) & 3;
                    if ((uint)sel2 > 3u) sel2 = (~sel2 >> 31) & 3;
                    if ((uint)sel3 > 3u) sel3 = (~sel3 >> 31) & 3;

                    weights0[i] = (byte)sel0;
                    weights0[i + 1] = (byte)sel1;
                    weights0[i + 2] = (byte)sel2;
                    weights0[i + 3] = (byte)sel3;

                    sse += Bc7Sse3(pixels[i].R, pixels[i].G, pixels[i].B, lr, lg, lb, dr, dg, db, (int)w2[sel0]);
                    sse += Bc7Sse3(pixels[i + 1].R, pixels[i + 1].G, pixels[i + 1].B, lr, lg, lb, dr, dg, db, (int)w2[sel1]);
                    sse += Bc7Sse3(pixels[i + 2].R, pixels[i + 2].G, pixels[i + 2].B, lr, lg, lb, dr, dg, db, (int)w2[sel2]);
                    sse += Bc7Sse3(pixels[i + 3].R, pixels[i + 3].G, pixels[i + 3].B, lr, lg, lb, dr, dg, db, (int)w2[sel3]);
                }

                return sse;
            }
        }

        /// <summary>C++ <c>bc7f::eval_weights_mode4_2bit_a</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode4_2bit_a</c>.</summary>
        public static void EvalWeightsMode4_2BitA(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights1,
            int la, int ha)
        {
            Debug.Assert(pixels.Length >= 16 && weights1.Length >= 16);
            unchecked
            {
                la = (int)From6((uint)la);
                ha = (int)From6((uint)ha);

                int da = ha - la;
                float f = (float)(3.0f / ((float)((float)da + 0.00000125f)));

                for (int i = 0; i < 16; i += 4)
                {
                    int sel0 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i].A - la) * f) + 0.5f));
                    int sel1 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 1].A - la) * f) + 0.5f));
                    int sel2 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 2].A - la) * f) + 0.5f));
                    int sel3 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 3].A - la) * f) + 0.5f));

                    if ((uint)sel0 > 3u) sel0 = (~sel0 >> 31) & 3;
                    if ((uint)sel1 > 3u) sel1 = (~sel1 >> 31) & 3;
                    if ((uint)sel2 > 3u) sel2 = (~sel2 >> 31) & 3;
                    if ((uint)sel3 > 3u) sel3 = (~sel3 >> 31) & 3;

                    weights1[i] = (byte)sel0;
                    weights1[i + 1] = (byte)sel1;
                    weights1[i + 2] = (byte)sel2;
                    weights1[i + 3] = (byte)sel3;
                }
            }
        }

        /// <summary>C++ <c>bc7f::eval_weights_mode4_2bit_a_sse</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode4_2bit_a_sse</c>.</summary>
        public static uint EvalWeightsMode4_2BitASse(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights1,
            int la, int ha)
        {
            Debug.Assert(pixels.Length >= 16 && weights1.Length >= 16);
            unchecked
            {
                la = (int)From6((uint)la);
                ha = (int)From6((uint)ha);

                int da = ha - la;
                float f = (float)(3.0f / ((float)((float)da + 0.00000125f)));

                uint sse = 0u;
                uint[] w2 = Bc7Tables.s_bc7Weights2;

                for (int i = 0; i < 16; i += 4)
                {
                    int sel0 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i].A - la) * f) + 0.5f));
                    int sel1 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 1].A - la) * f) + 0.5f));
                    int sel2 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 2].A - la) * f) + 0.5f));
                    int sel3 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 3].A - la) * f) + 0.5f));

                    if ((uint)sel0 > 3u) sel0 = (~sel0 >> 31) & 3;
                    if ((uint)sel1 > 3u) sel1 = (~sel1 >> 31) & 3;
                    if ((uint)sel2 > 3u) sel2 = (~sel2 >> 31) & 3;
                    if ((uint)sel3 > 3u) sel3 = (~sel3 >> 31) & 3;

                    weights1[i] = (byte)sel0;
                    weights1[i + 1] = (byte)sel1;
                    weights1[i + 2] = (byte)sel2;
                    weights1[i + 3] = (byte)sel3;

                    sse += Bc7Sse1(pixels[i].A, la, da, (int)w2[sel0]);
                    sse += Bc7Sse1(pixels[i + 1].A, la, da, (int)w2[sel1]);
                    sse += Bc7Sse1(pixels[i + 2].A, la, da, (int)w2[sel2]);
                    sse += Bc7Sse1(pixels[i + 3].A, la, da, (int)w2[sel3]);
                }

                return sse;
            }
        }

        /// <summary>C++ <c>bc7f::eval_weights_mode4_3bit_a</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode4_3bit_a</c>.</summary>
        public static void EvalWeightsMode4_3BitA(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights1,
            int la, int ha)
        {
            Debug.Assert(pixels.Length >= 16 && weights1.Length >= 16);
            unchecked
            {
                la = (int)From6((uint)la);
                ha = (int)From6((uint)ha);

                int da = ha - la;
                float f = (float)(7.0f / ((float)((float)da + 0.00000125f)));

                for (int i = 0; i < 16; i += 4)
                {
                    int sel0 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i].A - la) * f) + 0.5f));
                    int sel1 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 1].A - la) * f) + 0.5f));
                    int sel2 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 2].A - la) * f) + 0.5f));
                    int sel3 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 3].A - la) * f) + 0.5f));

                    if ((uint)sel0 > 7u) sel0 = (~sel0 >> 31) & 7;
                    if ((uint)sel1 > 7u) sel1 = (~sel1 >> 31) & 7;
                    if ((uint)sel2 > 7u) sel2 = (~sel2 >> 31) & 7;
                    if ((uint)sel3 > 7u) sel3 = (~sel3 >> 31) & 7;

                    weights1[i] = (byte)sel0;
                    weights1[i + 1] = (byte)sel1;
                    weights1[i + 2] = (byte)sel2;
                    weights1[i + 3] = (byte)sel3;
                }
            }
        }

        /// <summary>C++ <c>bc7f::eval_weights_mode4_3bit_a_sse</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode4_3bit_a_sse</c>.</summary>
        public static uint EvalWeightsMode4_3BitASse(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights1,
            int la, int ha)
        {
            Debug.Assert(pixels.Length >= 16 && weights1.Length >= 16);
            unchecked
            {
                la = (int)From6((uint)la);
                ha = (int)From6((uint)ha);

                int da = ha - la;
                float f = (float)(7.0f / ((float)((float)da + 0.00000125f)));

                uint sse = 0u;
                uint[] w3 = Bc7Tables.s_bc7Weights3;

                for (int i = 0; i < 16; i += 4)
                {
                    int sel0 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i].A - la) * f) + 0.5f));
                    int sel1 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 1].A - la) * f) + 0.5f));
                    int sel2 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 2].A - la) * f) + 0.5f));
                    int sel3 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 3].A - la) * f) + 0.5f));

                    if ((uint)sel0 > 7u) sel0 = (~sel0 >> 31) & 7;
                    if ((uint)sel1 > 7u) sel1 = (~sel1 >> 31) & 7;
                    if ((uint)sel2 > 7u) sel2 = (~sel2 >> 31) & 7;
                    if ((uint)sel3 > 7u) sel3 = (~sel3 >> 31) & 7;

                    weights1[i] = (byte)sel0;
                    weights1[i + 1] = (byte)sel1;
                    weights1[i + 2] = (byte)sel2;
                    weights1[i + 3] = (byte)sel3;

                    sse += Bc7Sse1(pixels[i].A, la, da, (int)w3[sel0]);
                    sse += Bc7Sse1(pixels[i + 1].A, la, da, (int)w3[sel1]);
                    sse += Bc7Sse1(pixels[i + 2].A, la, da, (int)w3[sel2]);
                    sse += Bc7Sse1(pixels[i + 3].A, la, da, (int)w3[sel3]);
                }

                return sse;
            }
        }

        /// <summary>C++ <c>bc7f::eval_weights_mode5_2bit_rgb</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode5_2bit_rgb</c>.</summary>
        public static void EvalWeightsMode5_2BitRgb(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights0,
            int lr, int lg, int lb,
            int hr, int hg, int hb)
        {
            Debug.Assert(pixels.Length >= 16 && weights0.Length >= 16);
            unchecked
            {
                lr = (int)From7((uint)lr);
                lg = (int)From7((uint)lg);
                lb = (int)From7((uint)lb);
                hr = (int)From7((uint)hr);
                hg = (int)From7((uint)hg);
                hb = (int)From7((uint)hb);

                int dr = hr - lr;
                int dg = hg - lg;
                int db = hb - lb;

                float f = (float)(3.0f / ((float)((float)(dr * dr + dg * dg + db * db) + 0.00000125f)));
                int sofs = lr * dr + lg * dg + lb * db;

                for (int i = 0; i < 16; i += 4)
                {
                    int sel0 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i].R * dr + (int)pixels[i].G * dg + (int)pixels[i].B * db - sofs) * f) + 0.5f));
                    int sel1 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 1].R * dr + (int)pixels[i + 1].G * dg + (int)pixels[i + 1].B * db - sofs) * f) + 0.5f));
                    int sel2 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 2].R * dr + (int)pixels[i + 2].G * dg + (int)pixels[i + 2].B * db - sofs) * f) + 0.5f));
                    int sel3 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 3].R * dr + (int)pixels[i + 3].G * dg + (int)pixels[i + 3].B * db - sofs) * f) + 0.5f));

                    if ((uint)sel0 > 3u) sel0 = (~sel0 >> 31) & 3;
                    if ((uint)sel1 > 3u) sel1 = (~sel1 >> 31) & 3;
                    if ((uint)sel2 > 3u) sel2 = (~sel2 >> 31) & 3;
                    if ((uint)sel3 > 3u) sel3 = (~sel3 >> 31) & 3;

                    weights0[i] = (byte)sel0;
                    weights0[i + 1] = (byte)sel1;
                    weights0[i + 2] = (byte)sel2;
                    weights0[i + 3] = (byte)sel3;
                }
            }
        }

        /// <summary>C++ <c>bc7f::eval_weights_mode5_2bit_rgb_sse</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode5_2bit_rgb_sse</c>.</summary>
        public static uint EvalWeightsMode5_2BitRgbSse(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights0,
            int lr, int lg, int lb,
            int hr, int hg, int hb)
        {
            Debug.Assert(pixels.Length >= 16 && weights0.Length >= 16);
            unchecked
            {
                lr = (int)From7((uint)lr);
                lg = (int)From7((uint)lg);
                lb = (int)From7((uint)lb);
                hr = (int)From7((uint)hr);
                hg = (int)From7((uint)hg);
                hb = (int)From7((uint)hb);

                int dr = hr - lr;
                int dg = hg - lg;
                int db = hb - lb;

                float f = (float)(3.0f / ((float)((float)(dr * dr + dg * dg + db * db) + 0.00000125f)));
                int sofs = lr * dr + lg * dg + lb * db;

                uint sse = 0u;
                uint[] w2 = Bc7Tables.s_bc7Weights2;

                for (int i = 0; i < 16; i += 4)
                {
                    int sel0 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i].R * dr + (int)pixels[i].G * dg + (int)pixels[i].B * db - sofs) * f) + 0.5f));
                    int sel1 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 1].R * dr + (int)pixels[i + 1].G * dg + (int)pixels[i + 1].B * db - sofs) * f) + 0.5f));
                    int sel2 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 2].R * dr + (int)pixels[i + 2].G * dg + (int)pixels[i + 2].B * db - sofs) * f) + 0.5f));
                    int sel3 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 3].R * dr + (int)pixels[i + 3].G * dg + (int)pixels[i + 3].B * db - sofs) * f) + 0.5f));

                    if ((uint)sel0 > 3u) sel0 = (~sel0 >> 31) & 3;
                    if ((uint)sel1 > 3u) sel1 = (~sel1 >> 31) & 3;
                    if ((uint)sel2 > 3u) sel2 = (~sel2 >> 31) & 3;
                    if ((uint)sel3 > 3u) sel3 = (~sel3 >> 31) & 3;

                    weights0[i] = (byte)sel0;
                    weights0[i + 1] = (byte)sel1;
                    weights0[i + 2] = (byte)sel2;
                    weights0[i + 3] = (byte)sel3;

                    sse += Bc7Sse3(pixels[i].R, pixels[i].G, pixels[i].B, lr, lg, lb, dr, dg, db, (int)w2[sel0]);
                    sse += Bc7Sse3(pixels[i + 1].R, pixels[i + 1].G, pixels[i + 1].B, lr, lg, lb, dr, dg, db, (int)w2[sel1]);
                    sse += Bc7Sse3(pixels[i + 2].R, pixels[i + 2].G, pixels[i + 2].B, lr, lg, lb, dr, dg, db, (int)w2[sel2]);
                    sse += Bc7Sse3(pixels[i + 3].R, pixels[i + 3].G, pixels[i + 3].B, lr, lg, lb, dr, dg, db, (int)w2[sel3]);
                }

                return sse;
            }
        }

        /// <summary>C++ <c>bc7f::eval_weights_mode5_2bit_a</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode5_2bit_a</c>.</summary>
        public static void EvalWeightsMode5_2BitA(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights1,
            int la, int ha)
        {
            Debug.Assert(pixels.Length >= 16 && weights1.Length >= 16);
            Debug.Assert(la >= 0 && la <= 255 && ha >= 0 && ha <= 255);
            unchecked
            {
                int da = ha - la;
                float f = (float)(3.0f / ((float)((float)da + 0.00000125f)));

                for (int i = 0; i < 16; i += 4)
                {
                    int sel0 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i].A - la) * f) + 0.5f));
                    int sel1 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 1].A - la) * f) + 0.5f));
                    int sel2 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 2].A - la) * f) + 0.5f));
                    int sel3 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 3].A - la) * f) + 0.5f));

                    if ((uint)sel0 > 3u) sel0 = (~sel0 >> 31) & 3;
                    if ((uint)sel1 > 3u) sel1 = (~sel1 >> 31) & 3;
                    if ((uint)sel2 > 3u) sel2 = (~sel2 >> 31) & 3;
                    if ((uint)sel3 > 3u) sel3 = (~sel3 >> 31) & 3;

                    weights1[i] = (byte)sel0;
                    weights1[i + 1] = (byte)sel1;
                    weights1[i + 2] = (byte)sel2;
                    weights1[i + 3] = (byte)sel3;
                }
            }
        }

        /// <summary>C++ <c>bc7f::eval_weights_mode5_2bit_a_sse</c> (basisu_transcoder.cpp) | Rust: <c>eval_weights_mode5_2bit_a_sse</c>.</summary>
        public static uint EvalWeightsMode5_2BitASse(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights1,
            int la, int ha)
        {
            Debug.Assert(pixels.Length >= 16 && weights1.Length >= 16);
            Debug.Assert(la >= 0 && la <= 255 && ha >= 0 && ha <= 255);
            unchecked
            {
                int da = ha - la;
                float f = (float)(3.0f / ((float)((float)da + 0.00000125f)));

                uint sse = 0u;
                uint[] w2 = Bc7Tables.s_bc7Weights2;

                for (int i = 0; i < 16; i += 4)
                {
                    int sel0 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i].A - la) * f) + 0.5f));
                    int sel1 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 1].A - la) * f) + 0.5f));
                    int sel2 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 2].A - la) * f) + 0.5f));
                    int sel3 = DetOps.F32ToI32Sat((float)((float)((float)((int)pixels[i + 3].A - la) * f) + 0.5f));

                    if ((uint)sel0 > 3u) sel0 = (~sel0 >> 31) & 3;
                    if ((uint)sel1 > 3u) sel1 = (~sel1 >> 31) & 3;
                    if ((uint)sel2 > 3u) sel2 = (~sel2 >> 31) & 3;
                    if ((uint)sel3 > 3u) sel3 = (~sel3 >> 31) & 3;

                    weights1[i] = (byte)sel0;
                    weights1[i + 1] = (byte)sel1;
                    weights1[i + 2] = (byte)sel2;
                    weights1[i + 3] = (byte)sel3;

                    sse += Bc7Sse1(pixels[i].A, la, da, (int)w2[sel0]);
                    sse += Bc7Sse1(pixels[i + 1].A, la, da, (int)w2[sel1]);
                    sse += Bc7Sse1(pixels[i + 2].A, la, da, (int)w2[sel2]);
                    sse += Bc7Sse1(pixels[i + 3].A, la, da, (int)w2[sel3]);
                }

                return sse;
            }
        }

        // =====================================================================
        // Analytical quantization SSE estimation, PCA 3D/4D, slam-to-line & calc_sse
        // (basisu_transcoder.cpp)
        // =====================================================================

        /// <summary>
        /// C++ <c>bc7f::analytical_quant_est_sse</c> (multi-channel, basisu_transcoder.cpp)
        /// | Rust: <c>analytical_quant_est_sse</c>.
        /// Pass <see cref="ReadOnlySpan{T}.Empty"/> (or <c>default</c>) for <paramref name="spanWeights"/> to weight all channels by 1.0.
        /// </summary>
        public static float AnalyticalQuantEstSse(
            int eLevels,
            int wLevels,
            int numChans,
            ReadOnlySpan<int> spans,
            ReadOnlySpan<float> spanWeights,
            float endpointWeightScale,
            int numPixels)
        {
            Debug.Assert(eLevels >= 2 && eLevels <= 256 && wLevels >= 2 && numChans != 0);
            Debug.Assert(numChans <= 4);

            float dep = (float)(1.0f / (float)(eLevels - 1));
            float dw = (float)(1.0f / (float)(wLevels - 1));

            float n = (float)wLevels;
            float abSum = (float)(((float)((float)(2.0f * n) - 1.0f)) / ((float)(3.0f * ((float)(n - 1.0f)))));

            float pixelSse = eLevels == 256
                ? 0.0f
                : (float)((float)((float)(((float)(dep * dep)) * ((float)((float)((1.0f / 12.0f) * abSum) * (255.0f * 255.0f)))) * (float)numChans) * endpointWeightScale);

            float k = (float)(((float)(dw * dw)) * (1.0f / 12.0f));
            int loopChans = Math.Min(ClampI(numChans, 0, 4), spans.Length);
            bool hasWeights = !spanWeights.IsEmpty;
            unchecked
            {
                for (int i = 0; i < loopChans; i++)
                {
                    int sp = spans[i];
                    pixelSse = (float)(pixelSse + (float)((float)(k * (float)(sp * sp)) * (hasWeights ? spanWeights[i] : 1.0f)));
                }
            }

            return (float)(pixelSse * (float)numPixels);
        }

        /// <summary>
        /// C++ <c>bc7f::analytical_quant_est_sse</c> (single channel, basisu_transcoder.cpp)
        /// | Rust: <c>analytical_quant_est_sse_1</c>.
        /// </summary>
        public static float AnalyticalQuantEstSse1(
            int eLevels,
            int wLevels,
            int span,
            float spanWeight,
            float endpointWeightScale,
            int numPixels)
        {
            Debug.Assert(eLevels >= 2 && eLevels <= 256 && wLevels >= 2);

            float dep = (float)(1.0f / (float)(eLevels - 1));
            float dw = (float)(1.0f / (float)(wLevels - 1));

            float n = (float)wLevels;
            float abSum = (float)(((float)((float)(2.0f * n) - 1.0f)) / ((float)(3.0f * ((float)(n - 1.0f)))));

            float pixelSse = eLevels == 256
                ? 0.0f
                : (float)((float)(((float)(dep * dep)) * ((float)((float)((1.0f / 12.0f) * abSum) * (255.0f * 255.0f)))) * endpointWeightScale);

            pixelSse = (float)(pixelSse + (float)((float)((float)(((float)(dw * dw)) * (1.0f / 12.0f)) * (float)unchecked(span * span)) * spanWeight));

            return (float)(pixelSse * (float)numPixels);
        }

        /// <summary>
        /// C++ <c>bc7f::compute_pca_3d_fallback</c>: cold out-of-line column-seed fallback for <see cref="ComputePca3D"/>
        /// | Rust: <c>compute_pca_3d_fallback</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.NoInlining)]
        public static void ComputePca3DFallback(
            float s0, float s1, float s2, float s3, float s4, float s5,
            float trS,
            ref float vx, ref float vy, ref float vz,
            ref float nt, ref float dot)
        {
            float bestLam = nt > SMALL_FLOAT_VAL ? (float)(dot / nt) : 0.0f;
            for (int col = 0; col < 3; col++)
            {
                float cdiag;
                float cx;
                float cy;
                float cz;
                if (col == 0)
                {
                    cdiag = s0; cx = s0; cy = s1; cz = s2;
                }
                else if (col == 1)
                {
                    cdiag = s3; cx = s1; cy = s3; cz = s4;
                }
                else
                {
                    cdiag = s5; cx = s2; cy = s4; cz = s5;
                }

                if (cdiag <= SMALL_FLOAT_VAL)
                    continue;

                float cMax = MaximumF3((float)MathF.Abs(cx), (float)MathF.Abs(cy), (float)MathF.Abs(cz));
                if (cMax <= SMALL_FLOAT_VAL)
                    continue;

                float invC = (float)(1.0f / cMax);
                cx = (float)(cx * invC);
                cy = (float)(cy * invC);
                cz = (float)(cz * invC);

                float cNt = 0.0f;
                float cDot = 0.0f;
                for (int pair = 0; pair < 3; pair++)
                {
                    float tx = (float)((float)((float)(s0 * cx) + (float)(s1 * cy)) + (float)(s2 * cz));
                    float ty = (float)((float)((float)(s1 * cx) + (float)(s3 * cy)) + (float)(s4 * cz));
                    float tz = (float)((float)((float)(s2 * cx) + (float)(s4 * cy)) + (float)(s5 * cz));

                    float nx = (float)((float)((float)(s0 * tx) + (float)(s1 * ty)) + (float)(s2 * tz));
                    float ny = (float)((float)((float)(s1 * tx) + (float)(s3 * ty)) + (float)(s4 * tz));
                    float nz = (float)((float)((float)(s2 * tx) + (float)(s4 * ty)) + (float)(s5 * tz));

                    cNt = (float)((float)((float)(tx * tx) + (float)(ty * ty)) + (float)(tz * tz));
                    float cNv = (float)((float)((float)(nx * nx) + (float)(ny * ny)) + (float)(nz * nz));
                    cDot = (float)((float)((float)(tx * nx) + (float)(ty * ny)) + (float)(tz * nz));

                    float maxV = MaximumF3((float)MathF.Abs(nx), (float)MathF.Abs(ny), (float)MathF.Abs(nz));
                    if (maxV > SMALL_FLOAT_VAL)
                    {
                        float invM = (float)(1.0f / maxV);
                        cx = (float)(nx * invM);
                        cy = (float)(ny * invM);
                        cz = (float)(nz * invM);
                    }
                    else
                    {
                        break;
                    }

                    float convThresh = cDot >= (float)((float)(0.60f * trS) * cNt) ? 0.999f : 0.99f;
                    if ((float)(cDot * cDot) >= (float)((float)(convThresh * cNt) * cNv))
                        break;
                }

                float reqRatio = cDot >= (float)((float)(0.55f * trS) * cNt) ? 1.0001f : 1.25f;
                if (cNt > SMALL_FLOAT_VAL && cDot > (float)((float)(bestLam * cNt) * reqRatio))
                {
                    bestLam = (float)(cDot / cNt);
                    vx = cx;
                    vy = cy;
                    vz = cz;
                    nt = cNt;
                    dot = cDot;
                }
            }
        }

        /// <summary>
        /// C++ <c>bc7f::compute_pca_3d</c>: fast unified adaptive 3D PCA from symmetric unnormalized covariance
        /// <c>cov = [rr, rg, rb, gg, gb, bb]</c> | Rust: <c>compute_pca_3d</c>.
        /// Pass non-empty <paramref name="outSplit"/> (length &gt;= 3) to request the 2-subset split vector
        /// (note: requesting <paramref name="outSplit"/> affects early convergence exit, matching C++/Rust).
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool ComputePca3D(
            ReadOnlySpan<float> cov,
            out float outXr,
            out float outXg,
            out float outXb,
            out float outSlamSse,
            out float outOrthoRatio,
            Span<float> outSplit = default)
        {
            Debug.Assert(cov.Length >= 6);
            bool wantSplit = !outSplit.IsEmpty;
            Debug.Assert(!wantSplit || outSplit.Length >= 3);

            float c0 = cov[0], c1 = cov[1], c2 = cov[2];
            float c3 = cov[3], c4 = cov[4], c5 = cov[5];
            float totalVar = (float)((float)(c0 + c3) + c5);
            float bestDiag = MaximumF3(c0, c3, c5);

            if (bestDiag <= SMALL_FLOAT_VAL)
            {
                outXr = 0.0f;
                outXg = 0.0f;
                outXb = 0.0f;
                outSlamSse = 0.0f;
                outOrthoRatio = 0.0f;
                if (wantSplit)
                {
                    outSplit[0] = 0.0f;
                    outSplit[1] = 0.0f;
                    outSplit[2] = 0.0f;
                }
                return false;
            }

            float invS = (float)(1.0f / bestDiag);
            float s0 = (float)(c0 * invS), s1 = (float)(c1 * invS), s2 = (float)(c2 * invS);
            float s3 = (float)(c3 * invS), s4 = (float)(c4 * invS), s5 = (float)(c5 * invS);
            float trS = (float)(totalVar * invS);

            float vx = s0, vy = s3, vz = s5;

            float splitX = 0.0f, splitY = 0.0f, splitZ = 0.0f, splitNt = 0.0f;
            float nt = 0.0f, dot = 0.0f;
            for (int pair = 0; pair < 4; pair++)
            {
                float tx = (float)((float)((float)(s0 * vx) + (float)(s1 * vy)) + (float)(s2 * vz));
                float ty = (float)((float)((float)(s1 * vx) + (float)(s3 * vy)) + (float)(s4 * vz));
                float tz = (float)((float)((float)(s2 * vx) + (float)(s4 * vy)) + (float)(s5 * vz));

                float nx = (float)((float)((float)(s0 * tx) + (float)(s1 * ty)) + (float)(s2 * tz));
                float ny = (float)((float)((float)(s1 * tx) + (float)(s3 * ty)) + (float)(s4 * tz));
                float nz = (float)((float)((float)(s2 * tx) + (float)(s4 * ty)) + (float)(s5 * tz));

                nt = (float)((float)((float)(tx * tx) + (float)(ty * ty)) + (float)(tz * tz));
                if (pair == 0)
                {
                    splitX = tx;
                    splitY = ty;
                    splitZ = tz;
                    splitNt = nt;
                }

                float nv = (float)((float)((float)(nx * nx) + (float)(ny * ny)) + (float)(nz * nz));
                dot = (float)((float)((float)(tx * nx) + (float)(ty * ny)) + (float)(tz * nz));

                float maxV = MaximumF3((float)MathF.Abs(nx), (float)MathF.Abs(ny), (float)MathF.Abs(nz));
                if (maxV > SMALL_FLOAT_VAL)
                {
                    float invM = (float)(1.0f / maxV);
                    vx = (float)(nx * invM);
                    vy = (float)(ny * invM);
                    vz = (float)(nz * invM);
                }
                else
                {
                    break;
                }

                bool clearDom = dot >= (float)((float)(0.60f * trS) * nt);
                float convThresh = clearDom ? 0.999f : 0.99f;
                if ((float)(dot * dot) >= (float)((float)(convThresh * nt) * nv) && (!wantSplit || pair >= 1 || clearDom))
                    break;
            }

            if (nt <= SMALL_FLOAT_VAL || dot < (float)((float)(0.5f * trS) * nt))
            {
                ComputePca3DFallback(s0, s1, s2, s3, s4, s5, trS, ref vx, ref vy, ref vz, ref nt, ref dot);
            }

            if (nt <= SMALL_FLOAT_VAL)
            {
                outXr = 0.0f;
                outXg = 0.0f;
                outXb = 0.0f;
                outSlamSse = 0.0f;
                outOrthoRatio = 0.0f;
                if (wantSplit)
                {
                    outSplit[0] = 0.0f;
                    outSplit[1] = 0.0f;
                    outSplit[2] = 0.0f;
                }
                return false;
            }

            outXr = vx;
            outXg = vy;
            outXb = vz;

            if (wantSplit)
            {
                if (splitNt > SMALL_FLOAT_VAL)
                {
                    outSplit[0] = splitX;
                    outSplit[1] = splitY;
                    outSplit[2] = splitZ;
                }
                else
                {
                    outSplit[0] = vx;
                    outSplit[1] = vy;
                    outSplit[2] = vz;
                }
            }

            float principalVar = (float)(((float)(dot / nt)) * bestDiag);
            float orthoVar = MaximumF2(0.0f, (float)(totalVar - principalVar));
            outSlamSse = orthoVar;
            outOrthoRatio = totalVar > SMALL_FLOAT_VAL ? (float)(orthoVar / totalVar) : 0.0f;
            return true;
        }

        /// <summary>
        /// C++ <c>bc7f::compute_pca_4d_fallback</c>: cold out-of-line column-seed fallback for <see cref="ComputePca4D"/>
        /// | Rust: <c>compute_pca_4d_fallback</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.NoInlining)]
        public static void ComputePca4DFallback(
            float s0, float s1, float s2, float s3,
            float s4, float s5, float s6,
            float s7, float s8, float s9,
            float trS,
            ref float vx, ref float vy, ref float vz, ref float vw,
            ref float nt, ref float dot)
        {
            float bestLam = nt > SMALL_FLOAT_VAL ? (float)(dot / nt) : 0.0f;
            for (int col = 0; col < 4; col++)
            {
                float cdiag;
                float cx;
                float cy;
                float cz;
                float cw;
                if (col == 0)
                {
                    cdiag = s0; cx = s0; cy = s1; cz = s2; cw = s3;
                }
                else if (col == 1)
                {
                    cdiag = s4; cx = s1; cy = s4; cz = s5; cw = s6;
                }
                else if (col == 2)
                {
                    cdiag = s7; cx = s2; cy = s5; cz = s7; cw = s8;
                }
                else
                {
                    cdiag = s9; cx = s3; cy = s6; cz = s8; cw = s9;
                }

                if (cdiag <= SMALL_FLOAT_VAL)
                    continue;

                float cMax = MaximumF4((float)MathF.Abs(cx), (float)MathF.Abs(cy), (float)MathF.Abs(cz), (float)MathF.Abs(cw));
                if (cMax <= SMALL_FLOAT_VAL)
                    continue;

                float invC = (float)(1.0f / cMax);
                cx = (float)(cx * invC);
                cy = (float)(cy * invC);
                cz = (float)(cz * invC);
                cw = (float)(cw * invC);

                float cNt = 0.0f;
                float cDot = 0.0f;
                for (int pair = 0; pair < 3; pair++)
                {
                    float tx = (float)((float)((float)((float)(s0 * cx) + (float)(s1 * cy)) + (float)(s2 * cz)) + (float)(s3 * cw));
                    float ty = (float)((float)((float)((float)(s1 * cx) + (float)(s4 * cy)) + (float)(s5 * cz)) + (float)(s6 * cw));
                    float tz = (float)((float)((float)((float)(s2 * cx) + (float)(s5 * cy)) + (float)(s7 * cz)) + (float)(s8 * cw));
                    float tw = (float)((float)((float)((float)(s3 * cx) + (float)(s6 * cy)) + (float)(s8 * cz)) + (float)(s9 * cw));

                    float nx = (float)((float)((float)((float)(s0 * tx) + (float)(s1 * ty)) + (float)(s2 * tz)) + (float)(s3 * tw));
                    float ny = (float)((float)((float)((float)(s1 * tx) + (float)(s4 * ty)) + (float)(s5 * tz)) + (float)(s6 * tw));
                    float nz = (float)((float)((float)((float)(s2 * tx) + (float)(s5 * ty)) + (float)(s7 * tz)) + (float)(s8 * tw));
                    float nw = (float)((float)((float)((float)(s3 * tx) + (float)(s6 * ty)) + (float)(s8 * tz)) + (float)(s9 * tw));

                    cNt = (float)((float)((float)((float)(tx * tx) + (float)(ty * ty)) + (float)(tz * tz)) + (float)(tw * tw));
                    float cNv = (float)((float)((float)((float)(nx * nx) + (float)(ny * ny)) + (float)(nz * nz)) + (float)(nw * nw));
                    cDot = (float)((float)((float)((float)(tx * nx) + (float)(ty * ny)) + (float)(tz * nz)) + (float)(tw * nw));

                    float maxV = MaximumF4((float)MathF.Abs(nx), (float)MathF.Abs(ny), (float)MathF.Abs(nz), (float)MathF.Abs(nw));
                    if (maxV > SMALL_FLOAT_VAL)
                    {
                        float invM = (float)(1.0f / maxV);
                        cx = (float)(nx * invM);
                        cy = (float)(ny * invM);
                        cz = (float)(nz * invM);
                        cw = (float)(nw * invM);
                    }
                    else
                    {
                        break;
                    }

                    float convThresh = cDot >= (float)((float)(0.60f * trS) * cNt) ? 0.999f : 0.99f;
                    if ((float)(cDot * cDot) >= (float)((float)(convThresh * cNt) * cNv))
                        break;
                }

                float reqRatio = cDot >= (float)((float)(0.55f * trS) * cNt) ? 1.0001f : 1.25f;
                if (cNt > SMALL_FLOAT_VAL && cDot > (float)((float)(bestLam * cNt) * reqRatio))
                {
                    bestLam = (float)(cDot / cNt);
                    vx = cx;
                    vy = cy;
                    vz = cz;
                    vw = cw;
                    nt = cNt;
                    dot = cDot;
                }
            }
        }

        /// <summary>
        /// C++ <c>bc7f::compute_pca_4d</c>: fast unified adaptive 4D PCA from symmetric unnormalized covariance
        /// <c>cov = [rr, rg, rb, ra, gg, gb, ga, bb, ba, aa]</c> | Rust: <c>compute_pca_4d</c>.
        /// Pass non-empty <paramref name="outSplit"/> (length &gt;= 4) to request the 4D split hyperplane
        /// (note: requesting <paramref name="outSplit"/> affects early convergence exit, matching C++/Rust).
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool ComputePca4D(
            ReadOnlySpan<float> cov,
            out float outXr,
            out float outXg,
            out float outXb,
            out float outXa,
            out float outSlamSse,
            out float outOrthoRatio,
            Span<float> outSplit = default)
        {
            Debug.Assert(cov.Length >= 10);
            bool wantSplit = !outSplit.IsEmpty;
            Debug.Assert(!wantSplit || outSplit.Length >= 4);

            float c0 = cov[0], c1 = cov[1], c2 = cov[2], c3 = cov[3];
            float c4 = cov[4], c5 = cov[5], c6 = cov[6];
            float c7 = cov[7], c8 = cov[8], c9 = cov[9];
            float totalVar = (float)((float)((float)(c0 + c4) + c7) + c9);
            float bestDiag = MaximumF4(c0, c4, c7, c9);

            if (bestDiag <= SMALL_FLOAT_VAL)
            {
                outXr = 0.0f;
                outXg = 0.0f;
                outXb = 0.0f;
                outXa = 0.0f;
                outSlamSse = 0.0f;
                outOrthoRatio = 0.0f;
                if (wantSplit)
                {
                    outSplit[0] = 0.0f;
                    outSplit[1] = 0.0f;
                    outSplit[2] = 0.0f;
                    outSplit[3] = 0.0f;
                }
                return false;
            }

            float invS = (float)(1.0f / bestDiag);
            float s0 = (float)(c0 * invS), s1 = (float)(c1 * invS), s2 = (float)(c2 * invS), s3 = (float)(c3 * invS);
            float s4 = (float)(c4 * invS), s5 = (float)(c5 * invS), s6 = (float)(c6 * invS);
            float s7 = (float)(c7 * invS), s8 = (float)(c8 * invS), s9 = (float)(c9 * invS);
            float trS = (float)(totalVar * invS);

            float vx = s0, vy = s4, vz = s7, vw = s9;

            float splitX = 0.0f, splitY = 0.0f, splitZ = 0.0f, splitW = 0.0f, splitNt = 0.0f;
            float nt = 0.0f, dot = 0.0f;
            for (int pair = 0; pair < 4; pair++)
            {
                float tx = (float)((float)((float)((float)(s0 * vx) + (float)(s1 * vy)) + (float)(s2 * vz)) + (float)(s3 * vw));
                float ty = (float)((float)((float)((float)(s1 * vx) + (float)(s4 * vy)) + (float)(s5 * vz)) + (float)(s6 * vw));
                float tz = (float)((float)((float)((float)(s2 * vx) + (float)(s5 * vy)) + (float)(s7 * vz)) + (float)(s8 * vw));
                float tw = (float)((float)((float)((float)(s3 * vx) + (float)(s6 * vy)) + (float)(s8 * vz)) + (float)(s9 * vw));

                float nx = (float)((float)((float)((float)(s0 * tx) + (float)(s1 * ty)) + (float)(s2 * tz)) + (float)(s3 * tw));
                float ny = (float)((float)((float)((float)(s1 * tx) + (float)(s4 * ty)) + (float)(s5 * tz)) + (float)(s6 * tw));
                float nz = (float)((float)((float)((float)(s2 * tx) + (float)(s5 * ty)) + (float)(s7 * tz)) + (float)(s8 * tw));
                float nw = (float)((float)((float)((float)(s3 * tx) + (float)(s6 * ty)) + (float)(s8 * tz)) + (float)(s9 * tw));

                nt = (float)((float)((float)((float)(tx * tx) + (float)(ty * ty)) + (float)(tz * tz)) + (float)(tw * tw));
                float nv = (float)((float)((float)((float)(nx * nx) + (float)(ny * ny)) + (float)(nz * nz)) + (float)(nw * nw));
                dot = (float)((float)((float)((float)(tx * nx) + (float)(ty * ny)) + (float)(tz * nz)) + (float)(tw * nw));

                float maxV = MaximumF4((float)MathF.Abs(nx), (float)MathF.Abs(ny), (float)MathF.Abs(nz), (float)MathF.Abs(nw));
                if (maxV > SMALL_FLOAT_VAL)
                {
                    float invM = (float)(1.0f / maxV);
                    vx = (float)(nx * invM);
                    vy = (float)(ny * invM);
                    vz = (float)(nz * invM);
                    vw = (float)(nw * invM);
                }
                else
                {
                    break;
                }

                // Cap 4D 2-subset cutting hyperplane at Step 4 (C^4 * diag(C)).
                if (pair <= 1)
                {
                    splitX = vx;
                    splitY = vy;
                    splitZ = vz;
                    splitW = vw;
                    splitNt = nt;
                }

                bool clearDom = dot >= (float)((float)(0.60f * trS) * nt);
                float convThresh = clearDom ? 0.999f : 0.99f;
                if ((float)(dot * dot) >= (float)((float)(convThresh * nt) * nv) && (!wantSplit || pair >= 1))
                    break;
            }

            if (nt <= SMALL_FLOAT_VAL || dot < (float)((float)(0.5f * trS) * nt))
            {
                ComputePca4DFallback(
                    s0, s1, s2, s3, s4, s5, s6, s7, s8, s9, trS,
                    ref vx, ref vy, ref vz, ref vw, ref nt, ref dot);
            }

            if (nt <= SMALL_FLOAT_VAL)
            {
                outXr = 0.0f;
                outXg = 0.0f;
                outXb = 0.0f;
                outXa = 0.0f;
                outSlamSse = 0.0f;
                outOrthoRatio = 0.0f;
                if (wantSplit)
                {
                    outSplit[0] = 0.0f;
                    outSplit[1] = 0.0f;
                    outSplit[2] = 0.0f;
                    outSplit[3] = 0.0f;
                }
                return false;
            }

            outXr = vx;
            outXg = vy;
            outXb = vz;
            outXa = vw;

            if (wantSplit)
            {
                if (splitNt > SMALL_FLOAT_VAL)
                {
                    outSplit[0] = splitX;
                    outSplit[1] = splitY;
                    outSplit[2] = splitZ;
                    outSplit[3] = splitW;
                }
                else
                {
                    outSplit[0] = vx;
                    outSplit[1] = vy;
                    outSplit[2] = vz;
                    outSplit[3] = vw;
                }
            }

            float principalVar = (float)(((float)(dot / nt)) * bestDiag);
            float orthoVar = MaximumF2(0.0f, (float)(totalVar - principalVar));
            outSlamSse = orthoVar;
            outOrthoRatio = totalVar > SMALL_FLOAT_VAL ? (float)(orthoVar / totalVar) : 0.0f;
            return true;
        }

        /// <summary>
        /// C++ <c>bc7f::estimate_slam_to_line_sse_3D</c> (basisu_transcoder.cpp) | Rust: <c>estimate_slam_to_line_sse_3d</c>.
        /// </summary>
        public static float EstimateSlamToLineSse3D(
            ReadOnlySpan<float> cov,
            float xr,
            float yr,
            float zr,
            out float orthoRatio)
        {
            Debug.Assert(cov.Length >= 6);
            float totalVar = (float)((float)(cov[0] + cov[3]) + cov[5]);

            float l = (float)MathF.Sqrt((float)((float)((float)(xr * xr) + (float)(yr * yr)) + (float)(zr * zr)));
            if (l < SMALL_FLOAT_VAL)
            {
                const float v = 0.577350269f;
                xr = v;
                yr = v;
                zr = v;
            }
            else
            {
                l = (float)(1.0f / l);
                xr = (float)(xr * l);
                yr = (float)(yr * l);
                zr = (float)(zr * l);
            }

            float xr2 = (float)((float)((float)(cov[0] * xr) + (float)(cov[1] * yr)) + (float)(cov[2] * zr));
            float xg2 = (float)((float)((float)(cov[1] * xr) + (float)(cov[3] * yr)) + (float)(cov[4] * zr));
            float xb2 = (float)((float)((float)(cov[2] * xr) + (float)(cov[4] * yr)) + (float)(cov[5] * zr));

            float principalAxisVar = (float)((float)((float)(xr2 * xr) + (float)(xg2 * yr)) + (float)(xb2 * zr));
            float d = (float)(totalVar - principalAxisVar);
            float orthoVar = 0.0f > d ? 0.0f : d;

            orthoRatio = totalVar > SMALL_FLOAT_VAL ? (float)(orthoVar / totalVar) : 0.0f;
            return orthoVar;
        }

        /// <summary>
        /// C++ <c>bc7f::estimate_slam_to_line_sse_3D</c> (basisu_transcoder.cpp, <c>pOrtho_ratio == nullptr</c>)
        /// | Rust: <c>estimate_slam_to_line_sse_3d(..., None)</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static float EstimateSlamToLineSse3D(ReadOnlySpan<float> cov, float xr, float yr, float zr) =>
            EstimateSlamToLineSse3D(cov, xr, yr, zr, out _);

        /// <summary>
        /// C++ <c>bc7f::estimate_slam_to_line_sse_4D</c> (basisu_transcoder.cpp) | Rust: <c>estimate_slam_to_line_sse_4d</c>.
        /// </summary>
        public static float EstimateSlamToLineSse4D(
            ReadOnlySpan<float> cov,
            float xr,
            float yr,
            float zr,
            float wr,
            out float orthoRatio)
        {
            Debug.Assert(cov.Length >= 10);
            float totalVar = (float)((float)((float)(cov[0] + cov[4]) + cov[7]) + cov[9]);

            float l = (float)MathF.Sqrt((float)((float)((float)((float)(xr * xr) + (float)(yr * yr)) + (float)(zr * zr)) + (float)(wr * wr)));
            if (l < SMALL_FLOAT_VAL)
            {
                xr = 0.5f;
                yr = 0.5f;
                zr = 0.5f;
                wr = 0.5f;
            }
            else
            {
                l = (float)(1.0f / l);
                xr = (float)(xr * l);
                yr = (float)(yr * l);
                zr = (float)(zr * l);
                wr = (float)(wr * l);
            }

            float xr2 = (float)((float)((float)((float)(cov[0] * xr) + (float)(cov[1] * yr)) + (float)(cov[2] * zr)) + (float)(cov[3] * wr));
            float xg2 = (float)((float)((float)((float)(cov[1] * xr) + (float)(cov[4] * yr)) + (float)(cov[5] * zr)) + (float)(cov[6] * wr));
            float xb2 = (float)((float)((float)((float)(cov[2] * xr) + (float)(cov[5] * yr)) + (float)(cov[7] * zr)) + (float)(cov[8] * wr));
            float xa2 = (float)((float)((float)((float)(cov[3] * xr) + (float)(cov[6] * yr)) + (float)(cov[8] * zr)) + (float)(cov[9] * wr));

            float principalAxisVar = (float)((float)((float)((float)(xr2 * xr) + (float)(xg2 * yr)) + (float)(xb2 * zr)) + (float)(xa2 * wr));
            float d = (float)(totalVar - principalAxisVar);
            float orthoVar = 0.0f > d ? 0.0f : d;

            orthoRatio = totalVar > SMALL_FLOAT_VAL ? (float)(orthoVar / totalVar) : 0.0f;
            return orthoVar;
        }

        /// <summary>
        /// C++ <c>bc7f::estimate_slam_to_line_sse_4D</c> (basisu_transcoder.cpp, <c>pOrtho_ratio == nullptr</c>)
        /// | Rust: <c>estimate_slam_to_line_sse_4d(..., None)</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static float EstimateSlamToLineSse4D(ReadOnlySpan<float> cov, float xr, float yr, float zr, float wr) =>
            EstimateSlamToLineSse4D(cov, xr, yr, zr, wr, out _);

        /// <summary>
        /// C++ <c>bc7f::calc_sse</c> (basisu_transcoder.cpp): RGBA SSE between <paramref name="pixels"/> and the decoded
        /// <paramref name="block"/>; returns <see cref="uint.MaxValue"/> (and debug-asserts) if the block fails to decode.
        /// | Rust: <c>calc_sse</c>.
        /// </summary>
        public static uint CalcSse(in Bc7Block block, ReadOnlySpan<ColorRgba> pixels)
        {
            Debug.Assert(pixels.Length >= 16);
            Span<ColorRgba> unpackedPixels = stackalloc ColorRgba[16];
            bool status = Bc7u.UnpackBc7(in block, unpackedPixels);
            if (!status)
            {
                Debug.Assert(status, "CalcSse: the block failed to unpack");
                return uint.MaxValue;
            }

            unchecked
            {
                uint sse = 0u;
                for (int i = 0; i < 16; i++)
                {
                    int d0 = (int)pixels[i].R - (int)unpackedPixels[i].R;
                    int d1 = (int)pixels[i].G - (int)unpackedPixels[i].G;
                    int d2 = (int)pixels[i].B - (int)unpackedPixels[i].B;
                    int d3 = (int)pixels[i].A - (int)unpackedPixels[i].A;
                    sse += (uint)(d0 * d0 + d1 * d1 + d2 * d2 + d3 * d3);
                }

                return sse;
            }
        }
    }
}
