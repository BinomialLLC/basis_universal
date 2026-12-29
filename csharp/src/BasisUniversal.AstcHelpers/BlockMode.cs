// BlockMode.cs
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

// C++: transcoder/basisu_astc_helpers.h (block mode encode/decode, block-size helpers, decode_void_extent)
// Rust: rust/xuastc-dec/src/astc_helpers/block_mode.rs (and unpack.rs: decode_void_extent, is_half_inf_or_nan)

using System;
using System.Diagnostics;
using System.Runtime.CompilerServices;

namespace BasisUniversal.AstcHelpers
{
    /// <summary>
    /// One row of the ASTC 11-bit block-mode decode table (ASTC Table 82).
    /// C++: <c>astc_helpers::astc_dec_row</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>block_mode::AstcDecRow</c>
    /// </summary>
    public readonly struct AstcDecRow : IEquatable<AstcDecRow>
    {
        /// <summary>Dual-plane bit offset (-1: none). C++: <c>Dp_ofs</c>.</summary>
        public readonly sbyte DpOfs;
        /// <summary>High-precision bit offset (-1: none). C++: <c>P_ofs</c>.</summary>
        public readonly sbyte POfs;
        /// <summary>Grid-width field offset. C++: <c>W_ofs</c>.</summary>
        public readonly sbyte WOfs;
        /// <summary>Grid-width field size (0: none). C++: <c>W_size</c>.</summary>
        public readonly sbyte WSize;
        /// <summary>Grid-height field offset. C++: <c>H_ofs</c>.</summary>
        public readonly sbyte HOfs;
        /// <summary>Grid-height field size (0: none). C++: <c>H_size</c>.</summary>
        public readonly sbyte HSize;
        /// <summary>Added to the width field. C++: <c>W_bias</c>.</summary>
        public readonly sbyte WBias;
        /// <summary>Added to the height field. C++: <c>H_bias</c>.</summary>
        public readonly sbyte HBias;
        /// <summary>Bit position of <c>p0</c>. C++: <c>p0_ofs</c>.</summary>
        public readonly sbyte P0Ofs;
        /// <summary>Bit position of <c>p1</c>. C++: <c>p1_ofs</c>.</summary>
        public readonly sbyte P1Ofs;
        /// <summary>Bit position of <c>p2</c>. C++: <c>p2_ofs</c>.</summary>
        public readonly sbyte P2Ofs;

        public AstcDecRow(
            sbyte dpOfs, sbyte pOfs,
            sbyte wOfs, sbyte wSize,
            sbyte hOfs, sbyte hSize,
            sbyte wBias, sbyte hBias,
            sbyte p0Ofs, sbyte p1Ofs, sbyte p2Ofs)
        {
            DpOfs = dpOfs;
            POfs = pOfs;
            WOfs = wOfs;
            WSize = wSize;
            HOfs = hOfs;
            HSize = hSize;
            WBias = wBias;
            HBias = hBias;
            P0Ofs = p0Ofs;
            P1Ofs = p1Ofs;
            P2Ofs = p2Ofs;
        }

        /// <inheritdoc />
        public bool Equals(AstcDecRow other) =>
            DpOfs == other.DpOfs && POfs == other.POfs
            && WOfs == other.WOfs && WSize == other.WSize
            && HOfs == other.HOfs && HSize == other.HSize
            && WBias == other.WBias && HBias == other.HBias
            && P0Ofs == other.P0Ofs && P1Ofs == other.P1Ofs && P2Ofs == other.P2Ofs;

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is AstcDecRow other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode()
        {
            var hc = new HashCode();
            hc.Add(DpOfs); hc.Add(POfs); hc.Add(WOfs); hc.Add(WSize);
            hc.Add(HOfs); hc.Add(HSize); hc.Add(WBias); hc.Add(HBias);
            hc.Add(P0Ofs); hc.Add(P1Ofs); hc.Add(P2Ofs);
            return hc.ToHashCode();
        }

        public static bool operator ==(AstcDecRow a, AstcDecRow b) => a.Equals(b);
        public static bool operator !=(AstcDecRow a, AstcDecRow b) => !a.Equals(b);
    }

    /// <summary>
    /// ASTC 11-bit block-mode decoding/encoding, void-extent decoding, and 2D block-size helpers.
    /// C++: <c>transcoder/basisu_astc_helpers.h</c> | Rust: <c>astc_helpers/block_mode.rs</c>
    /// </summary>
    public static class BlockMode
    {
        internal static readonly AstcDecRow[] s_decRows =
        {
            // Dp_ofs, P_ofs, W_ofs, W_size, H_ofs, H_size, W_bias, H_bias, p0_ofs, p1_ofs, p2_ofs
            new AstcDecRow(10, 9, 7, 2, 5, 2, 4, 2, 4, 0, 1),   // 4 2
            new AstcDecRow(10, 9, 7, 2, 5, 2, 8, 2, 4, 0, 1),   // 8 2
            new AstcDecRow(10, 9, 5, 2, 7, 2, 2, 8, 4, 0, 1),   // 2 8
            new AstcDecRow(10, 9, 5, 2, 7, 1, 2, 6, 4, 0, 1),   // 2 6
            new AstcDecRow(10, 9, 7, 1, 5, 2, 2, 2, 4, 0, 1),   // 2 2
            new AstcDecRow(10, 9, 0, 0, 5, 2, 12, 2, 4, 2, 3),  // 12 2
            new AstcDecRow(10, 9, 5, 2, 0, 0, 2, 12, 4, 2, 3),  // 2 12
            new AstcDecRow(10, 9, 0, 0, 0, 0, 6, 10, 4, 2, 3),  // 6 10
            new AstcDecRow(10, 9, 0, 0, 0, 0, 10, 6, 4, 2, 3),  // 10 6
            new AstcDecRow(-1, -1, 5, 2, 9, 2, 6, 6, 4, 2, 3),  // 6 6
        };

        /// <summary>
        /// The 10 block-mode decode rows (CRC-32 0x48AD5487 as 110 bytes).
        /// C++: <c>astc_helpers::s_dec_rows</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>S_DEC_ROWS</c>
        /// </summary>
        public static ReadOnlySpan<AstcDecRow> S_DEC_ROWS => s_decRows;

        /// <summary>
        /// True if <c>0 &lt;= value &lt; 2^numBits</c> (negative width -&gt; false; width &gt;= 31 -&gt; <c>value &gt;= 0</c>).
        /// C++: <c>astc_helpers::is_packable</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>is_packable</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        internal static bool IsPackable(int value, int numBits)
        {
            if (numBits < 0)
                return false;
            if (numBits >= 31)
                return value >= 0;
            return value >= 0 && value < (1 << numBits);
        }

        /// <summary>
        /// True if the IEEE-754 binary16 bit pattern <paramref name="v"/> is an infinity or NaN.
        /// C++: <c>astc_helpers::is_half_inf_or_nan</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>unpack::is_half_inf_or_nan</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool IsHalfInfOrNan(ushort v) => ((v >> 10) & 0x1F) == 31;

        /// <summary>
        /// Decodes a void-extent block (block mode <c>0x1FC</c> in bits 8..0).
        /// Kept in <see cref="BlockMode"/> so <see cref="DecodeConfig"/> is self-contained; <see cref="Unpack"/> calls it directly.
        /// C++: <c>astc_helpers::decode_void_extent</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>unpack::decode_void_extent</c>
        /// </summary>
        public static AstcError DecodeVoidExtent(in Uint128 bits, LogAstcBlock logBlk, bool rejectVoidExtentNanInfs)
        {
            // 18.23 Void-Extent Blocks: "Bits 10 and 11 are reserved and must be 1."
            if (bits.GetBits(10u, 2u) != 3u)
                return AstcError.VoidExtentReservedBits;

            uint bitOfs = 12u;
            uint minS = bits.NextBits(ref bitOfs, 13u);
            uint maxS = bits.NextBits(ref bitOfs, 13u);
            uint minT = bits.NextBits(ref bitOfs, 13u);
            uint maxT = bits.NextBits(ref bitOfs, 13u);
            Debug.Assert(bitOfs == 64u);

            bool allExtentsAllOnes = minS == 0x1FFFu && maxS == 0x1FFFu && minT == 0x1FFFu && maxT == 0x1FFFu;
            if (!allExtentsAllOnes && (minS >= maxS || minT >= maxT))
                return AstcError.VoidExtentBadCoords;

            if (bits.GetBits(9u, 1u) != 0u)
                logBlk.SolidColorFlagHdr = true;
            else
                logBlk.SolidColorFlagLdr = true;

            unchecked
            {
                logBlk.SolidColor[0] = (ushort)bits.GetBits(64u, 16u);
                logBlk.SolidColor[1] = (ushort)bits.GetBits(80u, 16u);
                logBlk.SolidColor[2] = (ushort)bits.GetBits(96u, 16u);
                logBlk.SolidColor[3] = (ushort)bits.GetBits(112u, 16u);
            }

            if (rejectVoidExtentNanInfs && logBlk.SolidColorFlagHdr)
            {
                for (int i = 0; i < 4; i++)
                {
                    if (IsHalfInfOrNan(logBlk.SolidColor[i]))
                        return AstcError.VoidExtentNanInf;
                }
            }

            return AstcError.None;
        }

        /// <summary>
        /// Encodes the grid size, dual-plane flag, and weight range of <paramref name="logBlock"/> as the 11-bit block mode.
        /// C++: <c>astc_helpers::get_config_bits</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>block_mode::get_config_bits</c>
        /// </summary>
        public static AstcError GetConfigBits(LogAstcBlock logBlock, out uint configBits)
        {
            unchecked
            {
                int w = logBlock.GridWidth;
                int h = logBlock.GridHeight;
                uint r = logBlock.WeightIseRange;
                uint bigP = r >= 6u ? 1u : 0u;
                uint dpP = ((logBlock.DualPlane ? 1u : 0u) << 1) | bigP;
                uint p = 2u + r - (bigP != 0u ? 6u : 0u);
                p = (p >> 1) + ((p & 1u) << 2);

                // W+4 H+2
                if (IsPackable(w - 4, 2) && IsPackable(h - 2, 2))
                {
                    configBits = (dpP << 9) | ((uint)(w - 4) << 7) | ((uint)(h - 2) << 5) | ((p & 4u) << 2) | (p & 3u);
                    return AstcError.None;
                }
                // W+8 H+2
                if (IsPackable(w - 8, 2) && IsPackable(h - 2, 2))
                {
                    configBits = (dpP << 9) | ((uint)(w - 8) << 7) | ((uint)(h - 2) << 5) | ((p & 4u) << 2) | 0x4u | (p & 3u);
                    return AstcError.None;
                }
                // W+2 H+8
                if (IsPackable(w - 2, 2) && IsPackable(h - 8, 2))
                {
                    configBits = (dpP << 9) | ((uint)(h - 8) << 7) | ((uint)(w - 2) << 5) | ((p & 4u) << 2) | 0x8u | (p & 3u);
                    return AstcError.None;
                }
                // W+2 H+6
                if (IsPackable(w - 2, 2) && IsPackable(h - 6, 1))
                {
                    configBits = (dpP << 9) | ((uint)(h - 6) << 7) | ((uint)(w - 2) << 5) | ((p & 4u) << 2) | 0xCu | (p & 3u);
                    return AstcError.None;
                }
                // W+2 H+2
                if (IsPackable(w - 2, 1) && IsPackable(h - 2, 2))
                {
                    configBits = (dpP << 9) | ((uint)w << 7) | ((uint)(h - 2) << 5) | ((p & 4u) << 2) | 0xCu | (p & 3u);
                    return AstcError.None;
                }
                // 12 H+2
                if (w == 12 && IsPackable(h - 2, 2))
                {
                    configBits = (dpP << 9) | ((uint)(h - 2) << 5) | (p << 2);
                    return AstcError.None;
                }
                // W+2 12
                if (h == 12 && IsPackable(w - 2, 2))
                {
                    configBits = (dpP << 9) | (1u << 7) | ((uint)(w - 2) << 5) | (p << 2);
                    return AstcError.None;
                }
                // 6 10
                if (w == 6 && h == 10)
                {
                    configBits = (dpP << 9) | (3u << 7) | (p << 2);
                    return AstcError.None;
                }
                // 10 6
                if (w == 10 && h == 6)
                {
                    configBits = (dpP << 9) | (0xDu << 5) | (p << 2);
                    return AstcError.None;
                }
                // W+6 H+6 (no dual plane or high precision)
                if (dpP == 0u && IsPackable(w - 6, 2) && IsPackable(h - 6, 2))
                {
                    configBits = ((uint)(h - 6) << 9) | 0x100u | ((uint)(w - 6) << 5) | (p << 2);
                    return AstcError.None;
                }

                configBits = 0u;
                return AstcError.UnencodableBlockMode;
            }
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static uint BitsAt(in Uint128 bits, sbyte ofs, sbyte len) =>
            bits.GetBits(ofs >= 0 ? (uint)ofs : 0u, len >= 0 ? (uint)len : 0u);

        /// <summary>
        /// Decodes the block mode (bits 10..0) of <paramref name="bits"/> into <paramref name="logBlk"/>,
        /// or delegates to <see cref="DecodeVoidExtent"/> for void-extent blocks.
        /// C++: <c>astc_helpers::decode_config</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>block_mode::decode_config</c>
        /// </summary>
        public static AstcError DecodeConfig(in Uint128 bits, LogAstcBlock logBlk, bool rejectVoidExtentNanInfs)
        {
            // Reserved
            if (bits.GetBits(0u, 4u) == 0u)
                return AstcError.ReservedBlockMode;

            // Reserved
            if (bits.GetBits(0u, 2u) == 0u && bits.GetBits(6u, 3u) == 0x7u && bits.GetBits(2u, 4u) != 0xFu)
                return AstcError.ReservedBlockMode;

            // Void extent
            if (bits.GetBits(0u, 9u) == 0x1FCu)
                return DecodeVoidExtent(in bits, logBlk, rejectVoidExtentNanInfs);

            uint x0_2 = bits.GetBits(0u, 2u);
            uint x2_2 = bits.GetBits(2u, 2u);
            uint x5_4 = bits.GetBits(5u, 4u);
            uint x8_1 = bits.GetBits(8u, 1u);
            uint x7_2 = bits.GetBits(7u, 2u);

            int rowIndex;
            if (x0_2 == 0u)
            {
                if (x7_2 == 0u)
                    rowIndex = 5;
                else if (x7_2 == 1u)
                    rowIndex = 6;
                else if (x5_4 == 0xCu)
                    rowIndex = 7;
                else if (x5_4 == 0xDu)
                    rowIndex = 8;
                else if (x7_2 == 2u)
                    rowIndex = 9;
                else
                    return AstcError.ReservedBlockMode;
            }
            else if (x2_2 == 0u)
            {
                rowIndex = 0;
            }
            else if (x2_2 == 1u)
            {
                rowIndex = 1;
            }
            else if (x2_2 == 2u)
            {
                rowIndex = 2;
            }
            else if (x8_1 == 0u)
            {
                rowIndex = 3;
            }
            else
            {
                rowIndex = 4;
            }

            AstcDecRow r = s_decRows[rowIndex];
            bool bigP = false;
            bool dp = false;
            uint w = (uint)r.WBias;
            uint h = (uint)r.HBias;

            if (r.POfs >= 0)
                bigP = BitsAt(in bits, r.POfs, 1) != 0u;
            if (r.DpOfs >= 0)
                dp = BitsAt(in bits, r.DpOfs, 1) != 0u;
            if (r.WSize != 0)
                w += BitsAt(in bits, r.WOfs, r.WSize);
            if (r.HSize != 0)
                h += BitsAt(in bits, r.HOfs, r.HSize);

            Debug.Assert(w >= 2u && w <= 12u && h >= 2u && h <= 12u);

            uint p0 = BitsAt(in bits, r.P0Ofs, 1);
            uint p1 = BitsAt(in bits, r.P1Ofs, 1);
            uint p2 = BitsAt(in bits, r.P2Ofs, 1);
            uint p = p0 | (p1 << 1) | (p2 << 2);
            if (p < 2u)
                return AstcError.ReservedBlockMode;

            logBlk.GridWidth = (byte)w;
            logBlk.GridHeight = (byte)h;
            logBlk.WeightIseRange = (byte)((p - 2u) + (bigP ? AstcConstants.BISE_10_LEVELS : 0u));
            logBlk.DualPlane = dp;
            return AstcError.None;
        }

        /// <summary>
        /// True for the 14 valid ASTC 2D block sizes.
        /// C++: <c>astc_helpers::is_valid_block_size</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>is_valid_block_size</c>
        /// </summary>
        public static bool IsValidBlockSize(uint w, uint h)
        {
            for (int i = 0; i < (int)AstcConstants.NUM_ASTC_BLOCK_SIZES; i++)
            {
                var bs = AstcTables.s_astcBlockSizes[i];
                if (w == bs.Width && h == bs.Height)
                    return true;
            }
            return false;
        }

        /// <summary>
        /// Returns the <see cref="BlockSizeIndex"/> (as <c>uint</c>) of a valid block size, matched by texel count
        /// (wrapping <c>w * h</c>, falling back to <see cref="AstcConstants.BLOCK_SIZE_4X4"/> on invalid sizes, exactly like C++/Rust).
        /// C++: <c>astc_helpers::get_block_size_index</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>get_block_size_index</c>
        /// </summary>
        public static uint GetBlockSizeIndex(uint w, uint h)
        {
            switch (unchecked(w * h))
            {
                case 36u: return AstcConstants.BLOCK_SIZE_6X6;
                case 16u: return AstcConstants.BLOCK_SIZE_4X4;
                case 25u: return AstcConstants.BLOCK_SIZE_5X5;
                case 20u: return AstcConstants.BLOCK_SIZE_5X4;
                case 30u: return AstcConstants.BLOCK_SIZE_6X5;
                case 64u: return AstcConstants.BLOCK_SIZE_8X8;
                case 60u: return AstcConstants.BLOCK_SIZE_10X6;
                case 50u: return AstcConstants.BLOCK_SIZE_10X5;
                case 48u: return AstcConstants.BLOCK_SIZE_8X6;
                case 40u: return AstcConstants.BLOCK_SIZE_8X5;
                case 80u: return AstcConstants.BLOCK_SIZE_10X8;
                case 100u: return AstcConstants.BLOCK_SIZE_10X10;
                case 120u: return AstcConstants.BLOCK_SIZE_12X10;
                case 144u: return AstcConstants.BLOCK_SIZE_12X12;
                default: return AstcConstants.BLOCK_SIZE_4X4;
            }
        }

        /// <summary>
        /// Standard ASTC bit rate of a valid block size (exact C++/Rust <c>float</c> literals), or <c>0.0f</c> if invalid.
        /// C++: <c>astc_helpers::get_bitrate_from_block_size</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>get_bitrate_from_block_size</c>
        /// </summary>
        public static float GetBitrateFromBlockSize(uint w, uint h)
        {
            if (w == 4u && h == 4u) return 8.0f;
            if (w == 5u && h == 4u) return 6.4f;
            if (w == 5u && h == 5u) return 5.12f;
            if (w == 6u && h == 5u) return 4.27f;
            if (w == 6u && h == 6u) return 3.56f;
            if (w == 8u && h == 5u) return 3.20f;
            if (w == 8u && h == 6u) return 2.67f;
            if (w == 10u && h == 5u) return 2.56f;
            if (w == 10u && h == 6u) return 2.13f;
            if (w == 8u && h == 8u) return 2.00f;
            if (w == 10u && h == 8u) return 1.60f;
            if (w == 10u && h == 10u) return 1.28f;
            if (w == 12u && h == 10u) return 1.07f;
            if (w == 12u && h == 12u) return 0.89f;
            return 0.0f;
        }

        /// <summary>
        /// <c>(Width, Height)</c> of block size <paramref name="index"/>, or <c>null</c> for <c>index &gt;= 14</c>.
        /// C++: <c>astc_helpers::get_astc_block_size_by_index</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>get_astc_block_size_by_index</c>
        /// </summary>
        public static (uint Width, uint Height)? GetAstcBlockSizeByIndex(uint index)
        {
            if (index >= AstcConstants.NUM_ASTC_BLOCK_SIZES)
                return null;
            int idx = (int)index;
            var bs = AstcTables.s_astcBlockSizes[idx];
            return (bs.Width, bs.Height);
        }

        /// <summary>
        /// Index of <c>(width, height)</c> in <see cref="AstcTables.G_ASTC_BLOCK_SIZES"/>, or <c>null</c> if invalid.
        /// C++: <c>astc_helpers::find_astc_block_size_index</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>find_astc_block_size_index</c>
        /// </summary>
        public static uint? FindAstcBlockSizeIndex(uint width, uint height)
        {
            for (int i = 0; i < (int)AstcConstants.NUM_ASTC_BLOCK_SIZES; i++)
            {
                var bs = AstcTables.s_astcBlockSizes[i];
                if (width == bs.Width && height == bs.Height)
                    return (uint)i;
            }
            return null;
        }
    }
}
