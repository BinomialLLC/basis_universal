// XuastcEndpoints.cs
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

// C++: astc_ldr_t in transcoder/basisu_transcoder.cpp (compute_base_ofs_requantize_tabs,
//      blue_contract_enc/dec, quant_preserve2, requantize_ise_endpoints,
//      pack_base_offset, convert_endpoints_across_cems, decode_endpoints)
// Rust: rust/xuastc-dec/src/xuastc/endpoints.rs

using System;
using System.Runtime.CompilerServices;
using BasisUniversal.AstcHelpers;
using BasisUniversal.Bc7f;

[assembly: InternalsVisibleTo("BasisUniversal.Tests")]

namespace BasisUniversal.Bc7fAstc
{
    /// <summary>
    /// Endpoint helpers of the XUASTC LDR block decoders and <see cref="Bc7fAstcEncoder"/>:
    /// LDR endpoint decoding, blue contraction, bit transfer, requantization, and cross-CEM endpoint
    /// conversion (<see cref="ConvertEndpointsAcrossCems"/> / <see cref="ConvertEndpointsAcrossCemsFlags"/>).
    /// All core ASTC endpoint primitives delegate directly to <see cref="Endpoints"/>.
    /// C++: <c>astc_ldr_t</c> (<c>transcoder/basisu_transcoder.cpp</c>) | Rust: <c>xuastc::endpoints</c>
    /// </summary>
    public static class XuastcEndpoints
    {
        /// <summary>
        /// <c>IMAX_S</c> of the base+scale conversion (basisu_transcoder.cpp): the largest scale, 255/256 in 1/1024 units.
        /// </summary>
        private const int IMAX_S = (1024 * 255) / 256;

        // ---------------------------------------------------------------------
        // Direct delegations to BasisUniversal.AstcHelpers.Endpoints (zero duplication)

        /// <inheritdoc cref="Endpoints.IsCemLdr"/>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool IsCemLdr(uint mode) => Endpoints.IsCemLdr(mode);

        /// <inheritdoc cref="Endpoints.DoesCemHaveAlpha"/>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool DoesCemHaveAlpha(uint mode) => Endpoints.DoesCemHaveAlpha(mode);

        /// <inheritdoc cref="Endpoints.CemSupportsBc"/>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool CemSupportsBc(uint cem) => Endpoints.CemSupportsBc(cem);

        /// <inheritdoc cref="Endpoints.GetBaseCemWithoutAlpha"/>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint GetBaseCemWithoutAlpha(uint cem) => Endpoints.GetBaseCemWithoutAlpha(cem);

        /// <inheritdoc cref="Endpoints.UsedBlueContraction"/>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool? UsedBlueContraction(uint cemIndex, ReadOnlySpan<byte> endpointVals, uint endpointIseIndex) =>
            Endpoints.UsedBlueContraction(cemIndex, endpointVals, endpointIseIndex);

        /// <inheritdoc cref="Endpoints.BitTransferSignedDec"/>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void BitTransferSignedDec(ref int a, ref int b) => Endpoints.BitTransferSignedDec(ref a, ref b);

        /// <inheritdoc cref="Endpoints.BitTransferSignedEnc"/>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void BitTransferSignedEnc(ref int a, ref int b) => Endpoints.BitTransferSignedEnc(ref a, ref b);

        /// <inheritdoc cref="Endpoints.DecodeEndpointQuiet"/>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static AstcError DecodeEndpointQuiet(uint cemIndex, Span<int> endpoints8, ReadOnlySpan<byte> e) =>
            Endpoints.DecodeEndpointQuiet(cemIndex, endpoints8, e);

        /// <inheritdoc cref="Endpoints.ApplyDeltaToBiseEndpointVal"/>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int? ApplyDeltaToBiseEndpointVal(uint endpointIseRange, int iseVal, int delta) =>
            Endpoints.ApplyDeltaToBiseEndpointVal(endpointIseRange, iseVal, delta);

        // ---------------------------------------------------------------------
        // Internal helpers

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static byte ClampByte(int x)
        {
            if (x < 0)
                return 0;
            if (x > 255)
                return 255;
            return (byte)x;
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static void Swap(Span<byte> s, int i, int j)
        {
            byte tmp = s[i];
            s[i] = s[j];
            s[j] = tmp;
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static byte? ApplyDeltaU8(uint range, byte iseVal, int delta)
        {
            int? v = Endpoints.ApplyDeltaToBiseEndpointVal(range, iseVal, delta);
            if (!v.HasValue || v.Value < 0 || v.Value > 255)
                return null;
            return (byte)v.Value;
        }

        // ---------------------------------------------------------------------
        // Lazy precomputed tables (lock-free, zero-GC hot path)

        private static class QuantizeTablesPreserve2Holder
        {
            internal static readonly byte[][] Table = BuildQuantizeTablesPreserve2();

            private static byte[][] BuildQuantizeTablesPreserve2()
            {
                int count = (int)AstcConstants.BISE_192_LEVELS + 1;
                byte[][] table = new byte[count][];
                for (int i = 0; i < count; i++)
                    table[i] = new byte[256];

                unchecked
                {
                    for (uint range = AstcConstants.BISE_6_LEVELS; range <= AstcConstants.BISE_192_LEVELS; range++)
                    {
                        DequantTable? tab = AstcTables.G_DEQUANT_TABLES.GetEndpointTab(range);
                        if (tab is null)
                            continue;
                        byte[] row = table[(int)range];
                        ReadOnlySpan<byte> iseToVal = tab.IseToVal;
                        for (int desired = 0; desired < 256; desired++)
                        {
                            uint bestErr = uint.MaxValue;
                            byte best = 0;
                            int desiredTop = desired & 0xC0;
                            for (int ise = 0; ise < iseToVal.Length; ise++)
                            {
                                byte q = iseToVal[ise];
                                if ((q & 0xC0) != desiredTop)
                                    continue;
                                long d = (long)q - desired;
                                uint err = (uint)(d * d);
                                if (err < bestErr)
                                {
                                    bestErr = err;
                                    best = (byte)ise;
                                }
                            }
                            row[desired] = best;
                        }
                    }
                }

                return table;
            }
        }

        private static class BaseOfsNudgesHolder
        {
            internal static readonly byte[][][] Table = BuildBaseOfsNudges();

            private static byte[][][] BuildBaseOfsNudges()
            {
                int count = (int)AstcConstants.LAST_VALID_ENDPOINT_ISE_RANGE + 1;
                byte[][][] table = new byte[count][][];
                for (int r = 0; r < count; r++)
                    table[r] = new byte[][] { Array.Empty<byte>(), Array.Empty<byte>() };

                unchecked
                {
                    for (uint range = AstcConstants.FIRST_VALID_ENDPOINT_ISE_RANGE;
                         range <= AstcConstants.LAST_VALID_ENDPOINT_ISE_RANGE;
                         range++)
                    {
                        DequantTable? tab = AstcTables.G_DEQUANT_TABLES.GetEndpointTab(range);
                        if (tab is null)
                            continue;
                        ReadOnlySpan<byte> deq = tab.IseToVal;
                        int levels = deq.Length;
                        for (int posOrNeg = 0; posOrNeg < 2; posOrNeg++)
                        {
                            int delta = posOrNeg != 0 ? -1 : 1;
                            byte[] nudges = new byte[levels];
                            for (int curIse = 0; curIse < levels; curIse++)
                            {
                                int curA = deq[curIse];
                                int curB = 0;
                                Endpoints.BitTransferSignedDec(ref curA, ref curB);
                                int bestErr = int.MaxValue;
                                int best = curIse;
                                for (int trialIse = 0; trialIse < levels; trialIse++)
                                {
                                    int trialA = deq[trialIse];
                                    int trialB = 0;
                                    Endpoints.BitTransferSignedDec(ref trialA, ref trialB);
                                    if (curB != trialB || trialA == curA)
                                        continue;
                                    if ((delta < 0 && trialA > curA) || (delta > 0 && trialA < curA))
                                        continue;
                                    int e = trialA >= curA ? trialA - curA : curA - trialA;
                                    if (e < bestErr)
                                    {
                                        bestErr = e;
                                        best = trialIse;
                                    }
                                }
                                nudges[curIse] = (byte)best;
                            }
                            table[(int)range][posOrNeg] = nudges;
                        }
                    }
                }

                return table;
            }
        }

        /// <summary>
        /// <c>g_base_ofs_nudges[range][0 = +1, 1 = -1][ise]</c>: the ISE value whose bit-transferred delta is the
        /// nearest one in the wanted direction with the same transferred bit, or the value itself if there is none.
        /// C++: <c>compute_base_ofs_requantize_tabs</c> (basisu_transcoder.cpp) | Rust: <c>endpoints::base_ofs_nudges</c>
        /// </summary>
        internal static byte[][][] BaseOfsNudges => BaseOfsNudgesHolder.Table;

        /// <summary>
        /// <c>quant_preserve2(range, v)</c>: identity for 256 levels, else the nearest ISE symbol in
        /// <paramref name="range"/> (<see cref="AstcConstants.BISE_6_LEVELS"/>..=<see cref="AstcConstants.BISE_192_LEVELS"/>)
        /// preserving the top 2 MSBs of <paramref name="v"/>. Returns <c>null</c> for invalid ranges.
        /// C++: <c>astc_ldr_t::quant_preserve2</c> (basisu_transcoder.cpp) | Rust: <c>endpoints::quant_preserve2</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static byte? QuantPreserve2(uint range, byte v)
        {
            if (range == AstcConstants.BISE_256_LEVELS)
                return v;
            if (range < AstcConstants.BISE_6_LEVELS || range > AstcConstants.BISE_192_LEVELS)
                return null;
            return QuantizeTablesPreserve2Holder.Table[(int)range][v];
        }

        // ---------------------------------------------------------------------
        // Public endpoint operations

        /// <summary>
        /// Dequantizes a CEM's ISE endpoint values (in <paramref name="range"/>) and decodes them to the low and high
        /// colours. Returns <c>false</c> for a non-LDR CEM, an invalid range, a short span, or an out-of-range ISE value.
        /// C++: <c>astc_ldr_t::decode_endpoints</c> (basisu_transcoder.cpp) | Rust: <c>endpoints::decode_endpoints</c>
        /// </summary>
        public static bool DecodeEndpoints(
            uint cem,
            ReadOnlySpan<byte> endpoints,
            uint range,
            out ColorRgba lo,
            out ColorRgba hi)
        {
            lo = default;
            hi = default;

            if (!Endpoints.IsCemLdr(cem))
                return false;
            DequantTable? tab = AstcTables.G_DEQUANT_TABLES.GetEndpointTab(range);
            if (tab is null)
                return false;
            int n = (int)AstcConstants.GetNumCemValues(cem);
            if (endpoints.Length < n)
                return false;

            ReadOnlySpan<byte> iseToVal = tab.IseToVal;
            Span<byte> deq = stackalloc byte[(int)AstcConstants.MAX_CEM_ENDPOINT_VALS];
            for (int i = 0; i < n; i++)
            {
                byte e = endpoints[i];
                if (e >= iseToVal.Length)
                    return false;
                deq[i] = iseToVal[e];
            }

            Span<int> ep = stackalloc int[8];
            if (Endpoints.DecodeEndpointQuiet(cem, ep, deq.Slice(0, n)) != AstcError.None)
                return false;

            lo = new ColorRgba(ClampByte(ep[0]), ClampByte(ep[2]), ClampByte(ep[4]), ClampByte(ep[6]));
            hi = new ColorRgba(ClampByte(ep[1]), ClampByte(ep[3]), ClampByte(ep[5]), ClampByte(ep[7]));
            return true;
        }

        /// <summary>
        /// The bit-transferred sum <c>v1 + v3 + v5</c> of a base+offset endpoint set's three colour deltas.
        /// </summary>
        private static int? BaseOfsDeltaSum(ReadOnlySpan<byte> dst, ReadOnlySpan<byte> deq)
        {
            if (dst.Length < 6)
                return null;
            byte d0 = dst[0], d1 = dst[1], d2 = dst[2], d3 = dst[3], d4 = dst[4], d5 = dst[5];
            int len = deq.Length;
            if (d0 >= len || d1 >= len || d2 >= len || d3 >= len || d4 >= len || d5 >= len)
                return null;

            int v0 = deq[d0], v1 = deq[d1];
            Endpoints.BitTransferSignedDec(ref v1, ref v0);
            int v2 = deq[d2], v3 = deq[d3];
            Endpoints.BitTransferSignedDec(ref v3, ref v2);
            int v4 = deq[d4], v5 = deq[d5];
            Endpoints.BitTransferSignedDec(ref v5, ref v4);

            return unchecked(v1 + v3 + v5);
        }

        /// <summary>
        /// Requantizes a CEM's endpoints from <paramref name="srcRange"/> to <paramref name="dstRange"/>, preserving
        /// blue contraction and the base+offset MSBs where possible. Safe when <paramref name="src"/> and
        /// <paramref name="dst"/> overlap, and never partially writes <paramref name="dst"/> on failure.
        /// C++: <c>astc_ldr_t::requantize_ise_endpoints</c> (basisu_transcoder.cpp) | Rust: <c>endpoints::requantize_ise_endpoints</c>
        /// </summary>
        public static bool RequantizeIseEndpoints(
            uint cem,
            uint srcRange,
            ReadOnlySpan<byte> src,
            uint dstRange,
            Span<byte> dst)
        {
            if (!Endpoints.IsCemLdr(cem))
                return false;

            int n = (int)AstcConstants.GetNumCemValues(cem);
            if (src.Length < n || dst.Length < n)
                return false;

            Span<byte> srcCopy = stackalloc byte[(int)AstcConstants.MAX_CEM_ENDPOINT_VALS];
            src.Slice(0, n).CopyTo(srcCopy);

            if (srcRange == dstRange)
            {
                srcCopy.Slice(0, n).CopyTo(dst);
                return true;
            }

            Span<byte> deqSrc = stackalloc byte[(int)AstcConstants.MAX_CEM_ENDPOINT_VALS];
            if (srcRange == AstcConstants.BISE_256_LEVELS)
            {
                srcCopy.Slice(0, n).CopyTo(deqSrc);
            }
            else
            {
                DequantTable? stab = AstcTables.G_DEQUANT_TABLES.GetEndpointTab(srcRange);
                if (stab is null)
                    return false;
                ReadOnlySpan<byte> sIseToVal = stab.IseToVal;
                for (int i = 0; i < n; i++)
                {
                    byte s = srcCopy[i];
                    if (s >= sIseToVal.Length)
                        return false;
                    deqSrc[i] = sIseToVal[s];
                }
            }

            if (dstRange == AstcConstants.BISE_256_LEVELS)
            {
                deqSrc.Slice(0, n).CopyTo(dst);
                return true;
            }

            DequantTable? dtab = AstcTables.G_DEQUANT_TABLES.GetEndpointTab(dstRange);
            if (dtab is null)
                return false;
            ReadOnlySpan<byte> dstQuant = dtab.ValToIse;
            ReadOnlySpan<byte> dstDeq = dtab.IseToVal;

            Span<byte> work = stackalloc byte[(int)AstcConstants.MAX_CEM_ENDPOINT_VALS];

            if (cem == AstcConstants.CEM_LDR_RGB_BASE_PLUS_OFFSET || cem == AstcConstants.CEM_LDR_RGBA_BASE_PLUS_OFFSET)
            {
                for (int i = 0; i < n; i++)
                {
                    if ((i & 1) != 0)
                    {
                        byte? qp = QuantPreserve2(dstRange, deqSrc[i]);
                        if (!qp.HasValue)
                            return false;
                        work[i] = qp.Value;
                    }
                    else
                    {
                        work[i] = dstQuant[deqSrc[i]];
                    }
                }

                bool? srcUsedBcOpt = Endpoints.UsedBlueContraction(cem, srcCopy.Slice(0, n), srcRange);
                if (!srcUsedBcOpt.HasValue)
                    return false;
                bool srcUsedBc = srcUsedBcOpt.Value;

                int? sumOpt = BaseOfsDeltaSum(work, dstDeq);
                if (!sumOpt.HasValue)
                    return false;
                bool quantUsedBc = sumOpt.Value < 0;

                if (srcUsedBc != quantUsedBc)
                {
                    int neg = quantUsedBc ? 0 : 1; // nudge_delta = quantUsedBc ? +1 : -1
                    byte[] nudges = BaseOfsNudgesHolder.Table[(int)dstRange][neg];
                    // b first; C++ MAX_TRIES = 5
                    for (int rover = 2; rover < 2 + 5; rover++)
                    {
                        for (int j = 0; j < 3; j++)
                        {
                            int idx = 1 + ((rover + j) % 3) * 2;
                            byte cur = work[idx];
                            if (cur >= nudges.Length)
                                return false;
                            byte nw = nudges[cur];
                            if (nw != cur)
                            {
                                work[idx] = nw;
                                break;
                            }
                        }
                        sumOpt = BaseOfsDeltaSum(work, dstDeq);
                        if (!sumOpt.HasValue)
                            return false;
                        quantUsedBc = sumOpt.Value < 0;
                        if (srcUsedBc == quantUsedBc)
                            break;
                    }
                    // C++: failing to restore blue contraction after MAX_TRIES is accepted (harmless, basisu_transcoder.cpp).
                }
            }
            else if (cem == AstcConstants.CEM_LDR_RGB_DIRECT || cem == AstcConstants.CEM_LDR_RGBA_DIRECT)
            {
                uint origS0 = (uint)deqSrc[0] + (uint)deqSrc[2] + (uint)deqSrc[4];
                uint origS1 = (uint)deqSrc[1] + (uint)deqSrc[3] + (uint)deqSrc[5];
                bool origUsedBc = origS1 < origS0;

                for (int i = 0; i < n; i++)
                    work[i] = dstQuant[deqSrc[i]];

                uint dqS0 = 0u;
                uint dqS1 = 0u;
                for (int k = 0; k < 3; k++)
                {
                    byte w0 = work[2 * k];
                    byte w1 = work[1 + 2 * k];
                    if (w0 >= dstDeq.Length || w1 >= dstDeq.Length)
                        return false;
                    dqS0 += dstDeq[w0];
                    dqS1 += dstDeq[w1];
                }

                bool quantUsedBc = dqS1 < dqS0;
                if (origUsedBc != quantUsedBc)
                {
                    if (dqS0 == dqS1)
                    {
                        // force blue contraction by nudging one component (C++ basisu_transcoder.cpp)
                        int start = dqS1 != 0u ? 1 : 0;
                        int delta = dqS1 != 0u ? -1 : 1;
                        for (int i = 0; i < 3; i++)
                        {
                            int k = start + i * 2;
                            byte cur = work[k];
                            byte? nw = ApplyDeltaU8(dstRange, cur, delta);
                            if (!nw.HasValue)
                                return false;
                            if (nw.Value != cur)
                            {
                                work[k] = nw.Value;
                                break;
                            }
                        }
                    }
                    else
                    {
                        Swap(work, 0, 1);
                        Swap(work, 2, 3);
                        Swap(work, 4, 5);
                        if (cem == AstcConstants.CEM_LDR_RGBA_DIRECT)
                            Swap(work, 6, 7);
                    }
                }
            }
            else
            {
                for (int i = 0; i < n; i++)
                    work[i] = dstQuant[deqSrc[i]];
            }

            work.Slice(0, n).CopyTo(dst);
            return true;
        }

        /// <summary>
        /// <c>r, g = clamp(2 * c - encodedB, 0, 255)</c>, <c>b</c> and <c>a</c> unchanged; sets
        /// <paramref name="didClamp"/> if a clamp happened (never clears it).
        /// C++: <c>astc_ldr_t::blue_contract_enc</c> (basisu_transcoder.cpp) | Rust: <c>endpoints::blue_contract_enc</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static ColorRgba BlueContractEnc(ColorRgba orig, ref bool didClamp, int encodedB)
        {
            unchecked
            {
                int tr = orig.R * 2 - encodedB;
                int tg = orig.G * 2 - encodedB;
                if (tr < 0 || tr > 255 || tg < 0 || tg > 255)
                    didClamp = true;
                return new ColorRgba(ClampByte(tr), ClampByte(tg), orig.B, orig.A);
            }
        }

        /// <summary>
        /// Packs <paramref name="l"/>, <paramref name="h"/> as base+offset (CEM 9 or 13) in 8 bits (always reaching
        /// the wanted blue contraction state), then requantizes to <paramref name="dstRange"/>.
        /// C++: <c>astc_ldr_t::pack_base_offset</c> (basisu_transcoder.cpp) | Rust: <c>endpoints::pack_base_offset</c>
        /// </summary>
        private static bool PackBaseOffset(
            uint cem,
            uint dstRange,
            Span<byte> dst,
            ColorRgba l,
            ColorRgba h,
            bool useBc,
            bool autoDisableBcIfClamped,
            ref bool blueContractionClampedFlag,
            ref bool baseOfsClampedFlag)
        {
            blueContractionClampedFlag = false;
            baseOfsClampedFlag = false;
            if (cem != AstcConstants.CEM_LDR_RGB_BASE_PLUS_OFFSET && cem != AstcConstants.CEM_LDR_RGBA_BASE_PLUS_OFFSET)
                return false;

            ColorRgba packL = l;
            ColorRgba packH = h;
            if (useBc)
            {
                ColorRgba encL = BlueContractEnc(packL, ref blueContractionClampedFlag, packL.B);
                ColorRgba encH = BlueContractEnc(packH, ref blueContractionClampedFlag, packH.B);
                if (blueContractionClampedFlag && autoDisableBcIfClamped)
                {
                    useBc = false;
                }
                else
                {
                    packH = encL;
                    packL = encH;
                }
            }

            int dr = 0, dg = 0, db = 0, da = 0;
            int lowClamp = -32;
            unchecked
            {
                for (int pass = 0; pass < 4; pass++)
                {
                    baseOfsClampedFlag = false;

                    int origR = packH.R - packL.R;
                    dr = Endpoints.Clamp(origR, lowClamp, 31);
                    if (dr != origR) baseOfsClampedFlag = true;

                    int origG = packH.G - packL.G;
                    dg = Endpoints.Clamp(origG, lowClamp, 31);
                    if (dg != origG) baseOfsClampedFlag = true;

                    int origB = packH.B - packL.B;
                    db = Endpoints.Clamp(origB, lowClamp, 31);
                    if (db != origB) baseOfsClampedFlag = true;

                    int origA = packH.A - packL.A;
                    da = Endpoints.Clamp(origA, lowClamp, 31);
                    if (da != origA) baseOfsClampedFlag = true;

                    int s = dr + dg + db;
                    if ((s < 0) == useBc)
                        break;

                    if (s == 0)
                    {
                        // force the sum negative (basisu_transcoder.cpp)
                        if (db > -32)
                            db -= 1;
                        else if (dr > -32)
                            dr -= 1;
                        else if (dg > -32)
                            dg -= 1;
                        break;
                    }

                    if (pass == 3)
                        break; // theoretically unreachable (C++ Debug assert)
                    if (pass == 1)
                        lowClamp = -31;

                    ColorRgba tmp = packL;
                    packL = packH;
                    packH = tmp;
                }

                Span<byte> e8 = stackalloc byte[(int)AstcConstants.MAX_CEM_ENDPOINT_VALS];
                int v1 = dr, v0 = packL.R;
                Endpoints.BitTransferSignedEnc(ref v1, ref v0);
                int v3 = dg, v2 = packL.G;
                Endpoints.BitTransferSignedEnc(ref v3, ref v2);
                int v5 = db, v4 = packL.B;
                Endpoints.BitTransferSignedEnc(ref v5, ref v4);

                e8[0] = (byte)v0;
                e8[1] = (byte)v1;
                e8[2] = (byte)v2;
                e8[3] = (byte)v3;
                e8[4] = (byte)v4;
                e8[5] = (byte)v5;

                if (Endpoints.DoesCemHaveAlpha(cem))
                {
                    int v7 = da, v6 = packL.A;
                    Endpoints.BitTransferSignedEnc(ref v7, ref v6);
                    e8[6] = (byte)v6;
                    e8[7] = (byte)v7;
                }

                return RequantizeIseEndpoints(cem, AstcConstants.BISE_256_LEVELS, e8, dstRange, dst);
            }
        }

        /// <summary>
        /// Converts a predictor block's endpoints (<paramref name="prevCem"/>, <paramref name="prevRange"/>) to
        /// <paramref name="dstCem"/> in <paramref name="dstRange"/>. Safe when <paramref name="prev"/> and
        /// <paramref name="dst"/> overlap.
        /// C++: <c>astc_ldr_t::convert_endpoints_across_cems</c> (basisu_transcoder.cpp) | Rust: <c>endpoints::convert_endpoints_across_cems</c>
        /// </summary>
        public static bool ConvertEndpointsAcrossCems(
            uint prevCem,
            uint prevRange,
            ReadOnlySpan<byte> prev,
            uint dstCem,
            uint dstRange,
            Span<byte> dst,
            bool alwaysRepack,
            bool useBc,
            bool autoDisableBcIfClamped)
        {
            bool bcClamped = false;
            bool baseOfsClamped = false;
            return ConvertEndpointsAcrossCemsFlags(
                prevCem,
                prevRange,
                prev,
                dstCem,
                dstRange,
                dst,
                alwaysRepack,
                useBc,
                autoDisableBcIfClamped,
                ref bcClamped,
                ref baseOfsClamped);
        }

        /// <summary>
        /// <see cref="ConvertEndpointsAcrossCems"/> returning the C++'s two clamping output flags (both reset first).
        /// Safe when <paramref name="prev"/> and <paramref name="dst"/> overlap, and never partially writes
        /// <paramref name="dst"/> on failure.
        /// C++: <c>astc_ldr_t::convert_endpoints_across_cems</c> (basisu_transcoder.cpp) | Rust: <c>endpoints::convert_endpoints_across_cems_flags</c>
        /// </summary>
        public static bool ConvertEndpointsAcrossCemsFlags(
            uint prevCem,
            uint prevRange,
            ReadOnlySpan<byte> prev,
            uint dstCem,
            uint dstRange,
            Span<byte> dst,
            bool alwaysRepack,
            bool useBc,
            bool autoDisableBcIfClamped,
            ref bool blueContractionClampedFlag,
            ref bool baseOfsClampedFlag)
        {
            blueContractionClampedFlag = false;
            baseOfsClampedFlag = false;

            int nDst = (int)AstcConstants.GetNumCemValues(dstCem);
            DequantTable? dtab = AstcTables.G_DEQUANT_TABLES.GetEndpointTab(dstRange);
            if (dtab is null)
                return false;
            ReadOnlySpan<byte> dstQuant = dtab.ValToIse;
            ReadOnlySpan<byte> dstDeq = dtab.IseToVal;

            // Snapshot src upfront so overlapping prev/dst spans are always safe.
            Span<byte> prevBuf = stackalloc byte[(int)AstcConstants.MAX_CEM_ENDPOINT_VALS];
            int prevCopyLen = prev.Length < prevBuf.Length ? prev.Length : prevBuf.Length;
            prev.Slice(0, prevCopyLen).CopyTo(prevBuf);
            ReadOnlySpan<byte> prevSafe = prevBuf.Slice(0, prevCopyLen);

            if (prevCem == dstCem && !alwaysRepack)
                return RequantizeIseEndpoints(prevCem, prevRange, prevSafe, dstRange, dst);

            if (!alwaysRepack)
            {
                if (!Endpoints.IsCemLdr(prevCem) || !Endpoints.IsCemLdr(dstCem))
                    return false;

                uint prevBase = Endpoints.GetBaseCemWithoutAlpha(prevCem);
                uint dstBase = Endpoints.GetBaseCemWithoutAlpha(dstCem);
                if (prevBase == dstBase && !Endpoints.DoesCemHaveAlpha(dstCem))
                {
                    // alpha stripped
                    return RequantizeIseEndpoints(prevBase, prevRange, prevSafe, dstRange, dst);
                }

                if (prevBase == dstBase && Endpoints.DoesCemHaveAlpha(dstCem))
                {
                    // alpha added: requantize, then both alphas 255
                    if (dstQuant.Length < 256)
                        return false;

                    byte a255 = dstQuant[255];
                    byte a128 = dstQuant[128];
                    int alphaIdx;
                    byte va;
                    byte vb;
                    switch (dstCem)
                    {
                        case AstcConstants.CEM_LDR_LUM_ALPHA_DIRECT:
                            alphaIdx = 2;
                            va = a255;
                            vb = a255;
                            break;
                        case AstcConstants.CEM_LDR_RGBA_DIRECT:
                            alphaIdx = 6;
                            va = a255;
                            vb = a255;
                            break;
                        case AstcConstants.CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A:
                            alphaIdx = 4;
                            va = a255;
                            vb = a255;
                            break;
                        case AstcConstants.CEM_LDR_RGBA_BASE_PLUS_OFFSET:
                            alphaIdx = 6;
                            va = a255;
                            vb = a128;
                            break;
                        default:
                            return RequantizeIseEndpoints(prevBase, prevRange, prevSafe, dstRange, dst);
                    }

                    if (dst.Length < alphaIdx + 2)
                        return false;

                    Span<byte> work = stackalloc byte[(int)AstcConstants.MAX_CEM_ENDPOINT_VALS];
                    if (!RequantizeIseEndpoints(prevBase, prevRange, prevSafe, dstRange, work))
                        return false;

                    work[alphaIdx] = va;
                    work[alphaIdx + 1] = vb;
                    work.Slice(0, alphaIdx + 2).CopyTo(dst);
                    return true;
                }
            }

            // Different CEM classes: fully decode, then pack to the destination CEM.
            if (!DecodeEndpoints(prevCem, prevSafe, prevRange, out ColorRgba pl, out ColorRgba ph))
                return false;

            Span<byte> e8 = stackalloc byte[(int)AstcConstants.MAX_CEM_ENDPOINT_VALS];

            unchecked
            {
                switch (dstCem)
                {
                    case AstcConstants.CEM_LDR_LUM_DIRECT:
                    case AstcConstants.CEM_LDR_LUM_ALPHA_DIRECT:
                    {
                        uint s3l = (uint)pl.R + (uint)pl.G + (uint)pl.B;
                        uint s3h = (uint)ph.R + (uint)ph.G + (uint)ph.B;
                        e8[0] = (byte)((s3l + 1u) / 3u);
                        e8[1] = (byte)((s3h + 1u) / 3u);
                        if (dstCem == AstcConstants.CEM_LDR_LUM_ALPHA_DIRECT)
                        {
                            e8[2] = pl.A;
                            e8[3] = ph.A;
                        }
                        if (prevCem != AstcConstants.CEM_LDR_LUM_DIRECT
                            && prevCem != AstcConstants.CEM_LDR_LUM_ALPHA_DIRECT
                            && e8[0] > e8[1])
                        {
                            Swap(e8, 0, 1);
                            Swap(e8, 2, 3);
                        }
                        return RequantizeIseEndpoints(dstCem, AstcConstants.BISE_256_LEVELS, e8, dstRange, dst);
                    }

                    case AstcConstants.CEM_LDR_RGB_DIRECT:
                    case AstcConstants.CEM_LDR_RGBA_DIRECT:
                    {
                        e8[0] = pl.R;
                        e8[1] = ph.R;
                        e8[2] = pl.G;
                        e8[3] = ph.G;
                        e8[4] = pl.B;
                        e8[5] = ph.B;
                        if (dstCem == AstcConstants.CEM_LDR_RGBA_DIRECT)
                        {
                            e8[6] = pl.A;
                            e8[7] = ph.A;
                        }

                        if (useBc)
                        {
                            byte lbIse = dstQuant[pl.B];
                            byte hbIse = dstQuant[ph.B];
                            if (lbIse >= dstDeq.Length || hbIse >= dstDeq.Length)
                                return false;
                            int qlb = dstDeq[lbIse];
                            int qhb = dstDeq[hbIse];
                            ColorRgba encL = BlueContractEnc(pl, ref blueContractionClampedFlag, qlb);
                            ColorRgba encH = BlueContractEnc(ph, ref blueContractionClampedFlag, qhb);
                            if (autoDisableBcIfClamped && blueContractionClampedFlag)
                            {
                                useBc = false;
                            }
                            else
                            {
                                e8[0] = encH.R;
                                e8[1] = encL.R;
                                e8[2] = encH.G;
                                e8[3] = encL.G;
                                e8[4] = encH.B;
                                e8[5] = encL.B;
                                if (dstCem == AstcConstants.CEM_LDR_RGBA_DIRECT)
                                {
                                    e8[6] = ph.A;
                                    e8[7] = pl.A;
                                }
                            }
                        }

                        uint s0 = (uint)e8[0] + (uint)e8[2] + (uint)e8[4];
                        uint s1 = (uint)e8[1] + (uint)e8[3] + (uint)e8[5];
                        if ((s1 < s0) != useBc)
                        {
                            if (s0 == s1)
                            {
                                int start = s1 != 0u ? 1 : 0;
                                int delta = s1 != 0u ? -1 : 1;
                                for (int i = 0; i < 3; i++)
                                {
                                    int k = start + i * 2;
                                    byte cur = e8[k];
                                    byte? nw = ApplyDeltaU8(AstcConstants.BISE_256_LEVELS, cur, delta);
                                    if (!nw.HasValue)
                                        return false;
                                    if (nw.Value != cur)
                                    {
                                        e8[k] = nw.Value;
                                        break;
                                    }
                                }
                            }
                            else
                            {
                                for (int i = 0; i < nDst; i += 2)
                                    Swap(e8, i, i + 1);
                            }
                        }

                        return RequantizeIseEndpoints(dstCem, AstcConstants.BISE_256_LEVELS, e8, dstRange, dst);
                    }

                    case AstcConstants.CEM_LDR_RGB_BASE_SCALE:
                    case AstcConstants.CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A:
                    {
                        ColorRgba lc = pl;
                        ColorRgba hc = ph;
                        bool prevIsBs = prevCem == AstcConstants.CEM_LDR_RGB_BASE_SCALE
                            || prevCem == AstcConstants.CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A;
                        uint s3l = (uint)lc.R + (uint)lc.G + (uint)lc.B;
                        uint s3h = (uint)hc.R + (uint)hc.G + (uint)hc.B;
                        if (!prevIsBs && s3l > s3h)
                        {
                            ColorRgba tmp = lc;
                            lc = hc;
                            hc = tmp;
                        }

                        e8[0] = hc.R;
                        e8[1] = hc.G;
                        e8[2] = hc.B;
                        int id = lc.R * hc.R + lc.G * hc.G + lc.B * hc.B;
                        int inrm = hc.R * hc.R + hc.G * hc.G + hc.B * hc.B;
                        int iscale = IMAX_S;
                        if (inrm > 0)
                            iscale = (id * 1024) / inrm;
                        iscale = Endpoints.Clamp(iscale, 0, IMAX_S);
                        iscale = Endpoints.Clamp((iscale + 2) >> 2, 0, 255);
                        e8[3] = (byte)iscale;

                        if (dstCem == AstcConstants.CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A)
                        {
                            e8[4] = lc.A;
                            e8[5] = hc.A;
                            if (!prevIsBs && e8[4] > e8[5])
                                Swap(e8, 4, 5);
                        }

                        return RequantizeIseEndpoints(dstCem, AstcConstants.BISE_256_LEVELS, e8, dstRange, dst);
                    }

                    case AstcConstants.CEM_LDR_RGB_BASE_PLUS_OFFSET:
                    case AstcConstants.CEM_LDR_RGBA_BASE_PLUS_OFFSET:
                        return PackBaseOffset(
                            dstCem,
                            dstRange,
                            dst,
                            pl,
                            ph,
                            useBc,
                            autoDisableBcIfClamped,
                            ref blueContractionClampedFlag,
                            ref baseOfsClampedFlag);

                    default:
                        return false;
                }
            }
        }
    }
}
