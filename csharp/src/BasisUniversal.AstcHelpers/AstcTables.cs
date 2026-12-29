// AstcTables.cs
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

// C++: transcoder/basisu_astc_helpers.h (tables, dequant/quant/rank)
// Rust: rust/xuastc-dec/src/astc_helpers/tables.rs

using System;
using System.Runtime.CompilerServices;

namespace BasisUniversal.AstcHelpers
{
    /// <summary>
    /// The four quantization tables of one ISE range.
    /// C++: <c>astc_helpers::dequant_table</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>tables::DequantTable</c>
    /// </summary>
    public sealed class DequantTable
    {
        internal byte[] _valToIse = Array.Empty<byte>();
        internal byte[] _iseToVal = Array.Empty<byte>();
        internal byte[] _iseToRank = Array.Empty<byte>();
        internal byte[] _rankToIse = Array.Empty<byte>();
        private readonly bool _isReadOnly;

        /// <summary>Creates an empty, mutable dequant table.</summary>
        public DequantTable()
            : this(isReadOnly: false)
        {
        }

        internal DequantTable(bool isReadOnly)
        {
            _isReadOnly = isReadOnly;
        }

        /// <summary>True for the immutable global singleton tables in <see cref="AstcTables.G_DEQUANT_TABLES"/>.</summary>
        public bool IsReadOnly => _isReadOnly;

        /// <summary>Value (0..=64 or 0..=255) -&gt; nearest ISE symbol; 65 or 256 entries. C++: <c>m_val_to_ise</c> (basisu_astc_helpers.h).</summary>
        public ReadOnlySpan<byte> ValToIse => _valToIse;
        /// <summary>ISE symbol -&gt; dequantized value; <c>levels</c> entries. C++: <c>m_ISE_to_val</c> (basisu_astc_helpers.h).</summary>
        public ReadOnlySpan<byte> IseToVal => _iseToVal;
        /// <summary>ISE symbol -&gt; rank (position in value order); <c>levels</c> entries. C++: <c>m_ISE_to_rank</c> (basisu_astc_helpers.h).</summary>
        public ReadOnlySpan<byte> IseToRank => _iseToRank;
        /// <summary>Rank -&gt; ISE symbol (inverse of <see cref="IseToRank"/>); <c>levels</c> entries. C++: <c>m_rank_to_ISE</c> (basisu_astc_helpers.h).</summary>
        public ReadOnlySpan<byte> RankToIse => _rankToIse;

        /// <summary>
        /// Resizes the four arrays like C++ <c>vector::resize</c>: <see cref="ValToIse"/> to 65 (weights) or 256 entries,
        /// the others to <paramref name="numLevels"/>; existing entries are kept and new entries are zero.
        /// Throws <see cref="InvalidOperationException"/> if called on a read-only global table from <see cref="AstcTables.G_DEQUANT_TABLES"/>.
        /// C++: <c>astc_helpers::dequant_table::init</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>DequantTable::init</c>
        /// </summary>
        public void Init(bool weightFlag, uint numLevels)
        {
            if (_isReadOnly)
                throw new InvalidOperationException("Cannot modify a read-only global DequantTable instance.");
            InitInternal(weightFlag, numLevels);
        }

        internal void InitInternal(bool weightFlag, uint numLevels)
        {
            int v = weightFlag ? (int)(AstcConstants.MAX_WEIGHT_INTERPOLANT_VALUE + 1u) : 256;
            int n = (int)numLevels;
            if (_valToIse.Length != v)
                Array.Resize(ref _valToIse, v);
            if (_iseToVal.Length != n)
                Array.Resize(ref _iseToVal, n);
            if (_iseToRank.Length != n)
                Array.Resize(ref _iseToRank, n);
            if (_rankToIse.Length != n)
                Array.Resize(ref _rankToIse, n);
        }

        internal void CopyFrom(DequantTable src)
        {
            _valToIse = CloneArray(src._valToIse);
            _iseToVal = CloneArray(src._iseToVal);
            _iseToRank = CloneArray(src._iseToRank);
            _rankToIse = CloneArray(src._rankToIse);
        }

        /// <summary>
        /// Dequantized value of the symbol at <paramref name="rank"/>: <c>IseToVal[RankToIse[rank]]</c>.
        /// Returns <c>null</c> when out of range.
        /// C++: <c>astc_helpers::dequant_table::get_rank_to_val</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>DequantTable::get_rank_to_val</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public uint? GetRankToVal(uint rank)
        {
            if (rank >= (uint)_rankToIse.Length)
                return null;
            byte ise = _rankToIse[(int)rank];
            if (ise >= _iseToVal.Length)
                return null;
            return _iseToVal[ise];
        }

        /// <summary>
        /// Rank of the symbol nearest to <paramref name="val"/>: <c>IseToRank[ValToIse[val]]</c>.
        /// Returns <c>null</c> when out of range.
        /// C++: <c>astc_helpers::dequant_table::get_val_to_rank</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>DequantTable::get_val_to_rank</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public uint? GetValToRank(uint val)
        {
            if (val >= (uint)_valToIse.Length)
                return null;
            byte ise = _valToIse[(int)val];
            if (ise >= _iseToRank.Length)
                return null;
            return _iseToRank[ise];
        }

        /// <summary>Creates a mutable deep copy of this table.</summary>
        public DequantTable Clone()
        {
            var copy = new DequantTable(isReadOnly: false);
            copy.CopyFrom(this);
            return copy;
        }

        /// <summary>Element-wise equality comparison across all four sub-tables.</summary>
        public bool ContentEquals(DequantTable? other)
        {
            if (other is null)
                return false;
            return _valToIse.AsSpan().SequenceEqual(other._valToIse)
                && _iseToVal.AsSpan().SequenceEqual(other._iseToVal)
                && _iseToRank.AsSpan().SequenceEqual(other._iseToRank)
                && _rankToIse.AsSpan().SequenceEqual(other._rankToIse);
        }

        private static byte[] CloneArray(byte[] src)
        {
            if (src.Length == 0)
                return Array.Empty<byte>();
            byte[] dst = new byte[src.Length];
            Buffer.BlockCopy(src, 0, dst, 0, src.Length);
            return dst;
        }
    }

    /// <summary>
    /// The dequant tables of every weight range (0..=11) and endpoint range (4..=20).
    /// C++: <c>astc_helpers::dequant_tables</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>tables::DequantTables</c>
    /// </summary>
    public sealed class DequantTables
    {
        internal readonly DequantTable[] _weights;
        internal readonly DequantTable[] _endpoints;

        /// <summary>Weight ranges 0..=11 (index = range - 0). C++: <c>m_weights</c> (basisu_astc_helpers.h).</summary>
        public ReadOnlySpan<DequantTable> Weights => _weights;
        /// <summary>Endpoint ranges 4..=20 (index = range - 4). C++: <c>m_endpoints</c> (basisu_astc_helpers.h).</summary>
        public ReadOnlySpan<DequantTable> Endpoints => _endpoints;
        /// <summary>True once the tables are filled. C++: <c>m_initialized_flag</c> (basisu_astc_helpers.h).</summary>
        public bool InitializedFlag { get; internal set; }

        /// <summary>Creates empty, uninitialized tables (matches default-constructed C++ object).</summary>
        public DequantTables()
            : this(isReadOnly: false)
        {
        }

        internal DequantTables(bool isReadOnly)
        {
            _weights = new DequantTable[AstcConstants.TOTAL_WEIGHT_ISE_RANGES];
            for (int i = 0; i < _weights.Length; i++)
                _weights[i] = new DequantTable(isReadOnly);

            _endpoints = new DequantTable[AstcConstants.TOTAL_ENDPOINT_ISE_RANGES];
            for (int i = 0; i < _endpoints.Length; i++)
                _endpoints[i] = new DequantTable(isReadOnly);

            InitializedFlag = false;
        }

        /// <summary>
        /// The table of weight ISE range <paramref name="range"/> (0..=11); <c>null</c> outside.
        /// C++: <c>astc_helpers::dequant_tables::get_weight_tab</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>get_weight_tab</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public DequantTable? GetWeightTab(uint range)
        {
            if (range < AstcConstants.FIRST_VALID_WEIGHT_ISE_RANGE)
                return null;
            uint idx = range - AstcConstants.FIRST_VALID_WEIGHT_ISE_RANGE;
            return idx < (uint)_weights.Length ? _weights[(int)idx] : null;
        }

        /// <summary>
        /// The table of endpoint ISE range <paramref name="range"/> (4..=20); <c>null</c> outside.
        /// C++: <c>astc_helpers::dequant_tables::get_endpoint_tab</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>get_endpoint_tab</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public DequantTable? GetEndpointTab(uint range)
        {
            if (range < AstcConstants.FIRST_VALID_ENDPOINT_ISE_RANGE)
                return null;
            uint idx = range - AstcConstants.FIRST_VALID_ENDPOINT_ISE_RANGE;
            return idx < (uint)_endpoints.Length ? _endpoints[(int)idx] : null;
        }

        /// <summary>
        /// Fills all 29 tables once (no-op when already initialized).
        /// C++: <c>astc_helpers::dequant_tables::init</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>DequantTables::init</c>
        /// </summary>
        public void Init()
        {
            if (InitializedFlag)
                return;
            DequantTables global = AstcTables.G_DEQUANT_TABLES;
            for (int i = 0; i < _weights.Length; i++)
                _weights[i].CopyFrom(global._weights[i]);
            for (int i = 0; i < _endpoints.Length; i++)
                _endpoints[i].CopyFrom(global._endpoints[i]);
            InitializedFlag = true;
        }

        /// <summary>Element-wise equality comparison across all weight &amp; endpoint tables and <see cref="InitializedFlag"/>.</summary>
        public bool ContentEquals(DequantTables? other)
        {
            if (other is null || InitializedFlag != other.InitializedFlag)
                return false;
            for (int i = 0; i < _weights.Length; i++)
            {
                if (!_weights[i].ContentEquals(other._weights[i]))
                    return false;
            }
            for (int i = 0; i < _endpoints.Length; i++)
            {
                if (!_endpoints[i].ContentEquals(other._endpoints[i]))
                    return false;
            }
            return true;
        }
    }

    /// <summary>
    /// Static lookup tables, BISE dequantization / quantization helpers, and lazy global <see cref="G_DEQUANT_TABLES"/>.
    /// C++: <c>transcoder/basisu_astc_helpers.h</c> | Rust: <c>astc_helpers/tables.rs</c>
    /// </summary>
    public static class AstcTables
    {
        internal static readonly (byte Width, byte Height)[] s_astcBlockSizes =
        {
            (4, 4),
            (5, 4),
            (5, 5),
            (6, 5),
            (6, 6),
            (8, 5),
            (8, 6),
            (10, 5),
            (10, 6),
            (8, 8),
            (10, 8),
            (10, 10),
            (12, 10),
            (12, 12),
        };

        /// <summary>
        /// The 14 ASTC block sizes <c>(Width, Height)</c>, ordered by texel count. CRC-32 0x3836996C.
        /// C++: <c>astc_helpers::g_astc_block_sizes</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>G_ASTC_BLOCK_SIZES</c>
        /// </summary>
        public static ReadOnlySpan<(byte Width, byte Height)> G_ASTC_BLOCK_SIZES => s_astcBlockSizes;

        internal static readonly (sbyte Bits, sbyte Trits, sbyte Quints)[] s_iseRangeTable =
        {
            (1, 0, 0), // 0..1    range 0
            (0, 1, 0), // 0..2    range 1
            (2, 0, 0), // 0..3    range 2
            (0, 0, 1), // 0..4    range 3
            (1, 1, 0), // 0..5    range 4, min endpoint range
            (3, 0, 0), // 0..7    range 5
            (1, 0, 1), // 0..9    range 6
            (2, 1, 0), // 0..11   range 7
            (4, 0, 0), // 0..15   range 8
            (2, 0, 1), // 0..19   range 9
            (3, 1, 0), // 0..23   range 10
            (5, 0, 0), // 0..31   range 11, max weight range
            (3, 0, 1), // 0..39   range 12
            (4, 1, 0), // 0..47   range 13
            (6, 0, 0), // 0..63   range 14
            (4, 0, 1), // 0..79   range 15
            (5, 1, 0), // 0..95   range 16
            (7, 0, 0), // 0..127  range 17
            (5, 0, 1), // 0..159  range 18
            (6, 1, 0), // 0..191  range 19
            (8, 0, 0), // 0..255  range 20
        };

        /// <summary>
        /// The ISE range table: <c>(Bits (0..=8), Trits (0/1), Quints (0/1))</c> per range 0..=20. CRC-32 0x23A59725.
        /// C++: <c>astc_helpers::g_ise_range_table</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>G_ISE_RANGE_TABLE</c>
        /// </summary>
        public static ReadOnlySpan<(sbyte Bits, sbyte Trits, sbyte Quints)> G_ISE_RANGE_TABLE => s_iseRangeTable;

        internal static readonly ushort[] s_biseLevels =
        {
            2, 3, 4, 5, 6, 8, 10, 12, 16, 20, 24, 32, 40, 48, 64, 80, 96, 128, 160, 192, 256,
        };

        /// <summary>
        /// Number of levels per ISE range. CRC-32 0x38A7C66C (u16 little endian).
        /// C++: <c>astc_helpers::g_bise_levels</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>G_BISE_LEVELS</c>
        /// </summary>
        public static ReadOnlySpan<ushort> G_BISE_LEVELS => s_biseLevels;

        internal static readonly byte[] s_astcQuintEncode =
        {
            0, 1, 2, 3, 4, 8, 9, 10, 11, 12, 16, 17, 18, 19, 20, 24, 25, 26, 27, 28,
            5, 13, 21, 29, 6, 32, 33, 34, 35, 36, 40, 41, 42, 43, 44, 48, 49, 50, 51, 52,
            56, 57, 58, 59, 60, 37, 45, 53, 61, 14, 64, 65, 66, 67, 68, 72, 73, 74, 75, 76,
            80, 81, 82, 83, 84, 88, 89, 90, 91, 92, 69, 77, 85, 93, 22, 96, 97, 98, 99, 100,
            104, 105, 106, 107, 108, 112, 113, 114, 115, 116, 120, 121, 122, 123, 124, 101, 109, 117, 125, 30,
            102, 103, 70, 71, 38, 110, 111, 78, 79, 46, 118, 119, 86, 87, 54, 126, 127, 94, 95, 62,
            39, 47, 55, 63, 7,
        };

        /// <summary>
        /// Quint tuple index <c>q0 + 5*q1 + 25*q2</c> -&gt; canonical 7-bit quint code. CRC-32 0xA1C29B4B.
        /// C++: <c>astc_helpers::g_astc_quint_encode</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>G_ASTC_QUINT_ENCODE</c>
        /// </summary>
        public static ReadOnlySpan<byte> G_ASTC_QUINT_ENCODE => s_astcQuintEncode;

        internal static readonly byte[] s_astcTritEncode =
        {
            0, 1, 2, 4, 5, 6, 8, 9, 10, 16, 17, 18, 20, 21, 22, 24, 25, 26, 3, 7,
            11, 19, 23, 27, 12, 13, 14, 32, 33, 34, 36, 37, 38, 40, 41, 42, 48, 49, 50, 52,
            53, 54, 56, 57, 58, 35, 39, 43, 51, 55, 59, 44, 45, 46, 64, 65, 66, 68, 69, 70,
            72, 73, 74, 80, 81, 82, 84, 85, 86, 88, 89, 90, 67, 71, 75, 83, 87, 91, 76, 77,
            78, 128, 129, 130, 132, 133, 134, 136, 137, 138, 144, 145, 146, 148, 149, 150, 152, 153, 154, 131,
            135, 139, 147, 151, 155, 140, 141, 142, 160, 161, 162, 164, 165, 166, 168, 169, 170, 176, 177, 178,
            180, 181, 182, 184, 185, 186, 163, 167, 171, 179, 183, 187, 172, 173, 174, 192, 193, 194, 196, 197,
            198, 200, 201, 202, 208, 209, 210, 212, 213, 214, 216, 217, 218, 195, 199, 203, 211, 215, 219, 204,
            205, 206, 96, 97, 98, 100, 101, 102, 104, 105, 106, 112, 113, 114, 116, 117, 118, 120, 121, 122,
            99, 103, 107, 115, 119, 123, 108, 109, 110, 224, 225, 226, 228, 229, 230, 232, 233, 234, 240, 241,
            242, 244, 245, 246, 248, 249, 250, 227, 231, 235, 243, 247, 251, 236, 237, 238, 28, 29, 30, 60,
            61, 62, 92, 93, 94, 156, 157, 158, 188, 189, 190, 220, 221, 222, 31, 63, 95, 159, 191, 223,
            124, 125, 126,
        };

        /// <summary>
        /// Trit tuple index <c>t0 + 3*t1 + 9*t2 + 27*t3 + 81*t4</c> -&gt; canonical 8-bit trit code. CRC-32 0xEAF2C942.
        /// C++: <c>astc_helpers::g_astc_trit_encode</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>G_ASTC_TRIT_ENCODE</c>
        /// </summary>
        public static ReadOnlySpan<byte> G_ASTC_TRIT_ENCODE => s_astcTritEncode;

        private static readonly byte[,] s_tritDecode2d =
        {
            { 0, 0, 0, 0, 0 }, { 1, 0, 0, 0, 0 }, { 2, 0, 0, 0, 0 }, { 0, 0, 2, 0, 0 }, { 0, 1, 0, 0, 0 }, { 1, 1, 0, 0, 0 }, { 2, 1, 0, 0, 0 }, { 1, 0, 2, 0, 0 },
            { 0, 2, 0, 0, 0 }, { 1, 2, 0, 0, 0 }, { 2, 2, 0, 0, 0 }, { 2, 0, 2, 0, 0 }, { 0, 2, 2, 0, 0 }, { 1, 2, 2, 0, 0 }, { 2, 2, 2, 0, 0 }, { 2, 0, 2, 0, 0 },
            { 0, 0, 1, 0, 0 }, { 1, 0, 1, 0, 0 }, { 2, 0, 1, 0, 0 }, { 0, 1, 2, 0, 0 }, { 0, 1, 1, 0, 0 }, { 1, 1, 1, 0, 0 }, { 2, 1, 1, 0, 0 }, { 1, 1, 2, 0, 0 },
            { 0, 2, 1, 0, 0 }, { 1, 2, 1, 0, 0 }, { 2, 2, 1, 0, 0 }, { 2, 1, 2, 0, 0 }, { 0, 0, 0, 2, 2 }, { 1, 0, 0, 2, 2 }, { 2, 0, 0, 2, 2 }, { 0, 0, 2, 2, 2 },
            { 0, 0, 0, 1, 0 }, { 1, 0, 0, 1, 0 }, { 2, 0, 0, 1, 0 }, { 0, 0, 2, 1, 0 }, { 0, 1, 0, 1, 0 }, { 1, 1, 0, 1, 0 }, { 2, 1, 0, 1, 0 }, { 1, 0, 2, 1, 0 },
            { 0, 2, 0, 1, 0 }, { 1, 2, 0, 1, 0 }, { 2, 2, 0, 1, 0 }, { 2, 0, 2, 1, 0 }, { 0, 2, 2, 1, 0 }, { 1, 2, 2, 1, 0 }, { 2, 2, 2, 1, 0 }, { 2, 0, 2, 1, 0 },
            { 0, 0, 1, 1, 0 }, { 1, 0, 1, 1, 0 }, { 2, 0, 1, 1, 0 }, { 0, 1, 2, 1, 0 }, { 0, 1, 1, 1, 0 }, { 1, 1, 1, 1, 0 }, { 2, 1, 1, 1, 0 }, { 1, 1, 2, 1, 0 },
            { 0, 2, 1, 1, 0 }, { 1, 2, 1, 1, 0 }, { 2, 2, 1, 1, 0 }, { 2, 1, 2, 1, 0 }, { 0, 1, 0, 2, 2 }, { 1, 1, 0, 2, 2 }, { 2, 1, 0, 2, 2 }, { 1, 0, 2, 2, 2 },
            { 0, 0, 0, 2, 0 }, { 1, 0, 0, 2, 0 }, { 2, 0, 0, 2, 0 }, { 0, 0, 2, 2, 0 }, { 0, 1, 0, 2, 0 }, { 1, 1, 0, 2, 0 }, { 2, 1, 0, 2, 0 }, { 1, 0, 2, 2, 0 },
            { 0, 2, 0, 2, 0 }, { 1, 2, 0, 2, 0 }, { 2, 2, 0, 2, 0 }, { 2, 0, 2, 2, 0 }, { 0, 2, 2, 2, 0 }, { 1, 2, 2, 2, 0 }, { 2, 2, 2, 2, 0 }, { 2, 0, 2, 2, 0 },
            { 0, 0, 1, 2, 0 }, { 1, 0, 1, 2, 0 }, { 2, 0, 1, 2, 0 }, { 0, 1, 2, 2, 0 }, { 0, 1, 1, 2, 0 }, { 1, 1, 1, 2, 0 }, { 2, 1, 1, 2, 0 }, { 1, 1, 2, 2, 0 },
            { 0, 2, 1, 2, 0 }, { 1, 2, 1, 2, 0 }, { 2, 2, 1, 2, 0 }, { 2, 1, 2, 2, 0 }, { 0, 2, 0, 2, 2 }, { 1, 2, 0, 2, 2 }, { 2, 2, 0, 2, 2 }, { 2, 0, 2, 2, 2 },
            { 0, 0, 0, 0, 2 }, { 1, 0, 0, 0, 2 }, { 2, 0, 0, 0, 2 }, { 0, 0, 2, 0, 2 }, { 0, 1, 0, 0, 2 }, { 1, 1, 0, 0, 2 }, { 2, 1, 0, 0, 2 }, { 1, 0, 2, 0, 2 },
            { 0, 2, 0, 0, 2 }, { 1, 2, 0, 0, 2 }, { 2, 2, 0, 0, 2 }, { 2, 0, 2, 0, 2 }, { 0, 2, 2, 0, 2 }, { 1, 2, 2, 0, 2 }, { 2, 2, 2, 0, 2 }, { 2, 0, 2, 0, 2 },
            { 0, 0, 1, 0, 2 }, { 1, 0, 1, 0, 2 }, { 2, 0, 1, 0, 2 }, { 0, 1, 2, 0, 2 }, { 0, 1, 1, 0, 2 }, { 1, 1, 1, 0, 2 }, { 2, 1, 1, 0, 2 }, { 1, 1, 2, 0, 2 },
            { 0, 2, 1, 0, 2 }, { 1, 2, 1, 0, 2 }, { 2, 2, 1, 0, 2 }, { 2, 1, 2, 0, 2 }, { 0, 2, 2, 2, 2 }, { 1, 2, 2, 2, 2 }, { 2, 2, 2, 2, 2 }, { 2, 0, 2, 2, 2 },
            { 0, 0, 0, 0, 1 }, { 1, 0, 0, 0, 1 }, { 2, 0, 0, 0, 1 }, { 0, 0, 2, 0, 1 }, { 0, 1, 0, 0, 1 }, { 1, 1, 0, 0, 1 }, { 2, 1, 0, 0, 1 }, { 1, 0, 2, 0, 1 },
            { 0, 2, 0, 0, 1 }, { 1, 2, 0, 0, 1 }, { 2, 2, 0, 0, 1 }, { 2, 0, 2, 0, 1 }, { 0, 2, 2, 0, 1 }, { 1, 2, 2, 0, 1 }, { 2, 2, 2, 0, 1 }, { 2, 0, 2, 0, 1 },
            { 0, 0, 1, 0, 1 }, { 1, 0, 1, 0, 1 }, { 2, 0, 1, 0, 1 }, { 0, 1, 2, 0, 1 }, { 0, 1, 1, 0, 1 }, { 1, 1, 1, 0, 1 }, { 2, 1, 1, 0, 1 }, { 1, 1, 2, 0, 1 },
            { 0, 2, 1, 0, 1 }, { 1, 2, 1, 0, 1 }, { 2, 2, 1, 0, 1 }, { 2, 1, 2, 0, 1 }, { 0, 0, 1, 2, 2 }, { 1, 0, 1, 2, 2 }, { 2, 0, 1, 2, 2 }, { 0, 1, 2, 2, 2 },
            { 0, 0, 0, 1, 1 }, { 1, 0, 0, 1, 1 }, { 2, 0, 0, 1, 1 }, { 0, 0, 2, 1, 1 }, { 0, 1, 0, 1, 1 }, { 1, 1, 0, 1, 1 }, { 2, 1, 0, 1, 1 }, { 1, 0, 2, 1, 1 },
            { 0, 2, 0, 1, 1 }, { 1, 2, 0, 1, 1 }, { 2, 2, 0, 1, 1 }, { 2, 0, 2, 1, 1 }, { 0, 2, 2, 1, 1 }, { 1, 2, 2, 1, 1 }, { 2, 2, 2, 1, 1 }, { 2, 0, 2, 1, 1 },
            { 0, 0, 1, 1, 1 }, { 1, 0, 1, 1, 1 }, { 2, 0, 1, 1, 1 }, { 0, 1, 2, 1, 1 }, { 0, 1, 1, 1, 1 }, { 1, 1, 1, 1, 1 }, { 2, 1, 1, 1, 1 }, { 1, 1, 2, 1, 1 },
            { 0, 2, 1, 1, 1 }, { 1, 2, 1, 1, 1 }, { 2, 2, 1, 1, 1 }, { 2, 1, 2, 1, 1 }, { 0, 1, 1, 2, 2 }, { 1, 1, 1, 2, 2 }, { 2, 1, 1, 2, 2 }, { 1, 1, 2, 2, 2 },
            { 0, 0, 0, 2, 1 }, { 1, 0, 0, 2, 1 }, { 2, 0, 0, 2, 1 }, { 0, 0, 2, 2, 1 }, { 0, 1, 0, 2, 1 }, { 1, 1, 0, 2, 1 }, { 2, 1, 0, 2, 1 }, { 1, 0, 2, 2, 1 },
            { 0, 2, 0, 2, 1 }, { 1, 2, 0, 2, 1 }, { 2, 2, 0, 2, 1 }, { 2, 0, 2, 2, 1 }, { 0, 2, 2, 2, 1 }, { 1, 2, 2, 2, 1 }, { 2, 2, 2, 2, 1 }, { 2, 0, 2, 2, 1 },
            { 0, 0, 1, 2, 1 }, { 1, 0, 1, 2, 1 }, { 2, 0, 1, 2, 1 }, { 0, 1, 2, 2, 1 }, { 0, 1, 1, 2, 1 }, { 1, 1, 1, 2, 1 }, { 2, 1, 1, 2, 1 }, { 1, 1, 2, 2, 1 },
            { 0, 2, 1, 2, 1 }, { 1, 2, 1, 2, 1 }, { 2, 2, 1, 2, 1 }, { 2, 1, 2, 2, 1 }, { 0, 2, 1, 2, 2 }, { 1, 2, 1, 2, 2 }, { 2, 2, 1, 2, 2 }, { 2, 1, 2, 2, 2 },
            { 0, 0, 0, 1, 2 }, { 1, 0, 0, 1, 2 }, { 2, 0, 0, 1, 2 }, { 0, 0, 2, 1, 2 }, { 0, 1, 0, 1, 2 }, { 1, 1, 0, 1, 2 }, { 2, 1, 0, 1, 2 }, { 1, 0, 2, 1, 2 },
            { 0, 2, 0, 1, 2 }, { 1, 2, 0, 1, 2 }, { 2, 2, 0, 1, 2 }, { 2, 0, 2, 1, 2 }, { 0, 2, 2, 1, 2 }, { 1, 2, 2, 1, 2 }, { 2, 2, 2, 1, 2 }, { 2, 0, 2, 1, 2 },
            { 0, 0, 1, 1, 2 }, { 1, 0, 1, 1, 2 }, { 2, 0, 1, 1, 2 }, { 0, 1, 2, 1, 2 }, { 0, 1, 1, 1, 2 }, { 1, 1, 1, 1, 2 }, { 2, 1, 1, 1, 2 }, { 1, 1, 2, 1, 2 },
            { 0, 2, 1, 1, 2 }, { 1, 2, 1, 1, 2 }, { 2, 2, 1, 1, 2 }, { 2, 1, 2, 1, 2 }, { 0, 2, 2, 2, 2 }, { 1, 2, 2, 2, 2 }, { 2, 2, 2, 2, 2 }, { 2, 1, 2, 2, 2 },
        };

        private static readonly byte[,] s_quintDecode2d =
        {
            { 0, 0, 0 }, { 1, 0, 0 }, { 2, 0, 0 }, { 3, 0, 0 }, { 4, 0, 0 }, { 0, 4, 0 }, { 4, 4, 0 }, { 4, 4, 4 },
            { 0, 1, 0 }, { 1, 1, 0 }, { 2, 1, 0 }, { 3, 1, 0 }, { 4, 1, 0 }, { 1, 4, 0 }, { 4, 4, 1 }, { 4, 4, 4 },
            { 0, 2, 0 }, { 1, 2, 0 }, { 2, 2, 0 }, { 3, 2, 0 }, { 4, 2, 0 }, { 2, 4, 0 }, { 4, 4, 2 }, { 4, 4, 4 },
            { 0, 3, 0 }, { 1, 3, 0 }, { 2, 3, 0 }, { 3, 3, 0 }, { 4, 3, 0 }, { 3, 4, 0 }, { 4, 4, 3 }, { 4, 4, 4 },
            { 0, 0, 1 }, { 1, 0, 1 }, { 2, 0, 1 }, { 3, 0, 1 }, { 4, 0, 1 }, { 0, 4, 1 }, { 4, 0, 4 }, { 0, 4, 4 },
            { 0, 1, 1 }, { 1, 1, 1 }, { 2, 1, 1 }, { 3, 1, 1 }, { 4, 1, 1 }, { 1, 4, 1 }, { 4, 1, 4 }, { 1, 4, 4 },
            { 0, 2, 1 }, { 1, 2, 1 }, { 2, 2, 1 }, { 3, 2, 1 }, { 4, 2, 1 }, { 2, 4, 1 }, { 4, 2, 4 }, { 2, 4, 4 },
            { 0, 3, 1 }, { 1, 3, 1 }, { 2, 3, 1 }, { 3, 3, 1 }, { 4, 3, 1 }, { 3, 4, 1 }, { 4, 3, 4 }, { 3, 4, 4 },
            { 0, 0, 2 }, { 1, 0, 2 }, { 2, 0, 2 }, { 3, 0, 2 }, { 4, 0, 2 }, { 0, 4, 2 }, { 2, 0, 4 }, { 3, 0, 4 },
            { 0, 1, 2 }, { 1, 1, 2 }, { 2, 1, 2 }, { 3, 1, 2 }, { 4, 1, 2 }, { 1, 4, 2 }, { 2, 1, 4 }, { 3, 1, 4 },
            { 0, 2, 2 }, { 1, 2, 2 }, { 2, 2, 2 }, { 3, 2, 2 }, { 4, 2, 2 }, { 2, 4, 2 }, { 2, 2, 4 }, { 3, 2, 4 },
            { 0, 3, 2 }, { 1, 3, 2 }, { 2, 3, 2 }, { 3, 3, 2 }, { 4, 3, 2 }, { 3, 4, 2 }, { 2, 3, 4 }, { 3, 3, 4 },
            { 0, 0, 3 }, { 1, 0, 3 }, { 2, 0, 3 }, { 3, 0, 3 }, { 4, 0, 3 }, { 0, 4, 3 }, { 0, 0, 4 }, { 1, 0, 4 },
            { 0, 1, 3 }, { 1, 1, 3 }, { 2, 1, 3 }, { 3, 1, 3 }, { 4, 1, 3 }, { 1, 4, 3 }, { 0, 1, 4 }, { 1, 1, 4 },
            { 0, 2, 3 }, { 1, 2, 3 }, { 2, 2, 3 }, { 3, 2, 3 }, { 4, 2, 3 }, { 2, 4, 3 }, { 0, 2, 4 }, { 1, 2, 4 },
            { 0, 3, 3 }, { 1, 3, 3 }, { 2, 3, 3 }, { 3, 3, 3 }, { 4, 3, 3 }, { 3, 4, 3 }, { 0, 3, 4 }, { 1, 3, 4 },
        };

        internal static readonly byte[] s_tritDecode = Flatten2D(s_tritDecode2d);
        internal static readonly byte[] s_quintDecode = Flatten2D(s_quintDecode2d);

        private static byte[] Flatten2D(byte[,] src)
        {
            int rows = src.GetLength(0);
            int cols = src.GetLength(1);
            byte[] flat = new byte[rows * cols];
            int k = 0;
            for (int r = 0; r < rows; r++)
                for (int c = 0; c < cols; c++)
                    flat[k++] = src[r, c];
            return flat;
        }

        /// <summary>
        /// Flattened 256 x 5 trit decode table: entry <c>code * 5 + i</c> is trit <c>i</c> of 8-bit <c>code</c>. CRC-32 0x8D5079DA.
        /// C++: <c>astc_helpers::s_trit_decode</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>S_TRIT_DECODE</c>
        /// </summary>
        public static ReadOnlySpan<byte> S_TRIT_DECODE => s_tritDecode;

        /// <summary>Returns the 5 decoded trits <c>(t0..t4)</c> for 8-bit trit <paramref name="code"/> (0..255).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static ReadOnlySpan<byte> GetTritDecode(int code) => s_tritDecode.AsSpan(code * 5, 5);

        /// <summary>
        /// Flattened 128 x 3 quint decode table: entry <c>code * 3 + i</c> is quint <c>i</c> of 7-bit <c>code</c>. CRC-32 0x13956C35.
        /// C++: <c>astc_helpers::s_quint_decode</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>S_QUINT_DECODE</c>
        /// </summary>
        public static ReadOnlySpan<byte> S_QUINT_DECODE => s_quintDecode;

        /// <summary>Returns the 3 decoded quints <c>(q0..q2)</c> for 7-bit quint <paramref name="code"/> (0..127).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static ReadOnlySpan<byte> GetQuintDecode(int code) => s_quintDecode.AsSpan(code * 3, 3);

        /// <summary>C++: <c>C_vals</c> in <c>dequant_bise_endpoint</c> (basisu_astc_helpers.h) | Rust: <c>DEQUANT_BISE_ENDPOINT_C_VALS</c>.</summary>
        private static readonly byte[] DEQUANT_BISE_ENDPOINT_C_VALS = { 204, 113, 93, 54, 44, 26, 22, 13, 11, 6, 5 };

        /// <summary>C++: <c>s_tab_0_2</c> in <c>dequant_bise_weight</c> (basisu_astc_helpers.h) | Rust: <c>DEQUANT_BISE_WEIGHT_TAB_0_2</c>.</summary>
        private static readonly byte[] DEQUANT_BISE_WEIGHT_TAB_0_2 = { 0, 32, 63 };

        /// <summary>C++: <c>s_tab_0_4</c> in <c>dequant_bise_weight</c> (basisu_astc_helpers.h) | Rust: <c>DEQUANT_BISE_WEIGHT_TAB_0_4</c>.</summary>
        private static readonly byte[] DEQUANT_BISE_WEIGHT_TAB_0_4 = { 0, 16, 32, 47, 63 };

        /// <summary>C++: <c>C_table</c> in <c>dequant_bise_weight</c> (basisu_astc_helpers.h) | Rust: <c>DEQUANT_BISE_WEIGHT_C_TABLE</c>.</summary>
        private static readonly uint[] DEQUANT_BISE_WEIGHT_C_TABLE = { 50, 28, 23, 13, 11 };

        /// <summary>
        /// Thread-safe, lock-free lazy global read-only dequant tables (all 12 weight ranges and 17 endpoint ranges).
        /// C++: <c>astc_helpers::g_dequant_tables</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>G_DEQUANT_TABLES</c>
        /// </summary>
        public static DequantTables G_DEQUANT_TABLES => DequantTablesHolder.Instance;

        private static class DequantTablesHolder
        {
            internal static readonly DequantTables Instance = BuildGlobalDequantTables();
        }

        private static DequantTables BuildGlobalDequantTables()
        {
            DetOps.EnsureFpEnvironmentChecked();
            var tables = new DequantTables(isReadOnly: true);
            for (uint r = AstcConstants.FIRST_VALID_WEIGHT_ISE_RANGE; r <= AstcConstants.LAST_VALID_WEIGHT_ISE_RANGE; r++)
            {
                uint numLevels = AstcConstants.GetIseLevels(r)!.Value;
                DequantTable tab = tables._weights[(int)(r - AstcConstants.FIRST_VALID_WEIGHT_ISE_RANGE)];
                tab.InitInternal(true, numLevels);
                CreateQuantTablesQuiet(tab._valToIse, tab._iseToVal, tab._iseToRank, tab._rankToIse, r, true);
            }
            for (uint r = AstcConstants.FIRST_VALID_ENDPOINT_ISE_RANGE; r <= AstcConstants.LAST_VALID_ENDPOINT_ISE_RANGE; r++)
            {
                uint numLevels = AstcConstants.GetIseLevels(r)!.Value;
                DequantTable tab = tables._endpoints[(int)(r - AstcConstants.FIRST_VALID_ENDPOINT_ISE_RANGE)];
                tab.InitInternal(false, numLevels);
                CreateQuantTablesQuiet(tab._valToIse, tab._iseToVal, tab._iseToRank, tab._rankToIse, r, false);
            }
            tables.InitializedFlag = true;
            return tables;
        }

        /// <summary>
        /// Ensures <see cref="G_DEQUANT_TABLES"/> and <see cref="Partition.TexelPartitions"/> are initialized,
        /// and runs the once-per-process IEEE-754 FP determinism check (<see cref="DetOps.EnsureFpEnvironmentChecked"/>).
        /// C++: <c>astc_helpers::init_tables</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>init_tables</c>
        /// </summary>
        public static void InitTables()
        {
            DetOps.EnsureFpEnvironmentChecked();
            _ = G_DEQUANT_TABLES;
            Partition.PrecomputeTexelPartitions();
        }

        /// <summary>
        /// Replicates the <paramref name="numSrcBits"/>-bit pattern <paramref name="src"/> MSB-first into <paramref name="numDstBits"/> bits.
        /// C++: <c>astc_helpers::bit_replication_scale</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>bit_replication_scale</c>
        /// </summary>
        internal static uint? BitReplicationScale(uint src, int numSrcBits, int numDstBits)
        {
            if (numSrcBits < 1)
                return null;
            long ns = numSrcBits;
            uint dst = 0u;
            long shift = (long)numDstBits - ns;
            while (shift > -ns)
            {
                if (shift >= 32L || shift <= -32L)
                    return null;
                dst |= shift >= 0L ? (src << (int)shift) : (src >> (int)(-shift));
                shift -= ns;
            }
            return dst;
        }

        /// <summary>
        /// Dequantizes ISE symbol <paramref name="val"/> of endpoint ISE range <paramref name="iseRange"/> (4..=20) to 0..=255.
        /// Returns <c>null</c> for an invalid range or <c>val &gt;= levels</c>.
        /// C++: <c>astc_helpers::dequant_bise_endpoint</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>dequant_bise_endpoint</c>
        /// </summary>
        public static uint? DequantBiseEndpoint(uint val, uint iseRange)
        {
            if (iseRange < AstcConstants.FIRST_VALID_ENDPOINT_ISE_RANGE || iseRange > AstcConstants.LAST_VALID_ENDPOINT_ISE_RANGE)
                return null;
            uint? levelsOpt = AstcConstants.GetIseLevels(iseRange);
            if (!levelsOpt.HasValue || val >= levelsOpt.Value)
                return null;

            switch (iseRange)
            {
                case 5: return BitReplicationScale(val, 3, 8);
                case 8: return BitReplicationScale(val, 4, 8);
                case 11: return BitReplicationScale(val, 5, 8);
                case 14: return BitReplicationScale(val, 6, 8);
                case 17: return BitReplicationScale(val, 7, 8);
                case 20: return val;
                default:
                {
                    uint numBits = (uint)s_iseRangeTable[(int)iseRange].Bits;
                    uint numQuints = (uint)s_iseRangeTable[(int)iseRange].Quints;
                    int rangeIndex = (int)(numBits * 2u + (numQuints != 0u ? 1u : 0u)) - 2;
                    if (rangeIndex < 0 || rangeIndex > 10)
                        return null;

                    uint bits = val & ((1u << (int)numBits) - 1u);
                    uint tval = val >> (int)numBits;
                    uint a = bits & 1u;
                    uint b = (bits >> 1) & 1u;
                    uint c = (bits >> 2) & 1u;
                    uint d = (bits >> 3) & 1u;
                    uint e = (bits >> 4) & 1u;
                    uint f = (bits >> 5) & 1u;
                    uint bigA = a != 0u ? 511u : 0u;
                    uint bigB;
                    switch (rangeIndex)
                    {
                        case 2: bigB = (b << 1) | (b << 2) | (b << 4) | (b << 8); break;
                        case 3: bigB = (b << 2) | (b << 3) | (b << 8); break;
                        case 4: bigB = b | (c << 1) | (b << 2) | (c << 3) | (b << 7) | (c << 8); break;
                        case 5: bigB = c | (b << 1) | (c << 2) | (b << 7) | (c << 8); break;
                        case 6: bigB = b | (c << 1) | (d << 2) | (b << 6) | (c << 7) | (d << 8); break;
                        case 7: bigB = c | (d << 1) | (b << 6) | (c << 7) | (d << 8); break;
                        case 8: bigB = d | (e << 1) | (b << 5) | (c << 6) | (d << 7) | (e << 8); break;
                        case 9: bigB = e | (b << 5) | (c << 6) | (d << 7) | (e << 8); break;
                        case 10: bigB = f | (b << 4) | (c << 5) | (d << 6) | (e << 7) | (f << 8); break;
                        default: bigB = 0u; break;
                    }
                    uint bigC = DEQUANT_BISE_ENDPOINT_C_VALS[rangeIndex];
                    uint u = tval * bigC + bigB;
                    u ^= bigA;
                    u = (bigA & 0x80u) | (u >> 2);
                    return u;
                }
            }
        }

        /// <summary>
        /// Dequantizes ISE symbol <paramref name="val"/> of weight ISE range <paramref name="iseRange"/> (0..=11) to 0..=64.
        /// Returns <c>null</c> for an invalid range or <c>val &gt;= levels</c>.
        /// C++: <c>astc_helpers::dequant_bise_weight</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>dequant_bise_weight</c>
        /// </summary>
        public static uint? DequantBiseWeight(uint val, uint iseRange)
        {
            if (iseRange > AstcConstants.LAST_VALID_WEIGHT_ISE_RANGE)
                return null;
            uint? levelsOpt = AstcConstants.GetIseLevels(iseRange);
            if (!levelsOpt.HasValue || val >= levelsOpt.Value)
                return null;

            uint u;
            switch (iseRange)
            {
                case 0:
                    u = val != 0u ? 63u : 0u;
                    break;
                case 1:
                    u = DEQUANT_BISE_WEIGHT_TAB_0_2[(int)val];
                    break;
                case 2:
                {
                    uint? v = BitReplicationScale(val, 2, 6);
                    if (!v.HasValue) return null;
                    u = v.Value;
                    break;
                }
                case 3:
                    u = DEQUANT_BISE_WEIGHT_TAB_0_4[(int)val];
                    break;
                case 5:
                {
                    uint? v = BitReplicationScale(val, 3, 6);
                    if (!v.HasValue) return null;
                    u = v.Value;
                    break;
                }
                case 8:
                {
                    uint? v = BitReplicationScale(val, 4, 6);
                    if (!v.HasValue) return null;
                    u = v.Value;
                    break;
                }
                case 11:
                {
                    uint? v = BitReplicationScale(val, 5, 6);
                    if (!v.HasValue) return null;
                    u = v.Value;
                    break;
                }
                default:
                {
                    uint numBits = (uint)s_iseRangeTable[(int)iseRange].Bits;
                    uint numQuints = (uint)s_iseRangeTable[(int)iseRange].Quints;
                    uint rangeIndex = numBits * 2u + (numQuints != 0u ? 1u : 0u);
                    if (rangeIndex < 2u || rangeIndex > 6u)
                        return null;

                    uint bits = val & ((1u << (int)numBits) - 1u);
                    uint bigD = val >> (int)numBits;
                    uint a = bits & 1u;
                    uint b = (bits >> 1) & 1u;
                    uint c = (bits >> 2) & 1u;
                    uint bigA = a == 0u ? 0u : 0x7Fu;
                    uint bigB;
                    if (rangeIndex == 4u)
                        bigB = (b << 6) | (b << 2) | b;
                    else if (rangeIndex == 5u)
                        bigB = (b << 6) | (b << 1);
                    else if (rangeIndex == 6u)
                        bigB = (c << 6) | (b << 5) | (c << 1) | b;
                    else
                        bigB = 0u;

                    uint bigC = DEQUANT_BISE_WEIGHT_C_TABLE[(int)(rangeIndex - 2u)];
                    u = bigD * bigC + bigB;
                    u ^= bigA;
                    u = (bigA & 0x20u) | (u >> 2);
                    break;
                }
            }

            return u > 32u ? u + 1u : u;
        }

        private static uint? FindNearest(int v, uint iseRange, bool weight)
        {
            uint? totalLevelsOpt = AstcConstants.GetIseLevels(iseRange);
            if (!totalLevelsOpt.HasValue)
                return null;
            uint totalLevels = totalLevelsOpt.Value;
            long bestE = long.MaxValue;
            uint bestIndex = 0u;
            for (uint i = 0u; i < totalLevels; i++)
            {
                uint? qv = weight ? DequantBiseWeight(i, iseRange) : DequantBiseEndpoint(i, iseRange);
                if (!qv.HasValue)
                    return null;
                long diff = (long)v - (long)qv.Value;
                long e = diff < 0L ? -diff : diff;
                if (e < bestE)
                {
                    bestE = e;
                    bestIndex = i;
                    if (bestE == 0L)
                        break;
                }
            }
            return bestIndex;
        }

        /// <summary>
        /// The ISE symbol of endpoint range <paramref name="iseRange"/> (4..=20) nearest to <paramref name="v"/>.
        /// C++: <c>astc_helpers::find_nearest_bise_endpoint</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>find_nearest_bise_endpoint</c>
        /// </summary>
        public static uint? FindNearestBiseEndpoint(int v, uint iseRange)
        {
            if (iseRange < AstcConstants.FIRST_VALID_ENDPOINT_ISE_RANGE || iseRange > AstcConstants.LAST_VALID_ENDPOINT_ISE_RANGE)
                return null;
            return FindNearest(v, iseRange, false);
        }

        /// <summary>
        /// The ISE symbol of weight range <paramref name="iseRange"/> (0..=11) nearest to <paramref name="v"/>.
        /// C++: <c>astc_helpers::find_nearest_bise_weight</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>find_nearest_bise_weight</c>
        /// </summary>
        public static uint? FindNearestBiseWeight(int v, uint iseRange)
        {
            if (iseRange > AstcConstants.LAST_VALID_WEIGHT_ISE_RANGE)
                return null;
            return FindNearest(v, iseRange, true);
        }

        /// <summary>
        /// Fills any non-null subset of the four quantization tables of <paramref name="iseRange"/>.
        /// Debug builds assert on caller errors; data-driven callers use <see cref="CreateQuantTablesQuiet"/>.
        /// C++: <c>astc_helpers::create_quant_tables</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>create_quant_tables</c>
        /// </summary>
        public static AstcError CreateQuantTables(
            byte[]? valToIse,
            byte[]? iseToVal,
            byte[]? iseToRank,
            byte[]? rankToIse,
            uint iseRange,
            bool weightFlag)
        {
            AstcError r = CreateQuantTablesQuiet(valToIse, iseToVal, iseToRank, rankToIse, iseRange, weightFlag);
            AstcConstants.AssertNoCallerError(r, nameof(CreateQuantTables), _ => true);
            return r;
        }

        /// <summary>
        /// Non-asserting variant of <see cref="CreateQuantTables"/>.
        /// C++: <c>astc_helpers::create_quant_tables</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>create_quant_tables_quiet</c>
        /// </summary>
        public static AstcError CreateQuantTablesQuiet(
            byte[]? valToIse,
            byte[]? iseToVal,
            byte[]? iseToRank,
            byte[]? rankToIse,
            uint iseRange,
            bool weightFlag)
        {
            bool valid = weightFlag
                ? iseRange <= AstcConstants.LAST_VALID_WEIGHT_ISE_RANGE
                : (iseRange >= AstcConstants.FIRST_VALID_ENDPOINT_ISE_RANGE && iseRange <= AstcConstants.LAST_VALID_ENDPOINT_ISE_RANGE);

            uint? numLevelsOpt = AstcConstants.GetIseLevels(iseRange);
            if (!valid || !numLevelsOpt.HasValue)
                return AstcError.InvalidIseRange;

            int numLevels = (int)numLevelsOpt.Value;
            int numDequantVals = weightFlag ? (int)(AstcConstants.MAX_WEIGHT_INTERPOLANT_VALUE + 1u) : 256;

            if ((valToIse != null && valToIse.Length < numDequantVals)
                || (iseToVal != null && iseToVal.Length < numLevels)
                || (iseToRank != null && iseToRank.Length < numLevels)
                || (rankToIse != null && rankToIse.Length < numLevels))
            {
                return AstcError.BufferTooSmall;
            }

            for (int i = 0; i < numDequantVals; i++)
            {
                uint? biseIndexOpt = weightFlag
                    ? FindNearestBiseWeight(i, iseRange)
                    : FindNearestBiseEndpoint(i, iseRange);
                if (!biseIndexOpt.HasValue)
                    return AstcError.InvalidIseRange;
                uint biseIndex = biseIndexOpt.Value;
                if (biseIndex > 255u)
                    return AstcError.ValueOutOfRange;

                if (valToIse != null)
                    valToIse[i] = (byte)biseIndex;

                if (iseToVal != null)
                {
                    uint? dvOpt = weightFlag ? DequantBiseWeight(biseIndex, iseRange) : DequantBiseEndpoint(biseIndex, iseRange);
                    if (!dvOpt.HasValue || dvOpt.Value > 255u)
                        return AstcError.ValueOutOfRange;
                    iseToVal[(int)biseIndex] = (byte)dvOpt.Value;
                }
            }

            if (iseToRank == null && rankToIse == null)
                return AstcError.None;

            int trits = s_iseRangeTable[(int)iseRange].Trits;
            int quints = s_iseRangeTable[(int)iseRange].Quints;

            Span<uint> order = stackalloc uint[256];
            if (trits == 0 && quints == 0)
            {
                for (int i = 0; i < numLevels; i++)
                    order[i] = (uint)i;
            }
            else
            {
                // Distinct keys (dequant << 16) | symbol; deterministic insertion sort.
                for (int i = 0; i < numLevels; i++)
                {
                    uint? dvOpt = weightFlag ? DequantBiseWeight((uint)i, iseRange) : DequantBiseEndpoint((uint)i, iseRange);
                    if (!dvOpt.HasValue)
                        return AstcError.ValueOutOfRange;
                    uint key = (dvOpt.Value << 16) | (uint)i;
                    int j = i;
                    while (j > 0 && order[j - 1] > key)
                    {
                        order[j] = order[j - 1];
                        j--;
                    }
                    order[j] = key;
                }
            }

            for (int rank = 0; rank < numLevels; rank++)
            {
                uint iseVal = order[rank] & 0xFFu;
                if (iseToRank != null)
                    iseToRank[(int)iseVal] = (byte)rank;
                if (rankToIse != null)
                    rankToIse[rank] = (byte)iseVal;
            }

            return AstcError.None;
        }
    }
}
