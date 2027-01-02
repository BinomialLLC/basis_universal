// Bc7Tables.cs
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

// C++: transcoder/basisu_transcoder.cpp (g_bc7_*, g_astc_bc7_common_partitions*, uastc_init() optimal endpoints)
//      & transcoder/basisu_transcoder_uastc.h (endpoint_err, astc_bc7_common_partition*_desc)
// Rust: rust/bc7f/src/tables.rs & rust/bc7f/src/bc7u/log_blk.rs (mode metadata tables)

using System;
using System.Diagnostics;
using System.Runtime.CompilerServices;

namespace BasisUniversal.Bc7f
{
    /// <summary>
    /// A BC7 2-subset pattern that equals an ASTC LDR 4x4 2-subset partition (possibly with the two subsets swapped).
    /// C++: <c>basist::astc_bc7_common_partition2_desc</c> (<c>basisu_transcoder_uastc.h</c>)
    /// | Rust: <c>tables::AstcBc7CommonPartition2Desc</c>
    /// </summary>
    public readonly struct AstcBc7CommonPartition2Desc : IEquatable<AstcBc7CommonPartition2Desc>
    {
        /// <summary>The BC7 2-subset pattern index (0..63). C++: <c>m_bc7</c>.</summary>
        public readonly byte Bc7;
        /// <summary>The ASTC partition seed (10 bits). C++: <c>m_astc</c>.</summary>
        public readonly ushort Astc;
        /// <summary>True if the ASTC subsets are the BC7 subsets swapped. C++: <c>m_invert</c>.</summary>
        public readonly bool Invert;

        /// <summary>Creates a 2-subset common partition descriptor.</summary>
        public AstcBc7CommonPartition2Desc(byte bc7, ushort astc, bool invert)
        {
            Bc7 = bc7;
            Astc = astc;
            Invert = invert;
        }

        /// <inheritdoc />
        public bool Equals(AstcBc7CommonPartition2Desc other) =>
            Bc7 == other.Bc7 && Astc == other.Astc && Invert == other.Invert;

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is AstcBc7CommonPartition2Desc other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode() => HashCode.Combine(Bc7, Astc, Invert);

        public static bool operator ==(AstcBc7CommonPartition2Desc a, AstcBc7CommonPartition2Desc b) => a.Equals(b);
        public static bool operator !=(AstcBc7CommonPartition2Desc a, AstcBc7CommonPartition2Desc b) => !a.Equals(b);
    }

    /// <summary>
    /// A BC7 3-subset pattern that equals an ASTC LDR 4x4 3-subset partition up to a subset permutation.
    /// C++: <c>basist::astc_bc7_common_partition3_desc</c> (<c>basisu_transcoder_uastc.h</c>)
    /// | Rust: <c>tables::AstcBc7CommonPartition3Desc</c>
    /// </summary>
    public readonly struct AstcBc7CommonPartition3Desc : IEquatable<AstcBc7CommonPartition3Desc>
    {
        /// <summary>The BC7 3-subset pattern index (0..63). C++: <c>m_bc7</c>.</summary>
        public readonly byte Bc7;
        /// <summary>The ASTC partition seed (10 bits). C++: <c>m_astc</c>.</summary>
        public readonly ushort Astc;
        /// <summary>Row index for <see cref="Bc7Tables.GetAstcToBc7PartitionIndexPermTable"/> mapping ASTC subset -&gt; BC7 subset.</summary>
        public readonly byte AstcToBc7Perm;

        /// <summary>Creates a 3-subset common partition descriptor.</summary>
        public AstcBc7CommonPartition3Desc(byte bc7, ushort astc, byte astcToBc7Perm)
        {
            Bc7 = bc7;
            Astc = astc;
            AstcToBc7Perm = astcToBc7Perm;
        }

        /// <inheritdoc />
        public bool Equals(AstcBc7CommonPartition3Desc other) =>
            Bc7 == other.Bc7 && Astc == other.Astc && AstcToBc7Perm == other.AstcToBc7Perm;

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is AstcBc7CommonPartition3Desc other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode() => HashCode.Combine(Bc7, Astc, AstcToBc7Perm);

        public static bool operator ==(AstcBc7CommonPartition3Desc a, AstcBc7CommonPartition3Desc b) => a.Equals(b);
        public static bool operator !=(AstcBc7CommonPartition3Desc a, AstcBc7CommonPartition3Desc b) => !a.Equals(b);
    }

    /// <summary>
    /// Best 7-bit endpoint pair for a solid 8-bit value.
    /// C++: <c>basist::endpoint_err</c> (<c>basisu_transcoder_uastc.h</c>) | Rust: <c>tables::EndpointErr</c>
    /// </summary>
    public readonly struct EndpointErr : IEquatable<EndpointErr>
    {
        /// <summary>Squared error. C++: <c>m_error</c>.</summary>
        public readonly ushort Error;
        /// <summary>Low 7-bit endpoint. C++: <c>m_lo</c>.</summary>
        public readonly byte Lo;
        /// <summary>High 7-bit endpoint. C++: <c>m_hi</c>.</summary>
        public readonly byte Hi;

        /// <summary>Creates an endpoint error record.</summary>
        public EndpointErr(ushort error, byte lo, byte hi)
        {
            Error = error;
            Lo = lo;
            Hi = hi;
        }

        /// <inheritdoc />
        public bool Equals(EndpointErr other) => Error == other.Error && Lo == other.Lo && Hi == other.Hi;

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is EndpointErr other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode() => HashCode.Combine(Error, Lo, Hi);

        public static bool operator ==(EndpointErr a, EndpointErr b) => a.Equals(b);
        public static bool operator !=(EndpointErr a, EndpointErr b) => !a.Equals(b);
    }

    /// <summary>
    /// Lazy, lock-free solid-color optimal endpoint tables for BC7 mode 5 and mode 6, computed once via exact
    /// loop inversion matching C++ <c>uastc_init()</c> (<c>resolve_bc7_optimal_7bit</c>, commit <c>1546d3e6</c>).
    /// C++: <c>g_bc7_mode_6_optimal_endpoints[256][2]</c> &amp; <c>g_bc7_mode_5_optimal_endpoints[256]</c>
    /// | Rust: <c>tables::OptimalEndpoints</c>
    /// </summary>
    public sealed class OptimalEndpointTables
    {
        internal readonly EndpointErr[] _mode6;
        internal readonly EndpointErr[] _mode5;

        /// <summary>
        /// Mode 6 optimal endpoints flattened as <c>[c * 2 + pbit]</c> (512 entries): 7-bit endpoint + p-bit,
        /// weight index <see cref="Bc7Tables.BC7ENC_MODE_6_OPTIMAL_INDEX"/>.
        /// </summary>
        public ReadOnlySpan<EndpointErr> Mode6 => _mode6;

        /// <summary>
        /// Mode 5 optimal endpoints <c>[c]</c> (256 entries): 7-bit endpoint (MSB replicated),
        /// weight index <see cref="Bc7Tables.BC7ENC_MODE_5_OPTIMAL_INDEX"/>.
        /// </summary>
        public ReadOnlySpan<EndpointErr> Mode5 => _mode5;

        /// <summary>Gets the singleton instance (computed lazily and lock-free on first access).</summary>
        public static OptimalEndpointTables Instance => Holder.Value;

        private static class Holder
        {
            internal static readonly OptimalEndpointTables Value = Build();
        }

        private OptimalEndpointTables(EndpointErr[] mode6, EndpointErr[] mode5)
        {
            _mode6 = mode6;
            _mode5 = mode5;
        }

        /// <summary>Gets the mode-6 optimal endpoint entry for color <paramref name="c"/> (0..255) and <paramref name="pbit"/> (0..1).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public EndpointErr GetMode6(int c, int pbit) => _mode6[(c << 1) | pbit];

        /// <summary>Gets the mode-5 optimal endpoint entry for color <paramref name="c"/> (0..255).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public EndpointErr GetMode5(int c) => _mode5[c];

        private static void ResolveBc7Optimal7Bit(ushort[] firstRank, EndpointErr[] dst, int stride, int offset)
        {
            unchecked
            {
                for (int c = 0; c < 256; c++)
                {
                    ushort bestRank = firstRank[c];
                    int d = 0;
                    if (bestRank == ushort.MaxValue)
                    {
                        for (int dist = 1; dist < 256; dist++)
                        {
                            ushort r = ushort.MaxValue;
                            if (c >= dist)
                                r = firstRank[c - dist];
                            if (c + dist <= 255)
                            {
                                ushort rHi = firstRank[c + dist];
                                if (rHi < r)
                                    r = rHi;
                            }
                            if (r != ushort.MaxValue)
                            {
                                bestRank = r;
                                d = dist;
                                break;
                            }
                        }
                    }
                    Debug.Assert(bestRank != ushort.MaxValue);
                    dst[c * stride + offset] = new EndpointErr(
                        (ushort)(d * d),
                        (byte)(bestRank >> 7),
                        (byte)(bestRank & 127));
                }
            }
        }

        private static OptimalEndpointTables Build()
        {
            var mode6 = new EndpointErr[256 * 2];
            var mode5 = new EndpointErr[256];
            var firstRank = new ushort[256];

            unchecked
            {
                // BC7 777.1 (mode 6) — exact loop inversion (16,384 iters per p-bit instead of 4.19M)
                {
                    uint w6 = Bc7Tables.G_BC7_WEIGHTS4[Bc7Tables.BC7ENC_MODE_6_OPTIMAL_INDEX];
                    uint iw6 = 64u - w6;
                    for (uint lp = 0u; lp < 2u; lp++)
                    {
                        Array.Fill(firstRank, ushort.MaxValue);
                        for (uint l = 0u; l < 128u; l++)
                        {
                            uint low = (l << 1) | lp;
                            uint lowTerm = low * iw6 + 32u;
                            for (uint h = 0u; h < 128u; h++)
                            {
                                uint high = (h << 1) | lp;
                                int k = (int)((lowTerm + high * w6) >> 6);
                                Debug.Assert(k >= 0 && k < 256);
                                if (firstRank[k] == ushort.MaxValue)
                                    firstRank[k] = (ushort)((l << 7) | h);
                            }
                        }
                        ResolveBc7Optimal7Bit(firstRank, mode6, 2, (int)lp);
                    }
                }

                // BC7 777 (mode 5) — exact loop inversion (16,384 iters instead of 4.19M)
                {
                    uint w5 = Bc7Tables.G_BC7_WEIGHTS2[Bc7Tables.BC7ENC_MODE_5_OPTIMAL_INDEX];
                    uint iw5 = 64u - w5;
                    Array.Fill(firstRank, ushort.MaxValue);
                    for (uint l = 0u; l < 128u; l++)
                    {
                        uint low = (l << 1) | (l >> 6);
                        uint lowTerm = low * iw5 + 32u;
                        for (uint h = 0u; h < 128u; h++)
                        {
                            uint high = (h << 1) | (h >> 6);
                            int k = (int)((lowTerm + high * w5) >> 6);
                            Debug.Assert(k >= 0 && k < 256);
                            if (firstRank[k] == ushort.MaxValue)
                                firstRank[k] = (ushort)((l << 7) | h);
                        }
                    }
                    ResolveBc7Optimal7Bit(firstRank, mode5, 1, 0);
                }
            }

            return new OptimalEndpointTables(mode6, mode5);
        }
    }

    /// <summary>
    /// Static BC7 weights, partition tables, anchor tables, mode metadata, ASTC-BC7 common partition tables,
    /// and lazy optimal solid-color endpoint tables.
    /// C++: <c>transcoder/basisu_transcoder.cpp</c> (<c>basist::g_bc7_*</c>, <c>g_astc_bc7_*</c>)
    /// | Rust: <c>rust/bc7f/src/tables.rs</c>
    /// </summary>
    public static class Bc7Tables
    {
        internal static readonly uint[] s_bc7Weights2 = { 0u, 21u, 43u, 64u };
        internal static readonly uint[] s_bc7Weights3 = { 0u, 9u, 18u, 27u, 37u, 46u, 55u, 64u };
        internal static readonly uint[] s_bc7Weights4 =
        {
            0u, 4u, 9u, 13u, 17u, 21u, 26u, 30u, 34u, 38u, 43u, 47u, 51u, 55u, 60u, 64u
        };

        /// <summary>C++ <c>g_bc7_weights2</c> (basisu_transcoder.cpp).</summary>
        public static ReadOnlySpan<uint> G_BC7_WEIGHTS2 => s_bc7Weights2;

        /// <summary>C++ <c>g_bc7_weights3</c>.</summary>
        public static ReadOnlySpan<uint> G_BC7_WEIGHTS3 => s_bc7Weights3;

        /// <summary>C++ <c>g_bc7_weights4</c>.</summary>
        public static ReadOnlySpan<uint> G_BC7_WEIGHTS4 => s_bc7Weights4;

        internal static readonly byte[] s_bc7Partition2 =
        {
            0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 1, 1, 0, 1,
            1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1,
            0, 0, 1, 1, 0, 0, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 1, 1, 0, 1, 1, 1, 1, 1, 1, 1, 0, 0,
            0, 0, 0, 0, 0, 1, 0, 0, 1, 1, 0, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 1, 1, 1,
            1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1,
            1, 1, 0, 0, 0, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0,
            1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 1, 1,
            1, 0, 1, 1, 1, 1, 0, 1, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 1, 1, 0,
            0, 1, 1, 1, 0, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0,
            0, 0, 1, 1, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 1, 0, 0, 0, 1, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1,
            0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 1, 0, 0, 0, 1,
            1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 0, 1, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 1, 1, 1,
            1, 1, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 1, 1, 1, 0, 0, 0, 1, 1, 0, 0, 0, 1, 1,
            1, 0, 0, 0, 1, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 1, 0, 0, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 0, 0, 0,
            1, 1, 1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 0, 1, 0, 1, 1, 0, 1, 0, 0, 1, 0, 1, 1, 0, 1, 0, 0, 0, 1, 1, 0, 0, 1, 1, 1, 1,
            0, 0, 1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 1, 0, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0,
            0, 1, 1, 0, 1, 0, 0, 1, 0, 1, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 1, 1, 0, 0,
            1, 1, 1, 1, 0, 0, 1, 1, 1, 0, 0, 0, 0, 1, 0, 0, 1, 1, 1, 1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 1, 0, 0, 1, 0, 0, 1, 0, 0,
            1, 1, 0, 0, 0, 0, 1, 1, 1, 0, 1, 1, 1, 1, 0, 1, 1, 1, 0, 0, 0, 1, 1, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, 1, 1, 0, 0, 0,
            1, 1, 1, 1, 0, 0, 1, 1, 0, 0, 0, 0, 1, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 1, 0,
            0, 1, 1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 1, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 1, 1, 0, 0, 1, 0, 0, 0,
            0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 1, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 1, 1, 0, 0, 1, 0, 0, 0, 1, 1, 0,
            1, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 1, 1, 0, 1, 1, 0, 0, 1, 0, 0, 1, 0, 1, 1, 0, 0, 0, 1, 1, 1, 0,
            0, 1, 1, 1, 0, 0, 0, 0, 1, 1, 1, 0, 0, 1, 1, 1, 0, 0, 0, 1, 1, 0, 0, 1, 1, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 0, 0, 1,
            0, 1, 1, 0, 0, 0, 1, 1, 0, 0, 1, 1, 1, 0, 0, 1, 0, 1, 1, 1, 1, 1, 1, 0, 1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 1, 0,
            0, 0, 1, 1, 1, 0, 0, 1, 1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 1, 1, 1, 1,
            0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 1, 1, 0, 1, 1, 1,
        };

        /// <summary>C++ <c>g_bc7_partition2</c> (basisu_transcoder.cpp): 64 patterns x 16 texels, subset index per texel.</summary>
        public static ReadOnlySpan<byte> G_BC7_PARTITION2 => s_bc7Partition2;

        internal static readonly byte[] s_bc7Partition3 =
        {
            0, 0, 1, 1, 0, 0, 1, 1, 0, 2, 2, 1, 2, 2, 2, 2, 0, 0, 0, 1, 0, 0, 1, 1, 2, 2, 1, 1, 2, 2, 2, 1, 0, 0, 0, 0, 2, 0,
            0, 1, 2, 2, 1, 1, 2, 2, 1, 1, 0, 2, 2, 2, 0, 0, 2, 2, 0, 0, 1, 1, 0, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 2, 2,
            1, 1, 2, 2, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 2, 2, 0, 0, 2, 2, 0, 0, 2, 2, 0, 0, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0,
            1, 1, 0, 0, 1, 1, 2, 2, 1, 1, 2, 2, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 0, 0, 0, 0, 1, 1, 1, 1,
            1, 1, 1, 1, 2, 2, 2, 2, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 0, 0, 1, 2, 0, 0, 1, 2, 0, 0, 1, 2, 0, 0,
            1, 2, 0, 1, 1, 2, 0, 1, 1, 2, 0, 1, 1, 2, 0, 1, 1, 2, 0, 1, 2, 2, 0, 1, 2, 2, 0, 1, 2, 2, 0, 1, 2, 2, 0, 0, 1, 1,
            0, 1, 1, 2, 1, 1, 2, 2, 1, 2, 2, 2, 0, 0, 1, 1, 2, 0, 0, 1, 2, 2, 0, 0, 2, 2, 2, 0, 0, 0, 0, 1, 0, 0, 1, 1, 0, 1,
            1, 2, 1, 1, 2, 2, 0, 1, 1, 1, 0, 0, 1, 1, 2, 0, 0, 1, 2, 2, 0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 1, 1, 2, 2, 1, 1, 2, 2,
            0, 0, 2, 2, 0, 0, 2, 2, 0, 0, 2, 2, 1, 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 0, 2, 2, 2, 0, 2, 2, 2, 0, 0, 0, 1, 0, 0,
            0, 1, 2, 2, 2, 1, 2, 2, 2, 1, 0, 0, 0, 0, 0, 0, 1, 1, 0, 1, 2, 2, 0, 1, 2, 2, 0, 0, 0, 0, 1, 1, 0, 0, 2, 2, 1, 0,
            2, 2, 1, 0, 0, 1, 2, 2, 0, 1, 2, 2, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 1, 2, 0, 0, 1, 2, 1, 1, 2, 2, 2, 2, 2, 2, 0, 1,
            1, 0, 1, 2, 2, 1, 1, 2, 2, 1, 0, 1, 1, 0, 0, 0, 0, 0, 0, 1, 1, 0, 1, 2, 2, 1, 1, 2, 2, 1, 0, 0, 2, 2, 1, 1, 0, 2,
            1, 1, 0, 2, 0, 0, 2, 2, 0, 1, 1, 0, 0, 1, 1, 0, 2, 0, 0, 2, 2, 2, 2, 2, 0, 0, 1, 1, 0, 1, 2, 2, 0, 1, 2, 2, 0, 0,
            1, 1, 0, 0, 0, 0, 2, 0, 0, 0, 2, 2, 1, 1, 2, 2, 2, 1, 0, 0, 0, 0, 0, 0, 0, 2, 1, 1, 2, 2, 1, 2, 2, 2, 0, 2, 2, 2,
            0, 0, 2, 2, 0, 0, 1, 2, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 2, 0, 0, 2, 2, 0, 2, 2, 2, 0, 1, 2, 0, 0, 1, 2, 0, 0, 1,
            2, 0, 0, 1, 2, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 0, 0, 0, 0, 0, 1, 2, 0, 1, 2, 0, 1, 2, 0, 1, 2, 0, 1, 2, 0,
            0, 1, 2, 0, 2, 0, 1, 2, 1, 2, 0, 1, 0, 1, 2, 0, 0, 0, 1, 1, 2, 2, 0, 0, 1, 1, 2, 2, 0, 0, 1, 1, 0, 0, 1, 1, 1, 1,
            2, 2, 2, 2, 0, 0, 0, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0, 1, 2, 2, 2, 2, 2, 2, 2, 2, 0, 0, 0, 0, 0, 0, 0, 0, 2, 1, 2, 1,
            2, 1, 2, 1, 0, 0, 2, 2, 1, 1, 2, 2, 0, 0, 2, 2, 1, 1, 2, 2, 0, 0, 2, 2, 0, 0, 1, 1, 0, 0, 2, 2, 0, 0, 1, 1, 0, 2,
            2, 0, 1, 2, 2, 1, 0, 2, 2, 0, 1, 2, 2, 1, 0, 1, 0, 1, 2, 2, 2, 2, 2, 2, 2, 2, 0, 1, 0, 1, 0, 0, 0, 0, 2, 1, 2, 1,
            2, 1, 2, 1, 2, 1, 2, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 2, 2, 2, 2, 0, 2, 2, 2, 0, 1, 1, 1, 0, 2, 2, 2, 0, 1,
            1, 1, 0, 0, 0, 2, 1, 1, 1, 2, 0, 0, 0, 2, 1, 1, 1, 2, 0, 0, 0, 0, 2, 1, 1, 2, 2, 1, 1, 2, 2, 1, 1, 2, 0, 2, 2, 2,
            0, 1, 1, 1, 0, 1, 1, 1, 0, 2, 2, 2, 0, 0, 0, 2, 1, 1, 1, 2, 1, 1, 1, 2, 0, 0, 0, 2, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1,
            1, 0, 2, 2, 2, 2, 0, 0, 0, 0, 0, 0, 0, 0, 2, 1, 1, 2, 2, 1, 1, 2, 0, 1, 1, 0, 0, 1, 1, 0, 2, 2, 2, 2, 2, 2, 2, 2,
            0, 0, 2, 2, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 2, 2, 0, 0, 2, 2, 1, 1, 2, 2, 1, 1, 2, 2, 0, 0, 2, 2, 0, 0, 0, 0, 0, 0,
            0, 0, 0, 0, 0, 0, 2, 1, 1, 2, 0, 0, 0, 2, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0, 1, 0, 2, 2, 2, 1, 2, 2, 2, 0, 2, 2, 2,
            1, 2, 2, 2, 0, 1, 0, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 0, 1, 1, 1, 2, 0, 1, 1, 2, 2, 0, 1, 2, 2, 2, 0,
        };

        /// <summary>C++ <c>g_bc7_partition3</c> (basisu_transcoder.cpp): 64 patterns x 16 texels, subset index per texel.</summary>
        public static ReadOnlySpan<byte> G_BC7_PARTITION3 => s_bc7Partition3;

        internal static readonly byte[] s_bc7TableAnchorIndexSecondSubset =
        {
            15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 2, 8, 2, 2, 8, 8, 15, 2, 8, 2, 2, 8, 8, 2, 2,
            15, 15, 6, 8, 2, 8, 15, 15, 2, 8, 2, 2, 2, 15, 15, 6, 6, 2, 6, 8, 15, 15, 2, 2, 15, 15, 15, 15, 15, 2, 2, 15,
        };

        /// <summary>C++ <c>g_bc7_table_anchor_index_second_subset</c> (basisu_transcoder.cpp).</summary>
        public static ReadOnlySpan<byte> G_BC7_TABLE_ANCHOR_INDEX_SECOND_SUBSET => s_bc7TableAnchorIndexSecondSubset;

        internal static readonly byte[] s_bc7TableAnchorIndexThirdSubset1 =
        {
            3, 3, 15, 15, 8, 3, 15, 15, 8, 8, 6, 6, 6, 5, 3, 3, 3, 3, 8, 15, 3, 3, 6, 10, 5, 8, 8, 6, 8, 5, 15, 15, 8, 15, 3,
            5, 6, 10, 8, 15, 15, 3, 15, 5, 15, 15, 15, 15, 3, 15, 5, 5, 5, 8, 5, 10, 5, 10, 8, 13, 15, 12, 3, 3,
        };

        /// <summary>C++ <c>g_bc7_table_anchor_index_third_subset_1</c> (basisu_transcoder.cpp).</summary>
        public static ReadOnlySpan<byte> G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_1 => s_bc7TableAnchorIndexThirdSubset1;

        internal static readonly byte[] s_bc7TableAnchorIndexThirdSubset2 =
        {
            15, 8, 8, 3, 15, 15, 3, 8, 15, 15, 15, 15, 15, 15, 15, 8, 15, 8, 15, 3, 15, 8, 15, 8, 3, 15, 6, 10, 15, 15, 10, 8,
            15, 3, 15, 10, 10, 8, 9, 10, 6, 15, 8, 15, 3, 6, 6, 8, 15, 3, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 3, 15, 15, 8,
        };

        /// <summary>C++ <c>g_bc7_table_anchor_index_third_subset_2</c> (basisu_transcoder.cpp).</summary>
        public static ReadOnlySpan<byte> G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_2 => s_bc7TableAnchorIndexThirdSubset2;

        internal static readonly byte[] s_bc7NumSubsets = { 3, 2, 3, 2, 1, 1, 1, 2 };
        /// <summary>C++ <c>basist::g_bc7_num_subsets</c> (basisu_transcoder.cpp).</summary>
        public static ReadOnlySpan<byte> G_BC7_NUM_SUBSETS => s_bc7NumSubsets;

        internal static readonly byte[] s_bc7PartitionBits = { 4, 6, 6, 6, 0, 0, 0, 6 };
        /// <summary>C++ <c>basist::g_bc7_partition_bits</c> (basisu_transcoder.cpp).</summary>
        public static ReadOnlySpan<byte> G_BC7_PARTITION_BITS => s_bc7PartitionBits;

        internal static readonly byte[] s_bc7ColorIndexBitcount = { 3, 3, 2, 2, 2, 2, 4, 2 };
        /// <summary>C++ <c>basist::g_bc7_color_index_bitcount</c> (basisu_transcoder.cpp).</summary>
        public static ReadOnlySpan<byte> G_BC7_COLOR_INDEX_BITCOUNT => s_bc7ColorIndexBitcount;

        internal static readonly byte[] s_bc7ModeHasPBits = { 1, 1, 0, 1, 0, 0, 1, 1 };
        /// <summary>C++ <c>basist::g_bc7_mode_has_p_bits</c> (basisu_transcoder.cpp).</summary>
        public static ReadOnlySpan<byte> G_BC7_MODE_HAS_P_BITS => s_bc7ModeHasPBits;

        internal static readonly byte[] s_bc7ModeHasSharedPBits = { 0, 1, 0, 0, 0, 0, 0, 0 };
        /// <summary>C++ <c>basist::g_bc7_mode_has_shared_p_bits</c> (basisu_transcoder.cpp).</summary>
        public static ReadOnlySpan<byte> G_BC7_MODE_HAS_SHARED_P_BITS => s_bc7ModeHasSharedPBits;

        internal static readonly byte[] s_bc7ColorPrecisionTable = { 4, 6, 5, 7, 5, 7, 7, 5 };
        /// <summary>C++ <c>basist::g_bc7_color_precision_table</c> (basisu_transcoder.cpp).</summary>
        public static ReadOnlySpan<byte> G_BC7_COLOR_PRECISION_TABLE => s_bc7ColorPrecisionTable;

        internal static readonly sbyte[] s_bc7AlphaPrecisionTable = { 0, 0, 0, 0, 6, 8, 7, 5 };
        /// <summary>C++ <c>basist::g_bc7_alpha_precision_table</c> (basisu_transcoder.cpp).</summary>
        public static ReadOnlySpan<sbyte> G_BC7_ALPHA_PRECISION_TABLE => s_bc7AlphaPrecisionTable;

        internal static readonly byte[] s_bc7AlphaIndexBitcount = { 0, 0, 0, 0, 3, 2, 4, 2 };
        /// <summary>
        /// C++ <c>basist::g_bc7_alpha_index_bitcount</c> (basisu_transcoder.cpp).
        /// Note mode 6 has 4 and mode 7 has 2 (single plane modes; only read for dual plane modes 4 and 5).
        /// </summary>
        public static ReadOnlySpan<byte> G_BC7_ALPHA_INDEX_BITCOUNT => s_bc7AlphaIndexBitcount;

        /// <summary>C++ <c>basist::TOTAL_ASTC_BC7_COMMON_PARTITIONS2</c> (<c>basisu_transcoder_uastc.h</c>).</summary>
        public const uint TOTAL_ASTC_BC7_COMMON_PARTITIONS2 = 30u;

        /// <summary>C++ <c>basist::TOTAL_ASTC_BC7_COMMON_PARTITIONS3</c>.</summary>
        public const uint TOTAL_ASTC_BC7_COMMON_PARTITIONS3 = 11u;

        internal static readonly AstcBc7CommonPartition2Desc[] s_astcBc7CommonPartitions2 =
        {
            new AstcBc7CommonPartition2Desc(0, 28, false),
            new AstcBc7CommonPartition2Desc(1, 20, false),
            new AstcBc7CommonPartition2Desc(2, 16, true),
            new AstcBc7CommonPartition2Desc(3, 29, false),
            new AstcBc7CommonPartition2Desc(4, 91, true),
            new AstcBc7CommonPartition2Desc(5, 9, false),
            new AstcBc7CommonPartition2Desc(6, 107, true),
            new AstcBc7CommonPartition2Desc(7, 72, true),
            new AstcBc7CommonPartition2Desc(8, 149, false),
            new AstcBc7CommonPartition2Desc(9, 204, true),
            new AstcBc7CommonPartition2Desc(10, 50, false),
            new AstcBc7CommonPartition2Desc(11, 114, true),
            new AstcBc7CommonPartition2Desc(12, 496, true),
            new AstcBc7CommonPartition2Desc(13, 17, true),
            new AstcBc7CommonPartition2Desc(14, 78, false),
            new AstcBc7CommonPartition2Desc(15, 39, true),
            new AstcBc7CommonPartition2Desc(17, 252, true),
            new AstcBc7CommonPartition2Desc(18, 828, true),
            new AstcBc7CommonPartition2Desc(19, 43, false),
            new AstcBc7CommonPartition2Desc(20, 156, false),
            new AstcBc7CommonPartition2Desc(21, 116, false),
            new AstcBc7CommonPartition2Desc(22, 210, true),
            new AstcBc7CommonPartition2Desc(23, 476, true),
            new AstcBc7CommonPartition2Desc(24, 273, false),
            new AstcBc7CommonPartition2Desc(25, 684, true),
            new AstcBc7CommonPartition2Desc(26, 359, false),
            new AstcBc7CommonPartition2Desc(29, 246, true),
            new AstcBc7CommonPartition2Desc(32, 195, true),
            new AstcBc7CommonPartition2Desc(33, 694, true),
            new AstcBc7CommonPartition2Desc(52, 524, true),
        };

        /// <summary>C++ <c>basist::g_astc_bc7_common_partitions2</c> (basisu_transcoder.cpp).</summary>
        public static ReadOnlySpan<AstcBc7CommonPartition2Desc> G_ASTC_BC7_COMMON_PARTITIONS2 => s_astcBc7CommonPartitions2;

        internal static readonly AstcBc7CommonPartition3Desc[] s_astcBc7CommonPartitions3 =
        {
            new AstcBc7CommonPartition3Desc(4, 260, 0),
            new AstcBc7CommonPartition3Desc(8, 74, 5),
            new AstcBc7CommonPartition3Desc(9, 32, 5),
            new AstcBc7CommonPartition3Desc(10, 156, 2),
            new AstcBc7CommonPartition3Desc(11, 183, 2),
            new AstcBc7CommonPartition3Desc(12, 15, 0),
            new AstcBc7CommonPartition3Desc(13, 745, 4),
            new AstcBc7CommonPartition3Desc(20, 0, 1),
            new AstcBc7CommonPartition3Desc(35, 335, 1),
            new AstcBc7CommonPartition3Desc(36, 902, 5),
            new AstcBc7CommonPartition3Desc(57, 254, 0),
        };

        /// <summary>C++ <c>basist::g_astc_bc7_common_partitions3</c> (basisu_transcoder.cpp).</summary>
        public static ReadOnlySpan<AstcBc7CommonPartition3Desc> G_ASTC_BC7_COMMON_PARTITIONS3 => s_astcBc7CommonPartitions3;

        /// <summary>Number of 3-subset ASTC-to-BC7 partition index permutation rows (6).</summary>
        public const int ASTC_TO_BC7_PARTITION_INDEX_PERM_COUNT = 6;

        internal static readonly byte[][] s_astcToBc7PartitionIndexPermTables =
        {
            new byte[] { 0, 1, 2 },
            new byte[] { 1, 2, 0 },
            new byte[] { 2, 0, 1 },
            new byte[] { 2, 1, 0 },
            new byte[] { 0, 2, 1 },
            new byte[] { 1, 0, 2 },
        };

        /// <summary>
        /// Returns the 3-entry permutation row mapping ASTC subset -&gt; BC7 subset for <paramref name="perm"/> (0..5).
        /// C++: <c>basist::g_astc_to_bc7_partition_index_perm_tables[perm]</c> (basisu_transcoder.cpp).
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static ReadOnlySpan<byte> GetAstcToBc7PartitionIndexPermTable(int perm) => s_astcToBc7PartitionIndexPermTables[perm];

        internal static readonly byte[] s_astcBc7CommonPartitions2Bc7 =
        {
            0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
            17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 29, 32, 33, 52,
        };

        /// <summary>The <c>Bc7</c> column of <see cref="G_ASTC_BC7_COMMON_PARTITIONS2"/>.</summary>
        public static ReadOnlySpan<byte> G_ASTC_BC7_COMMON_PARTITIONS2_BC7 => s_astcBc7CommonPartitions2Bc7;

        internal static readonly byte[] s_astcBc7CommonPartitions3Bc7 =
        {
            4, 8, 9, 10, 11, 12, 13, 20, 35, 36, 57,
        };

        /// <summary>The <c>Bc7</c> column of <see cref="G_ASTC_BC7_COMMON_PARTITIONS3"/>.</summary>
        public static ReadOnlySpan<byte> G_ASTC_BC7_COMMON_PARTITIONS3_BC7 => s_astcBc7CommonPartitions3Bc7;

        /// <summary>C++ <c>BC7ENC_MODE_6_OPTIMAL_INDEX</c> (<c>basisu_transcoder_uastc.h</c>).</summary>
        public const int BC7ENC_MODE_6_OPTIMAL_INDEX = 5;

        /// <summary>C++ <c>BC7ENC_MODE_5_OPTIMAL_INDEX</c> (<c>basisu_transcoder_uastc.h</c>).</summary>
        public const int BC7ENC_MODE_5_OPTIMAL_INDEX = 1;

        /// <summary>
        /// Lazy, lock-free solid-color optimal endpoint tables (mode 5 &amp; mode 6).
        /// Rust: <c>tables::optimal_endpoints()</c>.
        /// </summary>
        public static OptimalEndpointTables OptimalEndpoints => OptimalEndpointTables.Instance;
    }
}
