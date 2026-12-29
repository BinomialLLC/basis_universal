// Bc7fMode45_7.cs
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

// C++: transcoder/basisu_transcoder.cpp (bc7f::mode45_est_state, estimate_mode4_or_5,
//      finish_pack_mode4_or_5, pack_mode4_or_5, pack_mode7_rgba)
// Rust: rust/bc7f/src/bc7f/mode45_7.rs

using System;
using System.Diagnostics;
using System.Runtime.CompilerServices;
using BasisUniversal.AstcHelpers;

namespace BasisUniversal.Bc7f
{
    /// <summary>
    /// Intermediate estimate state produced by <see cref="Bc7fMode45_7.EstimateMode4Or5"/> and consumed by
    /// <see cref="Bc7fMode45_7.FinishPackMode4Or5"/>.
    /// Supply a 16-element <c>stackalloc ColorRgba[16]</c> buffer via <see cref="Mode45EstState(Span{ColorRgba})"/>
    /// for zero-GC channel swizzling; if left empty when <c>dpChanIndex != 3</c>, <see cref="Bc7fMode45_7.EstimateMode4Or5"/>
    /// allocates a 16-element array automatically.
    /// C++: <c>bc7f::mode45_est_state</c> | Rust: <c>mode45_7::Mode45EstState</c>
    /// </summary>
    public ref struct Mode45EstState
    {
        /// <summary>Channel-swizzled copy of the block pixels when <see cref="DpChanIndex"/> != 3.</summary>
        public Span<ColorRgba> SwizzledPixels;
        /// <summary>Separate-plane channel index (0..3; 3 = alpha, no rotation).</summary>
        public uint DpChanIndex;
        /// <summary>Low RGB endpoint pixel index (0..15).</summary>
        public int LowC;
        /// <summary>High RGB endpoint pixel index (0..15).</summary>
        public int HighC;
        /// <summary>Minimum value of the separate plane.</summary>
        public int MinA;
        /// <summary>Maximum value of the separate plane.</summary>
        public int MaxA;
        /// <summary>Sum of rotated R channel across all 16 pixels.</summary>
        public int TotalR;
        /// <summary>Sum of rotated G channel across all 16 pixels.</summary>
        public int TotalG;
        /// <summary>Sum of rotated B channel across all 16 pixels.</summary>
        public int TotalB;
        /// <summary>Sum of rotated A (separate plane) channel across all 16 pixels.</summary>
        public int TotalA;
        /// <summary>Winning analytical SSE estimate.</summary>
        public float SseEst;
        /// <summary><c>0</c> = mode 5, <c>1</c> = mode 4 rgb3/a2, <c>2</c> = mode 4 rgb2/a3.</summary>
        public byte Submode;

        /// <summary>
        /// Initializes a zeroed <see cref="Mode45EstState"/> backed by a caller-provided swizzle buffer
        /// (typically <c>stackalloc ColorRgba[16]</c>).
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public Mode45EstState(Span<ColorRgba> swizzledPixelsBuffer)
        {
            SwizzledPixels = swizzledPixelsBuffer;
            DpChanIndex = 0u;
            LowC = 0;
            HighC = 0;
            MinA = 0;
            MaxA = 0;
            TotalR = 0;
            TotalG = 0;
            TotalB = 0;
            TotalA = 0;
            SseEst = 0.0f;
            Submode = 0;
        }
    }

    /// <summary>
    /// Analytical BC7 mode 4/5 (dual plane) and mode 7 (2-subset RGBA) packers.
    /// C++: <c>bc7f::pack_mode4_or_5</c>, <c>bc7f::pack_mode7_rgba</c> (<c>basisu_transcoder.cpp</c>)
    /// | Rust: <c>rust/bc7f/src/bc7f/mode45_7.rs</c>
    /// </summary>
    public static class Bc7fMode45_7
    {
        /// <summary>C++ <c>basisu::minimum(S a, S b)</c> on <c>float</c> (<c>basisu_containers.h</c>): <c>(a &lt; b) ? a : b</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static float MinimumF2(float a, float b) => a < b ? a : b;

        /// <summary>
        /// Analytically picks mode 5 or mode 4 (RGB 3-bit / A 2-bit, or RGB 2-bit / A 3-bit) without packing.
        /// Always writes <paramref name="finalSseEst"/>. Returns <see langword="false"/> on bail-out
        /// (<c>bestSseEst &gt;= sseEstToBeat</c>).
        /// C++: <c>bc7f::estimate_mode4_or_5</c> | Rust: <c>mode45_7::estimate_mode4_or_5</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool EstimateMode4Or5(
            ref Mode45EstState outState,
            ReadOnlySpan<ColorRgba> origPixels,
            uint dpChanIndex,
            float sseEstToBeat,
            uint flags,
            out float finalSseEst)
        {
            Debug.Assert(dpChanIndex < 4u);
            Debug.Assert(origPixels.Length >= 16);
            _ = flags;

            unchecked
            {
                ReadOnlySpan<ColorRgba> pixels;
                if (dpChanIndex == 3u)
                {
                    pixels = origPixels;
                }
                else
                {
                    if (outState.SwizzledPixels.Length < 16)
                        outState.SwizzledPixels = new ColorRgba[16];
                    Span<ColorRgba> swiz = outState.SwizzledPixels;
                    int ch = (int)(dpChanIndex & 3u);
                    switch (ch)
                    {
                        case 0:
                            for (int k = 0; k < 16; k++)
                            {
                                ColorRgba px = origPixels[k];
                                swiz[k] = new ColorRgba(px.A, px.G, px.B, px.R);
                            }
                            break;
                        case 1:
                            for (int k = 0; k < 16; k++)
                            {
                                ColorRgba px = origPixels[k];
                                swiz[k] = new ColorRgba(px.R, px.A, px.B, px.G);
                            }
                            break;
                        case 2:
                            for (int k = 0; k < 16; k++)
                            {
                                ColorRgba px = origPixels[k];
                                swiz[k] = new ColorRgba(px.R, px.G, px.A, px.B);
                            }
                            break;
                        default:
                            for (int k = 0; k < 16; k++)
                                swiz[k] = origPixels[k];
                            break;
                    }
                    pixels = swiz;
                }

                int totalR = 0;
                int totalG = 0;
                int totalB = 0;
                int totalA = 0;

                // (The C++ also tracks min/max of R, G and B, which it never reads; only alpha's are kept here.)
                int minA = 255;
                int maxA = 0;

                for (int k = 0; k < 16; k++)
                {
                    ColorRgba px = pixels[k];
                    int r = px.R;
                    int g = px.G;
                    int b = px.B;
                    int a = px.A;

                    totalR += r;
                    totalG += g;
                    totalB += b;
                    totalA += a;

                    if (a < minA) minA = a;
                    if (a > maxA) maxA = a;
                }

                int meanR = (totalR + 8) >> 4;
                int meanG = (totalG + 8) >> 4;
                int meanB = (totalB + 8) >> 4;

                // covar rows are:
                // 0, 1, 2
                // 1, 3, 4
                // 2, 4, 5
                Span<int> icov = stackalloc int[6];

                for (int k = 0; k < 16; k++)
                {
                    ColorRgba px = pixels[k];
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

                Span<float> cov3 = stackalloc float[6];
                for (int k = 0; k < 6; k++)
                    cov3[k] = (float)icov[k];

                int saxisR = 306;
                int saxisG = 601;
                int saxisB = 117;

                if (Bc7fCommon.ComputePca3D(
                    cov3,
                    out float altXr,
                    out float altXg,
                    out float altXb,
                    out float rgbSlamToLineSseEst,
                    out _))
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

                // |saxis_*| <= 2048 << 4, so each dot is < 3 * 255 * 32768 + 16: no i32 overflow.
                for (int i = 0; i < 16; i += 4)
                {
                    ColorRgba p0 = pixels[i];
                    ColorRgba p1 = pixels[i + 1];
                    ColorRgba p2 = pixels[i + 2];
                    ColorRgba p3 = pixels[i + 3];

                    int dot0 = ((int)p0.R * saxisR + (int)p0.G * saxisG + (int)p0.B * saxisB) + i;
                    int dot1 = ((int)p1.R * saxisR + (int)p1.G * saxisG + (int)p1.B * saxisB) + i + 1;
                    int dot2 = ((int)p2.R * saxisR + (int)p2.G * saxisG + (int)p2.B * saxisB) + i + 2;
                    int dot3 = ((int)p3.R * saxisR + (int)p3.G * saxisG + (int)p3.B * saxisB) + i + 3;

                    int minD01 = Math.Min(dot0, dot1);
                    int maxD01 = Math.Max(dot0, dot1);

                    int minD23 = Math.Min(dot2, dot3);
                    int maxD23 = Math.Max(dot2, dot3);

                    int minD = Math.Min(minD01, minD23);
                    int maxD = Math.Max(maxD01, maxD23);

                    lowDot = Math.Min(lowDot, minD);
                    highDot = Math.Max(highDot, maxD);
                }

                int lowC = lowDot & 15;
                int highC = highDot & 15;

                Span<int> rgbSpans = stackalloc int[4];
                rgbSpans[0] = (int)pixels[highC].R - (int)pixels[lowC].R;
                rgbSpans[1] = (int)pixels[highC].G - (int)pixels[lowC].G;
                rgbSpans[2] = (int)pixels[highC].B - (int)pixels[lowC].B;
                rgbSpans[3] = 0;
                int aSpan = maxA - minA;

                // (The C++ has `(dp_chan_index == 3) ? 1.0f : 1.0f`.)
                const float secondPlaneSpanWeight = 1.0f;

                // mode 4 rgb: 5-bit endpoints, using 3-bit weights for RGB
                float mode4Rgb3BitQuantSseEst = Bc7fCommon.AnalyticalQuantEstSse(32, 8, 3, rgbSpans, ReadOnlySpan<float>.Empty, 1.0f, 16);
                // mode 4 a: 6-bit endpoints, using 2-bit weights for A
                float mode4A2BitQuantSseEst = Bc7fCommon.AnalyticalQuantEstSse1(64, 4, aSpan, secondPlaneSpanWeight, 1.0f, 16);

                // mode 4 rgb: 5-bit endpoints, using 2-bit weights for RGB
                float mode4Rgb2BitQuantSseEst = Bc7fCommon.AnalyticalQuantEstSse(32, 4, 3, rgbSpans, ReadOnlySpan<float>.Empty, 1.0f, 16);
                // mode 4 a: 6-bit endpoints, using 3-bit weights for A
                float mode4A3BitQuantSseEst = Bc7fCommon.AnalyticalQuantEstSse1(64, 8, aSpan, secondPlaneSpanWeight, 1.0f, 16);

                float totalMode4Rgb3A2SseEst = (float)((float)(rgbSlamToLineSseEst + mode4Rgb3BitQuantSseEst) + mode4A2BitQuantSseEst);
                float totalMode4Rgb2A3SseEst = (float)((float)(rgbSlamToLineSseEst + mode4Rgb2BitQuantSseEst) + mode4A3BitQuantSseEst);

                // mode 5 rgb: 7-bit endpoints, using 2-bit weights for RGB
                float mode5RgbQuantSseEst = Bc7fCommon.AnalyticalQuantEstSse(128, 4, 3, rgbSpans, ReadOnlySpan<float>.Empty, 1.0f, 16);
                // mode 5 a: 8-bit endpoints, using 2-bit weights for A
                float mode5AQuantSseEst = Bc7fCommon.AnalyticalQuantEstSse1(256, 4, aSpan, secondPlaneSpanWeight, 1.0f, 16);
                float totalMode5RgbaSseEst = (float)((float)(rgbSlamToLineSseEst + mode5RgbQuantSseEst) + mode5AQuantSseEst);

                byte submode;
                float bestSseEst;
                if (totalMode5RgbaSseEst < MinimumF2(totalMode4Rgb3A2SseEst, totalMode4Rgb2A3SseEst))
                {
                    submode = 0;
                    bestSseEst = totalMode5RgbaSseEst;
                }
                else if (totalMode4Rgb3A2SseEst < totalMode4Rgb2A3SseEst)
                {
                    submode = 1;
                    bestSseEst = totalMode4Rgb3A2SseEst;
                }
                else
                {
                    submode = 2;
                    bestSseEst = totalMode4Rgb2A3SseEst;
                }

                finalSseEst = bestSseEst;

                if (bestSseEst >= sseEstToBeat)
                    return false;

                outState.DpChanIndex = dpChanIndex;
                outState.LowC = lowC;
                outState.HighC = highC;
                outState.MinA = minA;
                outState.MaxA = maxA;
                outState.TotalR = totalR;
                outState.TotalG = totalG;
                outState.TotalB = totalB;
                outState.TotalA = totalA;
                outState.SseEst = bestSseEst;
                outState.Submode = submode;
                return true;
            }
        }

        /// <summary>
        /// Overload of <see cref="EstimateMode4Or5(ref Mode45EstState, ReadOnlySpan{ColorRgba}, uint, float, uint, out float)"/>
        /// when the caller does not need <c>finalSseEst</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool EstimateMode4Or5(
            ref Mode45EstState outState,
            ReadOnlySpan<ColorRgba> origPixels,
            uint dpChanIndex,
            float sseEstToBeat,
            uint flags)
        {
            return EstimateMode4Or5(ref outState, origPixels, dpChanIndex, sseEstToBeat, flags, out _);
        }

        /// <summary>
        /// Finishes packing a mode 4 or mode 5 block from <paramref name="st"/> without computing actual SSE
        /// (adopts least-squares endpoints unconditionally).
        /// C++: <c>bc7f::finish_pack_mode4_or_5(..., nullptr)</c> | Rust: <c>mode45_7::finish_pack_mode4_or_5(..., None)</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void FinishPackMode4Or5(
            out Bc7Block block,
            ReadOnlySpan<ColorRgba> origPixels,
            in Mode45EstState st)
        {
            FinishPackMode4Or5Core(out block, origPixels, in st, false, out _);
        }

        /// <summary>
        /// Finishes packing a mode 4 or mode 5 block from <paramref name="st"/>, tracking exact SSE and keeping
        /// the better of initial vs least-squares endpoints per plane.
        /// C++: <c>bc7f::finish_pack_mode4_or_5(..., pActual_sse)</c> | Rust: <c>mode45_7::finish_pack_mode4_or_5(..., Some)</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void FinishPackMode4Or5(
            out Bc7Block block,
            ReadOnlySpan<ColorRgba> origPixels,
            in Mode45EstState st,
            out uint actualSse)
        {
            FinishPackMode4Or5Core(out block, origPixels, in st, true, out actualSse);
        }

        private static void FinishPackMode4Or5Core(
            out Bc7Block block,
            ReadOnlySpan<ColorRgba> origPixels,
            in Mode45EstState st,
            bool wantActual,
            out uint actualSse)
        {
            if (origPixels.Length < 16)
                throw new ArgumentException("origPixels must have length >= 16.", nameof(origPixels));
            if (st.DpChanIndex > 3u)
                throw new ArgumentOutOfRangeException(nameof(st), "Mode45EstState.DpChanIndex must be in 0..3.");
            if (st.DpChanIndex != 3u && st.SwizzledPixels.Length < 16)
                throw new ArgumentException("Mode45EstState.SwizzledPixels must have length >= 16 when DpChanIndex != 3.", nameof(st));
            if (unchecked((uint)st.LowC) >= 16u || unchecked((uint)st.HighC) >= 16u)
                throw new ArgumentOutOfRangeException(nameof(st), "Mode45EstState.LowC and HighC must be in 0..15.");
            if (st.Submode > 2)
                throw new ArgumentOutOfRangeException(nameof(st), "Mode45EstState.Submode must be in 0..2.");

            unchecked
            {
                uint dpChanIndex = st.DpChanIndex;
                ReadOnlySpan<ColorRgba> pixels = dpChanIndex == 3u
                    ? origPixels
                    : (ReadOnlySpan<ColorRgba>)st.SwizzledPixels;
                int lowC = st.LowC;
                int highC = st.HighC;
                int minA = st.MinA;
                int maxA = st.MaxA;
                int totalR = st.TotalR;
                int totalG = st.TotalG;
                int totalB = st.TotalB;
                int totalA = st.TotalA;

                uint actual = 0u;
                Span<byte> curWeights0 = stackalloc byte[16];
                Span<byte> curWeights1 = stackalloc byte[16];
                Span<byte> trialWeights = stackalloc byte[16];

                if (st.Submode == 0)
                {
                    int lr = Bc7fCommon.To7(pixels[lowC].R);
                    int lg = Bc7fCommon.To7(pixels[lowC].G);
                    int lb = Bc7fCommon.To7(pixels[lowC].B);
                    int la = minA;
                    int hr = Bc7fCommon.To7(pixels[highC].R);
                    int hg = Bc7fCommon.To7(pixels[highC].G);
                    int hb = Bc7fCommon.To7(pixels[highC].B);
                    int ha = maxA;

                    uint rgbSse = 0u;
                    if (wantActual)
                        rgbSse = Bc7fCommon.EvalWeightsMode5_2BitRgbSse(pixels, curWeights0, lr, lg, lb, hr, hg, hb);
                    else
                        Bc7fCommon.EvalWeightsMode5_2BitRgb(pixels, curWeights0, lr, lg, lb, hr, hg, hb);

                    if (!wantActual || rgbSse != 0u)
                    {
                        Vec4F xl = default;
                        Vec4F xh = default;
                        bool res = Bc7fCommon.ComputeLeastSquaresEndpoints3D(
                            16u,
                            curWeights0,
                            4u,
                            Bc7fCommon.G_BC7_2BIT_LS_TAB,
                            ref xl,
                            ref xh,
                            pixels,
                            (float)totalR,
                            (float)totalG,
                            (float)totalB);

                        if (res)
                        {
                            int tlr = Bc7fPack.FastRoundfInt((float)(xl.X * (127.0f / 255.0f)));
                            int tlg = Bc7fPack.FastRoundfInt((float)(xl.Y * (127.0f / 255.0f)));
                            int tlb = Bc7fPack.FastRoundfInt((float)(xl.Z * (127.0f / 255.0f)));

                            int thr = Bc7fPack.FastRoundfInt((float)(xh.X * (127.0f / 255.0f)));
                            int thg = Bc7fPack.FastRoundfInt((float)(xh.Y * (127.0f / 255.0f)));
                            int thb = Bc7fPack.FastRoundfInt((float)(xh.Z * (127.0f / 255.0f)));

                            if (wantActual)
                            {
                                uint lsSse = Bc7fCommon.EvalWeightsMode5_2BitRgbSse(
                                    pixels, trialWeights, tlr, tlg, tlb, thr, thg, thb);
                                if (lsSse < rgbSse)
                                {
                                    rgbSse = lsSse;
                                    lr = tlr;
                                    lg = tlg;
                                    lb = tlb;
                                    hr = thr;
                                    hg = thg;
                                    hb = thb;
                                    trialWeights.CopyTo(curWeights0);
                                }
                            }
                            else
                            {
                                lr = tlr;
                                lg = tlg;
                                lb = tlb;
                                hr = thr;
                                hg = thg;
                                hb = thb;
                                Bc7fCommon.EvalWeightsMode5_2BitRgb(pixels, curWeights0, lr, lg, lb, hr, hg, hb);
                            }
                        }
                    }

                    uint aSse = 0u;
                    if (wantActual)
                        aSse = Bc7fCommon.EvalWeightsMode5_2BitASse(pixels, curWeights1, la, ha);
                    else
                        Bc7fCommon.EvalWeightsMode5_2BitA(pixels, curWeights1, la, ha);

                    if (!wantActual || aSse != 0u)
                    {
                        float nal = 0.0f;
                        float nah = 0.0f;
                        if (Bc7fCommon.ComputeLeastSquaresEndpoints1D(
                            16u,
                            curWeights1,
                            4u,
                            Bc7fCommon.G_BC7_2BIT_LS_TAB,
                            ref nal,
                            ref nah,
                            pixels,
                            3u,
                            (float)totalA))
                        {
                            int tla = Bc7fPack.FastRoundfInt(nal);
                            int tha = Bc7fPack.FastRoundfInt(nah);

                            if (wantActual)
                            {
                                uint lsASse = Bc7fCommon.EvalWeightsMode5_2BitASse(pixels, trialWeights, tla, tha);
                                if (lsASse < aSse)
                                {
                                    aSse = lsASse;
                                    la = tla;
                                    ha = tha;
                                    trialWeights.CopyTo(curWeights1);
                                }
                            }
                            else
                            {
                                la = tla;
                                ha = tha;
                                Bc7fCommon.EvalWeightsMode5_2BitA(pixels, curWeights1, la, ha);
                            }
                        }
                    }

                    if (wantActual)
                        actual = rgbSse + aSse;

                    Bc7fPack.EncodeMode5RgbaBlock(
                        out block,
                        (uint)lr,
                        (uint)lg,
                        (uint)lb,
                        (uint)la,
                        (uint)hr,
                        (uint)hg,
                        (uint)hb,
                        (uint)ha,
                        curWeights0,
                        curWeights1,
                        (dpChanIndex + 1u) & 3u);
                }
                else if (st.Submode == 1)
                {
                    int lr = Bc7fCommon.To5(pixels[lowC].R);
                    int lg = Bc7fCommon.To5(pixels[lowC].G);
                    int lb = Bc7fCommon.To5(pixels[lowC].B);
                    int la = Bc7fCommon.To6(minA);
                    int hr = Bc7fCommon.To5(pixels[highC].R);
                    int hg = Bc7fCommon.To5(pixels[highC].G);
                    int hb = Bc7fCommon.To5(pixels[highC].B);
                    int ha = Bc7fCommon.To6(maxA);

                    uint rgbSse = 0u;
                    if (wantActual)
                        rgbSse = Bc7fCommon.EvalWeightsMode4_3BitRgbSse(pixels, curWeights0, lr, lg, lb, hr, hg, hb);
                    else
                        Bc7fCommon.EvalWeightsMode4_3BitRgb(pixels, curWeights0, lr, lg, lb, hr, hg, hb);

                    if (!wantActual || rgbSse != 0u)
                    {
                        Vec4F xl = default;
                        Vec4F xh = default;
                        bool res = Bc7fCommon.ComputeLeastSquaresEndpoints3D(
                            16u,
                            curWeights0,
                            8u,
                            Bc7fCommon.G_BC7_3BIT_LS_TAB,
                            ref xl,
                            ref xh,
                            pixels,
                            (float)totalR,
                            (float)totalG,
                            (float)totalB);

                        if (res)
                        {
                            int tlr = Bc7fPack.FastRoundfInt((float)(xl.X * (31.0f / 255.0f)));
                            int tlg = Bc7fPack.FastRoundfInt((float)(xl.Y * (31.0f / 255.0f)));
                            int tlb = Bc7fPack.FastRoundfInt((float)(xl.Z * (31.0f / 255.0f)));

                            int thr = Bc7fPack.FastRoundfInt((float)(xh.X * (31.0f / 255.0f)));
                            int thg = Bc7fPack.FastRoundfInt((float)(xh.Y * (31.0f / 255.0f)));
                            int thb = Bc7fPack.FastRoundfInt((float)(xh.Z * (31.0f / 255.0f)));

                            if (wantActual)
                            {
                                uint lsSse = Bc7fCommon.EvalWeightsMode4_3BitRgbSse(
                                    pixels, trialWeights, tlr, tlg, tlb, thr, thg, thb);
                                if (lsSse < rgbSse)
                                {
                                    rgbSse = lsSse;
                                    lr = tlr;
                                    lg = tlg;
                                    lb = tlb;
                                    hr = thr;
                                    hg = thg;
                                    hb = thb;
                                    trialWeights.CopyTo(curWeights0);
                                }
                            }
                            else
                            {
                                lr = tlr;
                                lg = tlg;
                                lb = tlb;
                                hr = thr;
                                hg = thg;
                                hb = thb;
                                Bc7fCommon.EvalWeightsMode4_3BitRgb(pixels, curWeights0, lr, lg, lb, hr, hg, hb);
                            }
                        }
                    }

                    uint aSse = 0u;
                    if (wantActual)
                        aSse = Bc7fCommon.EvalWeightsMode4_2BitASse(pixels, curWeights1, la, ha);
                    else
                        Bc7fCommon.EvalWeightsMode4_2BitA(pixels, curWeights1, la, ha);

                    if (!wantActual || aSse != 0u)
                    {
                        float nal = 0.0f;
                        float nah = 0.0f;
                        if (Bc7fCommon.ComputeLeastSquaresEndpoints1D(
                            16u,
                            curWeights1,
                            4u,
                            Bc7fCommon.G_BC7_2BIT_LS_TAB,
                            ref nal,
                            ref nah,
                            pixels,
                            3u,
                            (float)totalA))
                        {
                            int tla = Bc7fPack.FastRoundfInt((float)(nal * (63.0f / 255.0f)));
                            int tha = Bc7fPack.FastRoundfInt((float)(nah * (63.0f / 255.0f)));

                            if (wantActual)
                            {
                                uint lsASse = Bc7fCommon.EvalWeightsMode4_2BitASse(pixels, trialWeights, tla, tha);
                                if (lsASse < aSse)
                                {
                                    aSse = lsASse;
                                    la = tla;
                                    ha = tha;
                                    trialWeights.CopyTo(curWeights1);
                                }
                            }
                            else
                            {
                                la = tla;
                                ha = tha;
                                Bc7fCommon.EvalWeightsMode4_2BitA(pixels, curWeights1, la, ha);
                            }
                        }
                    }

                    if (wantActual)
                        actual = rgbSse + aSse;

                    Bc7fPack.EncodeMode4RgbaBlock(
                        out block,
                        (uint)lr,
                        (uint)lg,
                        (uint)lb,
                        (uint)la,
                        (uint)hr,
                        (uint)hg,
                        (uint)hb,
                        (uint)ha,
                        curWeights0,
                        curWeights1,
                        (dpChanIndex + 1u) & 3u,
                        1u);
                }
                else
                {
                    int lr = Bc7fCommon.To5(pixels[lowC].R);
                    int lg = Bc7fCommon.To5(pixels[lowC].G);
                    int lb = Bc7fCommon.To5(pixels[lowC].B);
                    int la = Bc7fCommon.To6(minA);
                    int hr = Bc7fCommon.To5(pixels[highC].R);
                    int hg = Bc7fCommon.To5(pixels[highC].G);
                    int hb = Bc7fCommon.To5(pixels[highC].B);
                    int ha = Bc7fCommon.To6(maxA);

                    uint rgbSse = 0u;
                    if (wantActual)
                        rgbSse = Bc7fCommon.EvalWeightsMode4_2BitRgbSse(pixels, curWeights0, lr, lg, lb, hr, hg, hb);
                    else
                        Bc7fCommon.EvalWeightsMode4_2BitRgb(pixels, curWeights0, lr, lg, lb, hr, hg, hb);

                    if (!wantActual || rgbSse != 0u)
                    {
                        Vec4F xl = default;
                        Vec4F xh = default;
                        bool res = Bc7fCommon.ComputeLeastSquaresEndpoints3D(
                            16u,
                            curWeights0,
                            4u,
                            Bc7fCommon.G_BC7_2BIT_LS_TAB,
                            ref xl,
                            ref xh,
                            pixels,
                            (float)totalR,
                            (float)totalG,
                            (float)totalB);

                        if (res)
                        {
                            int tlr = Bc7fPack.FastRoundfInt((float)(xl.X * (31.0f / 255.0f)));
                            int tlg = Bc7fPack.FastRoundfInt((float)(xl.Y * (31.0f / 255.0f)));
                            int tlb = Bc7fPack.FastRoundfInt((float)(xl.Z * (31.0f / 255.0f)));

                            int thr = Bc7fPack.FastRoundfInt((float)(xh.X * (31.0f / 255.0f)));
                            int thg = Bc7fPack.FastRoundfInt((float)(xh.Y * (31.0f / 255.0f)));
                            int thb = Bc7fPack.FastRoundfInt((float)(xh.Z * (31.0f / 255.0f)));

                            if (wantActual)
                            {
                                uint lsSse = Bc7fCommon.EvalWeightsMode4_2BitRgbSse(
                                    pixels, trialWeights, tlr, tlg, tlb, thr, thg, thb);
                                if (lsSse < rgbSse)
                                {
                                    rgbSse = lsSse;
                                    lr = tlr;
                                    lg = tlg;
                                    lb = tlb;
                                    hr = thr;
                                    hg = thg;
                                    hb = thb;
                                    trialWeights.CopyTo(curWeights0);
                                }
                            }
                            else
                            {
                                lr = tlr;
                                lg = tlg;
                                lb = tlb;
                                hr = thr;
                                hg = thg;
                                hb = thb;
                                Bc7fCommon.EvalWeightsMode4_2BitRgb(pixels, curWeights0, lr, lg, lb, hr, hg, hb);
                            }
                        }
                    }

                    uint aSse = 0u;
                    if (wantActual)
                        aSse = Bc7fCommon.EvalWeightsMode4_3BitASse(pixels, curWeights1, la, ha);
                    else
                        Bc7fCommon.EvalWeightsMode4_3BitA(pixels, curWeights1, la, ha);

                    if (!wantActual || aSse != 0u)
                    {
                        float nal = 0.0f;
                        float nah = 0.0f;
                        if (Bc7fCommon.ComputeLeastSquaresEndpoints1D(
                            16u,
                            curWeights1,
                            8u,
                            Bc7fCommon.G_BC7_3BIT_LS_TAB,
                            ref nal,
                            ref nah,
                            pixels,
                            3u,
                            (float)totalA))
                        {
                            int tla = Bc7fPack.FastRoundfInt((float)(nal * (63.0f / 255.0f)));
                            int tha = Bc7fPack.FastRoundfInt((float)(nah * (63.0f / 255.0f)));

                            if (wantActual)
                            {
                                uint lsASse = Bc7fCommon.EvalWeightsMode4_3BitASse(pixels, trialWeights, tla, tha);
                                if (lsASse < aSse)
                                {
                                    aSse = lsASse;
                                    la = tla;
                                    ha = tha;
                                    trialWeights.CopyTo(curWeights1);
                                }
                            }
                            else
                            {
                                la = tla;
                                ha = tha;
                                Bc7fCommon.EvalWeightsMode4_3BitA(pixels, curWeights1, la, ha);
                            }
                        }
                    }

                    if (wantActual)
                        actual = rgbSse + aSse;

                    Bc7fPack.EncodeMode4RgbaBlock(
                        out block,
                        (uint)lr,
                        (uint)lg,
                        (uint)lb,
                        (uint)la,
                        (uint)hr,
                        (uint)hg,
                        (uint)hb,
                        (uint)ha,
                        curWeights0,
                        curWeights1,
                        (dpChanIndex + 1u) & 3u,
                        0u);
                }

                if (wantActual)
                {
                    actualSse = actual;

#if DEBUG
                    // C++ `#ifdef _DEBUG` check (side-effect free): the packed block's SSE vs the original (unswapped) pixels.
                    uint expectedSse = Bc7fCommon.CalcSse(in block, origPixels);
                    Debug.Assert(expectedSse == actualSse);
#endif
                }
                else
                {
                    actualSse = 0u;
                }
            }
        }

        /// <summary>
        /// Analytically picks mode 5 or mode 4 (RGB 3-bit / A 2-bit, or RGB 2-bit / A 3-bit indices) for a dual-plane
        /// block whose separate plane is channel <paramref name="dpChanIndex"/> (0..3; 3 = alpha, no rotation), and packs
        /// it if its SSE estimate is below <paramref name="sseEstToBeat"/>.
        /// Returns <see langword="false"/> (<paramref name="block"/> and <paramref name="actualSse"/> untouched) on bail-out.
        /// <paramref name="finalSseEst"/> always receives the chosen mode's estimate.
        /// C++: <c>bc7f::pack_mode4_or_5</c> (basisu_transcoder.cpp) | Rust: <c>mode45_7::pack_mode4_or_5</c>
        /// </summary>
        public static bool PackMode4Or5(
            ref Bc7Block block,
            ReadOnlySpan<ColorRgba> origPixels,
            uint dpChanIndex,
            float sseEstToBeat,
            uint flags,
            out float finalSseEst,
            ref uint actualSse)
        {
            Span<ColorRgba> swizzledBuf = stackalloc ColorRgba[16];
            var st = new Mode45EstState(swizzledBuf);
            if (!EstimateMode4Or5(ref st, origPixels, dpChanIndex, sseEstToBeat, flags, out finalSseEst))
                return false;
            FinishPackMode4Or5Core(out block, origPixels, in st, true, out actualSse);
            return true;
        }

        /// <summary>
        /// Overload of <see cref="PackMode4Or5(ref Bc7Block, ReadOnlySpan{ColorRgba}, uint, float, uint, out float, ref uint)"/>
        /// tracking <paramref name="actualSse"/> without returning <c>finalSseEst</c>.
        /// </summary>
        public static bool PackMode4Or5(
            ref Bc7Block block,
            ReadOnlySpan<ColorRgba> origPixels,
            uint dpChanIndex,
            float sseEstToBeat,
            uint flags,
            ref uint actualSse)
        {
            return PackMode4Or5(ref block, origPixels, dpChanIndex, sseEstToBeat, flags, out _, ref actualSse);
        }

        /// <summary>
        /// Overload of <see cref="PackMode4Or5(ref Bc7Block, ReadOnlySpan{ColorRgba}, uint, float, uint, out float, ref uint)"/>
        /// returning <paramref name="finalSseEst"/> without computing <c>actualSse</c> (adopts LS endpoints unconditionally).
        /// </summary>
        public static bool PackMode4Or5(
            ref Bc7Block block,
            ReadOnlySpan<ColorRgba> origPixels,
            uint dpChanIndex,
            float sseEstToBeat,
            uint flags,
            out float finalSseEst)
        {
            Span<ColorRgba> swizzledBuf = stackalloc ColorRgba[16];
            var st = new Mode45EstState(swizzledBuf);
            if (!EstimateMode4Or5(ref st, origPixels, dpChanIndex, sseEstToBeat, flags, out finalSseEst))
                return false;
            FinishPackMode4Or5Core(out block, origPixels, in st, false, out _);
            return true;
        }

        /// <summary>
        /// Overload of <see cref="PackMode4Or5(ref Bc7Block, ReadOnlySpan{ColorRgba}, uint, float, uint, out float, ref uint)"/>
        /// without <c>finalSseEst</c> or <c>actualSse</c> (adopts LS endpoints unconditionally).
        /// </summary>
        public static bool PackMode4Or5(
            ref Bc7Block block,
            ReadOnlySpan<ColorRgba> origPixels,
            uint dpChanIndex,
            float sseEstToBeat,
            uint flags)
        {
            return PackMode4Or5(ref block, origPixels, dpChanIndex, sseEstToBeat, flags, out _);
        }

        /// <summary>
        /// Mode 7 (2 subsets, 5-bit RGBA endpoints + unique p-bits, 2-bit weights) packer.
        /// Returns <see langword="false"/> (<paramref name="block"/> and <paramref name="actualSse"/> untouched) when
        /// the SSE estimate is &gt;= <paramref name="sseEstToBeat"/>. <paramref name="finalSseEst"/> always receives
        /// the estimate; <paramref name="actualSse"/> receives the packed block's exact SSE on success.
        /// C++: <c>bc7f::pack_mode7_rgba</c> (basisu_transcoder.cpp) | Rust: <c>mode45_7::pack_mode7_rgba</c>
        /// </summary>
        public static bool PackMode7Rgba(
            ref Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            float blockXr,
            float blockXg,
            float blockXb,
            float blockXa,
            int blockMeanR,
            int blockMeanG,
            int blockMeanB,
            int blockMeanA,
            float sseEstToBeat,
            uint flags,
            out float finalSseEst,
            ref uint actualSse)
        {
            return PackMode7RgbaCore(
                ref block,
                pixels,
                blockXr,
                blockXg,
                blockXb,
                blockXa,
                blockMeanR,
                blockMeanG,
                blockMeanB,
                blockMeanA,
                sseEstToBeat,
                flags,
                out finalSseEst,
                true,
                ref actualSse);
        }

        /// <summary>
        /// Overload of <see cref="PackMode7Rgba(ref Bc7Block, ReadOnlySpan{ColorRgba}, float, float, float, float, int, int, int, int, float, uint, out float, ref uint)"/>
        /// tracking <paramref name="actualSse"/> without returning <c>finalSseEst</c>.
        /// </summary>
        public static bool PackMode7Rgba(
            ref Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            float blockXr,
            float blockXg,
            float blockXb,
            float blockXa,
            int blockMeanR,
            int blockMeanG,
            int blockMeanB,
            int blockMeanA,
            float sseEstToBeat,
            uint flags,
            ref uint actualSse)
        {
            return PackMode7RgbaCore(
                ref block,
                pixels,
                blockXr,
                blockXg,
                blockXb,
                blockXa,
                blockMeanR,
                blockMeanG,
                blockMeanB,
                blockMeanA,
                sseEstToBeat,
                flags,
                out _,
                true,
                ref actualSse);
        }

        /// <summary>
        /// Overload of <see cref="PackMode7Rgba(ref Bc7Block, ReadOnlySpan{ColorRgba}, float, float, float, float, int, int, int, int, float, uint, out float, ref uint)"/>
        /// returning <paramref name="finalSseEst"/> without computing <c>actualSse</c>.
        /// </summary>
        public static bool PackMode7Rgba(
            ref Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            float blockXr,
            float blockXg,
            float blockXb,
            float blockXa,
            int blockMeanR,
            int blockMeanG,
            int blockMeanB,
            int blockMeanA,
            float sseEstToBeat,
            uint flags,
            out float finalSseEst)
        {
            uint unusedActual = 0u;
            return PackMode7RgbaCore(
                ref block,
                pixels,
                blockXr,
                blockXg,
                blockXb,
                blockXa,
                blockMeanR,
                blockMeanG,
                blockMeanB,
                blockMeanA,
                sseEstToBeat,
                flags,
                out finalSseEst,
                false,
                ref unusedActual);
        }

        /// <summary>
        /// Overload of <see cref="PackMode7Rgba(ref Bc7Block, ReadOnlySpan{ColorRgba}, float, float, float, float, int, int, int, int, float, uint, out float, ref uint)"/>
        /// without <c>finalSseEst</c> or <c>actualSse</c>.
        /// </summary>
        public static bool PackMode7Rgba(
            ref Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            float blockXr,
            float blockXg,
            float blockXb,
            float blockXa,
            int blockMeanR,
            int blockMeanG,
            int blockMeanB,
            int blockMeanA,
            float sseEstToBeat,
            uint flags)
        {
            uint unusedActual = 0u;
            return PackMode7RgbaCore(
                ref block,
                pixels,
                blockXr,
                blockXg,
                blockXb,
                blockXa,
                blockMeanR,
                blockMeanG,
                blockMeanB,
                blockMeanA,
                sseEstToBeat,
                flags,
                out _,
                false,
                ref unusedActual);
        }

        private static bool PackMode7RgbaCore(
            ref Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            float blockXr,
            float blockXg,
            float blockXb,
            float blockXa,
            int blockMeanR,
            int blockMeanG,
            int blockMeanB,
            int blockMeanA,
            float sseEstToBeat,
            uint flags,
            out float finalSseEst,
            bool wantActual,
            ref uint actualSse)
        {
            Debug.Assert(pixels.Length >= 16);

            unchecked
            {
                uint desiredPatBits = 0u;

                for (int i = 0; i < 16; i++)
                {
                    ColorRgba px = pixels[i];
                    float r = (float)((int)px.R - blockMeanR);
                    float g = (float)((int)px.G - blockMeanG);
                    float b = (float)((int)px.B - blockMeanB);
                    float a = (float)((int)px.A - blockMeanA);

                    uint subset = ((float)((float)((float)((float)(r * blockXr) + (float)(g * blockXg)) + (float)(b * blockXb)) + (float)(a * blockXa))) > 0.0f ? 1u : 0u;

                    desiredPatBits |= subset << i;
                }

                ushort[] part2Bitmasks = Bc7fCommon.Bc7Part2BitmasksArray;

                uint bestDiff = uint.MaxValue;
                if ((flags & Bc7Flags.C_PACK_BC7_FLAG_ASTC_COMPATIBLE) != 0u)
                {
                    // We're actually encoding to ASTC 4x4, so we can only check the 2-subset patterns in common
                    // between BC7 and ASTC (the UASTC LDR 4x4 patterns).
                    byte[] common2 = Bc7Tables.s_astcBc7CommonPartitions2Bc7;
                    for (int c = 0; c < (int)Bc7Tables.TOTAL_ASTC_BC7_COMMON_PARTITIONS2; c++)
                    {
                        uint p = common2[c];
                        uint bc6hPatBits = part2Bitmasks[p & 63u];

                        int diff = Bc7fCommon.Popcount32(bc6hPatBits ^ desiredPatBits);
                        int diffInv = 16 - diff;

                        uint minDiff = ((uint)(diff < diffInv ? diff : diffInv) << 8) | p;
                        if (minDiff < bestDiff)
                            bestDiff = minDiff;
                    }
                }
                else
                {
                    for (uint p = 0u; p < Bc7fCommon.MAX_PATTERNS2_TO_CHECK; p++)
                    {
                        uint bc6hPatBits = part2Bitmasks[p & 63u];

                        int diff = Bc7fCommon.Popcount32(bc6hPatBits ^ desiredPatBits);
                        int diffInv = 16 - diff;

                        uint minDiff = ((uint)(diff < diffInv ? diff : diffInv) << 8) | p;
                        if (minDiff < bestDiff)
                            bestDiff = minDiff;
                    }
                }

                uint bestPatIndex = bestDiff & 0xFFu;
                uint bestPatBits = part2Bitmasks[bestPatIndex & 63u];

                Span<int> totalR = stackalloc int[2];
                Span<int> totalG = stackalloc int[2];
                Span<int> totalB = stackalloc int[2];
                Span<int> totalA = stackalloc int[2];
                Span<int> totalC = stackalloc int[2];

                for (int i = 0; i < 16; i++)
                {
                    ColorRgba px = pixels[i];
                    int subset = (int)((bestPatBits >> i) & 1u);

                    totalR[subset] += px.R;
                    totalG[subset] += px.G;
                    totalB[subset] += px.B;
                    totalA[subset] += px.A;
                    totalC[subset] += 1;
                }

                Span<int> meanR = stackalloc int[2];
                Span<int> meanG = stackalloc int[2];
                Span<int> meanB = stackalloc int[2];
                Span<int> meanA = stackalloc int[2];
                for (int s = 0; s < 2; s++)
                {
                    uint t = (uint)totalC[s];
                    uint h = t >> 1;
                    if (t != 0u)
                    {
                        meanR[s] = (int)(((uint)totalR[s] + h) / t);
                        meanG[s] = (int)(((uint)totalG[s] + h) / t);
                        meanB[s] = (int)(((uint)totalB[s] + h) / t);
                        meanA[s] = (int)(((uint)totalA[s] + h) / t);
                    }
                }

                // 0=rr, 1=rg, 2=rb, 3=ra, 4=gg, 5=gb, 6=ga, 7=bb, 8=ba, 9=aa (trace at 0, 4, 7, 9)
                Span<int> icov4 = stackalloc int[20];
                for (int i = 0; i < 16; i++)
                {
                    int s = (int)((bestPatBits >> i) & 1u);
                    int o = s * 10;

                    ColorRgba px = pixels[i];
                    int r = (int)px.R - meanR[s];
                    int g = (int)px.G - meanG[s];
                    int b = (int)px.B - meanB[s];
                    int a = (int)px.A - meanA[s];

                    icov4[o + 0] += r * r;
                    icov4[o + 1] += r * g;
                    icov4[o + 2] += r * b;
                    icov4[o + 3] += r * a;
                    icov4[o + 4] += g * g;
                    icov4[o + 5] += g * b;
                    icov4[o + 6] += g * a;
                    icov4[o + 7] += b * b;
                    icov4[o + 8] += b * a;
                    icov4[o + 9] += a * a;
                }

                Span<int> ar = stackalloc int[2];
                Span<int> ag = stackalloc int[2];
                Span<int> ab = stackalloc int[2];
                Span<int> aa = stackalloc int[2];
                Span<float> cov4 = stackalloc float[10];

                float slamToLineSseEst = 0.0f;

                for (int s = 0; s < 2; s++)
                {
                    int o = s * 10;
                    for (int i = 0; i < 10; i++)
                        cov4[i] = (float)icov4[o + i];

                    int saxisR = 256;
                    int saxisG = 256;
                    int saxisB = 256;
                    int saxisA = 256;

                    if (Bc7fCommon.ComputePca4D(
                        cov4,
                        out float x1,
                        out float y1,
                        out float z1,
                        out float w1,
                        out float subSlam,
                        out _))
                    {
                        saxisR = DetOps.F32ToI32Sat((float)(x1 * 2048.0f));
                        saxisG = DetOps.F32ToI32Sat((float)(y1 * 2048.0f));
                        saxisB = DetOps.F32ToI32Sat((float)(z1 * 2048.0f));
                        saxisA = DetOps.F32ToI32Sat((float)(w1 * 2048.0f));
                    }
                    slamToLineSseEst = (float)(slamToLineSseEst + subSlam);

                    ar[s] = (int)((uint)saxisR << 4);
                    ag[s] = (int)((uint)saxisG << 4);
                    ab[s] = (int)((uint)saxisB << 4);
                    aa[s] = (int)((uint)saxisA << 4);
                }

                Span<int> lowDot = stackalloc int[2] { int.MaxValue, int.MaxValue };
                Span<int> highDot = stackalloc int[2] { int.MinValue, int.MinValue };

                // |axis| <= 2048 << 4, so each dot is < 4 * 255 * 32768 + 16: no i32 overflow.
                for (int i = 0; i < 16; i++)
                {
                    int subset = (int)((bestPatBits >> i) & 1u);
                    ColorRgba px = pixels[i];
                    int d = (int)px.R * ar[subset]
                        + (int)px.G * ag[subset]
                        + (int)px.B * ab[subset]
                        + (int)px.A * aa[subset];
                    Debug.Assert((d & 0xF) == 0);
                    int dot = d + i;

                    if (dot < lowDot[subset]) lowDot[subset] = dot;
                    if (dot > highDot[subset]) highDot[subset] = dot;
                }

                Span<int> lowC = stackalloc int[2] { lowDot[0] & 15, lowDot[1] & 15 };
                Span<int> highC = stackalloc int[2] { highDot[0] & 15, highDot[1] & 15 };

                float quantErrSseEst = 0.0f;
                Span<int> spans = stackalloc int[4];
                bool pbitOpt = (flags & Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT) != 0u;
                float epWeightScale = pbitOpt ? Bc7fCommon.UNIQUE_PBIT_DISCOUNT : 1.0f;

                for (int subset = 0; subset < 2; subset++)
                {
                    ColorRgba loPx = pixels[lowC[subset]];
                    ColorRgba hiPx = pixels[highC[subset]];
                    spans[0] = (int)hiPx.R - (int)loPx.R;
                    spans[1] = (int)hiPx.G - (int)loPx.G;
                    spans[2] = (int)hiPx.B - (int)loPx.B;
                    spans[3] = (int)hiPx.A - (int)loPx.A;

                    // mode 7: 5-bit endpoints, unique pbits, 2 bit weights, 4 chans
                    quantErrSseEst = (float)(quantErrSseEst + Bc7fCommon.AnalyticalQuantEstSse(
                        32,
                        4,
                        4,
                        spans,
                        ReadOnlySpan<float>.Empty,
                        epWeightScale,
                        totalC[subset]));
                }

                float totalMode7EstSse = (float)(slamToLineSseEst + quantErrSseEst);

                finalSseEst = totalMode7EstSse;

                if (totalMode7EstSse >= sseEstToBeat)
                    return false;

                Span<uint> lr = stackalloc uint[2];
                Span<uint> lg = stackalloc uint[2];
                Span<uint> lb = stackalloc uint[2];
                Span<uint> la = stackalloc uint[2];
                Span<uint> hr = stackalloc uint[2];
                Span<uint> hg = stackalloc uint[2];
                Span<uint> hb = stackalloc uint[2];
                Span<uint> ha = stackalloc uint[2];
                Span<uint> pbits = stackalloc uint[4];

                if (pbitOpt)
                {
                    sbyte[] m7Diff = Bc7fCommon.PbitM7DiffArray;
                    byte[][] m7Q512 = Bc7fCommon.PbitM7Q512Array;

                    for (int s = 0; s < 2; s++)
                    {
                        ColorRgba loPx = pixels[lowC[s]];
                        ColorRgba hiPx = pixels[highC[s]];

                        int dl = m7Diff[loPx.R] + m7Diff[loPx.G] + m7Diff[loPx.B] + m7Diff[loPx.A];
                        int dh = m7Diff[hiPx.R] + m7Diff[hiPx.G] + m7Diff[hiPx.B] + m7Diff[hiPx.A];
                        uint lp = (dl < 0 || (dl == 0 && loPx.A >= 128)) ? 1u : 0u;
                        uint hp = (dh < 0 || (dh == 0 && hiPx.A >= 128)) ? 1u : 0u;
                        pbits[s * 2] = lp;
                        pbits[s * 2 + 1] = hp;
                        byte[] qLo = m7Q512[lp];
                        byte[] qHi = m7Q512[hp];
                        lr[s] = qLo[loPx.R << 1];
                        lg[s] = qLo[loPx.G << 1];
                        lb[s] = qLo[loPx.B << 1];
                        la[s] = qLo[loPx.A << 1];
                        hr[s] = qHi[hiPx.R << 1];
                        hg[s] = qHi[hiPx.G << 1];
                        hb[s] = qHi[hiPx.B << 1];
                        ha[s] = qHi[hiPx.A << 1];
                    }
                }
                else
                {
                    for (int s = 0; s < 2; s++)
                    {
                        ColorRgba loPx = pixels[lowC[s]];
                        ColorRgba hiPx = pixels[highC[s]];

                        int lPbitD = Bc7fCommon.M7Pdist(loPx.R)
                            + Bc7fCommon.M7Pdist(loPx.G)
                            + Bc7fCommon.M7Pdist(loPx.B)
                            + Bc7fCommon.M7Pdist(loPx.A);
                        uint lPbit = lPbitD == 8 ? (loPx.A >= 129 ? 1u : 0u) : (lPbitD < 8 ? 1u : 0u);
                        int hPbitD = Bc7fCommon.M7Pdist(hiPx.R)
                            + Bc7fCommon.M7Pdist(hiPx.G)
                            + Bc7fCommon.M7Pdist(hiPx.B)
                            + Bc7fCommon.M7Pdist(hiPx.A);
                        uint hPbit = hPbitD == 8 ? (hiPx.A >= 129 ? 1u : 0u) : (hPbitD < 8 ? 1u : 0u);

                        pbits[s * 2] = lPbit;
                        pbits[s * 2 + 1] = hPbit;

                        lr[s] = (uint)Bc7fCommon.To5Pbit(loPx.R, (int)lPbit);
                        lg[s] = (uint)Bc7fCommon.To5Pbit(loPx.G, (int)lPbit);
                        lb[s] = (uint)Bc7fCommon.To5Pbit(loPx.B, (int)lPbit);
                        la[s] = (uint)Bc7fCommon.To5Pbit(loPx.A, (int)lPbit);

                        hr[s] = (uint)Bc7fCommon.To5Pbit(hiPx.R, (int)hPbit);
                        hg[s] = (uint)Bc7fCommon.To5Pbit(hiPx.G, (int)hPbit);
                        hb[s] = (uint)Bc7fCommon.To5Pbit(hiPx.B, (int)hPbit);
                        ha[s] = (uint)Bc7fCommon.To5Pbit(hiPx.A, (int)hPbit);
                    }
                }

                Span<byte> curWeights = stackalloc byte[16];

                Bc7fCommon.EvalWeightsMode7Rgba(
                    pixels, curWeights, lr, lg, lb, la, hr, hg, hb, ha, pbits, bestPatBits);

                Vec4F[] lsTab = Bc7fCommon.Bc72BitLsTabArray;

                Span<float> z00 = stackalloc float[2];
                Span<float> z10 = stackalloc float[2];
                Span<float> z11 = stackalloc float[2];
                Span<float> q00R = stackalloc float[2];
                Span<float> q00G = stackalloc float[2];
                Span<float> q00B = stackalloc float[2];
                Span<float> q00A = stackalloc float[2];

                for (int i = 0; i < 16; i++)
                {
                    int subset = (int)((bestPatBits >> i) & 1u);
                    int sel = curWeights[i];
                    Debug.Assert(sel <= 3);
                    Vec4F sw = lsTab[sel & 3];

                    z00[subset] = (float)(z00[subset] + sw.X);
                    z10[subset] = (float)(z10[subset] + sw.Y);
                    z11[subset] = (float)(z11[subset] + sw.Z);

                    float w = sw.W;
                    ColorRgba px = pixels[i];
                    q00R[subset] = (float)(q00R[subset] + (float)(w * (float)px.R));
                    q00G[subset] = (float)(q00G[subset] + (float)(w * (float)px.G));
                    q00B[subset] = (float)(q00B[subset] + (float)(w * (float)px.B));
                    q00A[subset] = (float)(q00A[subset] + (float)(w * (float)px.A));
                }

                for (int s = 0; s < 2; s++)
                {
                    float q10R = (float)((float)totalR[s] - q00R[s]);
                    float q10G = (float)((float)totalG[s] - q00G[s]);
                    float q10B = (float)((float)totalB[s] - q00B[s]);
                    float q10A = (float)((float)totalA[s] - q00A[s]);

                    float z01 = z10[s];

                    float det = (float)((float)(z00[s] * z11[s]) - (float)(z01 * z10[s]));
                    if ((float)MathF.Abs(det) < 1e-8f)
                        continue;

                    det = (float)(1.0f / det);

                    float iz00 = (float)(z11[s] * det);
                    float iz01 = (float)(-z01 * det);
                    float iz10 = (float)(-z10[s] * det);
                    float iz11 = (float)(z00[s] * det);

                    float slr = (float)((float)(iz10 * q00R[s]) + (float)(iz11 * q10R));
                    float shr = (float)((float)(iz00 * q00R[s]) + (float)(iz01 * q10R));

                    float slg = (float)((float)(iz10 * q00G[s]) + (float)(iz11 * q10G));
                    float shg = (float)((float)(iz00 * q00G[s]) + (float)(iz01 * q10G));

                    float slb = (float)((float)(iz10 * q00B[s]) + (float)(iz11 * q10B));
                    float shb = (float)((float)(iz00 * q00B[s]) + (float)(iz01 * q10B));

                    float sla = (float)((float)(iz10 * q00A[s]) + (float)(iz11 * q10A));
                    float sha = (float)((float)(iz00 * q00A[s]) + (float)(iz01 * q10A));

                    if (pbitOpt)
                    {
                        Bc7fCommon.FastOptM7Flt(
                            slr, slg, slb, sla,
                            shr, shg, shb, sha,
                            z11[s], z00[s], z10[s],
                            out lr[s], out lg[s], out lb[s], out la[s],
                            out hr[s], out hg[s], out hb[s], out ha[s],
                            out uint p0, out uint p1);
                        pbits[s * 2] = p0;
                        pbits[s * 2 + 1] = p1;
                    }
                    else
                    {
                        int lPbitD = Bc7fCommon.M7Pdist(Bc7fCommon.ClampI(Bc7fPack.FastRoundfInt(slr), 0, 255))
                            + Bc7fCommon.M7Pdist(Bc7fCommon.ClampI(Bc7fPack.FastRoundfInt(slg), 0, 255))
                            + Bc7fCommon.M7Pdist(Bc7fCommon.ClampI(Bc7fPack.FastRoundfInt(slb), 0, 255))
                            + Bc7fCommon.M7Pdist(Bc7fCommon.ClampI(Bc7fPack.FastRoundfInt(sla), 0, 255));
                        uint lPbit = lPbitD == 8 ? (sla >= 129.0f ? 1u : 0u) : (lPbitD < 8 ? 1u : 0u);
                        int hPbitD = Bc7fCommon.M7Pdist(Bc7fCommon.ClampI(Bc7fPack.FastRoundfInt(shr), 0, 255))
                            + Bc7fCommon.M7Pdist(Bc7fCommon.ClampI(Bc7fPack.FastRoundfInt(shg), 0, 255))
                            + Bc7fCommon.M7Pdist(Bc7fCommon.ClampI(Bc7fPack.FastRoundfInt(shb), 0, 255))
                            + Bc7fCommon.M7Pdist(Bc7fCommon.ClampI(Bc7fPack.FastRoundfInt(sha), 0, 255));
                        uint hPbit = hPbitD == 8 ? (sha >= 129.0f ? 1u : 0u) : (hPbitD < 8 ? 1u : 0u);

                        pbits[s * 2] = lPbit;
                        pbits[s * 2 + 1] = hPbit;

                        lr[s] = (uint)Bc7fCommon.To5ClampPbit(slr, lPbit);
                        lg[s] = (uint)Bc7fCommon.To5ClampPbit(slg, lPbit);
                        lb[s] = (uint)Bc7fCommon.To5ClampPbit(slb, lPbit);
                        la[s] = (uint)Bc7fCommon.To5ClampPbit(sla, lPbit);

                        hr[s] = (uint)Bc7fCommon.To5ClampPbit(shr, hPbit);
                        hg[s] = (uint)Bc7fCommon.To5ClampPbit(shg, hPbit);
                        hb[s] = (uint)Bc7fCommon.To5ClampPbit(shb, hPbit);
                        ha[s] = (uint)Bc7fCommon.To5ClampPbit(sha, hPbit);
                    }
                }

                uint actual = 0u;
                if (wantActual)
                {
                    actual = Bc7fCommon.EvalWeightsMode7RgbaSse(
                        pixels, curWeights, lr, lg, lb, la, hr, hg, hb, ha, pbits, bestPatBits);
                }
                else
                {
                    Bc7fCommon.EvalWeightsMode7Rgba(
                        pixels, curWeights, lr, lg, lb, la, hr, hg, hb, ha, pbits, bestPatBits);
                }

                Bc7fPack.EncodeMode7RgbaBlock(
                    out block,
                    bestPatIndex,
                    lr,
                    lg,
                    lb,
                    la,
                    hr,
                    hg,
                    hb,
                    ha,
                    pbits,
                    curWeights);

                if (wantActual)
                {
                    actualSse = actual;

#if DEBUG
                    // C++ `#ifdef _DEBUG` check (side-effect free): the packed block's SSE vs the pixels.
                    uint expectedSse = Bc7fCommon.CalcSse(in block, pixels);
                    Debug.Assert(expectedSse == actualSse);
#endif
                }

                return true;
            }
        }
    }
}
