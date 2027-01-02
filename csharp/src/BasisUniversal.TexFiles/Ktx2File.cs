// Ktx2File.cs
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

// Rust: rust/tex-files/src/ktx2.rs

using System;
using System.Buffers.Binary;
using System.Diagnostics;
using System.Text;

namespace BasisUniversal.TexFiles
{
    /// <summary>
    /// The block formats supported by <see cref="Ktx2File"/>.
    /// Rust: <c>tex_files::ktx2::Ktx2BlockFormat</c>
    /// </summary>
    public enum Ktx2BlockFormat
    {
        /// <summary>BC7 (<c>VK_FORMAT_BC7_*_BLOCK</c>).</summary>
        Bc7 = 0,
        /// <summary>ASTC LDR 4x4 (<c>VK_FORMAT_ASTC_4x4_*_BLOCK</c>).</summary>
        Astc4x4 = 1,
    }

    /// <summary>
    /// Uncompressed <c>.ktx2</c> writer for one 2D level of BC7 or ASTC LDR 4x4 blocks:
    /// byte-for-byte compatible with <c>basisu_pack -ktx2_no_zstandard</c>.
    /// Rust: <c>tex_files::ktx2</c>
    /// </summary>
    public static class Ktx2File
    {
        private static readonly byte[] s_identifier =
        {
            0xAB, 0x4B, 0x54, 0x58, 0x20, 0x32, 0x30, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A,
        };

        private static readonly byte[] s_keyOrientation = Encoding.ASCII.GetBytes("KTXorientation");
        private static readonly byte[] s_valOrientation = Encoding.ASCII.GetBytes("ru\0");
        private static readonly byte[] s_keyWriter = Encoding.ASCII.GetBytes("KTXwriter");

        /// <summary>The 12-byte KTX2 file identifier.</summary>
        public static ReadOnlySpan<byte> Identifier => s_identifier;

        private const int BLOCK_BYTES = 16;
        private const int DFD_SIZE = 44;

        /// <summary>Returns the Vulkan format enum value for <paramref name="format"/> and <paramref name="srgb"/>.</summary>
        public static uint VkFormat(Ktx2BlockFormat format, bool srgb)
        {
            switch (format)
            {
                case Ktx2BlockFormat.Bc7:
                    return srgb ? 146u : 145u;
                case Ktx2BlockFormat.Astc4x4:
                    return srgb ? 158u : 157u;
                default:
                    throw new ArgumentOutOfRangeException(nameof(format), format, "Unsupported KTX2 block format");
            }
        }

        private static uint ColorModel(Ktx2BlockFormat format)
        {
            switch (format)
            {
                case Ktx2BlockFormat.Bc7:
                    return 134u; // KHR_DF_MODEL_BC7
                case Ktx2BlockFormat.Astc4x4:
                    return 162u; // KHR_DF_MODEL_ASTC
                default:
                    throw new ArgumentOutOfRangeException(nameof(format), format, "Unsupported KTX2 block format");
            }
        }

        /// <summary>
        /// Builds the 44-byte KTX2 Data Format Descriptor.
        /// <paramref name="hasAlpha"/> only affects <see cref="Ktx2BlockFormat.Astc4x4"/> (sets channel id 3, matching <c>basisu_pack</c>).
        /// Rust: <c>tex_files::ktx2::dfd</c>
        /// </summary>
        public static byte[] BuildDfd(Ktx2BlockFormat format, bool srgb, bool hasAlpha)
        {
            const uint numSamples = 1u;
            uint channel = (hasAlpha && format == Ktx2BlockFormat.Astc4x4) ? 3u : 0u;
            uint blockSize = 24u + 16u * numSamples; // 40
            uint transfer = srgb ? 2u : 1u;
            const uint primaries = 1u; // BT709

            byte[] dfd = new byte[DFD_SIZE];
            BinaryPrimitives.WriteUInt32LittleEndian(dfd.AsSpan(0, 4), 4u + blockSize);
            BinaryPrimitives.WriteUInt32LittleEndian(dfd.AsSpan(4, 4), 0u);
            BinaryPrimitives.WriteUInt32LittleEndian(dfd.AsSpan(8, 4), 2u | (blockSize << 16));
            BinaryPrimitives.WriteUInt32LittleEndian(dfd.AsSpan(12, 4), ColorModel(format) | (primaries << 8) | (transfer << 16));
            BinaryPrimitives.WriteUInt32LittleEndian(dfd.AsSpan(16, 4), 3u | (3u << 8)); // 4x4x1x1 (minus 1)
            BinaryPrimitives.WriteUInt32LittleEndian(dfd.AsSpan(20, 4), 16u);            // bytesPlane0..3
            BinaryPrimitives.WriteUInt32LittleEndian(dfd.AsSpan(24, 4), 0u);             // bytesPlane4..7
            BinaryPrimitives.WriteUInt32LittleEndian(dfd.AsSpan(28, 4), (127u << 16) | (channel << 24));
            BinaryPrimitives.WriteUInt32LittleEndian(dfd.AsSpan(32, 4), 0u);             // samplePosition0..3
            BinaryPrimitives.WriteUInt32LittleEndian(dfd.AsSpan(36, 4), 0u);             // sampleLower
            BinaryPrimitives.WriteUInt32LittleEndian(dfd.AsSpan(40, 4), 0xFFFF_FFFFu);   // sampleUpper
            return dfd;
        }

        private static bool TryBuildKeyValueData(string writer, bool yFlipped, out byte[] kvd, out TexWriteError error)
        {
            kvd = Array.Empty<byte>();
            error = TexWriteError.Ok;

            if (writer is null)
                writer = string.Empty;

            byte[] writerUtf8 = Encoding.UTF8.GetBytes(writer);
            for (int i = 0; i < writerUtf8.Length; i++)
            {
                if (writerUtf8[i] == 0)
                {
                    error = TexWriteError.WriterContainsNul();
                    return false;
                }
            }

            // Keys sorted lexicographically by UTF-8 bytes: "KTXorientation" < "KTXwriter".
            long totalLen = 0L;
            int oriPayloadLen = 0;
            int oriPaddedLen = 0;
            if (yFlipped)
            {
                oriPayloadLen = s_keyOrientation.Length + 1 + s_valOrientation.Length; // 14 + 1 + 3 = 18
                oriPaddedLen = (oriPayloadLen + 3) & ~3;                                // 20
                totalLen += 4L + oriPaddedLen;
            }

            long writerPayloadLenL = (long)s_keyWriter.Length + 1L + (long)writerUtf8.Length + 1L;
            if (writerPayloadLenL > int.MaxValue - 3)
            {
                error = TexWriteError.TooLarge();
                return false;
            }
            int writerPayloadLen = (int)writerPayloadLenL;
            int writerPaddedLen = (writerPayloadLen + 3) & ~3;
            totalLen += 4L + writerPaddedLen;

            if (totalLen > int.MaxValue)
            {
                error = TexWriteError.TooLarge();
                return false;
            }

            byte[] buf;
            try
            {
                buf = new byte[(int)totalLen];
            }
            catch (OutOfMemoryException)
            {
                error = TexWriteError.OutOfMemory();
                return false;
            }

            int pos = 0;
            if (yFlipped)
            {
                BinaryPrimitives.WriteUInt32LittleEndian(buf.AsSpan(pos, 4), (uint)oriPayloadLen);
                pos += 4;
                Buffer.BlockCopy(s_keyOrientation, 0, buf, pos, s_keyOrientation.Length);
                pos += s_keyOrientation.Length;
                buf[pos++] = 0;
                Buffer.BlockCopy(s_valOrientation, 0, buf, pos, s_valOrientation.Length);
                pos += s_valOrientation.Length;
                // Remaining padding bytes are already zero-initialized.
                pos += oriPaddedLen - oriPayloadLen;
            }

            BinaryPrimitives.WriteUInt32LittleEndian(buf.AsSpan(pos, 4), (uint)writerPayloadLen);
            pos += 4;
            Buffer.BlockCopy(s_keyWriter, 0, buf, pos, s_keyWriter.Length);
            pos += s_keyWriter.Length;
            buf[pos++] = 0;
            Buffer.BlockCopy(writerUtf8, 0, buf, pos, writerUtf8.Length);
            pos += writerUtf8.Length;
            buf[pos++] = 0;
            pos += writerPaddedLen - writerPayloadLen;

            Debug.Assert(pos == buf.Length);
            kvd = buf;
            return true;
        }

        /// <summary>
        /// Builds a complete uncompressed <c>.ktx2</c> file holding one 2D level of <paramref name="format"/> blocks.
        /// Rust: <c>tex_files::ktx2::ktx2_file</c>
        /// </summary>
        public static bool TryWriteKtx2(
            Ktx2BlockFormat format,
            uint width,
            uint height,
            bool srgb,
            bool hasAlpha,
            bool yFlipped,
            string writer,
            ReadOnlySpan<byte> blocks,
            out byte[] ktx2,
            out TexWriteError error)
        {
            ktx2 = Array.Empty<byte>();
            if (!DdsFile.CheckBlocks4x4(width, height, blocks.Length, out error))
                return false;

            if (!TryBuildKeyValueData(writer, yFlipped, out byte[] kvd, out error))
                return false;

            byte[] dfd = BuildDfd(format, srgb, hasAlpha);

            const uint dfdOfs = 48u + 32u + 24u; // 104
            uint dfdLen = (uint)dfd.Length;       // 44
            uint kvdOfs = dfdOfs + dfdLen;        // 148
            uint kvdLen = (uint)kvd.Length;

            long dataStart = (long)kvdOfs + (long)kvdLen;
            long levelOfs = (dataStart + (BLOCK_BYTES - 1L)) & ~(long)(BLOCK_BYTES - 1L);
            long totalFileLen = levelOfs + blocks.Length;
            if (levelOfs > int.MaxValue || totalFileLen > int.MaxValue)
            {
                error = TexWriteError.TooLarge();
                return false;
            }

            byte[] outBuf;
            try
            {
                outBuf = new byte[(int)totalFileLen];
            }
            catch (OutOfMemoryException)
            {
                error = TexWriteError.OutOfMemory();
                return false;
            }

            Span<byte> span = outBuf.AsSpan();
            s_identifier.CopyTo(span.Slice(0, 12));
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(12, 4), VkFormat(format, srgb));
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(16, 4), 1u);       // typeSize
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(20, 4), width);
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(24, 4), height);
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(28, 4), 0u);       // pixelDepth
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(32, 4), 0u);       // layerCount
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(36, 4), 1u);       // faceCount
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(40, 4), 1u);       // levelCount
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(44, 4), 0u);       // supercompressionScheme
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(48, 4), dfdOfs);
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(52, 4), dfdLen);
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(56, 4), kvdOfs);
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(60, 4), kvdLen);
            BinaryPrimitives.WriteUInt64LittleEndian(span.Slice(64, 8), 0ul);      // sgdByteOffset
            BinaryPrimitives.WriteUInt64LittleEndian(span.Slice(72, 8), 0ul);      // sgdByteLength
            BinaryPrimitives.WriteUInt64LittleEndian(span.Slice(80, 8), (ulong)levelOfs);
            BinaryPrimitives.WriteUInt64LittleEndian(span.Slice(88, 8), (ulong)blocks.Length); // byteLength
            BinaryPrimitives.WriteUInt64LittleEndian(span.Slice(96, 8), (ulong)blocks.Length); // uncompressedByteLength

            Buffer.BlockCopy(dfd, 0, outBuf, (int)dfdOfs, dfd.Length);
            Buffer.BlockCopy(kvd, 0, outBuf, (int)kvdOfs, kvd.Length);
            // Padding between kvd end and levelOfs is already zero-initialized.
            blocks.CopyTo(span.Slice((int)levelOfs));

            ktx2 = outBuf;
            error = TexWriteError.Ok;
            return true;
        }
    }
}
