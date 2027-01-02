// P1cVerifier.cs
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
    internal static class P1cVerifier
    {
        public static ReplayResult Replay(XchkRecordKind kind, in XchkRecord rec, ByteBuilder outBuf)
        {
            outBuf.Reset();
            switch (kind)
            {
                case XchkRecordKind.UnpackRand:
                    return ReplayUnpackRecord(rec.Input, prefixLen: 0, outBuf);
                case XchkRecordKind.CemField:
                    return ReplayUnpackRecord(rec.Input, prefixLen: 3, outBuf);
                case XchkRecordKind.PackRand:
                    return ReplayPackRand(rec.Input, outBuf);
                case XchkRecordKind.Configs:
                    return ReplayConfigs(rec.Input, rec.Output, outBuf);
                case XchkRecordKind.AstcFile:
                    return ReplayUnpackRecord(rec.Input, prefixLen: 6, outBuf);
                default:
                    throw new XchkFormatException($"Unsupported P1c record kind: {kind}");
            }
        }

        private static ReplayResult ReplayUnpackRecord(ReadOnlySpan<byte> input, int prefixLen, ByteBuilder outBuf)
        {
            int bs = input[prefixLen];
            bool reject = input[prefixLen + 1] != 0;
            ReadOnlySpan<byte> blkBytes = input.Slice(prefixLen + 2, 16);
            uint bw = AstcTables.G_ASTC_BLOCK_SIZES[bs].Width;
            uint bh = AstcTables.G_ASTC_BLOCK_SIZES[bs].Height;

            var l = new LogAstcBlock();
            AstcError err = Unpack.UnpackBlockQuiet(blkBytes, l, bw, bh, reject);
            if (err != AstcError.None)
            {
                return new ReplayResult
                {
                    Verdict = XchkReader.VerdictRejected,
                    Id = (byte)err,
                    CheckId = true,
                    OutputLength = 0,
                };
            }

            outBuf.WriteLogBlock(l);
            if (Pack.PackAstcBlockQuiet(l, out AstcBlock p) == AstcError.None)
            {
                outBuf.WriteU8(1);
                outBuf.WriteAstcBlock(in p);
                var l2 = new LogAstcBlock();
                if (Unpack.UnpackBlockQuiet(in p, l2, bw, bh, reject) == AstcError.None)
                {
                    outBuf.WriteU8(1);
                    outBuf.WriteBool(l.Equals(l2));
                }
                else
                {
                    outBuf.WriteU8(0);
                    outBuf.WriteU8(0);
                }
            }
            else
            {
                outBuf.WriteU8(0);
                outBuf.WriteZeros(16);
                outBuf.WriteU8(0);
                outBuf.WriteU8(0);
            }

            return new ReplayResult
            {
                Verdict = XchkReader.VerdictOk,
                Id = 0,
                CheckId = true,
                OutputLength = outBuf.Length,
            };
        }

        internal static bool StreamlinedApplies(LogAstcBlock l)
        {
            if (l.ErrorFlag || l.SolidColorFlagHdr)
                return false;
            if (l.SolidColorFlagLdr)
                return true;
            if (l.UsesSuboptimalCemEncoding || (!l.DualPlane && l.ColorComponentSelector != 0))
                return false;
            byte c0 = l.ColorEndpointModes[0];
            for (int j = 0; j < l.NumPartitions; j++)
            {
                if (l.ColorEndpointModes[j] != c0)
                    return false;
            }
            return true;
        }

        internal static void PackRoundTrip(ByteBuilder outBuf, LogAstcBlock l, int bs, out AstcBlock packedBlock, out bool packOk)
        {
            uint bw = AstcTables.G_ASTC_BLOCK_SIZES[bs].Width;
            uint bh = AstcTables.G_ASTC_BLOCK_SIZES[bs].Height;
            PackStats st = default;
            AstcError err = Pack.PackAstcBlockQuiet(l, out packedBlock, PackFlags.None, ref st);
            packOk = err == AstcError.None;

            if (packOk)
            {
                outBuf.WriteU8(1);
                outBuf.WriteU8(0);
                outBuf.WriteAstcBlock(in packedBlock);
            }
            else
            {
                outBuf.WriteU8(0);
                outBuf.WriteU8((byte)err);
                outBuf.WriteZeros(16);
            }

            outBuf.WriteU32(st.HeaderBits);
            outBuf.WriteU32(st.EndpointBits);
            outBuf.WriteU32(st.WeightBits);

            var l2 = new LogAstcBlock();
            if (packOk && Unpack.UnpackBlockQuiet(in packedBlock, l2, bw, bh, false) == AstcError.None)
            {
                outBuf.WriteU8(1);
                outBuf.WriteBool(l.Equals(l2));
            }
            else
            {
                outBuf.WriteU8(0);
                outBuf.WriteU8(0);
            }

            if (!packOk || !StreamlinedApplies(l))
            {
                outBuf.WriteU8(0);
                return;
            }

            if (Pack.PackAstcBlockXuastcLdrInternal(l, out AstcBlock sb, out _) == AstcError.None)
            {
                outBuf.WriteU8(sb == packedBlock ? (byte)1 : (byte)3);
                outBuf.WriteAstcBlock(in sb);
            }
            else
            {
                outBuf.WriteU8(2);
            }
        }

        private static ReplayResult ReplayPackRand(ReadOnlySpan<byte> input, ByteBuilder outBuf)
        {
            int bs = input[0];
            var l = new LogAstcBlock();
            ByteBuilder.ReadLogBlock(input.Slice(1), l);

            // Reconstruct the pre-fill_values probe input (EndpointIseRange = 20 for non-solid) to verify probe_id.
            LogAstcBlock probe = l.Clone();
            if (!probe.IsSolid)
            {
                probe.EndpointIseRange = 20;
                Array.Clear(probe.Endpoints, 0, probe.Endpoints.Length);
                Array.Clear(probe.Weights, 0, probe.Weights.Length);
            }

            AstcError probeErr = Pack.PackAstcBlockQuiet(probe, out _, PackFlags.None, out byte expectedEr);
            byte probeId;
            if (probeErr == AstcError.None)
            {
                probeId = 0;
            }
            else if (probeErr == AstcError.EndpointRangeMismatch)
            {
                probeId = (byte)AstcError.EndpointRangeMismatch;
                if (expectedEr != l.EndpointIseRange)
                    probeId = 0xFE; // force mismatch if derived range disagrees
            }
            else
            {
                probeId = (byte)probeErr;
            }

            outBuf.WriteU8(probeId);
            PackRoundTrip(outBuf, l, bs, out _, out _);
            return new ReplayResult
            {
                Verdict = XchkReader.VerdictOk,
                Id = 0,
                CheckId = true,
                OutputLength = outBuf.Length,
            };
        }

        internal static bool ReconstructConfigBlock(
            ReadOnlySpan<byte> input,
            ReadOnlySpan<byte> expectedOutput,
            out int bs,
            out LogAstcBlock logBlk)
        {
            bs = input[0];
            ushort mode = BinaryPrimitives.ReadUInt16LittleEndian(input.Slice(1, 2));
            byte numParts = input[3];
            ReadOnlySpan<byte> cems = input.Slice(4, 4);
            bool suboptimal = input[8] != 0;
            byte endpointRange = input[9];
            byte cls = input[10];

            logBlk = new LogAstcBlock();
            if (expectedOutput.Length < 18 || expectedOutput[0] != 1)
                return false;

            uint bw = AstcTables.G_ASTC_BLOCK_SIZES[bs].Width;
            uint bh = AstcTables.G_ASTC_BLOCK_SIZES[bs].Height;
            ReadOnlySpan<byte> phys = expectedOutput.Slice(2, 16);
            if (Unpack.UnpackBlockQuiet(phys, logBlk, bw, bh, rejectVoidExtentNanInfs: false) != AstcError.None)
                return false;

            // Validate every single field from the 11-byte config input header against the unpacked block.
            if (cls == 3)
            {
                return logBlk.SolidColorFlagLdr && !logBlk.SolidColorFlagHdr
                    && mode == 0x1FC && numParts == 0 && !suboptimal && endpointRange == 0;
            }
            if (cls == 4)
            {
                return logBlk.SolidColorFlagHdr && !logBlk.SolidColorFlagLdr
                    && mode == 0x1FC && numParts == 0 && !suboptimal && endpointRange == 0;
            }

            if (cls > 4)
                return false;
            if (logBlk.IsSolid)
                return false;
            if (BlockMode.GetConfigBits(logBlk, out uint cb) != AstcError.None || cb != mode)
                return false;
            if (logBlk.NumPartitions != numParts || logBlk.UsesSuboptimalCemEncoding != suboptimal || logBlk.EndpointIseRange != endpointRange)
                return false;
            for (int j = 0; j < 4; j++)
            {
                if (logBlk.ColorEndpointModes[j] != cems[j])
                    return false;
            }

            // Verify config class 0..2 (matching pack_astc_block config classes):
            //   0 = normal form (!suboptimal),
            //   1 = suboptimal form whose endpoint range dropped vs form A,
            //   2 = suboptimal form whose endpoint range equals form A.
            if (cls == 0)
                return !suboptimal;

            if (!suboptimal || numParts <= 1)
                return false;
            for (int j = 1; j < numParts; j++)
            {
                if (cems[j] != cems[0])
                    return false;
            }

            LogAstcBlock probeA = logBlk.Clone();
            probeA.UsesSuboptimalCemEncoding = false;
            probeA.EndpointIseRange = 20;
            Array.Clear(probeA.Endpoints, 0, probeA.Endpoints.Length);
            Array.Clear(probeA.Weights, 0, probeA.Weights.Length);
            AstcError probeErr = Pack.PackAstcBlockQuiet(probeA, out _, PackFlags.None, out byte erA);
            byte formAEr = probeErr == AstcError.None
                ? (byte)20
                : (probeErr == AstcError.EndpointRangeMismatch ? erA : (byte)0);
            byte expectedCls = formAEr == endpointRange ? (byte)2 : (byte)1;
            return cls == expectedCls;
        }

        private static ReplayResult ReplayConfigs(ReadOnlySpan<byte> input, ReadOnlySpan<byte> expectedOutput, ByteBuilder outBuf)
        {
            if (!ReconstructConfigBlock(input, expectedOutput, out int bs, out LogAstcBlock l))
            {
                outBuf.WriteU8(0xEE);
                return new ReplayResult { Verdict = XchkReader.VerdictRejected, Id = 0xFF, CheckId = true, OutputLength = outBuf.Length };
            }

            PackRoundTrip(outBuf, l, bs, out _, out _);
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
