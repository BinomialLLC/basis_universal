// Partition.cs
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

// C++: transcoder/basisu_astc_helpers.h (hash52, is_small_block, compute_texel_partition, g_texel_partitions)
// Rust: rust/xuastc-dec/src/astc_helpers/partition.rs

using System;
using System.Diagnostics;
using System.Runtime.CompilerServices;

namespace BasisUniversal.AstcHelpers
{
    /// <summary>
    /// Zero-allocation view of one partition seed's 12x12 plane (<c>[y, x]</c>) inside <see cref="TexelPartitionTable"/>.
    /// Rust: <c>partition::TexelPartitionPlane</c>
    /// </summary>
    public readonly struct TexelPartitionPlane
    {
        private readonly byte[] _data;
        private readonly int _offset;

        internal TexelPartitionPlane(byte[] data, int offset)
        {
            _data = data;
            _offset = offset;
        }

        /// <summary>Packed partition byte at texel <c>(y, x)</c> (0..11).</summary>
        public byte this[int y, int x]
        {
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            get => _data[_offset + y * (int)AstcConstants.MAX_BLOCK_DIM + x];
        }

        /// <summary>144-byte row-major (<c>y * 12 + x</c>) slice for this seed.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public ReadOnlySpan<byte> AsSpan() => _data.AsSpan(_offset, TexelPartitionTable.PlaneStride);
    }

    /// <summary>
    /// Precomputed 2/3-subset partition table for all 1024 seeds (1024 x 12 x 12 = 147,456 bytes, CRC-32 0x654ABD2F).
    /// C++: <c>astc_helpers::g_texel_partitions</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>partition::TexelPartitionTable</c>
    /// </summary>
    public sealed class TexelPartitionTable
    {
        /// <summary>Bytes per seed plane (12 * 12 = 144).</summary>
        public const int PlaneStride = (int)(AstcConstants.MAX_BLOCK_DIM * AstcConstants.MAX_BLOCK_DIM);
        /// <summary>Total bytes across all 1024 seeds (147,456).</summary>
        public const int TotalBytes = (int)AstcConstants.NUM_PARTITION_PATTERNS * PlaneStride;

        internal readonly byte[] Data;

        internal TexelPartitionTable(byte[] data)
        {
            Data = data;
        }

        /// <summary>Number of partition pattern seeds (1024).</summary>
        public int Length => (int)AstcConstants.NUM_PARTITION_PATTERNS;

        /// <summary>Direct flat view of all 147,456 bytes in <c>[seed][y][x]</c> order.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public ReadOnlySpan<byte> AsSpan() => Data;

        /// <summary>Returns the 12x12 plane for <paramref name="seed"/> (0..1023).</summary>
        public TexelPartitionPlane this[int seed]
        {
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            get => new TexelPartitionPlane(Data, seed * PlaneStride);
        }

        /// <summary>Direct byte access at <c>[seed, y, x]</c>.</summary>
        public byte this[int seed, int y, int x]
        {
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            get => Data[seed * PlaneStride + y * (int)AstcConstants.MAX_BLOCK_DIM + x];
        }
    }

    /// <summary>
    /// ASTC partition hash, partition selection function, and lazy precomputed 2/3-subset partition table.
    /// C++: <c>transcoder/basisu_astc_helpers.h</c> | Rust: <c>astc_helpers/partition.rs</c>
    /// </summary>
    public static class Partition
    {
        /// <summary>
        /// ASTC partition-selection hash (all wrapping 32-bit unsigned arithmetic).
        /// C++: <c>astc_helpers::hash52</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>partition::hash52</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint Hash52(uint v)
        {
            unchecked
            {
                uint p = v;
                p ^= p >> 15;
                p -= p << 17;
                p += p << 7;
                p += p << 4;
                p ^= p >> 5;
                p += p << 16;
                p ^= p >> 7;
                p ^= p >> 3;
                p ^= p << 6;
                p ^= p >> 17;
                return p;
            }
        }

        /// <summary>
        /// True for blocks with fewer than 31 texels (4x4, 5x4, 5x5, 6x5), whose partition coordinates are doubled.
        /// C++: <c>astc_helpers::is_small_block</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>partition::is_small_block</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool IsSmallBlock(uint blockWidth, uint blockHeight) =>
            unchecked(blockWidth * blockHeight) < 31u;

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static int Term(byte s1, byte s2, byte s3, uint x, uint y, uint z, uint r)
        {
            unchecked
            {
                uint v = (uint)s1 * x + (uint)s2 * y + (uint)s3 * z + r;
                return (int)(v & 0x3Fu);
            }
        }

        /// <summary>
        /// Computes the partition (0..=3) of texel <c>(xIn, yIn, zIn)</c> for partition seed <paramref name="seedIn"/>
        /// and <paramref name="numPartitions"/> subsets. Total for all inputs (wrapping unsigned math like C++/Rust).
        /// C++: <c>astc_helpers::compute_texel_partition</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>compute_texel_partition</c>
        /// </summary>
        public static int ComputeTexelPartition(
            uint seedIn,
            uint xIn,
            uint yIn,
            uint zIn,
            int numPartitions,
            bool smallBlock)
        {
            unchecked
            {
                uint x = smallBlock ? (xIn << 1) : xIn;
                uint y = smallBlock ? (yIn << 1) : yIn;
                uint z = smallBlock ? (zIn << 1) : zIn;

                uint seed = seedIn + (uint)(1024 * (numPartitions - 1));
                uint rnum = Hash52(seed);

                byte seed1 = (byte)(rnum & 0xFu);
                byte seed2 = (byte)((rnum >> 4) & 0xFu);
                byte seed3 = (byte)((rnum >> 8) & 0xFu);
                byte seed4 = (byte)((rnum >> 12) & 0xFu);
                byte seed5 = (byte)((rnum >> 16) & 0xFu);
                byte seed6 = (byte)((rnum >> 20) & 0xFu);
                byte seed7 = (byte)((rnum >> 24) & 0xFu);
                byte seed8 = (byte)((rnum >> 28) & 0xFu);
                byte seed9 = (byte)((rnum >> 18) & 0xFu);
                byte seed10 = (byte)((rnum >> 22) & 0xFu);
                byte seed11 = (byte)((rnum >> 26) & 0xFu);
                byte seed12 = (byte)(DetOps.Rotl32(rnum, 2) & 0xFu);

                seed1 = (byte)(seed1 * seed1);
                seed2 = (byte)(seed2 * seed2);
                seed3 = (byte)(seed3 * seed3);
                seed4 = (byte)(seed4 * seed4);
                seed5 = (byte)(seed5 * seed5);
                seed6 = (byte)(seed6 * seed6);
                seed7 = (byte)(seed7 * seed7);
                seed8 = (byte)(seed8 * seed8);
                seed9 = (byte)(seed9 * seed9);
                seed10 = (byte)(seed10 * seed10);
                seed11 = (byte)(seed11 * seed11);
                seed12 = (byte)(seed12 * seed12);

                int shA = (seed & 2u) != 0u ? 4 : 5;
                int shB = numPartitions == 3 ? 6 : 5;
                int sh1 = (seed & 1u) != 0u ? shA : shB;
                int sh2 = (seed & 1u) != 0u ? shB : shA;
                int sh3 = (seed & 0x10u) != 0u ? sh1 : sh2;

                seed1 = (byte)(seed1 >> sh1);
                seed2 = (byte)(seed2 >> sh2);
                seed3 = (byte)(seed3 >> sh1);
                seed4 = (byte)(seed4 >> sh2);
                seed5 = (byte)(seed5 >> sh1);
                seed6 = (byte)(seed6 >> sh2);
                seed7 = (byte)(seed7 >> sh1);
                seed8 = (byte)(seed8 >> sh2);
                seed9 = (byte)(seed9 >> sh3);
                seed10 = (byte)(seed10 >> sh3);
                seed11 = (byte)(seed11 >> sh3);
                seed12 = (byte)(seed12 >> sh3);

                int a = Term(seed1, seed2, seed11, x, y, z, rnum >> 14);
                int b = Term(seed3, seed4, seed12, x, y, z, rnum >> 10);
                int c = numPartitions >= 3 ? Term(seed5, seed6, seed9, x, y, z, rnum >> 6) : 0;
                int d = numPartitions >= 4 ? Term(seed7, seed8, seed10, x, y, z, rnum >> 2) : 0;

                if (a >= b && a >= c && a >= d)
                    return 0;
                if (b >= c && b >= d)
                    return 1;
                if (c >= d)
                    return 2;
                return 3;
            }
        }

        /// <summary>
        /// Builds a fresh 1024x12x12 precomputed 2/3-subset partition table.
        /// C++: <c>astc_helpers::precompute_texel_partition</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>precompute_texel_partition</c>
        /// </summary>
        public static TexelPartitionTable PrecomputeTexelPartition()
        {
            byte[] data = new byte[TexelPartitionTable.TotalBytes];
            int idx = 0;
            for (uint seed = 0u; seed < AstcConstants.NUM_PARTITION_PATTERNS; seed++)
            {
                for (uint y = 0u; y < AstcConstants.MAX_BLOCK_DIM; y++)
                {
                    for (uint x = 0u; x < AstcConstants.MAX_BLOCK_DIM; x++)
                    {
                        uint k = 0u;
                        // small block (width * height < 31)
                        if (x <= 6u && y <= 5u)
                        {
                            uint v2 = (uint)ComputeTexelPartition(seed, x, y, 0u, 2, true);
                            uint v3 = (uint)ComputeTexelPartition(seed, x, y, 0u, 3, true);
                            k |= v2 | (v3 << 2);
                        }
                        // not small block
                        {
                            uint v2 = (uint)ComputeTexelPartition(seed, x, y, 0u, 2, false);
                            uint v3 = (uint)ComputeTexelPartition(seed, x, y, 0u, 3, false);
                            k |= (v2 | (v3 << 2)) << 4;
                        }
                        data[idx++] = (byte)k;
                    }
                }
            }
            return new TexelPartitionTable(data);
        }

        private static class TexelPartitionsHolder
        {
            internal static readonly TexelPartitionTable Instance = PrecomputeTexelPartition();
        }

        /// <summary>
        /// Thread-safe, lock-free lazy precomputed 2/3-subset partition table (147,456 bytes, CRC-32 0x654ABD2F).
        /// C++: <c>astc_helpers::g_texel_partitions</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>partition::texel_partitions</c>
        /// </summary>
        public static TexelPartitionTable TexelPartitions => TexelPartitionsHolder.Instance;

        /// <summary>
        /// Looks up the 2- or 3-subset partition of texel <c>(x, y)</c> in <see cref="TexelPartitions"/>.
        /// Returns <c>null</c> if <c>seed &gt;= 1024</c>, <c>x &gt;= 12</c>, or <c>y &gt;= 12</c>.
        /// C++: <c>astc_helpers::get_precomputed_texel_partition</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>get_precomputed_texel_partition</c>
        /// </summary>
        public static int? GetPrecomputedTexelPartition(
            uint blockWidth,
            uint blockHeight,
            uint seed,
            uint x,
            uint y,
            uint subsets)
        {
            if (seed >= AstcConstants.NUM_PARTITION_PATTERNS
                || x >= AstcConstants.MAX_BLOCK_DIM
                || y >= AstcConstants.MAX_BLOCK_DIM)
            {
                return null;
            }

            byte v = TexelPartitions[(int)seed, (int)y, (int)x];
            int shift = subsets == 3u ? 2 : 0;
            if (unchecked(blockWidth * blockHeight) >= 31u)
                shift += 4;
            int res = (v >> shift) & 3;

#if DEBUG
            if ((subsets == 2u || subsets == 3u)
                && BlockMode.IsValidBlockSize(blockWidth, blockHeight)
                && x < blockWidth
                && y < blockHeight)
            {
                Debug.Assert(res == ComputeTexelPartition(seed, x, y, 0u, (int)subsets, IsSmallBlock(blockWidth, blockHeight)));
            }
#endif

            return res;
        }

        /// <summary>
        /// Forces initialization of <see cref="TexelPartitions"/> and invokes <see cref="SanityCheckTexelPartitionTables"/>.
        /// C++: <c>astc_helpers::precompute_texel_partitions</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>precompute_texel_partitions</c>
        /// </summary>
        public static void PrecomputeTexelPartitions()
        {
            _ = TexelPartitions;
            SanityCheckTexelPartitionTables();
        }

        /// <summary>
        /// Empty in C++ (<c>#if 0</c>); full LUT verification is covered by unit tests.
        /// C++: <c>astc_helpers::sanity_check_texel_partition_tables</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>sanity_check_texel_partition_tables</c>
        /// </summary>
        public static void SanityCheckTexelPartitionTables() { }
    }
}
