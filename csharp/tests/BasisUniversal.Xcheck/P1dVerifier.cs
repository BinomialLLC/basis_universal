// P1dVerifier.cs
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

using System;
using System.Buffers.Binary;
using BasisUniversal.AstcHelpers;

namespace BasisUniversal.Xcheck
{
    internal static class P1dVerifier
    {
        public static ReplayResult Replay(XchkRecordKind kind, in XchkRecord rec, ByteBuilder outBuf)
        {
            outBuf.Reset();
            switch (kind)
            {
                case XchkRecordKind.Cem:
                    ReplayCem(rec.Input, outBuf);
                    return new ReplayResult { Verdict = XchkReader.VerdictOk, Id = 0, CheckId = true, OutputLength = outBuf.Length };
                case XchkRecordKind.CemHelpers:
                    ReplayCemHelpers(rec.Input, outBuf);
                    return new ReplayResult { Verdict = XchkReader.VerdictOk, Id = 0, CheckId = true, OutputLength = outBuf.Length };
                case XchkRecordKind.Weights:
                    ReplayWeights(rec.Input, outBuf);
                    return new ReplayResult { Verdict = XchkReader.VerdictOk, Id = 0, CheckId = true, OutputLength = outBuf.Length };
                case XchkRecordKind.Floats:
                    ReplayFloats(rec.Input, outBuf);
                    return new ReplayResult { Verdict = XchkReader.VerdictOk, Id = 0, CheckId = true, OutputLength = outBuf.Length };
                case XchkRecordKind.DecodePhys:
                    ReplayDecodePhys(rec.Input, outBuf);
                    return new ReplayResult { Verdict = XchkReader.VerdictOk, Id = 0, CheckId = true, OutputLength = outBuf.Length };
                case XchkRecordKind.DecodeLogical:
                case XchkRecordKind.P1dOverrun:
                    ReplayDecodeLogical(rec.Input, outBuf);
                    return new ReplayResult { Verdict = XchkReader.VerdictOk, Id = 0, CheckId = true, OutputLength = outBuf.Length };
                case XchkRecordKind.ConfigsDecode:
                    return ReplayConfigsDecode(rec.Input, rec.Output, outBuf);
                default:
                    throw new XchkFormatException($"Unsupported P1d record kind: {kind}");
            }
        }

        private static void DecodeAllModes(ByteBuilder outBuf, LogAstcBlock l, uint bw, uint bh, bool crc)
        {
            int n = (int)(bw * bh);
            Span<byte> rgba = stackalloc byte[12 * 12 * 4];
            Span<ushort> half = stackalloc ushort[12 * 12 * 4];
            Span<uint> rgb9e5 = stackalloc uint[12 * 12];
            Span<byte> raw = stackalloc byte[12 * 12 * 8];

            for (uint mode = 0u; mode < 4u; mode++)
            {
                AstcError err;
                int byteCount;
                if (mode == AstcConstants.DECODE_MODE_SRGB8 || mode == AstcConstants.DECODE_MODE_LDR8)
                {
                    byteCount = n * 4;
                    Span<byte> dst = rgba.Slice(0, byteCount);
                    dst.Clear();
                    err = Decode.DecodeBlockQuiet(l, dst, bw, bh, (DecodeMode)mode);
                    outBuf.WriteBool(err == AstcError.None);
                    outBuf.WriteU8((byte)err);
                    if (crc)
                        outBuf.WriteU32(ByteBuilder.Crc32(dst));
                    else
                        outBuf.WriteBytes(dst);
                }
                else if (mode == AstcConstants.DECODE_MODE_HDR16)
                {
                    int hCount = n * 4;
                    byteCount = hCount * 2;
                    Span<ushort> dst = half.Slice(0, hCount);
                    dst.Clear();
                    err = Decode.DecodeBlockQuiet(l, dst, bw, bh, DecodeMode.DECODE_MODE_HDR16);
                    outBuf.WriteBool(err == AstcError.None);
                    outBuf.WriteU8((byte)err);
                    Span<byte> bytes = raw.Slice(0, byteCount);
                    for (int i = 0; i < hCount; i++)
                        BinaryPrimitives.WriteUInt16LittleEndian(bytes.Slice(i * 2, 2), dst[i]);
                    if (crc)
                        outBuf.WriteU32(ByteBuilder.Crc32(bytes));
                    else
                        outBuf.WriteBytes(bytes);
                }
                else
                {
                    byteCount = n * 4;
                    Span<uint> dst = rgb9e5.Slice(0, n);
                    dst.Clear();
                    err = Decode.DecodeBlockQuiet(l, dst, bw, bh, DecodeMode.DECODE_MODE_RGB9E5);
                    outBuf.WriteBool(err == AstcError.None);
                    outBuf.WriteU8((byte)err);
                    Span<byte> bytes = raw.Slice(0, byteCount);
                    for (int i = 0; i < n; i++)
                        BinaryPrimitives.WriteUInt32LittleEndian(bytes.Slice(i * 4, 4), dst[i]);
                    if (crc)
                        outBuf.WriteU32(ByteBuilder.Crc32(bytes));
                    else
                        outBuf.WriteBytes(bytes);
                }
            }
        }

        private static void ReplayCem(ReadOnlySpan<byte> input, ByteBuilder outBuf)
        {
            uint cem = input[0];
            uint r = input[1];
            int n = input[2];
            ReadOnlySpan<byte> sym = input.Slice(3, n);

            ReadOnlySpan<byte> tab = AstcTables.G_DEQUANT_TABLES.GetEndpointTab(r)!.IseToVal;
            Span<byte> deq = stackalloc byte[8];
            for (int j = 0; j < n; j++)
                deq[j] = tab[sym[j]];

            Span<int> ep = stackalloc int[8];
            Endpoints.DecodeEndpointQuiet(cem, ep, deq.Slice(0, n));
            for (int i = 0; i < 8; i++)
                outBuf.WriteU16(unchecked((ushort)ep[i]));

            if (Endpoints.IsCemLdr(cem))
                outBuf.WriteBool(Endpoints.UsedBlueContraction(cem, sym, r) == true);
            else
                outBuf.WriteU8(2);
        }

        private static void ReplayCemHelpers(ReadOnlySpan<byte> input, ByteBuilder outBuf)
        {
            byte sub = input[0];
            switch (sub)
            {
                case 0:
                {
                    uint r = input[1];
                    int v = input[2];
                    int d = BinaryPrimitives.ReadInt32LittleEndian(input.Slice(3, 4));
                    outBuf.WriteI32(Endpoints.ApplyDeltaToBiseEndpointVal(r, v, d) ?? int.MinValue);
                    return;
                }
                case 1:
                case 2:
                {
                    int x = input[1];
                    int y = input[2];
                    if (sub == 1)
                        Endpoints.BitTransferSignedDec(ref x, ref y);
                    else
                        Endpoints.BitTransferSigned(ref x, ref y);
                    outBuf.WriteI32(x);
                    outBuf.WriteI32(y);
                    return;
                }
                case 3:
                {
                    int x = BinaryPrimitives.ReadInt32LittleEndian(input.Slice(1, 4));
                    int y = input[5];
                    Endpoints.BitTransferSignedEnc(ref x, ref y);
                    outBuf.WriteI32(x);
                    outBuf.WriteI32(y);
                    return;
                }
                case 4:
                {
                    int n = input[1];
                    int v = BinaryPrimitives.ReadInt32LittleEndian(input.Slice(2, 4));
                    outBuf.WriteI32(Endpoints.SignExtendQuiet(v, n) ?? 0);
                    return;
                }
                case 5:
                {
                    uint m = input[1];
                    outBuf.WriteBool(Endpoints.IsCemLdr(m));
                    outBuf.WriteBool(Endpoints.IsCemHdr(m));
                    outBuf.WriteBool(Endpoints.DoesCemHaveAlpha(m));
                    outBuf.WriteBool(Endpoints.CemIsLdrDirect(m));
                    outBuf.WriteBool(Endpoints.CemIsLdrBaseScale(m));
                    outBuf.WriteBool(Endpoints.CemIsLdrBasePlusOfs(m));
                    outBuf.WriteBool(Endpoints.CemSupportsBc(m));
                    outBuf.WriteU8(Endpoints.IsCemLdr(m) ? (byte)Endpoints.GetBaseCemWithoutAlpha(m) : (byte)255);
                    return;
                }
                case 6:
                {
                    uint cem = input[1];
                    uint r = input[2];
                    ReadOnlySpan<byte> sym = input.Slice(3, 6);
                    bool? p = (cem == 8u || cem == 12u)
                        ? Endpoints.Cem8Or12UsedBlueContraction(cem, sym, r)
                        : Endpoints.Cem9Or13UsedBlueContraction(cem, sym, r);
                    outBuf.WriteBool(p == true);
                    outBuf.WriteBool(Endpoints.UsedBlueContraction(cem, sym, r) == true);
                    return;
                }
                case 7:
                {
                    var l = new LogAstcBlock { NumPartitions = input[1] };
                    input.Slice(2, 4).CopyTo(l.ColorEndpointModes);
                    outBuf.WriteBool(Endpoints.BlockHasAnyHdrCems(l));
                    outBuf.WriteBool(Endpoints.BlockHasAnyLdrCems(l));
                    return;
                }
                case 8:
                {
                    int v0 = BinaryPrimitives.ReadInt32LittleEndian(input.Slice(1, 4));
                    int v1 = BinaryPrimitives.ReadInt32LittleEndian(input.Slice(5, 4));
                    int v2 = BinaryPrimitives.ReadInt32LittleEndian(input.Slice(9, 4));
                    int v3 = BinaryPrimitives.ReadInt32LittleEndian(input.Slice(13, 4));
                    (int dr, int dg, int db, int da) = Endpoints.BlueContract(v0, v1, v2, v3);
                    int r3 = v0;
                    int g3 = v1;
                    Endpoints.BlueContractRg(ref r3, ref g3, v2);
                    outBuf.WriteI32(dr);
                    outBuf.WriteI32(dg);
                    outBuf.WriteI32(db);
                    outBuf.WriteI32(da);
                    outBuf.WriteI32(r3);
                    outBuf.WriteI32(g3);
                    return;
                }
                default:
                    throw new XchkFormatException($"Unknown cemhelpers sub-kind {sub}.");
            }
        }

        private static void ReplayWeights(ReadOnlySpan<byte> input, ByteBuilder outBuf)
        {
            int bs = input[0];
            uint gw = input[1];
            uint gh = input[2];
            byte k = input[3];
            uint bw = AstcTables.G_ASTC_BLOCK_SIZES[bs].Width;
            uint bh = AstcTables.G_ASTC_BLOCK_SIZES[bs].Height;
            int ng = (int)(gw * gh);
            int n = (int)(bw * bh);

            ReadOnlySpan<byte> src0 = input.Slice(4, ng);
            ReadOnlySpan<byte> src1 = input.Slice(4 + ng, ng);

            if (k == 0)
            {
                Span<WeightedSample> taps = stackalloc WeightedSample[144];
                Weights.ComputeUpsampleWeightsQuiet((int)bw, (int)bh, (int)gw, (int)gh, taps);
                for (int i = 0; i < n; i++)
                {
                    WeightedSample t = taps[i];
                    outBuf.WriteU8(t.SrcX);
                    outBuf.WriteU8(t.SrcY);
                    outBuf.WriteU8(t.W00);
                    outBuf.WriteU8(t.W01);
                    outBuf.WriteU8(t.W10);
                    outBuf.WriteU8(t.W11);
                }
            }

            Span<byte> up = stackalloc byte[144];
            Weights.UpsampleWeightGridQuiet(bw, bh, gw, gh, src0, up);
            outBuf.WriteBytes(up.Slice(0, n));

            bool differs = gw != bw || gh != bh;
            outBuf.WriteBool(differs);
            if (differs)
            {
                Span<byte> x0 = stackalloc byte[144];
                Span<byte> x1 = stackalloc byte[144];
                Weights.UpsampleWeightGridXuastcLdrQuiet(bw, bh, gw, gh, src0, x0, src1, x1);
                outBuf.WriteBytes(x0.Slice(0, n));
                outBuf.WriteBytes(x1.Slice(0, n));
            }
        }

        private static void ReplayFloats(ReadOnlySpan<byte> input, ByteBuilder outBuf)
        {
            byte sub = input[0];
            switch (sub)
            {
                case 0:
                {
                    ushort h = BinaryPrimitives.ReadUInt16LittleEndian(input.Slice(1, 2));
                    outBuf.WriteU32(DetOps.SingleToUInt32Bits(Decode.HalfToFloat(h)));
                    return;
                }
                case 1:
                {
                    int k = BinaryPrimitives.ReadUInt16LittleEndian(input.Slice(1, 2));
                    outBuf.WriteU16(Decode.Qlog16ToHalf(k));
                    return;
                }
                case 2:
                {
                    uint u = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(1, 4));
                    float f = DetOps.UInt32BitsToSingle(u);
                    outBuf.WriteU16(Decode.FloatToHalf(f, true));
                    outBuf.WriteU16(Decode.FloatToHalf(f, false));
                    return;
                }
                case 3:
                {
                    float r = DetOps.UInt32BitsToSingle(BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(1, 4)));
                    float g = DetOps.UInt32BitsToSingle(BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(5, 4)));
                    float b = DetOps.UInt32BitsToSingle(BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(9, 4)));
                    outBuf.WriteU32(Decode.PackRgb9e5(r, g, b));
                    return;
                }
                case 4:
                {
                    uint v = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(1, 4));
                    (float r, float g, float b) = Decode.UnpackRgb9e5(v);
                    outBuf.WriteU32(DetOps.SingleToUInt32Bits(r));
                    outBuf.WriteU32(DetOps.SingleToUInt32Bits(g));
                    outBuf.WriteU32(DetOps.SingleToUInt32Bits(b));
                    return;
                }
                case 5:
                case 6:
                {
                    int c0 = BinaryPrimitives.ReadUInt16LittleEndian(input.Slice(1, 2));
                    int c1 = BinaryPrimitives.ReadUInt16LittleEndian(input.Slice(3, 2));
                    int c2 = BinaryPrimitives.ReadUInt16LittleEndian(input.Slice(5, 2));
                    uint p = sub == 5 ? Decode.PackRgb9e5LdrAstc(c0, c1, c2) : Decode.PackRgb9e5HdrAstc(c0, c1, c2);
                    outBuf.WriteU32(p);
                    return;
                }
                case 7:
                {
                    uint x = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(1, 4));
                    outBuf.WriteU8(unchecked((byte)Decode.Clz17(x)));
                    return;
                }
                case 8:
                {
                    uint l = BinaryPrimitives.ReadUInt16LittleEndian(input.Slice(1, 2));
                    uint h = BinaryPrimitives.ReadUInt16LittleEndian(input.Slice(3, 2));
                    uint wt = input[5];
                    outBuf.WriteU32(Decode.WeightInterpolate(l, h, wt));
                    return;
                }
                case 9:
                {
                    int le = input[1];
                    int he = input[2];
                    int wt = input[3];
                    bool srgb = input[4] != 0;
                    outBuf.WriteI32(Decode.ChannelInterpolate(le, he, wt, srgb));
                    return;
                }
                case 10:
                {
                    float f = DetOps.UInt32BitsToSingle(BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(1, 4)));
                    outBuf.WriteI32(Decode.FloorLog2(f));
                    return;
                }
                default:
                    throw new XchkFormatException($"Unknown floats sub-kind {sub}.");
            }
        }

        private static void ReplayDecodePhys(ReadOnlySpan<byte> input, ByteBuilder outBuf)
        {
            int bs = input[0];
            ReadOnlySpan<byte> blk = input.Slice(1, 16);
            uint bw = AstcTables.G_ASTC_BLOCK_SIZES[bs].Width;
            uint bh = AstcTables.G_ASTC_BLOCK_SIZES[bs].Height;

            var l = new LogAstcBlock();
            bool found = Unpack.UnpackBlockQuiet(blk, l, bw, bh, rejectVoidExtentNanInfs: true) == AstcError.None;
            outBuf.WriteBool(found);
            if (found)
                DecodeAllModes(outBuf, l, bw, bh, crc: false);
        }

        private static void ReplayDecodeLogical(ReadOnlySpan<byte> input, ByteBuilder outBuf)
        {
            int bs = input[0];
            uint bw = AstcTables.G_ASTC_BLOCK_SIZES[bs].Width;
            uint bh = AstcTables.G_ASTC_BLOCK_SIZES[bs].Height;

            var l = new LogAstcBlock();
            ByteBuilder.ReadLogBlock(input.Slice(2), l);
            DecodeAllModes(outBuf, l, bw, bh, crc: false);
        }

        private static ReplayResult ReplayConfigsDecode(ReadOnlySpan<byte> input, ReadOnlySpan<byte> expectedOutput, ByteBuilder outBuf)
        {
            if (!P1cVerifier.ReconstructConfigBlock(input, expectedOutput, out int bs, out LogAstcBlock l))
            {
                outBuf.WriteU8(0xEE);
                return new ReplayResult { Verdict = XchkReader.VerdictRejected, Id = 0xFF, CheckId = true, OutputLength = outBuf.Length };
            }

            P1cVerifier.PackRoundTrip(outBuf, l, bs, out AstcBlock p, out bool packOk);
            int rtLen = outBuf.Length;
            int remLen = expectedOutput.Length - rtLen;
            bool crc = remLen == 24;

            uint bw = AstcTables.G_ASTC_BLOCK_SIZES[bs].Width;
            uint bh = AstcTables.G_ASTC_BLOCK_SIZES[bs].Height;
            var l2 = new LogAstcBlock();
            bool rt = packOk && Unpack.UnpackBlockQuiet(in p, l2, bw, bh, rejectVoidExtentNanInfs: false) == AstcError.None;
            DecodeAllModes(outBuf, rt ? l2 : l, bw, bh, crc);

            return new ReplayResult
            {
                Verdict = XchkReader.VerdictOk,
                Id = 0,
                CheckId = true,
                OutputLength = outBuf.Length,
            };
        }
    }
}
