// P1bVerifier.cs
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
    internal static class P1bVerifier
    {
        public static ReplayResult Replay(XchkRecordKind kind, in XchkRecord rec, ByteBuilder outBuf)
        {
            outBuf.Reset();
            switch (kind)
            {
                case XchkRecordKind.BlockMode:
                    return ReplayDecodeConfig(rec.Input, withExtras: true, outBuf);
                case XchkRecordKind.BlockHelpers:
                    return ReplayBlockHelpers(rec.Input, outBuf);
                case XchkRecordKind.Partition:
                    ReplayPartition(rec.Input, outBuf);
                    return new ReplayResult { Verdict = XchkReader.VerdictOk, Id = 0, CheckId = true, OutputLength = outBuf.Length };
                case XchkRecordKind.VoidExt:
                    return ReplayVoidExt(rec.Input, outBuf);
                case XchkRecordKind.P1bOverrun:
                    ReplayP1bOverrun(rec.Input, outBuf);
                    return new ReplayResult { Verdict = XchkReader.VerdictOk, Id = 0, CheckId = true, OutputLength = outBuf.Length };
                default:
                    throw new XchkFormatException($"Unsupported P1b record kind: {kind}");
            }
        }

        private static ReplayResult ReplayDecodeConfig(ReadOnlySpan<byte> input, bool withExtras, ByteBuilder outBuf)
        {
            bool reject = input[0] != 0;
            ReadOnlySpan<byte> blkBytes = input.Slice(1, 16);
            Uint128 bits = Uint128.FromLeBytes(blkBytes);
            var l = new LogAstcBlock();
            AstcError err = BlockMode.DecodeConfig(in bits, l, reject);
            bool ok = err == AstcError.None;

            outBuf.WriteLogBlock(l);
            if (withExtras)
            {
                uint mask = 0u;
                uint config = 0xFFFFFFFFu;
                if (ok && !l.IsSolid)
                {
                    for (int i = 0; i < (int)AstcConstants.NUM_ASTC_BLOCK_SIZES; i++)
                    {
                        uint bw = AstcTables.G_ASTC_BLOCK_SIZES[i].Width;
                        uint bh = AstcTables.G_ASTC_BLOCK_SIZES[i].Height;
                        uint nw = (l.DualPlane ? 2u : 1u) * (uint)l.GridWidth * (uint)l.GridHeight;
                        int wbits = AstcConstants.GetIseSequenceBits((int)nw, l.WeightIseRange) ?? -1;
                        if (l.GridWidth <= bw && l.GridHeight <= bh && nw != 0u && nw <= 64u && wbits >= 24 && wbits <= 96)
                            mask |= 1u << i;
                    }
                    if (BlockMode.GetConfigBits(l, out uint cb) == AstcError.None)
                        config = cb;
                }
                outBuf.WriteU16(unchecked((ushort)mask));

                uint real = 0u;
                var u = new LogAstcBlock();
                AstcBlock phys = AstcBlock.FromBytes(blkBytes);
                for (int i = 0; i < (int)AstcConstants.NUM_ASTC_BLOCK_SIZES; i++)
                {
                    uint bw = AstcTables.G_ASTC_BLOCK_SIZES[i].Width;
                    uint bh = AstcTables.G_ASTC_BLOCK_SIZES[i].Height;
                    if (Unpack.UnpackBlockQuiet(in phys, u, bw, bh, reject) == AstcError.None)
                        real |= 1u << i;
                }
                outBuf.WriteU16(unchecked((ushort)real));
                outBuf.WriteU32(config);
            }

            return new ReplayResult
            {
                Verdict = ok ? XchkReader.VerdictOk : XchkReader.VerdictRejected,
                Id = (byte)err,
                CheckId = true,
                OutputLength = outBuf.Length,
            };
        }

        private static ReplayResult ReplayBlockHelpers(ReadOnlySpan<byte> input, ByteBuilder outBuf)
        {
            byte fn = input[0];
            if (fn == 0)
            {
                var l = new LogAstcBlock
                {
                    GridWidth = input[1],
                    GridHeight = input[2],
                    DualPlane = input[3] != 0,
                    WeightIseRange = input[4],
                };
                AstcError err = BlockMode.GetConfigBits(l, out uint cb);
                bool ok = err == AstcError.None;
                outBuf.WriteU32(cb);
                return new ReplayResult
                {
                    Verdict = ok ? XchkReader.VerdictOk : XchkReader.VerdictRejected,
                    Id = (byte)err,
                    CheckId = true,
                    OutputLength = outBuf.Length,
                };
            }

            switch (fn)
            {
                case 1:
                    outBuf.WriteBool(BlockMode.IsValidBlockSize(input[1], input[2]));
                    break;
                case 2:
                    outBuf.WriteU32(BlockMode.GetBlockSizeIndex(input[1], input[2]));
                    break;
                case 3:
                    outBuf.WriteU32(DetOps.SingleToUInt32Bits(BlockMode.GetBitrateFromBlockSize(input[1], input[2])));
                    break;
                case 4:
                {
                    (uint bw, uint bh) = BlockMode.GetAstcBlockSizeByIndex(input[1]) ?? (0u, 0u);
                    outBuf.WriteU32(bw);
                    outBuf.WriteU32(bh);
                    break;
                }
                case 5:
                    outBuf.WriteU32(BlockMode.FindAstcBlockSizeIndex(input[1], input[2]) ?? 0xFFFFFFFFu);
                    break;
                case 6:
                    outBuf.WriteBool(Partition.IsSmallBlock(input[1], input[2]));
                    break;
                case 7:
                    for (int i = 0; i < BlockMode.S_DEC_ROWS.Length; i++)
                    {
                        AstcDecRow r = BlockMode.S_DEC_ROWS[i];
                        unchecked
                        {
                            outBuf.WriteU8((byte)r.DpOfs);
                            outBuf.WriteU8((byte)r.POfs);
                            outBuf.WriteU8((byte)r.WOfs);
                            outBuf.WriteU8((byte)r.WSize);
                            outBuf.WriteU8((byte)r.HOfs);
                            outBuf.WriteU8((byte)r.HSize);
                            outBuf.WriteU8((byte)r.WBias);
                            outBuf.WriteU8((byte)r.HBias);
                            outBuf.WriteU8((byte)r.P0Ofs);
                            outBuf.WriteU8((byte)r.P1Ofs);
                            outBuf.WriteU8((byte)r.P2Ofs);
                        }
                    }
                    break;
                default:
                    throw new XchkFormatException($"Unknown blockhelpers fn {fn}.");
            }

            return new ReplayResult
            {
                Verdict = XchkReader.VerdictOk,
                Id = 0,
                CheckId = true,
                OutputLength = outBuf.Length,
            };
        }

        private static void ReplayPartition(ReadOnlySpan<byte> input, ByteBuilder outBuf)
        {
            byte sub = input[0];
            switch (sub)
            {
                case 0:
                    outBuf.WriteBytes(Partition.TexelPartitions.AsSpan());
                    return;
                case 1:
                {
                    uint v = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(1, 4));
                    outBuf.WriteU32(Partition.Hash52(v));
                    return;
                }
                case 2:
                {
                    int bs = input[1];
                    int np = input[2];
                    uint seed = BinaryPrimitives.ReadUInt16LittleEndian(input.Slice(3, 2));
                    uint bw = AstcTables.G_ASTC_BLOCK_SIZES[bs].Width;
                    uint bh = AstcTables.G_ASTC_BLOCK_SIZES[bs].Height;
                    bool small = Partition.IsSmallBlock(bw, bh);
                    for (uint y = 0u; y < bh; y++)
                        for (uint x = 0u; x < bw; x++)
                            outBuf.WriteU8(unchecked((byte)Partition.ComputeTexelPartition(seed, x, y, 0u, np, small)));
                    if (np <= 3)
                    {
                        for (uint y = 0u; y < bh; y++)
                            for (uint x = 0u; x < bw; x++)
                            {
                                int? p = Partition.GetPrecomputedTexelPartition(bw, bh, seed, x, y, (uint)np);
                                outBuf.WriteU8(p.HasValue ? unchecked((byte)p.Value) : (byte)0xEE);
                            }
                    }
                    return;
                }
                default:
                    throw new XchkFormatException($"Unknown partition sub-kind {sub}.");
            }
        }

        private static ReplayResult ReplayVoidExt(ReadOnlySpan<byte> input, ByteBuilder outBuf)
        {
            byte tag = input[0];
            if (tag == 0xEE)
            {
                bool hdr = input[1] != 0;
                ushort c0 = BinaryPrimitives.ReadUInt16LittleEndian(input.Slice(2, 2));
                ushort c1 = BinaryPrimitives.ReadUInt16LittleEndian(input.Slice(4, 2));
                ushort c2 = BinaryPrimitives.ReadUInt16LittleEndian(input.Slice(6, 2));
                ushort c3 = BinaryPrimitives.ReadUInt16LittleEndian(input.Slice(8, 2));
                var st = new PackStats
                {
                    HeaderBits = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(10, 4)),
                    EndpointBits = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(14, 4)),
                    WeightBits = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(18, 4)),
                };
                AstcBlock blk;
                if (hdr)
                    Pack.PackVoidExtentHdr(c0, c1, c2, c3, out blk, ref st);
                else
                    Pack.PackVoidExtentLdr(c0, c1, c2, c3, out blk, ref st);

                outBuf.WriteAstcBlock(in blk);
                outBuf.WriteU32(st.HeaderBits);
                outBuf.WriteU32(st.EndpointBits);
                outBuf.WriteU32(st.WeightBits);
                return new ReplayResult { Verdict = XchkReader.VerdictOk, Id = 0, CheckId = true, OutputLength = outBuf.Length };
            }

            if (tag == 0xD0 || tag == 0xD1)
            {
                int fn = tag - 0xD0;
                byte preset = input[1];
                bool rej = input[2] != 0;
                Uint128 bits = Uint128.FromLeBytes(input.Slice(3, 16));
                var l = new LogAstcBlock();
                if (preset == 1)
                {
                    l.SolidColorFlagHdr = true;
                }
                else if (preset == 2)
                {
                    l.SolidColorFlagLdr = true;
                }
                else if (preset == 3)
                {
                    l.GridWidth = 7;
                    l.GridHeight = 9;
                    l.DualPlane = true;
                    l.ColorComponentSelector = 3;
                    l.NumPartitions = 2;
                    l.Weights.AsSpan().Fill(0xAB);
                    l.Endpoints.AsSpan().Fill(0x11);
                }

                AstcError err = fn != 0
                    ? BlockMode.DecodeVoidExtent(in bits, l, rej)
                    : BlockMode.DecodeConfig(in bits, l, rej);
                outBuf.WriteLogBlock(l);
                return new ReplayResult
                {
                    Verdict = err == AstcError.None ? XchkReader.VerdictOk : XchkReader.VerdictRejected,
                    Id = 0,
                    CheckId = true,
                    OutputLength = outBuf.Length,
                };
            }

            return ReplayDecodeConfig(input, withExtras: false, outBuf);
        }

        private static void ReplayP1bOverrun(ReadOnlySpan<byte> input, ByteBuilder outBuf)
        {
            byte sub = input[0];
            switch (sub)
            {
                case 0:
                {
                    int np = BinaryPrimitives.ReadInt32LittleEndian(input.Slice(1, 4));
                    uint seed = BinaryPrimitives.ReadUInt32LittleEndian(input.Slice(5, 4));
                    uint x = input[9];
                    uint y = input[10];
                    uint z = input[11];
                    bool small = input[12] != 0;
                    outBuf.WriteU32(unchecked((uint)Partition.ComputeTexelPartition(seed, x, y, z, np, small)));
                    return;
                }
                case 1:
                {
                    uint w = input[1];
                    uint h = input[2];
                    outBuf.WriteU32(BlockMode.GetBlockSizeIndex(w, h));
                    outBuf.WriteBool(Partition.IsSmallBlock(w, h));
                    return;
                }
                case 2:
                {
                    int bs = input[1];
                    uint numSubsets = input[2];
                    uint seed = BinaryPrimitives.ReadUInt16LittleEndian(input.Slice(3, 2));
                    uint x = input[5];
                    uint y = input[6];
                    uint bw = AstcTables.G_ASTC_BLOCK_SIZES[bs].Width;
                    uint bh = AstcTables.G_ASTC_BLOCK_SIZES[bs].Height;
                    int? v = Partition.GetPrecomputedTexelPartition(bw, bh, seed, x, y, numSubsets);
                    if (v.HasValue)
                    {
                        outBuf.WriteU32(unchecked((uint)v.Value));
                    }
                    else
                    {
                        for (int i = 0; i < 5; i++)
                            outBuf.WriteU8(0xEE);
                    }
                    return;
                }
                default:
                    throw new XchkFormatException($"Unknown P1b overrun sub-kind {sub}.");
            }
        }
    }
}
