// XuastcDecoderTests.cs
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

// Unit and golden integration tests ported 1-to-1 from:
// - rust/xuastc-dec/src/xuastc/block_dec.rs
// - rust/xuastc-dec/src/decoder.rs
// - rust/xuastc-dec/tests/xuastc_level.rs
// - rust/xuastc-dec/tests/decoder.rs
// Plus C#-specific tests for IZstdDecompressor seam (null for arith, MissingProvider for Zstd),
// ParallelFor hooks, negative Threads coercion, and checked overflow safety.

using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Runtime.CompilerServices;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using BasisUniversal.AstcHelpers;
using BasisUniversal.Bc7f;
using BasisUniversal.XuastcDec;
using BasisUniversal.XuastcDec.Ktx2;
using BasisUniversal.XuastcDec.Xuastc;
using BasisUniversal.XuastcDec.ZstdSharp;
using Xunit;
using Decoder = BasisUniversal.XuastcDec.Decoder;

namespace BasisUniversal.Tests
{
    public class XuastcDecoderTests
    {
        private const ulong FNV_BASIS = 0xCBF2_9CE4_8422_2325ul;
        private const ulong FNV_PRIME = 0x0000_0100_0000_01B3ul;

        // Golden logical-block FNV-1a 64 hashes from rust/xuastc-dec/tests/xuastc_level.rs
        private static readonly (string Name, byte Syntax, ulong GoldenHash)[] LevelFiles =
        {
            ("lake_xuastc_arith.ktx2", 0, 0x0876_40A7_7B49_6D89ul),
            ("lake_xuastc_zstd.ktx2", 2, 0xCDD9_F2D2_AD66_296Eul),
            ("l_arith_12x12_alpha_legacy.ktx2", 0, 0xFAD7_320B_6C27_73B8ul),
            ("l_hybrid_12x12_alpha_legacy.ktx2", 1, 0xFAD7_320B_6C27_73B8ul),
            ("l_zstd_12x12_alpha_legacy.ktx2", 2, 0xFAD7_320B_6C27_73B8ul),
            ("s_arith_6x5_q50_stripes.ktx2", 3, 0xFC21_B8AF_1D6B_C4CFul),
            ("s_hybrid_6x5_q50_stripes.ktx2", 4, 0x5A28_A821_B972_6D33ul),
            ("s_zstd_6x5_q50_stripes.ktx2", 5, 0x5A28_A821_B972_6D33ul),
            ("c_arith_8x8_mips_primed.ktx2", 3, 0xA5D9_0DAE_E2E1_2F5Cul),
            ("c_hybrid_8x8_primed.ktx2", 4, 0xCC44_1F16_5398_D826ul),
        };

        // Golden ASTC, deblocked RGBA8, and non-deblocked RGBA8 FNV-1a 64 hashes from rust/xuastc-dec/tests/decoder.rs
        private static readonly (string Name, uint Images, ulong HashAstc, ulong HashDb, ulong HashNoDb, string DefIs)[] DecoderFiles =
        {
            ("lake_xuastc_arith.ktx2", 1u, 0x8D01_0FF9_01C3_C9C8ul, 0x218F_D8A2_FD9A_F2CCul, 0x0965_5BB6_37AC_D104ul, "nodb"),
            ("lake_xuastc_zstd.ktx2", 1u, 0x788C_4BBB_617E_FD9Aul, 0x706D_AAC7_EEA7_5079ul, 0x2F67_BCAA_CDF3_B5ACul, "nodb"),
            ("xuastc_gap1_halving_s0.ktx2", 1u, 0xDEEE_9DF1_C2DA_0028ul, 0x2283_0488_DA07_AC99ul, 0xD683_BC01_2A04_05BBul, "nodb"),
            ("xuastc_gap2_endpoints_all64_s0.ktx2", 1u, 0x3A0D_00F7_6684_2945ul, 0x338E_2980_E4C6_AE29ul, 0x5AFB_BB93_1DAB_E5E5ul, "nodb"),
            ("xuastc_gap3_idct_order_q45_s0.ktx2", 1u, 0x54CF_3B44_E736_BF08ul, 0xC94A_443D_15D4_645Aul, 0x706D_BA27_A3B5_CE63ul, "nodb"),
            ("xuastc_gap4_dct_mag256_q100_s2.ktx2", 1u, 0xAC67_A97A_29F2_09E0ul, 0xE1FF_EB22_7AA0_8BF2ul, 0x7E58_DBE1_B1EB_91B2ul, "nodb"),
            ("c_arith_8x8_mips_primed.ktx2", 9u, 0x355F_6A39_D6B8_C4A1ul, 0xE9A8_C147_E689_6640ul, 0xCD4F_050A_68B3_A506ul, "nodb"),
            ("c_hybrid_8x8_primed.ktx2", 1u, 0x87C7_5168_E2EE_4AACul, 0x6932_3203_D2F9_4956ul, 0x318E_D806_D99D_C31Cul, "nodb"),
            ("l_arith_12x12_alpha_legacy.ktx2", 1u, 0x9689_6C70_B9BC_E3C0ul, 0x79BF_5511_3BC8_1C0Dul, 0x6AE4_6F21_8AF5_C944ul, "db"),
            ("l_hybrid_12x12_alpha_legacy.ktx2", 1u, 0x9689_6C70_B9BC_E3C0ul, 0x79BF_5511_3BC8_1C0Dul, 0x6AE4_6F21_8AF5_C944ul, "db"),
            ("l_zstd_12x12_alpha_legacy.ktx2", 1u, 0x9689_6C70_B9BC_E3C0ul, 0x79BF_5511_3BC8_1C0Dul, 0x6AE4_6F21_8AF5_C944ul, "db"),
            ("s_arith_6x5_q50_stripes.ktx2", 1u, 0x6562_FC8F_3C41_882Eul, 0x4721_2A77_0C53_50DBul, 0xCCC1_4E9F_4A8A_0D0Ful, "nodb"),
            ("s_hybrid_6x5_q50_stripes.ktx2", 1u, 0xCD47_10E8_CB71_F0BEul, 0x7890_492A_13A2_C833ul, 0x1DB3_90C5_AB50_CDD9ul, "nodb"),
            ("s_zstd_6x5_q50_stripes.ktx2", 1u, 0xCD47_10E8_CB71_F0BEul, 0x7890_492A_13A2_C833ul, 0x1DB3_90C5_AB50_CDD9ul, "nodb"),
        };

        // Golden BC7 FNV-1a 64 hashes across all 12 flag combinations from rust/xuastc-dec/tests/decoder.rs
        private static readonly (string Name, ulong GoldenHash)[] Bc7Files =
        {
            ("lake_xuastc_arith.ktx2", 0x908E_5F2B_8045_A103ul),
            ("lake_xuastc_zstd.ktx2", 0x52E1_F3C6_BC66_25CBul),
            ("c_arith_8x8_mips_primed.ktx2", 0xC843_3552_1B93_4E51ul),
            ("c_hybrid_8x8_primed.ktx2", 0x5C02_9D94_5649_3DCDul),
            ("l_arith_12x12_alpha_legacy.ktx2", 0x71CE_C872_752E_665Ful),
            ("l_hybrid_12x12_alpha_legacy.ktx2", 0x71CE_C872_752E_665Ful),
            ("l_zstd_12x12_alpha_legacy.ktx2", 0x71CE_C872_752E_665Ful),
            ("s_arith_6x5_q50_stripes.ktx2", 0xE9CE_9B16_B1B3_53A9ul),
            ("s_hybrid_6x5_q50_stripes.ktx2", 0xFBA1_B7CC_4A81_A599ul),
            ("s_zstd_6x5_q50_stripes.ktx2", 0xFBA1_B7CC_4A81_A599ul),
        };

        private static readonly byte[] EmptyZstdFrame =
        {
            0x28, 0xB5, 0x2F, 0xFD, 0x20, 0x01, 0x0B, 0x00, 0x00, 0x03,
        };

        private static string RepoRoot([CallerFilePath] string callerPath = "")
        {
            // callerPath = .../basis_universal/csharp/tests/BasisUniversal.Tests/XuastcDecoderTests.cs
            string dir = Path.GetDirectoryName(callerPath)!;
            return Path.GetFullPath(Path.Combine(dir, "..", "..", ".."));
        }

        private static string DataPath(string name)
        {
            string root = RepoRoot();
            if (name.StartsWith("lake_xuastc_", StringComparison.Ordinal) || name.StartsWith("xuastc_gap", StringComparison.Ordinal))
                return Path.Combine(root, "test_files", name);
            return Path.Combine(root, "rust", "xuastc-dec", "tests", "data", name);
        }

        private static ulong Fnv(ulong h, ReadOnlySpan<byte> bytes)
        {
            unchecked
            {
                for (int i = 0; i < bytes.Length; i++)
                    h = (h ^ bytes[i]) * FNV_PRIME;
                return h;
            }
        }

        private static void HashBlock(ref ulong h, LogAstcBlock b)
        {
            Span<byte> tmp = stackalloc byte[4];
            tmp[0] = b.SolidColorFlagLdr ? (byte)1 : (byte)0;
            tmp[1] = b.DualPlane ? (byte)1 : (byte)0;
            tmp[2] = b.GridWidth;
            tmp[3] = b.GridHeight;
            h = Fnv(h, tmp);

            if (b.SolidColorFlagLdr)
            {
                Span<byte> c2 = stackalloc byte[2];
                for (int i = 0; i < 4; i++)
                {
                    BinaryPrimitives.WriteUInt16LittleEndian(c2, b.SolidColor[i]);
                    h = Fnv(h, c2);
                }
                return;
            }

            tmp[0] = b.WeightIseRange;
            tmp[1] = b.EndpointIseRange;
            tmp[2] = b.ColorComponentSelector;
            tmp[3] = b.NumPartitions;
            h = Fnv(h, tmp);

            Span<byte> pid = stackalloc byte[2];
            BinaryPrimitives.WriteUInt16LittleEndian(pid, b.PartitionId);
            h = Fnv(h, pid);
            h = Fnv(h, b.ColorEndpointModes);

            int ne = (int)AstcConstants.GetNumCemValues(b.ColorEndpointModes[0]) * b.NumPartitions;
            h = Fnv(h, b.Endpoints.AsSpan(0, ne));
            int nw = b.GridWidth * b.GridHeight * (b.DualPlane ? 2 : 1);
            h = Fnv(h, b.Weights.AsSpan(0, nw));
        }

        private static ExpectedLayout ExpectedOf(in Ktx2Image img) =>
            new ExpectedLayout(img.BlockWidth, img.BlockHeight, img.BlocksX, img.BlocksY);

        private static byte[] HostileFullZstd(uint dim, ReadOnlySpan<byte> side0)
        {
            // marker 1 (5), bsi 0 (4), srgb 0 (1), width (16), height (16), alpha 0 (1), dct 0 (1)
            ulong acc = 1ul | ((ulong)dim << 10) | ((ulong)dim << 26);
            Span<byte> le8 = stackalloc byte[8];
            BinaryPrimitives.WriteUInt64LittleEndian(le8, acc);
            var raw = new byte[7];
            le8.Slice(0, 6).CopyTo(raw);
            raw[6] = 0xAF;

            var d = new List<byte>(85 + raw.Length + side0.Length);
            d.Add(Level.SYNTAX_FULL_ZSTD);
            Span<byte> u4 = stackalloc byte[4];
            BinaryPrimitives.WriteUInt32LittleEndian(u4, (uint)raw.Length);
            d.AddRange(u4.ToArray());

            for (int k = 0; k < BlockDec.FULL_ZSTD_NUM_SIDE; k++)
            {
                uint l = k == 0 ? (uint)side0.Length : 0u;
                BinaryPrimitives.WriteUInt32LittleEndian(u4, l);
                d.AddRange(u4.ToArray());
            }
            while (d.Count < 85)
                d.Add(0);
            d.AddRange(raw);
            for (int i = 0; i < side0.Length; i++)
                d.Add(side0[i]);
            return d.ToArray();
        }

        private sealed class CollectSink : IBlockSink
        {
            public readonly List<(uint Bx, uint By, LogAstcBlock Blk, BlockMeta Meta)> Items =
                new List<(uint, uint, LogAstcBlock, BlockMeta)>();

            public XuastcError Put(uint bx, uint by, LogAstcBlock blk, BlockMeta meta)
            {
                Items.Add((bx, by, blk.Clone(), meta));
                return XuastcError.Ok;
            }
        }

        // =====================================================================
        // Unit tests ported from block_dec.rs
        // =====================================================================

        [Fact]
        public void WrapAddMatchesCpp()
        {
            for (uint levels = 1u; levels <= 64u; levels++)
            {
                for (uint a = 0u; a < levels; a++)
                {
                    for (uint b = 0u; b <= 300u; b++)
                    {
                        uint s = a + b;
                        if (s >= levels) s -= levels;
                        if (s >= levels) s %= levels;
                        Assert.Equal(s, BlockDec.DpcmWrapAdd(a, b, levels));
                    }
                }
            }
        }

        [Fact]
        public void FullZstdLevelHeaderRejectsZeroDimensions()
        {
            static byte[] PackHdr(uint width, uint height)
            {
                ulong bits = (ulong)BlockDec.HEADER_MARKER | ((ulong)width << 10) | ((ulong)height << 26);
                byte[] buf = new byte[8];
                BinaryPrimitives.WriteUInt64LittleEndian(buf, bits);
                return buf;
            }

            (uint W, uint H)[] bad = { (0u, 4u), (4u, 0u), (0u, 0u) };
            foreach ((uint w, uint h) in bad)
            {
                byte[] buf = PackHdr(w, h);
                var rb = new BitwiseDecoder(buf);
                XuastcError err = BlockDec.DecodeFullZstdLevelHeader(ref rb, out _);
                Assert.Equal(XuastcError.InvalidDimensions(w, h), err);
            }

            byte[] okBuf = PackHdr(4u, 4u);
            var rbOk = new BitwiseDecoder(okBuf);
            XuastcError okErr = BlockDec.DecodeFullZstdLevelHeader(ref rbOk, out LevelHeader hdr);
            Assert.True(okErr.IsOk);
            Assert.Equal((4u, 4u, 1u, 1u), (hdr.Width, hdr.Height, hdr.NumBlocksX, hdr.NumBlocksY));
        }

        [Fact]
        public void DecodeValuesAllInRange()
        {
            byte[] bytes = new byte[32];
            byte[] output = new byte[18];
            int[] totals = { 1, 2, 3, 4, 5, 6, 8, 12, 16, 18 };
            for (uint range = 4u; range <= 20u; range++)
            {
                uint levels = AstcConstants.GetIseLevels(range)!.Value;
                for (uint seed = 0u; seed < 200u; seed++)
                {
                    unchecked
                    {
                        for (int i = 0; i < 32; i++)
                            bytes[i] = (byte)((seed * 2_654_435_761u) >> (i % 24));
                    }
                    foreach (int total in totals)
                    {
                        var rb = new BitwiseDecoder(bytes);
                        XuastcError err = BlockDec.DecodeValues(ref rb, total, range, output);
                        Assert.True(err.IsOk);
                        for (int k = 0; k < total; k++)
                            Assert.True(output[k] < levels, $"range {range} total {total}");
                    }
                }
            }
        }

        // =====================================================================
        // Unit tests ported from decoder.rs
        // =====================================================================

        [Fact]
        public void DefaultBudgetsAcceptLargestValidLevelAtEveryBlockSize()
        {
            DecodeParams def = DecodeParams.CreateDefault();
            for (int i = 0; i < (int)AstcConstants.NUM_ASTC_BLOCK_SIZES; i++)
            {
                uint bw = AstcTables.G_ASTC_BLOCK_SIZES[i].Width;
                uint bh = AstcTables.G_ASTC_BLOCK_SIZES[i].Height;
                Assert.True(Decoder.CheckPixelBudget(16384u, 16384u, def.PixelBudget, out _));
                ulong blocks = (ulong)LevelHeader.DivCeil(16384u, bw) * (ulong)LevelHeader.DivCeil(16384u, bh);
                Assert.True(blocks <= Level.DEFAULT_MAX_BLOCKS, $"{bw}x{bh}: {blocks}");
            }

            Assert.False(Decoder.CheckPixelBudget(16385u, 16384u, Decoder.DEFAULT_MAX_PIXELS, out DecodeError err));
            Assert.Equal(DecodeError.TooLarge(16385ul * 16384ul, Decoder.DEFAULT_MAX_PIXELS), err);
        }

        [Fact]
        public void ParamsDefaultsThreadsAndNegativeCoercion()
        {
            DecodeParams p = DecodeParams.CreateDefault();
            Assert.Equal(1, p.Threads);
            Assert.Equal(1u, p.EffectiveThreads());
            Assert.Null(p.MaxPixels);
            Assert.Equal(Decoder.DEFAULT_MAX_PIXELS, p.PixelBudget);
            Assert.Equal(Deblocking.FileDefault, p.Deblocking);
            Assert.False(p.Bc7HighQuality);
            Assert.False(p.Bc7ExactOpaqueAlpha);
            Assert.Null(p.ParallelFor);

            Assert.True(p.WithThreads(0).EffectiveThreads() >= 1u);
            Assert.Equal(7u, p.WithThreads(7).EffectiveThreads());
            Assert.Equal(1u, p.WithThreads(-1).EffectiveThreads());
            Assert.Equal(1u, p.WithThreads(-100).EffectiveThreads());
            Assert.Equal(5ul, p.WithMaxPixels(5ul).PixelBudget);

            LevelDecodeParams lp = LevelDecodeParams.CreateDefault();
            Assert.Equal(1, lp.Threads);
            Assert.Equal(1u, lp.EffectiveThreads());
            Assert.True(lp.WithThreads(0).EffectiveThreads() >= 1u);
            Assert.Equal(4u, lp.WithThreads(4).EffectiveThreads());
            Assert.Equal(1u, lp.WithThreads(-7).EffectiveThreads());
        }

        // =====================================================================
        // Zstd seam & zero-dependency arith verification
        // =====================================================================

        [Fact]
        public void ArithStreamsDecodeWithNullZstdProvider()
        {
            (string Name, ulong HashAstc, ulong HashDb, ulong HashNoDb, ulong HashBc7)[] arithFiles =
            {
                ("lake_xuastc_arith.ktx2", 0x8D01_0FF9_01C3_C9C8ul, 0x218F_D8A2_FD9A_F2CCul, 0x0965_5BB6_37AC_D104ul, 0x908E_5F2B_8045_A103ul),
                ("c_arith_8x8_mips_primed.ktx2", 0x355F_6A39_D6B8_C4A1ul, 0xE9A8_C147_E689_6640ul, 0xCD4F_050A_68B3_A506ul, 0xC843_3552_1B93_4E51ul),
                ("l_arith_12x12_alpha_legacy.ktx2", 0x9689_6C70_B9BC_E3C0ul, 0x79BF_5511_3BC8_1C0Dul, 0x6AE4_6F21_8AF5_C944ul, 0x71CE_C872_752E_665Ful),
                ("s_arith_6x5_q50_stripes.ktx2", 0x6562_FC8F_3C41_882Eul, 0x4721_2A77_0C53_50DBul, 0xCCC1_4E9F_4A8A_0D0Ful, 0xE9CE_9B16_B1B3_53A9ul),
            };

            foreach (var f in arithFiles)
            {
                byte[] data = File.ReadAllBytes(DataPath(f.Name));
                // Explicitly pass zstd: null!
                Decoder dec = Decoder.Open(data, zstd: null);
                Assert.Null(dec.Zstd);

                ulong ha = FNV_BASIS, hd = FNV_BASIS, hn = FNV_BASIS, hb = FNV_BASIS;
                foreach ((uint l, uint y, uint face) in dec.GetImageIds())
                {
                    AstcImage a = dec.DecodeAstc(l, y, face);
                    ha = Fnv(ha, a.Blocks);

                    Rgba8Image db = dec.DecodeRgba8(l, y, face, DecodeParams.CreateDefault().WithDeblocking(Deblocking.ForceOn));
                    Rgba8Image nodb = dec.DecodeRgba8(l, y, face, DecodeParams.CreateDefault().WithDeblocking(Deblocking.ForceOff));
                    hd = Fnv(hd, db.Pixels);
                    hn = Fnv(hn, nodb.Pixels);

                    for (uint c = 0u; c < 12u; c++)
                    {
                        Deblocking deblocking = (c % 3u) switch
                        {
                            0u => Deblocking.FileDefault,
                            1u => Deblocking.ForceOn,
                            _ => Deblocking.ForceOff,
                        };
                        DecodeParams bp = DecodeParams.CreateDefault()
                            .WithDeblocking(deblocking)
                            .WithBc7HighQuality(((c / 3u) & 1u) != 0u)
                            .WithBc7ExactOpaqueAlpha((c / 6u) != 0u);
                        Bc7Image bc7 = dec.DecodeBc7(l, y, face, in bp);
                        hb = Fnv(hb, bc7.Blocks);
                    }
                }

                Assert.Equal(f.HashAstc, ha);
                Assert.Equal(f.HashDb, hd);
                Assert.Equal(f.HashNoDb, hn);
                Assert.Equal(f.HashBc7, hb);
            }
        }

        [Fact]
        public void ZstdStreamsWithNullProviderReturnMissingProviderCleanly()
        {
            string[] zstdFiles =
            {
                "lake_xuastc_zstd.ktx2",          // syntax 2
                "l_hybrid_12x12_alpha_legacy.ktx2", // syntax 1
                "l_zstd_12x12_alpha_legacy.ktx2",   // syntax 2
                "c_hybrid_8x8_primed.ktx2",         // syntax 4 (compact)
                "s_hybrid_6x5_q50_stripes.ktx2",    // syntax 4 (striped)
                "s_zstd_6x5_q50_stripes.ktx2",      // syntax 5 (striped)
            };

            foreach (string name in zstdFiles)
            {
                byte[] data = File.ReadAllBytes(DataPath(name));
                Decoder dec = Decoder.Open(data, zstd: null);

                // Inspect
                Assert.False(dec.TryInspect(0u, 0u, 0u, out _, out DecodeError ierr));
                Assert.Equal(DecodeErrorCode.Stream, ierr.Code);
                Assert.Equal(XuastcErrorKind.Zstd, ierr.StreamError.Kind);
                Assert.Equal(ZstdErrorKind.MissingProvider, ierr.StreamError.ZstdError.Kind);
                Assert.Equal(DecodeErrorKind.Unsupported, ierr.ErrorKind);

                // DecodeAstc / DecodeRgba8 / DecodeBc7
                DecodeParams p = DecodeParams.CreateDefault();
                Assert.False(dec.TryDecodeAstc(0u, 0u, 0u, in p, out _, out DecodeError aerr));
                Assert.Equal(ZstdErrorKind.MissingProvider, aerr.StreamError.ZstdError.Kind);
                Assert.False(dec.TryDecodeRgba8(0u, 0u, 0u, in p, out _, out DecodeError rerr));
                Assert.Equal(ZstdErrorKind.MissingProvider, rerr.StreamError.ZstdError.Kind);
                Assert.False(dec.TryDecodeBc7(0u, 0u, 0u, in p, out _, out DecodeError berr));
                Assert.Equal(ZstdErrorKind.MissingProvider, berr.StreamError.ZstdError.Kind);

                // PreparedLevel directly
                Assert.True(dec.Ktx2.TryGetImage(0u, 0u, 0u, out Ktx2Image img, out _));
                Assert.False(PreparedLevel.TryCreate(img.Data, out _, out XuastcError xerr, zstd: null));
                Assert.Equal(XuastcErrorKind.Zstd, xerr.Kind);
                Assert.Equal(ZstdErrorKind.MissingProvider, xerr.ZstdError.Kind);
                Assert.Equal(DecodeErrorKind.Unsupported, xerr.ErrorKind);
            }
        }

        // =====================================================================
        // Integration tests ported from tests/xuastc_level.rs
        // =====================================================================

        [Fact]
        public void DecodeRealFilesSerialParallelSinkAstc()
        {
            foreach ((string name, byte syntax, ulong golden) in LevelFiles)
            {
                byte[] d = File.ReadAllBytes(DataPath(name));
                Ktx2 k = Ktx2.Parse(d);
                IZstdDecompressor? zstd = (syntax == 0 || syntax == 3) ? null : ZstdSharpDecompressor.Instance;
                ulong h = FNV_BASIS;

                foreach (Ktx2Image img in k.GetImages())
                {
                    ExpectedLayout expect = ExpectedOf(in img);
                    PreparedLevel prep = PreparedLevel.Create(img.Data, expect: expect, zstd: zstd);
                    if (img.Index == 0u)
                        Assert.Equal(syntax, prep.Info.Syntax);

                    DecodedLevel ser = prep.DecodeBlocks(1);
                    DecodedLevel par = prep.DecodeBlocks(0);
                    Assert.Equal(ser.Info, par.Info);
                    Assert.Equal(ser.Meta, par.Meta);
                    Assert.Equal(ser.Blocks.Length, par.Blocks.Length);
                    for (int bi = 0; bi < ser.Blocks.Length; bi++)
                    {
                        Assert.Equal(ser.Blocks[bi], par.Blocks[bi]);
                        Assert.True(ser.Blocks[bi].Weights.AsSpan().SequenceEqual(par.Blocks[bi].Weights));
                    }

                    // One sink per stripe, serially: every block once in decode order.
                    var sinks = new CollectSink[prep.StripeRows.Count];
                    for (int s = 0; s < sinks.Length; s++)
                        sinks[s] = new CollectSink();
                    prep.DecodeWithSinks(1, sinks);
                    var collected = sinks.SelectMany(s => s.Items).ToList();
                    Assert.Equal(ser.Blocks.Length, collected.Count);
                    foreach ((uint bx, uint by, LogAstcBlock blk, BlockMeta meta) in collected)
                    {
                        int idx = (int)(by * ser.Info.NumBlocksX + bx);
                        Assert.Equal(ser.Blocks[idx], blk);
                        Assert.Equal(ser.Meta[idx], meta);
                    }

                    foreach (LogAstcBlock b in ser.Blocks)
                    {
                        Assert.Equal(AstcError.None, Pack.PackAstcBlockXuastcLdr(b, out _));
                        HashBlock(ref h, b);
                    }

                    // Wrong expected layout is R11 (Ktx2Mismatch)
                    var bad = new ExpectedLayout(expect.BlockWidth, expect.BlockHeight, expect.NumBlocksX + 1u, expect.NumBlocksY);
                    Assert.False(PreparedLevel.TryCreate(img.Data, out _, out XuastcError merr, expect: bad, zstd: zstd));
                    Assert.Equal(XuastcErrorKind.Ktx2Mismatch, merr.Kind);
                }

                Assert.Equal(golden, h);
            }
        }

        [Fact]
        public void CorruptedStreamsNeverPanic()
        {
            ulong x = 0x1234_5678_9ABC_DEF1ul;
            ulong Next()
            {
                unchecked
                {
                    x ^= x << 13;
                    x ^= x >> 7;
                    x ^= x << 17;
                    return x;
                }
            }

            uint accepted = 0u;
            uint rejected = 0u;
            foreach ((string name, byte syntax, _) in LevelFiles)
            {
                byte[] d = File.ReadAllBytes(DataPath(name));
                Ktx2 k = Ktx2.Parse(d);
                IZstdDecompressor zstd = ZstdSharpDecompressor.Instance;

                foreach (Ktx2Image img in k.GetImages())
                {
                    ExpectedLayout e = ExpectedOf(in img);
                    byte[] orig = img.Data.ToArray();
                    for (int it = 0; it < 150; it++)
                    {
                        byte[] s = (byte[])orig.Clone();
                        int len = s.Length;
                        switch (it % 4)
                        {
                            case 0:
                            {
                                int idx = (int)(Next() % (ulong)len);
                                s[idx] ^= (byte)(1 << (int)(Next() % 8ul));
                                break;
                            }
                            case 1:
                            {
                                int newLen = (int)(Next() % (ulong)len);
                                Array.Resize(ref s, newLen);
                                break;
                            }
                            case 2:
                            {
                                int lim = len < 64 ? len : 64;
                                int idx = (int)(Next() % (ulong)lim);
                                s[idx] = unchecked((byte)Next());
                                break;
                            }
                            default:
                            {
                                for (int q = 0; q < 4; q++)
                                {
                                    int idx = (int)(Next() % (ulong)len);
                                    s[idx] = unchecked((byte)Next());
                                }
                                break;
                            }
                        }

                        DecodedLevel? dA = null;
                        DecodedLevel? dB = null;
                        bool okA = PreparedLevel.TryCreate(s, out PreparedLevel? pA, out _, expect: e, zstd: zstd)
                            && pA!.TryDecodeBlocks(1, out dA, out _);
                        bool okB = PreparedLevel.TryCreate(s, out PreparedLevel? pB, out _, expect: e, zstd: zstd)
                            && pB!.TryDecodeBlocks(0, out dB, out _);

                        Assert.Equal(okA, okB);
                        if (okA)
                        {
                            accepted++;
                            Assert.Equal(dA!.Blocks.Length, dB!.Blocks.Length);
                            for (int bi = 0; bi < dA.Blocks.Length; bi++)
                                Assert.Equal(dA.Blocks[bi], dB.Blocks[bi]);
                        }
                        else
                        {
                            rejected++;
                        }
                    }
                }
            }

            Assert.True(rejected > 0u);
        }

        [Fact]
        public void RejectsBasicGarbage()
        {
            static XuastcError InspectErr(byte[] data)
            {
                Assert.False(PreparedLevel.TryCreate(data, out _, out XuastcError err, zstd: ZstdSharpDecompressor.Instance));
                return err;
            }

            Assert.Equal(XuastcError.Empty(), InspectErr(Array.Empty<byte>()));
            Assert.Equal(XuastcError.InvalidSyntax(6), InspectErr(new byte[] { 6 }));
            Assert.Equal(XuastcError.ArithDataTooSmall(), InspectErr(new byte[] { 0, 1, 2 }));
            Assert.Equal(XuastcError.LegacyHybridLayout(), InspectErr(Enumerable.Repeat((byte)1, 10).ToArray()));
            Assert.Equal(XuastcError.LegacyZstdLayout(), InspectErr(Enumerable.Repeat((byte)2, 10).ToArray()));
            Assert.Equal(XuastcError.StripedHeader(), InspectErr(new byte[] { 3, 0x53, 2, 0 }));
            Assert.Equal(XuastcError.StripedHeader(), InspectErr(new byte[] { 3, 0x54, 1, 0 })); // 1 stripe needs priming
            Assert.Equal(XuastcError.StripedHeader(), InspectErr(new byte[] { 3, 0x54, 2, 2 })); // unknown flag
            Assert.Equal(XuastcError.StripedHeader(), InspectErr(new byte[] { 5, 0x54, 17 }));
            Assert.Equal(XuastcError.StripedTables(), InspectErr(new byte[] { 4, 0x54, 2, 0 }));
        }

        // =====================================================================
        // Integration tests ported from tests/decoder.rs
        // =====================================================================

        [Fact]
        public void GoldenAstcAndRgba8SerialThreadedAndParallelFor()
        {
            foreach (var f in DecoderFiles)
            {
                byte[] data = File.ReadAllBytes(DataPath(f.Name));
                Decoder dec = Decoder.Open(data, ZstdSharpDecompressor.Instance);
                Assert.Equal((int)f.Images, dec.GetImageIds().Count());
                Assert.Equal(f.DefIs == "db", dec.WillDeblock(Deblocking.FileDefault));
                Assert.True(dec.WillDeblock(Deblocking.ForceOn));
                Assert.False(dec.WillDeblock(Deblocking.ForceOff));

                int hookCalls = 0;
                Action<int, Action<int>> parallelForHook = (count, body) =>
                {
                    Interlocked.Increment(ref hookCalls);
                    Parallel.For(0, count, body);
                };

                (int Threads, Action<int, Action<int>>? Hook)[] modes =
                {
                    (1, null),
                    (4, null),
                    (4, parallelForHook),
                    (1, parallelForHook), // Threads = 1 must NEVER invoke ParallelFor!
                };

                foreach ((int threads, Action<int, Action<int>>? hook) in modes)
                {
                    int hookBefore = hookCalls;
                    ulong ha = FNV_BASIS, hd = FNV_BASIS, hn = FNV_BASIS;

                    foreach ((uint l, uint y, uint face) in dec.GetImageIds())
                    {
                        DecodeParams pDef = DecodeParams.CreateDefault().WithThreads(threads).WithParallelFor(hook);
                        DecodeParams pOn = pDef.WithDeblocking(Deblocking.ForceOn);
                        DecodeParams pOff = pDef.WithDeblocking(Deblocking.ForceOff);

                        AstcImage a = dec.DecodeAstc(l, y, face, in pDef);
                        Assert.Equal(16 * (int)(a.NumBlocksX * a.NumBlocksY), a.Blocks.Length);
                        ha = Fnv(ha, a.Blocks);

                        // Verify ARM .astc container header on first mode
                        if (threads == 1 && hook is null && l == 0u && y == 0u && face == 0u)
                        {
                            byte[] astcFile = a.ToAstcFile();
                            Assert.Equal(16 + a.Blocks.Length, astcFile.Length);
                            Assert.Equal(new byte[] { 0x13, 0xAB, 0xA1, 0x5C }, astcFile.AsSpan(0, 4).ToArray());
                            Assert.Equal((byte)a.BlockWidth, astcFile[4]);
                            Assert.Equal((byte)a.BlockHeight, astcFile[5]);
                            Assert.Equal((byte)1, astcFile[6]);
                            Assert.True(astcFile.AsSpan(16).SequenceEqual(a.Blocks));
                        }

                        Rgba8Image db = dec.DecodeRgba8(l, y, face, in pOn);
                        Rgba8Image nodb = dec.DecodeRgba8(l, y, face, in pOff);
                        Rgba8Image def = dec.DecodeRgba8(l, y, face, in pDef);

                        Assert.True(db.Deblocked);
                        Assert.False(nodb.Deblocked);
                        Assert.Equal((int)(db.Width * db.Height * 4u), db.Pixels.Length);
                        Assert.Equal(f.DefIs == "db" ? db.Pixels : nodb.Pixels, def.Pixels);
                        hd = Fnv(hd, db.Pixels);
                        hn = Fnv(hn, nodb.Pixels);
                    }

                    if (threads == 1 && hook is not null)
                        Assert.Equal(hookBefore, hookCalls);

                    Assert.Equal(f.HashAstc, ha);
                    Assert.Equal(f.HashDb, hd);
                    Assert.Equal(f.HashNoDb, hn);
                }

                if (f.Name.StartsWith("s_", StringComparison.Ordinal))
                    Assert.True(hookCalls > 0, $"ParallelFor hook was expected to fire for striped file {f.Name}");
            }
        }

        [Fact]
        public void InspectAndPixelBudget()
        {
            byte[] data = File.ReadAllBytes(DataPath("s_arith_6x5_q50_stripes.ktx2"));
            Decoder dec = Decoder.Open(data, zstd: null);
            LevelInfo info = dec.Inspect(0u, 0u, 0u);
            Assert.Equal((3, 5u), (info.Syntax, info.NumStripes));

            // 328x340 (budget is on image pixels, not the 330x340 padded grid of 6x5 blocks)
            DecodeParams pSmall = DecodeParams.CreateDefault().WithMaxPixels(328ul * 340ul - 1ul);
            Assert.False(dec.TryDecodeRgba8(0u, 0u, 0u, in pSmall, out _, out DecodeError err));
            Assert.Equal(DecodeError.TooLarge(328ul * 340ul, 328ul * 340ul - 1ul), err);

            DecodeParams pExact = DecodeParams.CreateDefault().WithMaxPixels(328ul * 340ul);
            Assert.True(dec.TryDecodeAstc(0u, 0u, 0u, in pExact, out _, out _));
        }

        [Fact]
        public void HostileHeaderIsRejectedQuicklyWithBoundedMemory()
        {
            // M1: 65535 x 65535 = 2^28 4x4 blocks: over default budget, rejected before Zstd or output allocation.
            byte[] d = HostileFullZstd(65535u, EmptyZstdFrame);
            Assert.Equal(102, d.Length);
            Assert.False(PreparedLevel.TryCreate(d, out _, out XuastcError err, zstd: ZstdSharpDecompressor.Instance));
            Assert.Equal(XuastcErrorKind.TooManyBlocks, err.Kind);
            Assert.Equal(268_435_456ul, err.Blocks);
            Assert.Equal(DecodeErrorKind.LimitExceeded, err.ErrorKind);

            // 8192 x 8192 (2^22 blocks) is within default budget: output grows with decoded blocks so bad stream fails fast.
            byte[] d2 = HostileFullZstd(8192u, EmptyZstdFrame);
            var sw = Stopwatch.StartNew();
            Assert.True(PreparedLevel.TryCreate(d2, out PreparedLevel? prep, out _, zstd: ZstdSharpDecompressor.Instance));
            Assert.False(prep!.TryDecodeBlocks(1, out _, out XuastcError e2));
            Assert.NotEqual(XuastcErrorKind.OutOfMemory, e2.Kind);
            Assert.NotEqual(XuastcErrorKind.TooManyBlocks, e2.Kind);
            Assert.True(sw.Elapsed < TimeSpan.FromSeconds(10));

            // Explicit small budget rejects before anything else.
            Assert.False(PreparedLevel.TryCreate(d2, out _, out XuastcError e3, maxBlocks: 1000ul, zstd: ZstdSharpDecompressor.Instance));
            Assert.Equal(XuastcError.TooManyBlocks(4_194_304ul, 1000ul), e3);
        }

        [Fact]
        public void ExpectedLayoutCheckedBeforeSideStreams()
        {
            byte[] badSide = { 0x28, 0xB5, 0x2F, 0xFD, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
            byte[] d = HostileFullZstd(64u, badSide);

            Assert.False(PreparedLevel.TryCreate(d, out _, out XuastcError e1, zstd: ZstdSharpDecompressor.Instance));
            Assert.Equal(XuastcErrorKind.Zstd, e1.Kind);

            var expect = new ExpectedLayout(4u, 4u, 15u, 16u);
            // Checked BEFORE Zstd, even when zstd is null!
            Assert.False(PreparedLevel.TryCreate(d, out _, out XuastcError e2, expect: expect, zstd: null));
            Assert.Equal(XuastcErrorKind.Ktx2Mismatch, e2.Kind);

            Assert.False(PreparedLevel.TryCreate(d, out _, out XuastcError e3, expect: expect, zstd: ZstdSharpDecompressor.Instance));
            Assert.Equal(XuastcErrorKind.Ktx2Mismatch, e3.Kind);
        }

        [Fact]
        public void CallerIndexErrorIsNotAContainerError()
        {
            byte[] data = File.ReadAllBytes(DataPath("c_hybrid_8x8_primed.ktx2"));
            Decoder dec = Decoder.Open(data, ZstdSharpDecompressor.Instance);

            DecodeParams p = DecodeParams.CreateDefault();
            Assert.False(dec.TryDecodeRgba8(1u, 0u, 0u, in p, out _, out DecodeError err));
            Assert.Equal(DecodeError.IndexOutOfRange(1u, 0u, 0u), err);
            Assert.Equal(DecodeErrorKind.InvalidArgument, err.ErrorKind);

            byte[] garbage = Encoding.ASCII.GetBytes("not a ktx2 file at all, but long enough to be checked as one: 0123456789012345678901234567");
            Assert.False(Decoder.TryOpen(garbage, out _, out DecodeError gerr));
            Assert.Equal(DecodeErrorCode.Ktx2, gerr.Code);
        }

        [Fact]
        public void LevelApiThreadsAndCustomParallelFor()
        {
            byte[] data = File.ReadAllBytes(DataPath("s_zstd_6x5_q50_stripes.ktx2"));
            Ktx2 k = Ktx2.Parse(data);
            Assert.True(k.TryGetImage(0u, 0u, 0u, out Ktx2Image img, out _));
            PreparedLevel prep = PreparedLevel.Create(img.Data, zstd: ZstdSharpDecompressor.Instance);

            DecodedLevel serial = prep.DecodeBlocks(1);
            Assert.Equal(serial.Blocks.Length, serial.Meta.Length);

            int[] threadCounts = { -5, 0, 2, 3, 16, 100 };
            foreach (int t in threadCounts)
            {
                DecodedLevel p = prep.DecodeBlocks(t);
                Assert.Equal(serial.Meta, p.Meta);
                Assert.Equal(serial.Blocks, p.Blocks);
            }

            // Custom ParallelFor hook
            int hookInvocations = 0;
            LevelDecodeParams lp = LevelDecodeParams.CreateDefault()
                .WithThreads(4)
                .WithParallelFor((count, body) =>
                {
                    Interlocked.Increment(ref hookInvocations);
                    Parallel.For(0, count, body);
                });
            DecodedLevel hooked = prep.DecodeBlocks(in lp);
            Assert.Equal(1, hookInvocations);
            Assert.Equal(serial.Meta, hooked.Meta);
            Assert.Equal(serial.Blocks, hooked.Blocks);
        }

        [Fact]
        public void DeclaredZstdSizeCheckedBeforeDecompressing()
        {
            // FHD 0x80 (4-byte content size + window descriptor), window 1 KiB, declares 1 MiB; one RLE block of 1 byte.
            var side = new byte[14];
            side[0] = 0x28; side[1] = 0xB5; side[2] = 0x2F; side[3] = 0xFD;
            side[4] = 0x80; side[5] = 0x00;
            BinaryPrimitives.WriteUInt32LittleEndian(side.AsSpan(6, 4), 1u << 20);
            side[10] = 0x0B; side[11] = 0x00; side[12] = 0x00; side[13] = 0x03;

            byte[] d = HostileFullZstd(64u, side);
            Assert.False(PreparedLevel.TryCreate(d, out _, out XuastcError err, zstd: ZstdSharpDecompressor.Instance));
            Assert.Equal(
                XuastcError.Zstd(0u, ZstdError.DeclaredSizeTooLarge(1ul << 20, 262_144ul)),
                err);
            Assert.Equal(DecodeErrorKind.LimitExceeded, err.ErrorKind);

            // Declaring exactly its 1 byte passes Zstd validation.
            BinaryPrimitives.WriteUInt32LittleEndian(side.AsSpan(6, 4), 1u);
            byte[] d2 = HostileFullZstd(64u, side);
            bool ok = PreparedLevel.TryCreate(d2, out _, out XuastcError err2, zstd: ZstdSharpDecompressor.Instance);
            Assert.True(ok || err2.Kind != XuastcErrorKind.Zstd, $"unexpected Zstd error: {err2}");
        }

        [Fact]
        public void ErrorKindsAndHelpers()
        {
            byte[] garbage = Encoding.ASCII.GetBytes("not a ktx2 file at all, but long enough to be checked as one: 0123456789012345678901234567");
            Assert.False(Decoder.TryOpen(garbage, out _, out DecodeError e1));
            Assert.Equal(DecodeErrorKind.InvalidContainer, e1.ErrorKind);

            byte[] k = File.ReadAllBytes(DataPath("c_hybrid_8x8_primed.ktx2"));
            int dfd = (int)BinaryPrimitives.ReadUInt32LittleEndian(k.AsSpan(48, 4));
            k[dfd + 12] = 163; // DFD colour model: ETC1S
            Assert.False(Decoder.TryOpen(k, out _, out DecodeError e2));
            Assert.Equal(DecodeErrorKind.Unsupported, e2.ErrorKind);

            byte[] data = File.ReadAllBytes(DataPath("c_hybrid_8x8_primed.ktx2"));
            Decoder dec = Decoder.Open(data, ZstdSharpDecompressor.Instance);
            DecodeParams pBudget = DecodeParams.CreateDefault().WithMaxPixels(10ul);
            Assert.False(dec.TryDecodeRgba8(0u, 0u, 0u, in pBudget, out _, out DecodeError e3));
            Assert.Equal(DecodeErrorKind.LimitExceeded, e3.ErrorKind);

            // Corrupted level stream (syntax byte 6)
            Assert.True(dec.Ktx2.TryGetImage(0u, 0u, 0u, out Ktx2Image img, out _));
            byte[] bad = (byte[])data.Clone();
            bad[(int)img.FileOffset] = 6;
            Decoder badDec = Decoder.Open(bad, ZstdSharpDecompressor.Instance);
            DecodeParams pDef = DecodeParams.CreateDefault();
            Assert.False(badDec.TryDecodeAstc(0u, 0u, 0u, in pDef, out _, out DecodeError e4));
            Assert.Equal(DecodeErrorKind.CorruptData, e4.ErrorKind);
            Assert.Equal("InvalidSyntax", e4.StreamError.Name);
            Assert.Equal("corrupt data", DecodeErrorKind.CorruptData.AsStr());

            // Stripe row granularity & debug side stream hashes
            Assert.Equal(1u, Level.StripeRowGranularity(4u));
            Assert.Equal(4u, Level.StripeRowGranularity(5u));
            Assert.Equal(2u, Level.StripeRowGranularity(6u));
            Assert.Equal(1u, Level.StripeRowGranularity(8u));
            Assert.Equal(2u, Level.StripeRowGranularity(10u));
            Assert.Equal(1u, Level.StripeRowGranularity(12u));

            DebugSideHash[] sideHashes = Level.DebugSideStreamHashes(img.Data, ZstdSharpDecompressor.Instance);
            Assert.Equal(BlockDec.HYBRID_NUM_SIDE, sideHashes.Length);
            Assert.All(sideHashes, sh => Assert.True(sh.Error.IsOk));
        }

        [Fact]
        public void GoldenBc7All12FlagCombinationsSerialThreadedAndParallelFor()
        {
            int hookCalls = 0;
            Action<int, Action<int>> hook = (count, body) =>
            {
                Interlocked.Increment(ref hookCalls);
                Parallel.For(0, count, body);
            };

            foreach ((string name, ulong golden) in Bc7Files)
            {
                byte[] data = File.ReadAllBytes(DataPath(name));
                Decoder dec = Decoder.Open(data, ZstdSharpDecompressor.Instance);

                (int Threads, Action<int, Action<int>>? Hook)[] configs =
                {
                    (1, null),
                    (3, null),
                    (3, hook),
                };

                foreach ((int threads, Action<int, Action<int>>? pf) in configs)
                {
                    ulong h = FNV_BASIS;
                    foreach ((uint l, uint y, uint face) in dec.GetImageIds())
                    {
                        for (uint c = 0u; c < 12u; c++)
                        {
                            Deblocking deblocking = (c % 3u) switch
                            {
                                0u => Deblocking.FileDefault,
                                1u => Deblocking.ForceOn,
                                _ => Deblocking.ForceOff,
                            };
                            bool hq = ((c / 3u) & 1u) != 0u;
                            bool exact = (c / 6u) != 0u;
                            DecodeParams p = DecodeParams.CreateDefault()
                                .WithDeblocking(deblocking)
                                .WithThreads(threads)
                                .WithBc7HighQuality(hq)
                                .WithBc7ExactOpaqueAlpha(exact)
                                .WithParallelFor(pf);

                            Bc7Image b = dec.DecodeBc7(l, y, face, in p);
                            Assert.Equal(
                                (LevelHeader.DivCeil(b.Width, 4u), LevelHeader.DivCeil(b.Height, 4u)),
                                (b.NumBlocksX, b.NumBlocksY));
                            Assert.Equal(16 * (int)(b.NumBlocksX * b.NumBlocksY), b.Blocks.Length);
                            Assert.Equal(dec.WillDeblock(deblocking), b.Deblocked);
                            Assert.Equal(Bc7Flags.RtEncodeBc7fFlags(hq, exact), b.Bc7fFlags);
                            h = Fnv(h, b.Blocks);
                        }
                    }

                    Assert.Equal(golden, h);
                }
            }

            Assert.True(hookCalls > 0);
        }

        [Fact]
        public void Bc7NoAlphaLieIsOpaqueWithoutAsserts()
        {
            string[] names = { "noalpha_lie_4x4_61x37.ktx2", "noalpha_lie_6x6_96x64.ktx2" };
            Span<ColorRgba> px = stackalloc ColorRgba[16];

            foreach (string name in names)
            {
                byte[] data = File.ReadAllBytes(DataPath(name));
                Decoder dec = Decoder.Open(data, ZstdSharpDecompressor.Instance);

                Rgba8Image rgba = dec.DecodeRgba8(0u, 0u, 0u);
                int nonOpaque = 0;
                for (int i = 3; i < rgba.Pixels.Length; i += 4)
                {
                    if (rgba.Pixels[i] != 255)
                        nonOpaque++;
                }
                Assert.True(nonOpaque > rgba.Pixels.Length / 8, $"{name}: crafted file decodes nearly opaque ({nonOpaque})");

                foreach (int threads in new[] { 1, 3 })
                {
                    for (uint c = 0u; c < 12u; c++)
                    {
                        Deblocking deblocking = (c % 3u) switch
                        {
                            0u => Deblocking.FileDefault,
                            1u => Deblocking.ForceOn,
                            _ => Deblocking.ForceOff,
                        };
                        bool exact = (c / 6u) != 0u;
                        DecodeParams p = DecodeParams.CreateDefault()
                            .WithDeblocking(deblocking)
                            .WithThreads(threads)
                            .WithBc7HighQuality(((c / 3u) & 1u) != 0u)
                            .WithBc7ExactOpaqueAlpha(exact);

                        Bc7Image b = dec.DecodeBc7(0u, 0u, 0u, in p);
                        for (int ofs = 0; ofs < b.Blocks.Length; ofs += 16)
                        {
                            Assert.True(Bc7u.UnpackBc7(b.Blocks.AsSpan(ofs, 16), px), $"{name}: invalid BC7 block");
                            for (int q = 0; q < 16; q++)
                            {
                                Assert.True(
                                    px[q].A >= 254 && (!exact || px[q].A == 255),
                                    $"{name} combo {c} threads {threads}: alpha {px[q].A}");
                            }
                        }
                    }
                }
            }
        }

        [Fact]
        public void DecoderDefaultParamsConvenienceOverloadsMatchExplicitDefaults()
        {
            byte[] data = File.ReadAllBytes(DataPath("lake_xuastc_arith.ktx2"));
            Decoder dec = Decoder.Open(data, zstd: null);
            DecodeParams explicitDef = DecodeParams.CreateDefault();

            Assert.True(dec.TryDecodeAstc(0u, 0u, 0u, out AstcImage? astcConv, out DecodeError aErr), aErr.ToString());
            Assert.True(dec.TryDecodeAstc(0u, 0u, 0u, in explicitDef, out AstcImage? astcExp, out _));
            Assert.Equal(astcExp!.Blocks, astcConv!.Blocks);

            Assert.True(dec.TryDecodeRgba8(0u, 0u, 0u, out Rgba8Image? rgbaConv, out DecodeError rErr), rErr.ToString());
            Assert.True(dec.TryDecodeRgba8(0u, 0u, 0u, in explicitDef, out Rgba8Image? rgbaExp, out _));
            Assert.Equal(rgbaExp!.Pixels, rgbaConv!.Pixels);
            Assert.Equal(rgbaExp.Deblocked, rgbaConv.Deblocked);

            Assert.True(dec.TryDecodeBc7(0u, 0u, 0u, out Bc7Image? bc7Conv, out DecodeError bErr), bErr.ToString());
            Assert.True(dec.TryDecodeBc7(0u, 0u, 0u, in explicitDef, out Bc7Image? bc7Exp, out _));
            Assert.Equal(bc7Exp!.Blocks, bc7Conv!.Blocks);
            Assert.Equal(bc7Exp.Deblocked, bc7Conv.Deblocked);
            Assert.Equal(bc7Exp.Bc7fFlags, bc7Conv.Bc7fFlags);
        }

        [Fact]
        public void DecoderReturnsInternalErrorWhenCustomParallelForSkipsDeblockBand()
        {
            // lake_xuastc_arith.ktx2 is 512x512 (128x128 4x4 blocks), single legacy stripe,
            // so Threads = 4 + ForceOn activates multi-band parallel deblocking (16 bands).
            byte[] data = File.ReadAllBytes(DataPath("lake_xuastc_arith.ktx2"));
            Decoder dec = Decoder.Open(data, zstd: null);

            Action<int, Action<int>> skipLast = (count, body) =>
            {
                for (int i = 0; i < count - 1; i++)
                    body(i);
            };

            DecodeParams p = DecodeParams.CreateDefault()
                .WithDeblocking(Deblocking.ForceOn)
                .WithThreads(4)
                .WithParallelFor(skipLast);

            Assert.False(dec.TryDecodeRgba8(0u, 0u, 0u, in p, out _, out DecodeError rErr));
            Assert.Equal(DecodeError.Internal("deblock band not processed"), rErr);
            Assert.Equal(DecodeErrorKind.Internal, rErr.ErrorKind);

            Assert.False(dec.TryDecodeBc7(0u, 0u, 0u, in p, out _, out DecodeError bErr));
            Assert.Equal(DecodeError.Internal("deblock band not processed"), bErr);
            Assert.Equal(DecodeErrorKind.Internal, bErr.ErrorKind);
        }

        [Fact]
        public void DefaultParamsStructsMatchCreateDefaultAndRoundTripThreads()
        {
            // default(T) must match CreateDefault() (Unity-WebGL-safe serial Threads == 1).
            DecodeParams dpDef = default;
            DecodeParams dpCreate = DecodeParams.CreateDefault();
            Assert.Equal(dpCreate, dpDef);
            Assert.Equal(1, dpDef.Threads);
            Assert.Equal(1u, dpDef.EffectiveThreads());

            LevelDecodeParams lpDef = default;
            LevelDecodeParams lpCreate = LevelDecodeParams.CreateDefault();
            Assert.Equal(lpCreate, lpDef);
            Assert.Equal(1, lpDef.Threads);
            Assert.Equal(1u, lpDef.EffectiveThreads());

            DeblockParams dbDef = default;
            DeblockParams dbCreate = DeblockParams.CreateDefault();
            Assert.Equal(dbCreate, dbDef);
            Assert.Equal(1, dbDef.Threads);

            // Explicit Threads = 0 selects auto-CPU-count multithreading; all int values round-trip losslessly.
            int[] values = { int.MinValue, -5, -1, 0, 1, 2, 4, 64, int.MaxValue };
            foreach (int v in values)
            {
                DecodeParams dp = new DecodeParams { Threads = v };
                Assert.Equal(v, dp.Threads);
                Assert.Equal(v, default(DecodeParams).WithThreads(v).Threads);

                LevelDecodeParams lp = new LevelDecodeParams { Threads = v };
                Assert.Equal(v, lp.Threads);
                Assert.Equal(v, default(LevelDecodeParams).WithThreads(v).Threads);

                DeblockParams db = new DeblockParams { Threads = v };
                Assert.Equal(v, db.Threads);
                Assert.Equal(v, default(DeblockParams).WithThreads(v).Threads);
            }

            // Explicit Threads = 0 resolves to ProcessorCount (>= 1).
            uint wantAuto = Environment.ProcessorCount > 1 ? (uint)Environment.ProcessorCount : 1u;
            Assert.Equal(wantAuto, (new DecodeParams { Threads = 0 }).EffectiveThreads());
            Assert.Equal(wantAuto, (new LevelDecodeParams { Threads = 0 }).EffectiveThreads());

            // Passing default(DecodeParams) with a throwing ParallelFor must run serially and never invoke ParallelFor.
            byte[] data = File.ReadAllBytes(DataPath("lake_xuastc_arith.ktx2"));
            Decoder dec = Decoder.Open(data, zstd: null);
            DecodeParams serialDefault = default;
            serialDefault.Deblocking = Deblocking.ForceOn;
            serialDefault.ParallelFor = (_, _) => throw new InvalidOperationException("default(DecodeParams) must stay serial");
            Assert.True(dec.TryDecodeRgba8(0u, 0u, 0u, in serialDefault, out Rgba8Image? img, out DecodeError err), err.ToString());
            Assert.NotNull(img);
        }

        [Fact]
        public void ExceptionParameterlessAndMessageConstructorsHaveNonOkError()
        {
            var inner = new InvalidOperationException("cause");

            var de0 = new DecodeException();
            Assert.False(de0.Error.IsOk);
            Assert.Equal(DecodeErrorCode.Internal, de0.Error.Code);
            Assert.Equal(DecodeErrorKind.Internal, de0.Error.ErrorKind);
            Assert.NotEqual("ok", de0.Error.ToString());

            var de1 = new DecodeException("boom");
            Assert.False(de1.Error.IsOk);
            Assert.Equal(DecodeError.Internal("boom"), de1.Error);
            Assert.Equal("boom", de1.Message);

            var de2 = new DecodeException("boom2", inner);
            Assert.False(de2.Error.IsOk);
            Assert.Equal(DecodeError.Internal("boom2"), de2.Error);
            Assert.Same(inner, de2.InnerException);

            var xe0 = new XuastcException();
            Assert.False(xe0.Error.IsOk);
            Assert.Equal(XuastcErrorKind.Internal, xe0.Error.Kind);
            Assert.Equal(DecodeErrorKind.Internal, xe0.Error.ErrorKind);
            Assert.NotEqual("ok", xe0.Error.ToString());

            var xe1 = new XuastcException("xboom");
            Assert.False(xe1.Error.IsOk);
            Assert.Equal(XuastcError.Internal("xboom"), xe1.Error);
            Assert.Equal("xboom", xe1.Message);

            var xe2 = new XuastcException("xboom2", inner);
            Assert.False(xe2.Error.IsOk);
            Assert.Equal(XuastcError.Internal("xboom2"), xe2.Error);
            Assert.Same(inner, xe2.InnerException);
        }

        private sealed class ThrowingZstdDecompressor : IZstdDecompressor
        {
            private readonly bool _throwOnDeclaredSize;
            private readonly Exception _exception;

            public ThrowingZstdDecompressor(bool throwOnDeclaredSize, Exception exception)
            {
                _throwOnDeclaredSize = throwOnDeclaredSize;
                _exception = exception;
            }

            public bool TryGetDeclaredSize(ReadOnlySpan<byte> src, out ulong declaredSize, out ZstdError error)
            {
                if (_throwOnDeclaredSize)
                    throw _exception;
                declaredSize = 16ul;
                error = ZstdError.Ok;
                return true;
            }

            public bool TryDecompress(ReadOnlySpan<byte> src, int maxOutput, out byte[] decompressed, out ZstdError error)
            {
                throw _exception;
            }
        }

        private sealed class NullReturningZstdDecompressor : IZstdDecompressor
        {
            public bool TryGetDeclaredSize(ReadOnlySpan<byte> src, out ulong declaredSize, out ZstdError error)
            {
                declaredSize = 16ul;
                error = ZstdError.Ok;
                return true;
            }

            public bool TryDecompress(ReadOnlySpan<byte> src, int maxOutput, out byte[] decompressed, out ZstdError error)
            {
                decompressed = null!;
                error = ZstdError.Ok;
                return true;
            }
        }

        private sealed class FalseWithOkErrorZstdDecompressor : IZstdDecompressor
        {
            private readonly bool _failOnDeclaredSize;

            public FalseWithOkErrorZstdDecompressor(bool failOnDeclaredSize)
            {
                _failOnDeclaredSize = failOnDeclaredSize;
            }

            public bool TryGetDeclaredSize(ReadOnlySpan<byte> src, out ulong declaredSize, out ZstdError error)
            {
                declaredSize = 16ul;
                error = ZstdError.Ok;
                return !_failOnDeclaredSize;
            }

            public bool TryDecompress(ReadOnlySpan<byte> src, int maxOutput, out byte[] decompressed, out ZstdError error)
            {
                decompressed = Array.Empty<byte>();
                error = ZstdError.Ok;
                return false;
            }
        }

        [Fact]
        public void ZstdDecompressorThrowingOrReturningNullFailsCleanly()
        {
            byte[] data = File.ReadAllBytes(DataPath("c_hybrid_8x8_primed.ktx2"));
            DecodeParams p = DecodeParams.CreateDefault();

            // 1. Throwing regular Exception in TryGetDeclaredSize
            {
                Decoder dec = Decoder.Open(data, new ThrowingZstdDecompressor(true, new InvalidOperationException("bad provider")));
                Assert.False(dec.TryDecodeAstc(0u, 0u, 0u, in p, out _, out DecodeError err));
                Assert.Equal(DecodeErrorCode.Stream, err.Code);
                Assert.Equal(XuastcErrorKind.Zstd, err.StreamError.Kind);
                Assert.Equal(ZstdErrorKind.Decode, err.StreamError.ZstdError.Kind);
                Assert.Equal(DecodeErrorKind.CorruptData, err.ErrorKind);
                Assert.Contains("bad provider", err.ToString(), StringComparison.Ordinal);
            }

            // 2. Throwing regular Exception in TryDecompress
            {
                Decoder dec = Decoder.Open(data, new ThrowingZstdDecompressor(false, new InvalidDataException("boom decompress")));
                Assert.False(dec.TryDecodeRgba8(0u, 0u, 0u, in p, out _, out DecodeError err));
                Assert.Equal(DecodeErrorCode.Stream, err.Code);
                Assert.Equal(XuastcErrorKind.Zstd, err.StreamError.Kind);
                Assert.Equal(ZstdErrorKind.Decode, err.StreamError.ZstdError.Kind);
                Assert.Equal(DecodeErrorKind.CorruptData, err.ErrorKind);
                Assert.Contains("boom decompress", err.ToString(), StringComparison.Ordinal);

                // DebugSideStreamHashes must also catch provider exceptions instead of throwing.
                Assert.True(dec.Ktx2.TryGetImage(0u, 0u, 0u, out Ktx2Image img, out _));
                DebugSideHash[] hashes = Level.DebugSideStreamHashes(
                    img.Data,
                    new ThrowingZstdDecompressor(false, new InvalidOperationException("hash boom")));
                Assert.Contains(hashes, h => h.Zstd && h.Error.Kind == ZstdErrorKind.Decode);
            }

            // 3. Throwing OutOfMemoryException maps to ZstdErrorKind.OutOfMemory / DecodeErrorKind.OutOfMemory
            {
                Decoder dec = Decoder.Open(data, new ThrowingZstdDecompressor(false, new OutOfMemoryException()));
                Assert.False(dec.TryDecodeBc7(0u, 0u, 0u, in p, out _, out DecodeError err));
                Assert.Equal(ZstdErrorKind.OutOfMemory, err.StreamError.ZstdError.Kind);
                Assert.Equal(DecodeErrorKind.OutOfMemory, err.ErrorKind);
            }

            // 4. Null byte[] returned with true maps cleanly to ZstdErrorKind.Decode (no NullReferenceException)
            {
                Decoder dec = Decoder.Open(data, new NullReturningZstdDecompressor());
                Assert.False(dec.TryDecodeAstc(0u, 0u, 0u, in p, out _, out DecodeError err));
                Assert.Equal(DecodeErrorCode.Stream, err.Code);
                Assert.Equal(XuastcErrorKind.Zstd, err.StreamError.Kind);
                Assert.Equal(ZstdErrorKind.Decode, err.StreamError.ZstdError.Kind);
                Assert.Equal(DecodeErrorKind.CorruptData, err.ErrorKind);

                Assert.True(dec.Ktx2.TryGetImage(0u, 0u, 0u, out Ktx2Image img, out _));
                DebugSideHash[] hashes = Level.DebugSideStreamHashes(img.Data, new NullReturningZstdDecompressor());
                Assert.Contains(hashes, h => h.Zstd && h.Error.Kind == ZstdErrorKind.Decode);
            }

            // 5. Returning false with ZstdError.Ok still produces a non-Ok CorruptData error
            foreach (bool failDeclared in new[] { true, false })
            {
                Decoder dec = Decoder.Open(data, new FalseWithOkErrorZstdDecompressor(failDeclared));
                Assert.False(dec.TryDecodeAstc(0u, 0u, 0u, in p, out _, out DecodeError err));
                Assert.Equal(ZstdErrorKind.Decode, err.StreamError.ZstdError.Kind);
                Assert.Equal(DecodeErrorKind.CorruptData, err.ErrorKind);
            }
        }

        private sealed class OverDeclaringZstdDecompressor : IZstdDecompressor
        {
            private readonly ulong _declared;
            public int DecompressCalls;

            public OverDeclaringZstdDecompressor(ulong declared)
            {
                _declared = declared;
            }

            public bool TryGetDeclaredSize(ReadOnlySpan<byte> src, out ulong declaredSize, out ZstdError error)
            {
                declaredSize = _declared;
                error = ZstdError.Ok;
                return true;
            }

            public bool TryDecompress(ReadOnlySpan<byte> src, int maxOutput, out byte[] decompressed, out ZstdError error)
            {
                Interlocked.Increment(ref DecompressCalls);
                decompressed = Array.Empty<byte>();
                error = ZstdError.Ok;
                return true;
            }
        }

        private sealed class OverProducingZstdDecompressor : IZstdDecompressor
        {
            public bool TryGetDeclaredSize(ReadOnlySpan<byte> src, out ulong declaredSize, out ZstdError error)
            {
                declaredSize = 16ul;
                error = ZstdError.Ok;
                return true;
            }

            public bool TryDecompress(ReadOnlySpan<byte> src, int maxOutput, out byte[] decompressed, out ZstdError error)
            {
                decompressed = new byte[maxOutput + 1];
                error = ZstdError.Ok;
                return true;
            }
        }

        [Fact]
        public void CustomZstdProviderCannotBypassPerSectionLimitOrMaxOutput()
        {
            // 1. Declared size > MAX_ZSTD_SECTION_OUTPUT must fail upfront in CheckDeclaredSizes before
            //    TryDecompress is ever invoked, even when total level budget > MAX_ZSTD_SECTION_OUTPUT.
            //    8192x8192 / 4x4 = 4,194,304 blocks <= DEFAULT_MAX_BLOCKS; budget = 4 GiB (64-bit) or 2 GiB-1 (32-bit).
            ulong expectedMaxSection = IntPtr.Size < 8 ? ((ulong)int.MaxValue / 8ul) : 0x7FFF_FFC7ul;
            ulong overDeclared = expectedMaxSection + 1ul;
            byte[] largeLevel = HostileFullZstd(8192u, EmptyZstdFrame);
            var overDeclaring = new OverDeclaringZstdDecompressor(overDeclared);
            Assert.False(PreparedLevel.TryCreate(largeLevel, out _, out XuastcError declErr, zstd: overDeclaring));
            Assert.Equal(
                XuastcError.Zstd(0u, ZstdError.DeclaredSizeTooLarge(overDeclared, expectedMaxSection)),
                declErr);
            Assert.Equal(DecodeErrorKind.LimitExceeded, declErr.ErrorKind);
            Assert.Equal(0, overDeclaring.DecompressCalls);

            // 2. Custom provider returning output.Length > maxOutput must be rejected by SafeTryDecompress.
            //    4x4 / 4x4 = 1 block => budget = 1024 bytes => maxOutput = 1024.
            byte[] smallLevel = HostileFullZstd(4u, EmptyZstdFrame);
            var overProducing = new OverProducingZstdDecompressor();
            Assert.False(PreparedLevel.TryCreate(smallLevel, out _, out XuastcError prodErr, zstd: overProducing));
            Assert.Equal(XuastcError.Zstd(0u, ZstdError.OutputTooLarge(1024)), prodErr);
            Assert.Equal(DecodeErrorKind.LimitExceeded, prodErr.ErrorKind);

            // DebugSideStreamHashes also routes through SafeTryDecompress and rejects overproducing output.
            DebugSideHash[] hashes = Level.DebugSideStreamHashes(smallLevel, overProducing);
            Assert.NotEmpty(hashes);
            Assert.True(hashes[0].Zstd);
            Assert.Equal(ZstdError.OutputTooLarge(1024), hashes[0].Error);
            Assert.Equal(ulong.MaxValue, hashes[0].Decompressed);
        }
    }
}
