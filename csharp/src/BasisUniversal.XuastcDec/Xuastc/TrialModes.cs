// TrialModes.cs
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

// C++: transcoder/basisu_transcoder.cpp (create_encoder_trial_modes_table, g_unique_to_seed_*, g_reuse_xy_deltas)
//      transcoder/basisu_transcoder_internal.h (trial_mode / grouped_trial_modes)
// Rust: rust/xuastc-dec/src/xuastc/trial_modes.rs

using System;
using System.Collections.Generic;
using System.Runtime.CompilerServices;
using System.Threading;
using BasisUniversal.AstcHelpers;

namespace BasisUniversal.XuastcDec.Xuastc
{
    /// <summary>
    /// One trial mode (an ASTC block configuration without endpoints, weights, and partition seed).
    /// C++: <c>astc_ldr_t::trial_mode</c> (basisu_transcoder_internal.h) | Rust: <c>TrialMode</c>
    /// </summary>
    public struct TrialMode : IEquatable<TrialMode>
    {
        /// <summary>Weight grid width (2..=block width). C++: <c>m_grid_width</c>.</summary>
        public uint GridWidth;
        /// <summary>Weight grid height. C++: <c>m_grid_height</c>.</summary>
        public uint GridHeight;
        /// <summary>Base CEM (one of <see cref="TrialModes.S_UNIQUE_LDR_INDEX_TO_ASTC_CEM"/>). C++: <c>m_cem</c>.</summary>
        public uint Cem;
        /// <summary>Dual plane channel, -1 = single plane. C++: <c>m_ccs_index</c>.</summary>
        public int CcsIndex;
        /// <summary>Endpoint ISE range (4..=20). C++: <c>m_endpoint_ise_range</c>.</summary>
        public uint EndpointIseRange;
        /// <summary>Weight ISE range (0..=11). C++: <c>m_weight_ise_range</c>.</summary>
        public uint WeightIseRange;
        /// <summary>Partitions (1..=3). C++: <c>m_num_parts</c>.</summary>
        public uint NumParts;

        /// <inheritdoc />
        public readonly bool Equals(TrialMode other) =>
            GridWidth == other.GridWidth
            && GridHeight == other.GridHeight
            && Cem == other.Cem
            && CcsIndex == other.CcsIndex
            && EndpointIseRange == other.EndpointIseRange
            && WeightIseRange == other.WeightIseRange
            && NumParts == other.NumParts;

        /// <inheritdoc />
        public override readonly bool Equals(object? obj) => obj is TrialMode other && Equals(other);

        /// <inheritdoc />
        public override readonly int GetHashCode() =>
            HashCode.Combine(GridWidth, GridHeight, Cem, CcsIndex, EndpointIseRange, WeightIseRange, NumParts);

        /// <summary>Value equality.</summary>
        public static bool operator ==(TrialMode left, TrialMode right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(TrialMode left, TrialMode right) => !left.Equals(right);
    }

    /// <summary>
    /// Per-block-size XUASTC LDR trial modes, grouping tables, unique partition pattern lookups,
    /// endpoint reuse deltas, and block-decoder hash/context helpers.
    /// C++: <c>g_encoder_trial_modes[i]</c> + <c>g_grouped_encoder_trial_modes[i]</c> | Rust: <c>xuastc::trial_modes</c>
    /// </summary>
    public sealed class TrialModes
    {
        /// <summary><c>BU_TOTAL_ASTC_CFGS</c> (<c>basisu_astc_cfgs.inl</c>).</summary>
        public const int BU_TOTAL_ASTC_CFGS = 10_311;

        private const int CFG_PACK_EISE_BITS = 5;
        private const int CFG_PACK_WISE_BITS = 4;
        private const int CFG_PACK_CCS_BITS = 3;
        private const int CFG_PACK_SUBSETS_BITS = 2;
        private const int CFG_PACK_CEM_BITS = 3;
        private const int CFG_PACK_GRID_BITS = 7;

        /// <summary>The six base CEMs a trial mode can use. C++: <c>s_unique_ldr_index_to_astc_cem</c> (basisu_transcoder.cpp).</summary>
        internal static readonly uint[] S_UNIQUE_LDR_INDEX_TO_ASTC_CEM =
        {
            AstcConstants.CEM_LDR_LUM_DIRECT,
            AstcConstants.CEM_LDR_LUM_ALPHA_DIRECT,
            AstcConstants.CEM_LDR_RGB_BASE_SCALE,
            AstcConstants.CEM_LDR_RGB_DIRECT,
            AstcConstants.CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A,
            AstcConstants.CEM_LDR_RGBA_DIRECT,
        };

        /// <summary>Read-only view of the six base CEMs a trial mode can use.</summary>
        public static ReadOnlySpan<uint> UniqueLdrIndexToAstcCem => S_UNIQUE_LDR_INDEX_TO_ASTC_CEM;

        /// <summary><c>OTM_NUM_CEMS</c> (basisu_transcoder_internal.h): CEMs 0..=13.</summary>
        public const int OTM_NUM_CEMS = 14;
        /// <summary><c>OTM_NUM_SUBSETS</c>: 1..=3 subsets.</summary>
        public const int OTM_NUM_SUBSETS = 3;
        /// <summary><c>OTM_NUM_CCS</c>: CCS -1..=3.</summary>
        public const int OTM_NUM_CCS = 5;
        /// <summary><c>OTM_NUM_GRID_SIZES</c>: small / large.</summary>
        public const int OTM_NUM_GRID_SIZES = 2;
        /// <summary><c>OTM_NUM_GRID_ANISOS</c>: W = H, W &gt; H, W &lt; H.</summary>
        public const int OTM_NUM_GRID_ANISOS = 3;
        /// <summary>Number of (CEM, subsets, CCS, grid size, aniso) groups (1260).</summary>
        public const int NUM_TM_GROUPS =
            OTM_NUM_CEMS * OTM_NUM_SUBSETS * OTM_NUM_CCS * OTM_NUM_GRID_SIZES * OTM_NUM_GRID_ANISOS;

        /// <summary><c>PART_HASH_BITS</c> (basisu_transcoder_internal.h).</summary>
        public const int PART_HASH_BITS = 6;
        /// <summary><c>PART_HASH_SIZE</c>.</summary>
        public const int PART_HASH_SIZE = 1 << PART_HASH_BITS;
        /// <summary><c>TM_HASH_BITS</c> (basisu_transcoder_internal.h, full Zstd only).</summary>
        public const int TM_HASH_BITS = 7;
        /// <summary><c>TM_HASH_SIZE</c>.</summary>
        public const int TM_HASH_SIZE = 1 << TM_HASH_BITS;

        /// <summary><c>NUM_REUSE_XY_DELTAS</c> (<c>basisu_astc_hdr_core.h</c>).</summary>
        public const int NUM_REUSE_XY_DELTAS = 32;

        /// <summary>
        /// Endpoint DPCM predictor offsets <c>(Dx, Dy)</c>, all causal (at most 4 rows up).
        /// C++: <c>astc_6x6_hdr::g_reuse_xy_deltas</c> (basisu_transcoder.cpp)
        /// </summary>
        internal static readonly (int Dx, int Dy)[] G_REUSE_XY_DELTAS =
        {
            (-1, 0),
            (-2, 0),
            (-3, 0),
            (-4, 0),
            (3, -1),
            (2, -1),
            (1, -1),
            (0, -1),
            (-1, -1),
            (-2, -1),
            (-3, -1),
            (-4, -1),
            (3, -2),
            (2, -2),
            (1, -2),
            (0, -2),
            (-1, -2),
            (-2, -2),
            (-3, -2),
            (-4, -2),
            (3, -3),
            (2, -3),
            (1, -3),
            (0, -3),
            (-1, -3),
            (-2, -3),
            (-3, -3),
            (-4, -3),
            (3, -4),
            (2, -4),
            (1, -4),
            (0, -4),
        };

        /// <summary>Read-only view of the 32 causal endpoint DPCM predictor offsets <c>(Dx, Dy)</c>.</summary>
        public static ReadOnlySpan<(int Dx, int Dy)> ReuseXyDeltas => G_REUSE_XY_DELTAS;

        private static readonly Lazy<TrialModes?>[] s_tables = CreateLazyTables();

        private static Lazy<TrialModes?>[] CreateLazyTables()
        {
            var arr = new Lazy<TrialModes?>[AstcConstants.NUM_ASTC_BLOCK_SIZES];
            for (uint i = 0u; i < AstcConstants.NUM_ASTC_BLOCK_SIZES; i++)
            {
                uint captured = i;
                arr[i] = new Lazy<TrialModes?>(() => Build(captured), LazyThreadSafetyMode.ExecutionAndPublication);
            }
            return arr;
        }

        /// <summary>Block size index (<see cref="AstcTables.G_ASTC_BLOCK_SIZES"/> order).</summary>
        public readonly uint BlockSizeIndex;
        /// <summary>Block width in texels.</summary>
        public readonly uint BlockWidth;
        /// <summary>Block height in texels.</summary>
        public readonly uint BlockHeight;
        /// <summary>Trial modes in table order (<c>tm_index</c> indexes this).</summary>
        internal readonly TrialMode[] Modes;
        /// <summary>For each group (see <see cref="GroupIndex"/>), trial mode indices in ascending order.</summary>
        internal readonly uint[][] Groups;

        /// <summary>Read-only view of the trial modes in table order (<c>tm_index</c> indexes this).</summary>
        public ReadOnlySpan<TrialMode> ModesSpan => Modes;

        /// <summary>Number of mode groups (<see cref="NUM_TM_GROUPS"/>).</summary>
        public int GroupCount => Groups.Length;

        /// <summary>Read-only view of the trial mode indices in group <paramref name="index"/> (empty if out of range).</summary>
        public ReadOnlySpan<uint> GetGroup(int index) =>
            (uint)index < (uint)Groups.Length ? Groups[index] : ReadOnlySpan<uint>.Empty;

        private TrialModes(uint blockSizeIndex, uint blockWidth, uint blockHeight, TrialMode[] modes, uint[][] groups)
        {
            BlockSizeIndex = blockSizeIndex;
            BlockWidth = blockWidth;
            BlockHeight = blockHeight;
            Modes = modes;
            Groups = groups;
        }

        /// <summary>
        /// <c>calc_grid_aniso_val</c> (basisu_transcoder_internal.h): 0 if <c>gw/bw == gh/bh</c>, 1 if X dominant, 2 if Y dominant (integer math).
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint CalcGridAnisoVal(uint gw, uint gh, uint bw, uint bh)
        {
            unchecked
            {
                uint lhs = gw * bh;
                uint rhs = gh * bw;
                if (lhs == rhs)
                    return 0u;
                return lhs >= rhs ? 1u : 2u;
            }
        }

        /// <summary>
        /// <c>calc_grid_size_val</c> (basisu_transcoder_internal.h): 1 if the grid is at least <c>block - 1</c> in both dimensions.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint CalcGridSizeVal(uint gw, uint gh, uint bw, uint bh)
        {
            uint bwM1 = bw > 0u ? bw - 1u : 0u;
            uint bhM1 = bh > 0u ? bh - 1u : 0u;
            return (gw >= bwM1 && gh >= bhM1) ? 1u : 0u;
        }

        /// <summary>
        /// Flat index of a group key (<c>[cem][subset][ccs][grid size][aniso]</c>), or <c>null</c> if out of range.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int? GroupIndex(uint cem, uint subset, uint ccs, uint gridSize, uint aniso)
        {
            if (cem >= OTM_NUM_CEMS
                || subset >= OTM_NUM_SUBSETS
                || ccs >= OTM_NUM_CCS
                || gridSize >= OTM_NUM_GRID_SIZES
                || aniso >= OTM_NUM_GRID_ANISOS)
            {
                return null;
            }
            return (int)(((((cem * OTM_NUM_SUBSETS + subset) * OTM_NUM_CCS + ccs) * OTM_NUM_GRID_SIZES + gridSize) * OTM_NUM_GRID_ANISOS) + aniso);
        }

        /// <summary>
        /// Builds the trial-mode table for block size <paramref name="blockSizeIndex"/> (0..13).
        /// C++: <c>create_encoder_trial_modes_table</c> (basisu_transcoder.cpp)
        /// </summary>
        public static TrialModes? Build(uint blockSizeIndex)
        {
            DetOps.EnsureFpEnvironmentChecked();

            if (blockSizeIndex >= AstcConstants.NUM_ASTC_BLOCK_SIZES)
                return null;

            var bs = AstcTables.G_ASTC_BLOCK_SIZES[(int)blockSizeIndex];
            uint bw = bs.Width;
            uint bh = bs.Height;
            var modes = new List<TrialMode>(3072);
            var groupLists = new List<uint>?[NUM_TM_GROUPS];

            ReadOnlySpan<byte> cfgTable = PartSeeds.AstcCfgsBin;
            for (int ofs = 0; ofs + 3 <= cfgTable.Length; ofs += 3)
            {
                uint packed = (uint)cfgTable[ofs]
                    | ((uint)cfgTable[ofs + 1] << 8)
                    | ((uint)cfgTable[ofs + 2] << 16);

                uint eise = packed & ((1u << CFG_PACK_EISE_BITS) - 1u);
                packed >>= CFG_PACK_EISE_BITS;
                uint wise = packed & ((1u << CFG_PACK_WISE_BITS) - 1u);
                packed >>= CFG_PACK_WISE_BITS;
                uint ccs = packed & ((1u << CFG_PACK_CCS_BITS) - 1u);
                packed >>= CFG_PACK_CCS_BITS;
                uint subsets = packed & ((1u << CFG_PACK_SUBSETS_BITS) - 1u);
                packed >>= CFG_PACK_SUBSETS_BITS;
                uint cemIdx = packed & ((1u << CFG_PACK_CEM_BITS) - 1u);
                packed >>= CFG_PACK_CEM_BITS;
                uint gridWh = packed & ((1u << CFG_PACK_GRID_BITS) - 1u);

                uint gw = gridWh / 11u + 2u;
                if (gw > bw)
                    break; // sorted by grid width
                uint gh = gridWh % 11u + 2u;
                if (gh > bh)
                    continue;
                if (cemIdx >= (uint)S_UNIQUE_LDR_INDEX_TO_ASTC_CEM.Length)
                    return null;

                uint cem = S_UNIQUE_LDR_INDEX_TO_ASTC_CEM[cemIdx];
                var tm = new TrialMode
                {
                    CcsIndex = (int)ccs - 1,
                    Cem = cem,
                    EndpointIseRange = eise + AstcConstants.FIRST_VALID_ENDPOINT_ISE_RANGE,
                    WeightIseRange = wise,
                    GridWidth = gw,
                    GridHeight = gh,
                    NumParts = subsets + 1u,
                };

                uint tmIndex = (uint)modes.Count;
                uint gs = CalcGridSizeVal(gw, gh, bw, bh);
                uint ga = CalcGridAnisoVal(gw, gh, bw, bh);
                int? g = GroupIndex(cem, subsets, (uint)(tm.CcsIndex + 1), gs, ga);
                if (!g.HasValue)
                    return null;

                List<uint>? list = groupLists[g.Value];
                if (list is null)
                {
                    list = new List<uint>();
                    groupLists[g.Value] = list;
                }
                list.Add(tmIndex);
                modes.Add(tm);
            }

            var groups = new uint[NUM_TM_GROUPS][];
            for (int i = 0; i < NUM_TM_GROUPS; i++)
            {
                List<uint>? list = groupLists[i];
                groups[i] = list is null ? Array.Empty<uint>() : list.ToArray();
            }

            return new TrialModes(blockSizeIndex, bw, bh, modes.ToArray(), groups);
        }

        /// <summary>
        /// The shared table for block size <paramref name="blockSizeIndex"/> (built once per process; <c>null</c> if invalid).
        /// </summary>
        public static TrialModes? Get(uint blockSizeIndex)
        {
            if (blockSizeIndex >= (uint)s_tables.Length)
                return null;
            return s_tables[blockSizeIndex].Value;
        }

        /// <summary>
        /// The candidates of a group (empty if key is out of range). C++: <c>get_tm_candidates</c> (basisu_transcoder_internal.h).
        /// </summary>
        public ReadOnlySpan<uint> Candidates(uint cem, uint subset, uint ccs, uint gridSize, uint aniso)
        {
            int? g = GroupIndex(cem, subset, ccs, gridSize, aniso);
            if (!g.HasValue)
                return ReadOnlySpan<uint>.Empty;
            return Groups[g.Value];
        }

        /// <summary>
        /// <c>g_total_unique_patterns[block size][parts - 2]</c>, or 0 for an invalid size / part count.
        /// C++: <c>get_total_unique_patterns</c> (basisu_transcoder.cpp)
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint GetTotalUniquePatterns(uint blockSizeIndex, uint numParts)
        {
            if (numParts < 2u || numParts > 3u || blockSizeIndex >= AstcConstants.NUM_ASTC_BLOCK_SIZES)
                return 0u;
            return PartSeeds.G_TOTAL_UNIQUE_PATTERNS[blockSizeIndex, numParts - 2u];
        }

        /// <summary>
        /// The ASTC partition seed of unique pattern <paramref name="uniquePatIndex"/>, or <c>null</c> if out of range.
        /// C++: <c>unique_pat_index_to_part_seed</c> (basisu_transcoder.cpp)
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static ushort? UniquePatIndexToPartSeed(uint blockSizeIndex, uint numParts, uint uniquePatIndex)
        {
            if (numParts < 2u || numParts > 3u || blockSizeIndex >= AstcConstants.NUM_ASTC_BLOCK_SIZES)
                return null;
            ushort[] seeds = PartSeeds.G_UNIQUE_INDEX_TO_ASTC_PART_SEED[numParts - 2u][blockSizeIndex];
            if (uniquePatIndex >= (uint)seeds.Length)
                return null;
            return seeds[uniquePatIndex];
        }

        /// <summary>Fibonacci hash into the partition hash table. C++: <c>part_hash_index</c> (basisu_transcoder_internal.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int PartHashIndex(uint x)
        {
            unchecked
            {
                return (int)((x * 2_654_435_769u) & ((1u << PART_HASH_BITS) - 1u));
            }
        }

        /// <summary>Fibonacci hash into the trial mode hash table (full Zstd only). C++: <c>tm_hash_index</c> (basisu_transcoder_internal.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int TmHashIndex(uint x)
        {
            unchecked
            {
                return (int)((x * 2_654_435_769u) & ((1u << TM_HASH_BITS) - 1u));
            }
        }

        /// <summary>
        /// The 8 base CEMs' model context index.
        /// C++: <c>cem_to_ldrcem_index</c> (basisu_transcoder_internal.h; any other CEM returns 0)
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int CemToLdrCemIndex(uint cem)
        {
            return cem switch
            {
                AstcConstants.CEM_LDR_LUM_ALPHA_DIRECT => 1,
                AstcConstants.CEM_LDR_RGB_BASE_SCALE => 2,
                AstcConstants.CEM_LDR_RGB_DIRECT => 3,
                AstcConstants.CEM_LDR_RGB_BASE_PLUS_OFFSET => 4,
                AstcConstants.CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A => 5,
                AstcConstants.CEM_LDR_RGBA_DIRECT => 6,
                AstcConstants.CEM_LDR_RGBA_BASE_PLUS_OFFSET => 7,
                _ => 0,
            };
        }
    }
}
