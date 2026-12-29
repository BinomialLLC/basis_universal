// Bc7uTests.cs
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

// Mirrors Rust unit tests from:
//   rust/bc7f/src/tables.rs
//   rust/bc7f/src/bc7u/tests.rs
//   rust/bc7f/tests/golden.rs (all 64 DEC records from golden_cpp.txt)

using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.IO;
using System.Runtime.CompilerServices;
using BasisUniversal.Bc7f;
using Xunit;

namespace BasisUniversal.Tests
{
    public class Bc7uTests
    {
        private static uint Crc32(ReadOnlySpan<byte> bytes)
        {
            unchecked
            {
                uint crc = 0xFFFFFFFFu;
                for (int i = 0; i < bytes.Length; i++)
                {
                    crc ^= bytes[i];
                    for (int b = 0; b < 8; b++)
                        crc = (crc & 1u) != 0u ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
                }
                return ~crc;
            }
        }

        private static uint Crc32FromU32AsBytes(ReadOnlySpan<uint> values)
        {
            byte[] buf = new byte[values.Length];
            unchecked
            {
                for (int i = 0; i < values.Length; i++)
                    buf[i] = (byte)values[i];
            }
            return Crc32(buf);
        }

        /// <summary>64-bit LCG (Knuth MMIX constants), identical to Rust bc7u/tests.rs.</summary>
        private struct Lcg
        {
            private ulong _state;

            public Lcg(ulong seed) => _state = seed;

            public uint NextU32()
            {
                unchecked
                {
                    _state = _state * 6364136223846793005ul + 1442695040888963407ul;
                    return (uint)(_state >> 32);
                }
            }

            public Bc7Block NextBlock()
            {
                unchecked
                {
                    uint w0 = NextU32();
                    uint w1 = NextU32();
                    uint w2 = NextU32();
                    uint w3 = NextU32();
                    return new Bc7Block(
                        (ulong)w0 | ((ulong)w1 << 32),
                        (ulong)w2 | ((ulong)w3 << 32));
                }
            }

            public ColorRgba NextColor()
            {
                unchecked
                {
                    uint v = NextU32();
                    return new ColorRgba((byte)v, (byte)(v >> 8), (byte)(v >> 16), (byte)(v >> 24));
                }
            }

            public uint Below(uint n) => NextU32() % n;
        }

        /// <summary>Independent bit setter (BC7 LSB-first order), mirroring Rust bc7u/tests.rs::set_bits.</summary>
        private static void SetBits(ref Bc7Block b, uint ofs, uint n, uint v)
        {
            unchecked
            {
                for (uint i = 0u; i < n; i++)
                {
                    uint bit = ofs + i;
                    int byteIdx = (int)(bit >> 3);
                    byte mask = (byte)(1 << (int)(bit & 7u));
                    if (((v >> (int)i) & 1u) != 0u)
                        b[byteIdx] = (byte)(b[byteIdx] | mask);
                    else
                        b[byteIdx] = (byte)(b[byteIdx] & ~mask);
                }
            }
        }

        private static Bc7Block RandomBlockOfMode(ref Lcg rng, uint mode)
        {
            Bc7Block b = rng.NextBlock();
            SetBits(ref b, 0u, mode + 1u, 1u << (int)mode);
            return b;
        }

        private static LogBc7Block RandomValidLogBlk(ref Lcg rng, uint mode)
        {
            var log = new LogBc7Block();
            Bc7uLogBlk.InitLogBlk(log, mode);
            unchecked
            {
                log.PatternIndex = (byte)rng.Below(1u << log.PatternBits);
                if (log.NumPlanes == 2)
                {
                    log.DpRotationIndex = (byte)rng.Below(4u);
                    if (mode == 4u)
                        log.Mode4IndexSelector = (byte)rng.Below(2u);
                }
                for (int s = 0; s < log.NumPartitions; s++)
                {
                    for (int e = 0; e < 2; e++)
                    {
                        for (int c = 0; c < 4; c++)
                        {
                            byte bits = log.EndpointBits[c == 3 ? 1 : 0];
                            log.SetEndpoint(s, e, c, (byte)rng.Below(1u << bits));
                        }
                    }
                }
                for (int p = 0; p < log.NumPbits; p++)
                    log.Pbits[p] = (byte)rng.Below(2u);

                for (int p = 0; p < log.NumPlanes; p++)
                {
                    for (int w = 0; w < 16; w++)
                        log.SetWeight(p, w, (byte)rng.Below(1u << log.WeightBits[p]));
                }
            }
            Assert.True(Bc7uLogBlk.ValidateLogBlk(log));
            return log;
        }

        private static string FindRepoRoot([CallerFilePath] string sourceFile = "")
        {
            foreach (string? start in new[] { Path.GetDirectoryName(sourceFile), AppContext.BaseDirectory, Directory.GetCurrentDirectory() })
            {
                string? dir = start;
                while (!string.IsNullOrEmpty(dir))
                {
                    if (File.Exists(Path.Combine(dir, "rust", "bc7f", "tests", "golden_cpp.txt")))
                        return dir;
                    dir = Directory.GetParent(dir)?.FullName;
                }
            }
            throw new InvalidOperationException("Could not locate basis_universal repository root from " + AppContext.BaseDirectory);
        }

        private static byte[] ParseHex(string hex, int expectedBytes)
        {
            Assert.Equal(expectedBytes * 2, hex.Length);
            byte[] dst = new byte[expectedBytes];
            for (int i = 0; i < expectedBytes; i++)
                dst[i] = Convert.ToByte(hex.Substring(i * 2, 2), 16);
            return dst;
        }

        private static byte[] PixelsToBytes(ReadOnlySpan<ColorRgba> px)
        {
            byte[] dst = new byte[64];
            for (int i = 0; i < 16; i++)
                px[i].CopyTo(dst.AsSpan(i * 4, 4));
            return dst;
        }

        // =====================================================================
        // tables.rs unit tests
        // =====================================================================

        [Fact]
        public void StaticTableCrcs()
        {
            Assert.Equal(0x3B05027Eu, Crc32FromU32AsBytes(Bc7Tables.G_BC7_WEIGHTS2));
            Assert.Equal(0xEA704AFBu, Crc32FromU32AsBytes(Bc7Tables.G_BC7_WEIGHTS3));
            Assert.Equal(0x6C7E4848u, Crc32FromU32AsBytes(Bc7Tables.G_BC7_WEIGHTS4));
            Assert.Equal(0x498FE02Du, Crc32(Bc7Tables.G_BC7_PARTITION2));
            Assert.Equal(0x89259050u, Crc32(Bc7Tables.G_BC7_PARTITION3));
            Assert.Equal(0x032E11E3u, Crc32(Bc7Tables.G_BC7_TABLE_ANCHOR_INDEX_SECOND_SUBSET));
            Assert.Equal(0xCE988953u, Crc32(Bc7Tables.G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_1));
            Assert.Equal(0x94C4E7EEu, Crc32(Bc7Tables.G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_2));
        }

        [Fact]
        public void AstcBc7CommonPartitionTables()
        {
            var p2Bytes = new List<byte>(30 * 4);
            Span<byte> tmp = stackalloc byte[2];
            foreach (AstcBc7CommonPartition2Desc e in Bc7Tables.G_ASTC_BC7_COMMON_PARTITIONS2)
            {
                BinaryPrimitives.WriteUInt16LittleEndian(tmp, e.Astc);
                p2Bytes.Add(e.Bc7);
                p2Bytes.Add(tmp[0]);
                p2Bytes.Add(tmp[1]);
                p2Bytes.Add(e.Invert ? (byte)1 : (byte)0);
            }
            Assert.Equal(0xAC9C0C86u, Crc32(p2Bytes.ToArray()));

            var p3Bytes = new List<byte>(11 * 4);
            foreach (AstcBc7CommonPartition3Desc e in Bc7Tables.G_ASTC_BC7_COMMON_PARTITIONS3)
            {
                BinaryPrimitives.WriteUInt16LittleEndian(tmp, e.Astc);
                p3Bytes.Add(e.Bc7);
                p3Bytes.Add(tmp[0]);
                p3Bytes.Add(tmp[1]);
                p3Bytes.Add(e.AstcToBc7Perm);
            }
            Assert.Equal(0x618C1778u, Crc32(p3Bytes.ToArray()));

            var permBytes = new List<byte>(18);
            for (int perm = 0; perm < Bc7Tables.ASTC_TO_BC7_PARTITION_INDEX_PERM_COUNT; perm++)
            {
                ReadOnlySpan<byte> row = Bc7Tables.GetAstcToBc7PartitionIndexPermTable(perm);
                byte[] copy = row.ToArray();
                permBytes.AddRange(copy);
                Array.Sort(copy);
                Assert.Equal(new byte[] { 0, 1, 2 }, copy);
            }
            Assert.Equal(0xF39DDC8Fu, Crc32(permBytes.ToArray()));

            Assert.Equal(
                new byte[] { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 29, 32, 33, 52 },
                Bc7Tables.G_ASTC_BC7_COMMON_PARTITIONS2_BC7.ToArray());
            Assert.Equal(
                new byte[] { 4, 8, 9, 10, 11, 12, 13, 20, 35, 36, 57 },
                Bc7Tables.G_ASTC_BC7_COMMON_PARTITIONS3_BC7.ToArray());
            Assert.Equal((int)Bc7Tables.TOTAL_ASTC_BC7_COMMON_PARTITIONS2, Bc7Tables.G_ASTC_BC7_COMMON_PARTITIONS2.Length);
            Assert.Equal((int)Bc7Tables.TOTAL_ASTC_BC7_COMMON_PARTITIONS3, Bc7Tables.G_ASTC_BC7_COMMON_PARTITIONS3.Length);

            for (int i = 0; i < Bc7Tables.G_ASTC_BC7_COMMON_PARTITIONS2.Length; i++)
                Assert.Equal(Bc7Tables.G_ASTC_BC7_COMMON_PARTITIONS2[i].Bc7, Bc7Tables.G_ASTC_BC7_COMMON_PARTITIONS2_BC7[i]);
            for (int i = 0; i < Bc7Tables.G_ASTC_BC7_COMMON_PARTITIONS3.Length; i++)
                Assert.Equal(Bc7Tables.G_ASTC_BC7_COMMON_PARTITIONS3[i].Bc7, Bc7Tables.G_ASTC_BC7_COMMON_PARTITIONS3_BC7[i]);
        }

        [Fact]
        public void Mode5OptimalIsLossless()
        {
            OptimalEndpointTables opt = Bc7Tables.OptimalEndpoints;
            for (int c = 0; c < 256; c++)
                Assert.Equal((ushort)0, opt.Mode5[c].Error);
        }

        [Fact]
        public void OptimalEndpointsMatchesBruteforceAndCppHashes()
        {
            OptimalEndpointTables opt = Bc7Tables.OptimalEndpoints;

            static ulong FnvEntry(ulong h, EndpointErr e)
            {
                unchecked
                {
                    Span<byte> bytes = stackalloc byte[4]
                    {
                        (byte)e.Error,
                        (byte)(e.Error >> 8),
                        e.Lo,
                        e.Hi,
                    };
                    for (int i = 0; i < 4; i++)
                        h = (h ^ bytes[i]) * 1099511628211ul;
                    return h;
                }
            }

            unchecked
            {
                ulong h6 = 14695981039346656037ul;
                uint w6 = Bc7Tables.G_BC7_WEIGHTS4[Bc7Tables.BC7ENC_MODE_6_OPTIMAL_INDEX];
                for (int c = 0; c < 256; c++)
                {
                    for (uint lp = 0u; lp < 2u; lp++)
                    {
                        var best = new EndpointErr(ushort.MaxValue, 0, 0);
                        for (uint l = 0u; l < 128u; l++)
                        {
                            uint low = (l << 1) | lp;
                            for (uint h = 0u; h < 128u; h++)
                            {
                                uint high = (h << 1) | lp;
                                int k = (int)((low * (64u - w6) + high * w6 + 32u) >> 6);
                                int err = (k - c) * (k - c);
                                if (err < best.Error)
                                    best = new EndpointErr((ushort)err, (byte)l, (byte)h);
                            }
                        }
                        EndpointErr got = opt.GetMode6(c, (int)lp);
                        Assert.Equal(best, got);
                        h6 = FnvEntry(h6, got);
                    }
                }
                Assert.Equal(0xC772FD6B6F06CEC7ul, h6);

                ulong h5 = 14695981039346656037ul;
                uint w5 = Bc7Tables.G_BC7_WEIGHTS2[Bc7Tables.BC7ENC_MODE_5_OPTIMAL_INDEX];
                for (int c = 0; c < 256; c++)
                {
                    var best = new EndpointErr(ushort.MaxValue, 0, 0);
                    for (uint l = 0u; l < 128u; l++)
                    {
                        uint low = (l << 1) | (l >> 6);
                        for (uint h = 0u; h < 128u; h++)
                        {
                            uint high = (h << 1) | (h >> 6);
                            int k = (int)((low * (64u - w5) + high * w5 + 32u) >> 6);
                            int err = (k - c) * (k - c);
                            if (err < best.Error)
                                best = new EndpointErr((ushort)err, (byte)l, (byte)h);
                        }
                    }
                    EndpointErr got = opt.GetMode5(c);
                    Assert.Equal(best, got);
                    h5 = FnvEntry(h5, got);
                }
                Assert.Equal(0x13A36A66F998DFC9ul, h5);
            }
        }

        // =====================================================================
        // Bc7Types & Bc7Flags unit tests
        // =====================================================================

        [Fact]
        public void Bc7FlagsAndTypesSanity()
        {
            Assert.Equal(
                Bc7Flags.C_PACK_BC7_FLAG_DEFAULT | Bc7Flags.C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA,
                Bc7Flags.RtEncodeBc7fFlags(false, true));
            Assert.Equal(
                Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL,
                Bc7Flags.RtEncodeBc7fFlags(true, false));

            Assert.True(Bc7Flags.Bc7fFlagsValid(0u));
            Assert.True(Bc7Flags.Bc7fFlagsValid(Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_FASTEST));
            Assert.True(Bc7Flags.Bc7fFlagsValid(Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_FASTER));
            Assert.True(Bc7Flags.Bc7fFlagsValid(Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_FAST));
            Assert.True(Bc7Flags.Bc7fFlagsValid(Bc7Flags.C_PACK_BC7_FLAG_DEFAULT));
            Assert.True(Bc7Flags.Bc7fFlagsValid(Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL));
            Assert.True(Bc7Flags.Bc7fFlagsValid(Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_NON_ANALYTICAL));
            Assert.False(Bc7Flags.Bc7fFlagsValid(Bc7Flags.C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA << 1));
            Assert.False(Bc7Flags.Bc7fFlagsValid(Bc7Flags.C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB));
            Assert.False(Bc7Flags.Bc7fFlagsValid(Bc7Flags.C_PACK_BC7_FLAG_NON_ANALYTICAL_RGB));
            Assert.False(Bc7Flags.Bc7fFlagsValid(Bc7Flags.C_PACK_BC7_FLAG_NON_ANALYTICAL_RGBA));

            // WriteBits32 / ReadBits32 round-trip across byte & 64-bit boundaries
            Bc7Block blk = default;
            uint wOfs = 0u;
            uint[] vals = { 0x40u, 0x5Au, 0x12345u, 0x7Fu, 0xDEADBEEFu, 0x1FFu, 0x3u };
            uint[] widths = { 7u, 8u, 17u, 7u, 32u, 9u, 2u };
            for (int i = 0; i < vals.Length; i++)
                Bc7u.WriteBits32(ref blk, ref wOfs, vals[i], widths[i]);
            uint rOfs = 0u;
            for (int i = 0; i < vals.Length; i++)
                Assert.Equal(vals[i], Bc7u.ReadBits32(in blk, ref rOfs, widths[i]));
            Assert.Equal(wOfs, rOfs);
        }

        // =====================================================================
        // bc7u/tests.rs golden & logical layer tests
        // =====================================================================

        [Fact]
        public void GoldenMode6()
        {
            Bc7Block b = default;
            SetBits(ref b, 0u, 7u, 0x40u);
            uint[] fields = { 0x40u, 0x20u, 1u, 2u, 3u, 4u, 127u, 126u };
            for (int k = 0; k < fields.Length; k++)
                SetBits(ref b, 7u + 7u * (uint)k, 7u, fields[k]);
            SetBits(ref b, 63u, 1u, 1u);
            SetBits(ref b, 64u, 1u, 0u);
            uint ofs = 65u;
            for (uint i = 0u; i < 16u; i++)
            {
                uint n = i == 0u ? 3u : 4u;
                SetBits(ref b, ofs, n, i);
                ofs += n;
            }
            Assert.Equal(128u, ofs);

            var px = new ColorRgba[16];
            Assert.True(Bc7u.UnpackBc7(in b, px));
            Assert.Equal(new ColorRgba(129, 3, 7, 255), px[0]);
            Assert.Equal(new ColorRgba(64, 4, 8, 252), px[15]);
            Assert.Equal(new ColorRgba(94, 4, 8, 253), px[8]);

            Assert.Equal(
                new uint[] { 7u, 14u, 21u, 28u, 35u, 42u, 49u, 56u },
                new uint[] { Bc7u.M6_R0_OFS, Bc7u.M6_R1_OFS, Bc7u.M6_G0_OFS, Bc7u.M6_G1_OFS, Bc7u.M6_B0_OFS, Bc7u.M6_B1_OFS, Bc7u.M6_A0_OFS, Bc7u.M6_A1_OFS });
            Assert.Equal((63u, 64u), (Bc7u.M6_P0_OFS, Bc7u.M6_P1_OFS));
            for (int i = 1; i < 16; i++)
                Assert.Equal(Bc7u.M6_INDEX_OFS[i - 1] + Bc7u.M6_INDEX_BITS[i - 1], Bc7u.M6_INDEX_OFS[i]);
            Assert.Equal(128u, Bc7u.M6_INDEX_OFS[15] + Bc7u.M6_INDEX_BITS[15]);

            var log = new LogBc7Block();
            Assert.True(Bc7uLogBlk.UnpackBc7Log(in b, log));
            Assert.Equal(new ColorRgba(0x40, 1, 3, 127), log.GetEndpointColor(0, 0));
            Assert.Equal(new ColorRgba(0x20, 2, 4, 126), log.GetEndpointColor(0, 1));
            Assert.Equal((byte)1, log.Pbits[0]);
            Assert.Equal((byte)0, log.Pbits[1]);
            for (int i = 0; i < 16; i++)
                Assert.Equal((byte)i, log.GetWeight(0, i));
        }

        [Fact]
        public void GoldenMode6FieldIsolation()
        {
            Bc7Block baseBlk = default;
            SetBits(ref baseBlk, 0u, 7u, 0x40u);
            var px = new ColorRgba[16];
            Assert.True(Bc7u.UnpackBc7(in baseBlk, px));
            for (int i = 0; i < 16; i++)
                Assert.Equal(new ColorRgba(0, 0, 0, 0), px[i]);

            Bc7Block b = baseBlk;
            SetBits(ref b, 64u, 1u, 1u);
            Assert.True(Bc7u.UnpackBc7(in b, px));
            Assert.Equal(new ColorRgba(0, 0, 0, 0), px[0]);

            b = baseBlk;
            SetBits(ref b, 56u, 7u, 127u);
            SetBits(ref b, 64u, 1u, 1u);
            SetBits(ref b, 84u, 4u, 15u);
            Assert.True(Bc7u.UnpackBc7(in b, px));
            for (int i = 0; i < 16; i++)
                Assert.Equal(i == 5 ? new ColorRgba(1, 1, 1, 255) : new ColorRgba(0, 0, 0, 0), px[i]);

            Assert.Equal(6, Bc7u.DetermineBc7Mode(in baseBlk));
            b = baseBlk;
            b[0] = (byte)(b[0] | 1);
            Assert.Equal(0, Bc7u.DetermineBc7Mode(in b));
            Assert.False(Bc7u.UnpackBc7Mode6(in b, px));
        }

        [Fact]
        public void GoldenMode5Rotation()
        {
            Bc7Block b = default;
            SetBits(ref b, 0u, 6u, 0x20u);
            SetBits(ref b, 6u, 2u, 1u); // rotation 1: swap R and A
            SetBits(ref b, 8u, 7u, 127u); // R0 -> 255
            SetBits(ref b, 58u, 8u, 255u); // A1
            SetBits(ref b, 97u, 1u, 1u);
            for (uint i = 1u; i < 16u; i++)
                SetBits(ref b, 98u + 2u * (i - 1u), 2u, 3u);

            var px = new ColorRgba[16];
            Assert.True(Bc7u.UnpackBc7(in b, px));
            Assert.Equal(new ColorRgba(84, 0, 0, 255), px[0]);
            for (int i = 1; i < 16; i++)
                Assert.Equal(new ColorRgba(255, 0, 0, 255), px[i]);
            Assert.Equal(1, Bc7u.DetermineBc7Mode4Or5Rotation(in b));
            Assert.Equal(-1, Bc7u.DetermineBc7Mode4IndexMode(in b));
        }

        [Fact]
        public void GoldenMode3Partition0()
        {
            Bc7Block b = default;
            SetBits(ref b, 0u, 4u, 8u);
            SetBits(ref b, 10u, 7u, 127u);
            SetBits(ref b, 94u, 1u, 1u);

            var px = new ColorRgba[16];
            Assert.True(Bc7u.UnpackBc7(in b, px));
            for (int i = 0; i < 16; i++)
            {
                ColorRgba expect = (i & 3) < 2 ? new ColorRgba(255, 1, 1, 255) : new ColorRgba(0, 0, 0, 255);
                Assert.Equal(expect, px[i]);
            }
        }

        [Fact]
        public void GoldenMode0AndMode4()
        {
            Bc7Block b = default;
            SetBits(ref b, 0u, 1u, 1u);
            SetBits(ref b, 5u, 4u, 15u);
            SetBits(ref b, 77u, 1u, 1u);
            var px = new ColorRgba[16];
            Assert.True(Bc7u.UnpackBc7(in b, px));
            for (int i = 0; i < 16; i++)
            {
                byte s = Bc7Tables.G_BC7_PARTITION3[i];
                Assert.Equal(s == 0 ? new ColorRgba(255, 8, 8, 255) : new ColorRgba(0, 0, 0, 255), px[i]);
            }

            b = default;
            SetBits(ref b, 0u, 5u, 16u);
            SetBits(ref b, 7u, 1u, 1u);
            SetBits(ref b, 13u, 5u, 31u);
            SetBits(ref b, 44u, 6u, 63u);
            SetBits(ref b, 50u + 1u, 2u, 3u);
            SetBits(ref b, 81u + 2u, 3u, 7u);
            Assert.True(Bc7u.UnpackBc7(in b, px));
            Assert.Equal(new ColorRgba(0, 0, 0, 0), px[0]);
            Assert.Equal(new ColorRgba(255, 0, 0, 255), px[1]);
            Assert.Equal(1, Bc7u.DetermineBc7Mode4IndexMode(in b));
        }

        [Fact]
        public void InvalidBlockIsRejectedUntouched()
        {
            Bc7Block b = default;
            var px = new ColorRgba[16];
            Array.Fill(px, new ColorRgba(7, 7, 7, 7));
            Assert.False(Bc7u.UnpackBc7(in b, px));
            for (int i = 0; i < 16; i++)
                Assert.Equal(new ColorRgba(7, 7, 7, 7), px[i]);
            Assert.Equal(-1, Bc7u.DetermineBc7Mode(in b));

            var log = new LogBc7Block();
            Assert.False(Bc7uLogBlk.UnpackBc7Log(in b, log));
            Assert.Equal((sbyte)-1, log.Mode);
        }

        [Fact]
        public void LogRoundTripAndDecodeMatchRandom()
        {
            var rng = new Lcg(0x123456789ABCDEF0ul);
            var log = new LogBc7Block();
            var canon = new LogBc7Block();
            var pxDirect = new ColorRgba[16];
            var pxLog = new ColorRgba[16];
            var pxCanon = new ColorRgba[16];
            var pxPacked2 = new ColorRgba[16];

            for (uint iter = 0u; iter < 200_000u; iter++)
            {
                Bc7Block b = RandomBlockOfMode(ref rng, iter & 7u);

                Assert.True(Bc7uLogBlk.UnpackBc7Log(in b, log));
                Assert.True(Bc7uLogBlk.ValidateLogBlk(log));

                Bc7Block packed = default;
                Assert.True(Bc7uLogBlk.PackBc7(log, ref packed));
                Assert.Equal(b, packed);

                Assert.True(Bc7u.UnpackBc7(in b, pxDirect));
                Assert.True(Bc7uLogBlk.UnpackBc7LogToPixels(log, pxLog));
                Assert.True(pxDirect.AsSpan().SequenceEqual(pxLog));

                for (uint y = 0u; y < 4u; y++)
                {
                    for (uint x = 0u; x < 4u; x++)
                    {
                        Assert.True(Bc7uLogBlk.UnpackBc7Texel(log, out ColorRgba t, x, y));
                        Assert.Equal(pxLog[x + y * 4u], t);
                    }
                }

                canon.CopyFrom(log);
                Bc7uLogBlk.CanonicalizeEndpoints(canon);
                Assert.True(Bc7uLogBlk.ValidateLogBlk(canon));
                Assert.True(Bc7uLogBlk.UnpackBc7LogToPixels(canon, pxCanon));
                Assert.True(pxCanon.AsSpan().SequenceEqual(pxDirect));

                Bc7Block packed2 = default;
                Assert.True(Bc7uLogBlk.PackBc7(canon, ref packed2));
                Assert.True(Bc7u.UnpackBc7(in packed2, pxPacked2));
                Assert.True(pxPacked2.AsSpan().SequenceEqual(pxDirect));

                Assert.True(Bc7uLogBlk.CompareBlockFull(log, log));
                Assert.True(Bc7uLogBlk.CompareBlockConfigs(log, canon, true));
            }
        }

        [Fact]
        public void PackAnyValidLogBlkIsLosslessInPixels()
        {
            var rng = new Lcg(42ul);
            var pxLog = new ColorRgba[16];
            var px = new ColorRgba[16];

            for (uint iter = 0u; iter < 100_000u; iter++)
            {
                LogBc7Block log = RandomValidLogBlk(ref rng, iter & 7u);
                Assert.True(Bc7uLogBlk.UnpackBc7LogToPixels(log, pxLog));
                Bc7Block phys = default;
                Assert.True(Bc7uLogBlk.PackBc7(log, ref phys));
                Assert.True(Bc7u.UnpackBc7(in phys, px));
                Assert.True(px.AsSpan().SequenceEqual(pxLog));
            }
        }

        [Fact]
        public void EndpointDpcmRoundTrip()
        {
            var rng = new Lcg(7ul);
            Span<byte> residuals = stackalloc byte[8];
            Span<byte> bits = stackalloc byte[2];

            for (uint iter = 0u; iter < 50_000u; iter++)
            {
                LogBc7Block pred = RandomValidLogBlk(ref rng, iter & 7u);
                LogBc7Block log = RandomValidLogBlk(ref rng, (iter >> 3) & 7u);
                uint predSubset = rng.Below(pred.NumPartitions);
                uint subset = rng.Below(log.NumPartitions);

                residuals.Clear();
                bits.Clear();
                LogBc7Block enc = log.Clone();
                Bc7uLogBlk.EndpointDpcm(
                    false, pred, predSubset, enc, subset, residuals, out uint numResiduals, bits, out uint numPbits);
                Assert.Equal(log, enc);
                Assert.Equal(log.GetNumComps() * 2u, numResiduals);

                LogBc7Block dec = log.Clone();
                for (int e = 0; e < 2; e++)
                {
                    for (int c = 0; c < 4; c++)
                        dec.SetEndpoint((int)subset, e, c, 0);
                }
                int npb = (int)numPbits;
                for (int p = 0; p < npb; p++)
                    dec.Pbits[(int)subset * npb + p] ^= 1;

                Bc7uLogBlk.EndpointDpcm(
                    true, pred, predSubset, dec, subset, residuals, out _, bits, out _);

                Assert.Equal(log, dec);
            }
        }

        [Fact]
        public void WeightQuantTables()
        {
            for (uint bits = 2u; bits <= 4u; bits++)
            {
                for (uint i = 0u; i < (1u << (int)bits); i++)
                    Assert.Equal(i, Bc7uLogBlk.QuantWeight(Bc7uLogBlk.DequantWeight(i, bits), bits));
                Assert.Equal((byte)0, Bc7uLogBlk.QuantWeight(-5, bits));
                Assert.Equal((byte)((1u << (int)bits) - 1u), Bc7uLogBlk.QuantWeight(1000, bits));
            }
            // Ties go to the lower index: weights2 = 0, 21, 43, 64; 32 is 11 from 21 and 11 from 43
            Assert.Equal((byte)1, Bc7uLogBlk.QuantWeight(32, 2u));
            Assert.Equal(65, Bc7uLogBlk.GetWeightQuantTable(2u).Length);
            Assert.Equal(65, Bc7uLogBlk.GetWeightQuantTable(3u).Length);
            Assert.Equal(65, Bc7uLogBlk.GetWeightQuantTable(4u).Length);
            Assert.True(Bc7uLogBlk.GetWeightQuantTable(1u).IsEmpty);
            Assert.True(Bc7uLogBlk.GetWeightQuantTable(5u).IsEmpty);
        }

        [Fact]
        public void SolidBlocks()
        {
            var rng = new Lcg(99ul);
            var log = new LogBc7Block();
            var px = new ColorRgba[16];

            for (int iter = 0; iter < 2000; iter++)
            {
                ColorRgba c = rng.NextColor();
                Bc7uLogBlk.CreateSolidBlk(log, c);
                Assert.True(Bc7uLogBlk.ValidateLogBlk(log));
                Assert.True(Bc7uLogBlk.IsSolidBlk(log));
                Assert.True(Bc7u.IsSolidBlk(log));
                Assert.True(Bc7uLogBlk.UnpackBc7LogToPixels(log, px));
                for (int i = 0; i < 16; i++)
                    Assert.Equal(c, px[i]);

                Bc7fPack.PackMode5Solid(out Bc7Block phys, c);
                Assert.True(Bc7u.UnpackBc7(in phys, px));
                for (int i = 0; i < 16; i++)
                    Assert.Equal(c, px[i]);

                Bc7Block phys2 = default;
                Assert.True(Bc7uLogBlk.PackBc7(log, ref phys2));
                Assert.Equal(phys, phys2);
            }
        }

        [Fact]
        public void PackEndpointsInRange()
        {
            var rng = new Lcg(5ul);
            Span<ColorRgba> src = stackalloc ColorRgba[2];
            Span<ColorRgba> dst = stackalloc ColorRgba[2];
            Span<byte> pb = stackalloc byte[2];

            for (uint iter = 0u; iter < 20_000u; iter++)
            {
                uint mode = iter & 7u;
                src[0] = rng.NextColor();
                src[1] = rng.NextColor();
                EndpointFormat fmt = Bc7uLogBlk.G_ENDPOINT_FORMATS[(int)mode];

                for (int pass = 0; pass < 2; pass++)
                {
                    dst.Clear();
                    pb[0] = 9;
                    pb[1] = 9;
                    if (pass == 1)
                        Bc7uLogBlk.PackEndpointsInt(mode, src, dst, pb);
                    else
                        Bc7uLogBlk.PackEndpoints(mode, src, dst, pb);

                    Assert.True(pb[0] <= 1 && pb[1] <= 1);
                    for (int e = 0; e < 2; e++)
                    {
                        for (int c = 0; c < 3; c++)
                            Assert.True(dst[e][c] < (1u << fmt.NumRgbBits));
                        if (fmt.NumABits != 0)
                            Assert.True(dst[e][3] < (1u << fmt.NumABits));
                    }
                }
            }
        }

        [Fact]
        public void RandomBlocksNeverPanic()
        {
            var rng = new Lcg(0xDEADBEEFul);
#if DEBUG
            int n = 300_000;
#else
            int n = 1_000_000;
#endif
            var px = new ColorRgba[16];
            var log = new LogBc7Block();
            for (int i = 0; i < n; i++)
            {
                Bc7Block b = rng.NextBlock();
                bool ok = Bc7u.UnpackBc7(in b, px);
                Assert.Equal(b[0] != 0, ok);
                Assert.Equal(ok, Bc7uLogBlk.UnpackBc7Log(in b, log));
                _ = Bc7u.DetermineBc7Mode4IndexMode(in b);
                _ = Bc7u.DetermineBc7Mode4Or5Rotation(in b);
            }
        }

        [Fact]
        public void RandomLogBlocksNeverPanicRelease()
        {
#if DEBUG
            // Caller-error inputs trigger Debug.Assert (matching Rust cfg!(debug_assertions) & C++ Debug asserts).
            return;
#else
            var rng = new Lcg(31337ul);
            var log = new LogBc7Block();
            var pred = new LogBc7Block();
            var px = new ColorRgba[16];
            Span<ColorRgba> e = stackalloc ColorRgba[2];
            Span<ColorRgba> dst = stackalloc ColorRgba[2];
            Span<byte> res = stackalloc byte[8];
            Span<byte> pb = stackalloc byte[2];
            Span<byte> fixedPb = stackalloc byte[2] { 1, 0 };

            unchecked
            {
                for (int iter = 0; iter < 300_000; iter++)
                {
                    Bc7Block r = rng.NextBlock();
                    Bc7Block r2 = rng.NextBlock();
                    Bc7Block r3 = rng.NextBlock();
                    Bc7Block r4 = rng.NextBlock();

                    log.Mode = (sbyte)r[0];
                    log.NumPartitions = (byte)(r[1] % 5);
                    log.PatternBits = r[2];
                    log.PatternIndex = r[3];
                    log.NumPlanes = (byte)(r[4] % 4);
                    log.DpRotationIndex = (byte)(r[5] % 6);
                    log.Mode4IndexSelector = (byte)(r[6] % 3);
                    log.EndpointBits[0] = (byte)(r[7] % 10);
                    log.EndpointBits[1] = (byte)(r[8] % 10);

                    log.SetEndpointColor(0, 0, new ColorRgba(r2[0], r2[1], r2[2], r2[3]));
                    log.SetEndpointColor(0, 1, new ColorRgba(r2[4], r2[5], r2[6], r2[7]));
                    log.SetEndpointColor(1, 0, new ColorRgba(r2[8], r2[8], r2[8], r2[8]));
                    log.SetEndpointColor(1, 1, new ColorRgba(r2[9], r2[9], r2[9], r2[9]));
                    log.SetEndpointColor(2, 0, new ColorRgba(r2[10], r2[10], r2[10], r2[10]));
                    log.SetEndpointColor(2, 1, new ColorRgba(r2[11], r2[11], r2[11], r2[11]));

                    log.WeightBits[0] = (byte)(r[9] % 6);
                    log.WeightBits[1] = (byte)(r[10] % 6);
                    r3.CopyTo(log.GetWeightsSpan(0));
                    r4.CopyTo(log.GetWeightsSpan(1));
                    log.NumPbits = (byte)(r[11] % 8);
                    log.SharedPbits = (r[12] & 1) != 0;
                    log.Pbits[0] = r[13];
                    log.Pbits[1] = r[14];
                    log.Pbits[2] = r[15];
                    log.Pbits[3] = 1;
                    log.Pbits[4] = 0;
                    log.Pbits[5] = 3;

                    _ = Bc7uLogBlk.UnpackBc7LogToPixels(log, px);
                    _ = Bc7uLogBlk.UnpackBc7Texel(log, out _, (uint)(r[0] & 7), (uint)(r[1] & 7));
                    Bc7Block dummyPhys = default;
                    _ = Bc7uLogBlk.PackBc7(log, ref dummyPhys);
                    _ = Bc7uLogBlk.ValidateLogBlk(log);
                    _ = Bc7uLogBlk.IsSolidBlk(log);
                    _ = Bc7uLogBlk.CompareBlockFull(log, log);

                    e.Clear();
                    Bc7uLogBlk.UnpackEndpoints(log, e, (uint)(r[2] & 3));
                    Bc7uLogBlk.SetEndpoints(log, (uint)(r[3] & 3), e, fixedPb);

                    res.Clear();
                    pb.Clear();
                    pred.CopyFrom(log);
                    Bc7uLogBlk.EndpointDpcm(
                        (r[4] & 1) != 0, pred, (uint)(r[5] & 3), log, (uint)(r[6] & 3),
                        res, out _, pb, out _);

                    Bc7uLogBlk.CanonicalizeEndpoints(log);
                    dst.Clear();
                    Bc7uLogBlk.PackEndpoints((uint)(r[7] & 15), e, dst, pb);
                    Bc7uLogBlk.PackEndpointsInt((uint)(r[8] & 15), e, dst, pb);
                    Bc7uLogBlk.InitLogBlk(log, (uint)(r[9] & 15));
                    _ = Bc7uLogBlk.QuantWeight(r[10], (uint)(r[11] & 7));
                    _ = Bc7uLogBlk.DequantWeight(r[12], (uint)(r[13] & 7));
                }
            }
#endif
        }

        // =====================================================================
        // C++ oracle golden DEC vectors (rust/bc7f/tests/golden_cpp.txt)
        // =====================================================================

        [Fact]
        public void MatchesCppGoldenDecVectors()
        {
            string repoRoot = FindRepoRoot();
            string goldenPath = Path.Combine(repoRoot, "rust", "bc7f", "tests", "golden_cpp.txt");
            string[] lines = File.ReadAllLines(goldenPath);

            int decCount = 0;
            var px = new ColorRgba[16];
            var pxSpan = new ColorRgba[16];
            var px2 = new ColorRgba[16];
            var log = new LogBc7Block();

            for (int lineIdx = 0; lineIdx < lines.Length; lineIdx++)
            {
                string line = lines[lineIdx].Trim();
                if (line.Length == 0 || line[0] == '#')
                    continue;

                string[] cols = line.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries);
                if (cols[0] != "DEC")
                    continue;

                Assert.Equal(9, cols.Length);

                byte[] blkBytes = ParseHex(cols[1], 16);
                Bc7Block blk = Bc7Block.FromBytes(blkBytes);
                bool wantOk = cols[2] == "1";
                byte[] wantPx = ParseHex(cols[3], 64);
                bool wantOk2 = cols[4] == "1";
                bool wantOk3 = cols[5] == "1";
                byte[] wantPhys2 = ParseHex(cols[6], 16);
                bool wantOk4 = cols[7] == "1";
                byte[] wantPx2 = ParseHex(cols[8], 64);

                Array.Clear(px, 0, px.Length);
                bool ok = Bc7u.UnpackBc7(in blk, px);
                Assert.Equal(wantOk, ok);

                Array.Clear(pxSpan, 0, pxSpan.Length);
                bool okSpan = Bc7u.UnpackBc7(blkBytes, pxSpan);
                Assert.Equal(wantOk, okSpan);

                if (ok)
                {
                    Assert.Equal(wantPx, PixelsToBytes(px));
                    Assert.Equal(wantPx, PixelsToBytes(pxSpan));
                }

                bool ok2 = Bc7uLogBlk.UnpackBc7Log(in blk, log);
                Assert.Equal(wantOk2, ok2);
                if (ok2)
                {
                    Bc7Block phys2 = default;
                    bool ok3 = Bc7uLogBlk.PackBc7(log, ref phys2);
                    Assert.Equal(wantOk3, ok3);
                    if (ok3)
                        Assert.Equal(wantPhys2, phys2.ToArray());

                    Array.Clear(px2, 0, px2.Length);
                    bool ok4 = Bc7uLogBlk.UnpackBc7LogToPixels(log, px2);
                    Assert.Equal(wantOk4, ok4);
                    if (ok4)
                    {
                        Assert.Equal(wantPx2, PixelsToBytes(px2));
                        for (uint y = 0u; y < 4u; y++)
                        {
                            for (uint x = 0u; x < 4u; x++)
                            {
                                Assert.True(Bc7uLogBlk.UnpackBc7Texel(log, out ColorRgba t, x, y));
                                Assert.Equal(px2[x + y * 4u], t);
                                Assert.Equal(t, Bc7uLogBlk.UnpackBc7Texel(log, x, y));
                            }
                        }
                    }
                }

                decCount++;
            }

            Assert.Equal(64, decCount);
        }
    }
}
