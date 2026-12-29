// Weights.cs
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

// C++: transcoder/basisu_astc_helpers.h (weighted_sample, compute_upsample_weights, upsample_weight_grid, upsample_weight_grid_xuastc_ldr)
// Rust: rust/xuastc-dec/src/astc_helpers/weights.rs

using System;
using System.Diagnostics;
using System.Runtime.CompilerServices;

namespace BasisUniversal.AstcHelpers
{
    /// <summary>
    /// One texel's bilinear tap set: top-left grid sample <c>(SrcX, SrcY)</c> and the four tap weights
    /// <c>W00, W01, W10, W11</c> (corresponding to <c>weights[dy][dx]</c>, sum 16, rounded by adding 8 before <c>&gt;&gt; 4</c>).
    /// Stored as 6 inline value bytes for zero-GC stack allocation.
    /// C++: <c>astc_helpers::weighted_sample</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>weights::WeightedSample</c>
    /// </summary>
    public struct WeightedSample : IEquatable<WeightedSample>
    {
        /// <summary>Grid column of the top-left tap. C++: <c>m_src_x</c>.</summary>
        public byte SrcX;
        /// <summary>Grid row of the top-left tap. C++: <c>m_src_y</c>.</summary>
        public byte SrcY;
        /// <summary>Tap weight <c>[dy=0][dx=0]</c>, scaled by 16. C++: <c>m_weights[0][0]</c>.</summary>
        public byte W00;
        /// <summary>Tap weight <c>[dy=0][dx=1]</c>, scaled by 16. C++: <c>m_weights[0][1]</c>.</summary>
        public byte W01;
        /// <summary>Tap weight <c>[dy=1][dx=0]</c>, scaled by 16. C++: <c>m_weights[1][0]</c>.</summary>
        public byte W10;
        /// <summary>Tap weight <c>[dy=1][dx=1]</c>, scaled by 16. C++: <c>m_weights[1][1]</c>.</summary>
        public byte W11;

        /// <summary>Constructs a <see cref="WeightedSample"/> with explicit coordinates and 2x2 tap weights.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public WeightedSample(byte srcX, byte srcY, byte w00, byte w01, byte w10, byte w11)
        {
            SrcX = srcX;
            SrcY = srcY;
            W00 = w00;
            W01 = w01;
            W10 = w10;
            W11 = w11;
        }

        /// <summary>Indexed access to tap weight <c>[dy, dx]</c> (<c>dy</c>, <c>dx</c> in 0..1).</summary>
        public readonly byte this[int dy, int dx]
        {
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            get
            {
                if (unchecked((uint)dy) > 1u || unchecked((uint)dx) > 1u)
                    throw new ArgumentOutOfRangeException(dy > 1 || dy < 0 ? nameof(dy) : nameof(dx));
                return dy == 0
                    ? (dx == 0 ? W00 : W01)
                    : (dx == 0 ? W10 : W11);
            }
        }

        /// <inheritdoc />
        public readonly bool Equals(WeightedSample other) =>
            SrcX == other.SrcX && SrcY == other.SrcY
            && W00 == other.W00 && W01 == other.W01
            && W10 == other.W10 && W11 == other.W11;

        /// <inheritdoc />
        public readonly override bool Equals(object? obj) => obj is WeightedSample other && Equals(other);

        /// <inheritdoc />
        public readonly override int GetHashCode() => HashCode.Combine(SrcX, SrcY, W00, W01, W10, W11);

        public static bool operator ==(WeightedSample a, WeightedSample b) => a.Equals(b);
        public static bool operator !=(WeightedSample a, WeightedSample b) => !a.Equals(b);
    }

    /// <summary>
    /// Weight-grid bilinear infill: <see cref="ComputeUpsampleWeights"/>, <see cref="UpsampleWeightGrid"/>,
    /// and the incremental two-plane <see cref="UpsampleWeightGridXuastcLdr"/>.
    /// C++: <c>transcoder/basisu_astc_helpers.h</c> | Rust: <c>astc_helpers/weights.rs</c>
    /// </summary>
    public static class Weights
    {
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static AstcError CheckDims(uint bx, uint by, uint wx, uint wy)
        {
            if (bx < 2u || bx > AstcConstants.MAX_BLOCK_DIM || by < 2u || by > AstcConstants.MAX_BLOCK_DIM)
                return AstcError.InvalidBlockSize;
            if (wx < 2u || wy < 2u || wx > bx || wy > by)
                return AstcError.InvalidGrid;
            return AstcError.None;
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static WeightedSample TapsFrom(uint gx, uint gy)
        {
            unchecked
            {
                uint jx = gx >> 4;
                uint jy = gy >> 4;
                uint fx = gx & 0xFu;
                uint fy = gy & 0xFu;
                uint w11 = (fx * fy + 8u) >> 4;
                // C++ uint32_t arithmetic: 16 - fx - fy can wrap below zero before + w11 brings it back to 0..=16.
                uint w10 = fy - w11;
                uint w01 = fx - w11;
                uint w00 = 16u - fx - fy + w11;
                return new WeightedSample((byte)jx, (byte)jy, (byte)w00, (byte)w01, (byte)w10, (byte)w11);
            }
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static uint AxisScale(uint d) => (1024u + (d >> 1)) / (d - 1u);

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static bool TryInfill(ReadOnlySpan<byte> src, uint wx, WeightedSample t, out byte value)
        {
            uint sx = t.SrcX;
            uint sy = t.SrcY;
            uint total = 8u;

            if (t.W00 != 0)
            {
                uint idx = sx + sy * wx;
                if (idx >= (uint)src.Length) { value = 0; return false; }
                total += (uint)src[(int)idx] * t.W00;
            }
            if (t.W01 != 0)
            {
                uint idx = (sx + 1u) + sy * wx;
                if (idx >= (uint)src.Length) { value = 0; return false; }
                total += (uint)src[(int)idx] * t.W01;
            }
            if (t.W10 != 0)
            {
                uint idx = sx + (sy + 1u) * wx;
                if (idx >= (uint)src.Length) { value = 0; return false; }
                total += (uint)src[(int)idx] * t.W10;
            }
            if (t.W11 != 0)
            {
                uint idx = (sx + 1u) + (sy + 1u) * wx;
                if (idx >= (uint)src.Length) { value = 0; return false; }
                total += (uint)src[(int)idx] * t.W11;
            }

            uint res = total >> 4;
            if (res > 255u)
            {
                value = 0;
                return false;
            }
            value = (byte)res;
            return true;
        }

        /// <summary>
        /// Fills <paramref name="weights"/> (<c>weights[x + y * blockWidth]</c>) with the bilinear taps of every texel
        /// of a <c>blockWidth x blockHeight</c> block for a <c>weightGridWidth x weightGridHeight</c> grid.
        /// Debug builds assert on caller errors; data-driven callers use <see cref="ComputeUpsampleWeightsQuiet"/>.
        /// C++: <c>astc_helpers::compute_upsample_weights</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>weights::compute_upsample_weights</c>
        /// </summary>
        public static AstcError ComputeUpsampleWeights(
            int blockWidth,
            int blockHeight,
            int weightGridWidth,
            int weightGridHeight,
            Span<WeightedSample> weights)
        {
            AstcError r = ComputeUpsampleWeightsQuiet(blockWidth, blockHeight, weightGridWidth, weightGridHeight, weights);
            AstcConstants.AssertNoCallerError(r, nameof(ComputeUpsampleWeights), static _ => true);
            return r;
        }

        /// <summary>
        /// Non-asserting variant of <see cref="ComputeUpsampleWeights"/>.
        /// C++: <c>astc_helpers::compute_upsample_weights</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>weights::compute_upsample_weights_quiet</c>
        /// </summary>
        public static AstcError ComputeUpsampleWeightsQuiet(
            int blockWidth,
            int blockHeight,
            int weightGridWidth,
            int weightGridHeight,
            Span<WeightedSample> weights)
        {
            uint bx = blockWidth >= 0 ? (uint)blockWidth : 0u;
            uint by = blockHeight >= 0 ? (uint)blockHeight : 0u;
            uint wx = weightGridWidth >= 0 ? (uint)weightGridWidth : 0u;
            uint wy = weightGridHeight >= 0 ? (uint)weightGridHeight : 0u;

            AstcError dimErr = CheckDims(bx, by, wx, wy);
            if (dimErr != AstcError.None)
                return dimErr;

            int count = (int)(bx * by);
            if (weights.Length < count)
                return AstcError.BufferTooSmall;

            uint scaleX = AxisScale(bx);
            uint scaleY = AxisScale(by);
            int idx = 0;
            for (uint y = 0u; y < by; y++)
            {
                uint gy = (scaleY * y * (wy - 1u) + 32u) >> 6;
                for (uint x = 0u; x < bx; x++)
                {
                    uint gx = (scaleX * x * (wx - 1u) + 32u) >> 6;
                    weights[idx++] = TapsFrom(gx, gy);
                }
            }

            return AstcError.None;
        }

        /// <summary>
        /// Upsamples a <c>wx x wy</c> grid of dequantized weights (0..=64) to a <c>bx x by</c> block.
        /// Debug builds assert on caller errors; data-driven callers use <see cref="UpsampleWeightGridQuiet"/>.
        /// C++: <c>astc_helpers::upsample_weight_grid</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>weights::upsample_weight_grid</c>
        /// </summary>
        public static AstcError UpsampleWeightGrid(
            uint bx,
            uint by,
            uint wx,
            uint wy,
            ReadOnlySpan<byte> srcWeights,
            Span<byte> dstWeights)
        {
            AstcError r = UpsampleWeightGridQuiet(bx, by, wx, wy, srcWeights, dstWeights);
            AstcConstants.AssertNoCallerError(r, nameof(UpsampleWeightGrid), static _ => true);
            return r;
        }

        /// <summary>
        /// Non-asserting variant of <see cref="UpsampleWeightGrid"/>.
        /// C++: <c>astc_helpers::upsample_weight_grid</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>weights::upsample_weight_grid_quiet</c>
        /// </summary>
        public static AstcError UpsampleWeightGridQuiet(
            uint bx,
            uint by,
            uint wx,
            uint wy,
            ReadOnlySpan<byte> srcWeights,
            Span<byte> dstWeights)
        {
            AstcError dimErr = CheckDims(bx, by, wx, wy);
            if (dimErr != AstcError.None)
                return dimErr;

            int ns = (int)(wx * wy);
            int nd = (int)(bx * by);
            if (srcWeights.Length < ns || dstWeights.Length < nd)
                return AstcError.BufferTooSmall;

            ReadOnlySpan<byte> src = srcWeights.Slice(0, ns);
            Span<byte> dst = dstWeights.Slice(0, nd);
            if (ns == nd)
            {
                src.CopyTo(dst);
                return AstcError.None;
            }

            // Copy source grid to stack so in-place / overlapping srcWeights and dstWeights are safe (ns <= 144).
            Span<byte> srcCopy = stackalloc byte[ns];
            src.CopyTo(srcCopy);

            Span<WeightedSample> taps = stackalloc WeightedSample[(int)AstcConstants.MAX_BLOCK_PIXELS];
            AstcError tapErr = ComputeUpsampleWeightsQuiet((int)bx, (int)by, (int)wx, (int)wy, taps);
            if (tapErr != AstcError.None)
                return tapErr;

            for (int i = 0; i < nd; i++)
            {
                WeightedSample t = taps[i];
                Debug.Assert((t.W00 | t.W01 | t.W10 | t.W11) != 0);
                if (!TryInfill(srcCopy, wx, t, out byte val))
                    return AstcError.BufferTooSmall;
                dst[i] = val;
            }

            return AstcError.None;
        }

        /// <summary>
        /// Single-plane XUASTC LDR incremental upsampler (requires grid strictly smaller than block).
        /// Debug builds assert on caller errors; data-driven callers use <see cref="UpsampleWeightGridXuastcLdrQuiet(uint, uint, uint, uint, ReadOnlySpan{byte}, Span{byte})"/>.
        /// C++: <c>astc_helpers::upsample_weight_grid_xuastc_ldr</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>weights::upsample_weight_grid_xuastc_ldr</c>
        /// </summary>
        public static AstcError UpsampleWeightGridXuastcLdr(
            uint bx,
            uint by,
            uint wx,
            uint wy,
            ReadOnlySpan<byte> srcWeights0,
            Span<byte> dstWeights0)
        {
            AstcError r = UpsampleWeightGridXuastcLdrCore(
                bx, by, wx, wy, srcWeights0, dstWeights0, ReadOnlySpan<byte>.Empty, Span<byte>.Empty, false);
            AstcConstants.AssertNoCallerError(r, nameof(UpsampleWeightGridXuastcLdr), static _ => true);
            return r;
        }

        /// <summary>
        /// Dual-plane XUASTC LDR incremental upsampler (requires grid strictly smaller than block).
        /// Debug builds assert on caller errors; data-driven callers use <see cref="UpsampleWeightGridXuastcLdrQuiet(uint, uint, uint, uint, ReadOnlySpan{byte}, Span{byte}, ReadOnlySpan{byte}, Span{byte})"/>.
        /// C++: <c>astc_helpers::upsample_weight_grid_xuastc_ldr</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>weights::upsample_weight_grid_xuastc_ldr</c>
        /// </summary>
        public static AstcError UpsampleWeightGridXuastcLdr(
            uint bx,
            uint by,
            uint wx,
            uint wy,
            ReadOnlySpan<byte> srcWeights0,
            Span<byte> dstWeights0,
            ReadOnlySpan<byte> srcWeights1,
            Span<byte> dstWeights1)
        {
            AstcError r = UpsampleWeightGridXuastcLdrCore(
                bx, by, wx, wy, srcWeights0, dstWeights0, srcWeights1, dstWeights1, true);
            AstcConstants.AssertNoCallerError(r, nameof(UpsampleWeightGridXuastcLdr), static _ => true);
            return r;
        }

        /// <summary>
        /// Non-asserting single-plane variant of <see cref="UpsampleWeightGridXuastcLdr(uint, uint, uint, uint, ReadOnlySpan{byte}, Span{byte})"/>.
        /// C++: <c>astc_helpers::upsample_weight_grid_xuastc_ldr</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>weights::upsample_weight_grid_xuastc_ldr_quiet</c>
        /// </summary>
        public static AstcError UpsampleWeightGridXuastcLdrQuiet(
            uint bx,
            uint by,
            uint wx,
            uint wy,
            ReadOnlySpan<byte> srcWeights0,
            Span<byte> dstWeights0)
        {
            return UpsampleWeightGridXuastcLdrCore(
                bx, by, wx, wy, srcWeights0, dstWeights0, ReadOnlySpan<byte>.Empty, Span<byte>.Empty, false);
        }

        /// <summary>
        /// Non-asserting dual-plane variant of <see cref="UpsampleWeightGridXuastcLdr(uint, uint, uint, uint, ReadOnlySpan{byte}, Span{byte}, ReadOnlySpan{byte}, Span{byte})"/>.
        /// C++: <c>astc_helpers::upsample_weight_grid_xuastc_ldr</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>weights::upsample_weight_grid_xuastc_ldr_quiet</c>
        /// </summary>
        public static AstcError UpsampleWeightGridXuastcLdrQuiet(
            uint bx,
            uint by,
            uint wx,
            uint wy,
            ReadOnlySpan<byte> srcWeights0,
            Span<byte> dstWeights0,
            ReadOnlySpan<byte> srcWeights1,
            Span<byte> dstWeights1)
        {
            return UpsampleWeightGridXuastcLdrCore(
                bx, by, wx, wy, srcWeights0, dstWeights0, srcWeights1, dstWeights1, true);
        }

        private static AstcError UpsampleWeightGridXuastcLdrCore(
            uint bx,
            uint by,
            uint wx,
            uint wy,
            ReadOnlySpan<byte> srcWeights0,
            Span<byte> dstWeights0,
            ReadOnlySpan<byte> srcWeights1,
            Span<byte> dstWeights1,
            bool hasPlane1)
        {
            AstcError dimErr = CheckDims(bx, by, wx, wy);
            if (dimErr != AstcError.None)
                return dimErr;
            if (bx == wx && by == wy)
                return AstcError.InvalidGrid;

            int ns = (int)(wx * wy);
            int nd = (int)(bx * by);
            if (srcWeights0.Length < ns || dstWeights0.Length < nd)
                return AstcError.BufferTooSmall;
            if (hasPlane1 && (srcWeights1.Length < ns || dstWeights1.Length < nd))
                return AstcError.BufferTooSmall;

            // Copy source grids to stack so in-place / overlapping src and dst spans are safe (ns <= 144).
            Span<byte> src0 = stackalloc byte[ns];
            srcWeights0.Slice(0, ns).CopyTo(src0);
            Span<byte> dst0 = dstWeights0.Slice(0, nd);
            Span<byte> src1 = hasPlane1 ? stackalloc byte[ns] : Span<byte>.Empty;
            if (hasPlane1)
                srcWeights1.Slice(0, ns).CopyTo(src1);
            Span<byte> dst1 = hasPlane1 ? dstWeights1.Slice(0, nd) : Span<byte>.Empty;

            uint scaleX = AxisScale(bx);
            uint scaleY = AxisScale(by);
            uint gyInc = scaleY * (wy - 1u);
            uint gxInc = scaleX * (wx - 1u);
            uint gyu = 32u;
            int i = 0;

            for (uint y = 0u; y < by; y++)
            {
                uint gy = gyu >> 6;
                gyu += gyInc;
                uint gxu = 32u;
                for (uint x = 0u; x < bx; x++)
                {
                    uint gx = gxu >> 6;
                    gxu += gxInc;
                    WeightedSample t = TapsFrom(gx, gy);
                    Debug.Assert((t.W00 | t.W01 | t.W10 | t.W11) != 0);

                    if (!TryInfill(src0, wx, t, out byte v0))
                        return AstcError.BufferTooSmall;
                    dst0[i] = v0;

                    if (hasPlane1)
                    {
                        if (!TryInfill(src1, wx, t, out byte v1))
                            return AstcError.BufferTooSmall;
                        dst1[i] = v1;
                    }

                    i++;
                }
            }

            return AstcError.None;
        }
    }
}
