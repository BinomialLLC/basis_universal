// XchkReader.cs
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
using System.IO;
using System.Text;
using BasisUniversal.AstcHelpers;

namespace BasisUniversal.Xcheck
{
    internal enum XchkRecordKind : ushort
    {
        Noop = 0,
        Pcg32Next = 1,
        Pcg32Below = 2,
        Tables = 3,
        Quant = 4,
        BiseEnc = 5,
        BiseDec = 6,
        Uint128 = 7,
        Overrun = 8,
        BlockMode = 9,
        BlockHelpers = 10,
        Partition = 11,
        VoidExt = 12,
        P1bOverrun = 13,
        UnpackRand = 14,
        CemField = 15,
        PackRand = 16,
        Configs = 17,
        AstcFile = 18,
        Deblock = 40,
        Dct = 41,
        Arith = 42,
        ArithPrime = 43,
        Bits = 44,
        Sbits = 45,
        Cem = 46,
        CemHelpers = 47,
        Weights = 48,
        Floats = 49,
        DecodePhys = 50,
        DecodeLogical = 51,
        P1dOverrun = 52,
        ConfigsDecode = 53,
    }

    internal static class XchkKindInfo
    {
        public static bool TryFromU16(ushort raw, out XchkRecordKind kind)
        {
            switch (raw)
            {
                case 0: kind = XchkRecordKind.Noop; return true;
                case 1: kind = XchkRecordKind.Pcg32Next; return true;
                case 2: kind = XchkRecordKind.Pcg32Below; return true;
                case 3: kind = XchkRecordKind.Tables; return true;
                case 4: kind = XchkRecordKind.Quant; return true;
                case 5: kind = XchkRecordKind.BiseEnc; return true;
                case 6: kind = XchkRecordKind.BiseDec; return true;
                case 7: kind = XchkRecordKind.Uint128; return true;
                case 8: kind = XchkRecordKind.Overrun; return true;
                case 9: kind = XchkRecordKind.BlockMode; return true;
                case 10: kind = XchkRecordKind.BlockHelpers; return true;
                case 11: kind = XchkRecordKind.Partition; return true;
                case 12: kind = XchkRecordKind.VoidExt; return true;
                case 13: kind = XchkRecordKind.P1bOverrun; return true;
                case 14: kind = XchkRecordKind.UnpackRand; return true;
                case 15: kind = XchkRecordKind.CemField; return true;
                case 16: kind = XchkRecordKind.PackRand; return true;
                case 17: kind = XchkRecordKind.Configs; return true;
                case 18: kind = XchkRecordKind.AstcFile; return true;
                case 40: kind = XchkRecordKind.Deblock; return true;
                case 41: kind = XchkRecordKind.Dct; return true;
                case 42: kind = XchkRecordKind.Arith; return true;
                case 43: kind = XchkRecordKind.ArithPrime; return true;
                case 44: kind = XchkRecordKind.Bits; return true;
                case 45: kind = XchkRecordKind.Sbits; return true;
                case 46: kind = XchkRecordKind.Cem; return true;
                case 47: kind = XchkRecordKind.CemHelpers; return true;
                case 48: kind = XchkRecordKind.Weights; return true;
                case 49: kind = XchkRecordKind.Floats; return true;
                case 50: kind = XchkRecordKind.DecodePhys; return true;
                case 51: kind = XchkRecordKind.DecodeLogical; return true;
                case 52: kind = XchkRecordKind.P1dOverrun; return true;
                case 53: kind = XchkRecordKind.ConfigsDecode; return true;
                default: kind = default; return false;
            }
        }

        public static string GetName(XchkRecordKind kind)
        {
            switch (kind)
            {
                case XchkRecordKind.Noop: return "noop";
                case XchkRecordKind.Pcg32Next: return "pcg32";
                case XchkRecordKind.Pcg32Below: return "pcg32-below";
                case XchkRecordKind.Tables: return "tables";
                case XchkRecordKind.Quant: return "quant";
                case XchkRecordKind.BiseEnc: return "bise-enc";
                case XchkRecordKind.BiseDec: return "bise-dec";
                case XchkRecordKind.Uint128: return "uint128";
                case XchkRecordKind.Overrun: return "overrun";
                case XchkRecordKind.BlockMode: return "blockmode";
                case XchkRecordKind.BlockHelpers: return "blockhelpers";
                case XchkRecordKind.Partition: return "partition";
                case XchkRecordKind.VoidExt: return "voidext";
                case XchkRecordKind.P1bOverrun: return "p1b-overrun";
                case XchkRecordKind.UnpackRand: return "unpack-rand";
                case XchkRecordKind.CemField: return "cemfield";
                case XchkRecordKind.PackRand: return "pack-rand";
                case XchkRecordKind.Configs: return "configs";
                case XchkRecordKind.AstcFile: return "astc-file";
                case XchkRecordKind.Deblock: return "deblock";
                case XchkRecordKind.Dct: return "dct";
                case XchkRecordKind.Arith: return "arith";
                case XchkRecordKind.ArithPrime: return "arith-prime";
                case XchkRecordKind.Bits: return "bits";
                case XchkRecordKind.Sbits: return "sbits";
                case XchkRecordKind.Cem: return "cem";
                case XchkRecordKind.CemHelpers: return "cemhelpers";
                case XchkRecordKind.Weights: return "weights";
                case XchkRecordKind.Floats: return "floats";
                case XchkRecordKind.DecodePhys: return "decode-phys";
                case XchkRecordKind.DecodeLogical: return "decode-logical";
                case XchkRecordKind.P1dOverrun: return "p1d-overrun";
                case XchkRecordKind.ConfigsDecode: return "configs-decode";
                default: return "unknown";
            }
        }
    }

    internal sealed class XchkFormatException : Exception
    {
        public XchkFormatException(string message) : base(message) { }
    }

    internal readonly struct XchkHeader
    {
        public readonly ushort FormatVersion;
        public readonly XchkRecordKind Kind;
        public readonly uint Flags;
        public readonly string Producer;

        public XchkHeader(ushort formatVersion, XchkRecordKind kind, uint flags, string producer)
        {
            FormatVersion = formatVersion;
            Kind = kind;
            Flags = flags;
            Producer = producer;
        }
    }

    internal readonly struct XchkRecord
    {
        public readonly uint Index;
        public readonly byte[] Input;
        public readonly byte Verdict;
        public readonly byte Id;
        public readonly byte IdIsDerived;
        public readonly byte[] Output;

        public XchkRecord(uint index, byte[] input, byte verdict, byte id, byte idIsDerived, byte[] output)
        {
            Index = index;
            Input = input;
            Verdict = verdict;
            Id = id;
            IdIsDerived = idIsDerived;
            Output = output;
        }
    }

    internal struct ReplayResult
    {
        public byte Verdict;
        public byte Id;
        public bool CheckId;
        public int OutputLength;
    }

    internal sealed class XchkReader : IDisposable
    {
        public const ushort FormatVersion = 7;
        public const uint FlagsDefined = 1u | 2u;
        public const uint MaxFieldLen = 1u << 20;
        public const byte KindEnd = 0xFF;
        public const byte VerdictRejected = 0;
        public const byte VerdictOk = 1;

        private readonly Stream _stream;
        private readonly bool _leaveOpen;
        private ulong _position;
        private bool _done;

        public XchkHeader Header { get; }

        public XchkReader(Stream stream, bool leaveOpen = false)
        {
            _stream = stream;
            _leaveOpen = leaveOpen;

            Span<byte> hdr = stackalloc byte[14];
            ReadExact(hdr);
            if (hdr[0] != (byte)'X' || hdr[1] != (byte)'C' || hdr[2] != (byte)'H' || hdr[3] != (byte)'K')
                throw new XchkFormatException("Not an XCHK dump (bad magic).");

            ushort ver = BinaryPrimitives.ReadUInt16LittleEndian(hdr.Slice(4, 2));
            if (ver != FormatVersion)
                throw new XchkFormatException($"Dump format version {ver}; expected {FormatVersion}.");

            ushort kindRaw = BinaryPrimitives.ReadUInt16LittleEndian(hdr.Slice(6, 2));
            if (!XchkKindInfo.TryFromU16(kindRaw, out XchkRecordKind kind))
                throw new XchkFormatException($"Unknown record kind {kindRaw}.");

            uint flags = BinaryPrimitives.ReadUInt32LittleEndian(hdr.Slice(8, 4));
            if ((flags & ~FlagsDefined) != 0u)
                throw new XchkFormatException($"Reserved header flag bits set: 0x{flags:X8}.");

            ushort prodLen = BinaryPrimitives.ReadUInt16LittleEndian(hdr.Slice(12, 2));
            byte[] prodBytes = prodLen > 0 ? new byte[prodLen] : Array.Empty<byte>();
            if (prodLen > 0)
                ReadExact(prodBytes);
            string producer = Encoding.UTF8.GetString(prodBytes);

            Header = new XchkHeader(ver, kind, flags, producer);
        }

        public bool TryReadNext(out XchkRecord record)
        {
            if (_done)
            {
                record = default;
                return false;
            }

            Span<byte> kBuf = stackalloc byte[1];
            ReadExact(kBuf);
            byte k = kBuf[0];

            if (k == KindEnd)
            {
                Span<byte> endTail = stackalloc byte[15];
                ReadExact(endTail);
                uint storedCount = BinaryPrimitives.ReadUInt32LittleEndian(endTail.Slice(0, 4));
                for (int i = 4; i < 15; i++)
                {
                    if (endTail[i] != 0)
                        throw new XchkFormatException("End record padding is non-zero.");
                }
                if ((ulong)storedCount != _position)
                    throw new XchkFormatException($"End record says {storedCount} records, but read {_position}.");

                Span<byte> extra = stackalloc byte[1];
                if (_stream.Read(extra) != 0)
                    throw new XchkFormatException("Trailing bytes after end record.");

                _done = true;
                record = default;
                return false;
            }

            if ((ushort)k != (ushort)Header.Kind)
                throw new XchkFormatException($"Record {_position} has kind {k}, expected {(ushort)Header.Kind}.");

            Span<byte> meta = stackalloc byte[8];
            ReadExact(meta);
            uint index = BinaryPrimitives.ReadUInt32LittleEndian(meta.Slice(0, 4));
            if ((ulong)index != _position)
                throw new XchkFormatException($"Record {_position} stores index {index}.");

            uint inLen = BinaryPrimitives.ReadUInt32LittleEndian(meta.Slice(4, 4));
            byte[] input = ReadField(inLen);

            Span<byte> mid = stackalloc byte[7];
            ReadExact(mid);
            byte verdict = mid[0];
            byte id = mid[1];
            byte idIsDerived = mid[2];
            if (verdict > 1 || idIsDerived > 1)
                throw new XchkFormatException($"Record {_position}: verdict ({verdict}) or id_is_derived ({idIsDerived}) outside 0..1.");

            uint outLen = BinaryPrimitives.ReadUInt32LittleEndian(mid.Slice(3, 4));
            byte[] output = ReadField(outLen);

            _position++;
            record = new XchkRecord(index, input, verdict, id, idIsDerived, output);
            return true;
        }

        private byte[] ReadField(uint len)
        {
            if (len > MaxFieldLen)
                throw new XchkFormatException($"Record field length {len} exceeds maximum {MaxFieldLen}.");
            if (len == 0u)
                return Array.Empty<byte>();
            byte[] buf = new byte[len];
            ReadExact(buf);
            return buf;
        }

        private void ReadExact(Span<byte> dst)
        {
            int offset = 0;
            while (offset < dst.Length)
            {
                int n = _stream.Read(dst.Slice(offset));
                if (n == 0)
                    throw new XchkFormatException("Truncated XCHK dump (unexpected EOF).");
                offset += n;
            }
        }

        public void Dispose()
        {
            if (!_leaveOpen)
                _stream.Dispose();
        }
    }

    internal sealed class ByteBuilder
    {
        private byte[] _buf;
        private int _len;

        public ByteBuilder(int initialCapacity = 4096)
        {
            _buf = new byte[initialCapacity];
            _len = 0;
        }

        public int Length => _len;

        public byte[] Buffer => _buf;

        public ReadOnlySpan<byte> WrittenSpan => _buf.AsSpan(0, _len);

        public void Reset() => _len = 0;

        private void EnsureCapacity(int add)
        {
            int needed = _len + add;
            if (needed <= _buf.Length)
                return;
            int newCap = _buf.Length * 2;
            while (newCap < needed)
                newCap *= 2;
            Array.Resize(ref _buf, newCap);
        }

        public void WriteU8(byte v)
        {
            EnsureCapacity(1);
            _buf[_len++] = v;
        }

        public void WriteBool(bool v) => WriteU8(v ? (byte)1 : (byte)0);

        public void WriteU16(ushort v)
        {
            EnsureCapacity(2);
            BinaryPrimitives.WriteUInt16LittleEndian(_buf.AsSpan(_len, 2), v);
            _len += 2;
        }

        public void WriteU32(uint v)
        {
            EnsureCapacity(4);
            BinaryPrimitives.WriteUInt32LittleEndian(_buf.AsSpan(_len, 4), v);
            _len += 4;
        }

        public void WriteI32(int v)
        {
            EnsureCapacity(4);
            BinaryPrimitives.WriteInt32LittleEndian(_buf.AsSpan(_len, 4), v);
            _len += 4;
        }

        public void WriteU64(ulong v)
        {
            EnsureCapacity(8);
            BinaryPrimitives.WriteUInt64LittleEndian(_buf.AsSpan(_len, 8), v);
            _len += 8;
        }

        public void WriteDoubleBits(double d)
        {
            WriteU64(unchecked((ulong)BitConverter.DoubleToInt64Bits(d)));
        }

        public void WriteU128(Uint128 v)
        {
            EnsureCapacity(16);
            v.ToLeBytes(_buf.AsSpan(_len, 16));
            _len += 16;
        }

        public void WriteAstcBlock(in AstcBlock blk)
        {
            EnsureCapacity(16);
            blk.CopyTo(_buf.AsSpan(_len, 16));
            _len += 16;
        }

        public void WriteBytes(ReadOnlySpan<byte> data)
        {
            if (data.Length == 0)
                return;
            EnsureCapacity(data.Length);
            data.CopyTo(_buf.AsSpan(_len, data.Length));
            _len += data.Length;
        }

        public void WriteZeros(int count)
        {
            if (count <= 0)
                return;
            EnsureCapacity(count);
            _buf.AsSpan(_len, count).Clear();
            _len += count;
        }

        public void WriteAscii(string s)
        {
            EnsureCapacity(s.Length);
            int written = Encoding.ASCII.GetBytes(s, _buf.AsSpan(_len, s.Length));
            _len += written;
        }

        public void WriteLogBlock(LogAstcBlock l)
        {
            WriteBool(l.ErrorFlag);
            WriteBool(l.SolidColorFlagLdr);
            WriteBool(l.SolidColorFlagHdr);
            WriteU8(l.UserMode);
            WriteU8(l.GridWidth);
            WriteU8(l.GridHeight);
            WriteBool(l.DualPlane);
            WriteU8(l.WeightIseRange);
            WriteU8(l.EndpointIseRange);
            WriteU8(l.ColorComponentSelector);
            WriteU8(l.NumPartitions);
            WriteBool(l.UsesSuboptimalCemEncoding);
            WriteU16(l.PartitionId);
            WriteBytes(l.ColorEndpointModes);
            if (l.IsSolid)
            {
                for (int c = 0; c < 4; c++)
                    WriteU16(l.SolidColor[c]);
            }
            else
            {
                WriteBytes(l.Weights);
            }
            WriteBytes(l.Endpoints);
        }

        public static int ReadLogBlock(ReadOnlySpan<byte> src, LogAstcBlock l)
        {
            l.Clear();
            l.ErrorFlag = src[0] != 0;
            l.SolidColorFlagLdr = src[1] != 0;
            l.SolidColorFlagHdr = src[2] != 0;
            l.UserMode = src[3];
            l.GridWidth = src[4];
            l.GridHeight = src[5];
            l.DualPlane = src[6] != 0;
            l.WeightIseRange = src[7];
            l.EndpointIseRange = src[8];
            l.ColorComponentSelector = src[9];
            l.NumPartitions = src[10];
            l.UsesSuboptimalCemEncoding = src[11] != 0;
            l.PartitionId = BinaryPrimitives.ReadUInt16LittleEndian(src.Slice(12, 2));
            src.Slice(14, 4).CopyTo(l.ColorEndpointModes);
            int ofs = 18;
            if (l.IsSolid)
            {
                for (int c = 0; c < 4; c++)
                {
                    l.SolidColor[c] = BinaryPrimitives.ReadUInt16LittleEndian(src.Slice(ofs, 2));
                    ofs += 2;
                }
            }
            else
            {
                src.Slice(ofs, 64).CopyTo(l.Weights);
                ofs += 64;
            }
            src.Slice(ofs, 18).CopyTo(l.Endpoints);
            ofs += 18;
            return ofs;
        }

        public static uint Crc32(ReadOnlySpan<byte> data)
        {
            unchecked
            {
                uint crc = ~0u;
                for (int i = 0; i < data.Length; i++)
                {
                    crc ^= data[i];
                    for (int k = 0; k < 8; k++)
                        crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
                }
                return ~crc;
            }
        }
    }
}
