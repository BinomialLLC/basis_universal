// AstcHelpersP1cTests.cs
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
//   rust/xuastc-dec/src/astc_helpers/unpack.rs
//   rust/xuastc-dec/src/astc_helpers/pack.rs

using System;
using BasisUniversal.AstcHelpers;
using Xunit;

namespace BasisUniversal.Tests
{
    public class AstcHelpersP1cTests
    {
        // PCG32 (XSH-RR), identical to Rust test_util::Rng
        private struct Pcg32
        {
            private ulong _state;
            private readonly ulong _inc;

            public Pcg32(ulong seed)
            {
                _state = 0ul;
                _inc = (54ul << 1) | 1ul;
                NextU32();
                _state = unchecked(_state + seed);
                NextU32();
            }

            public uint NextU32()
            {
                unchecked
                {
                    ulong old = _state;
                    _state = old * 6364136223846793005ul + _inc;
                    uint x = (uint)(((old >> 18) ^ old) >> 27);
                    return DetOps.Rotr32(x, (int)(old >> 59));
                }
            }

            public uint Below(uint n)
            {
                unchecked
                {
                    uint threshold = (0u - n) % n;
                    while (true)
                    {
                        uint r = NextU32();
                        if (r >= threshold)
                            return r % n;
                    }
                }
            }
        }

        private static AstcBlock RndBlock(ref Pcg32 r)
        {
            Span<byte> buf = stackalloc byte[16];
            for (int i = 0; i < 16; i++)
                buf[i] = (byte)r.Below(256u);
            return AstcBlock.FromBytes(buf);
        }

        private static uint GridWeightCount(LogAstcBlock l) =>
            (l.DualPlane ? 2u : 1u) * (uint)l.GridWidth * (uint)l.GridHeight;

        /// <summary>
        /// A 2-partition CEM 8 test block with its derived endpoint range.
        /// Rust: <c>pack::tests::two_partition_block</c>
        /// </summary>
        private static LogAstcBlock TwoPartitionBlock()
        {
            var l = new LogAstcBlock
            {
                GridWidth = 4,
                GridHeight = 4,
                WeightIseRange = 5,
                NumPartitions = 2,
                EndpointIseRange = 20,
                PartitionId = 5,
            };
            l.ColorEndpointModes[0] = 8;
            l.ColorEndpointModes[1] = 8;
            AstcError err = Pack.PackAstcBlockQuiet(l, out _, PackFlags.None, out byte expected);
            Assert.Equal(AstcError.EndpointRangeMismatch, err);
            l.EndpointIseRange = expected;
            return l;
        }

        /// <summary>
        /// Caller parameter errors assert in Debug builds and return the exact <c>*Quiet</c> variant's error in Release builds.
        /// Rust: <c>pack::tests::check_caller_error</c>
        /// </summary>
        private static void CheckCallerError(Func<AstcError> publicCall, AstcError quietResult)
        {
            Assert.NotEqual(AstcError.None, quietResult);
#if DEBUG
            Exception? ex = Record.Exception(() => publicCall());
            Assert.NotNull(ex);
#else
            Assert.Equal(quietResult, publicCall());
#endif
        }

        // =====================================================================
        // unpack.rs tests
        // =====================================================================

        [Fact]
        public void VoidExtentRoundTripAndErrors()
        {
            Pack.PackVoidExtentLdr(0x1234, 0xFFFF, 0, 0x8001, out AstcBlock ldr);
            Uint128 ldrBits = ldr.ToUint128();
            var b = new LogAstcBlock();
            Assert.Equal(AstcError.None, Unpack.DecodeVoidExtent(in ldrBits, b, true));
            Assert.True(b.SolidColorFlagLdr && !b.SolidColorFlagHdr);
            Assert.Equal(new ushort[] { 0x1234, 0xFFFF, 0, 0x8001 }, b.SolidColor);

            // HDR with a NaN: rejected after the flag and colour were written (C++ order), accepted when not rejecting.
            Pack.PackVoidExtentHdr(0x3C00, 0x7C01, 0, 0, out AstcBlock hdr);
            Uint128 hdrBits = hdr.ToUint128();
            b.Clear();
            Assert.Equal(AstcError.VoidExtentNanInf, Unpack.DecodeVoidExtent(in hdrBits, b, true));
            Assert.True(b.SolidColorFlagHdr && b.SolidColor[1] == 0x7C01);

            b.Clear();
            Assert.Equal(AstcError.None, Unpack.DecodeVoidExtent(in hdrBits, b, false));

            // Reserved bits (bit 10 cleared) and coordinates.
            Uint128 badReserved = ldrBits & ~(Uint128.One << 10);
            b.Clear();
            Assert.Equal(AstcError.VoidExtentReservedBits, Unpack.DecodeVoidExtent(in badReserved, b, true));

            Uint128 coordsMask = ((Uint128.One << 52) - Uint128.One) << 12;
            Uint128 MakeCoords(ulong minS, ulong maxS, ulong minT, ulong maxT)
            {
                ulong c = minS | (maxS << 13) | (minT << 26) | (maxT << 39);
                return (ldrBits & ~coordsMask) | (Uint128.FromU64(c) << 12);
            }

            Uint128 badCoords = MakeCoords(5, 5, 0, 1);
            b.Clear();
            Assert.Equal(AstcError.VoidExtentBadCoords, Unpack.DecodeVoidExtent(in badCoords, b, true));

            Uint128 goodCoords = MakeCoords(0, 1, 0, 1);
            b.Clear();
            Assert.Equal(AstcError.None, Unpack.DecodeVoidExtent(in goodCoords, b, true));

            Assert.True(Unpack.IsHalfInfOrNan(0xFC00));
            Assert.True(Unpack.IsHalfInfOrNan(0x7FFF));
            Assert.False(Unpack.IsHalfInfOrNan(0x7BFF));

            // Span overload BufferTooSmall check
            Assert.Equal(AstcError.BufferTooSmall, Unpack.UnpackBlockQuiet(new byte[15], b, 4u, 4u, true));
            Assert.Equal(AstcError.None, Unpack.UnpackBlockQuiet(ldr.ToArray(), b, 4u, 4u, true));
            Assert.True(b.SolidColorFlagLdr && !b.ErrorFlag);
        }

        // =====================================================================
        // pack.rs tests
        // =====================================================================

        /// <summary>
        /// Random physical blocks: whatever unpacks re-packs, and unpack(pack(unpack(x))) == unpack(x) (SPEC A.7.4).
        /// Rust: <c>pack::tests::random_physical_round_trip</c>
        /// </summary>
        [Fact]
        public void RandomPhysicalRoundTrip()
        {
            var r = new Pcg32(11);
            uint accepted = 0u;
            uint exact = 0u;
            var l = new LogAstcBlock();
            var l2 = new LogAstcBlock();

            for (uint i = 0u; i < 200_000u; i++)
            {
                int idx = (int)(i % 14u);
                uint bw = AstcTables.G_ASTC_BLOCK_SIZES[idx].Width;
                uint bh = AstcTables.G_ASTC_BLOCK_SIZES[idx].Height;
                AstcBlock b = RndBlock(ref r);
                if (Unpack.UnpackBlockQuiet(in b, l, bw, bh, true) != AstcError.None)
                    continue;
                accepted++;

                Assert.Equal(AstcError.None, Pack.PackAstcBlockQuiet(l, out AstcBlock p, PackFlags.None));
                if (p == b)
                    exact++;

                Assert.Equal(AstcError.None, Unpack.UnpackBlockQuiet(in p, l2, bw, bh, true));
                Assert.Equal(l, l2);

                // The streamlined packer agrees with the reference wherever its contract holds.
                if (Pack.PackAstcBlockXuastcLdrInternal(l, out AstcBlock q, out StreamlinedCheck chk) == AstcError.None)
                {
                    Assert.Equal(StreamlinedCheck.None, chk);
                    Assert.Equal(p, q);
                }
            }

            Assert.True(accepted > 20_000u && exact > 1_000u, $"accepted={accepted} exact={exact}");
        }

        /// <summary>
        /// Random valid logical blocks: pack -&gt; unpack is the identity; the suboptimal flag is honoured.
        /// Rust: <c>pack::tests::random_logical_round_trip_and_suboptimal</c>
        /// </summary>
        [Fact]
        public void RandomLogicalRoundTripAndSuboptimal()
        {
            var r = new Pcg32(5);
            uint ok = 0u;
            uint subopt = 0u;
            var l = new LogAstcBlock();
            var back = new LogAstcBlock();

            for (int iter = 0; iter < 100_000; iter++)
            {
                int sizeIdx = (int)r.Below(14u);
                uint bw = AstcTables.G_ASTC_BLOCK_SIZES[sizeIdx].Width;
                uint bh = AstcTables.G_ASTC_BLOCK_SIZES[sizeIdx].Height;

                l.Clear();
                l.GridWidth = (byte)(2u + r.Below(bw - 1u));
                l.GridHeight = (byte)(2u + r.Below(bh - 1u));
                l.DualPlane = r.Below(4u) == 0u;
                l.WeightIseRange = (byte)r.Below(12u);
                l.NumPartitions = (byte)(1u + r.Below(4u));
                l.EndpointIseRange = 20;

                if (l.DualPlane)
                    l.ColorComponentSelector = (byte)r.Below(4u);

                uint baseClass = r.Below(4u);
                for (int j = 0; j < l.NumPartitions; j++)
                {
                    uint cls = baseClass + r.Below(2u);
                    if (cls > 3u) cls = 3u;
                    l.ColorEndpointModes[j] = (byte)(cls * 4u + r.Below(4u));
                }

                if (l.NumPartitions > 1)
                {
                    l.PartitionId = (ushort)r.Below(1024u);
                    if (r.Below(4u) == 0u)
                    {
                        l.UsesSuboptimalCemEncoding = true;
                        byte c0 = l.ColorEndpointModes[0];
                        for (int j = 0; j < l.NumPartitions; j++)
                            l.ColorEndpointModes[j] = c0;
                    }
                }

                AstcError pre = Pack.PackAstcBlockQuiet(l, out _, PackFlags.None, out byte expected);
                if (pre == AstcError.EndpointRangeMismatch)
                    l.EndpointIseRange = expected;
                else if (pre != AstcError.None)
                    continue;

                uint el = AstcConstants.GetIseLevels(l.EndpointIseRange)!.Value;
                uint wl = AstcConstants.GetIseLevels(l.WeightIseRange)!.Value;
                for (int i = 0; i < l.Endpoints.Length; i++)
                    l.Endpoints[i] = (byte)r.Below(el);
                for (int i = 0; i < l.Weights.Length; i++)
                    l.Weights[i] = (byte)r.Below(wl);

                int tcv = 0;
                for (int j = 0; j < l.NumPartitions; j++)
                    tcv += (int)AstcConstants.GetNumCemValues(l.ColorEndpointModes[j]);
                int nw = (int)GridWeightCount(l);
                Array.Clear(l.Endpoints, tcv, l.Endpoints.Length - tcv);
                Array.Clear(l.Weights, nw, l.Weights.Length - nw);

                var st = new PackStats();
                Assert.Equal(AstcError.None, Pack.PackAstcBlockQuiet(l, out AstcBlock p, PackFlags.None, ref st));
                Assert.True(st.HeaderBits >= 17u && st.WeightBits >= 24u);

                Assert.Equal(AstcError.None, Unpack.UnpackBlockQuiet(in p, back, bw, bh, true));
                Assert.Equal(l, back);
                ok++;
                if (l.UsesSuboptimalCemEncoding)
                    subopt++;

                AstcError sErr = Pack.PackAstcBlockXuastcLdrInternal(l, out AstcBlock q, out StreamlinedCheck chk);
                if (sErr == AstcError.None)
                {
                    Assert.Equal(StreamlinedCheck.None, chk);
                    Assert.Equal(p, q);
                }
                else
                {
                    bool diffCem = false;
                    for (int j = 1; j < l.NumPartitions; j++)
                    {
                        if (l.ColorEndpointModes[j] != l.ColorEndpointModes[0])
                        {
                            diffCem = true;
                            break;
                        }
                    }
                    Assert.Equal(AstcError.StreamlinedContract, sErr);
                    Assert.True(l.UsesSuboptimalCemEncoding || diffCem);
                }
            }

            Assert.True(ok > 10_000u && subopt > 500u, $"ok={ok} subopt={subopt}");
        }

        [Fact]
        public void PackErrorOrderFlagsAndStats()
        {
            var l = new LogAstcBlock
            {
                GridWidth = 4,
                GridHeight = 4,
                WeightIseRange = 5,
                NumPartitions = 1,
                EndpointIseRange = 4, // never the derived range here
            };
            l.ColorEndpointModes[0] = 8;

            var st = new PackStats();
            Assert.Equal(
                AstcError.EndpointRangeMismatch,
                Pack.PackAstcBlockQuiet(l, out _, PackFlags.None, ref st, out byte expected));
            // Header stats were accumulated before the failure: 11 + 2 + 4.
            Assert.Equal((17u, 0u, 0u), (st.HeaderBits, st.EndpointBits, st.WeightBits));

            l.EndpointIseRange = expected;
            Assert.Equal(
                AstcError.None,
                Pack.PackAstcBlockQuiet(l, out _, PackFlags.VALIDATE_EARLY_OUT_AT_ENDPOINT_ISE_CHECKS));
            Assert.Equal(
                AstcError.None,
                Pack.PackAstcBlockQuiet(l, out _, PackFlags.VALIDATE_SKIP_FINAL_ENDPOINT_WEIGHT_PACKING));

            l.Weights[0] = 8; // >= levels(5) = 8
            Assert.Equal(AstcError.ValueOutOfRange, Pack.PackAstcBlockQuiet(l, out _));
            Assert.Equal(
                AstcError.StreamlinedContract,
                Pack.PackAstcBlockXuastcLdrInternal(l, out _, out StreamlinedCheck chk));
            Assert.Equal(StreamlinedCheck.ValueOutOfRange, chk);
            l.Weights[0] = 0;

            var e = l.Clone();
            e.ErrorFlag = true;
            Assert.Equal(AstcError.ErrorFlagSet, Pack.PackAstcBlockQuiet(e, out _));

            e = l.Clone();
            e.UsesSuboptimalCemEncoding = true;
            Assert.Equal(AstcError.SuboptimalSinglePartition, Pack.PackAstcBlockQuiet(e, out _));

            e = l.Clone();
            e.NumPartitions = 2;
            e.ColorEndpointModes[0] = 0;
            e.ColorEndpointModes[1] = 12;
            Assert.Equal(AstcError.CemClassSpan, Pack.PackAstcBlockQuiet(e, out _));

            e = l.Clone();
            e.GridWidth = 13;
            Assert.Equal(AstcError.UnencodableBlockMode, Pack.PackAstcBlockQuiet(e, out _));

            // Both solid flags: a caller error (C++ release would pack the LDR void extent).
            var s = l.Clone();
            s.SolidColorFlagLdr = true;
            s.SolidColorFlagHdr = true;
            s.SolidColor[0] = 1; s.SolidColor[1] = 2; s.SolidColor[2] = 3; s.SolidColor[3] = 4;
            Assert.Equal(AstcError.ConflictingSolidFlags, Pack.PackAstcBlockQuiet(s, out _));
            Assert.Equal(AstcError.StreamlinedContract, Pack.PackAstcBlockXuastcLdrInternal(s, out _, out chk));
            Assert.Equal(StreamlinedCheck.Flags, chk);

            s.SolidColorFlagHdr = false;
            Assert.Equal(AstcError.None, Pack.PackAstcBlockQuiet(s, out AstcBlock gotSolid));
            Pack.PackVoidExtentLdr(1, 2, 3, 4, out AstcBlock wantSolid);
            Assert.Equal(wantSolid, gotSolid);

            // Single plane with a non-zero CCS: a caller error (C++ release drops the selector), checked first.
            var c = l.Clone();
            c.DualPlane = false;
            c.ColorComponentSelector = 2;
            Assert.Equal(AstcError.SinglePlaneCcs, Pack.PackAstcBlockQuiet(c, out _));
            c.SolidColorFlagLdr = true;
            c.SolidColorFlagHdr = true;
            Assert.Equal(AstcError.SinglePlaneCcs, Pack.PackAstcBlockQuiet(c, out _));

            AstcBlock zeroBlk = default;
            Assert.Equal(AstcError.InvalidBlockSize, Unpack.UnpackBlockQuiet(in zeroBlk, new LogAstcBlock(), 3u, 3u, true));
            Assert.Equal(1ul << 63, Bise.RevQword(1ul));
        }

        [Fact]
        public void StreamlinedPartitionIdCheck8()
        {
            LogAstcBlock l = TwoPartitionBlock();
            Assert.Equal(AstcError.None, Pack.PackAstcBlockXuastcLdrInternal(l, out AstcBlock q, out StreamlinedCheck chk));
            Assert.Equal(StreamlinedCheck.None, chk);
            Assert.Equal(AstcError.None, Pack.PackAstcBlockQuiet(l, out AstcBlock p));
            Assert.Equal(p, q);

            foreach (ushort pid in new ushort[] { 1024, 0xFFFF })
            {
                var m = l.Clone();
                m.PartitionId = pid;
                Assert.Equal(AstcError.InvalidPartitionId, Pack.PackAstcBlockQuiet(m, out _));
                Assert.Equal(AstcError.StreamlinedContract, Pack.PackAstcBlockXuastcLdrInternal(m, out _, out chk));
                Assert.Equal(StreamlinedCheck.PartitionId, chk);
            }

            var o = new LogAstcBlock
            {
                GridWidth = 4,
                GridHeight = 4,
                WeightIseRange = 5,
                NumPartitions = 1,
                EndpointIseRange = 20,
            };
            o.ColorEndpointModes[0] = 8;
            if (Pack.PackAstcBlockQuiet(o, out _, PackFlags.None, out byte expected) == AstcError.EndpointRangeMismatch)
                o.EndpointIseRange = expected;

            Assert.Equal(AstcError.None, Pack.PackAstcBlockXuastcLdrInternal(o, out _, out chk));
            Assert.Equal(StreamlinedCheck.None, chk);

            o.PartitionId = 77;
            Assert.Equal(AstcError.InvalidPartitionId, Pack.PackAstcBlockQuiet(o, out _));
            Assert.Equal(AstcError.StreamlinedContract, Pack.PackAstcBlockXuastcLdrInternal(o, out _, out chk));
            Assert.Equal(StreamlinedCheck.PartitionId, chk);
        }

        [Fact]
        public void PublicEntryPointsAssertOnCallerErrors()
        {
            LogAstcBlock l = TwoPartitionBlock();
            l.PartitionId = 0xFFFF;
            CheckCallerError(
                () => Pack.PackAstcBlockXuastcLdr(l, out _),
                Pack.PackAstcBlockXuastcLdrInternal(l, out _, out _));

            var s = new LogAstcBlock { SolidColorFlagLdr = true, SolidColorFlagHdr = true };
            CheckCallerError(
                () => Pack.PackAstcBlock(s, out _),
                Pack.PackAstcBlockQuiet(s, out _));

            s.SolidColorFlagHdr = false;
            s.ColorComponentSelector = 3;
            CheckCallerError(
                () => Pack.PackAstcBlock(s, out _),
                Pack.PackAstcBlockQuiet(s, out _));

            AstcBlock zeroBlk = default;
            var tmpLog = new LogAstcBlock();
            CheckCallerError(
                () => Unpack.UnpackBlock(in zeroBlk, tmpLog, 3u, 3u, true),
                Unpack.UnpackBlockQuiet(in zeroBlk, tmpLog, 3u, 3u, true));

            byte[] a = new byte[16];
            byte[] b = new byte[16];
            byte[] zero1 = { 0 };
            byte[] nine1 = { 9 };
            CheckCallerError(
                () => Bise.EncodeBise(a, zero1, 0u, 21),
                Bise.EncodeBiseQuiet(b, zero1, 0u, 21));
            CheckCallerError(
                () => Bise.EncodeBiseFast(a, nine1, 0u, 2),
                Bise.EncodeBiseFastQuiet(b, nine1, 0u, 2));

            byte[] va = new byte[4];
            byte[] vb = new byte[4];
            CheckCallerError(
                () => Bise.DecodeBise(21u, va, a, 0u),
                Bise.DecodeBiseQuiet(21u, vb, b, 0u));

            CheckCallerError(
                () => AstcTables.CreateQuantTables(null, null, null, null, 3u, false),
                AstcTables.CreateQuantTablesQuiet(null, null, null, null, 3u, false));
        }

        /// <summary>
        /// Data errors never assert: a reserved block mode from the block bytes is an error in every build.
        /// Rust: <c>pack::tests::unpack_data_errors_do_not_assert</c>
        /// </summary>
        [Fact]
        public void UnpackDataErrorsDoNotAssert()
        {
            AstcBlock zeroBlk = default;
            Assert.Equal(AstcError.ReservedBlockMode, Unpack.UnpackBlock(in zeroBlk, new LogAstcBlock(), 4u, 4u, true));

            LogAstcBlock m = TwoPartitionBlock();
            // Not a caller error of PackAstcBlock: returns EndpointRangeMismatch without asserting.
            m.EndpointIseRange = 4;
            Assert.Equal(AstcError.EndpointRangeMismatch, Pack.PackAstcBlock(m, out _));
        }

        [Fact]
        public void VoidExtentBytesAndStats()
        {
            var s = new PackStats();
            Pack.PackVoidExtentLdr(0x0102, 0x0304, 0x0506, 0x0708, out AstcBlock b, ref s);
            Assert.Equal(
                new byte[] { 0xFC, 0xFD, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 2, 1, 4, 3, 6, 5, 8, 7 },
                b.ToArray());

            Pack.PackVoidExtentHdr(0x3C00, 0, 0xFFFF, 1, out b, ref s);
            Assert.Equal(
                new byte[] { 0xFC, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0x3C, 0, 0, 0xFF, 0xFF, 1, 0 },
                b.ToArray());
            Assert.Equal(80u + 72u, s.HeaderBits);

            s.HeaderBits = uint.MaxValue;
            Pack.PackVoidExtentHdr(0, 0, 0, 0, out _, ref s);
            Assert.Equal(71u, s.HeaderBits);
        }

        [Fact]
        public void StreamlinedAllEightChecksAndPartialPackFlags()
        {
            LogAstcBlock valid = TwoPartitionBlock();

            // Check 1: Flags (error_flag, solid_color_flag_hdr, uses_suboptimal_cem_encoding)
            var t = valid.Clone();
            t.UsesSuboptimalCemEncoding = true;
            Assert.Equal(AstcError.StreamlinedContract, Pack.PackAstcBlockXuastcLdrInternal(t, out _, out StreamlinedCheck chk));
            Assert.Equal(StreamlinedCheck.Flags, chk);

            // Check 2: PartitionsOrCems
            t = valid.Clone();
            t.ColorEndpointModes[1] = 9;
            Assert.Equal(AstcError.StreamlinedContract, Pack.PackAstcBlockXuastcLdrInternal(t, out _, out chk));
            Assert.Equal(StreamlinedCheck.PartitionsOrCems, chk);

            // Check 3: IseRanges
            t = valid.Clone();
            t.WeightIseRange = 12;
            Assert.Equal(AstcError.StreamlinedContract, Pack.PackAstcBlockXuastcLdrInternal(t, out _, out chk));
            Assert.Equal(StreamlinedCheck.IseRanges, chk);

            // Check 4: DualPlane
            t = valid.Clone();
            t.DualPlane = false;
            t.ColorComponentSelector = 1;
            Assert.Equal(AstcError.StreamlinedContract, Pack.PackAstcBlockXuastcLdrInternal(t, out _, out chk));
            Assert.Equal(StreamlinedCheck.DualPlane, chk);

            // Check 5: Counts (grid weights > 64)
            t = valid.Clone();
            t.GridWidth = 10;
            t.GridHeight = 10;
            Assert.Equal(AstcError.StreamlinedContract, Pack.PackAstcBlockXuastcLdrInternal(t, out _, out chk));
            Assert.Equal(StreamlinedCheck.Counts, chk);

            // Check 6: EndpointRangeNotDerived
            t = valid.Clone();
            t.EndpointIseRange = 4;
            Assert.Equal(AstcError.StreamlinedContract, Pack.PackAstcBlockXuastcLdrInternal(t, out _, out chk));
            Assert.Equal(StreamlinedCheck.EndpointRangeNotDerived, chk);

            // Check 7: ValueOutOfRange (endpoint symbol out of range)
            t = valid.Clone();
            t.Endpoints[0] = (byte)AstcConstants.GetIseLevels(t.EndpointIseRange)!.Value;
            Assert.Equal(AstcError.StreamlinedContract, Pack.PackAstcBlockXuastcLdrInternal(t, out _, out chk));
            Assert.Equal(StreamlinedCheck.ValueOutOfRange, chk);

            // UnencodableBlockMode (after check 7, before check 8): 1x12 grid, range 2 (24 weight bits), range 20 endpoints.
            var badMode = new LogAstcBlock
            {
                GridWidth = 1,
                GridHeight = 12,
                DualPlane = false,
                WeightIseRange = 2, // 12 * 2 = 24 bits
                NumPartitions = 1,
                EndpointIseRange = 20, // 128 - 17 - 24 = 87 bits >= 16 bits for 2 endpoints -> derived range 20
            };
            badMode.ColorEndpointModes[0] = 0;
            Assert.Equal(AstcError.UnencodableBlockMode, Pack.PackAstcBlockXuastcLdrInternal(badMode, out _, out chk));
            Assert.Equal(StreamlinedCheck.None, chk);

            // Check 8: PartitionId
            t = valid.Clone();
            t.PartitionId = 1024;
            Assert.Equal(AstcError.StreamlinedContract, Pack.PackAstcBlockXuastcLdrInternal(t, out _, out chk));
            Assert.Equal(StreamlinedCheck.PartitionId, chk);

            // Partial PackFlags stats & non-zero header bytes
            var stEarly = new PackStats();
            Assert.Equal(
                AstcError.None,
                Pack.PackAstcBlockQuiet(valid, out AstcBlock earlyBlk, PackFlags.VALIDATE_EARLY_OUT_AT_ENDPOINT_ISE_CHECKS, ref stEarly));
            Assert.Equal((29u, 0u, 0u), (stEarly.HeaderBits, stEarly.EndpointBits, stEarly.WeightBits));
            Assert.NotEqual(default(AstcBlock), earlyBlk);

            var stSkip = new PackStats();
            Assert.Equal(
                AstcError.None,
                Pack.PackAstcBlockQuiet(valid, out AstcBlock skipBlk, PackFlags.VALIDATE_SKIP_FINAL_ENDPOINT_WEIGHT_PACKING, ref stSkip));
            Assert.Equal(29u, stSkip.HeaderBits);
            Assert.True(stSkip.EndpointBits > 0u);
            Assert.Equal(48u, stSkip.WeightBits);
            Assert.Equal(earlyBlk, skipBlk);

            // Span UnpackBlock caller error on short span
            CheckCallerError(
                () => Unpack.UnpackBlock(new byte[15], new LogAstcBlock(), 4u, 4u, true),
                Unpack.UnpackBlockQuiet(new byte[15], new LogAstcBlock(), 4u, 4u, true));
        }
    }
}
