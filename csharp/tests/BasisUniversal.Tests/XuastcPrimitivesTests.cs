// XuastcPrimitivesTests.cs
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
//   rust/xuastc-dec/src/xuastc/{arith,bits,prime,trial_modes}.rs
// plus byte-exact SHA-256 verification of embedded astc_cfgs.bin.

using System;
using System.Globalization;
using System.IO;
using System.Security.Cryptography;
using BasisUniversal.XuastcDec.Xuastc;
using Xunit;

namespace BasisUniversal.Tests
{
    public class XuastcPrimitivesTests
    {
        private static ulong FnvBytes(ulong basis, ReadOnlySpan<byte> bytes)
        {
            ulong h = basis;
            unchecked
            {
                for (int i = 0; i < bytes.Length; i++)
                {
                    h ^= bytes[i];
                    h *= Arith.FNV1A_64_PRIME;
                }
            }
            return h;
        }

        private static uint Crc32(ReadOnlySpan<byte> data)
        {
            uint crc = 0xFFFFFFFFu;
            unchecked
            {
                for (int i = 0; i < data.Length; i++)
                {
                    crc ^= data[i];
                    for (int bit = 0; bit < 8; bit++)
                        crc = (crc & 1u) != 0u ? (crc >> 1) ^ 0xEDB88320u : (crc >> 1);
                }
                return ~crc;
            }
        }

        // ---------------------------------------------------------------------
        // Arith tests (rust/xuastc-dec/src/xuastc/arith.rs)

        [Fact]
        public void ArithFnvAndLog2()
        {
            // Published FNV-1a 64 test vector for "a" (standard offset basis) checks the prime.
            Assert.Equal(0xAF63DC4C8601EC8Cul, FnvBytes(0xCBF29CE484222325ul, new byte[] { (byte)'a' }));
            // C++ start value drops the last decimal digit of the standard basis.
            Assert.Equal(0xCBF29CE484222325ul / 10ul, Arith.FNV1A_64_OFFSET_BASIS);

            uint[] testVals = { 0u, 1u, 0x12345678u, uint.MaxValue };
            Span<byte> le = stackalloc byte[4];
            for (int i = 0; i < testVals.Length; i++)
            {
                uint v = testVals[i];
                le[0] = (byte)(v & 0xFFu);
                le[1] = (byte)((v >> 8) & 0xFFu);
                le[2] = (byte)((v >> 16) & 0xFFu);
                le[3] = (byte)((v >> 24) & 0xFFu);
                Assert.Equal(
                    FnvBytes(Arith.FNV1A_64_OFFSET_BASIS, le),
                    Arith.Fnv1aU32(Arith.FNV1A_64_OFFSET_BASIS, v));
            }

            Assert.Equal(0u, Arith.FloorLog2I(0u));
            Assert.Equal(0u, Arith.FloorLog2I(1u));
            Assert.Equal(1u, Arith.FloorLog2I(2u));
            Assert.Equal(1u, Arith.FloorLog2I(3u));
            Assert.Equal(2u, Arith.FloorLog2I(4u));
            Assert.Equal(31u, Arith.FloorLog2I(0xFFFFFFFFu));
        }

        [Fact]
        public void ArithDataModelInitState()
        {
            Assert.Equal(ArithError.None, ArithDataModel.TryCreate(6u, false, out ArithDataModel m));
            Assert.Equal(6, m.SymFreqs.Length);
            for (int i = 0; i < 6; i++)
                Assert.Equal(1u, m.SymFreqs[i]);
            Assert.Equal(6u, m.TotalSymFreq);

            uint scale = 0x80000000u / 6u;
            for (uint i = 0u; i < 6u; i++)
                Assert.Equal((scale * i) >> 16, m.CumSymFreqs[(int)i]);
            Assert.Equal(Arith.DM_MAX_COUNT, m.CumSymFreqs[6]);
            Assert.Equal(7u, m.UpdateInterval);
            Assert.Equal(7, m.NumSymsUntilNextUpdate);

            Assert.Equal(ArithError.None, ArithDataModel.TryCreate(256u, true, out ArithDataModel f));
            Assert.Equal(32u, f.UpdateInterval);
            Assert.Equal(32, f.NumSymsUntilNextUpdate);

            Assert.Equal(ArithError.InvalidNumSyms, ArithDataModel.TryCreate(1u, false, out _));
            Assert.Equal(ArithError.InvalidNumSyms, ArithDataModel.TryCreate(2049u, false, out _));
            Assert.Equal(ArithError.None, ArithDataModel.TryCreate(2048u, true, out _));
        }

        [Fact]
        public void ArithPrimeErrorsLeaveModelUnchanged()
        {
            Assert.Equal(ArithError.None, ArithDataModel.TryCreate(3u, false, out ArithDataModel m));
            ArithDataModel before = m.Clone();

            Assert.Equal(ArithError.PrimeCountsLength, m.Prime(new ushort[] { 1, 2 }));
            Assert.Equal(ArithError.PrimeCountOutOfRange, m.Prime(new ushort[] { 1, 0, 2 }));
            Assert.Equal(ArithError.PrimeCountOutOfRange, m.Prime(new ushort[] { 1, 8193, 2 }));
            Assert.True(m.ContentEquals(before));

            Assert.Equal(ArithError.ModelNotInitialized, new ArithDataModel().Prime(ReadOnlySpan<ushort>.Empty));

            Assert.Equal(ArithError.None, m.Prime(new ushort[] { 1, 8192, 2 }));
            Assert.Equal(before.UpdateInterval, m.UpdateInterval);
            Assert.Equal(before.NumSymsUntilNextUpdate, m.NumSymsUntilNextUpdate);
            Assert.Equal(8195u, m.TotalSymFreq);

            ArithBitModel b = ArithBitModel.Create();
            ArithBitModel bBefore = b;
            Assert.Equal(ArithError.PrimeBitCounts, b.Prime(0u, 1u));
            Assert.Equal(ArithError.PrimeBitCounts, b.Prime(4096u, 4096u));
            Assert.Equal(ArithError.PrimeBitCounts, b.Prime(uint.MaxValue, 1u));
            Assert.Equal(bBefore, b);

            Assert.Equal(ArithError.None, b.Prime(13u, 3u));
            Assert.Equal(13u, b.Bit0Count);
            Assert.Equal(16u, b.BitCount);
            Assert.Equal(4, b.BitsUntilUpdate);
            Assert.Equal((13u * (0x80000000u / 16u)) >> 18, b.Bit0Prob);
        }

        [Fact]
        public void ArithInitRejectsShortStreams()
        {
            byte[] zeros = new byte[8];
            for (int len = 0; len < 5; len++)
                Assert.Equal(ArithError.BufferTooSmall, ArithDecoder.TryInit(zeros.AsSpan(0, len), out _));

            Assert.Equal(
                ArithError.None,
                ArithDecoder.TryInit(new byte[] { 1, 2, 3, 4, 5 }, out ArithDecoder d));
            Assert.Equal(0x01020304u, d.Value);
            Assert.Equal(uint.MaxValue, d.Length);
            Assert.Equal(4, d.CurOfs);
            Assert.Equal(5, d.BufSize);
        }

        [Fact]
        public void ArithCorruptStreamsNeverThrow()
        {
            byte[] allFf = new byte[64];
            Array.Fill(allFf, (byte)0xFF);
            byte[] all00 = new byte[64];
            byte[] shortFf = new byte[5];
            Array.Fill(shortFf, (byte)0xFF);

            byte[][] bufs = { allFf, all00, shortFf };
            for (int bIdx = 0; bIdx < bufs.Length; bIdx++)
            {
                byte[] buf = bufs[bIdx];
                Assert.Equal(ArithError.None, ArithDecoder.TryInit(buf, out ArithDecoder d));
                Assert.Equal(ArithError.None, ArithDataModel.TryCreate(37u, false, out ArithDataModel dm));
                Assert.Equal(ArithError.None, ArithDataModel.TryCreate(5u, true, out ArithDataModel dmSmall));
                ArithBitModel bm = ArithBitModel.Create();
                var g = new ArithGammaContexts();

                for (uint i = 0u; i < 10_000u; i++)
                {
                    _ = d.DecodeSym(dm);
                    _ = d.DecodeSym(dmSmall);
                    _ = d.DecodeBit(ref bm);
                    _ = d.GetBit();
                    _ = d.GetBits(1u + i % 20u);
                    _ = d.DecodeTruncatedBinary(2u + i);
                    _ = d.DecodeGamma(g);
                    Assert.True(d.Length >= Arith.ARITH_MIN_LEN);
                    Assert.True(d.CurOfs <= buf.Length);
                }
            }

            Assert.Equal(ArithError.None, ArithDecoder.TryInit(allFf, out ArithDecoder d2));
            Assert.Equal(0u, d2.GetBits(0u));
            Assert.Equal(0u, d2.GetBits(21u));
            Assert.Equal(0u, d2.DecodeTruncatedBinary(0u));
            Assert.Equal(0u, d2.DecodeTruncatedBinary(1u));
            _ = d2.DecodeTruncatedBinary(uint.MaxValue);
        }

        [Fact]
        public void ArithDecodeSymOnUninitializedModelIsANoOp()
        {
            byte[] stream = { 0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC };
            Assert.Equal(ArithError.None, ArithDecoder.TryInit(stream, out ArithDecoder d));
            uint valBefore = d.Value;
            uint lenBefore = d.Length;
            int curBefore = d.CurOfs;

            var dm = new ArithDataModel();
            Assert.Equal(0u, d.DecodeSym(dm));
            Assert.Equal(valBefore, d.Value);
            Assert.Equal(lenBefore, d.Length);
            Assert.Equal(curBefore, d.CurOfs);
            Assert.True(dm.ContentEquals(new ArithDataModel()));

            Assert.Equal(ArithError.None, ArithDataModel.TryCreate(9u, false, out ArithDataModel cleared));
            cleared.Clear();
            Assert.Equal(0u, d.DecodeSym(cleared));
            Assert.Equal(valBefore, d.Value);
            Assert.Equal(lenBefore, d.Length);
            Assert.Equal(curBefore, d.CurOfs);
        }

        [Fact]
        public void ArithAllFfGammaReturnsZero()
        {
            byte[] allFf = new byte[32];
            Array.Fill(allFf, (byte)0xFF);
            Assert.Equal(ArithError.None, ArithDecoder.TryInit(allFf, out ArithDecoder d));
            var g = new ArithGammaContexts();
            Assert.Equal(0u, d.DecodeGamma(g));
        }

        [Fact]
        public void ArithAllZeroDecodesSymbolZero()
        {
            byte[] allZero = new byte[32];
            Assert.Equal(ArithError.None, ArithDecoder.TryInit(allZero, out ArithDecoder d));
            Assert.Equal(ArithError.None, ArithDataModel.TryCreate(100u, false, out ArithDataModel dm));
            for (int i = 0; i < 1000; i++)
                Assert.Equal(0u, d.DecodeSym(dm));
            Assert.True(dm.TotalSymFreq < Arith.DM_MAX_COUNT + 2054u * 8u);
        }

        // ---------------------------------------------------------------------
        // Bits tests (rust/xuastc-dec/src/xuastc/bits.rs)

        [Fact]
        public void BitwiseLsbFirstAndPastEnd()
        {
            var d = new BitwiseDecoder(new byte[] { 0b1010_0110, 0xFF });
            Assert.Equal(0b110u, d.GetBits(3u));
            Assert.Equal(0u, d.GetBits(0u));
            Assert.Equal(0b111_0100u, d.GetBits(7u));
            Assert.True(d.AtEnd);
            Assert.Equal(6L, d.GetBitsRemaining());
            Assert.Equal(0x3Fu, d.GetBits(32u));
            Assert.Equal(0u, d.GetBits(32u));
            Assert.Equal(6L, d.GetBitsRemaining());
        }

        [Fact]
        public void Bitwise32BitReads()
        {
            byte[] bytes = { 0x78, 0x56, 0x34, 0x12, 0xEF, 0xCD, 0xAB, 0x89 };
            var d = new BitwiseDecoder(bytes);
            Assert.Equal(0x12345678u, d.GetBits(32u));
            Assert.Equal(0x89ABCDEFu, d.GetBits(32u));

            var d2 = new BitwiseDecoder(bytes);
            Assert.Equal(8u, d2.GetBits(4u));
            Assert.Equal(0x01234567u, d2.GetBits(28u));
        }

        [Fact]
        public void BitwiseTruncatedBinary()
        {
            var d1 = new BitwiseDecoder(new byte[] { 0b0000_0011, 0b0000_0111 });
            Assert.Equal(3u, d1.DecodeTruncatedBinary(5u));
            var d2 = new BitwiseDecoder(new byte[] { 0b0000_0111 });
            Assert.Equal(4u, d2.DecodeTruncatedBinary(5u));
            var d3 = new BitwiseDecoder(new byte[] { 0b10 });
            Assert.Equal(2u, d3.DecodeTruncatedBinary(5u));

            byte[] ff = new byte[8];
            Array.Fill(ff, (byte)0xFF);
            Assert.Equal(0u, new BitwiseDecoder(ff).DecodeTruncatedBinary(0u));
            Assert.Equal(0u, new BitwiseDecoder(ff).DecodeTruncatedBinary(1u));
            _ = new BitwiseDecoder(ff).DecodeTruncatedBinary(uint.MaxValue);
        }

        [Fact]
        public void SimplifiedCodesAndOverrun()
        {
            var d = new SimplifiedBitwiseDecoder(new byte[] { 0b1110_0100 });
            Assert.Equal(0u, d.GetBits2());
            Assert.Equal(1u, d.GetBits2());
            Assert.Equal(2u, d.GetBits2());
            Assert.Equal(3u, d.GetBits2());
            Assert.True(d.AtEnd && !d.Overrun);
            Assert.Equal(0u, d.GetBits2());
            Assert.True(d.Overrun);

            var d2 = new SimplifiedBitwiseDecoder(new byte[] { 0xA5, 7 });
            Assert.Equal(5u, d2.GetBits4());
            Assert.Equal(0xAu, d2.GetBits4());
            Assert.Equal(7u, d2.GetBits(4u));

            var d3 = new SimplifiedBitwiseDecoder(new byte[] { 9 });
            Assert.Equal(9u, d3.GetBits8());
            Assert.Equal(0u, d3.GetBits8());
            Assert.True(d3.Overrun);

            // Unreachable widths never throw.
            var d4 = new SimplifiedBitwiseDecoder(new byte[] { 0xFF, 0xFF, 0xFF, 0xFF });
            uint[] widths = { 0u, 3u, 9u, 31u, 32u, 33u, uint.MaxValue };
            for (int i = 0; i < widths.Length; i++)
                _ = d4.GetBits(widths[i]);

            // Verify storage in an array of 19 decoders (full Zstd side streams) and slice constructor.
            byte[] backing = { 0x00, 0x42, 0x99, 0xFF };
            var sides = new SimplifiedBitwiseDecoder[19];
            for (int i = 0; i < sides.Length; i++)
                sides[i] = new SimplifiedBitwiseDecoder(backing, 1, 2);
            Assert.Equal(0x42u, sides[7].GetBits8());
            Assert.Equal(0x99u, sides[7].GetBits8());
            Assert.True(sides[7].AtEnd && !sides[7].Overrun);
        }

        // ---------------------------------------------------------------------
        // Prime tests (rust/xuastc-dec/src/xuastc/prime.rs)

        [Fact]
        public void PrimeGoldenHash()
        {
            ulong h = Prime.XuastcLdrHashPrimedModels();
            Assert.Equal(Prime.XUASTC_LDR_PRIMED_MODELS_GOLDEN_HASH, h);
            Assert.Equal(0xAD08C07FA7083F41ul, h);
            Assert.True(Prime.XuastcLdrPrimeModelsSelfCheck());
        }

        [Fact]
        public void PrimeCountTableShape()
        {
            XuastcLdrPriorCounts c = Prime.G_PRIOR_COUNTS;
            Assert.Equal(Prime.XUASTC_LDR_PRIOR_NUM_COUNTS, c.Ofs[Prime.XUASTC_LDR_PRIOR_NUM_DATA_MODELS]);
            for (int i = 0; i < c.Counts.Length; i++)
                Assert.InRange(c.Counts[i], (ushort)1, (ushort)1024);

            int k = 0;
            for (int f = 0; f < Prime.G_PRIOR_HASH_FAMILIES.GetLength(0); f++)
            {
                int famCount = Prime.G_PRIOR_HASH_FAMILIES[f, 0];
                for (int m = 0; m < famCount; m++)
                {
                    Assert.True(c.TryGetModelCounts(k, out ReadOnlySpan<ushort> mc));
                    Assert.Equal((int)Prime.XuastcLdrPriorNumSyms(f, m), mc.Length);
                    uint total = 0u;
                    for (int j = 0; j < mc.Length; j++)
                        total += mc[j];
                    Assert.True(total < Arith.DM_MAX_COUNT, string.Format(CultureInfo.InvariantCulture, "model {0}: total {1}", k, total));
                    k++;
                }
            }
            Assert.Equal(Prime.XUASTC_LDR_PRIOR_NUM_DATA_MODELS, k);
            Assert.False(c.TryGetModelCounts(64, out _));

            Assert.Equal(6u, Prime.XuastcLdrPriorNumSyms(2, 0));
            Assert.Equal(256u, Prime.XuastcLdrPriorNumSyms(2, 16));
            Assert.Equal(32u, Prime.XuastcLdrPriorNumSyms(3, 11));
            Assert.Equal(33u, Prime.XuastcLdrPriorNumSyms(11, 1));
            Assert.Equal(0u, Prime.XuastcLdrPriorNumSyms(14, 0));

            int bitSum = 0;
            for (int i = 0; i < Prime.BIT_FAMILY_SIZES.Length; i++)
                bitSum += Prime.BIT_FAMILY_SIZES[i];
            Assert.Equal(bitSum, Prime.BIT_P1_PERCENT.Length);

            Assert.True(Prime.TryGetPriorBitCounts(0, out uint c0, out uint c1));
            Assert.Equal((15u, 1u), (c0, c1));
            Assert.True(Prime.TryGetPriorBitCounts(1, out c0, out c1));
            Assert.Equal((1u, 15u), (c0, c1));
            Assert.False(Prime.TryGetPriorBitCounts(14, out _, out _));
        }

        [Fact]
        public void PrimeModeCountsByHand()
        {
            Assert.True(Prime.G_PRIOR_COUNTS.TryGetModelCounts(0, out ReadOnlySpan<ushort> mc));
            Assert.Equal(new ushort[] { 2, 30, 1, 1, 1, 1 }, mc.ToArray());
        }

        [Fact]
        public void PrimeHybridSkipsWeightModelsAndSchedulesStay()
        {
            Assert.Equal(ArithError.None, XuastcLdrPrimedModelSet.TryCreate(false, false, out XuastcLdrPrimedModelSet flat));
            Assert.Equal(ArithError.None, XuastcLdrPrimedModelSet.TryCreate(true, false, out XuastcLdrPrimedModelSet full));
            Assert.Equal(ArithError.None, XuastcLdrPrimedModelSet.TryCreate(true, true, out XuastcLdrPrimedModelSet hybrid));

            for (int k = 0; k < Prime.XUASTC_LDR_PRIOR_NUM_DATA_MODELS; k++)
            {
                Assert.Equal(flat.Data[k].UpdateInterval, full.Data[k].UpdateInterval);
                Assert.Equal(flat.Data[k].NumSymsUntilNextUpdate, full.Data[k].NumSymsUntilNextUpdate);
                bool weightSide = (k >= 22 && k < 34) || (k >= 57 && k < 59);
                if (weightSide)
                    Assert.Equal(0u, hybrid.Data[k].GetNumDataSyms());
                else
                    Assert.True(full.Data[k].ContentEquals(hybrid.Data[k]));
            }

            Assert.True(full.Bits.AsSpan().SequenceEqual(hybrid.Bits));
            ArithBitModel flatBit = ArithBitModel.Create();
            for (int i = 0; i < flat.Bits.Length; i++)
                Assert.Equal(flatBit, flat.Bits[i]);
        }

        [Fact]
        public void PrimeRejectsBadInputsWithoutChanges()
        {
            Assert.Equal(ArithError.None, XuastcLdrPrimedModelSet.TryCreate(false, false, out XuastcLdrPrimedModelSet set1));
            Assert.Equal(ArithError.None, set1.Data[5].Init(7u, false)); // wrong alphabet (expected 6)
            XuastcLdrPrimedModelSet before1 = set1.Clone();
            XuastcLdrPriorModels view1 = set1.AsPriorModels();
            Assert.Equal(ArithError.PrimeAlphabetMismatch, Prime.XuastcLdrPrimeModels(ref view1));
            Assert.True(set1.ContentEquals(before1));

            Assert.Equal(ArithError.None, XuastcLdrPrimedModelSet.TryCreate(false, false, out XuastcLdrPrimedModelSet set2));
            XuastcLdrPrimedModelSet before2 = set2.Clone();
            XuastcLdrPriorModels view2 = set2.AsPriorModels();
            view2.Cem = view2.Cem.Slice(0, 7);
            Assert.Equal(ArithError.PrimeFamilySize, Prime.XuastcLdrPrimeModels(ref view2));
            Assert.True(set2.ContentEquals(before2));
        }

        [Fact]
        public void PrimeStripePrimingMatchesFullSet()
        {
            Assert.Equal(ArithError.None, XuastcLdrPrimedModelSet.TryCreate(true, false, out XuastcLdrPrimedModelSet full));
            Assert.Equal(ArithError.None, XuastcLdrPrimedModelSet.TryCreate(false, false, out XuastcLdrPrimedModelSet flat));

            var arr = new XuastcLdrStripeArrayModels
            {
                SolidDpcm = flat.Data.AsSpan(1, 4),
                EndpointDpcm = flat.Data.AsSpan(5, 17),
                WeightDpcm = flat.Data.AsSpan(22, 12),
                Cem = flat.Data.AsSpan(34, 8),
                Subset = flat.Data.AsSpan(42, 3),
                Ccs = flat.Data.AsSpan(45, 5),
                GridSize = flat.Data.AsSpan(50, 2),
                GridAniso = flat.Data.AsSpan(52, 3),
                DctMean = flat.Data.AsSpan(57, 2),
                ConfigReuse = flat.Data.AsSpan(60, 4),
                UseDct = flat.Bits.AsSpan(2, 4),
                UseBc = flat.Bits.AsSpan(6, 4),
                UsePartHash = flat.Bits.AsSpan(10, 4),
            };

            Assert.Equal(ArithError.None, Prime.XuastcLdrPrimeStripeModels(ref arr, out XuastcLdrPrimedSingleModels singles));
            Assert.True(singles.Mode.ContentEquals(full.Data[0]));
            Assert.True(singles.DctRunLen.ContentEquals(full.Data[55]));
            Assert.True(singles.DctCoeffMag.ContentEquals(full.Data[56]));
            Assert.True(singles.EndpointReuseDelta.ContentEquals(full.Data[59]));
            Assert.Equal(full.Bits[0], singles.IsBaseOfs);
            Assert.Equal(full.Bits[1], singles.UseDpcmEndpoints);

            for (int k = 1; k < 55; k++)
                Assert.True(flat.Data[k].ContentEquals(full.Data[k]));
            for (int k = 57; k < 59; k++)
                Assert.True(flat.Data[k].ContentEquals(full.Data[k]));
            for (int k = 60; k < 64; k++)
                Assert.True(flat.Data[k].ContentEquals(full.Data[k]));
            Assert.True(flat.Bits.AsSpan(2).SequenceEqual(full.Bits.AsSpan(2)));
        }

        // ---------------------------------------------------------------------
        // PartSeeds + TrialModes tests (rust/xuastc-dec/src/xuastc/trial_modes.rs)

        [Fact]
        public void CfgTableCrcAndSha256Parity()
        {
            ReadOnlySpan<byte> cfg = PartSeeds.AstcCfgsBin;
            Assert.Equal(TrialModes.BU_TOTAL_ASTC_CFGS * 3, cfg.Length);
            Assert.Equal(0x35D156E9u, Crc32(cfg));

            byte[] hash = SHA256.HashData(cfg);
            string hex = Convert.ToHexString(hash).ToLowerInvariant();
            Assert.Equal("42e15b3da108932bc5c036d977182ac48d913ba0b9c116e4274bbaca3ae4962b", hex);

            // Also verify byte-exact parity with rust/xuastc-dec/src/xuastc/astc_cfgs.bin when running inside the repo.
            string repoBin = Path.GetFullPath(
                Path.Combine(AppContext.BaseDirectory, "..", "..", "..", "..", "..", "..", "rust", "xuastc-dec", "src", "xuastc", "astc_cfgs.bin"));
            if (File.Exists(repoBin))
            {
                byte[] diskBytes = File.ReadAllBytes(repoBin);
                Assert.True(cfg.SequenceEqual(diskBytes));
            }
        }

        [Fact]
        public void SeedTableCrc()
        {
            var bytes = new byte[15_990 * 2];
            int pos = 0;
            int n = 0;
            for (int p = 0; p < 2; p++)
            {
                for (int b = 0; b < 14; b++)
                {
                    ushort[] tab = PartSeeds.G_UNIQUE_INDEX_TO_ASTC_PART_SEED[p][b];
                    for (int i = 0; i < tab.Length; i++)
                    {
                        ushort v = tab[i];
                        bytes[pos++] = (byte)(v & 0xFF);
                        bytes[pos++] = (byte)(v >> 8);
                        n++;
                    }
                }
            }
            Assert.Equal(15_990, n);
            Assert.Equal(0x65DE957Du, Crc32(bytes));

            for (uint b = 0u; b < 14u; b++)
            {
                for (uint p = 2u; p <= 3u; p++)
                {
                    uint t = TrialModes.GetTotalUniquePatterns(b, p);
                    Assert.True(t > 0u);
                    Assert.True(TrialModes.UniquePatIndexToPartSeed(b, p, t - 1u).HasValue);
                    Assert.False(TrialModes.UniquePatIndexToPartSeed(b, p, t).HasValue);
                }
            }
            Assert.Equal(0u, TrialModes.GetTotalUniquePatterns(0u, 1u));
            Assert.Equal(0u, TrialModes.GetTotalUniquePatterns(14u, 2u));
        }

        [Fact]
        public void TrialModeCounts()
        {
            int[] want = { 2219, 2944, 3801, 4534, 5320, 5610, 6460, 6359, 7248, 7681, 8483, 9285, 9798, 10_311 };
            for (uint i = 0u; i < (uint)want.Length; i++)
            {
                TrialModes? t = TrialModes.Get(i);
                Assert.NotNull(t);
                Assert.Equal(want[i], t!.Modes.Length);

                int grouped = 0;
                for (int g = 0; g < t.Groups.Length; g++)
                {
                    uint[] group = t.Groups[g];
                    grouped += group.Length;
                    for (int j = 1; j < group.Length; j++)
                        Assert.True(group[j - 1] < group[j]);
                }
                Assert.Equal(t.Modes.Length, grouped);
            }

            TrialModes t0 = TrialModes.Get(0u)!;
            Assert.False(t0.Candidates(8u, 0u, 0u, 1u, 0u).IsEmpty);
            Assert.True(t0.Candidates(3u, 0u, 0u, 0u, 0u).IsEmpty);
            Assert.True(t0.Candidates(14u, 0u, 0u, 0u, 0u).IsEmpty);
            Assert.Null(TrialModes.Get(14u));
        }

        [Fact]
        public void TrialModeHashesAndHelpers()
        {
            Assert.Equal(0, TrialModes.PartHashIndex(0u));
            Assert.Equal((int)(0x9E3779B9u & 0x3Fu), TrialModes.PartHashIndex(1u));
            Assert.Equal(unchecked((int)((3u * 2_654_435_769u) & 0x7Fu)), TrialModes.TmHashIndex(3u));
            Assert.Equal(7, TrialModes.CemToLdrCemIndex(13u));
            Assert.Equal(0, TrialModes.CemToLdrCemIndex(5u));

            Assert.Equal(0u, TrialModes.CalcGridAnisoVal(4u, 4u, 8u, 8u));
            Assert.Equal(1u, TrialModes.CalcGridAnisoVal(6u, 4u, 8u, 8u));
            Assert.Equal(2u, TrialModes.CalcGridAnisoVal(4u, 6u, 8u, 8u));
            Assert.Equal(1u, TrialModes.CalcGridSizeVal(3u, 3u, 4u, 4u));
            Assert.Equal(0u, TrialModes.CalcGridSizeVal(2u, 3u, 4u, 4u));

            Assert.Equal(TrialModes.NUM_REUSE_XY_DELTAS, TrialModes.G_REUSE_XY_DELTAS.Length);
            for (int i = 0; i < TrialModes.G_REUSE_XY_DELTAS.Length; i++)
            {
                (int dx, int dy) = TrialModes.G_REUSE_XY_DELTAS[i];
                Assert.True(dy <= 0 && (dy < 0 || dx < 0));
            }
        }
    }
}
