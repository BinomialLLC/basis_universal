// Bc7u.cs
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

// C++: transcoder/basisu_transcoder.cpp (bc7u direct physical block -> pixels decoder)
// Rust: rust/bc7f/src/bc7u/mod.rs

using System;
using System.Diagnostics;
using System.Runtime.CompilerServices;
using BasisUniversal.AstcHelpers;

namespace BasisUniversal.Bc7f
{
    /// <summary>
    /// Direct physical BC7 block -&gt; 4x4 RGBA8 pixel decoder and bit-level helpers.
    /// Every function accepts any 16 input bytes without throwing and matches the C++ result bit-for-bit.
    /// C++: <c>bc7u</c> (<c>basisu_transcoder.cpp</c>) | Rust: <c>rust/bc7f/src/bc7u/mod.rs</c>
    /// </summary>
    public static class Bc7u
    {
        // Mode 6 field layout (bits 0..127 little-endian, matching C++ struct bc7_mode_6).
        /// <summary>Mode 6: the 7-bit mode field (bits 0-6); must equal <c>1 &lt;&lt; 6</c>.</summary>
        public const uint M6_MODE_OFS = 0u;
        /// <summary>Mode 6: R0 (bits 7-13).</summary>
        public const uint M6_R0_OFS = 7u;
        /// <summary>Mode 6: R1 (bits 14-20).</summary>
        public const uint M6_R1_OFS = 14u;
        /// <summary>Mode 6: G0 (bits 21-27).</summary>
        public const uint M6_G0_OFS = 21u;
        /// <summary>Mode 6: G1 (bits 28-34).</summary>
        public const uint M6_G1_OFS = 28u;
        /// <summary>Mode 6: B0 (bits 35-41).</summary>
        public const uint M6_B0_OFS = 35u;
        /// <summary>Mode 6: B1 (bits 42-48).</summary>
        public const uint M6_B1_OFS = 42u;
        /// <summary>Mode 6: A0 (bits 49-55).</summary>
        public const uint M6_A0_OFS = 49u;
        /// <summary>Mode 6: A1 (bits 56-62).</summary>
        public const uint M6_A1_OFS = 56u;
        /// <summary>Mode 6: P0, the low endpoint's p-bit (bit 63).</summary>
        public const uint M6_P0_OFS = 63u;
        /// <summary>Mode 6: P1, the high endpoint's p-bit (bit 64).</summary>
        public const uint M6_P1_OFS = 64u;
        /// <summary>Mode 6: endpoint field width (7 bits).</summary>
        public const uint M6_ENDPOINT_BITS = 7u;

        internal static readonly uint[] s_m6IndexOfs =
        {
            65u, 68u, 72u, 76u, 80u, 84u, 88u, 92u, 96u, 100u, 104u, 108u, 112u, 116u, 120u, 124u
        };

        /// <summary>Mode 6: weight index bit offset of texel <c>i</c> (raster order <c>i = x + 4 * y</c>).</summary>
        public static ReadOnlySpan<uint> M6_INDEX_OFS => s_m6IndexOfs;

        internal static readonly uint[] s_m6IndexBits =
        {
            3u, 4u, 4u, 4u, 4u, 4u, 4u, 4u, 4u, 4u, 4u, 4u, 4u, 4u, 4u, 4u
        };

        /// <summary>Mode 6: weight index width of texel <c>i</c> (3 for anchor texel 0, else 4).</summary>
        public static ReadOnlySpan<uint> M6_INDEX_BITS => s_m6IndexBits;

        /// <summary>
        /// Extracts the <paramref name="bits"/>-wide field at bit <paramref name="ofs"/>
        /// (<c>ofs + bits &lt;= 128</c>, <c>bits &lt;= 32</c>) of the 128-bit little-endian <paramref name="block"/>.
        /// Rust: <c>bc7u::m6_field</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint M6Field(in Bc7Block block, uint ofs, uint bits)
        {
            if (bits == 0u || ofs >= 128u)
                return 0u;
            if (bits > 32u)
                bits = 32u;
            unchecked
            {
                uint mask = bits == 32u ? 0xFFFFFFFFu : ((1u << (int)bits) - 1u);
                if (ofs < 64u)
                {
                    ulong loPart = block.Lo >> (int)ofs;
                    if (ofs + bits <= 64u)
                        return (uint)loPart & mask;
                    ulong hiPart = block.Hi << (int)(64u - ofs);
                    return (uint)(loPart | hiPart) & mask;
                }
                return (uint)(block.Hi >> (int)(ofs - 64u)) & mask;
            }
        }

        /// <summary>
        /// <paramref name="valBits"/>-bit endpoint + p-bit -&gt; 8 bits.
        /// C++: <c>bc7u::bc7_dequant(val, pbit, val_bits)</c> (basisu_transcoder.cpp) | Rust: <c>bc7u::bc7_dequant_pbit</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint Bc7DequantPbit(uint val, uint pbit, uint valBits)
        {
            Debug.Assert(val < DetOps.Shl32(1u, unchecked((int)valBits)));
            Debug.Assert(pbit < 2u);
            Debug.Assert(valBits >= 4u && valBits <= 8u);
            unchecked
            {
                uint totalBits = valBits + 1u;
                uint v = (val << 1) | pbit;
                v = DetOps.Shl32(v, (int)(8u - totalBits));
                v |= DetOps.Shr32(v, (int)totalBits);
                return v;
            }
        }

        /// <summary>
        /// <paramref name="valBits"/>-bit endpoint -&gt; 8 bits (MSB replication).
        /// C++: <c>bc7u::bc7_dequant(val, val_bits)</c> (basisu_transcoder.cpp) | Rust: <c>bc7u::bc7_dequant</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint Bc7Dequant(uint val, uint valBits)
        {
            Debug.Assert(val < DetOps.Shl32(1u, unchecked((int)valBits)));
            Debug.Assert(valBits >= 4u && valBits <= 8u);
            unchecked
            {
                uint v = DetOps.Shl32(val, (int)(8u - valBits));
                v |= DetOps.Shr32(v, (int)valBits);
                return v;
            }
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static uint InterpTab(uint[] tab, uint l, uint h, uint w)
        {
            Debug.Assert(w < (uint)tab.Length);
            unchecked
            {
                uint wt = w < (uint)tab.Length ? tab[w] : 0u;
                return (l * (64u - wt) + h * wt + 32u) >> 6;
            }
        }

        /// <summary>C++: <c>bc7u::bc7_interp2</c> (basisu_transcoder.cpp) | Rust: <c>bc7u::bc7_interp2</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint Bc7Interp2(uint l, uint h, uint w) => InterpTab(Bc7Tables.s_bc7Weights2, l, h, w);

        /// <summary>C++: <c>bc7u::bc7_interp3</c> (basisu_transcoder.cpp) | Rust: <c>bc7u::bc7_interp3</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint Bc7Interp3(uint l, uint h, uint w) => InterpTab(Bc7Tables.s_bc7Weights3, l, h, w);

        /// <summary>C++: <c>bc7u::bc7_interp4</c> (basisu_transcoder.cpp) | Rust: <c>bc7u::bc7_interp4</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint Bc7Interp4(uint l, uint h, uint w) => InterpTab(Bc7Tables.s_bc7Weights4, l, h, w);

        /// <summary>
        /// Interpolates with a 2, 3, or 4-bit weight; any other bit count returns 0.
        /// C++: <c>bc7u::bc7_interp</c> (basisu_transcoder.cpp) | Rust: <c>bc7u::bc7_interp</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint Bc7Interp(uint l, uint h, uint w, uint bits)
        {
            Debug.Assert(l <= 255u && h <= 255u);
            return bits switch
            {
                2u => Bc7Interp2(l, h, w),
                3u => Bc7Interp3(l, h, w),
                4u => Bc7Interp4(l, h, w),
                _ => 0u,
            };
        }

        /// <summary>
        /// Reads <paramref name="codesize"/> (&lt;= 32) bits LSB-first at <paramref name="bitOffset"/>, advancing it.
        /// Bytes past the 16-byte block read as 0.
        /// C++: <c>bc7u::read_bits32</c> (basisu_transcoder.cpp) | Rust: <c>bc7u::read_bits32</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint ReadBits32(in Bc7Block buf, ref uint bitOffset, uint codesize)
        {
            Debug.Assert(codesize <= 32u);
            unchecked
            {
                uint bits = 0u;
                uint totalBits = 0u;
                while (totalBits < codesize)
                {
                    uint byteBitOffset = bitOffset & 7u;
                    uint rem = codesize - totalBits;
                    uint avail = 8u - byteBitOffset;
                    uint bitsToRead = rem < avail ? rem : avail;
                    uint byteIndex = bitOffset >> 3;
                    uint rawByte = byteIndex < 16u ? buf[(int)byteIndex] : 0u;
                    uint byteBits = rawByte >> (int)byteBitOffset;
                    byteBits &= (1u << (int)bitsToRead) - 1u;
                    bits |= DetOps.Shl32(byteBits, (int)totalBits);
                    totalBits += bitsToRead;
                    bitOffset += bitsToRead;
                }
                return bits;
            }
        }

        /// <summary>
        /// Writes <paramref name="codesize"/> (&lt;= 32) bits LSB-first from <paramref name="val"/> at
        /// <paramref name="bitOffset"/>, advancing it. Bytes past the 16-byte block are ignored.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void WriteBits32(ref Bc7Block buf, ref uint bitOffset, uint val, uint codesize)
        {
            Debug.Assert(codesize <= 32u);
            unchecked
            {
                uint totalBits = 0u;
                while (totalBits < codesize)
                {
                    uint byteBitOffset = bitOffset & 7u;
                    uint rem = codesize - totalBits;
                    uint avail = 8u - byteBitOffset;
                    uint bitsToWrite = rem < avail ? rem : avail;
                    uint byteIndex = bitOffset >> 3;
                    uint mask = (1u << (int)bitsToWrite) - 1u;
                    if (byteIndex < 16u)
                    {
                        uint chunk = (DetOps.Shr32(val, (int)totalBits) & mask) << (int)byteBitOffset;
                        uint clearMask = ~(mask << (int)byteBitOffset);
                        buf[(int)byteIndex] = (byte)((buf[(int)byteIndex] & clearMask) | chunk);
                    }
                    totalBits += bitsToWrite;
                    bitOffset += bitsToWrite;
                }
            }
        }

        /// <summary>
        /// Decodes BC7 modes 0 and 2 (3 subsets). Returns false (pixels untouched) if mode bits don't match.
        /// C++: <c>bc7u::unpack_bc7_mode0_2</c> (basisu_transcoder.cpp) | Rust: <c>bc7u::unpack_bc7_mode0_2</c>
        /// </summary>
        public static bool UnpackBc7Mode0_2(uint mode, in Bc7Block block, Span<ColorRgba> pixels)
        {
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16", nameof(pixels));

            const int ENDPOINTS = 6;
            const int COMPS = 3;

            if (mode != 0u && mode != 2u)
            {
                Debug.Assert(false, FormattableString.Invariant($"UnpackBc7Mode0_2: bad mode {mode}"));
                return false;
            }

            unchecked
            {
                uint weightBits = mode == 0u ? 3u : 2u;
                uint endpointBits = mode == 0u ? 4u : 5u;
                int pbitsCount = mode == 0u ? 6 : 0;
                uint weightVals = 1u << (int)weightBits;

                uint bitOffset = 0u;
                if (ReadBits32(in block, ref bitOffset, mode + 1u) != (1u << (int)mode))
                    return false;

                int part = (int)ReadBits32(in block, ref bitOffset, mode == 0u ? 4u : 6u);

                Span<byte> endpoints = stackalloc byte[ENDPOINTS * 4];
                for (int c = 0; c < COMPS; c++)
                {
                    for (int e = 0; e < ENDPOINTS; e++)
                    {
                        endpoints[e * 4 + c] = (byte)ReadBits32(in block, ref bitOffset, endpointBits);
                    }
                }

                Span<uint> pbits = stackalloc uint[6];
                for (int p = 0; p < pbitsCount; p++)
                    pbits[p] = ReadBits32(in block, ref bitOffset, 1u);

                uint anchor1 = Bc7Tables.G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_1[part];
                uint anchor2 = Bc7Tables.G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_2[part];
                Span<uint> weights = stackalloc uint[16];
                for (uint i = 0u; i < 16u; i++)
                {
                    uint nbits = (i == 0u || i == anchor1 || i == anchor2) ? (weightBits - 1u) : weightBits;
                    weights[(int)i] = ReadBits32(in block, ref bitOffset, nbits);
                }

                Debug.Assert(bitOffset == 128u);

                for (int e = 0; e < ENDPOINTS; e++)
                {
                    int eo = e * 4;
                    for (int c = 0; c < 4; c++)
                    {
                        if (c == 3)
                            endpoints[eo + c] = 255;
                        else if (pbitsCount != 0)
                            endpoints[eo + c] = (byte)Bc7DequantPbit(endpoints[eo + c], pbits[e], endpointBits);
                        else
                            endpoints[eo + c] = (byte)Bc7Dequant(endpoints[eo + c], endpointBits);
                    }
                }

                Span<ColorRgba> blockColors = stackalloc ColorRgba[3 * 8];
                for (int s = 0; s < 3; s++)
                {
                    int e0 = (s * 2) * 4;
                    int e1 = (s * 2 + 1) * 4;
                    int bcBase = s * 8;
                    for (uint i = 0u; i < weightVals; i++)
                    {
                        byte r = (byte)Bc7Interp(endpoints[e0 + 0], endpoints[e1 + 0], i, weightBits);
                        byte g = (byte)Bc7Interp(endpoints[e0 + 1], endpoints[e1 + 1], i, weightBits);
                        byte b = (byte)Bc7Interp(endpoints[e0 + 2], endpoints[e1 + 2], i, weightBits);
                        blockColors[bcBase + (int)i] = new ColorRgba(r, g, b, 255);
                    }
                }

                int partBase = part * 16;
                for (int i = 0; i < 16; i++)
                {
                    int s = Bc7Tables.G_BC7_PARTITION3[partBase + i];
                    pixels[i] = blockColors[s * 8 + (int)weights[i]];
                }

                return true;
            }
        }

        /// <summary>
        /// Decodes BC7 modes 1, 3, and 7 (2 subsets). Returns false (pixels untouched) if mode bits don't match.
        /// C++: <c>bc7u::unpack_bc7_mode1_3_7</c> (basisu_transcoder.cpp) | Rust: <c>bc7u::unpack_bc7_mode1_3_7</c>
        /// </summary>
        public static bool UnpackBc7Mode1_3_7(uint mode, in Bc7Block block, Span<ColorRgba> pixels)
        {
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16", nameof(pixels));

            const int ENDPOINTS = 4;

            if (mode != 1u && mode != 3u && mode != 7u)
            {
                Debug.Assert(false, FormattableString.Invariant($"UnpackBc7Mode1_3_7: bad mode {mode}"));
                return false;
            }

            unchecked
            {
                int comps = mode == 7u ? 4 : 3;
                uint weightBits = mode == 1u ? 3u : 2u;
                uint endpointBits = mode == 7u ? 5u : (mode == 1u ? 6u : 7u);
                int pbitsCount = mode == 1u ? 2 : 4;
                bool sharedPbits = mode == 1u;
                uint weightVals = 1u << (int)weightBits;

                uint bitOffset = 0u;
                if (ReadBits32(in block, ref bitOffset, mode + 1u) != (1u << (int)mode))
                    return false;

                int part = (int)ReadBits32(in block, ref bitOffset, 6u);

                Span<byte> endpoints = stackalloc byte[ENDPOINTS * 4];
                for (int c = 0; c < comps; c++)
                {
                    for (int e = 0; e < ENDPOINTS; e++)
                    {
                        endpoints[e * 4 + c] = (byte)ReadBits32(in block, ref bitOffset, endpointBits);
                    }
                }

                Span<uint> pbits = stackalloc uint[4];
                for (int p = 0; p < pbitsCount; p++)
                    pbits[p] = ReadBits32(in block, ref bitOffset, 1u);

                uint anchor = Bc7Tables.G_BC7_TABLE_ANCHOR_INDEX_SECOND_SUBSET[part];
                Span<uint> weights = stackalloc uint[16];
                for (uint i = 0u; i < 16u; i++)
                {
                    uint nbits = (i == 0u || i == anchor) ? (weightBits - 1u) : weightBits;
                    weights[(int)i] = ReadBits32(in block, ref bitOffset, nbits);
                }

                Debug.Assert(bitOffset == 128u);

                int alphaC = mode == 7u ? 4 : 3;
                for (int e = 0; e < ENDPOINTS; e++)
                {
                    int eo = e * 4;
                    uint pb = pbits[sharedPbits ? (e >> 1) : e];
                    for (int c = 0; c < 4; c++)
                    {
                        endpoints[eo + c] = c == alphaC
                            ? (byte)255
                            : (byte)Bc7DequantPbit(endpoints[eo + c], pb, endpointBits);
                    }
                }

                Span<ColorRgba> blockColors = stackalloc ColorRgba[2 * 8];
                for (int s = 0; s < 2; s++)
                {
                    int e0 = (s * 2) * 4;
                    int e1 = (s * 2 + 1) * 4;
                    int bcBase = s * 8;
                    for (uint i = 0u; i < weightVals; i++)
                    {
                        byte r = (byte)Bc7Interp(endpoints[e0 + 0], endpoints[e1 + 0], i, weightBits);
                        byte g = (byte)Bc7Interp(endpoints[e0 + 1], endpoints[e1 + 1], i, weightBits);
                        byte b = (byte)Bc7Interp(endpoints[e0 + 2], endpoints[e1 + 2], i, weightBits);
                        byte a = comps == 4
                            ? (byte)Bc7Interp(endpoints[e0 + 3], endpoints[e1 + 3], i, weightBits)
                            : (byte)255;
                        blockColors[bcBase + (int)i] = new ColorRgba(r, g, b, a);
                    }
                }

                int partBase = part * 16;
                for (int i = 0; i < 16; i++)
                {
                    int s = Bc7Tables.G_BC7_PARTITION2[partBase + i];
                    pixels[i] = blockColors[s * 8 + (int)weights[i]];
                }

                return true;
            }
        }

        /// <summary>
        /// Decodes BC7 modes 4 and 5 (dual plane, component rotation). Returns false (pixels untouched) if mode bits don't match.
        /// C++: <c>bc7u::unpack_bc7_mode4_5</c> (basisu_transcoder.cpp) | Rust: <c>bc7u::unpack_bc7_mode4_5</c>
        /// </summary>
        public static bool UnpackBc7Mode4_5(uint mode, in Bc7Block block, Span<ColorRgba> pixels)
        {
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16", nameof(pixels));

            const int ENDPOINTS = 2;
            const int COMPS = 4;
            const uint WEIGHT_BITS = 2u;

            if (mode != 4u && mode != 5u)
            {
                Debug.Assert(false, FormattableString.Invariant($"UnpackBc7Mode4_5: bad mode {mode}"));
                return false;
            }

            unchecked
            {
                uint aWeightBits = mode == 4u ? 3u : 2u;
                uint endpointBits = mode == 4u ? 5u : 7u;
                uint aEndpointBits = mode == 4u ? 6u : 8u;

                uint bitOffset = 0u;
                if (ReadBits32(in block, ref bitOffset, mode + 1u) != (1u << (int)mode))
                    return false;

                int compRot = (int)ReadBits32(in block, ref bitOffset, 2u);
                int indexMode = mode == 4u ? (int)ReadBits32(in block, ref bitOffset, 1u) : 0;

                Span<byte> endpoints = stackalloc byte[ENDPOINTS * 4];
                for (int c = 0; c < COMPS; c++)
                {
                    uint eb = c == 3 ? aEndpointBits : endpointBits;
                    for (int e = 0; e < ENDPOINTS; e++)
                    {
                        endpoints[e * 4 + c] = (byte)ReadBits32(in block, ref bitOffset, eb);
                    }
                }

                uint wb0 = indexMode != 0 ? aWeightBits : WEIGHT_BITS;
                uint wb1 = indexMode != 0 ? WEIGHT_BITS : aWeightBits;
                uint firstWb = indexMode != 0 ? wb1 : wb0;
                uint secondWb = indexMode != 0 ? wb0 : wb1;

                Span<uint> weights = stackalloc uint[16];
                Span<uint> aWeights = stackalloc uint[16];

                for (int i = 0; i < 16; i++)
                {
                    uint v = ReadBits32(in block, ref bitOffset, firstWb - (i == 0 ? 1u : 0u));
                    if (indexMode != 0)
                        aWeights[i] = v;
                    else
                        weights[i] = v;
                }

                for (int i = 0; i < 16; i++)
                {
                    uint v = ReadBits32(in block, ref bitOffset, secondWb - (i == 0 ? 1u : 0u));
                    if (indexMode != 0)
                        weights[i] = v;
                    else
                        aWeights[i] = v;
                }

                Debug.Assert(bitOffset == 128u);

                for (int e = 0; e < ENDPOINTS; e++)
                {
                    int eo = e * 4;
                    for (int c = 0; c < 4; c++)
                    {
                        endpoints[eo + c] = (byte)Bc7Dequant(endpoints[eo + c], c == 3 ? aEndpointBits : endpointBits);
                    }
                }

                Span<byte> blockColors = stackalloc byte[8 * 4];
                uint count0 = 1u << (int)wb0;
                for (uint i = 0u; i < count0; i++)
                {
                    int o = (int)i * 4;
                    blockColors[o + 0] = (byte)Bc7Interp(endpoints[0], endpoints[4], i, wb0);
                    blockColors[o + 1] = (byte)Bc7Interp(endpoints[1], endpoints[5], i, wb0);
                    blockColors[o + 2] = (byte)Bc7Interp(endpoints[2], endpoints[6], i, wb0);
                }

                uint count1 = 1u << (int)wb1;
                for (uint i = 0u; i < count1; i++)
                {
                    blockColors[(int)i * 4 + 3] = (byte)Bc7Interp(endpoints[3], endpoints[7], i, wb1);
                }

                for (int i = 0; i < 16; i++)
                {
                    int wo = (int)weights[i] * 4;
                    byte r = blockColors[wo + 0];
                    byte g = blockColors[wo + 1];
                    byte b = blockColors[wo + 2];
                    byte a = blockColors[(int)aWeights[i] * 4 + 3];
                    var px = new ColorRgba(r, g, b, a);
                    if (compRot >= 1)
                        px = px.SwapChannels(3, compRot - 1);
                    pixels[i] = px;
                }

                return true;
            }
        }

        /// <summary>
        /// Decodes BC7 mode 6 (1 subset, RGBA 7.1 endpoints, 4-bit weights). Returns false (pixels untouched)
        /// unless the 7-bit mode field equals <c>1 &lt;&lt; 6</c>.
        /// C++: <c>bc7u::unpack_bc7_mode6</c> (basisu_transcoder.cpp) | Rust: <c>bc7u::unpack_bc7_mode6</c>
        /// </summary>
        public static bool UnpackBc7Mode6(in Bc7Block block, Span<ColorRgba> pixels)
        {
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16", nameof(pixels));

            if (M6Field(in block, M6_MODE_OFS, 7u) != (1u << 6))
                return false;

            unchecked
            {
                uint p0 = M6Field(in block, M6_P0_OFS, 1u);
                uint p1 = M6Field(in block, M6_P1_OFS, 1u);
                uint r0 = (M6Field(in block, M6_R0_OFS, M6_ENDPOINT_BITS) << 1) | p0;
                uint g0 = (M6Field(in block, M6_G0_OFS, M6_ENDPOINT_BITS) << 1) | p0;
                uint b0 = (M6Field(in block, M6_B0_OFS, M6_ENDPOINT_BITS) << 1) | p0;
                uint a0 = (M6Field(in block, M6_A0_OFS, M6_ENDPOINT_BITS) << 1) | p0;
                uint r1 = (M6Field(in block, M6_R1_OFS, M6_ENDPOINT_BITS) << 1) | p1;
                uint g1 = (M6Field(in block, M6_G1_OFS, M6_ENDPOINT_BITS) << 1) | p1;
                uint b1 = (M6Field(in block, M6_B1_OFS, M6_ENDPOINT_BITS) << 1) | p1;
                uint a1 = (M6Field(in block, M6_A1_OFS, M6_ENDPOINT_BITS) << 1) | p1;

                Span<ColorRgba> vals = stackalloc ColorRgba[16];
                for (int i = 0; i < 16; i++)
                {
                    uint w = Bc7Tables.G_BC7_WEIGHTS4[i];
                    uint iw = 64u - w;
                    vals[i] = new ColorRgba(
                        (byte)((r0 * iw + r1 * w + 32u) >> 6),
                        (byte)((g0 * iw + g1 * w + 32u) >> 6),
                        (byte)((b0 * iw + b1 * w + 32u) >> 6),
                        (byte)((a0 * iw + a1 * w + 32u) >> 6));
                }

                for (int i = 0; i < 16; i++)
                {
                    pixels[i] = vals[(int)M6Field(in block, M6_INDEX_OFS[i], M6_INDEX_BITS[i])];
                }

                return true;
            }
        }

        /// <summary>
        /// Returns the BC7 mode (index of the lowest set bit of byte 0), or -1 if byte 0 is 0 (invalid block).
        /// C++: <c>bc7u::determine_bc7_mode</c> (basisu_transcoder.cpp) | Rust: <c>bc7u::determine_bc7_mode</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int DetermineBc7Mode(in Bc7Block block)
        {
            uint b = unchecked((uint)block.Lo) & 0xFFu;
            if (b == 0u)
                return -1;
            return DetOps.Ctz32(b);
        }

        /// <summary>
        /// Returns mode 4's index selector bit (0 or 1), or -1 if not mode 4.
        /// C++: <c>bc7u::determine_bc7_mode_4_index_mode</c> (basisu_transcoder.cpp) | Rust: <c>bc7u::determine_bc7_mode_4_index_mode</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int DetermineBc7Mode4IndexMode(in Bc7Block block)
        {
            uint firstByte = unchecked((uint)block.Lo) & 0xFFu;
            if ((firstByte & 31u) != 0b10000u)
                return -1;
            return (int)(firstByte >> 7);
        }

        /// <summary>
        /// Returns mode 4/5's component rotation (0..3), or -1 if neither mode 4 nor mode 5.
        /// C++: <c>bc7u::determine_bc7_mode_4_or_5_rotation</c> (basisu_transcoder.cpp) | Rust: <c>bc7u::determine_bc7_mode_4_or_5_rotation</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int DetermineBc7Mode4Or5Rotation(in Bc7Block block)
        {
            uint firstByte = unchecked((uint)block.Lo) & 0xFFu;
            if ((firstByte & 31u) == 0b10000u)
                return (int)((firstByte >> 5) & 3u);
            if ((firstByte & 63u) == 0b10_0000u)
                return (int)(firstByte >> 6);
            return -1;
        }

        /// <summary>
        /// True if <paramref name="logBlk"/> is single-subset and every plane's weights are all equal.
        /// Convenience forwarder to <see cref="Bc7uLogBlk.IsSolidBlk"/>.
        /// C++: <c>bc7u::is_solid_blk</c> (basisu_transcoder.cpp) | Rust: <c>bc7u::is_solid_blk</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool IsSolidBlk(LogBc7Block logBlk) => Bc7uLogBlk.IsSolidBlk(logBlk);

        /// <summary>
        /// Decodes any 16-byte BC7 block to 4x4 RGBA8 pixels (raster order).
        /// Returns false (pixels untouched) for an invalid block (byte 0 == 0).
        /// C++: <c>bc7u::unpack_bc7(const void* pBlock, color_rgba* pPixels)</c> (basisu_transcoder.cpp) | Rust: <c>bc7u::unpack_bc7</c>
        /// </summary>
        public static bool UnpackBc7(in Bc7Block block, Span<ColorRgba> pixels)
        {
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16", nameof(pixels));

            uint firstByte = unchecked((uint)block.Lo) & 0xFFu;
            for (uint mode = 0u; mode <= 7u; mode++)
            {
                if ((firstByte & (1u << (int)mode)) != 0u)
                {
                    return mode switch
                    {
                        0u or 2u => UnpackBc7Mode0_2(mode, in block, pixels),
                        1u or 3u or 7u => UnpackBc7Mode1_3_7(mode, in block, pixels),
                        4u or 5u => UnpackBc7Mode4_5(mode, in block, pixels),
                        _ => UnpackBc7Mode6(in block, pixels),
                    };
                }
            }

            return false;
        }

        /// <summary>
        /// Decodes any 16-byte BC7 block slice to 4x4 RGBA8 pixels (raster order).
        /// Returns false (pixels untouched) for an invalid block (byte 0 == 0).
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool UnpackBc7(ReadOnlySpan<byte> blockBytes, Span<ColorRgba> pixels)
        {
            if (blockBytes.Length < 16)
                throw new ArgumentException("blockBytes must have length >= 16", nameof(blockBytes));
            Bc7Block block = Bc7Block.FromBytes(blockBytes);
            return UnpackBc7(in block, pixels);
        }
    }
}
