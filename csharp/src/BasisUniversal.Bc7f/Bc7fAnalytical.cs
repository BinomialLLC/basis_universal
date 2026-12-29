// Bc7fAnalytical.cs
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

// C++: transcoder/basisu_transcoder.cpp (namespace bc7f: fast_pack_bc7_rgb_analytical,
//      fast_pack_bc7_rgb_partial_analytical, exact_opaque_to_rgb, fast_pack_bc7_rgba_analytical,
//      fast_pack_bc7_rgba_partial_analytical, fast_pack_bc7_auto_rgba, fast_pack_bc7_auto_rgb)
// Rust: rust/bc7f/src/bc7f/analytical.rs

using System;
using System.Diagnostics;
using System.Runtime.CompilerServices;
using BasisUniversal.AstcHelpers;

namespace BasisUniversal.Bc7f
{
    /// <summary>
    /// Top-level analytical, partially analytical, and auto-dispatching real-time BC7 block encoders.
    /// Pure managed, zero-<c>unsafe</c>, bit-exact port of C++ <c>bc7f</c> scalar path and Rust <c>bc7f::bc7f::analytical</c>.
    /// </summary>
    public static class Bc7fAnalytical
    {
        static Bc7fAnalytical() => DetOps.EnsureFpEnvironmentChecked();

        /// <summary>C++ <c>TRIVIAL_BLOCK_THRESH_RGB</c> (basisu_transcoder.cpp): skip PCA/LS threshold (uses trivial mode 6 encoder).</summary>
        public const int TRIVIAL_BLOCK_THRESH_RGB = 20 * 16;

        /// <summary>C++ <c>TRIVIAL_BLOCK_THRESH_RGBA</c> (basisu_transcoder.cpp).</summary>
        public const int TRIVIAL_BLOCK_THRESH_RGBA = 2 * 16;

        // Dual plane (basisu_transcoder.cpp)
        /// <summary>C++ <c>DP_BLOCK_VAR_THRESH</c>: use dual plane threshold.</summary>
        public const int DP_BLOCK_VAR_THRESH = 2 * 16;

        /// <summary>C++ <c>STRONG_CORR_THRESH</c>.</summary>
        public const float STRONG_CORR_THRESH = 0.85f;

        // 2-3 subsets (basisu_transcoder.cpp)
        /// <summary>C++ <c>MIN_BLOCK_MAX_VAR_23SUBSETS</c>.</summary>
        public const int MIN_BLOCK_MAX_VAR_23SUBSETS = 100 * 16;

        /// <summary>C++ <c>HIGH_ORTHO_ENERGY_THRESH</c>: use 2+ subsets threshold.</summary>
        public const float HIGH_ORTHO_ENERGY_THRESH = 1.0f * 16.0f;

        /// <summary>C++ <c>ORTHO_RATIO_23SUBSET_RATIO_THRESH</c>.</summary>
        public const float ORTHO_RATIO_23SUBSET_RATIO_THRESH = 0.004f;

        /// <summary>C++ <c>ABS_ORTHO_ENERGY_BYPASS_THRESH</c>: absolute off-axis SSE bypass (4.0 MSE * 48 samples) for high-contrast blocks.</summary>
        public const float ABS_ORTHO_ENERGY_BYPASS_THRESH = 192.0f;

        // RGBA dual plane (basisu_transcoder.cpp)
        /// <summary>C++ <c>DP_BLOCK_VAR_THRESH_RGBA</c>: use dual plane threshold.</summary>
        public const int DP_BLOCK_VAR_THRESH_RGBA = 16;

        /// <summary>C++ <c>ALPHA_DECORR_THRESHOLD</c>.</summary>
        public const float ALPHA_DECORR_THRESHOLD = 0.995f;

        /// <summary>C++ <c>STRONG_DECORR_THRESH_RGBA</c>.</summary>
        public const float STRONG_DECORR_THRESH_RGBA = 0.85f;

        /// <summary>C++ <c>MIN_BLOCK_MAX_VAR_3SUBSETS</c> (basisu_transcoder.cpp): use 3 subsets threshold.</summary>
        public const int MIN_BLOCK_MAX_VAR_3SUBSETS = 500 * 16;

        /// <summary>C++ <c>MIN_BLOCK_MAX_VAR_23SUBSETS_RGBA</c> (basisu_transcoder.cpp).</summary>
        public const int MIN_BLOCK_MAX_VAR_23SUBSETS_RGBA = 100 * 16;

        /// <summary>C++ <c>HIGH_ORTHO_ENERGY_THRESH_RGBA</c> (basisu_transcoder.cpp): use 2+ subsets threshold.</summary>
        public const float HIGH_ORTHO_ENERGY_THRESH_RGBA = 1.0f * 16.0f;

        /// <summary>C++ <c>ORTHO_RATIO_23SUBSET_RATIO_THRESH_RGBA</c> (basisu_transcoder.cpp).</summary>
        public const float ORTHO_RATIO_23SUBSET_RATIO_THRESH_RGBA = 0.004f;

        /// <summary>C++ <c>ABS_ORTHO_ENERGY_BYPASS_THRESH_RGBA</c>: absolute off-axis SSE bypass (4.0 MSE * 64 samples) for high-contrast blocks.</summary>
        public const float ABS_ORTHO_ENERGY_BYPASS_THRESH_RGBA = 256.0f;

        // =====================================================================
        // Exact C++ basisu::minimum / basisu::maximum helpers & dot products
        // =====================================================================

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static int Minimum(int a, int b) => a < b ? a : b;

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static int Maximum(int a, int b) => a > b ? a : b;

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static int Maximum3(int a, int b, int c) => Maximum(Maximum(a, b), c);

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static int Maximum4(int a, int b, int c, int d) => Maximum(Maximum(Maximum(a, b), c), d);

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static uint Minimum(uint a, uint b) => a < b ? a : b;

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static uint Minimum3(uint a, uint b, uint c) => Minimum(Minimum(a, b), c);

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static uint Minimum4(uint a, uint b, uint c, uint d) => Minimum(Minimum(Minimum(a, b), c), d);

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static float Minimum(float a, float b) => a < b ? a : b;

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static float Minimum3(float a, float b, float c) => Minimum(Minimum(a, b), c);

        /// <summary>The C++ <c>*(const uint32_t*)&amp;pPixels[i]</c> whole-pixel value (little-endian; only compared for equality).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static uint Px32(ColorRgba p)
        {
            unchecked
            {
                return (uint)p.R | ((uint)p.G << 8) | ((uint)p.B << 16) | ((uint)p.A << 24);
            }
        }

        /// <summary>One RGB dot product of the principal-axis min/max search: <c>(r*saxisR + g*saxisG + b*saxisB) + i</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static int Dot3(ColorRgba p, int saxisR, int saxisG, int saxisB, uint i)
        {
            unchecked
            {
                return ((int)p.R * saxisR + (int)p.G * saxisG + (int)p.B * saxisB) + (int)i;
            }
        }

        /// <summary>The RGBA form of <see cref="Dot3"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static int Dot4(ColorRgba p, int saxisR, int saxisG, int saxisB, int saxisA, uint i)
        {
            unchecked
            {
                return ((int)p.R * saxisR + (int)p.G * saxisG + (int)p.B * saxisB + (int)p.A * saxisA) + (int)i;
            }
        }

        // =====================================================================
        // Cold analytical dispatch helpers
        // =====================================================================

        /// <summary>
        /// C++ <c>bc7f::pack_mode45_or_subsets_rgb_analytical</c>: cold out-of-line helper for RGB analytical blocks
        /// that qualify for both 2/3-subset modes and dual-plane (strictly &lt;= 1 encode/block).
        /// </summary>
        [MethodImpl(MethodImplOptions.NoInlining)]
        public static bool PackMode45OrSubsetsRgbAnalytical(
            ref Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            uint desiredDpChan,
            int blockMaxVar,
            float altXr,
            float altXg,
            float altXb,
            int meanR,
            int meanG,
            int meanB,
            float mode6SseEst,
            uint flags)
        {
            Span<ColorRgba> swizzledBuf = stackalloc ColorRgba[16];
            var m45 = new Mode45EstState(swizzledBuf);
            bool mode45Valid = Bc7fMode45_7.EstimateMode4Or5(ref m45, pixels, desiredDpChan, mode6SseEst, flags);
            float subsetSseToBeat = mode45Valid ? m45.SseEst : mode6SseEst;

            if ((flags & Bc7Flags.C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB) != 0u
                && blockMaxVar >= MIN_BLOCK_MAX_VAR_3SUBSETS
                && Bc7fMode13_02.PackMode02Or13RgbAnalytical(
                    ref block,
                    pixels,
                    altXr,
                    altXg,
                    altXb,
                    meanR,
                    meanG,
                    meanB,
                    subsetSseToBeat,
                    flags))
            {
                return true;
            }

            if (Bc7fMode13_02.PackMode1Or3Rgb(
                ref block,
                pixels,
                altXr,
                altXg,
                altXb,
                meanR,
                meanG,
                meanB,
                subsetSseToBeat,
                flags))
            {
                return true;
            }

            if (mode45Valid)
            {
                Bc7fMode45_7.FinishPackMode4Or5(out block, pixels, in m45);
                return true;
            }

            return false;
        }

        /// <summary>
        /// C++ <c>bc7f::exact_opaque_to_rgb</c> (basisu_transcoder.cpp): with <see cref="Bc7Flags.C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA"/>,
        /// returns <see langword="true"/> if every pixel in the block has alpha == 255.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool ExactOpaqueToRgb(ReadOnlySpan<ColorRgba> pixels, uint flags)
        {
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16.", nameof(pixels));
            if ((flags & Bc7Flags.C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA) == 0u)
                return false;

            for (int i = 0; i < 16; i += 4)
            {
                if (pixels[i].A < 255 || pixels[i + 1].A < 255 || pixels[i + 2].A < 255 || pixels[i + 3].A < 255)
                    return false;
            }
            return true;
        }

        /// <summary>
        /// C++ <c>bc7f::pack_mode45_or_7_rgba_analytical</c>: cold out-of-line helper for RGBA analytical blocks
        /// that qualify for both mode 7 and dual-plane (strictly &lt;= 1 encode/block).
        /// </summary>
        [MethodImpl(MethodImplOptions.NoInlining)]
        public static bool PackMode45Or7RgbaAnalytical(
            ref Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            uint desiredDpChan,
            float x1,
            float y1,
            float z1,
            float w1,
            int meanR,
            int meanG,
            int meanB,
            int meanA,
            float mode6SseEst,
            uint flags)
        {
            Span<ColorRgba> swizzledBuf = stackalloc ColorRgba[16];
            var m45 = new Mode45EstState(swizzledBuf);
            bool mode45ValidFlag = Bc7fMode45_7.EstimateMode4Or5(ref m45, pixels, desiredDpChan, mode6SseEst, flags);
            float mode7SseToBeat = mode45ValidFlag ? m45.SseEst : mode6SseEst;

            if (Bc7fMode45_7.PackMode7Rgba(
                ref block,
                pixels,
                x1,
                y1,
                z1,
                w1,
                meanR,
                meanG,
                meanB,
                meanA,
                mode7SseToBeat,
                flags))
            {
                return true;
            }

            if (mode45ValidFlag)
            {
                Bc7fMode45_7.FinishPackMode4Or5(out block, pixels, in m45);
                return true;
            }

            return false;
        }

        // =====================================================================
        // Top-level RGB encoders
        // =====================================================================

        /// <summary>
        /// C++ <c>bc7f::fast_pack_bc7_rgb_analytical</c> (basisu_transcoder.cpp).
        /// Assumes the block has NO ALPHA (the solid block check assumes every A is 255).
        /// </summary>
        public static void FastPackBc7RgbAnalytical(
            out Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            uint flags = Bc7Flags.C_PACK_BC7_FLAG_DEFAULT)
        {
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16.", nameof(pixels));
            Debug.Assert(Bc7fCommon.G_BC7_4BIT_LS_TAB[1].X != 0.0f);

            block = default;

            unchecked
            {
                // Opaque in, opaque out: mode 6's p-bits are shared with alpha, so they're forced to 1 (A = 255)
                // instead of chosen for RGB. The other modes used here keep A = 255 on their own.
                if ((flags & Bc7Flags.C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA) != 0u)
                {
                    flags &= ~Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT_MODE6;
                }

                uint fc = Px32(pixels[0]);
                if (fc == Px32(pixels[15]))
                {
                    int k = 1;
                    while (k < 15)
                    {
                        if (Px32(pixels[k]) != fc)
                            break;
                        k++;
                    }

                    if (k == 15)
                    {
                        Bc7fPack.PackMode5Solid(out block, pixels[0]);
                        return;
                    }
                }

                int totalR = 0, totalG = 0, totalB = 0;
                int minR = 255, minG = 255, minB = 255;
                int maxR = 0, maxG = 0, maxB = 0;

                for (int idx = 0; idx < 16; idx++)
                {
                    ColorRgba px = pixels[idx];
                    int r = px.R;
                    int g = px.G;
                    int b = px.B;

                    totalR += r;
                    totalG += g;
                    totalB += b;

                    minR = Minimum(minR, r);
                    minG = Minimum(minG, g);
                    minB = Minimum(minB, b);
                    maxR = Maximum(maxR, r);
                    maxG = Maximum(maxG, g);
                    maxB = Maximum(maxB, b);
                }

                int meanR = (totalR + 8) >> 4;
                int meanG = (totalG + 8) >> 4;
                int meanB = (totalB + 8) >> 4;

                // covar rows are:
                // 0, 1, 2
                // 1, 3, 4
                // 2, 4, 5
                Span<int> icov = stackalloc int[6];

                for (int idx = 0; idx < 16; idx++)
                {
                    ColorRgba px = pixels[idx];
                    int r = (int)px.R - meanR;
                    int g = (int)px.G - meanG;
                    int b = (int)px.B - meanB;
                    icov[0] += r * r;
                    icov[1] += r * g;
                    icov[2] += r * b;
                    icov[3] += g * g;
                    icov[4] += g * b;
                    icov[5] += b * b;
                }

                int blockMaxVar = Maximum3(icov[0], icov[3], icov[5]); // not divided by 16, i.e. scaled by 16

                // not redundant due to uint32_t test above, which could be fooled by alpha accidentally passed in
                if (blockMaxVar == 0)
                {
                    Bc7fPack.PackMode5Solid(out block, pixels[0]);
                    return;
                }

                // check for dual plane, if a single component is very strongly decorrelated then switch to modes 4/5
                int desiredDpChan = -1;

                if ((flags & Bc7Flags.C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGB) != 0u
                    && (flags & Bc7Flags.C_PACK_BC7_FLAG_DISABLE_RGB_DUAL_PLANE) == 0u
                    && blockMaxVar >= DP_BLOCK_VAR_THRESH)
                {
                    bool hasR = icov[0] > 16;
                    bool hasG = icov[3] > 16;
                    bool hasB = icov[5] > 16;

                    uint totalActiveChans = (hasR ? 1u : 0u) + (hasG ? 1u : 0u) + (hasB ? 1u : 0u);

                    if (totalActiveChans >= 2u)
                    {
                        float rVar = (float)icov[0];
                        float gVar = (float)icov[3];
                        float bVar = (float)icov[5];

                        float rgCorr = (hasR && hasG) ? (float)MathF.Abs((float)((float)icov[1] / (float)MathF.Sqrt((float)(rVar * gVar)))) : 1.0f;
                        float rbCorr = (hasR && hasB) ? (float)MathF.Abs((float)((float)icov[2] / (float)MathF.Sqrt((float)(rVar * bVar)))) : 1.0f;
                        float gbCorr = (hasG && hasB) ? (float)MathF.Abs((float)((float)icov[4] / (float)MathF.Sqrt((float)(gVar * bVar)))) : 1.0f;

                        float minP = Minimum3(rgCorr, rbCorr, gbCorr);
                        if (minP < STRONG_CORR_THRESH)
                        {
                            if (totalActiveChans == 2u)
                            {
                                if (!hasR)
                                    desiredDpChan = 1;
                                else if (!hasG)
                                    desiredDpChan = 0;
                                else
                                    desiredDpChan = 0;
                            }
                            else
                            {
                                // see if rg/rb is weakly correlated vs. gb
                                if (rgCorr < gbCorr && rbCorr < gbCorr)
                                    desiredDpChan = 0;
                                // see if gr/gb is weakly correlated vs. rb
                                else if (rgCorr < rbCorr && gbCorr < rbCorr)
                                    desiredDpChan = 1;
                                // assume b is weakest
                                else
                                    desiredDpChan = 2;
                            }
                        }
                    }
                }

                if ((flags & Bc7Flags.C_PACK_BC7_FLAG_USE_TRIVIAL_MODE6) != 0u
                    && desiredDpChan == -1
                    && blockMaxVar < TRIVIAL_BLOCK_THRESH_RGB)
                {
                    int tLowC = int.MaxValue;
                    int tHighC = 0;

                    for (int idx = 0; idx < 16; idx++)
                    {
                        ColorRgba px = pixels[idx];
                        int y = ((16 * 2) * (int)px.R + (16 * 4) * (int)px.G + 16 * (int)px.B) + idx;
                        tLowC = Minimum(tLowC, y);
                        tHighC = Maximum(tHighC, y);
                    }

                    tLowC &= 0xF;
                    tHighC &= 0xF;

                    int tp0, tp1, tlr, tlg, tlb, thr, thg, thb;

                    if ((flags & Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0u)
                    {
                        Bc7fCommon.FastOptQ7IntRgb(pixels[tLowC], out tlr, out tlg, out tlb, out tp0);
                        Bc7fCommon.FastOptQ7IntRgb(pixels[tHighC], out thr, out thg, out thb, out tp1);
                    }
                    else
                    {
                        tp0 = 1;
                        tp1 = 1;

                        tlr = Bc7fCommon.To7Pbit(pixels[tLowC].R, tp0);
                        tlg = Bc7fCommon.To7Pbit(pixels[tLowC].G, tp0);
                        tlb = Bc7fCommon.To7Pbit(pixels[tLowC].B, tp0);
                        thr = Bc7fCommon.To7Pbit(pixels[tHighC].R, tp1);
                        thg = Bc7fCommon.To7Pbit(pixels[tHighC].G, tp1);
                        thb = Bc7fCommon.To7Pbit(pixels[tHighC].B, tp1);
                    }

                    Span<byte> tCurWeights = stackalloc byte[16];
                    Bc7fCommon.EvalWeightsMode6Rgb(pixels, tCurWeights, tlr, tlg, tlb, thr, thg, thb, (uint)tp0, (uint)tp1);

                    Bc7fPack.EncodeMode6RgbaBlock(
                        out block,
                        (uint)tlr,
                        (uint)tlg,
                        (uint)tlb,
                        127u,
                        (uint)tp0,
                        (uint)thr,
                        (uint)thg,
                        (uint)thb,
                        127u,
                        (uint)tp1,
                        tCurWeights);

                    return;
                }

                Span<float> cov = stackalloc float[6];
                for (int idx = 0; idx < 6; idx++)
                    cov[idx] = (float)icov[idx];

                Span<int> spans = stackalloc int[4];
                spans[0] = maxR - minR;
                spans[1] = maxG - minG;
                spans[2] = maxB - minB;
                spans[3] = 0;

                // need_sse_estimates MUST be set correctly or subtle mode selection issues will occur.
                bool needSseEstimates = (flags & Bc7Flags.C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB) != 0u || desiredDpChan >= 0;

                Span<float> split = stackalloc float[3];
                bool hasPca = Bc7fCommon.ComputePca3D(
                    cov,
                    out float altXr,
                    out float altXg,
                    out float altXb,
                    out float mode6SlamToLineSseEst,
                    out float mode6OrthoRatio,
                    split);
                float splitXr = split[0];
                float splitXg = split[1];
                float splitXb = split[2];
                if (!needSseEstimates)
                {
                    mode6SlamToLineSseEst = 0.0f;
                    mode6OrthoRatio = 0.0f;
                }
                float mode6SseEst = needSseEstimates
                    ? (float)(mode6SlamToLineSseEst + Bc7fCommon.AnalyticalQuantEstSse(128, 16, 3, spans, ReadOnlySpan<float>.Empty, 1.0f, 16))
                    : 0.0f;

                bool trySubsets = (flags & Bc7Flags.C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB) != 0u
                    && blockMaxVar >= MIN_BLOCK_MAX_VAR_23SUBSETS
                    && ((mode6OrthoRatio > ORTHO_RATIO_23SUBSET_RATIO_THRESH
                        && mode6SlamToLineSseEst >= HIGH_ORTHO_ENERGY_THRESH)
                        || mode6SlamToLineSseEst >= ABS_ORTHO_ENERGY_BYPASS_THRESH);

                if (trySubsets)
                {
                    Debug.Assert(needSseEstimates);

                    if (desiredDpChan >= 0)
                    {
                        if (PackMode45OrSubsetsRgbAnalytical(
                            ref block,
                            pixels,
                            (uint)desiredDpChan,
                            blockMaxVar,
                            splitXr,
                            splitXg,
                            splitXb,
                            meanR,
                            meanG,
                            meanB,
                            mode6SseEst,
                            flags))
                        {
                            return;
                        }
                    }
                    else
                    {
                        if ((flags & Bc7Flags.C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB) != 0u
                            && blockMaxVar >= MIN_BLOCK_MAX_VAR_3SUBSETS
                            && Bc7fMode13_02.PackMode02Or13RgbAnalytical(
                                ref block,
                                pixels,
                                splitXr,
                                splitXg,
                                splitXb,
                                meanR,
                                meanG,
                                meanB,
                                mode6SseEst,
                                flags))
                        {
                            return;
                        }

                        if (Bc7fMode13_02.PackMode1Or3Rgb(
                            ref block,
                            pixels,
                            splitXr,
                            splitXg,
                            splitXb,
                            meanR,
                            meanG,
                            meanB,
                            mode6SseEst,
                            flags))
                        {
                            return;
                        }
                    }
                }
                else if (desiredDpChan >= 0)
                {
                    Debug.Assert(needSseEstimates);

                    if (Bc7fMode45_7.PackMode4Or5(ref block, pixels, (uint)desiredDpChan, mode6SseEst, flags))
                        return;
                }

                int saxisR = 306, saxisG = 601, saxisB = 117;
                if (hasPca)
                {
                    saxisR = DetOps.F32ToI32Sat((float)(altXr * 2048.0f));
                    saxisG = DetOps.F32ToI32Sat((float)(altXg * 2048.0f));
                    saxisB = DetOps.F32ToI32Sat((float)(altXb * 2048.0f));
                }

                saxisR = (int)((uint)saxisR << 4);
                saxisG = (int)((uint)saxisG << 4);
                saxisB = (int)((uint)saxisB << 4);

                int lowDot = int.MaxValue;
                int highDot = int.MinValue;

                for (int i = 0; i < 16; i += 4)
                {
                    Debug.Assert((Dot3(pixels[i], saxisR, saxisG, saxisB, 0u) & 0xF) == 0);
                    Debug.Assert((Dot3(pixels[i + 1], saxisR, saxisG, saxisB, 0u) & 0xF) == 0);
                    Debug.Assert((Dot3(pixels[i + 2], saxisR, saxisG, saxisB, 0u) & 0xF) == 0);
                    Debug.Assert((Dot3(pixels[i + 3], saxisR, saxisG, saxisB, 0u) & 0xF) == 0);

                    int dot0 = Dot3(pixels[i], saxisR, saxisG, saxisB, (uint)i);
                    int dot1 = Dot3(pixels[i + 1], saxisR, saxisG, saxisB, (uint)(i + 1));
                    int dot2 = Dot3(pixels[i + 2], saxisR, saxisG, saxisB, (uint)(i + 2));
                    int dot3 = Dot3(pixels[i + 3], saxisR, saxisG, saxisB, (uint)(i + 3));

                    int minD01 = Minimum(dot0, dot1);
                    int maxD01 = Maximum(dot0, dot1);

                    int minD23 = Minimum(dot2, dot3);
                    int maxD23 = Maximum(dot2, dot3);

                    int minD = Minimum(minD01, minD23);
                    int maxD = Maximum(maxD01, maxD23);

                    lowDot = Minimum(lowDot, minD);
                    highDot = Maximum(highDot, maxD);
                }

                int lowC = lowDot & 15;
                int highC = highDot & 15;

                int p0, p1, lr, lg, lb, hr, hg, hb;

                if ((flags & Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0u)
                {
                    Bc7fCommon.FastOptQ7IntRgb(pixels[lowC], out lr, out lg, out lb, out p0);
                    Bc7fCommon.FastOptQ7IntRgb(pixels[highC], out hr, out hg, out hb, out p1);
                }
                else
                {
                    p0 = 1;
                    p1 = 1;
                    lr = Bc7fCommon.To7Pbit(pixels[lowC].R, p0);
                    lg = Bc7fCommon.To7Pbit(pixels[lowC].G, p0);
                    lb = Bc7fCommon.To7Pbit(pixels[lowC].B, p0);
                    hr = Bc7fCommon.To7Pbit(pixels[highC].R, p1);
                    hg = Bc7fCommon.To7Pbit(pixels[highC].G, p1);
                    hb = Bc7fCommon.To7Pbit(pixels[highC].B, p1);
                }

                Span<byte> curWeights = stackalloc byte[16];
                Bc7fCommon.EvalWeightsMode6Rgb(pixels, curWeights, lr, lg, lb, hr, hg, hb, (uint)p0, (uint)p1);

                Vec4F xl = default;
                Vec4F xh = default;
                Vec4F uxl = default;
                Vec4F uxh = default;
                float m6Z00 = 0.0f, m6Z10 = 0.0f, m6Z11 = 0.0f;

                bool res = (flags & Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0u
                    ? Bc7fCommon.ComputeLeastSquaresEndpoints3DZ(
                        16u,
                        curWeights,
                        16u,
                        Bc7fCommon.G_BC7_4BIT_LS_TAB,
                        ref xl,
                        ref xh,
                        pixels,
                        (float)totalR,
                        (float)totalG,
                        (float)totalB,
                        ref m6Z00,
                        ref m6Z10,
                        ref m6Z11,
                        ref uxl,
                        ref uxh)
                    : Bc7fCommon.ComputeLeastSquaresEndpoints3D(
                        16u,
                        curWeights,
                        16u,
                        Bc7fCommon.G_BC7_4BIT_LS_TAB,
                        ref xl,
                        ref xh,
                        pixels,
                        (float)totalR,
                        (float)totalG,
                        (float)totalB);

                if (res)
                {
                    if ((flags & Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0u)
                    {
                        Bc7fCommon.FastOptQ7LsRgb(
                            uxl.X, uxl.Y, uxl.Z,
                            uxh.X, uxh.Y, uxh.Z,
                            m6Z11, m6Z00, m6Z10,
                            out lr, out lg, out lb,
                            out hr, out hg, out hb,
                            out p0, out p1);
                    }
                    else
                    {
                        p0 = 1;
                        p1 = 1;
                        lr = Bc7fCommon.To7F(xl.X, p0);
                        lg = Bc7fCommon.To7F(xl.Y, p0);
                        lb = Bc7fCommon.To7F(xl.Z, p0);

                        hr = Bc7fCommon.To7F(xh.X, p1);
                        hg = Bc7fCommon.To7F(xh.Y, p1);
                        hb = Bc7fCommon.To7F(xh.Z, p1);
                    }

                    Bc7fCommon.EvalWeightsMode6Rgb(pixels, curWeights, lr, lg, lb, hr, hg, hb, (uint)p0, (uint)p1);
                }

                // pbits set to 1 to ensure alpha is always decoded to fully opaque (255)
                Bc7fPack.EncodeMode6RgbaBlock(
                    out block,
                    (uint)lr,
                    (uint)lg,
                    (uint)lb,
                    127u,
                    (uint)p0,
                    (uint)hr,
                    (uint)hg,
                    (uint)hb,
                    127u,
                    (uint)p1,
                    curWeights);
            }
        }

        /// <summary>
        /// C++ <c>bc7f::fast_pack_bc7_rgb_partial_analytical</c> (basisu_transcoder.cpp).
        /// Assumes the block has NO ALPHA. Returns the block's actual SSE (0 for the solid paths).
        /// </summary>
        public static uint FastPackBc7RgbPartialAnalytical(
            out Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            uint flags = Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL)
        {
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16.", nameof(pixels));
            Debug.Assert(Bc7fCommon.G_BC7_4BIT_LS_TAB[1].X != 0.0f);

            block = default;

            unchecked
            {
                // Opaque in, opaque out: mode 6's p-bits are forced to 1. When that changes the encoding
                // (caller asked for C_PACK_BC7_FLAG_PBIT_OPT_MODE6), an accepted mode 6 least squares refit
                // gets a second refit pass, kept only if its actual SSE is lower.
                bool exactOpaqueRefit =
                    (flags & (Bc7Flags.C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA | Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT_MODE6))
                    == (Bc7Flags.C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA | Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT_MODE6);
                if (exactOpaqueRefit)
                {
                    flags &= ~Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT_MODE6;
                }

                uint fc = Px32(pixels[0]);
                if (fc == Px32(pixels[15]))
                {
                    int k = 1;
                    while (k < 15)
                    {
                        if (Px32(pixels[k]) != fc)
                            break;
                        k++;
                    }

                    if (k == 15)
                    {
                        Bc7fPack.PackMode5Solid(out block, pixels[0]);
                        return 0u;
                    }
                }

                int totalR = 0, totalG = 0, totalB = 0;

                for (int idx = 0; idx < 16; idx++)
                {
                    ColorRgba px = pixels[idx];
                    totalR += px.R;
                    totalG += px.G;
                    totalB += px.B;
                }

                int meanR = (totalR + 8) >> 4;
                int meanG = (totalG + 8) >> 4;
                int meanB = (totalB + 8) >> 4;

                Span<int> icov = stackalloc int[6];

                for (int idx = 0; idx < 16; idx++)
                {
                    ColorRgba px = pixels[idx];
                    int r = (int)px.R - meanR;
                    int g = (int)px.G - meanG;
                    int b = (int)px.B - meanB;
                    icov[0] += r * r;
                    icov[1] += r * g;
                    icov[2] += r * b;
                    icov[3] += g * g;
                    icov[4] += g * b;
                    icov[5] += b * b;
                }

                int blockMaxVar = Maximum3(icov[0], icov[3], icov[5]);

                if (blockMaxVar == 0)
                {
                    Bc7fPack.PackMode5Solid(out block, pixels[0]);
                    return 0u;
                }

                int desiredDpChan = -1;

                bool nonAnalyticalFlag = (flags & Bc7Flags.C_PACK_BC7_FLAG_NON_ANALYTICAL_RGB) != 0u;
                if (nonAnalyticalFlag)
                {
                    Debug.Assert((flags & Bc7Flags.C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB) != 0u);
                }

                if ((flags & Bc7Flags.C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGB) != 0u
                    && (flags & Bc7Flags.C_PACK_BC7_FLAG_DISABLE_RGB_DUAL_PLANE) == 0u
                    && ((!nonAnalyticalFlag && blockMaxVar >= DP_BLOCK_VAR_THRESH)
                        || (nonAnalyticalFlag && blockMaxVar >= (DP_BLOCK_VAR_THRESH / 2))))
                {
                    bool hasR = icov[0] > 16;
                    bool hasG = icov[3] > 16;
                    bool hasB = icov[5] > 16;

                    uint totalActiveChans = (hasR ? 1u : 0u) + (hasG ? 1u : 0u) + (hasB ? 1u : 0u);

                    if (totalActiveChans >= 2u)
                    {
                        float rVar = (float)icov[0];
                        float gVar = (float)icov[3];
                        float bVar = (float)icov[5];

                        float rgCorr = (hasR && hasG) ? (float)MathF.Abs((float)((float)icov[1] / (float)MathF.Sqrt((float)(rVar * gVar)))) : 1.0f;
                        float rbCorr = (hasR && hasB) ? (float)MathF.Abs((float)((float)icov[2] / (float)MathF.Sqrt((float)(rVar * bVar)))) : 1.0f;
                        float gbCorr = (hasG && hasB) ? (float)MathF.Abs((float)((float)icov[4] / (float)MathF.Sqrt((float)(gVar * bVar)))) : 1.0f;

                        float minP = Minimum3(rgCorr, rbCorr, gbCorr);
                        float corrThresh = nonAnalyticalFlag ? 0.999f : STRONG_CORR_THRESH;

                        if (minP < corrThresh)
                        {
                            if (totalActiveChans == 2u)
                            {
                                if (!hasR)
                                    desiredDpChan = 1;
                                else if (!hasG)
                                    desiredDpChan = 0;
                                else
                                    desiredDpChan = 0;
                            }
                            else
                            {
                                if (rgCorr < gbCorr && rbCorr < gbCorr)
                                    desiredDpChan = 0;
                                else if (rgCorr < rbCorr && gbCorr < rbCorr)
                                    desiredDpChan = 1;
                                else
                                    desiredDpChan = 2;
                            }
                        }
                    }
                }

                if ((flags & Bc7Flags.C_PACK_BC7_FLAG_USE_TRIVIAL_MODE6) != 0u
                    && desiredDpChan == -1
                    && blockMaxVar < TRIVIAL_BLOCK_THRESH_RGB)
                {
                    int tLowC = int.MaxValue;
                    int tHighC = 0;

                    for (int idx = 0; idx < 16; idx++)
                    {
                        ColorRgba px = pixels[idx];
                        int y = ((16 * 2) * (int)px.R + (16 * 4) * (int)px.G + 16 * (int)px.B) + idx;
                        tLowC = Minimum(tLowC, y);
                        tHighC = Maximum(tHighC, y);
                    }

                    tLowC &= 0xF;
                    tHighC &= 0xF;

                    int tp0, tp1, tlr, tlg, tlb, thr, thg, thb;

                    if ((flags & Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0u)
                    {
                        Bc7fCommon.FastOptQ7IntRgb(pixels[tLowC], out tlr, out tlg, out tlb, out tp0);
                        Bc7fCommon.FastOptQ7IntRgb(pixels[tHighC], out thr, out thg, out thb, out tp1);
                    }
                    else
                    {
                        tp0 = 1;
                        tp1 = 1;

                        tlr = Bc7fCommon.To7Pbit(pixels[tLowC].R, tp0);
                        tlg = Bc7fCommon.To7Pbit(pixels[tLowC].G, tp0);
                        tlb = Bc7fCommon.To7Pbit(pixels[tLowC].B, tp0);
                        thr = Bc7fCommon.To7Pbit(pixels[tHighC].R, tp1);
                        thg = Bc7fCommon.To7Pbit(pixels[tHighC].G, tp1);
                        thb = Bc7fCommon.To7Pbit(pixels[tHighC].B, tp1);
                    }

                    Span<byte> tCurWeights = stackalloc byte[16];
                    uint tMode6ActualSse = Bc7fCommon.EvalWeightsMode6RgbSse(
                        pixels, tCurWeights, tlr, tlg, tlb, thr, thg, thb, (uint)tp0, (uint)tp1);

                    Bc7fPack.EncodeMode6RgbaBlock(
                        out block,
                        (uint)tlr,
                        (uint)tlg,
                        (uint)tlb,
                        127u,
                        (uint)tp0,
                        (uint)thr,
                        (uint)thg,
                        (uint)thb,
                        127u,
                        (uint)tp1,
                        tCurWeights);

#if DEBUG
                    Debug.Assert(Bc7fCommon.CalcSse(in block, pixels) == tMode6ActualSse);
#endif

                    return tMode6ActualSse;
                }

                Span<float> cov = stackalloc float[6];
                for (int idx = 0; idx < 6; idx++)
                    cov[idx] = (float)icov[idx];

                Span<float> split = stackalloc float[3];
                bool hasPca = Bc7fCommon.ComputePca3D(
                    cov,
                    out float altXr,
                    out float altXg,
                    out float altXb,
                    out float mode6SlamToLineSseEst,
                    out float mode6OrthoRatio,
                    split);
                float splitXr = split[0];
                float splitXg = split[1];
                float splitXb = split[2];

                int saxisR = 306, saxisG = 601, saxisB = 117;
                if (hasPca)
                {
                    saxisR = DetOps.F32ToI32Sat((float)(altXr * 2048.0f));
                    saxisG = DetOps.F32ToI32Sat((float)(altXg * 2048.0f));
                    saxisB = DetOps.F32ToI32Sat((float)(altXb * 2048.0f));
                }

                saxisR = (int)((uint)saxisR << 4);
                saxisG = (int)((uint)saxisG << 4);
                saxisB = (int)((uint)saxisB << 4);

                int lowDot = int.MaxValue;
                int highDot = int.MinValue;

                for (int i = 0; i < 16; i += 4)
                {
                    Debug.Assert((Dot3(pixels[i], saxisR, saxisG, saxisB, 0u) & 0xF) == 0);
                    Debug.Assert((Dot3(pixels[i + 1], saxisR, saxisG, saxisB, 0u) & 0xF) == 0);
                    Debug.Assert((Dot3(pixels[i + 2], saxisR, saxisG, saxisB, 0u) & 0xF) == 0);
                    Debug.Assert((Dot3(pixels[i + 3], saxisR, saxisG, saxisB, 0u) & 0xF) == 0);

                    int dot0 = Dot3(pixels[i], saxisR, saxisG, saxisB, (uint)i);
                    int dot1 = Dot3(pixels[i + 1], saxisR, saxisG, saxisB, (uint)(i + 1));
                    int dot2 = Dot3(pixels[i + 2], saxisR, saxisG, saxisB, (uint)(i + 2));
                    int dot3 = Dot3(pixels[i + 3], saxisR, saxisG, saxisB, (uint)(i + 3));

                    int minD01 = Minimum(dot0, dot1);
                    int maxD01 = Maximum(dot0, dot1);

                    int minD23 = Minimum(dot2, dot3);
                    int maxD23 = Maximum(dot2, dot3);

                    int minD = Minimum(minD01, minD23);
                    int maxD = Maximum(maxD01, maxD23);

                    lowDot = Minimum(lowDot, minD);
                    highDot = Maximum(highDot, maxD);
                }

                int lowC = lowDot & 15;
                int highC = highDot & 15;

                int p0, p1, lr, lg, lb, hr, hg, hb;

                if ((flags & Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0u)
                {
                    Bc7fCommon.FastOptQ7IntRgb(pixels[lowC], out lr, out lg, out lb, out p0);
                    Bc7fCommon.FastOptQ7IntRgb(pixels[highC], out hr, out hg, out hb, out p1);
                }
                else
                {
                    p0 = 1;
                    p1 = 1;
                    lr = Bc7fCommon.To7Pbit(pixels[lowC].R, p0);
                    lg = Bc7fCommon.To7Pbit(pixels[lowC].G, p0);
                    lb = Bc7fCommon.To7Pbit(pixels[lowC].B, p0);
                    hr = Bc7fCommon.To7Pbit(pixels[highC].R, p1);
                    hg = Bc7fCommon.To7Pbit(pixels[highC].G, p1);
                    hb = Bc7fCommon.To7Pbit(pixels[highC].B, p1);
                }

                Span<byte> curWeights = stackalloc byte[16];
                uint mode6ActualSse = Bc7fCommon.EvalWeightsMode6RgbSse(
                    pixels, curWeights, lr, lg, lb, hr, hg, hb, (uint)p0, (uint)p1);

                if (mode6ActualSse != 0u)
                {
                    Vec4F xl = default;
                    Vec4F xh = default;
                    Vec4F uxl = default;
                    Vec4F uxh = default;
                    float m6Z00 = 0.0f, m6Z10 = 0.0f, m6Z11 = 0.0f;

                    bool res = (flags & Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0u
                        ? Bc7fCommon.ComputeLeastSquaresEndpoints3DZ(
                            16u,
                            curWeights,
                            16u,
                            Bc7fCommon.G_BC7_4BIT_LS_TAB,
                            ref xl,
                            ref xh,
                            pixels,
                            (float)totalR,
                            (float)totalG,
                            (float)totalB,
                            ref m6Z00,
                            ref m6Z10,
                            ref m6Z11,
                            ref uxl,
                            ref uxh)
                        : Bc7fCommon.ComputeLeastSquaresEndpoints3D(
                            16u,
                            curWeights,
                            16u,
                            Bc7fCommon.G_BC7_4BIT_LS_TAB,
                            ref xl,
                            ref xh,
                            pixels,
                            (float)totalR,
                            (float)totalG,
                            (float)totalB);

                    if (res)
                    {
                        int trialP0, trialP1, trialLr, trialLg, trialLb, trialHr, trialHg, trialHb;

                        if ((flags & Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0u)
                        {
                            Bc7fCommon.FastOptQ7LsRgb(
                                uxl.X, uxl.Y, uxl.Z,
                                uxh.X, uxh.Y, uxh.Z,
                                m6Z11, m6Z00, m6Z10,
                                out trialLr, out trialLg, out trialLb,
                                out trialHr, out trialHg, out trialHb,
                                out trialP0, out trialP1);
                        }
                        else
                        {
                            trialP0 = 1;
                            trialP1 = 1;
                            trialLr = Bc7fCommon.To7F(xl.X, trialP0);
                            trialLg = Bc7fCommon.To7F(xl.Y, trialP0);
                            trialLb = Bc7fCommon.To7F(xl.Z, trialP0);

                            trialHr = Bc7fCommon.To7F(xh.X, trialP1);
                            trialHg = Bc7fCommon.To7F(xh.Y, trialP1);
                            trialHb = Bc7fCommon.To7F(xh.Z, trialP1);
                        }

                        Span<byte> trialWeights = stackalloc byte[16];
                        uint mode6LsActualSse = Bc7fCommon.EvalWeightsMode6RgbSse(
                            pixels,
                            trialWeights,
                            trialLr,
                            trialLg,
                            trialLb,
                            trialHr,
                            trialHg,
                            trialHb,
                            (uint)trialP0,
                            (uint)trialP1);

                        if (mode6LsActualSse < mode6ActualSse)
                        {
                            mode6ActualSse = mode6LsActualSse;
                            trialWeights.CopyTo(curWeights);
                            p0 = trialP0;
                            p1 = trialP1;
                            lr = trialLr;
                            lg = trialLg;
                            lb = trialLb;
                            hr = trialHr;
                            hg = trialHg;
                            hb = trialHb;

                            // C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA: refit again from the new weights (the p-bits stay 1).
                            if (exactOpaqueRefit
                                && Bc7fCommon.ComputeLeastSquaresEndpoints3D(
                                    16u,
                                    curWeights,
                                    16u,
                                    Bc7fCommon.G_BC7_4BIT_LS_TAB,
                                    ref xl,
                                    ref xh,
                                    pixels,
                                    (float)totalR,
                                    (float)totalG,
                                    (float)totalB))
                            {
                                Debug.Assert(p0 == 1 && p1 == 1);

                                trialLr = Bc7fCommon.To7F(xl.X, 1);
                                trialLg = Bc7fCommon.To7F(xl.Y, 1);
                                trialLb = Bc7fCommon.To7F(xl.Z, 1);
                                trialHr = Bc7fCommon.To7F(xh.X, 1);
                                trialHg = Bc7fCommon.To7F(xh.Y, 1);
                                trialHb = Bc7fCommon.To7F(xh.Z, 1);

                                mode6LsActualSse = Bc7fCommon.EvalWeightsMode6RgbSse(
                                    pixels,
                                    trialWeights,
                                    trialLr,
                                    trialLg,
                                    trialLb,
                                    trialHr,
                                    trialHg,
                                    trialHb,
                                    1u,
                                    1u);

                                if (mode6LsActualSse < mode6ActualSse)
                                {
                                    mode6ActualSse = mode6LsActualSse;
                                    trialWeights.CopyTo(curWeights);
                                    lr = trialLr;
                                    lg = trialLg;
                                    lb = trialLb;
                                    hr = trialHr;
                                    hg = trialHg;
                                    hb = trialHb;
                                }
                            }
                        }
                    }
                }

                uint mode02ActualSse = uint.MaxValue;
                Bc7Block mode02CandidateBlock = default;

                uint mode13ActualSse = uint.MaxValue;
                Bc7Block mode13CandidateBlock = default;

                uint mode45ActualSse = uint.MaxValue;
                Bc7Block mode45CandidateBlock = default;

                if (mode6ActualSse != 0u)
                {
                    if (nonAnalyticalFlag)
                    {
                        // No gates: very expensive.
                        if ((flags & Bc7Flags.C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB) != 0u)
                        {
                            if ((flags & Bc7Flags.C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB) != 0u)
                            {
                                Bc7fMode13_02.PackMode0Or2Rgb(
                                    ref mode02CandidateBlock,
                                    pixels,
                                    splitXr,
                                    splitXg,
                                    splitXb,
                                    meanR,
                                    meanG,
                                    meanB,
                                    1e+9f,
                                    flags,
                                    ref mode02ActualSse);
                            }

                            Bc7fMode13_02.PackMode1Or3Rgb(
                                ref mode13CandidateBlock,
                                pixels,
                                splitXr,
                                splitXg,
                                splitXb,
                                meanR,
                                meanG,
                                meanB,
                                1e+9f,
                                flags,
                                ref mode13ActualSse);
                        }

                        if ((flags & Bc7Flags.C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGB) != 0u
                            && (flags & Bc7Flags.C_PACK_BC7_FLAG_DISABLE_RGB_DUAL_PLANE) == 0u)
                        {
                            Bc7fMode45_7.PackMode4Or5(
                                ref mode45CandidateBlock,
                                pixels,
                                desiredDpChan >= 0 ? (uint)desiredDpChan : 1u,
                                1e+9f,
                                flags,
                                ref mode45ActualSse);
                        }
                    }
                    else
                    {
                        if ((flags & Bc7Flags.C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB) != 0u
                            && blockMaxVar >= MIN_BLOCK_MAX_VAR_23SUBSETS)
                        {
                            bool highOrthoEnergyFlag =
                                (mode6OrthoRatio > ORTHO_RATIO_23SUBSET_RATIO_THRESH
                                    && mode6SlamToLineSseEst >= HIGH_ORTHO_ENERGY_THRESH)
                                || mode6SlamToLineSseEst >= ABS_ORTHO_ENERGY_BYPASS_THRESH;

                            if (highOrthoEnergyFlag)
                            {
                                if ((flags & Bc7Flags.C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB) != 0u
                                    && blockMaxVar >= MIN_BLOCK_MAX_VAR_3SUBSETS)
                                {
                                    Bc7fMode13_02.PackMode0Or2Rgb(
                                        ref mode02CandidateBlock,
                                        pixels,
                                        splitXr,
                                        splitXg,
                                        splitXb,
                                        meanR,
                                        meanG,
                                        meanB,
                                        1e+9f,
                                        flags,
                                        ref mode02ActualSse);
                                    Bc7fMode13_02.PackMode1Or3Rgb(
                                        ref mode13CandidateBlock,
                                        pixels,
                                        splitXr,
                                        splitXg,
                                        splitXb,
                                        meanR,
                                        meanG,
                                        meanB,
                                        1e+9f,
                                        flags,
                                        ref mode13ActualSse);
                                }
                                else
                                {
                                    Bc7fMode13_02.PackMode1Or3Rgb(
                                        ref mode13CandidateBlock,
                                        pixels,
                                        splitXr,
                                        splitXg,
                                        splitXb,
                                        meanR,
                                        meanG,
                                        meanB,
                                        1e+9f,
                                        flags,
                                        ref mode13ActualSse);
                                }
                            }
                        }

                        if (desiredDpChan >= 0)
                        {
                            Debug.Assert((flags & Bc7Flags.C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGB) != 0u);

                            Bc7fMode45_7.PackMode4Or5(
                                ref mode45CandidateBlock,
                                pixels,
                                (uint)desiredDpChan,
                                1e+9f,
                                flags,
                                ref mode45ActualSse);
                        }
                    }
                }

                uint bestActualSse = Minimum4(mode6ActualSse, mode02ActualSse, mode13ActualSse, mode45ActualSse);

                if (mode6ActualSse == bestActualSse)
                {
                    Bc7fPack.EncodeMode6RgbaBlock(
                        out block,
                        (uint)lr,
                        (uint)lg,
                        (uint)lb,
                        127u,
                        (uint)p0,
                        (uint)hr,
                        (uint)hg,
                        (uint)hb,
                        127u,
                        (uint)p1,
                        curWeights);
                }
                else if (mode45ActualSse != uint.MaxValue && bestActualSse == mode45ActualSse)
                {
                    block = mode45CandidateBlock;
                }
                else if (mode02ActualSse != uint.MaxValue && bestActualSse == mode02ActualSse)
                {
                    block = mode02CandidateBlock;
                }
                else if (mode13ActualSse != uint.MaxValue && bestActualSse == mode13ActualSse)
                {
                    block = mode13CandidateBlock;
                }
                else
                {
                    Debug.Assert(false, "FastPackBc7RgbPartialAnalytical: no candidate");
                }

#if DEBUG
                Debug.Assert(Bc7fCommon.CalcSse(in block, pixels) == bestActualSse);
#endif

                return bestActualSse;
            }
        }

        // =====================================================================
        // Top-level RGBA encoders
        // =====================================================================

        /// <summary>
        /// C++ <c>bc7f::fast_pack_bc7_rgba_analytical</c> (basisu_transcoder.cpp).
        /// Assumes the block HAS alpha (with <see cref="Bc7Flags.C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA"/>, an opaque block
        /// is routed to the RGB encoder).
        /// </summary>
        public static void FastPackBc7RgbaAnalytical(
            out Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            uint flags = Bc7Flags.C_PACK_BC7_FLAG_DEFAULT)
        {
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16.", nameof(pixels));
            Debug.Assert(Bc7fCommon.G_BC7_4BIT_LS_TAB[1].X != 0.0f);

            block = default;

            if (ExactOpaqueToRgb(pixels, flags))
            {
                if ((flags & Bc7Flags.C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB) != 0u)
                    FastPackBc7RgbPartialAnalytical(out block, pixels, flags);
                else
                    FastPackBc7RgbAnalytical(out block, pixels, flags);
                return;
            }

            unchecked
            {
                uint fc = Px32(pixels[0]);
                if (fc == Px32(pixels[15]))
                {
                    int k = 1;
                    while (k < 15)
                    {
                        if (Px32(pixels[k]) != fc)
                            break;
                        k++;
                    }

                    if (k == 15)
                    {
                        Bc7fPack.PackMode5Solid(out block, pixels[0]);
                        return;
                    }
                }

                int totalR = 0, totalG = 0, totalB = 0, totalA = 0;
                int minR = 255, minG = 255, minB = 255, minA = 255;
                int maxR = 0, maxG = 0, maxB = 0, maxA = 0;

                for (int idx = 0; idx < 16; idx++)
                {
                    ColorRgba px = pixels[idx];
                    int r = px.R;
                    int g = px.G;
                    int b = px.B;
                    int a = px.A;

                    totalR += r;
                    totalG += g;
                    totalB += b;
                    totalA += a;

                    minR = Minimum(minR, r);
                    minG = Minimum(minG, g);
                    minB = Minimum(minB, b);
                    minA = Minimum(minA, a);
                    maxR = Maximum(maxR, r);
                    maxG = Maximum(maxG, g);
                    maxB = Maximum(maxB, b);
                    maxA = Maximum(maxA, a);
                }

                Debug.Assert(minR != maxR || minG != maxG || minB != maxB || minA != maxA);

                int meanR = (totalR + 8) >> 4;
                int meanG = (totalG + 8) >> 4;
                int meanB = (totalB + 8) >> 4;
                int meanA = (totalA + 8) >> 4;

                // covar rows: 0=rr 1=rg 2=rb 3=ra / 4=gg 5=gb 6=ga / 7=bb 8=ba / 9=aa
                Span<int> icov4 = stackalloc int[10];

                for (int idx = 0; idx < 16; idx++)
                {
                    ColorRgba px = pixels[idx];
                    int r = (int)px.R - meanR;
                    int g = (int)px.G - meanG;
                    int b = (int)px.B - meanB;
                    int a = (int)px.A - meanA;

                    icov4[0] += r * r;
                    icov4[1] += r * g;
                    icov4[2] += r * b;
                    icov4[3] += r * a;
                    icov4[4] += g * g;
                    icov4[5] += g * b;
                    icov4[6] += g * a;
                    icov4[7] += b * b;
                    icov4[8] += b * a;
                    icov4[9] += a * a;
                }

                int blockMaxVar4 = Maximum4(icov4[0], icov4[4], icov4[7], icov4[9]);
                Debug.Assert(blockMaxVar4 != 0);

                int desiredDpChan = -1;

                if ((flags & Bc7Flags.C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGBA) != 0u
                    && blockMaxVar4 >= DP_BLOCK_VAR_THRESH_RGBA)
                {
                    float rVar = (float)icov4[0];
                    float gVar = (float)icov4[4];
                    float bVar = (float)icov4[7];
                    float aVar = (float)icov4[9];

                    bool hasA = icov4[9] > 0;

                    if (hasA)
                    {
                        float p03 = icov4[0] != 0 ? (float)MathF.Abs((float)((float)icov4[3] / (float)MathF.Sqrt((float)(rVar * aVar)))) : 1.0f;
                        float p13 = icov4[4] != 0 ? (float)MathF.Abs((float)((float)icov4[6] / (float)MathF.Sqrt((float)(gVar * aVar)))) : 1.0f;
                        float p23 = icov4[7] != 0 ? (float)MathF.Abs((float)((float)icov4[8] / (float)MathF.Sqrt((float)(bVar * aVar)))) : 1.0f;

                        float minP = Minimum3(p03, p13, p23);
                        if (minP < ALPHA_DECORR_THRESHOLD)
                            desiredDpChan = 3;
                    }

                    if (desiredDpChan < 0 && (flags & Bc7Flags.C_PACK_BC7_FLAG_DISABLE_RGB_DUAL_PLANE) == 0u)
                    {
                        bool hasR = icov4[0] > 16;
                        bool hasG = icov4[4] > 16;
                        bool hasB = icov4[7] > 16;
                        uint totalActiveChansRgb = (hasR ? 1u : 0u) + (hasG ? 1u : 0u) + (hasB ? 1u : 0u);

                        if (totalActiveChansRgb >= 2u)
                        {
                            float rgCorr = (hasR && hasG) ? (float)MathF.Abs((float)((float)icov4[1] / (float)MathF.Sqrt((float)(rVar * gVar)))) : 1.0f;
                            float rbCorr = (hasR && hasB) ? (float)MathF.Abs((float)((float)icov4[2] / (float)MathF.Sqrt((float)(rVar * bVar)))) : 1.0f;
                            float gbCorr = (hasG && hasB) ? (float)MathF.Abs((float)((float)icov4[5] / (float)MathF.Sqrt((float)(gVar * bVar)))) : 1.0f;

                            float minP = Minimum3(rgCorr, rbCorr, gbCorr);
                            if (minP < STRONG_DECORR_THRESH_RGBA)
                            {
                                if (totalActiveChansRgb == 2u)
                                {
                                    if (!hasR)
                                        desiredDpChan = 1;
                                    else if (!hasG)
                                        desiredDpChan = 0;
                                    else
                                        desiredDpChan = 0;
                                }
                                else
                                {
                                    if (rgCorr < gbCorr && rbCorr < gbCorr)
                                        desiredDpChan = 0;
                                    else if (rgCorr < rbCorr && gbCorr < rbCorr)
                                        desiredDpChan = 1;
                                    else
                                        desiredDpChan = 2;
                                }
                            }
                        }
                    }
                }

                if ((flags & Bc7Flags.C_PACK_BC7_FLAG_USE_TRIVIAL_MODE6) != 0u
                    && desiredDpChan == -1
                    && blockMaxVar4 < TRIVIAL_BLOCK_THRESH_RGBA)
                {
                    int tLowC = int.MaxValue;
                    int tHighC = 0;

                    for (int idx = 0; idx < 16; idx++)
                    {
                        ColorRgba px = pixels[idx];
                        int y = (16 * 2) * (int)px.R
                            + (16 * 4) * (int)px.G
                            + 16 * (int)px.B
                            + (16 * 4) * (int)px.A;
                        Debug.Assert((y & 0xF) == 0);
                        y += idx;
                        tLowC = Minimum(tLowC, y);
                        tHighC = Maximum(tHighC, y);
                    }

                    tLowC &= 0xF;
                    tHighC &= 0xF;

                    int tp0, tp1, tlr, tlg, tlb, tla, thr, thg, thb, tha;

                    if ((flags & Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0u)
                    {
                        Bc7fCommon.FastOptQ7IntRgba(pixels[tLowC], out tlr, out tlg, out tlb, out tla, out tp0);
                        Bc7fCommon.FastOptQ7IntRgba(pixels[tHighC], out thr, out thg, out thb, out tha, out tp1);
                    }
                    else
                    {
                        tp0 = pixels[tLowC].A > 128 ? 1 : 0;
                        tp1 = pixels[tHighC].A > 128 ? 1 : 0;

                        tlr = Bc7fCommon.To7Pbit(pixels[tLowC].R, tp0);
                        tlg = Bc7fCommon.To7Pbit(pixels[tLowC].G, tp0);
                        tlb = Bc7fCommon.To7Pbit(pixels[tLowC].B, tp0);
                        tla = Bc7fCommon.To7Pbit(pixels[tLowC].A, tp0);
                        thr = Bc7fCommon.To7Pbit(pixels[tHighC].R, tp1);
                        thg = Bc7fCommon.To7Pbit(pixels[tHighC].G, tp1);
                        thb = Bc7fCommon.To7Pbit(pixels[tHighC].B, tp1);
                        tha = Bc7fCommon.To7Pbit(pixels[tHighC].A, tp1);
                    }

                    Span<byte> tCurWeights = stackalloc byte[16];
                    Bc7fCommon.EvalWeightsMode6Rgba(
                        pixels, tCurWeights, tlr, tlg, tlb, tla, tp0, thr, thg, thb, tha, tp1);

                    Bc7fPack.EncodeMode6RgbaBlock(
                        out block,
                        (uint)tlr,
                        (uint)tlg,
                        (uint)tlb,
                        (uint)tla,
                        (uint)tp0,
                        (uint)thr,
                        (uint)thg,
                        (uint)thb,
                        (uint)tha,
                        (uint)tp1,
                        tCurWeights);

                    return;
                }

                Span<float> cov4 = stackalloc float[10];
                for (int idx = 0; idx < 10; idx++)
                    cov4[idx] = (float)icov4[idx];

                Span<float> split = stackalloc float[4];
                bool hasPca = Bc7fCommon.ComputePca4D(
                    cov4,
                    out float x1,
                    out float y1,
                    out float z1,
                    out float w1,
                    out float mode6SlamToLineSseEst,
                    out float mode6OrthoRatio,
                    split);
                float splitX1 = split[0];
                float splitY1 = split[1];
                float splitZ1 = split[2];
                float splitW1 = split[3];

                Span<int> spans = stackalloc int[4];
                spans[0] = maxR - minR;
                spans[1] = maxG - minG;
                spans[2] = maxB - minB;
                spans[3] = maxA - minA;
                float mode6SseEst = (float)(mode6SlamToLineSseEst
                    + Bc7fCommon.AnalyticalQuantEstSse(128, 16, 4, spans, ReadOnlySpan<float>.Empty, 1.0f, 16));

                bool tryMode7 = (flags & Bc7Flags.C_PACK_BC7_FLAG_USE_2_SUBSETS_RGBA) != 0u
                    && blockMaxVar4 >= MIN_BLOCK_MAX_VAR_23SUBSETS_RGBA
                    && ((mode6OrthoRatio > ORTHO_RATIO_23SUBSET_RATIO_THRESH_RGBA
                        && mode6SlamToLineSseEst >= HIGH_ORTHO_ENERGY_THRESH_RGBA)
                        || mode6SlamToLineSseEst >= ABS_ORTHO_ENERGY_BYPASS_THRESH_RGBA);

                if (tryMode7)
                {
                    if (desiredDpChan >= 0)
                    {
                        if (PackMode45Or7RgbaAnalytical(
                            ref block,
                            pixels,
                            (uint)desiredDpChan,
                            splitX1,
                            splitY1,
                            splitZ1,
                            splitW1,
                            meanR,
                            meanG,
                            meanB,
                            meanA,
                            mode6SseEst,
                            flags))
                        {
                            return;
                        }
                    }
                    else if (Bc7fMode45_7.PackMode7Rgba(
                        ref block,
                        pixels,
                        splitX1,
                        splitY1,
                        splitZ1,
                        splitW1,
                        meanR,
                        meanG,
                        meanB,
                        meanA,
                        mode6SseEst,
                        flags))
                    {
                        return;
                    }
                }
                else if (desiredDpChan >= 0
                    && Bc7fMode45_7.PackMode4Or5(ref block, pixels, (uint)desiredDpChan, mode6SseEst, flags))
                {
                    return;
                }

                // Fall back to mode 6
                int saxisR = 256, saxisG = 256, saxisB = 256, saxisA = 256;
                if (hasPca)
                {
                    saxisR = DetOps.F32ToI32Sat((float)(x1 * 2048.0f));
                    saxisG = DetOps.F32ToI32Sat((float)(y1 * 2048.0f));
                    saxisB = DetOps.F32ToI32Sat((float)(z1 * 2048.0f));
                    saxisA = DetOps.F32ToI32Sat((float)(w1 * 2048.0f));
                }

                saxisR = (int)((uint)saxisR << 4);
                saxisG = (int)((uint)saxisG << 4);
                saxisB = (int)((uint)saxisB << 4);
                saxisA = (int)((uint)saxisA << 4);

                int lowDot = int.MaxValue;
                int highDot = int.MinValue;

                for (int i = 0; i < 16; i += 4)
                {
                    Debug.Assert((Dot4(pixels[i], saxisR, saxisG, saxisB, saxisA, 0u) & 0xF) == 0);
                    Debug.Assert((Dot4(pixels[i + 1], saxisR, saxisG, saxisB, saxisA, 0u) & 0xF) == 0);
                    Debug.Assert((Dot4(pixels[i + 2], saxisR, saxisG, saxisB, saxisA, 0u) & 0xF) == 0);
                    Debug.Assert((Dot4(pixels[i + 3], saxisR, saxisG, saxisB, saxisA, 0u) & 0xF) == 0);

                    int dot0 = Dot4(pixels[i], saxisR, saxisG, saxisB, saxisA, (uint)i);
                    int dot1 = Dot4(pixels[i + 1], saxisR, saxisG, saxisB, saxisA, (uint)(i + 1));
                    int dot2 = Dot4(pixels[i + 2], saxisR, saxisG, saxisB, saxisA, (uint)(i + 2));
                    int dot3 = Dot4(pixels[i + 3], saxisR, saxisG, saxisB, saxisA, (uint)(i + 3));

                    int minD01 = Minimum(dot0, dot1);
                    int maxD01 = Maximum(dot0, dot1);

                    int minD23 = Minimum(dot2, dot3);
                    int maxD23 = Maximum(dot2, dot3);

                    int minD = Minimum(minD01, minD23);
                    int maxD = Maximum(maxD01, maxD23);

                    lowDot = Minimum(lowDot, minD);
                    highDot = Maximum(highDot, maxD);
                }

                int lowC = lowDot & 15;
                int highC = highDot & 15;

                int p0, p1, lr, lg, lb, la, hr, hg, hb, ha;

                if ((flags & Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0u)
                {
                    Bc7fCommon.FastOptQ7IntRgba(pixels[lowC], out lr, out lg, out lb, out la, out p0);
                    Bc7fCommon.FastOptQ7IntRgba(pixels[highC], out hr, out hg, out hb, out ha, out p1);
                }
                else
                {
                    p0 = pixels[lowC].A > 128 ? 1 : 0;
                    p1 = pixels[highC].A > 128 ? 1 : 0;

                    lr = Bc7fCommon.To7Pbit(pixels[lowC].R, p0);
                    lg = Bc7fCommon.To7Pbit(pixels[lowC].G, p0);
                    lb = Bc7fCommon.To7Pbit(pixels[lowC].B, p0);
                    la = Bc7fCommon.To7Pbit(pixels[lowC].A, p0);
                    hr = Bc7fCommon.To7Pbit(pixels[highC].R, p1);
                    hg = Bc7fCommon.To7Pbit(pixels[highC].G, p1);
                    hb = Bc7fCommon.To7Pbit(pixels[highC].B, p1);
                    ha = Bc7fCommon.To7Pbit(pixels[highC].A, p1);
                }

                Span<byte> curWeights = stackalloc byte[16];
                Bc7fCommon.EvalWeightsMode6Rgba(pixels, curWeights, lr, lg, lb, la, p0, hr, hg, hb, ha, p1);

                Vec4F xl = default;
                Vec4F xh = default;
                bool res = Bc7fCommon.ComputeLeastSquaresEndpoints4D(
                    16u,
                    curWeights,
                    16u,
                    Bc7fCommon.G_BC7_4BIT_LS_TAB,
                    ref xl,
                    ref xh,
                    pixels,
                    (float)totalR,
                    (float)totalG,
                    (float)totalB,
                    (float)totalA);

                if (res)
                {
                    if ((flags & Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0u)
                    {
                        Bc7fCommon.FastOptQ7FltRgba(xl.X, xl.Y, xl.Z, xl.W, out lr, out lg, out lb, out la, out p0);
                        Bc7fCommon.FastOptQ7FltRgba(xh.X, xh.Y, xh.Z, xh.W, out hr, out hg, out hb, out ha, out p1);
                    }
                    else
                    {
                        p0 = xl.W >= 129.0f ? 1 : 0;
                        lr = Bc7fCommon.To7F(xl.X, p0);
                        lg = Bc7fCommon.To7F(xl.Y, p0);
                        lb = Bc7fCommon.To7F(xl.Z, p0);
                        la = Bc7fCommon.To7F(xl.W, p0);

                        p1 = xh.W >= 129.0f ? 1 : 0;
                        hr = Bc7fCommon.To7F(xh.X, p1);
                        hg = Bc7fCommon.To7F(xh.Y, p1);
                        hb = Bc7fCommon.To7F(xh.Z, p1);
                        ha = Bc7fCommon.To7F(xh.W, p1);
                    }

                    Bc7fCommon.EvalWeightsMode6Rgba(pixels, curWeights, lr, lg, lb, la, p0, hr, hg, hb, ha, p1);
                }

                Bc7fPack.EncodeMode6RgbaBlock(
                    out block,
                    (uint)lr,
                    (uint)lg,
                    (uint)lb,
                    (uint)la,
                    (uint)p0,
                    (uint)hr,
                    (uint)hg,
                    (uint)hb,
                    (uint)ha,
                    (uint)p1,
                    curWeights);
            }
        }

        /// <summary>
        /// C++ <c>bc7f::fast_pack_bc7_rgba_partial_analytical</c> (basisu_transcoder.cpp).
        /// Returns the block's actual SSE (0 for a solid block; with <see cref="Bc7Flags.C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA"/>,
        /// an opaque block's RGBA SSE from the RGB encoder).
        /// </summary>
        public static uint FastPackBc7RgbaPartialAnalytical(
            out Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            uint flags = Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL)
        {
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16.", nameof(pixels));
            Debug.Assert(Bc7fCommon.G_BC7_4BIT_LS_TAB[1].X != 0.0f);

            block = default;

            // Opaque in, opaque out (see ExactOpaqueToRgb). Returns the block's RGBA SSE either way
            // (the analytical RGB encoder doesn't compute it).
            if (ExactOpaqueToRgb(pixels, flags))
            {
                if ((flags & Bc7Flags.C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB) != 0u)
                    return FastPackBc7RgbPartialAnalytical(out block, pixels, flags);
                FastPackBc7RgbAnalytical(out block, pixels, flags);
                return Bc7fCommon.CalcSse(in block, pixels);
            }

            unchecked
            {
                uint fc = Px32(pixels[0]);
                if (fc == Px32(pixels[15]))
                {
                    int k = 1;
                    while (k < 15)
                    {
                        if (Px32(pixels[k]) != fc)
                            break;
                        k++;
                    }

                    if (k == 15)
                    {
                        Bc7fPack.PackMode5Solid(out block, pixels[0]);
                        return 0u;
                    }
                }

                int totalR = 0, totalG = 0, totalB = 0, totalA = 0;
#if DEBUG
                int minR = 255, minG = 255, minB = 255, minA = 255;
                int maxR = 0, maxG = 0, maxB = 0, maxA = 0;
#endif

                for (int idx = 0; idx < 16; idx++)
                {
                    ColorRgba px = pixels[idx];
                    int r = px.R;
                    int g = px.G;
                    int b = px.B;
                    int a = px.A;

                    totalR += r;
                    totalG += g;
                    totalB += b;
                    totalA += a;

#if DEBUG
                    minR = Minimum(minR, r);
                    minG = Minimum(minG, g);
                    minB = Minimum(minB, b);
                    minA = Minimum(minA, a);
                    maxR = Maximum(maxR, r);
                    maxG = Maximum(maxG, g);
                    maxB = Maximum(maxB, b);
                    maxA = Maximum(maxA, a);
#endif
                }

#if DEBUG
                Debug.Assert(minR != maxR || minG != maxG || minB != maxB || minA != maxA);
#endif

                int meanR = (totalR + 8) >> 4;
                int meanG = (totalG + 8) >> 4;
                int meanB = (totalB + 8) >> 4;
                int meanA = (totalA + 8) >> 4;

                Span<int> icov4 = stackalloc int[10];

                for (int idx = 0; idx < 16; idx++)
                {
                    ColorRgba px = pixels[idx];
                    int r = (int)px.R - meanR;
                    int g = (int)px.G - meanG;
                    int b = (int)px.B - meanB;
                    int a = (int)px.A - meanA;

                    icov4[0] += r * r;
                    icov4[1] += r * g;
                    icov4[2] += r * b;
                    icov4[3] += r * a;
                    icov4[4] += g * g;
                    icov4[5] += g * b;
                    icov4[6] += g * a;
                    icov4[7] += b * b;
                    icov4[8] += b * a;
                    icov4[9] += a * a;
                }

                int blockMaxVar4 = Maximum4(icov4[0], icov4[4], icov4[7], icov4[9]);
                Debug.Assert(blockMaxVar4 != 0);

                int desiredDpChan = -1;

                bool nonAnalyticalFlag = (flags & Bc7Flags.C_PACK_BC7_FLAG_NON_ANALYTICAL_RGBA) != 0u;
                if (nonAnalyticalFlag)
                {
                    Debug.Assert((flags & Bc7Flags.C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA) != 0u);
                }

                if ((flags & Bc7Flags.C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGBA) != 0u
                    && ((!nonAnalyticalFlag && blockMaxVar4 >= DP_BLOCK_VAR_THRESH_RGBA)
                        || (nonAnalyticalFlag && blockMaxVar4 > 16)))
                {
                    float rVar = (float)icov4[0];
                    float gVar = (float)icov4[4];
                    float bVar = (float)icov4[7];
                    float aVar = (float)icov4[9];

                    bool hasA = icov4[9] > 0;

                    if (hasA)
                    {
                        float p03 = icov4[0] != 0 ? (float)MathF.Abs((float)((float)icov4[3] / (float)MathF.Sqrt((float)(rVar * aVar)))) : 1.0f;
                        float p13 = icov4[4] != 0 ? (float)MathF.Abs((float)((float)icov4[6] / (float)MathF.Sqrt((float)(gVar * aVar)))) : 1.0f;
                        float p23 = icov4[7] != 0 ? (float)MathF.Abs((float)((float)icov4[8] / (float)MathF.Sqrt((float)(bVar * aVar)))) : 1.0f;

                        float minP = Minimum3(p03, p13, p23);
                        if (minP < ALPHA_DECORR_THRESHOLD)
                            desiredDpChan = 3;
                    }

                    if (desiredDpChan < 0 && (flags & Bc7Flags.C_PACK_BC7_FLAG_DISABLE_RGB_DUAL_PLANE) == 0u)
                    {
                        bool hasR = icov4[0] > 16;
                        bool hasG = icov4[4] > 16;
                        bool hasB = icov4[7] > 16;
                        uint totalActiveChansRgb = (hasR ? 1u : 0u) + (hasG ? 1u : 0u) + (hasB ? 1u : 0u);

                        if (totalActiveChansRgb >= 2u)
                        {
                            float rgCorr = (hasR && hasG) ? (float)MathF.Abs((float)((float)icov4[1] / (float)MathF.Sqrt((float)(rVar * gVar)))) : 1.0f;
                            float rbCorr = (hasR && hasB) ? (float)MathF.Abs((float)((float)icov4[2] / (float)MathF.Sqrt((float)(rVar * bVar)))) : 1.0f;
                            float gbCorr = (hasG && hasB) ? (float)MathF.Abs((float)((float)icov4[5] / (float)MathF.Sqrt((float)(gVar * bVar)))) : 1.0f;

                            float minP = Minimum3(rgCorr, rbCorr, gbCorr);
                            float decorrThresh = nonAnalyticalFlag ? 0.999f : STRONG_DECORR_THRESH_RGBA;

                            if (minP < decorrThresh)
                            {
                                if (totalActiveChansRgb == 2u)
                                {
                                    if (!hasR)
                                        desiredDpChan = 1;
                                    else if (!hasG)
                                        desiredDpChan = 0;
                                    else
                                        desiredDpChan = 0;
                                }
                                else
                                {
                                    if (rgCorr < gbCorr && rbCorr < gbCorr)
                                        desiredDpChan = 0;
                                    else if (rgCorr < rbCorr && gbCorr < rbCorr)
                                        desiredDpChan = 1;
                                    else
                                        desiredDpChan = 2;
                                }
                            }
                        }
                    }
                }

                if ((flags & Bc7Flags.C_PACK_BC7_FLAG_USE_TRIVIAL_MODE6) != 0u
                    && desiredDpChan == -1
                    && blockMaxVar4 < TRIVIAL_BLOCK_THRESH_RGBA)
                {
                    int tLowC = int.MaxValue;
                    int tHighC = 0;

                    for (int idx = 0; idx < 16; idx++)
                    {
                        ColorRgba px = pixels[idx];
                        int y = (16 * 2) * (int)px.R
                            + (16 * 4) * (int)px.G
                            + 16 * (int)px.B
                            + (16 * 4) * (int)px.A;
                        Debug.Assert((y & 0xF) == 0);
                        y += idx;
                        tLowC = Minimum(tLowC, y);
                        tHighC = Maximum(tHighC, y);
                    }

                    tLowC &= 0xF;
                    tHighC &= 0xF;

                    int tp0, tp1, tlr, tlg, tlb, tla, thr, thg, thb, tha;

                    if ((flags & Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0u)
                    {
                        Bc7fCommon.FastOptQ7IntRgba(pixels[tLowC], out tlr, out tlg, out tlb, out tla, out tp0);
                        Bc7fCommon.FastOptQ7IntRgba(pixels[tHighC], out thr, out thg, out thb, out tha, out tp1);
                    }
                    else
                    {
                        tp0 = pixels[tLowC].A > 128 ? 1 : 0;
                        tp1 = pixels[tHighC].A > 128 ? 1 : 0;

                        tlr = Bc7fCommon.To7Pbit(pixels[tLowC].R, tp0);
                        tlg = Bc7fCommon.To7Pbit(pixels[tLowC].G, tp0);
                        tlb = Bc7fCommon.To7Pbit(pixels[tLowC].B, tp0);
                        tla = Bc7fCommon.To7Pbit(pixels[tLowC].A, tp0);
                        thr = Bc7fCommon.To7Pbit(pixels[tHighC].R, tp1);
                        thg = Bc7fCommon.To7Pbit(pixels[tHighC].G, tp1);
                        thb = Bc7fCommon.To7Pbit(pixels[tHighC].B, tp1);
                        tha = Bc7fCommon.To7Pbit(pixels[tHighC].A, tp1);
                    }

                    Span<byte> tCurWeights = stackalloc byte[16];
                    uint tMode6ActualSse = Bc7fCommon.EvalWeightsMode6RgbaSse(
                        pixels, tCurWeights, tlr, tlg, tlb, tla, tp0, thr, thg, thb, tha, tp1);

                    Bc7fPack.EncodeMode6RgbaBlock(
                        out block,
                        (uint)tlr,
                        (uint)tlg,
                        (uint)tlb,
                        (uint)tla,
                        (uint)tp0,
                        (uint)thr,
                        (uint)thg,
                        (uint)thb,
                        (uint)tha,
                        (uint)tp1,
                        tCurWeights);

#if DEBUG
                    Debug.Assert(Bc7fCommon.CalcSse(in block, pixels) == tMode6ActualSse);
#endif

                    return tMode6ActualSse;
                }

                Span<float> cov4 = stackalloc float[10];
                for (int idx = 0; idx < 10; idx++)
                    cov4[idx] = (float)icov4[idx];

                Span<float> split = stackalloc float[4];
                bool hasPca = Bc7fCommon.ComputePca4D(
                    cov4,
                    out float x1,
                    out float y1,
                    out float z1,
                    out float w1,
                    out float mode6SlamToLineSseEst,
                    out float mode6OrthoRatio,
                    split);
                float splitX1 = split[0];
                float splitY1 = split[1];
                float splitZ1 = split[2];
                float splitW1 = split[3];

                // Fall back to mode 6
                int saxisR = 256, saxisG = 256, saxisB = 256, saxisA = 256;
                if (hasPca)
                {
                    saxisR = DetOps.F32ToI32Sat((float)(x1 * 2048.0f));
                    saxisG = DetOps.F32ToI32Sat((float)(y1 * 2048.0f));
                    saxisB = DetOps.F32ToI32Sat((float)(z1 * 2048.0f));
                    saxisA = DetOps.F32ToI32Sat((float)(w1 * 2048.0f));
                }

                saxisR = (int)((uint)saxisR << 4);
                saxisG = (int)((uint)saxisG << 4);
                saxisB = (int)((uint)saxisB << 4);
                saxisA = (int)((uint)saxisA << 4);

                int lowDot = int.MaxValue;
                int highDot = int.MinValue;

                for (int i = 0; i < 16; i += 4)
                {
                    Debug.Assert((Dot4(pixels[i], saxisR, saxisG, saxisB, saxisA, 0u) & 0xF) == 0);
                    Debug.Assert((Dot4(pixels[i + 1], saxisR, saxisG, saxisB, saxisA, 0u) & 0xF) == 0);
                    Debug.Assert((Dot4(pixels[i + 2], saxisR, saxisG, saxisB, saxisA, 0u) & 0xF) == 0);
                    Debug.Assert((Dot4(pixels[i + 3], saxisR, saxisG, saxisB, saxisA, 0u) & 0xF) == 0);

                    int dot0 = Dot4(pixels[i], saxisR, saxisG, saxisB, saxisA, (uint)i);
                    int dot1 = Dot4(pixels[i + 1], saxisR, saxisG, saxisB, saxisA, (uint)(i + 1));
                    int dot2 = Dot4(pixels[i + 2], saxisR, saxisG, saxisB, saxisA, (uint)(i + 2));
                    int dot3 = Dot4(pixels[i + 3], saxisR, saxisG, saxisB, saxisA, (uint)(i + 3));

                    int minD01 = Minimum(dot0, dot1);
                    int maxD01 = Maximum(dot0, dot1);

                    int minD23 = Minimum(dot2, dot3);
                    int maxD23 = Maximum(dot2, dot3);

                    int minD = Minimum(minD01, minD23);
                    int maxD = Maximum(maxD01, maxD23);

                    lowDot = Minimum(lowDot, minD);
                    highDot = Maximum(highDot, maxD);
                }

                int lowC = lowDot & 15;
                int highC = highDot & 15;

                int p0, p1, lr, lg, lb, la, hr, hg, hb, ha;

                if ((flags & Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0u)
                {
                    Bc7fCommon.FastOptQ7IntRgba(pixels[lowC], out lr, out lg, out lb, out la, out p0);
                    Bc7fCommon.FastOptQ7IntRgba(pixels[highC], out hr, out hg, out hb, out ha, out p1);
                }
                else
                {
                    p0 = pixels[lowC].A > 128 ? 1 : 0;
                    p1 = pixels[highC].A > 128 ? 1 : 0;

                    lr = Bc7fCommon.To7Pbit(pixels[lowC].R, p0);
                    lg = Bc7fCommon.To7Pbit(pixels[lowC].G, p0);
                    lb = Bc7fCommon.To7Pbit(pixels[lowC].B, p0);
                    la = Bc7fCommon.To7Pbit(pixels[lowC].A, p0);
                    hr = Bc7fCommon.To7Pbit(pixels[highC].R, p1);
                    hg = Bc7fCommon.To7Pbit(pixels[highC].G, p1);
                    hb = Bc7fCommon.To7Pbit(pixels[highC].B, p1);
                    ha = Bc7fCommon.To7Pbit(pixels[highC].A, p1);
                }

                Span<byte> curWeights = stackalloc byte[16];
                uint mode6ActualSse = Bc7fCommon.EvalWeightsMode6RgbaSse(
                    pixels, curWeights, lr, lg, lb, la, p0, hr, hg, hb, ha, p1);

                if (mode6ActualSse != 0u)
                {
                    Vec4F xl = default;
                    Vec4F xh = default;
                    bool res = Bc7fCommon.ComputeLeastSquaresEndpoints4D(
                        16u,
                        curWeights,
                        16u,
                        Bc7fCommon.G_BC7_4BIT_LS_TAB,
                        ref xl,
                        ref xh,
                        pixels,
                        (float)totalR,
                        (float)totalG,
                        (float)totalB,
                        (float)totalA);

                    if (res)
                    {
                        int trialP0, trialP1, trialLr, trialLg, trialLb, trialLa, trialHr, trialHg, trialHb, trialHa;

                        if ((flags & Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT_MODE6) != 0u)
                        {
                            Bc7fCommon.FastOptQ7FltRgba(
                                xl.X, xl.Y, xl.Z, xl.W,
                                out trialLr, out trialLg, out trialLb, out trialLa, out trialP0);
                            Bc7fCommon.FastOptQ7FltRgba(
                                xh.X, xh.Y, xh.Z, xh.W,
                                out trialHr, out trialHg, out trialHb, out trialHa, out trialP1);
                        }
                        else
                        {
                            trialP0 = xl.W >= 129.0f ? 1 : 0;
                            trialLr = Bc7fCommon.To7F(xl.X, trialP0);
                            trialLg = Bc7fCommon.To7F(xl.Y, trialP0);
                            trialLb = Bc7fCommon.To7F(xl.Z, trialP0);
                            trialLa = Bc7fCommon.To7F(xl.W, trialP0);

                            trialP1 = xh.W >= 129.0f ? 1 : 0;
                            trialHr = Bc7fCommon.To7F(xh.X, trialP1);
                            trialHg = Bc7fCommon.To7F(xh.Y, trialP1);
                            trialHb = Bc7fCommon.To7F(xh.Z, trialP1);
                            trialHa = Bc7fCommon.To7F(xh.W, trialP1);
                        }

                        Span<byte> trialWeights = stackalloc byte[16];
                        uint mode6LsActualSse = Bc7fCommon.EvalWeightsMode6RgbaSse(
                            pixels,
                            trialWeights,
                            trialLr,
                            trialLg,
                            trialLb,
                            trialLa,
                            trialP0,
                            trialHr,
                            trialHg,
                            trialHb,
                            trialHa,
                            trialP1);

                        if (mode6LsActualSse < mode6ActualSse)
                        {
                            mode6ActualSse = mode6LsActualSse;
                            trialWeights.CopyTo(curWeights);
                            p0 = trialP0;
                            p1 = trialP1;
                            lr = trialLr;
                            lg = trialLg;
                            lb = trialLb;
                            la = trialLa;
                            hr = trialHr;
                            hg = trialHg;
                            hb = trialHb;
                            ha = trialHa;
                        }
                    }
                }

                uint mode7ActualSse = uint.MaxValue;
                Bc7Block mode7CandidateBlock = default;

                uint mode45ActualSse = uint.MaxValue;
                Bc7Block mode45CandidateBlock = default;

                if (mode6ActualSse != 0u)
                {
                    if (nonAnalyticalFlag)
                    {
                        if ((flags & Bc7Flags.C_PACK_BC7_FLAG_USE_2_SUBSETS_RGBA) != 0u)
                        {
                            Bc7fMode45_7.PackMode7Rgba(
                                ref mode7CandidateBlock,
                                pixels,
                                splitX1,
                                splitY1,
                                splitZ1,
                                splitW1,
                                meanR,
                                meanG,
                                meanB,
                                meanA,
                                1e+9f,
                                flags,
                                ref mode7ActualSse);
                        }

                        if ((flags & Bc7Flags.C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGBA) != 0u)
                        {
                            Bc7fMode45_7.PackMode4Or5(
                                ref mode45CandidateBlock,
                                pixels,
                                desiredDpChan >= 0 ? (uint)desiredDpChan : 3u,
                                1e+9f,
                                flags,
                                ref mode45ActualSse);
                        }
                    }
                    else
                    {
                        if ((flags & Bc7Flags.C_PACK_BC7_FLAG_USE_2_SUBSETS_RGBA) != 0u
                            && blockMaxVar4 >= MIN_BLOCK_MAX_VAR_23SUBSETS_RGBA)
                        {
                            bool highOrthoEnergyFlag =
                                (mode6OrthoRatio > ORTHO_RATIO_23SUBSET_RATIO_THRESH_RGBA
                                    && mode6SlamToLineSseEst >= HIGH_ORTHO_ENERGY_THRESH_RGBA)
                                || mode6SlamToLineSseEst >= ABS_ORTHO_ENERGY_BYPASS_THRESH_RGBA;

                            if (highOrthoEnergyFlag)
                            {
                                Bc7fMode45_7.PackMode7Rgba(
                                    ref mode7CandidateBlock,
                                    pixels,
                                    splitX1,
                                    splitY1,
                                    splitZ1,
                                    splitW1,
                                    meanR,
                                    meanG,
                                    meanB,
                                    meanA,
                                    1e+9f,
                                    flags,
                                    ref mode7ActualSse);
                            }
                        }

                        if (desiredDpChan >= 0)
                        {
                            Bc7fMode45_7.PackMode4Or5(
                                ref mode45CandidateBlock,
                                pixels,
                                (uint)desiredDpChan,
                                1e+9f,
                                flags,
                                ref mode45ActualSse);
                        }
                    }
                }

                uint bestActualSse = Minimum3(mode6ActualSse, mode45ActualSse, mode7ActualSse);

                if (mode45ActualSse != uint.MaxValue && bestActualSse == mode45ActualSse)
                {
                    block = mode45CandidateBlock;
                }
                else if (mode7ActualSse != uint.MaxValue && bestActualSse == mode7ActualSse)
                {
                    block = mode7CandidateBlock;
                }
                else
                {
                    Debug.Assert(mode6ActualSse == bestActualSse);

                    Bc7fPack.EncodeMode6RgbaBlock(
                        out block,
                        (uint)lr,
                        (uint)lg,
                        (uint)lb,
                        (uint)la,
                        (uint)p0,
                        (uint)hr,
                        (uint)hg,
                        (uint)hb,
                        (uint)ha,
                        (uint)p1,
                        curWeights);
                }

#if DEBUG
                Debug.Assert(Bc7fCommon.CalcSse(in block, pixels) == bestActualSse);
#endif

                return bestActualSse;
            }
        }

        // =====================================================================
        // Top-level auto dispatchers
        // =====================================================================

        /// <summary>
        /// C++ <c>bc7f::fast_pack_bc7_auto_rgba</c> (basisu_transcoder.cpp): routes to the RGB or RGBA encoder by whether any
        /// alpha is below 255, and to the partially analytical form by the flags. Returns the actual SSE from the
        /// partially analytical encoders, else 0.
        /// </summary>
        public static uint FastPackBc7AutoRgba(
            out Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            uint flags = Bc7Flags.C_PACK_BC7_FLAG_DEFAULT)
        {
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16.", nameof(pixels));

            for (int i = 0; i < 16; i += 4)
            {
                if (pixels[i].A < 255 || pixels[i + 1].A < 255 || pixels[i + 2].A < 255 || pixels[i + 3].A < 255)
                {
                    if ((flags & Bc7Flags.C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA) != 0u)
                        return FastPackBc7RgbaPartialAnalytical(out block, pixels, flags);
                    FastPackBc7RgbaAnalytical(out block, pixels, flags);
                    return 0u;
                }
            }

            if ((flags & Bc7Flags.C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB) != 0u)
                return FastPackBc7RgbPartialAnalytical(out block, pixels, flags);
            FastPackBc7RgbAnalytical(out block, pixels, flags);
            return 0u;
        }

        /// <summary>
        /// C++ <c>bc7f::fast_pack_bc7_auto_rgb</c> (basisu_transcoder.cpp): for opaque blocks (no alpha detection; dispatches
        /// to the RGB encoders by <see cref="Bc7Flags.C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB"/>).
        /// </summary>
        public static uint FastPackBc7AutoRgb(
            out Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            uint flags = Bc7Flags.C_PACK_BC7_FLAG_DEFAULT)
        {
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16.", nameof(pixels));

            if ((flags & Bc7Flags.C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB) != 0u)
                return FastPackBc7RgbPartialAnalytical(out block, pixels, flags);
            FastPackBc7RgbAnalytical(out block, pixels, flags);
            return 0u;
        }

        // =====================================================================
        // Ergonomic 16-byte Span<byte> output overloads (for RtEncode / Bc7fAstc)
        // =====================================================================

        /// <summary>Packs a 4x4 opaque block into <paramref name="blockBytes"/> (16 bytes) via <see cref="FastPackBc7RgbAnalytical(out Bc7Block, ReadOnlySpan{ColorRgba}, uint)"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void FastPackBc7RgbAnalytical(
            Span<byte> blockBytes,
            ReadOnlySpan<ColorRgba> pixels,
            uint flags = Bc7Flags.C_PACK_BC7_FLAG_DEFAULT)
        {
            if (blockBytes.Length < 16)
                throw new ArgumentException("blockBytes must have length >= 16.", nameof(blockBytes));
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16.", nameof(pixels));
            FastPackBc7RgbAnalytical(out Bc7Block block, pixels, flags);
            block.CopyTo(blockBytes);
        }

        /// <summary>Packs a 4x4 opaque block into <paramref name="blockBytes"/> (16 bytes) via <see cref="FastPackBc7RgbPartialAnalytical(out Bc7Block, ReadOnlySpan{ColorRgba}, uint)"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint FastPackBc7RgbPartialAnalytical(
            Span<byte> blockBytes,
            ReadOnlySpan<ColorRgba> pixels,
            uint flags = Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL)
        {
            if (blockBytes.Length < 16)
                throw new ArgumentException("blockBytes must have length >= 16.", nameof(blockBytes));
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16.", nameof(pixels));
            uint sse = FastPackBc7RgbPartialAnalytical(out Bc7Block block, pixels, flags);
            block.CopyTo(blockBytes);
            return sse;
        }

        /// <summary>Packs a 4x4 RGBA block into <paramref name="blockBytes"/> (16 bytes) via <see cref="FastPackBc7RgbaAnalytical(out Bc7Block, ReadOnlySpan{ColorRgba}, uint)"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void FastPackBc7RgbaAnalytical(
            Span<byte> blockBytes,
            ReadOnlySpan<ColorRgba> pixels,
            uint flags = Bc7Flags.C_PACK_BC7_FLAG_DEFAULT)
        {
            if (blockBytes.Length < 16)
                throw new ArgumentException("blockBytes must have length >= 16.", nameof(blockBytes));
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16.", nameof(pixels));
            FastPackBc7RgbaAnalytical(out Bc7Block block, pixels, flags);
            block.CopyTo(blockBytes);
        }

        /// <summary>Packs a 4x4 RGBA block into <paramref name="blockBytes"/> (16 bytes) via <see cref="FastPackBc7RgbaPartialAnalytical(out Bc7Block, ReadOnlySpan{ColorRgba}, uint)"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint FastPackBc7RgbaPartialAnalytical(
            Span<byte> blockBytes,
            ReadOnlySpan<ColorRgba> pixels,
            uint flags = Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL)
        {
            if (blockBytes.Length < 16)
                throw new ArgumentException("blockBytes must have length >= 16.", nameof(blockBytes));
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16.", nameof(pixels));
            uint sse = FastPackBc7RgbaPartialAnalytical(out Bc7Block block, pixels, flags);
            block.CopyTo(blockBytes);
            return sse;
        }

        /// <summary>Packs a 4x4 RGBA block into <paramref name="blockBytes"/> (16 bytes) via <see cref="FastPackBc7AutoRgba(out Bc7Block, ReadOnlySpan{ColorRgba}, uint)"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint FastPackBc7AutoRgba(
            Span<byte> blockBytes,
            ReadOnlySpan<ColorRgba> pixels,
            uint flags = Bc7Flags.C_PACK_BC7_FLAG_DEFAULT)
        {
            if (blockBytes.Length < 16)
                throw new ArgumentException("blockBytes must have length >= 16.", nameof(blockBytes));
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16.", nameof(pixels));
            uint sse = FastPackBc7AutoRgba(out Bc7Block block, pixels, flags);
            block.CopyTo(blockBytes);
            return sse;
        }

        /// <summary>Packs a 4x4 opaque block into <paramref name="blockBytes"/> (16 bytes) via <see cref="FastPackBc7AutoRgb(out Bc7Block, ReadOnlySpan{ColorRgba}, uint)"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint FastPackBc7AutoRgb(
            Span<byte> blockBytes,
            ReadOnlySpan<ColorRgba> pixels,
            uint flags = Bc7Flags.C_PACK_BC7_FLAG_DEFAULT)
        {
            if (blockBytes.Length < 16)
                throw new ArgumentException("blockBytes must have length >= 16.", nameof(blockBytes));
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16.", nameof(pixels));
            uint sse = FastPackBc7AutoRgb(out Bc7Block block, pixels, flags);
            block.CopyTo(blockBytes);
            return sse;
        }
    }
}
