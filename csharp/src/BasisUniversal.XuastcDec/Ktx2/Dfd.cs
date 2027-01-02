// Dfd.cs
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

// Rust: rust/xuastc-dec/src/ktx2/dfd.rs

using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.Diagnostics;

namespace BasisUniversal.XuastcDec.Ktx2
{
    /// <summary>
    /// One sample of the basic descriptor block (16 bytes; Khronos Data Format 1.3 section 5.6).
    /// Rust: <c>xuastc_dec::ktx2::DfdSample</c>
    /// </summary>
    public readonly struct DfdSample : IEquatable<DfdSample>
    {
        /// <summary><c>bitOffset</c> (bits 0-15 of the sample's word 0).</summary>
        public ushort BitOffset { get; }

        /// <summary><c>bitLength</c> as stored (bits 16-23), i.e. the number of bits minus 1 (127 for XUASTC: 128 bits).</summary>
        public byte BitLengthMinus1 { get; }

        /// <summary>The whole <c>channelType</c> byte (bits 24-31): channel id in the low 4 bits, qualifiers in the high 4 bits.</summary>
        public byte ChannelType { get; }

        /// <summary><c>samplePosition0</c> (word 1 byte 0).</summary>
        public byte SamplePosition0 { get; }

        /// <summary><c>samplePosition1</c> (word 1 byte 1).</summary>
        public byte SamplePosition1 { get; }

        /// <summary><c>samplePosition2</c> (word 1 byte 2).</summary>
        public byte SamplePosition2 { get; }

        /// <summary><c>samplePosition3</c> (word 1 byte 3).</summary>
        public byte SamplePosition3 { get; }

        /// <summary><c>sampleLower</c> (word 2).</summary>
        public uint SampleLower { get; }

        /// <summary><c>sampleUpper</c> (word 3).</summary>
        public uint SampleUpper { get; }

        /// <summary>Initializes a <see cref="DfdSample"/>.</summary>
        public DfdSample(
            ushort bitOffset,
            byte bitLengthMinus1,
            byte channelType,
            byte samplePosition0,
            byte samplePosition1,
            byte samplePosition2,
            byte samplePosition3,
            uint sampleLower,
            uint sampleUpper)
        {
            BitOffset = bitOffset;
            BitLengthMinus1 = bitLengthMinus1;
            ChannelType = channelType;
            SamplePosition0 = samplePosition0;
            SamplePosition1 = samplePosition1;
            SamplePosition2 = samplePosition2;
            SamplePosition3 = samplePosition3;
            SampleLower = sampleLower;
            SampleUpper = sampleUpper;
        }

        /// <summary>The channel id (low 4 bits of <see cref="ChannelType"/>). C++: <c>(sample_word &gt;&gt; 24) &amp; 15</c>.</summary>
        public byte ChannelId => (byte)(ChannelType & 0x0Fu);

        /// <summary>The qualifier bits (high 4 bits of <see cref="ChannelType"/>: 0x10 linear, 0x20 exponent, 0x40 signed, 0x80 float).</summary>
        public byte Qualifiers => (byte)(ChannelType & 0xF0u);

        /// <summary>Number of bits (<c>BitLengthMinus1 + 1</c>).</summary>
        public uint BitLength => (uint)BitLengthMinus1 + 1u;

        /// <summary>Packed little-endian word 1 (<c>samplePosition0..3</c>).</summary>
        public uint SamplePositionsWord =>
            (uint)SamplePosition0
            | ((uint)SamplePosition1 << 8)
            | ((uint)SamplePosition2 << 16)
            | ((uint)SamplePosition3 << 24);

        /// <summary>Returns <c>samplePosition0..3</c> as a 4-byte array.</summary>
        public byte[] GetSamplePositions() =>
            new[] { SamplePosition0, SamplePosition1, SamplePosition2, SamplePosition3 };

        internal static bool TryRead(ReadOnlySpan<byte> bytes, int wordIndex, out DfdSample sample)
        {
            if (wordIndex < 0 || wordIndex > (int.MaxValue / 4) - 4)
            {
                sample = default;
                return false;
            }
            int byteOffset = wordIndex * 4;
            if (byteOffset + 16 > bytes.Length)
            {
                sample = default;
                return false;
            }

            uint w0 = BinaryPrimitives.ReadUInt32LittleEndian(bytes.Slice(byteOffset, 4));
            uint w1 = BinaryPrimitives.ReadUInt32LittleEndian(bytes.Slice(byteOffset + 4, 4));
            uint lower = BinaryPrimitives.ReadUInt32LittleEndian(bytes.Slice(byteOffset + 8, 4));
            uint upper = BinaryPrimitives.ReadUInt32LittleEndian(bytes.Slice(byteOffset + 12, 4));

            sample = new DfdSample(
                bitOffset: unchecked((ushort)(w0 & 0xFFFFu)),
                bitLengthMinus1: unchecked((byte)((w0 >> 16) & 0xFFu)),
                channelType: unchecked((byte)((w0 >> 24) & 0xFFu)),
                samplePosition0: unchecked((byte)(w1 & 0xFFu)),
                samplePosition1: unchecked((byte)((w1 >> 8) & 0xFFu)),
                samplePosition2: unchecked((byte)((w1 >> 16) & 0xFFu)),
                samplePosition3: unchecked((byte)((w1 >> 24) & 0xFFu)),
                sampleLower: lower,
                sampleUpper: upper);
            return true;
        }

        /// <inheritdoc />
        public bool Equals(DfdSample other) =>
            BitOffset == other.BitOffset
            && BitLengthMinus1 == other.BitLengthMinus1
            && ChannelType == other.ChannelType
            && SamplePosition0 == other.SamplePosition0
            && SamplePosition1 == other.SamplePosition1
            && SamplePosition2 == other.SamplePosition2
            && SamplePosition3 == other.SamplePosition3
            && SampleLower == other.SampleLower
            && SampleUpper == other.SampleUpper;

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is DfdSample other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode() =>
            HashCode.Combine(BitOffset, BitLengthMinus1, ChannelType, SamplePositionsWord, SampleLower, SampleUpper);

        /// <summary>Value equality.</summary>
        public static bool operator ==(DfdSample left, DfdSample right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(DfdSample left, DfdSample right) => !left.Equals(right);
    }

    /// <summary>
    /// A zero-copy view of the DFD bytes (<c>dfdByteLength</c> bytes at <c>dfdByteOffset</c>).
    /// <see cref="Ktx2.TryParse(ReadOnlyMemory{byte}, out Ktx2?, out Ktx2Error)"/> guarantees 44 or 60 bytes, so every fixed field is present.
    /// Rust: <c>xuastc_dec::ktx2::Dfd</c>
    /// </summary>
    public readonly struct Dfd
    {
        /// <summary>DFD size of a one-sample basic descriptor: 4 (<c>dfdTotalSize</c>) + 24 + 16. C++: <c>KTX2_DFD_MINIMUM_SIZE</c>.</summary>
        public const uint SizeOneSample = 44u;

        /// <summary>DFD size of a two-sample basic descriptor, accepted by the C++ for any model. C++: <c>KTX2_DFD_MAXIMUM_SIZE</c>.</summary>
        public const uint SizeTwoSamples = 60u;

        private readonly ReadOnlyMemory<byte> _bytes;

        internal Dfd(ReadOnlyMemory<byte> bytes)
        {
            Debug.Assert(bytes.Length == (int)SizeOneSample || bytes.Length == (int)SizeTwoSamples);
            _bytes = bytes;
        }

        private uint Word(int i)
        {
            ReadOnlySpan<byte> s = _bytes.Span;
            if (i < 0 || i > (s.Length - 4) / 4)
            {
                return 0u;
            }
            return BinaryPrimitives.ReadUInt32LittleEndian(s.Slice(i * 4, 4));
        }

        private byte ByteAt(int ofs)
        {
            ReadOnlySpan<byte> s = _bytes.Span;
            return (uint)ofs < (uint)s.Length ? s[ofs] : (byte)0;
        }

        /// <summary>The raw DFD bytes (exact file bytes). C++: <c>get_dfd</c>.</summary>
        public ReadOnlyMemory<byte> Bytes => _bytes;

        /// <summary>Zero-copy span over the raw DFD bytes.</summary>
        public ReadOnlySpan<byte> Span => _bytes.Span;

        /// <summary>Word 0: <c>dfdTotalSize</c> (== <c>dfdByteLength</c>, checked by the parser).</summary>
        public uint TotalSize => Word(0);

        /// <summary><c>vendorId</c> (word 1 bits 0-16; 0 = Khronos).</summary>
        public uint VendorId => Word(1) & 0x1FFFFu;

        /// <summary><c>descriptorType</c> (word 1 bits 17-31; 0 = basic format).</summary>
        public uint DescriptorType => Word(1) >> 17;

        /// <summary><c>versionNumber</c> (word 2 bits 0-15; 2 = KDF 1.3).</summary>
        public uint VersionNumber => Word(2) & 0xFFFFu;

        /// <summary><c>descriptorBlockSize</c> (word 2 bits 16-31; 24 + 16 * samples).</summary>
        public uint DescriptorBlockSize => Word(2) >> 16;

        /// <summary><c>colorModel</c> (169 for XUASTC LDR). C++: <c>get_dfd_color_model</c>.</summary>
        public byte ColorModel => ByteAt(12);

        /// <summary><c>colorPrimaries</c>, raw and unvalidated (1 = BT709/sRGB, 4 = BT2020, ...). C++: <c>get_dfd_color_primaries</c>.</summary>
        public byte ColorPrimaries => ByteAt(13);

        /// <summary><c>transferFunction</c> (1 = linear, 2 = sRGB; checked by the parser). C++: <c>get_dfd_transfer_func</c>.</summary>
        public byte TransferFunction => ByteAt(14);

        /// <summary><c>flags</c> (bit 0 = <c>KHR_DF_FLAG_ALPHA_PREMULTIPLIED</c>). C++: <c>get_dfd_flags</c>.</summary>
        public byte Flags => ByteAt(15);

        /// <summary><c>texelBlockDimension0..3</c> as stored (minus 1).</summary>
        public byte[] TexelBlockDimensionsMinus1() =>
            new[] { ByteAt(16), ByteAt(17), ByteAt(18), ByteAt(19) };

        /// <summary><c>texelBlockDimension0..3 + 1</c> (the block width, height, depth, 4th dimension).</summary>
        public uint[] TexelBlockDimensions() =>
            new[]
            {
                (uint)ByteAt(16) + 1u,
                (uint)ByteAt(17) + 1u,
                (uint)ByteAt(18) + 1u,
                (uint)ByteAt(19) + 1u,
            };

        internal (uint Width, uint Height) BlockDimensions2D => ((uint)ByteAt(16) + 1u, (uint)ByteAt(17) + 1u);

        /// <summary><c>bytesPlane0..7</c> (16, 0, ... for XUASTC; legacy v2.0 files have <c>bytesPlane0 == 0</c>).</summary>
        public byte[] BytesPlanes()
        {
            byte[] planes = new byte[8];
            for (int i = 0; i < 8; i++)
            {
                planes[i] = ByteAt(20 + i);
            }
            return planes;
        }

        /// <summary>
        /// Number of samples the DFD bytes hold: 1 (44 bytes) or 2 (60 bytes). Derived from the length, not from
        /// <see cref="DescriptorBlockSize"/>.
        /// </summary>
        public int SampleCount => _bytes.Length >= 28 ? (_bytes.Length - 28) / 16 : 0;

        /// <summary>Reads sample <paramref name="index"/> (0-based).</summary>
        public bool TryGetSample(int index, out DfdSample sample)
        {
            if (index < 0 || index >= SampleCount)
            {
                sample = default;
                return false;
            }
            return DfdSample.TryRead(_bytes.Span, index * 4 + 7, out sample);
        }

        /// <summary>Sample <paramref name="index"/> (0-based), or <c>null</c> past <see cref="SampleCount"/>.</summary>
        public DfdSample? Sample(int index) => TryGetSample(index, out DfdSample s) ? s : (DfdSample?)null;

        /// <summary>All samples, in order.</summary>
        public IEnumerable<DfdSample> Samples()
        {
            int count = SampleCount;
            for (int i = 0; i < count; i++)
            {
                if (TryGetSample(i, out DfdSample s))
                {
                    yield return s;
                }
            }
        }

        /// <summary>
        /// Adds the "odd DFD value" warnings (S8-S11, Q4). The parser has already validated what the C++
        /// validates (length, total size, basic block header, transfer function, model, block size).
        /// </summary>
        internal void CollectWarnings(ParseState st, bool legacyScheme)
        {
            if ((Flags & 0xFEu) != 0u)
            {
                st.Warn(Ktx2Warning.DfdUnusualValue(DfdField.Flags, Flags));
            }
            if (ColorPrimaries > 11)
            {
                st.Warn(Ktx2Warning.DfdUnusualValue(DfdField.ColorPrimaries, ColorPrimaries));
            }
            byte d2 = ByteAt(18);
            byte d3 = ByteAt(19);
            if (d2 != 0)
            {
                st.Warn(Ktx2Warning.DfdUnusualValue(DfdField.TexelBlockDimension2, d2));
            }
            if (d3 != 0)
            {
                st.Warn(Ktx2Warning.DfdUnusualValue(DfdField.TexelBlockDimension3, d3));
            }
            byte p0 = ByteAt(20);
            if (p0 != 16 && !(legacyScheme && p0 == 0))
            {
                st.Warn(Ktx2Warning.DfdUnusualValue(DfdField.BytesPlane0, p0));
            }
            for (int i = 1; i < 8; i++)
            {
                byte p = ByteAt(20 + i);
                if (p != 0)
                {
                    st.Warn(Ktx2Warning.DfdUnusualValue(DfdField.BytesPlaneOther, p));
                    break;
                }
            }
            if (TryGetSample(0, out DfdSample s))
            {
                if (s.BitOffset != 0)
                {
                    st.Warn(Ktx2Warning.DfdUnusualValue(DfdField.SampleBitOffset, s.BitOffset));
                }
                if (s.BitLengthMinus1 != 127)
                {
                    st.Warn(Ktx2Warning.DfdUnusualValue(DfdField.SampleBitLength, s.BitLengthMinus1));
                }
                if (s.ChannelId != 0 && s.ChannelId != 3)
                {
                    st.Warn(Ktx2Warning.DfdUnusualValue(DfdField.SampleChannelId, s.ChannelId));
                }
                if (s.Qualifiers != 0)
                {
                    st.Warn(Ktx2Warning.DfdUnusualValue(DfdField.SampleQualifiers, s.Qualifiers));
                }
                if (s.SamplePositionsWord != 0u)
                {
                    st.Warn(Ktx2Warning.DfdUnusualValue(DfdField.SamplePosition, s.SamplePositionsWord));
                }
                if (s.SampleLower != 0u)
                {
                    st.Warn(Ktx2Warning.DfdUnusualValue(DfdField.SampleLower, s.SampleLower));
                }
                if (s.SampleUpper != 0xFFFF_FFFFu)
                {
                    st.Warn(Ktx2Warning.DfdUnusualValue(DfdField.SampleUpper, s.SampleUpper));
                }
            }
            if (SampleCount > 1)
            {
                st.Warn(Ktx2Warning.DfdTwoSamples());
            }
        }

        /// <summary>
        /// The name of a UASTC/XUASTC DFD channel id, or <c>"?"</c>.
        /// C++: <c>ktx2_get_uastc_df_channel_id_str</c>.
        /// </summary>
        public static string ChannelIdName(byte id)
        {
            return id switch
            {
                0 => "RGB",
                3 => "RGBA",
                4 => "RRR",
                5 => "RRRG",
                6 => "RG",
                _ => "?",
            };
        }

        /// <summary>
        /// The name of a DFD <c>colorPrimaries</c> value, or <c>"?"</c>.
        /// C++: <c>ktx2_get_df_color_primaries_str</c>.
        /// </summary>
        public static string ColorPrimariesName(byte p)
        {
            return p switch
            {
                0 => "UNSPECIFIED",
                1 => "BT709",
                2 => "EBU",
                3 => "SMPTE",
                4 => "BT2020",
                5 => "CIEXYZ",
                6 => "ACES",
                7 => "ACESCC",
                8 => "NTSC1953",
                9 => "PAL525",
                10 => "DISPLAYP3",
                11 => "ADOBERGB",
                _ => "?",
            };
        }
    }
}
