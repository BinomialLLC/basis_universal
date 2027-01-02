// Bc7fMode13_02.cs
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

// C++: transcoder/basisu_transcoder.cpp (namespace bc7f: pack_mode1_or_3_rgb, dist3, determine_3subsets,
//      pop16, pick_3subset_pat_index, mode02_est_state, estimate_mode0_or_2_rgb, finish_pack_mode0_or_2_rgb,
//      pack_mode02_or_13_rgb_analytical, pack_mode0_or_2_rgb)
// Rust: rust/bc7f/src/bc7f/mode13_02.rs

using System;
using System.Diagnostics;
using System.Runtime.CompilerServices;
using BasisUniversal.AstcHelpers;

namespace BasisUniversal.Bc7f
{
    /// <summary>
    /// Intermediate estimate state produced by <see cref="Bc7fMode13_02.EstimateMode0Or2Rgb(ref Mode02EstState, ReadOnlySpan{ColorRgba}, float, float, float, int, int, int, float, uint, out float)"/>
    /// and consumed by <see cref="Bc7fMode13_02.FinishPackMode0Or2Rgb(out Bc7Block, ReadOnlySpan{ColorRgba}, in Mode02EstState)"/>.
    /// Zero-GC value type with zero <c>unsafe</c>.
    /// C++: <c>bc7f::mode02_est_state</c> | Rust: <c>mode13_02::Mode02EstState</c>
    /// </summary>
    public struct Mode02EstState
    {
        /// <summary>Winning 3-subset partition pattern index (0..15 for mode 0, 0..63 for mode 2).</summary>
        public uint BestPatIndex;

        /// <summary>Per-subset low endpoint pixel index (0..15) for subset 0.</summary>
        public int LowC0;
        /// <summary>Per-subset low endpoint pixel index (0..15) for subset 1.</summary>
        public int LowC1;
        /// <summary>Per-subset low endpoint pixel index (0..15) for subset 2.</summary>
        public int LowC2;

        /// <summary>Per-subset high endpoint pixel index (0..15) for subset 0.</summary>
        public int HighC0;
        /// <summary>Per-subset high endpoint pixel index (0..15) for subset 1.</summary>
        public int HighC1;
        /// <summary>Per-subset high endpoint pixel index (0..15) for subset 2.</summary>
        public int HighC2;

        /// <summary>Per-subset red channel sum for subset 0.</summary>
        public int TotalR0;
        /// <summary>Per-subset red channel sum for subset 1.</summary>
        public int TotalR1;
        /// <summary>Per-subset red channel sum for subset 2.</summary>
        public int TotalR2;

        /// <summary>Per-subset green channel sum for subset 0.</summary>
        public int TotalG0;
        /// <summary>Per-subset green channel sum for subset 1.</summary>
        public int TotalG1;
        /// <summary>Per-subset green channel sum for subset 2.</summary>
        public int TotalG2;

        /// <summary>Per-subset blue channel sum for subset 0.</summary>
        public int TotalB0;
        /// <summary>Per-subset blue channel sum for subset 1.</summary>
        public int TotalB1;
        /// <summary>Per-subset blue channel sum for subset 2.</summary>
        public int TotalB2;

        /// <summary>Winning analytical SSE estimate.</summary>
        public float SseEst;

        /// <summary><see langword="true"/> for mode 0, <see langword="false"/> for mode 2.</summary>
        public bool UseMode0;

        /// <summary>Gets the low endpoint pixel index for subset <paramref name="s"/> (0..2).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly int GetLowC(int s) => s == 0 ? LowC0 : (s == 1 ? LowC1 : LowC2);

        /// <summary>Gets the high endpoint pixel index for subset <paramref name="s"/> (0..2).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly int GetHighC(int s) => s == 0 ? HighC0 : (s == 1 ? HighC1 : HighC2);

        /// <summary>Gets the red channel sum for subset <paramref name="s"/> (0..2).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly int GetTotalR(int s) => s == 0 ? TotalR0 : (s == 1 ? TotalR1 : TotalR2);

        /// <summary>Gets the green channel sum for subset <paramref name="s"/> (0..2).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly int GetTotalG(int s) => s == 0 ? TotalG0 : (s == 1 ? TotalG1 : TotalG2);

        /// <summary>Gets the blue channel sum for subset <paramref name="s"/> (0..2).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly int GetTotalB(int s) => s == 0 ? TotalB0 : (s == 1 ? TotalB1 : TotalB2);
    }

    /// <summary>
    /// BC7 2-subset (modes 1 / 3) and 3-subset (modes 0 / 2) RGB packers.
    /// C++: <c>namespace bc7f</c> (<c>transcoder/basisu_transcoder.cpp</c>)
    /// | Rust: <c>rust/bc7f/src/bc7f/mode13_02.rs</c>
    /// </summary>
    public static class Bc7fMode13_02
    {
        /// <summary>
        /// C++ <c>bc7f::pack_mode1_or_3_rgb</c> (basisu_transcoder.cpp): pack an RGB block as BC7 mode 1 (large span)
        /// or mode 3 (small span), whichever the analytical SSE estimate prefers.
        /// Returns <see langword="false"/> (leaving <paramref name="block"/> untouched) when the estimate is
        /// <c>&gt;= sseEstToBeat</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool PackMode1Or3Rgb(
            ref Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            float blockXr,
            float blockXg,
            float blockXb,
            int blockMeanR,
            int blockMeanG,
            int blockMeanB,
            float sseEstToBeat,
            uint flags)
        {
            uint unusedSse = 0u;
            return PackMode1Or3RgbCore(
                ref block, pixels, blockXr, blockXg, blockXb, blockMeanR, blockMeanG, blockMeanB,
                sseEstToBeat, flags, out _, false, ref unusedSse);
        }

        /// <summary>
        /// C++ <c>bc7f::pack_mode1_or_3_rgb</c> (basisu_transcoder.cpp), reporting <paramref name="finalSseEst"/>
        /// (even on bailout) without computing actual block SSE.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool PackMode1Or3Rgb(
            ref Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            float blockXr,
            float blockXg,
            float blockXb,
            int blockMeanR,
            int blockMeanG,
            int blockMeanB,
            float sseEstToBeat,
            uint flags,
            out float finalSseEst)
        {
            uint unusedSse = 0u;
            return PackMode1Or3RgbCore(
                ref block, pixels, blockXr, blockXg, blockXb, blockMeanR, blockMeanG, blockMeanB,
                sseEstToBeat, flags, out finalSseEst, false, ref unusedSse);
        }

        /// <summary>
        /// C++ <c>bc7f::pack_mode1_or_3_rgb</c> (basisu_transcoder.cpp), updating <paramref name="actualSse"/>
        /// when packing succeeds (left untouched on bailout).
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool PackMode1Or3Rgb(
            ref Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            float blockXr,
            float blockXg,
            float blockXb,
            int blockMeanR,
            int blockMeanG,
            int blockMeanB,
            float sseEstToBeat,
            uint flags,
            ref uint actualSse)
        {
            return PackMode1Or3RgbCore(
                ref block, pixels, blockXr, blockXg, blockXb, blockMeanR, blockMeanG, blockMeanB,
                sseEstToBeat, flags, out _, true, ref actualSse);
        }

        /// <summary>
        /// C++ <c>bc7f::pack_mode1_or_3_rgb</c> (basisu_transcoder.cpp), reporting both <paramref name="finalSseEst"/>
        /// (even on bailout) and <paramref name="actualSse"/> (updated on success, untouched on bailout).
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool PackMode1Or3Rgb(
            ref Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            float blockXr,
            float blockXg,
            float blockXb,
            int blockMeanR,
            int blockMeanG,
            int blockMeanB,
            float sseEstToBeat,
            uint flags,
            out float finalSseEst,
            ref uint actualSse)
        {
            return PackMode1Or3RgbCore(
                ref block, pixels, blockXr, blockXg, blockXb, blockMeanR, blockMeanG, blockMeanB,
                sseEstToBeat, flags, out finalSseEst, true, ref actualSse);
        }

        private static bool PackMode1Or3RgbCore(
            ref Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            float blockXr,
            float blockXg,
            float blockXb,
            int blockMeanR,
            int blockMeanG,
            int blockMeanB,
            float sseEstToBeat,
            uint flags,
            out float finalSseEst,
            bool computeActualSse,
            ref uint actualSse)
        {
            Debug.Assert(pixels.Length >= 16);

            unchecked
            {
                uint desiredPatBits = 0u;

                for (int i = 0; i < 16; i++)
                {
                    float r = (float)((int)pixels[i].R - blockMeanR);
                    float g = (float)((int)pixels[i].G - blockMeanG);
                    float b = (float)((int)pixels[i].B - blockMeanB);

                    uint subset = ((float)((float)((float)(r * blockXr) + (float)(g * blockXg)) + (float)(b * blockXb))) > 0.0f ? 1u : 0u;

                    desiredPatBits |= subset << i;
                }

                uint bestDiff = uint.MaxValue;
                ushort[] part2Bitmasks = Bc7fCommon.Bc7Part2BitmasksArray;

                if ((flags & Bc7Flags.C_PACK_BC7_FLAG_ASTC_COMPATIBLE) != 0u)
                {
                    // We're actually encoding to ASTC 4x4, so we can only check the 2-subset patterns in common between
                    // BC7 and ASTC (the UASTC LDR 4x4 patterns).
                    byte[] common2 = Bc7Tables.s_astcBc7CommonPartitions2Bc7;
                    for (int c = 0; c < common2.Length; c++)
                    {
                        uint p = common2[c];
                        uint bc6hPatBits = part2Bitmasks[p];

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
                        uint bc6hPatBits = part2Bitmasks[p];

                        int diff = Bc7fCommon.Popcount32(bc6hPatBits ^ desiredPatBits);
                        int diffInv = 16 - diff;

                        uint minDiff = ((uint)(diff < diffInv ? diff : diffInv) << 8) | p;
                        if (minDiff < bestDiff)
                            bestDiff = minDiff;
                    }
                }

                uint bestPatIndex = bestDiff & 0xFFu;
                uint bestPatBits = part2Bitmasks[bestPatIndex];

                Span<int> totalR = stackalloc int[2];
                Span<int> totalG = stackalloc int[2];
                Span<int> totalB = stackalloc int[2];
                Span<int> totalC = stackalloc int[2];

                for (int i = 0; i < 16; i++)
                {
                    int r = pixels[i].R;
                    int g = pixels[i].G;
                    int b = pixels[i].B;
                    int subset = (int)((bestPatBits >> i) & 1u);

                    totalR[subset] += r;
                    totalG[subset] += g;
                    totalB[subset] += b;
                    totalC[subset] += 1;
                }

                Span<int> meanR = stackalloc int[2];
                Span<int> meanG = stackalloc int[2];
                Span<int> meanB = stackalloc int[2];

                for (int s = 0; s < 2; s++)
                {
                    // t >= 1: every BC7 2-subset pattern has pixels in both subsets.
                    uint t = (uint)totalC[s];
                    uint h = t >> 1;

                    meanR[s] = (int)(((uint)totalR[s] + h) / t);
                    meanG[s] = (int)(((uint)totalG[s] + h) / t);
                    meanB[s] = (int)(((uint)totalB[s] + h) / t);
                }

                Span<int> icov = stackalloc int[12]; // 2 subsets x 6

                for (int i = 0; i < 16; i++)
                {
                    int subset = (int)((bestPatBits >> i) & 1u);
                    int covBase = subset * 6;

                    int r = (int)pixels[i].R - meanR[subset];
                    int g = (int)pixels[i].G - meanG[subset];
                    int b = (int)pixels[i].B - meanB[subset];
                    icov[covBase + 0] += r * r;
                    icov[covBase + 1] += r * g;
                    icov[covBase + 2] += r * b;
                    icov[covBase + 3] += g * g;
                    icov[covBase + 4] += g * b;
                    icov[covBase + 5] += b * b;
                }

                Span<int> ar = stackalloc int[2];
                Span<int> ag = stackalloc int[2];
                Span<int> ab = stackalloc int[2];
                Span<float> cov = stackalloc float[6];

                // Slam to line SSE estimate is the same for both mode 1 and 3.
                float slamToLineSseEst = 0.0f;

                for (int s = 0; s < 2; s++)
                {
                    int covBase = s * 6;
                    for (int i = 0; i < 6; i++)
                        cov[i] = (float)icov[covBase + i];

                    int saxisR = 306;
                    int saxisG = 601;
                    int saxisB = 117;

                    if (Bc7fCommon.ComputePca3D(cov, out float altXr, out float altXg, out float altXb, out float subSlam, out _))
                    {
                        saxisR = DetOps.F32ToI32Sat((float)(altXr * 2048.0f));
                        saxisG = DetOps.F32ToI32Sat((float)(altXg * 2048.0f));
                        saxisB = DetOps.F32ToI32Sat((float)(altXb * 2048.0f));
                    }
                    slamToLineSseEst = (float)(slamToLineSseEst + subSlam);

                    ar[s] = (int)((uint)saxisR << 4);
                    ag[s] = (int)((uint)saxisG << 4);
                    ab[s] = (int)((uint)saxisB << 4);
                }

                Span<int> lowDot = stackalloc int[2] { int.MaxValue, int.MaxValue };
                Span<int> highDot = stackalloc int[2] { int.MinValue, int.MinValue };

                for (int i = 0; i < 16; i++)
                {
                    int subset = (int)((bestPatBits >> i) & 1u);
                    int saxisR = ar[subset];
                    int saxisG = ag[subset];
                    int saxisB = ab[subset];

                    int dot = ((int)pixels[i].R * saxisR + (int)pixels[i].G * saxisG + (int)pixels[i].B * saxisB) + i;

                    if (dot < lowDot[subset])
                        lowDot[subset] = dot;
                    if (dot > highDot[subset])
                        highDot[subset] = dot;
                }

                // The low 4 bits of each dot are its pixel index (the axis components are multiples of 16): 0-15.
                Span<int> lowC = stackalloc int[2] { lowDot[0] & 15, lowDot[1] & 15 };
                Span<int> highC = stackalloc int[2] { highDot[0] & 15, highDot[1] & 15 };

                Span<uint> subsetHasInterior = stackalloc uint[2];
                for (int i = 0; i < 16; i++)
                {
                    int subset = (int)((bestPatBits >> i) & 1u);
                    ColorRgba p = pixels[i];
                    ColorRgba lo = pixels[lowC[subset]];
                    ColorRgba hi = pixels[highC[subset]];
                    uint neLo = (p.R != lo.R || p.G != lo.G || p.B != lo.B) ? 1u : 0u;
                    uint neHi = (p.R != hi.R || p.G != hi.G || p.B != hi.B) ? 1u : 0u;
                    subsetHasInterior[subset] |= neLo & neHi;
                }

                Span<int> spans = stackalloc int[4];
                Span<int> zeroSpans = stackalloc int[4];

                // Endpoint/weight quant error estimates for modes 1 and 3
                float quantErrSseEst0 = 0.0f;
                float quantErrSseEst1 = 0.0f;
                bool pbitOpt = (flags & Bc7Flags.C_PACK_BC7_FLAG_PBIT_OPT) != 0u;

                for (int subset = 0; subset < 2; subset++)
                {
                    int lowPixel = lowC[subset];
                    int highPixel = highC[subset];

                    if (subsetHasInterior[subset] != 0u)
                    {
                        spans[0] = (int)pixels[highPixel].R - (int)pixels[lowPixel].R;
                        spans[1] = (int)pixels[highPixel].G - (int)pixels[lowPixel].G;
                        spans[2] = (int)pixels[highPixel].B - (int)pixels[lowPixel].B;

                        // Keep existing Mode 1/3 bailout calibration untouched against Mode 6/4/5
                        quantErrSseEst0 = (float)(quantErrSseEst0 + Bc7fCommon.AnalyticalQuantEstSse(
                            64,
                            8,
                            3,
                            spans,
                            default,
                            pbitOpt ? Bc7fCommon.UNIQUE_PBIT_DISCOUNT : 1.0f,
                            totalC[subset]));

                        quantErrSseEst1 = (float)(quantErrSseEst1 + Bc7fCommon.AnalyticalQuantEstSse(
                            128,
                            4,
                            3,
                            spans,
                            default,
                            pbitOpt ? Bc7fCommon.SHARED_PBIT_DISCOUNT : 1.0f,
                            totalC[subset]));
                    }
                    else
                    {
                        // <= 2 distinct colors in this subset: 0 actual weight quantization error for both 2-bit and 3-bit weights
                        quantErrSseEst0 = (float)(quantErrSseEst0 + Bc7fCommon.AnalyticalQuantEstSse(
                            64,
                            2,
                            3,
                            zeroSpans,
                            default,
                            pbitOpt ? Bc7fCommon.SHARED_PBIT_DISCOUNT : 1.0f,
                            totalC[subset]));

                        quantErrSseEst1 = (float)(quantErrSseEst1 + Bc7fCommon.AnalyticalQuantEstSse(
                            128,
                            2,
                            3,
                            zeroSpans,
                            default,
                            pbitOpt ? Bc7fCommon.UNIQUE_PBIT_DISCOUNT : 1.0f,
                            totalC[subset]));
                    }
                }

                float totalMode1EstSse = (float)(slamToLineSseEst + quantErrSseEst0);
                float totalMode3EstSse = (float)(slamToLineSseEst + quantErrSseEst1);

                if (totalMode1EstSse < totalMode3EstSse)
                {
                    finalSseEst = totalMode1EstSse;

                    // Mode 1: Large span
                    if (totalMode1EstSse >= sseEstToBeat)
                        return false;

                    Span<uint> lr = stackalloc uint[2];
                    Span<uint> lg = stackalloc uint[2];
                    Span<uint> lb = stackalloc uint[2];
                    Span<uint> hr = stackalloc uint[2];
                    Span<uint> hg = stackalloc uint[2];
                    Span<uint> hb = stackalloc uint[2];
                    Span<uint> pbits = stackalloc uint[2];

                    for (int s = 0; s < 2; s++)
                    {
                        int lc = lowC[s];
                        int hc = highC[s];

                        if (pbitOpt)
                        {
                            sbyte[] m1Diff = Bc7fCommon.PbitM1DiffArray;
                            byte[][] m1Q512 = Bc7fCommon.PbitM1Q512Array;
                            int d = m1Diff[pixels[lc].R]
                                + m1Diff[pixels[lc].G]
                                + m1Diff[pixels[lc].B]
                                + m1Diff[pixels[hc].R]
                                + m1Diff[pixels[hc].G]
                                + m1Diff[pixels[hc].B];
                            uint pb = d < 0 ? 1u : 0u;
                            pbits[s] = pb;
                            byte[] q512P = m1Q512[pb];
                            lr[s] = q512P[(int)pixels[lc].R << 1];
                            lg[s] = q512P[(int)pixels[lc].G << 1];
                            lb[s] = q512P[(int)pixels[lc].B << 1];
                            hr[s] = q512P[(int)pixels[hc].R << 1];
                            hg[s] = q512P[(int)pixels[hc].G << 1];
                            hb[s] = q512P[(int)pixels[hc].B << 1];
                        }
                        else
                        {
                            int l = (int)pixels[lc].R + (int)pixels[lc].G + (int)pixels[lc].B;
                            int h = (int)pixels[hc].R + (int)pixels[hc].G + (int)pixels[hc].B;
                            int v = Bc7fCommon.M1Pvote(pixels[lc].R)
                                + Bc7fCommon.M1Pvote(pixels[lc].G)
                                + Bc7fCommon.M1Pvote(pixels[lc].B)
                                + Bc7fCommon.M1Pvote(pixels[hc].R)
                                + Bc7fCommon.M1Pvote(pixels[hc].G)
                                + Bc7fCommon.M1Pvote(pixels[hc].B);
                            pbits[s] = v == 0
                                ? ((l > h ? l : h) >= 129 * 3 ? 1u : 0u)
                                : (v > 0 ? 1u : 0u);

                            int pbi = (int)pbits[s];
                            lr[s] = (uint)Bc7fCommon.To6Pbit(pixels[lc].R, pbi);
                            lg[s] = (uint)Bc7fCommon.To6Pbit(pixels[lc].G, pbi);
                            lb[s] = (uint)Bc7fCommon.To6Pbit(pixels[lc].B, pbi);

                            hr[s] = (uint)Bc7fCommon.To6Pbit(pixels[hc].R, pbi);
                            hg[s] = (uint)Bc7fCommon.To6Pbit(pixels[hc].G, pbi);
                            hb[s] = (uint)Bc7fCommon.To6Pbit(pixels[hc].B, pbi);
                        }
                    }

                    Span<byte> curWeights = stackalloc byte[16];
                    Bc7fCommon.EvalWeightsMode1Rgb(pixels, curWeights, lr, lg, lb, hr, hg, hb, pbits, bestPatBits);

                    Span<float> z00 = stackalloc float[2];
                    Span<float> z10 = stackalloc float[2];
                    Span<float> z11 = stackalloc float[2];
                    Span<float> q00R = stackalloc float[2];
                    Span<float> q00G = stackalloc float[2];
                    Span<float> q00B = stackalloc float[2];

                    Vec4F[] lsTab = Bc7fCommon.Bc73BitLsTabArray;
                    for (int i = 0; i < 16; i++)
                    {
                        int subset = (int)((bestPatBits >> i) & 1u);
                        int sel = curWeights[i];
                        Debug.Assert(sel <= 7);
                        sel &= 7;

                        Vec4F sw = lsTab[sel];
                        z00[subset] = (float)(z00[subset] + sw.X);
                        z10[subset] = (float)(z10[subset] + sw.Y);
                        z11[subset] = (float)(z11[subset] + sw.Z);

                        float w = sw.W;
                        q00R[subset] = (float)(q00R[subset] + (float)(w * (float)pixels[i].R));
                        q00G[subset] = (float)(q00G[subset] + (float)(w * (float)pixels[i].G));
                        q00B[subset] = (float)(q00B[subset] + (float)(w * (float)pixels[i].B));
                    }

                    for (int s = 0; s < 2; s++)
                    {
                        float q10R = (float)((float)totalR[s] - q00R[s]);
                        float q10G = (float)((float)totalG[s] - q00G[s]);
                        float q10B = (float)((float)totalB[s] - q00B[s]);

                        float z01 = z10[s];

                        float det = (float)((float)(z00[s] * z11[s]) - (float)(z01 * z10[s]));
                        if ((float)MathF.Abs(det) < 1e-8f)
                            continue;

                        det = (float)(1.0f / det);

                        float iz00 = (float)(z11[s] * det);
                        float iz01 = (float)(-z01 * det);
                        float iz10 = (float)(-z10[s] * det);
                        float iz11 = (float)(z00[s] * det);

                        float shr = (float)((float)(iz00 * q00R[s]) + (float)(iz01 * q10R));
                        float slr = (float)((float)(iz10 * q00R[s]) + (float)(iz11 * q10R));

                        float shg = (float)((float)(iz00 * q00G[s]) + (float)(iz01 * q10G));
                        float slg = (float)((float)(iz10 * q00G[s]) + (float)(iz11 * q10G));

                        float shb = (float)((float)(iz00 * q00B[s]) + (float)(iz01 * q10B));
                        float slb = (float)((float)(iz10 * q00B[s]) + (float)(iz11 * q10B));

                        if (pbitOpt)
                        {
                            Bc7fCommon.FastOptM1Flt(
                                slr, slg, slb, shr, shg, shb,
                                z11[s], z00[s], z10[s],
                                out lr[s], out lg[s], out lb[s],
                                out hr[s], out hg[s], out hb[s],
                                out pbits[s]);
                        }
                        else
                        {
                            int v = Bc7fCommon.M1Pvote(Bc7fCommon.ClampI(Bc7fPack.FastRoundfInt(slr), 0, 255))
                                + Bc7fCommon.M1Pvote(Bc7fCommon.ClampI(Bc7fPack.FastRoundfInt(slg), 0, 255))
                                + Bc7fCommon.M1Pvote(Bc7fCommon.ClampI(Bc7fPack.FastRoundfInt(slb), 0, 255))
                                + Bc7fCommon.M1Pvote(Bc7fCommon.ClampI(Bc7fPack.FastRoundfInt(shr), 0, 255))
                                + Bc7fCommon.M1Pvote(Bc7fCommon.ClampI(Bc7fPack.FastRoundfInt(shg), 0, 255))
                                + Bc7fCommon.M1Pvote(Bc7fCommon.ClampI(Bc7fPack.FastRoundfInt(shb), 0, 255));
                            pbits[s] = v == 0
                                ? (Bc7fCommon.MaximumF2((float)((float)(slr + slg) + slb), (float)((float)(shr + shg) + shb)) >= 129.0f * 3.0f ? 1u : 0u)
                                : (v > 0 ? 1u : 0u);

                            int pbi = (int)pbits[s];
                            lr[s] = (uint)Bc7fCommon.To6Clamp(slr, pbi);
                            hr[s] = (uint)Bc7fCommon.To6Clamp(shr, pbi);

                            lg[s] = (uint)Bc7fCommon.To6Clamp(slg, pbi);
                            hg[s] = (uint)Bc7fCommon.To6Clamp(shg, pbi);

                            lb[s] = (uint)Bc7fCommon.To6Clamp(slb, pbi);
                            hb[s] = (uint)Bc7fCommon.To6Clamp(shb, pbi);
                        }
                    }

                    if (computeActualSse)
                    {
                        actualSse = Bc7fCommon.EvalWeightsMode1RgbSse(
                            pixels, curWeights, lr, lg, lb, hr, hg, hb, pbits, bestPatBits);
                    }
                    else
                    {
                        Bc7fCommon.EvalWeightsMode1Rgb(
                            pixels, curWeights, lr, lg, lb, hr, hg, hb, pbits, bestPatBits);
                    }

                    Bc7fPack.EncodeMode1RgbBlock(
                        out block, bestPatIndex, lr, lg, lb, hr, hg, hb, pbits[0], pbits[1], curWeights);
                }
                else
                {
                    // Mode 3: Small span
                    finalSseEst = totalMode3EstSse;

                    if (totalMode3EstSse >= sseEstToBeat)
                        return false;

                    Span<uint> lr = stackalloc uint[2];
                    Span<uint> lg = stackalloc uint[2];
                    Span<uint> lb = stackalloc uint[2];
                    Span<uint> hr = stackalloc uint[2];
                    Span<uint> hg = stackalloc uint[2];
                    Span<uint> hb = stackalloc uint[2];
                    Span<uint> pbits = stackalloc uint[4];

                    for (int s = 0; s < 2; s++)
                    {
                        int lc = lowC[s];
                        int hc = highC[s];

                        if (pbitOpt)
                        {
                            Bc7fCommon.FastOptQ7IntRgb(pixels[lc], out int qlr, out int qlg, out int qlb, out int p0);
                            Bc7fCommon.FastOptQ7IntRgb(pixels[hc], out int qhr, out int qhg, out int qhb, out int p1);
                            pbits[s * 2] = (uint)p0;
                            pbits[s * 2 + 1] = (uint)p1;
                            lr[s] = (uint)qlr;
                            lg[s] = (uint)qlg;
                            lb[s] = (uint)qlb;
                            hr[s] = (uint)qhr;
                            hg[s] = (uint)qhg;
                            hb[s] = (uint)qhb;
                        }
                        else
                        {
                            int lPbit = ((pixels[lc].R & 1) + (pixels[lc].G & 1) + (pixels[lc].B & 1)) >= 2 ? 1 : 0;
                            pbits[s * 2] = (uint)lPbit;

                            lr[s] = (uint)Bc7fCommon.To7Pbit(pixels[lc].R, lPbit);
                            lg[s] = (uint)Bc7fCommon.To7Pbit(pixels[lc].G, lPbit);
                            lb[s] = (uint)Bc7fCommon.To7Pbit(pixels[lc].B, lPbit);

                            int hPbit = ((pixels[hc].R & 1) + (pixels[hc].G & 1) + (pixels[hc].B & 1)) >= 2 ? 1 : 0;
                            pbits[s * 2 + 1] = (uint)hPbit;

                            hr[s] = (uint)Bc7fCommon.To7Pbit(pixels[hc].R, hPbit);
                            hg[s] = (uint)Bc7fCommon.To7Pbit(pixels[hc].G, hPbit);
                            hb[s] = (uint)Bc7fCommon.To7Pbit(pixels[hc].B, hPbit);
                        }
                    }

                    Span<byte> curWeights = stackalloc byte[16];
                    Bc7fCommon.EvalWeightsMode3Rgb(pixels, curWeights, lr, lg, lb, hr, hg, hb, pbits, bestPatBits);

                    Span<float> z00 = stackalloc float[2];
                    Span<float> z10 = stackalloc float[2];
                    Span<float> z11 = stackalloc float[2];
                    Span<float> q00R = stackalloc float[2];
                    Span<float> q00G = stackalloc float[2];
                    Span<float> q00B = stackalloc float[2];

                    Vec4F[] lsTab = Bc7fCommon.Bc72BitLsTabArray;
                    for (int i = 0; i < 16; i++)
                    {
                        int subset = (int)((bestPatBits >> i) & 1u);
                        int sel = curWeights[i];
                        Debug.Assert(sel <= 3);
                        sel &= 3;

                        Vec4F sw = lsTab[sel];
                        z00[subset] = (float)(z00[subset] + sw.X);
                        z10[subset] = (float)(z10[subset] + sw.Y);
                        z11[subset] = (float)(z11[subset] + sw.Z);

                        float w = sw.W;
                        q00R[subset] = (float)(q00R[subset] + (float)(w * (float)pixels[i].R));
                        q00G[subset] = (float)(q00G[subset] + (float)(w * (float)pixels[i].G));
                        q00B[subset] = (float)(q00B[subset] + (float)(w * (float)pixels[i].B));
                    }

                    for (int s = 0; s < 2; s++)
                    {
                        float q10R = (float)((float)totalR[s] - q00R[s]);
                        float q10G = (float)((float)totalG[s] - q00G[s]);
                        float q10B = (float)((float)totalB[s] - q00B[s]);

                        float z01 = z10[s];

                        float det = (float)((float)(z00[s] * z11[s]) - (float)(z01 * z10[s]));
                        if ((float)MathF.Abs(det) < 1e-8f)
                            continue;

                        det = (float)(1.0f / det);

                        float iz00 = (float)(z11[s] * det);
                        float iz01 = (float)(-z01 * det);
                        float iz10 = (float)(-z10[s] * det);
                        float iz11 = (float)(z00[s] * det);

                        float shr = (float)((float)(iz00 * q00R[s]) + (float)(iz01 * q10R));
                        float slr = (float)((float)(iz10 * q00R[s]) + (float)(iz11 * q10R));

                        float shg = (float)((float)(iz00 * q00G[s]) + (float)(iz01 * q10G));
                        float slg = (float)((float)(iz10 * q00G[s]) + (float)(iz11 * q10G));

                        float shb = (float)((float)(iz00 * q00B[s]) + (float)(iz01 * q10B));
                        float slb = (float)((float)(iz10 * q00B[s]) + (float)(iz11 * q10B));

                        if (pbitOpt)
                        {
                            Bc7fCommon.FastOptQ7LsRgb(
                                slr, slg, slb, shr, shg, shb,
                                z11[s], z00[s], z10[s],
                                out int qlr, out int qlg, out int qlb,
                                out int qhr, out int qhg, out int qhb,
                                out int p0, out int p1);
                            pbits[s * 2] = (uint)p0;
                            pbits[s * 2 + 1] = (uint)p1;
                            lr[s] = (uint)qlr;
                            lg[s] = (uint)qlg;
                            lb[s] = (uint)qlb;
                            hr[s] = (uint)qhr;
                            hg[s] = (uint)qhg;
                            hb[s] = (uint)qhb;
                        }
                        else
                        {
                            int lPbit = ((Bc7fCommon.ClampI(Bc7fPack.FastRoundfInt(slr), 0, 255) & 1)
                                + (Bc7fCommon.ClampI(Bc7fPack.FastRoundfInt(slg), 0, 255) & 1)
                                + (Bc7fCommon.ClampI(Bc7fPack.FastRoundfInt(slb), 0, 255) & 1)) >= 2 ? 1 : 0;
                            pbits[s * 2] = (uint)lPbit;

                            lr[s] = (uint)Bc7fCommon.To7Clamp(slr, lPbit);
                            lg[s] = (uint)Bc7fCommon.To7Clamp(slg, lPbit);
                            lb[s] = (uint)Bc7fCommon.To7Clamp(slb, lPbit);

                            int hPbit = ((Bc7fCommon.ClampI(Bc7fPack.FastRoundfInt(shr), 0, 255) & 1)
                                + (Bc7fCommon.ClampI(Bc7fPack.FastRoundfInt(shg), 0, 255) & 1)
                                + (Bc7fCommon.ClampI(Bc7fPack.FastRoundfInt(shb), 0, 255) & 1)) >= 2 ? 1 : 0;
                            pbits[s * 2 + 1] = (uint)hPbit;

                            hr[s] = (uint)Bc7fCommon.To7Clamp(shr, hPbit);
                            hg[s] = (uint)Bc7fCommon.To7Clamp(shg, hPbit);
                            hb[s] = (uint)Bc7fCommon.To7Clamp(shb, hPbit);
                        }
                    }

                    if (computeActualSse)
                    {
                        actualSse = Bc7fCommon.EvalWeightsMode3RgbSse(
                            pixels, curWeights, lr, lg, lb, hr, hg, hb, pbits, bestPatBits);
                    }
                    else
                    {
                        Bc7fCommon.EvalWeightsMode3Rgb(
                            pixels, curWeights, lr, lg, lb, hr, hg, hb, pbits, bestPatBits);
                    }

                    Bc7fPack.EncodeMode3RgbBlock(
                        out block, bestPatIndex, lr, lg, lb, hr, hg, hb, pbits, curWeights);
                }

#if DEBUG
                if (computeActualSse)
                {
                    uint expectedSse = Bc7fCommon.CalcSse(in block, pixels);
                    Debug.Assert(expectedSse == actualSse);
                }
#endif

                return true;
            }
        }

        /// <summary>
        /// C++ <c>bc7f::dist3</c> (basisu_transcoder.cpp): squared RGB distance | Rust: <c>dist3</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int Dist3(int lr, int lg, int lb, int hr, int hg, int hb)
        {
            unchecked
            {
                int dr = hr - lr;
                int dg = hg - lg;
                int db = hb - lb;
                return dr * dr + dg * dg + db * db;
            }
        }

        /// <summary>
        /// C++ <c>bc7f::determine_3subsets</c> (basisu_transcoder.cpp): split the block's pixels into 2 halves along the
        /// principal axis, then split the half with the larger SSE in two along its luma extremes. Writes 0, 1 or 2
        /// per pixel to <paramref name="final3Subsets"/>; returns <see langword="false"/> (output untouched) when no
        /// 3-way split exists.
        /// | Rust: <c>determine_3subsets</c>.
        /// </summary>
        public static bool Determine3Subsets(
            Span<byte> final3Subsets,
            ReadOnlySpan<ColorRgba> pixels,
            float blockXr,
            float blockXg,
            float blockXb,
            int blockMeanR,
            int blockMeanG,
            int blockMeanB)
        {
            if (final3Subsets.Length < 16)
                throw new ArgumentException("final3Subsets must have length >= 16.", nameof(final3Subsets));
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16.", nameof(pixels));

            unchecked
            {
                Span<uint> subsetIndices = stackalloc uint[16];
                Span<int> subsetMeans = stackalloc int[6]; // 2 subsets x 3
                Span<int> subsetTotal = stackalloc int[2];

                for (int i = 0; i < 16; i++)
                {
                    int rd = (int)pixels[i].R - blockMeanR;
                    int gd = (int)pixels[i].G - blockMeanG;
                    int bd = (int)pixels[i].B - blockMeanB;

                    uint subsetIndex = ((float)((float)((float)((float)rd * blockXr) + (float)((float)gd * blockXg)) + (float)((float)bd * blockXb))) > 0.0f ? 1u : 0u;

                    subsetIndices[i] = subsetIndex;

                    int si = (int)subsetIndex;
                    int mb = si * 3;
                    subsetMeans[mb + 0] += pixels[i].R;
                    subsetMeans[mb + 1] += pixels[i].G;
                    subsetMeans[mb + 2] += pixels[i].B;

                    subsetTotal[si] += 1;
                }

                for (int i = 0; i < 2; i++)
                {
                    uint t = (uint)subsetTotal[i];
                    if (t == 0u)
                        return false;

                    int mb = i * 3;
                    uint h = t >> 1;
                    subsetMeans[mb + 0] = (int)(((uint)subsetMeans[mb + 0] + h) / t);
                    subsetMeans[mb + 1] = (int)(((uint)subsetMeans[mb + 1] + h) / t);
                    subsetMeans[mb + 2] = (int)(((uint)subsetMeans[mb + 2] + h) / t);
                }

                Span<int> subsetSses = stackalloc int[2];
                for (int i = 0; i < 16; i++)
                {
                    int si = (int)subsetIndices[i];
                    int mb = si * 3;
                    subsetSses[si] += Dist3(
                        pixels[i].R, pixels[i].G, pixels[i].B,
                        subsetMeans[mb + 0], subsetMeans[mb + 1], subsetMeans[mb + 2]);
                }

                uint subsetToSplit = subsetSses[1] > subsetSses[0] ? 1u : 0u;
                if (subsetTotal[(int)subsetToSplit] < 2)
                    return false;

                int loY = int.MaxValue;
                int hiY = 0;
                for (int i = 0; i < 16; i++)
                {
                    if (subsetIndices[i] != subsetToSplit)
                        continue;

                    int y = (((int)pixels[i].R + (int)pixels[i].G + (int)pixels[i].B) << 4) + i;

                    if (y < loY)
                        loY = y;
                    if (y > hiY)
                        hiY = y;
                }

                // 0-15 (the low 4 bits of y are the pixel index).
                int loYIndex = loY & 15;
                int hiYIndex = hiY & 15;
                if (loYIndex == hiYIndex)
                    return false;

                int lr = pixels[loYIndex].R;
                int lg = pixels[loYIndex].G;
                int lb = pixels[loYIndex].B;
                int hr = pixels[hiYIndex].R;
                int hg = pixels[hiYIndex].G;
                int hb = pixels[hiYIndex].B;

                final3Subsets.Slice(0, 16).Fill(2);

                for (int i = 0; i < 16; i++)
                {
                    if (subsetIndices[i] == subsetToSplit)
                    {
                        int dist0 = Dist3(lr, lg, lb, pixels[i].R, pixels[i].G, pixels[i].B);
                        int dist1 = Dist3(hr, hg, hb, pixels[i].R, pixels[i].G, pixels[i].B);

                        final3Subsets[i] = (byte)(dist1 > dist0 ? 1 : 0);
                    }
                }

                return true;
            }
        }

        /// <summary>
        /// C++ <c>bc7f::pop16</c> (basisu_transcoder.cpp): population count of the low 16 bits | Rust: <c>pop16</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int Pop16(uint x) => DetOps.PopCount32(x & 0xFFFFu);

        /// <summary>
        /// C++ <c>bc7f::pick_3subset_pat_index</c> (basisu_transcoder.cpp): the BC7 3-subset pattern (0-63) that best
        /// matches <paramref name="desiredSubsets"/> (values 0-2) under any of the 6 subset permutations.
        /// <paramref name="bestPatIndexFirst16"/> receives the best pattern among the first 16 (for mode 0).
        /// | Rust: <c>pick_3subset_pat_index</c>.
        /// </summary>
        public static int Pick3SubsetPatIndex(
            ReadOnlySpan<byte> desiredSubsets,
            out uint bestPatIndexFirst16,
            uint flags)
        {
            Debug.Assert(desiredSubsets.Length >= 16);

            unchecked
            {
                bestPatIndexFirst16 = 0u;

                Span<ushort> m = stackalloc ushort[3];

                for (int i = 0; i < 16; i++)
                {
                    int s = desiredSubsets[i];
                    Debug.Assert(s < 3);
                    m[s < 2 ? s : 2] |= (ushort)(1u << i);
                }

                int n0 = Pop16(m[0]);
                int n1 = Pop16(m[1]);
                int n2 = 16 - n0 - n1;

                int bestScore = -1;
                int bestPat = 0;

                uint[] part3Bitmasks = Bc7fCommon.Part3BitmasksArray;

                if ((flags & Bc7Flags.C_PACK_BC7_FLAG_ASTC_COMPATIBLE) != 0u)
                {
                    byte[] common3 = Bc7Tables.s_astcBc7CommonPartitions3Bc7;
                    for (int t = 0; t < common3.Length; t++)
                    {
                        int p = common3[t];

                        ushort s0m = (ushort)(part3Bitmasks[p] & 0xFFFFu);
                        ushort s1m = (ushort)(part3Bitmasks[p] >> 16);

                        // Row sums for subsets 0 and 1 via 6 popcnts; derive subset 2 by subtraction
                        int c00 = Pop16((uint)(m[0] & s0m));
                        int c01 = Pop16((uint)(m[0] & s1m));
                        int c02 = n0 - c00 - c01;
                        int c10 = Pop16((uint)(m[1] & s0m));
                        int c11 = Pop16((uint)(m[1] & s1m));
                        int c12 = n1 - c10 - c11;
                        int c20 = Pop16((uint)(m[2] & s0m));
                        int c21 = Pop16((uint)(m[2] & s1m));
                        int c22 = n2 - c20 - c21;

                        int s0 = c00 + c11 + c22; // (0,1,2)
                        int s1 = c00 + c12 + c21; // (0,2,1)
                        int s2 = c01 + c10 + c22; // (1,0,2)
                        int s3 = c01 + c12 + c20; // (1,2,0)
                        int s4 = c02 + c10 + c21; // (2,0,1)
                        int s5 = c02 + c11 + c20; // (2,1,0)

                        // Argmax over 6
                        int s = s0;
                        if (s1 > s) s = s1;
                        if (s2 > s) s = s2;
                        if (s3 > s) s = s3;
                        if (s4 > s) s = s4;
                        if (s5 > s) s = s5;

                        if (s > bestScore)
                        {
                            bestScore = s;
                            bestPat = p;

                            if (s == 16)
                            {
                                // perfect match so early out
                                if (p <= 15)
                                    bestPatIndexFirst16 = (uint)bestPat;
                                break;
                            }
                        }

                        if (t == 6)
                        {
                            Debug.Assert(bestPat < 16);

                            // for mode 0
                            bestPatIndexFirst16 = (uint)bestPat;
                        }
                    }
                }
                else
                {
                    for (int p = 0; p < (int)Bc7fCommon.MAX_PATTERNS3_TO_CHECK; p++)
                    {
                        ushort s0m = (ushort)(part3Bitmasks[p] & 0xFFFFu);
                        ushort s1m = (ushort)(part3Bitmasks[p] >> 16);

                        // Row sums for subsets 0 and 1 via 6 popcnts; derive subset 2 by subtraction
                        int c00 = Pop16((uint)(m[0] & s0m));
                        int c01 = Pop16((uint)(m[0] & s1m));
                        int c02 = n0 - c00 - c01;
                        int c10 = Pop16((uint)(m[1] & s0m));
                        int c11 = Pop16((uint)(m[1] & s1m));
                        int c12 = n1 - c10 - c11;
                        int c20 = Pop16((uint)(m[2] & s0m));
                        int c21 = Pop16((uint)(m[2] & s1m));
                        int c22 = n2 - c20 - c21;

                        int s0 = c00 + c11 + c22; // (0,1,2)
                        int s1 = c00 + c12 + c21; // (0,2,1)
                        int s2 = c01 + c10 + c22; // (1,0,2)
                        int s3 = c01 + c12 + c20; // (1,2,0)
                        int s4 = c02 + c10 + c21; // (2,0,1)
                        int s5 = c02 + c11 + c20; // (2,1,0)

                        // Argmax over 6
                        int s = s0;
                        if (s1 > s) s = s1;
                        if (s2 > s) s = s2;
                        if (s3 > s) s = s3;
                        if (s4 > s) s = s4;
                        if (s5 > s) s = s5;

                        if (s > bestScore)
                        {
                            bestScore = s;
                            bestPat = p;

                            if (s == 16)
                            {
                                // perfect match so early out
                                if (p <= 15)
                                    bestPatIndexFirst16 = (uint)bestPat;
                                break;
                            }
                        }

                        if (p == 15)
                        {
                            // for mode 0
                            bestPatIndexFirst16 = (uint)bestPat;
                        }
                    }
                }

                return bestPat;
            }
        }

        /// <summary>
        /// C++ <c>bc7f::estimate_mode0_or_2_rgb</c>: analytical mode 0 vs mode 2 evaluation without packing.
        /// Returns <see langword="false"/> if no 3-subset split exists or the estimate is <c>&gt;= sseEstToBeat</c>.
        /// | Rust: <c>estimate_mode0_or_2_rgb</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool EstimateMode0Or2Rgb(
            ref Mode02EstState outState,
            ReadOnlySpan<ColorRgba> pixels,
            float blockXr,
            float blockXg,
            float blockXb,
            int blockMeanR,
            int blockMeanG,
            int blockMeanB,
            float sseEstToBeat,
            uint flags)
        {
            return EstimateMode0Or2Rgb(
                ref outState, pixels, blockXr, blockXg, blockXb, blockMeanR, blockMeanG, blockMeanB,
                sseEstToBeat, flags, out _);
        }

        /// <summary>
        /// C++ <c>bc7f::estimate_mode0_or_2_rgb</c>: analytical mode 0 vs mode 2 evaluation without packing.
        /// Returns <see langword="false"/> if no 3-subset split exists (<paramref name="finalSseEst"/> = <c>1e9f</c>)
        /// or the estimate is <c>&gt;= sseEstToBeat</c>.
        /// | Rust: <c>estimate_mode0_or_2_rgb</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool EstimateMode0Or2Rgb(
            ref Mode02EstState outState,
            ReadOnlySpan<ColorRgba> pixels,
            float blockXr,
            float blockXg,
            float blockXb,
            int blockMeanR,
            int blockMeanG,
            int blockMeanB,
            float sseEstToBeat,
            uint flags,
            out float finalSseEst)
        {
            Debug.Assert(pixels.Length >= 16);

            unchecked
            {
                Span<byte> desired3Subsets = stackalloc byte[16];
                if (!Determine3Subsets(desired3Subsets, pixels, blockXr, blockXg, blockXb, blockMeanR, blockMeanG, blockMeanB))
                {
                    finalSseEst = 1e+9f;
                    return false;
                }

                Span<uint> bestPatIndices = stackalloc uint[2]; // mode 0 and 2
                bestPatIndices[1] = (uint)Pick3SubsetPatIndex(desired3Subsets, out bestPatIndices[0], flags);

                Debug.Assert(bestPatIndices[0] <= 15u && bestPatIndices[1] <= 63u);

                Span<float> totalQuantSseMode = stackalloc float[2];
                Span<float> totalSlamToLineSseMode = stackalloc float[2];

                Span<int> modeTotalC = stackalloc int[6]; // 2 modes x 3 subsets
                Span<int> modeLowC = stackalloc int[6];
                Span<int> modeHighC = stackalloc int[6];
                Span<int> modeTotalR = stackalloc int[6];
                Span<int> modeTotalG = stackalloc int[6];
                Span<int> modeTotalB = stackalloc int[6];

                Span<int> spans = stackalloc int[4];
                Span<int> zeroSpans = stackalloc int[4];
                Span<int> meanR = stackalloc int[3];
                Span<int> meanG = stackalloc int[3];
                Span<int> meanB = stackalloc int[3];
                Span<int> icov = stackalloc int[18]; // 3 subsets x 6
                Span<int> ar = stackalloc int[3];
                Span<int> ag = stackalloc int[3];
                Span<int> ab = stackalloc int[3];
                Span<float> cov = stackalloc float[6];
                Span<int> lowDot = stackalloc int[3];
                Span<int> highDot = stackalloc int[3];
                Span<uint> subsetHasInterior = stackalloc uint[3];

                byte[] part3 = Bc7Tables.s_bc7Partition3;

                for (int modeIter = 0; modeIter < 2; modeIter++)
                {
                    int mBase = modeIter * 3;

                    // mode 0 vs. mode 2
                    if (modeIter != 0 && bestPatIndices[0] == bestPatIndices[1])
                    {
                        for (int s = 0; s < 3; s++)
                        {
                            modeTotalC[3 + s] = modeTotalC[s];

                            modeLowC[3 + s] = modeLowC[s];
                            modeHighC[3 + s] = modeHighC[s];

                            modeTotalR[3 + s] = modeTotalR[s];
                            modeTotalG[3 + s] = modeTotalG[s];
                            modeTotalB[3 + s] = modeTotalB[s];

                            totalSlamToLineSseMode[1] = totalSlamToLineSseMode[0];
                        }
                    }
                    else
                    {
                        int patBase = (int)((bestPatIndices[modeIter] & 63u) * 16u);

                        for (int i = 0; i < 16; i++)
                        {
                            int r = pixels[i].R;
                            int g = pixels[i].G;
                            int b = pixels[i].B;
                            int subset = part3[patBase + i];

                            modeTotalR[mBase + subset] += r;
                            modeTotalG[mBase + subset] += g;
                            modeTotalB[mBase + subset] += b;
                            modeTotalC[mBase + subset] += 1;
                        }

                        for (int s = 0; s < 3; s++)
                        {
                            // t >= 1: every BC7 3-subset pattern has pixels in all 3 subsets.
                            uint t = (uint)modeTotalC[mBase + s];
                            uint h = t >> 1;

                            meanR[s] = (int)(((uint)modeTotalR[mBase + s] + h) / t);
                            meanG[s] = (int)(((uint)modeTotalG[mBase + s] + h) / t);
                            meanB[s] = (int)(((uint)modeTotalB[mBase + s] + h) / t);
                        }

                        icov.Clear();

                        for (int i = 0; i < 16; i++)
                        {
                            int subset = part3[patBase + i];
                            int covBase = subset * 6;

                            int r = (int)pixels[i].R - meanR[subset];
                            int g = (int)pixels[i].G - meanG[subset];
                            int b = (int)pixels[i].B - meanB[subset];
                            icov[covBase + 0] += r * r;
                            icov[covBase + 1] += r * g;
                            icov[covBase + 2] += r * b;
                            icov[covBase + 3] += g * g;
                            icov[covBase + 4] += g * b;
                            icov[covBase + 5] += b * b;
                        }

                        float totalSlamToLineSse = 0.0f;

                        for (int s = 0; s < 3; s++)
                        {
                            int covBase = s * 6;
                            for (int i = 0; i < 6; i++)
                                cov[i] = (float)icov[covBase + i];

                            int saxisR = 306;
                            int saxisG = 601;
                            int saxisB = 117;

                            if (Bc7fCommon.ComputePca3D(cov, out float altXr, out float altXg, out float altXb, out float subSlam, out _))
                            {
                                saxisR = DetOps.F32ToI32Sat((float)(altXr * 2048.0f));
                                saxisG = DetOps.F32ToI32Sat((float)(altXg * 2048.0f));
                                saxisB = DetOps.F32ToI32Sat((float)(altXb * 2048.0f));
                            }
                            totalSlamToLineSse = (float)(totalSlamToLineSse + subSlam);

                            ar[s] = (int)((uint)saxisR << 4);
                            ag[s] = (int)((uint)saxisG << 4);
                            ab[s] = (int)((uint)saxisB << 4);
                        }

                        totalSlamToLineSseMode[modeIter] = totalSlamToLineSse;

                        lowDot[0] = int.MaxValue;
                        lowDot[1] = int.MaxValue;
                        lowDot[2] = int.MaxValue;
                        highDot[0] = int.MinValue;
                        highDot[1] = int.MinValue;
                        highDot[2] = int.MinValue;

                        for (int i = 0; i < 16; i++)
                        {
                            int subset = part3[patBase + i];
                            int saxisR = ar[subset];
                            int saxisG = ag[subset];
                            int saxisB = ab[subset];

                            int dot = ((int)pixels[i].R * saxisR + (int)pixels[i].G * saxisG + (int)pixels[i].B * saxisB) + i;

                            if (dot < lowDot[subset])
                                lowDot[subset] = dot;
                            if (dot > highDot[subset])
                                highDot[subset] = dot;
                        }

                        for (int subset = 0; subset < 3; subset++)
                        {
                            modeLowC[mBase + subset] = lowDot[subset] & 15;
                            modeHighC[mBase + subset] = highDot[subset] & 15;
                        }
                    }

                    subsetHasInterior.Clear();
                    int patCheckBase = (int)((bestPatIndices[modeIter] & 63u) * 16u);
                    for (int i = 0; i < 16; i++)
                    {
                        int subset = part3[patCheckBase + i];
                        ColorRgba p = pixels[i];
                        ColorRgba lo = pixels[modeLowC[mBase + subset]];
                        ColorRgba hi = pixels[modeHighC[mBase + subset]];
                        uint neLo = (p.R != lo.R || p.G != lo.G || p.B != lo.B) ? 1u : 0u;
                        uint neHi = (p.R != hi.R || p.G != hi.G || p.B != hi.B) ? 1u : 0u;
                        subsetHasInterior[subset] |= neLo & neHi;
                    }

                    for (int subset = 0; subset < 3; subset++)
                    {
                        int lowPixel = modeLowC[mBase + subset];
                        int highPixel = modeHighC[mBase + subset];
                        float subsetSse;

                        if (subsetHasInterior[subset] != 0u)
                        {
                            spans[0] = (int)pixels[highPixel].R - (int)pixels[lowPixel].R;
                            spans[1] = (int)pixels[highPixel].G - (int)pixels[lowPixel].G;
                            spans[2] = (int)pixels[highPixel].B - (int)pixels[lowPixel].B;

                            if (modeIter == 0)
                            {
                                // mode 0: 4-bit endpoints, unique p-bits, 3-bit weights, slight p-bit endpoint scale factor
                                subsetSse = Bc7fCommon.AnalyticalQuantEstSse(
                                    16,
                                    8,
                                    3,
                                    spans,
                                    default,
                                    Bc7fCommon.UNIQUE_PBIT_DISCOUNT,
                                    modeTotalC[mBase + subset]);
                            }
                            else
                            {
                                // mode 2: 5-bit endpoints, no p-bits, 2-bit weights, no endpoint scale factor
                                subsetSse = Bc7fCommon.AnalyticalQuantEstSse(
                                    32,
                                    4,
                                    3,
                                    spans,
                                    default,
                                    1.0f,
                                    modeTotalC[mBase + subset]);
                            }
                        }
                        else
                        {
                            // <= 2 distinct colors in this subset: 0 actual weight quantization error for both 2-bit and 3-bit weights
                            if (modeIter == 0)
                            {
                                subsetSse = Bc7fCommon.AnalyticalQuantEstSse(
                                    16,
                                    2,
                                    3,
                                    zeroSpans,
                                    default,
                                    Bc7fCommon.UNIQUE_PBIT_DISCOUNT,
                                    modeTotalC[mBase + subset]);
                            }
                            else
                            {
                                subsetSse = Bc7fCommon.AnalyticalQuantEstSse(
                                    32,
                                    2,
                                    3,
                                    zeroSpans,
                                    default,
                                    1.0f,
                                    modeTotalC[mBase + subset]);
                            }
                        }

                        totalQuantSseMode[modeIter] = (float)(totalQuantSseMode[modeIter] + subsetSse);
                    }
                }

                float totalSseEstMode0 = (float)(totalQuantSseMode[0] + totalSlamToLineSseMode[0]);
                float totalSseEstMode2 = (float)(totalQuantSseMode[1] + totalSlamToLineSseMode[1]);

                bool useMode0 = totalSseEstMode0 < totalSseEstMode2;
                float bestSseEst = useMode0 ? totalSseEstMode0 : totalSseEstMode2;
                finalSseEst = bestSseEst;

                if (bestSseEst >= sseEstToBeat)
                    return false;

                int mIdx = useMode0 ? 0 : 1;
                int winBase = mIdx * 3;
                outState.BestPatIndex = bestPatIndices[mIdx];
                outState.LowC0 = modeLowC[winBase + 0];
                outState.LowC1 = modeLowC[winBase + 1];
                outState.LowC2 = modeLowC[winBase + 2];
                outState.HighC0 = modeHighC[winBase + 0];
                outState.HighC1 = modeHighC[winBase + 1];
                outState.HighC2 = modeHighC[winBase + 2];
                outState.TotalR0 = modeTotalR[winBase + 0];
                outState.TotalR1 = modeTotalR[winBase + 1];
                outState.TotalR2 = modeTotalR[winBase + 2];
                outState.TotalG0 = modeTotalG[winBase + 0];
                outState.TotalG1 = modeTotalG[winBase + 1];
                outState.TotalG2 = modeTotalG[winBase + 2];
                outState.TotalB0 = modeTotalB[winBase + 0];
                outState.TotalB1 = modeTotalB[winBase + 1];
                outState.TotalB2 = modeTotalB[winBase + 2];
                outState.SseEst = bestSseEst;
                outState.UseMode0 = useMode0;
                return true;
            }
        }

        /// <summary>
        /// C++ <c>bc7f::finish_pack_mode0_or_2_rgb</c>: finishes packing a mode 0 or mode 2 block from
        /// <paramref name="st"/> without computing actual block SSE.
        /// | Rust: <c>finish_pack_mode0_or_2_rgb</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void FinishPackMode0Or2Rgb(
            out Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            in Mode02EstState st)
        {
            FinishPackMode0Or2RgbCore(out block, pixels, in st, false, out _);
        }

        /// <summary>
        /// C++ <c>bc7f::finish_pack_mode0_or_2_rgb</c>: finishes packing a mode 0 or mode 2 block from
        /// <paramref name="st"/> and returns its actual SSE in <paramref name="actualSse"/>.
        /// | Rust: <c>finish_pack_mode0_or_2_rgb</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void FinishPackMode0Or2Rgb(
            out Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            in Mode02EstState st,
            out uint actualSse)
        {
            FinishPackMode0Or2RgbCore(out block, pixels, in st, true, out actualSse);
        }

        private static void FinishPackMode0Or2RgbCore(
            out Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            in Mode02EstState st,
            bool computeActualSse,
            out uint actualSse)
        {
            Debug.Assert(pixels.Length >= 16);

            unchecked
            {
                actualSse = 0u;
                uint bestPatIndex = st.BestPatIndex;
                int patBase = (int)((bestPatIndex & 63u) * 16u);
                byte[] part3 = Bc7Tables.s_bc7Partition3;

                if (st.UseMode0)
                {
                    Span<uint> lr = stackalloc uint[3];
                    Span<uint> lg = stackalloc uint[3];
                    Span<uint> lb = stackalloc uint[3];
                    Span<uint> hr = stackalloc uint[3];
                    Span<uint> hg = stackalloc uint[3];
                    Span<uint> hb = stackalloc uint[3];
                    Span<uint> pbits = stackalloc uint[6];

                    sbyte[] m0Diff = Bc7fCommon.PbitM0DiffArray;
                    byte[][] m0Q512 = Bc7fCommon.PbitM0Q512Array;

                    for (int s = 0; s < 3; s++)
                    {
                        int lc = st.GetLowC(s);
                        int hc = st.GetHighC(s);
                        uint lp = (m0Diff[pixels[lc].R] + m0Diff[pixels[lc].G] + m0Diff[pixels[lc].B]) < 0 ? 1u : 0u;
                        uint hp = (m0Diff[pixels[hc].R] + m0Diff[pixels[hc].G] + m0Diff[pixels[hc].B]) < 0 ? 1u : 0u;
                        pbits[s * 2] = lp;
                        pbits[s * 2 + 1] = hp;
                        byte[] q512Lp = m0Q512[lp];
                        byte[] q512Hp = m0Q512[hp];
                        lr[s] = q512Lp[(int)pixels[lc].R << 1];
                        lg[s] = q512Lp[(int)pixels[lc].G << 1];
                        lb[s] = q512Lp[(int)pixels[lc].B << 1];
                        hr[s] = q512Hp[(int)pixels[hc].R << 1];
                        hg[s] = q512Hp[(int)pixels[hc].G << 1];
                        hb[s] = q512Hp[(int)pixels[hc].B << 1];
                    }

                    Span<byte> curWeights = stackalloc byte[16];
                    Bc7fCommon.EvalWeightsMode0Rgb(pixels, curWeights, lr, lg, lb, hr, hg, hb, pbits, bestPatIndex);

                    Span<float> z00 = stackalloc float[3];
                    Span<float> z10 = stackalloc float[3];
                    Span<float> z11 = stackalloc float[3];
                    Span<float> q00R = stackalloc float[3];
                    Span<float> q00G = stackalloc float[3];
                    Span<float> q00B = stackalloc float[3];

                    Vec4F[] lsTab = Bc7fCommon.Bc73BitLsTabArray;
                    for (int i = 0; i < 16; i++)
                    {
                        int subset = part3[patBase + i];
                        int sel = curWeights[i];
                        Debug.Assert(sel <= 7);
                        sel &= 7;

                        Vec4F sw = lsTab[sel];
                        z00[subset] = (float)(z00[subset] + sw.X);
                        z10[subset] = (float)(z10[subset] + sw.Y);
                        z11[subset] = (float)(z11[subset] + sw.Z);

                        float w = sw.W;
                        q00R[subset] = (float)(q00R[subset] + (float)(w * (float)pixels[i].R));
                        q00G[subset] = (float)(q00G[subset] + (float)(w * (float)pixels[i].G));
                        q00B[subset] = (float)(q00B[subset] + (float)(w * (float)pixels[i].B));
                    }

                    for (int s = 0; s < 3; s++)
                    {
                        float q10R = (float)((float)st.GetTotalR(s) - q00R[s]);
                        float q10G = (float)((float)st.GetTotalG(s) - q00G[s]);
                        float q10B = (float)((float)st.GetTotalB(s) - q00B[s]);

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

                        Bc7fCommon.FastOptM0Flt(
                            slr, slg, slb, shr, shg, shb,
                            z11[s], z00[s], z10[s],
                            out lr[s], out lg[s], out lb[s],
                            out hr[s], out hg[s], out hb[s],
                            out uint p0, out uint p1);
                        pbits[s * 2] = p0;
                        pbits[s * 2 + 1] = p1;
                    }

                    if (computeActualSse)
                    {
                        actualSse = Bc7fCommon.EvalWeightsMode0RgbSse(
                            pixels, curWeights, lr, lg, lb, hr, hg, hb, pbits, bestPatIndex);
                    }
                    else
                    {
                        Bc7fCommon.EvalWeightsMode0Rgb(
                            pixels, curWeights, lr, lg, lb, hr, hg, hb, pbits, bestPatIndex);
                    }

                    Bc7fPack.EncodeMode0RgbBlock(
                        out block, bestPatIndex, lr, lg, lb, hr, hg, hb, pbits, curWeights);
                }
                else
                {
                    Span<uint> lr = stackalloc uint[3];
                    Span<uint> lg = stackalloc uint[3];
                    Span<uint> lb = stackalloc uint[3];
                    Span<uint> hr = stackalloc uint[3];
                    Span<uint> hg = stackalloc uint[3];
                    Span<uint> hb = stackalloc uint[3];

                    for (int s = 0; s < 3; s++)
                    {
                        int lc = st.GetLowC(s);
                        int hc = st.GetHighC(s);

                        lr[s] = (uint)Bc7fCommon.To5(pixels[lc].R);
                        lg[s] = (uint)Bc7fCommon.To5(pixels[lc].G);
                        lb[s] = (uint)Bc7fCommon.To5(pixels[lc].B);

                        hr[s] = (uint)Bc7fCommon.To5(pixels[hc].R);
                        hg[s] = (uint)Bc7fCommon.To5(pixels[hc].G);
                        hb[s] = (uint)Bc7fCommon.To5(pixels[hc].B);
                    }

                    Span<byte> curWeights = stackalloc byte[16];
                    Bc7fCommon.EvalWeightsMode2Rgb(pixels, curWeights, lr, lg, lb, hr, hg, hb, bestPatIndex);

                    Span<float> z00 = stackalloc float[3];
                    Span<float> z10 = stackalloc float[3];
                    Span<float> z11 = stackalloc float[3];
                    Span<float> q00R = stackalloc float[3];
                    Span<float> q00G = stackalloc float[3];
                    Span<float> q00B = stackalloc float[3];

                    Vec4F[] lsTab = Bc7fCommon.Bc72BitLsTabArray;
                    for (int i = 0; i < 16; i++)
                    {
                        int subset = part3[patBase + i];
                        int sel = curWeights[i];
                        Debug.Assert(sel <= 3);
                        sel &= 3;

                        Vec4F sw = lsTab[sel];
                        z00[subset] = (float)(z00[subset] + sw.X);
                        z10[subset] = (float)(z10[subset] + sw.Y);
                        z11[subset] = (float)(z11[subset] + sw.Z);

                        float w = sw.W;
                        q00R[subset] = (float)(q00R[subset] + (float)(w * (float)pixels[i].R));
                        q00G[subset] = (float)(q00G[subset] + (float)(w * (float)pixels[i].G));
                        q00B[subset] = (float)(q00B[subset] + (float)(w * (float)pixels[i].B));
                    }

                    for (int s = 0; s < 3; s++)
                    {
                        float q10R = (float)((float)st.GetTotalR(s) - q00R[s]);
                        float q10G = (float)((float)st.GetTotalG(s) - q00G[s]);
                        float q10B = (float)((float)st.GetTotalB(s) - q00B[s]);

                        float z01 = z10[s];

                        float det = (float)((float)(z00[s] * z11[s]) - (float)(z01 * z10[s]));
                        if ((float)MathF.Abs(det) < 1e-8f)
                            continue;

                        det = (float)(1.0f / det);

                        float iz00 = (float)(z11[s] * det);
                        float iz01 = (float)(-z01 * det);
                        float iz10 = (float)(-z10[s] * det);
                        float iz11 = (float)(z00[s] * det);

                        hr[s] = (uint)Bc7fCommon.To5Clamp((float)((float)(iz00 * q00R[s]) + (float)(iz01 * q10R)));
                        lr[s] = (uint)Bc7fCommon.To5Clamp((float)((float)(iz10 * q00R[s]) + (float)(iz11 * q10R)));

                        hg[s] = (uint)Bc7fCommon.To5Clamp((float)((float)(iz00 * q00G[s]) + (float)(iz01 * q10G)));
                        lg[s] = (uint)Bc7fCommon.To5Clamp((float)((float)(iz10 * q00G[s]) + (float)(iz11 * q10G)));

                        hb[s] = (uint)Bc7fCommon.To5Clamp((float)((float)(iz00 * q00B[s]) + (float)(iz01 * q10B)));
                        lb[s] = (uint)Bc7fCommon.To5Clamp((float)((float)(iz10 * q00B[s]) + (float)(iz11 * q10B)));
                    }

                    if (computeActualSse)
                    {
                        actualSse = Bc7fCommon.EvalWeightsMode2RgbSse(
                            pixels, curWeights, lr, lg, lb, hr, hg, hb, bestPatIndex);
                    }
                    else
                    {
                        Bc7fCommon.EvalWeightsMode2Rgb(
                            pixels, curWeights, lr, lg, lb, hr, hg, hb, bestPatIndex);
                    }

                    Bc7fPack.EncodeMode2RgbBlock(
                        out block, bestPatIndex, lr, lg, lb, hr, hg, hb, curWeights);
                }

#if DEBUG
                if (computeActualSse)
                {
                    uint expectedSse = Bc7fCommon.CalcSse(in block, pixels);
                    Debug.Assert(expectedSse == actualSse);
                }
#endif
            }
        }

        /// <summary>
        /// C++ <c>bc7f::pack_mode02_or_13_rgb_analytical</c>: estimate mode 0/2, try mode 1/3 against that estimate,
        /// and finish packing mode 0/2 only if mode 1/3 did not beat it (at most one block encode).
        /// | Rust: <c>pack_mode02_or_13_rgb_analytical</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.NoInlining)]
        public static bool PackMode02Or13RgbAnalytical(
            ref Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            float altXr,
            float altXg,
            float altXb,
            int meanR,
            int meanG,
            int meanB,
            float mode6SseEst,
            uint flags)
        {
            Mode02EstState m02 = default;
            if (EstimateMode0Or2Rgb(ref m02, pixels, altXr, altXg, altXb, meanR, meanG, meanB, mode6SseEst, flags))
            {
                if (!PackMode1Or3Rgb(ref block, pixels, altXr, altXg, altXb, meanR, meanG, meanB, m02.SseEst, flags))
                {
                    FinishPackMode0Or2Rgb(out block, pixels, in m02);
                }
                return true;
            }
            return false;
        }

        /// <summary>
        /// C++ <c>bc7f::pack_mode0_or_2_rgb</c> (basisu_transcoder.cpp): pack an RGB block as BC7 mode 0 (high span)
        /// or mode 2 (low span), whichever the analytical SSE estimate prefers.
        /// Returns <see langword="false"/> (leaving <paramref name="block"/> untouched) when no 3-subset split exists
        /// or the estimate is <c>&gt;= sseEstToBeat</c>.
        /// | Rust: <c>pack_mode0_or_2_rgb</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool PackMode0Or2Rgb(
            ref Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            float blockXr,
            float blockXg,
            float blockXb,
            int blockMeanR,
            int blockMeanG,
            int blockMeanB,
            float sseEstToBeat,
            uint flags)
        {
            Mode02EstState st = default;
            if (!EstimateMode0Or2Rgb(
                ref st, pixels, blockXr, blockXg, blockXb, blockMeanR, blockMeanG, blockMeanB, sseEstToBeat, flags))
            {
                return false;
            }
            FinishPackMode0Or2Rgb(out block, pixels, in st);
            return true;
        }

        /// <summary>
        /// C++ <c>bc7f::pack_mode0_or_2_rgb</c> (basisu_transcoder.cpp), reporting <paramref name="finalSseEst"/>
        /// (<c>1e9f</c> if no 3-subset split exists, else the chosen mode's estimate) without computing actual SSE.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool PackMode0Or2Rgb(
            ref Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            float blockXr,
            float blockXg,
            float blockXb,
            int blockMeanR,
            int blockMeanG,
            int blockMeanB,
            float sseEstToBeat,
            uint flags,
            out float finalSseEst)
        {
            Mode02EstState st = default;
            if (!EstimateMode0Or2Rgb(
                ref st, pixels, blockXr, blockXg, blockXb, blockMeanR, blockMeanG, blockMeanB,
                sseEstToBeat, flags, out finalSseEst))
            {
                return false;
            }
            FinishPackMode0Or2Rgb(out block, pixels, in st);
            return true;
        }

        /// <summary>
        /// C++ <c>bc7f::pack_mode0_or_2_rgb</c> (basisu_transcoder.cpp), updating <paramref name="actualSse"/>
        /// on success (left untouched on bailout).
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool PackMode0Or2Rgb(
            ref Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            float blockXr,
            float blockXg,
            float blockXb,
            int blockMeanR,
            int blockMeanG,
            int blockMeanB,
            float sseEstToBeat,
            uint flags,
            ref uint actualSse)
        {
            Mode02EstState st = default;
            if (!EstimateMode0Or2Rgb(
                ref st, pixels, blockXr, blockXg, blockXb, blockMeanR, blockMeanG, blockMeanB, sseEstToBeat, flags))
            {
                return false;
            }
            FinishPackMode0Or2Rgb(out block, pixels, in st, out actualSse);
            return true;
        }

        /// <summary>
        /// C++ <c>bc7f::pack_mode0_or_2_rgb</c> (basisu_transcoder.cpp), reporting both <paramref name="finalSseEst"/>
        /// and <paramref name="actualSse"/> (updated on success, untouched on bailout).
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool PackMode0Or2Rgb(
            ref Bc7Block block,
            ReadOnlySpan<ColorRgba> pixels,
            float blockXr,
            float blockXg,
            float blockXb,
            int blockMeanR,
            int blockMeanG,
            int blockMeanB,
            float sseEstToBeat,
            uint flags,
            out float finalSseEst,
            ref uint actualSse)
        {
            Mode02EstState st = default;
            if (!EstimateMode0Or2Rgb(
                ref st, pixels, blockXr, blockXg, blockXb, blockMeanR, blockMeanG, blockMeanB,
                sseEstToBeat, flags, out finalSseEst))
            {
                return false;
            }
            FinishPackMode0Or2Rgb(out block, pixels, in st, out actualSse);
            return true;
        }
    }
}
