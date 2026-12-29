// Bc7fPack.cs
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

// C++: transcoder/basisu_transcoder.cpp (bc7f::encode_mode0..7, pack_mode5_solid,
//      determine_unique_pbits, determine_shared_pbits, fast_roundf_int)
// Rust: rust/bc7f/src/bc7f/pack.rs

using System;
using System.Diagnostics;
using System.Runtime.CompilerServices;
using BasisUniversal.AstcHelpers;

namespace BasisUniversal.Bc7f
{
    /// <summary>
    /// Physical BC7 block packers (<c>encode_mode0_rgb_block</c> .. <c>encode_mode7_rgba_block</c>,
    /// <c>pack_mode5_solid</c>), float p-bit searches (<c>determine_unique_pbits</c>, <c>determine_shared_pbits</c>),
    /// and <c>fast_roundf_int</c>, shared by <see cref="Bc7uLogBlk"/> and the <c>bc7f</c> encoder.
    /// C++: <c>bc7f</c> (<c>basisu_transcoder.cpp</c>) | Rust: <c>rust/bc7f/src/bc7f/pack.rs</c>
    /// </summary>
    public static class Bc7fPack
    {
        static Bc7fPack() => DetOps.EnsureFpEnvironmentChecked();

        /// <summary>
        /// Round half away from zero via truncation (saturating <c>f32 -&gt; i32</c> matching Rust <c>as i32</c>).
        /// C++: <c>bc7f::fast_roundf_int</c> (basisu_transcoder.cpp) | Rust: <c>bc7f::pack::fast_roundf_int</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int FastRoundfInt(float x)
        {
            return x >= 0.0f ? DetOps.F32ToI32Sat((float)(x + 0.5f)) : DetOps.F32ToI32Sat((float)(x - 0.5f));
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static int ClampI(int value, int low, int high)
        {
            if (value < low)
                return low;
            if (value > high)
                return high;
            return value;
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static byte ScaleUp(byte x, uint totalBits)
        {
            unchecked
            {
                byte v = (byte)DetOps.Shl32(x, (int)(8u - totalBits));
                uint v32 = v;
                return (byte)(v32 | DetOps.Shr32(v32, (int)totalBits));
            }
        }

        /// <summary>
        /// Shared p-bit lattice quantizer (basisu_transcoder.cpp):
        /// <c>(uint8_t)clampi((int)((x * scalep - p) * (1.0f / 2.0f) + .5f) * 2 + p, p, iscalep - 1 + p)</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static byte QuantPbitF(float x, float scalep, int p, int iscalep)
        {
            unchecked
            {
                int k = DetOps.F32ToI32Sat((float)((float)(((float)((float)(x * scalep) - (float)p)) * 0.5f) + 0.5f));
                return (byte)ClampI(k * 2 + p, p, iscalep - 1 + p);
            }
        }

        /// <summary>
        /// Finds the best unique p-bit per endpoint for <paramref name="xl"/> / <paramref name="xh"/> in [0, 1].
        /// Writes all 4 components of <paramref name="bestMinColor"/> / <paramref name="bestMaxColor"/>
        /// (the error only counts <paramref name="totalComps"/>).
        /// C++: <c>bc7f::determine_unique_pbits</c> (basisu_transcoder.cpp) | Rust: <c>bc7f::pack::determine_unique_pbits</c>
        /// </summary>
        public static void DetermineUniquePbits(
            uint totalComps,
            uint compBits,
            ReadOnlySpan<float> xl,
            ReadOnlySpan<float> xh,
            out ColorRgba bestMinColor,
            out ColorRgba bestMaxColor,
            Span<uint> bestPbits)
        {
            Debug.Assert(totalComps <= 4u);
            Debug.Assert(compBits >= 1u && compBits <= 7u);
            int nComps = totalComps < 4u ? (int)totalComps : 4;
            for (int c = 0; c < nComps; c++)
            {
                Debug.Assert(xl[c] >= 0.0f && xl[c] <= 1.0f && xh[c] >= 0.0f && xh[c] <= 1.0f);
            }

            unchecked
            {
                uint totalBits = compBits + 1u;
                int iscalep = (int)DetOps.Shl32(1u, (int)totalBits) - 1;
                float scalep = (float)iscalep;

                float bestErr0 = 1e+9f;
                float bestErr1 = 1e+9f;

                Span<byte> minOut = stackalloc byte[4];
                Span<byte> maxOut = stackalloc byte[4];
                Span<byte> xMinColor = stackalloc byte[4];
                Span<byte> xMaxColor = stackalloc byte[4];
                Span<byte> scaledLow = stackalloc byte[4];
                Span<byte> scaledHigh = stackalloc byte[4];

                for (int p = 0; p < 2; p++)
                {
                    for (int c = 0; c < 4; c++)
                    {
                        xMinColor[c] = QuantPbitF(xl[c], scalep, p, iscalep);
                        xMaxColor[c] = QuantPbitF(xh[c], scalep, p, iscalep);
                    }

                    for (int i = 0; i < 4; i++)
                    {
                        scaledLow[i] = ScaleUp(xMinColor[i], totalBits);
                        scaledHigh[i] = ScaleUp(xMaxColor[i], totalBits);
                    }

                    float err0 = 0.0f;
                    float err1 = 0.0f;
                    for (int i = 0; i < nComps; i++)
                    {
                        float d0 = (float)((float)scaledLow[i] - (float)(xl[i] * 255.0f));
                        float d1 = (float)((float)scaledHigh[i] - (float)(xh[i] * 255.0f));
                        err0 = (float)(err0 + (float)(d0 * d0));
                        err1 = (float)(err1 + (float)(d1 * d1));
                    }

                    if (err0 < bestErr0)
                    {
                        bestErr0 = err0;
                        bestPbits[0] = (uint)p;
                        for (int j = 0; j < 4; j++)
                            minOut[j] = (byte)(xMinColor[j] >> 1);
                    }

                    if (err1 < bestErr1)
                    {
                        bestErr1 = err1;
                        bestPbits[1] = (uint)p;
                        for (int j = 0; j < 4; j++)
                            maxOut[j] = (byte)(xMaxColor[j] >> 1);
                    }
                }

                bestMinColor = new ColorRgba(minOut[0], minOut[1], minOut[2], minOut[3]);
                bestMaxColor = new ColorRgba(maxOut[0], maxOut[1], maxOut[2], maxOut[3]);
            }
        }

        /// <summary>
        /// Finds the best shared p-bit for <paramref name="xl"/> / <paramref name="xh"/> in [0, 1].
        /// Writes all 4 components of <paramref name="bestMinColor"/> / <paramref name="bestMaxColor"/>
        /// and sets both <paramref name="bestPbits"/> entries equal.
        /// C++: <c>bc7f::determine_shared_pbits</c> (basisu_transcoder.cpp) | Rust: <c>bc7f::pack::determine_shared_pbits</c>
        /// </summary>
        public static void DetermineSharedPbits(
            uint totalComps,
            uint compBits,
            ReadOnlySpan<float> xl,
            ReadOnlySpan<float> xh,
            out ColorRgba bestMinColor,
            out ColorRgba bestMaxColor,
            Span<uint> bestPbits)
        {
            Debug.Assert(totalComps <= 4u);
            int nComps = totalComps < 4u ? (int)totalComps : 4;
            for (int c = 0; c < nComps; c++)
            {
                Debug.Assert(xl[c] >= 0.0f && xl[c] <= 1.0f && xh[c] >= 0.0f && xh[c] <= 1.0f);
            }

            unchecked
            {
                uint totalBits = compBits + 1u;
                Debug.Assert(totalBits >= 4u && totalBits <= 8u);

                int iscalep = (int)DetOps.Shl32(1u, (int)totalBits) - 1;
                float scalep = (float)iscalep;

                float bestErr = 1e+9f;

                Span<byte> minOut = stackalloc byte[4];
                Span<byte> maxOut = stackalloc byte[4];
                Span<byte> xMinColor = stackalloc byte[4];
                Span<byte> xMaxColor = stackalloc byte[4];
                Span<byte> scaledLow = stackalloc byte[4];
                Span<byte> scaledHigh = stackalloc byte[4];

                for (int p = 0; p < 2; p++)
                {
                    for (int c = 0; c < 4; c++)
                    {
                        xMinColor[c] = QuantPbitF(xl[c], scalep, p, iscalep);
                        xMaxColor[c] = QuantPbitF(xh[c], scalep, p, iscalep);
                    }

                    for (int i = 0; i < 4; i++)
                    {
                        scaledLow[i] = ScaleUp(xMinColor[i], totalBits);
                        scaledHigh[i] = ScaleUp(xMaxColor[i], totalBits);
                    }

                    float err = 0.0f;
                    for (int i = 0; i < nComps; i++)
                    {
                        // C++: err += squaref(sL * (1/255) - xl) + squaref(sH * (1/255) - xh); sum formed first.
                        float d0 = (float)((float)((float)scaledLow[i] * (1.0f / 255.0f)) - xl[i]);
                        float d1 = (float)((float)((float)scaledHigh[i] * (1.0f / 255.0f)) - xh[i]);
                        err = (float)(err + (float)((float)(d0 * d0) + (float)(d1 * d1)));
                    }

                    if (err < bestErr)
                    {
                        bestErr = err;
                        bestPbits[0] = (uint)p;
                        bestPbits[1] = (uint)p;
                        for (int j = 0; j < 4; j++)
                        {
                            minOut[j] = (byte)(xMinColor[j] >> 1);
                            maxOut[j] = (byte)(xMaxColor[j] >> 1);
                        }
                    }
                }

                bestMinColor = new ColorRgba(minOut[0], minOut[1], minOut[2], minOut[3]);
                bestMaxColor = new ColorRgba(maxOut[0], maxOut[1], maxOut[2], maxOut[3]);
            }
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static void PutBytes(ref Bc7Block block, int at, ulong v, int n)
        {
            unchecked
            {
                for (int j = 0; j < n; j++)
                    block[at + j] = (byte)(v >> (8 * j));
            }
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static void Swap(ref uint a, ref uint b)
        {
            uint t = a;
            a = b;
            b = t;
        }

        /// <summary>
        /// Mode 0 physical block packer (3 subsets, 4-bit part id, 4-bit RGB endpoints, 6 unique p-bits, 3-bit weights).
        /// Swaps endpoints/p-bits in place when a subset's anchor weight has its MSB set.
        /// C++: <c>bc7f::encode_mode0_rgb_block</c> (basisu_transcoder.cpp) | Rust: <c>bc7f::pack::encode_mode0_rgb_block</c>
        /// </summary>
        public static void EncodeMode0RgbBlock(
            out Bc7Block block,
            uint partId,
            Span<uint> lr,
            Span<uint> lg,
            Span<uint> lb,
            Span<uint> hr,
            Span<uint> hg,
            Span<uint> hb,
            Span<uint> p,
            ReadOnlySpan<byte> weights)
        {
            Debug.Assert(partId < 16u);
            Debug.Assert((lr[0] | lr[1] | lr[2] | lg[0] | lg[1] | lg[2] | lb[0] | lb[1] | lb[2]) <= 15u);
            Debug.Assert((hr[0] | hr[1] | hr[2] | hg[0] | hg[1] | hg[2] | hb[0] | hb[1] | hb[2]) <= 15u);
            Debug.Assert((p[0] | p[1] | p[2] | p[3] | p[4] | p[5]) <= 1u);

            unchecked
            {
                int part = (int)(partId & 63u);
                int partBase = part * 16;
                int anchorIndex0 = Bc7Tables.G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_1[part];
                int anchorIndex1 = Bc7Tables.G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_2[part];

                Span<uint> weightInv = stackalloc uint[3];
                Span<int> anchors = stackalloc int[3] { 0, anchorIndex0, anchorIndex1 };

                for (int s = 0; s < 3; s++)
                {
                    if ((weights[anchors[s]] & 4) != 0)
                    {
                        Swap(ref lr[s], ref hr[s]);
                        Swap(ref lg[s], ref hg[s]);
                        Swap(ref lb[s], ref hb[s]);
                        Swap(ref p[s * 2], ref p[s * 2 + 1]);
                        weightInv[s] = 7u;
                    }
                }

                ulong low = 1ul
                    | (ulong)(partId << 1)
                    | (ulong)(lr[0] << 5)
                    | (ulong)(hr[0] << 9)
                    | (ulong)(lr[1] << 13)
                    | (ulong)(hr[1] << 17)
                    | (ulong)(lr[2] << 21)
                    | (ulong)(hr[2] << 25)
                    | ((ulong)lg[0] << 29)
                    | ((ulong)hg[0] << 33)
                    | ((ulong)lg[1] << 37)
                    | ((ulong)hg[1] << 41)
                    | ((ulong)lg[2] << 45)
                    | ((ulong)hg[2] << 49)
                    | ((ulong)lb[0] << 53)
                    | ((ulong)hb[0] << 57)
                    | ((ulong)lb[1] << 61);

                ulong high = (ulong)((lb[1] >> 3)
                    | (hb[1] << 1)
                    | (lb[2] << 5)
                    | (hb[2] << 9)
                    | (p[0] << 13)
                    | (p[1] << 14)
                    | (p[2] << 15)
                    | (p[3] << 16)
                    | (p[4] << 17)
                    | (p[5] << 18));

                int ofs = 19;
                for (int i = 0; i < 16; i++)
                {
                    int subsetIndex = Bc7Tables.G_BC7_PARTITION3[partBase + i];
                    ulong w = (ulong)((uint)weights[i] ^ weightInv[subsetIndex]);
                    bool isAnchor = i == 0 || i == anchorIndex0 || i == anchorIndex1;
                    Debug.Assert(w <= 7ul);
                    Debug.Assert(!isAnchor || (w & 4ul) == 0ul);
                    high |= w << ofs;
                    ofs += isAnchor ? 2 : 3;
                }
                Debug.Assert(ofs == 64);

                block = new Bc7Block(low, high);
            }
        }

        /// <summary>
        /// Mode 1 physical block packer (2 subsets, 6-bit RGB endpoints, 2 shared p-bits, 3-bit weights).
        /// Swaps <paramref name="lr"/>/<paramref name="lg"/>/<paramref name="lb"/> with
        /// <paramref name="hr"/>/<paramref name="hg"/>/<paramref name="hb"/> in place when a subset's anchor weight has its MSB set.
        /// C++: <c>bc7f::encode_mode1_rgb_block</c> (basisu_transcoder.cpp) | Rust: <c>bc7f::pack::encode_mode1_rgb_block</c>
        /// </summary>
        public static void EncodeMode1RgbBlock(
            out Bc7Block block,
            uint partId,
            Span<uint> lr,
            Span<uint> lg,
            Span<uint> lb,
            Span<uint> hr,
            Span<uint> hg,
            Span<uint> hb,
            uint p0,
            uint p1,
            ReadOnlySpan<byte> weights)
        {
            Debug.Assert(partId < 64u);
            Debug.Assert((lr[0] | lr[1] | lg[0] | lg[1] | lb[0] | lb[1]) <= 63u);
            Debug.Assert((hr[0] | hr[1] | hg[0] | hg[1] | hb[0] | hb[1]) <= 63u);
            Debug.Assert((p0 | p1) <= 1u);

            unchecked
            {
                int part = (int)(partId & 63u);
                int partBase = part * 16;
                int anchorIndex = Bc7Tables.G_BC7_TABLE_ANCHOR_INDEX_SECOND_SUBSET[part];

                Span<uint> weightInv = stackalloc uint[2];
                Span<int> anchors = stackalloc int[2] { 0, anchorIndex };

                for (int s = 0; s < 2; s++)
                {
                    if ((weights[anchors[s]] & 4) != 0)
                    {
                        Swap(ref lr[s], ref hr[s]);
                        Swap(ref lg[s], ref hg[s]);
                        Swap(ref lb[s], ref hb[s]);
                        weightInv[s] = 7u;
                    }
                }

                block = default;
                block[0] = (byte)(0b10u | (partId << 2));

                ulong x = (ulong)(lr[0] | (hr[0] << 6));
                x |= (ulong)((lr[1] << 12) | (hr[1] << 18));
                x |= (ulong)(lg[0] << 24) | ((ulong)hg[0] << 30);
                x |= ((ulong)lg[1] << 36) | ((ulong)hg[1] << 42);
                x |= ((ulong)lb[0] << 48) | ((ulong)hb[0] << 54);
                x |= (ulong)lb[1] << 60;

                // 11 * 6 = 66 bits total, write the first 64
                PutBytes(ref block, 1, x, 8);

                block[9] = (byte)((lb[1] >> 4) | (hb[1] << 2));

                ulong y = (ulong)(p0 | (p1 << 1));
                int ofs = 2;
                for (int i = 0; i < 16; i++)
                {
                    int subsetIndex = Bc7Tables.G_BC7_PARTITION2[partBase + i];
                    ulong w = (ulong)((uint)weights[i] ^ weightInv[subsetIndex]);
                    bool isAnchor = i == 0 || i == anchorIndex;
                    Debug.Assert(w <= 7ul);
                    Debug.Assert(!isAnchor || (w & 4ul) == 0ul);
                    y |= w << ofs;
                    ofs += isAnchor ? 2 : 3;
                }
                Debug.Assert(ofs == 48);

                PutBytes(ref block, 10, y, 6);
            }
        }

        /// <summary>
        /// Mode 2 physical block packer (3 subsets, 6-bit part id, 5-bit RGB endpoints, no p-bits, 2-bit weights).
        /// Swaps <paramref name="lr"/>/<paramref name="lg"/>/<paramref name="lb"/> with
        /// <paramref name="hr"/>/<paramref name="hg"/>/<paramref name="hb"/> in place when a subset's anchor weight has its MSB set.
        /// C++: <c>bc7f::encode_mode2_rgb_block</c> (basisu_transcoder.cpp) | Rust: <c>bc7f::pack::encode_mode2_rgb_block</c>
        /// </summary>
        public static void EncodeMode2RgbBlock(
            out Bc7Block block,
            uint partId,
            Span<uint> lr,
            Span<uint> lg,
            Span<uint> lb,
            Span<uint> hr,
            Span<uint> hg,
            Span<uint> hb,
            ReadOnlySpan<byte> weights)
        {
            Debug.Assert(partId < 64u);
            Debug.Assert((lr[0] | lr[1] | lr[2] | lg[0] | lg[1] | lg[2] | lb[0] | lb[1] | lb[2]) <= 31u);
            Debug.Assert((hr[0] | hr[1] | hr[2] | hg[0] | hg[1] | hg[2] | hb[0] | hb[1] | hb[2]) <= 31u);

            unchecked
            {
                int part = (int)(partId & 63u);
                int partBase = part * 16;
                int anchorIndex0 = Bc7Tables.G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_1[part];
                int anchorIndex1 = Bc7Tables.G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_2[part];

                Span<uint> weightInv = stackalloc uint[3];
                Span<int> anchors = stackalloc int[3] { 0, anchorIndex0, anchorIndex1 };

                for (int s = 0; s < 3; s++)
                {
                    if ((weights[anchors[s]] & 2) != 0)
                    {
                        Swap(ref lr[s], ref hr[s]);
                        Swap(ref lg[s], ref hg[s]);
                        Swap(ref lb[s], ref hb[s]);
                        weightInv[s] = 3u;
                    }
                }

                ulong v = (ulong)(0b100u | (partId << 3));
                v |= (ulong)((lr[0] << 9) | (hr[0] << 14));
                v |= (ulong)((lr[1] << 19) | (hr[1] << 24));
                v |= ((ulong)lr[2] << 29) | ((ulong)hr[2] << 34);
                v |= ((ulong)lg[0] << 39) | ((ulong)hg[0] << 44);
                v |= ((ulong)lg[1] << 49) | ((ulong)hg[1] << 54);
                v |= (ulong)lg[2] << 59;

                ulong v1 = (ulong)hg[2];
                v1 |= (ulong)((lb[0] << 5) | (hb[0] << 10));
                v1 |= (ulong)((lb[1] << 15) | (hb[1] << 20));
                v1 |= (ulong)(lb[2] << 25) | ((ulong)hb[2] << 30);

                uint hiLo = (uint)v1;
                v1 >>= 32;

                // 3 bits left over
                int ofs = 3;
                for (int i = 0; i < 16; i++)
                {
                    int subsetIndex = Bc7Tables.G_BC7_PARTITION3[partBase + i];
                    ulong w = (ulong)((uint)weights[i] ^ weightInv[subsetIndex]);
                    bool isAnchor = i == 0 || i == anchorIndex0 || i == anchorIndex1;
                    Debug.Assert(w <= 3ul);
                    Debug.Assert(!isAnchor || (w & 2ul) == 0ul);
                    v1 |= w << ofs;
                    ofs += isAnchor ? 1 : 2;
                }
                Debug.Assert(ofs == 32);

                block = new Bc7Block(v, (ulong)hiLo | (v1 << 32));
            }
        }

        /// <summary>
        /// Mode 3 physical block packer (2 subsets, 7-bit RGB endpoints, 4 unique p-bits, 2-bit weights).
        /// Swaps endpoints (<paramref name="lr"/>/<paramref name="lg"/>/<paramref name="lb"/> with
        /// <paramref name="hr"/>/<paramref name="hg"/>/<paramref name="hb"/>) and <paramref name="p"/> in place
        /// when a subset's anchor weight has its MSB set.
        /// C++: <c>bc7f::encode_mode3_rgb_block</c> (basisu_transcoder.cpp) | Rust: <c>bc7f::pack::encode_mode3_rgb_block</c>
        /// </summary>
        public static void EncodeMode3RgbBlock(
            out Bc7Block block,
            uint partId,
            Span<uint> lr,
            Span<uint> lg,
            Span<uint> lb,
            Span<uint> hr,
            Span<uint> hg,
            Span<uint> hb,
            Span<uint> p,
            ReadOnlySpan<byte> weights)
        {
            Debug.Assert(partId < 64u);
            Debug.Assert((lr[0] | lr[1] | lg[0] | lg[1] | lb[0] | lb[1]) <= 127u);
            Debug.Assert((hr[0] | hr[1] | hg[0] | hg[1] | hb[0] | hb[1]) <= 127u);
            Debug.Assert((p[0] | p[1] | p[2] | p[3]) <= 1u);

            unchecked
            {
                int part = (int)(partId & 63u);
                int partBase = part * 16;
                int anchorIndex = Bc7Tables.G_BC7_TABLE_ANCHOR_INDEX_SECOND_SUBSET[part];

                Span<uint> weightInv = stackalloc uint[2];
                Span<int> anchors = stackalloc int[2] { 0, anchorIndex };

                for (int s = 0; s < 2; s++)
                {
                    if ((weights[anchors[s]] & 2) != 0)
                    {
                        Swap(ref lr[s], ref hr[s]);
                        Swap(ref lg[s], ref hg[s]);
                        Swap(ref lb[s], ref hb[s]);
                        Swap(ref p[s * 2], ref p[s * 2 + 1]);
                        weightInv[s] = 3u;
                    }
                }

                ulong x = (ulong)(0b1000u | (partId << 4) | (lr[0] << 10) | (hr[0] << 17) | (lr[1] << 24))
                    | ((ulong)hr[1] << 31)
                    | ((ulong)lg[0] << 38)
                    | ((ulong)hg[0] << 45)
                    | ((ulong)lg[1] << 52)
                    | ((ulong)hg[1] << 59);

                // 2 bits of hg[1] remaining to pack
                ulong y = (ulong)((hg[1] >> 5) | (lb[0] << 2) | (hb[0] << 9) | (lb[1] << 16) | (hb[1] << 23))
                    | ((ulong)p[0] << 30)
                    | ((ulong)p[1] << 31)
                    | ((ulong)p[2] << 32)
                    | ((ulong)p[3] << 33);

                // now 34 total bits
                int ofs = 34;
                for (int i = 0; i < 16; i++)
                {
                    int subsetIndex = Bc7Tables.G_BC7_PARTITION2[partBase + i];
                    ulong w = (ulong)((uint)weights[i] ^ weightInv[subsetIndex]);
                    bool isAnchor = i == 0 || i == anchorIndex;
                    Debug.Assert(w <= 3ul);
                    Debug.Assert(!isAnchor || (w & 2ul) == 0ul);
                    y |= w << ofs;
                    ofs += isAnchor ? 1 : 2;
                }
                Debug.Assert(ofs == 64);

                block = new Bc7Block(x, y);
            }
        }

        /// <summary>
        /// Mode 4 physical block packer (5-bit RGB / 6-bit A endpoints, a 2-bit and a 3-bit weight plane).
        /// <paramref name="weights0"/> = RGB weights, <paramref name="weights1"/> = alpha weights;
        /// <paramref name="indexFlag"/> = 1 means RGB uses the 3-bit indices; <paramref name="rotIndex"/> 0 = no rotation.
        /// C++: <c>bc7f::encode_mode4_rgba_block</c> (basisu_transcoder.cpp) | Rust: <c>bc7f::pack::encode_mode4_rgba_block</c>
        /// </summary>
        public static void EncodeMode4RgbaBlock(
            out Bc7Block block,
            uint lr,
            uint lg,
            uint lb,
            uint la,
            uint hr,
            uint hg,
            uint hb,
            uint ha,
            ReadOnlySpan<byte> weights0,
            ReadOnlySpan<byte> weights1,
            uint rotIndex,
            uint indexFlag)
        {
            Debug.Assert((lr | lg | lb | hr | hg | hb) <= 31u);
            Debug.Assert((la | ha) <= 63u);
            Debug.Assert(rotIndex <= 3u);
            Debug.Assert(indexFlag <= 1u);

            unchecked
            {
                uint weightInv0 = 0u; // 3-bit plane
                uint weightInv1 = 0u; // 2-bit plane

                ReadOnlySpan<byte> p2BitWeights = indexFlag != 0u ? weights1 : weights0;
                ReadOnlySpan<byte> p3BitWeights = indexFlag != 0u ? weights0 : weights1;

                // 3-bits
                if ((p3BitWeights[0] & 4) != 0)
                {
                    weightInv0 = 7u;
                    if (indexFlag != 0u)
                    {
                        Swap(ref lr, ref hr);
                        Swap(ref lg, ref hg);
                        Swap(ref lb, ref hb);
                    }
                    else
                    {
                        Swap(ref la, ref ha);
                    }
                }

                // 2-bits
                if ((p2BitWeights[0] & 2) != 0)
                {
                    weightInv1 = 3u;
                    if (indexFlag != 0u)
                    {
                        Swap(ref la, ref ha);
                    }
                    else
                    {
                        Swap(ref lr, ref hr);
                        Swap(ref lg, ref hg);
                        Swap(ref lb, ref hb);
                    }
                }

                block = default;
                block[0] = (byte)(0b10000u | (rotIndex << 5) | (indexFlag << 7));

                // 6 * 5 + 6 * 2 = 42 bits
                ulong x = (ulong)(lr | (hr << 5));
                x |= (ulong)((lg << 10) | (hg << 15));
                x |= (ulong)((lb << 20) | (hb << 25));
                x |= ((ulong)la << 30) | ((ulong)ha << 36);

                PutBytes(ref block, 1, x, 5);

                // 2 leftover bits
                x >>= 40;
                int ofs0 = 2;

                // the 2-bit indices
                for (int i = 0; i < 16; i++)
                {
                    Debug.Assert(p2BitWeights[i] <= 3);
                    ulong w = (ulong)((uint)p2BitWeights[i] ^ weightInv1);
                    Debug.Assert(i != 0 || (w & 2ul) == 0ul);
                    x |= w << ofs0;
                    ofs0 += i == 0 ? 1 : 2;
                }

                // x = 31 + 2 = 33 bits
                PutBytes(ref block, 6, x, 4);

                x >>= 32;

                // x = 1 bit
                int ofs1 = 1;

                // the 3-bit indices
                for (int i = 0; i < 16; i++)
                {
                    Debug.Assert(p3BitWeights[i] <= 7);
                    ulong w = (ulong)((uint)p3BitWeights[i] ^ weightInv0);
                    Debug.Assert(i != 0 || (w & 4ul) == 0ul);
                    x |= w << ofs1;
                    ofs1 += i == 0 ? 2 : 3;
                }
                Debug.Assert(ofs1 == 48);

                // x = 48 bits
                PutBytes(ref block, 10, x, 6);
            }
        }

        /// <summary>
        /// Encodes a mode 5 block that decodes losslessly to the solid RGBA color <paramref name="c"/>.
        /// C++: <c>bc7f::pack_mode5_solid</c> (basisu_transcoder.cpp) | Rust: <c>bc7f::pack::pack_mode5_solid</c>
        /// </summary>
        public static void PackMode5Solid(out Bc7Block block, ColorRgba c)
        {
            unchecked
            {
                EndpointErr[] t = Bc7Tables.OptimalEndpoints._mode5;
                uint lr = t[c.R].Lo;
                uint hr = t[c.R].Hi;
                uint lg = t[c.G].Lo;
                uint hg = t[c.G].Hi;
                uint lb = t[c.B].Lo;
                uint hb = t[c.B].Hi;

                // 8-bit alpha endpoints, nothing fancy needed
                uint a = c.A;

                // 58 total bits
                ulong x = (ulong)(lr | (hr << 7));
                x |= (ulong)((lg << 14) | (hg << 21));
                x |= ((ulong)lb << 28) | ((ulong)hb << 35);
                x |= ((ulong)a << 42) | ((ulong)a << 50);

                // Byte 0 = 0b0010_0000, bytes 1..7 = low 56 bits of x
                ulong lo = 0x20ul | (x << 8);

                ulong rem = x >> 56;
                Debug.Assert(rem <= 3ul);

                // C++ `#elif 1` branch: fixed tail [0xac, 0xaa, 0xaa, 0xaa, 0, 0, 0, 0] with byte 8 |= rem
                ulong hi = 0x00000000AAAAAAACul | rem;

                block = new Bc7Block(lo, hi);
            }
        }

        /// <summary>
        /// Encodes a mode 5 block that decodes losslessly to the solid RGBA color <paramref name="c"/>,
        /// writing directly into <paramref name="blockBytes"/> (must have length &gt;= 16).
        /// C++: <c>bc7f::pack_mode5_solid</c> (basisu_transcoder.cpp) | Rust: <c>bc7f::pack::pack_mode5_solid</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void PackMode5Solid(Span<byte> blockBytes, ColorRgba c)
        {
            if (blockBytes.Length < 16)
                throw new ArgumentException("blockBytes must have length >= 16.", nameof(blockBytes));
            PackMode5Solid(out Bc7Block block, c);
            block.CopyTo(blockBytes);
        }

        /// <summary>
        /// Mode 5 physical block packer (7-bit RGB / 8-bit A endpoints, two 2-bit weight planes).
        /// C++: <c>bc7f::encode_mode5_rgba_block</c> (basisu_transcoder.cpp) | Rust: <c>bc7f::pack::encode_mode5_rgba_block</c>
        /// </summary>
        public static void EncodeMode5RgbaBlock(
            out Bc7Block block,
            uint lr,
            uint lg,
            uint lb,
            uint la,
            uint hr,
            uint hg,
            uint hb,
            uint ha,
            ReadOnlySpan<byte> colorWeights,
            ReadOnlySpan<byte> alphaWeights,
            uint rotIndex = 0u)
        {
            Debug.Assert((lr | lg | lb | hr | hg | hb) <= 127u);
            Debug.Assert((la | ha) <= 255u);
            Debug.Assert(rotIndex <= 3u);

            unchecked
            {
                uint colorInv = 0u;
                uint alphaInv = 0u;

                if ((colorWeights[0] & 2) != 0)
                {
                    Swap(ref lr, ref hr);
                    Swap(ref lg, ref hg);
                    Swap(ref lb, ref hb);
                    colorInv = 3u;
                }

                if ((alphaWeights[0] & 2) != 0)
                {
                    Swap(ref la, ref ha);
                    alphaInv = 3u;
                }

                ulong low = (1ul << 5)
                    | (ulong)(rotIndex << 6)
                    | (ulong)(lr << 8)
                    | (ulong)(hr << 15)
                    | (ulong)(lg << 22)
                    | ((ulong)hg << 29)
                    | ((ulong)lb << 36)
                    | ((ulong)hb << 43)
                    | ((ulong)la << 50)
                    | ((ulong)ha << 58);

                ulong high = (ulong)((ha >> 6) & 3u);

                int ofs = 2;
                for (int i = 0; i < 16; i++)
                {
                    ulong w = (ulong)((uint)colorWeights[i] ^ colorInv);
                    Debug.Assert(w <= 3ul);
                    Debug.Assert(i != 0 || (w & 2ul) == 0ul);
                    high |= w << ofs;
                    ofs += i == 0 ? 1 : 2;
                }
                Debug.Assert(ofs == 33);

                for (int i = 0; i < 16; i++)
                {
                    ulong w = (ulong)((uint)alphaWeights[i] ^ alphaInv);
                    Debug.Assert(w <= 3ul);
                    Debug.Assert(i != 0 || (w & 2ul) == 0ul);
                    high |= w << ofs;
                    ofs += i == 0 ? 1 : 2;
                }
                Debug.Assert(ofs == 64);

                block = new Bc7Block(low, high);
            }
        }

        /// <summary>
        /// Mode 6 physical block packer (7-bit RGBA endpoints, 2 unique p-bits, 4-bit weights).
        /// C++: <c>bc7f::encode_mode6_rgba_block</c> (basisu_transcoder.cpp) | Rust: <c>bc7f::pack::encode_mode6_rgba_block</c>
        /// </summary>
        public static void EncodeMode6RgbaBlock(
            out Bc7Block block,
            uint lr,
            uint lg,
            uint lb,
            uint la,
            uint p0,
            uint hr,
            uint hg,
            uint hb,
            uint ha,
            uint p1,
            ReadOnlySpan<byte> weights)
        {
            Debug.Assert((lr | lg | lb | la | hr | hg | hb | ha) <= 127u);
            Debug.Assert((p0 | p1) <= 1u);

            unchecked
            {
                uint weightInv = 0u;
                if ((weights[0] & 8) != 0)
                {
                    Swap(ref lr, ref hr);
                    Swap(ref lg, ref hg);
                    Swap(ref lb, ref hb);
                    Swap(ref la, ref ha);
                    Swap(ref p0, ref p1);
                    weightInv = 15u;
                }

                // 9 * 7 = 63 bits + p0 at bit 63
                ulong x = (ulong)(0b100_0000u | (lr << 7) | (hr << 14));
                x |= (ulong)(lg << 21) | ((ulong)hg << 28);
                x |= ((ulong)lb << 35) | ((ulong)hb << 42);
                x |= ((ulong)la << 49) | ((ulong)ha << 56);
                ulong low = (x & 0x00FFFFFFFFFFFFFFul) | (((x >> 56) | (ulong)(p0 << 7)) << 56);

                ulong y = (ulong)p1;
                int ofs = 1;
                for (int i = 0; i < 16; i++)
                {
                    ulong w = (ulong)((uint)weights[i] ^ weightInv);
                    Debug.Assert(w <= 15ul);
                    Debug.Assert(i != 0 || (w & 8ul) == 0ul);
                    y |= w << ofs;
                    ofs += i > 0 ? 4 : 3;
                }
                Debug.Assert(ofs == 64);

                block = new Bc7Block(low, y);
            }
        }

        /// <summary>
        /// Mode 7 physical block packer (2 subsets, 5-bit RGBA endpoints, 4 unique p-bits, 2-bit weights).
        /// Swaps endpoints (<paramref name="lr"/>/<paramref name="lg"/>/<paramref name="lb"/>/<paramref name="la"/> with
        /// <paramref name="hr"/>/<paramref name="hg"/>/<paramref name="hb"/>/<paramref name="ha"/>) and <paramref name="p"/>
        /// in place when a subset's anchor weight has its MSB set.
        /// C++: <c>bc7f::encode_mode7_rgba_block</c> (basisu_transcoder.cpp) | Rust: <c>bc7f::pack::encode_mode7_rgba_block</c>
        /// </summary>
        public static void EncodeMode7RgbaBlock(
            out Bc7Block block,
            uint partId,
            Span<uint> lr,
            Span<uint> lg,
            Span<uint> lb,
            Span<uint> la,
            Span<uint> hr,
            Span<uint> hg,
            Span<uint> hb,
            Span<uint> ha,
            Span<uint> p,
            ReadOnlySpan<byte> weights)
        {
            Debug.Assert(partId < 64u);
            Debug.Assert((lr[0] | lr[1] | lg[0] | lg[1] | lb[0] | lb[1] | la[0] | la[1]) <= 31u);
            Debug.Assert((hr[0] | hr[1] | hg[0] | hg[1] | hb[0] | hb[1] | ha[0] | ha[1]) <= 31u);
            Debug.Assert((p[0] | p[1] | p[2] | p[3]) <= 1u);

            unchecked
            {
                int part = (int)(partId & 63u);
                int partBase = part * 16;
                int anchorIndex = Bc7Tables.G_BC7_TABLE_ANCHOR_INDEX_SECOND_SUBSET[part];

                Span<uint> weightInv = stackalloc uint[2];
                Span<int> anchors = stackalloc int[2] { 0, anchorIndex };

                for (int s = 0; s < 2; s++)
                {
                    if ((weights[anchors[s]] & 2) != 0)
                    {
                        Swap(ref lr[s], ref hr[s]);
                        Swap(ref lg[s], ref hg[s]);
                        Swap(ref lb[s], ref hb[s]);
                        Swap(ref la[s], ref ha[s]);
                        Swap(ref p[s * 2], ref p[s * 2 + 1]);
                        weightInv[s] = 3u;
                    }
                }

                ulong x = 0x80ul
                    | (ulong)(partId << 8)
                    | (ulong)(lr[0] << 14)
                    | (ulong)(hr[0] << 19)
                    | (ulong)(lr[1] << 24)
                    | ((ulong)hr[1] << 29)
                    | ((ulong)lg[0] << 34)
                    | ((ulong)hg[0] << 39)
                    | ((ulong)lg[1] << 44)
                    | ((ulong)hg[1] << 49)
                    | ((ulong)lb[0] << 54)
                    | ((ulong)hb[0] << 59);

                ulong y = (ulong)(lb[1] | (hb[1] << 5) | (la[0] << 10) | (ha[0] << 15) | (la[1] << 20) | (ha[1] << 25))
                    | ((ulong)p[0] << 30)
                    | ((ulong)p[1] << 31)
                    | ((ulong)p[2] << 32)
                    | ((ulong)p[3] << 33);

                int ofs = 34;
                for (int i = 0; i < 16; i++)
                {
                    int subsetIndex = Bc7Tables.G_BC7_PARTITION2[partBase + i];
                    ulong w = (ulong)((uint)weights[i] ^ weightInv[subsetIndex]);
                    bool isAnchor = i == 0 || i == anchorIndex;
                    Debug.Assert(w <= 3ul);
                    Debug.Assert(!isAnchor || (w & 2ul) == 0ul);
                    y |= w << ofs;
                    ofs += isAnchor ? 1 : 2;
                }
                Debug.Assert(ofs == 64);

                block = new Bc7Block(x, y);
            }
        }
    }
}
