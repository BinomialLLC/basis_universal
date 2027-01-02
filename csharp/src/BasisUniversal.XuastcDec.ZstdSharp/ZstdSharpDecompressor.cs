// ZstdSharpDecompressor.cs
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

// Rust: rust/xuastc-dec/src/xuastc/zstd.rs (adapter over public MIT ZstdSharp.Port NuGet API)

using System;
using System.Buffers;
using System.Buffers.Binary;
using System.IO;
using ZstdSharp;
using ZstdSharp.Unsafe;

namespace BasisUniversal.XuastcDec.ZstdSharp
{
    /// <summary>
    /// Thread-safe, pure-managed <see cref="IZstdDecompressor"/> backed by the MIT-licensed
    /// <c>ZstdSharp.Port</c> NuGet package.
    /// <para>
    /// Never shares mutable decoder state across threads; safe to pass <see cref="Instance"/> to
    /// concurrent decode calls.
    /// </para>
    /// <para>
    /// Uses normative RFC 8878 §3.1.1 / §3.1.2 frame header and block framing rules to inspect per-frame
    /// window bounds and frame 0's declared content size (matching C++ <c>ZSTD_getFrameContentSize</c> +
    /// <c>ZSTD_decompress</c> parity: frame 0 must declare a content size unless skippable, and the total
    /// decompressed output across all frames in the stream must match frame 0's declared size exactly) in O(1)
    /// per frame before delegating decompression, content-size verification, and checksum validation to
    /// <see cref="DecompressionStream"/> with <c>ZSTD_d_windowLogMax = 27</c> (128 MiB).
    /// </para>
    /// </summary>
    public sealed class ZstdSharpDecompressor : IZstdDecompressor
    {
        /// <summary>Shared thread-safe singleton instance.</summary>
        public static readonly ZstdSharpDecompressor Instance = new ZstdSharpDecompressor();

        // Normative RFC 8878 §3.1.1 & §3.1.2 frame magic numbers (little-endian).
        private const uint ZSTD_MAGIC_NUMBER = 0xFD2F_B528u;
        private const uint ZSTD_SKIPPABLE_MAGIC_MASK = 0xFFFF_FFF0u;
        private const uint ZSTD_SKIPPABLE_MAGIC_BASE = 0x184D_2A50u;

        // Normative RFC 8878 §3.1.1.1.2 / libzstd default window limit: 2^27 = 128 MiB.
        private const int MAX_WINDOW_LOG = 27;
        private const ulong MAX_WINDOW_SIZE = 1ul << MAX_WINDOW_LOG;

        private const int ReadChunkBytes = 16384;
        private const int MaxInitialCapacity = 1 << 20;

        /// <summary>Creates a new stateless <see cref="ZstdSharpDecompressor"/>.</summary>
        public ZstdSharpDecompressor()
        {
        }

        private readonly struct ParsedFrameHeader
        {
            public readonly bool IsSkippable;
            public readonly bool SingleSegment;
            public readonly bool HasFcs;
            public readonly ulong DeclaredSize;
            public readonly bool HasChecksum;
            public readonly int FcsOffset;
            public readonly int FcsSize;
            public readonly int HeaderLen;
            public readonly uint SkippablePayloadLen;

            public ParsedFrameHeader(
                bool isSkippable,
                bool singleSegment,
                bool hasFcs,
                ulong declaredSize,
                bool hasChecksum,
                int fcsOffset,
                int fcsSize,
                int headerLen,
                uint skippablePayloadLen)
            {
                IsSkippable = isSkippable;
                SingleSegment = singleSegment;
                HasFcs = hasFcs;
                DeclaredSize = declaredSize;
                HasChecksum = hasChecksum;
                FcsOffset = fcsOffset;
                FcsSize = fcsSize;
                HeaderLen = headerLen;
                SkippablePayloadLen = skippablePayloadLen;
            }
        }

        // Normative RFC 8878 §3.1.1 / §3.1.2 frame header parser.
        private static bool TryParseFrameHeader(
            ReadOnlySpan<byte> src,
            out ParsedFrameHeader header,
            out ZstdError error)
        {
            header = default;
            error = ZstdError.Ok;

            if (src.Length < 4)
            {
                error = ZstdError.Decode("truncated Zstd frame header");
                return false;
            }

            uint magic = BinaryPrimitives.ReadUInt32LittleEndian(src);

            // RFC 8878 §3.1.2: Skippable frame (magic 0x184D2A50..=0x184D2A5F + 4-byte Frame_Size).
            if ((magic & ZSTD_SKIPPABLE_MAGIC_MASK) == ZSTD_SKIPPABLE_MAGIC_BASE)
            {
                if (src.Length < 8)
                {
                    error = ZstdError.Decode("truncated Zstd skippable frame header");
                    return false;
                }
                uint payloadLen = BinaryPrimitives.ReadUInt32LittleEndian(src.Slice(4, 4));
                header = new ParsedFrameHeader(
                    isSkippable: true,
                    singleSegment: false,
                    hasFcs: false,
                    declaredSize: 0ul,
                    hasChecksum: false,
                    fcsOffset: 0,
                    fcsSize: 0,
                    headerLen: 8,
                    skippablePayloadLen: payloadLen);
                return true;
            }

            // RFC 8878 §3.1.1: Zstandard frame (magic 0xFD2FB528).
            if (magic != ZSTD_MAGIC_NUMBER)
            {
                error = ZstdError.Decode("unknown Zstd frame descriptor");
                return false;
            }

            if (src.Length < 5)
            {
                error = ZstdError.Decode("truncated Zstd frame header");
                return false;
            }

            // RFC 8878 §3.1.1.1.1: Frame_Header_Descriptor bit layout.
            byte fhd = src[4];
            if ((fhd & 0x08) != 0)
            {
                error = ZstdError.Decode("reserved bit set in Zstd frame header");
                return false;
            }

            bool hasChecksum = (fhd & 0x04) != 0;
            bool singleSegment = (fhd & 0x20) != 0;
            int fcsFlag = fhd >> 6;
            int didFlag = fhd & 0x03;
            int didSize = didFlag == 3 ? 4 : didFlag;
            int fcsSize = fcsFlag == 0 ? (singleSegment ? 1 : 0) : (1 << fcsFlag);

            int ofs = 5;

            // RFC 8878 §3.1.1.1.2: Window_Descriptor (present iff !Single_Segment_Flag).
            // Validate window size <= 128 MiB BEFORE returning/checking Frame_Content_Size.
            if (!singleSegment)
            {
                if (src.Length < ofs + 1)
                {
                    error = ZstdError.Decode("truncated Zstd frame header");
                    return false;
                }
                byte wd = src[ofs++];
                int exponent = wd >> 3;
                int mantissa = wd & 0x07;
                int windowLog = 10 + exponent;
                ulong windowBase = 1ul << windowLog;
                ulong windowSize = windowBase + ((windowBase >> 3) * (ulong)mantissa);
                if (windowLog > MAX_WINDOW_LOG || windowSize > MAX_WINDOW_SIZE)
                {
                    error = ZstdError.Decode("Zstd window size too large");
                    return false;
                }
            }

            ofs += didSize;
            if (src.Length < ofs + fcsSize)
            {
                error = ZstdError.Decode("truncated Zstd frame header");
                return false;
            }

            // RFC 8878 §3.1.1.1.4: Frame_Content_Size decoding.
            bool hasFcs;
            ulong declaredSize;
            switch (fcsSize)
            {
                case 0:
                    hasFcs = false;
                    declaredSize = 0ul;
                    break;
                case 1:
                    hasFcs = true;
                    declaredSize = src[ofs];
                    break;
                case 2:
                    hasFcs = true;
                    declaredSize = (ulong)BinaryPrimitives.ReadUInt16LittleEndian(src.Slice(ofs, 2)) + 256ul;
                    break;
                case 4:
                    hasFcs = true;
                    declaredSize = BinaryPrimitives.ReadUInt32LittleEndian(src.Slice(ofs, 4));
                    break;
                case 8:
                    hasFcs = true;
                    declaredSize = BinaryPrimitives.ReadUInt64LittleEndian(src.Slice(ofs, 8));
                    break;
                default:
                    error = ZstdError.Decode("invalid Zstd frame content size field");
                    return false;
            }

            header = new ParsedFrameHeader(
                isSkippable: false,
                singleSegment: singleSegment,
                hasFcs: hasFcs,
                declaredSize: declaredSize,
                hasChecksum: hasChecksum,
                fcsOffset: ofs,
                fcsSize: fcsSize,
                headerLen: ofs + fcsSize,
                skippablePayloadLen: 0u);
            return true;
        }

        // Normative RFC 8878 §3.1.1.2 block-header walk to locate the exact compressed length of one Zstandard frame.
        private static bool TryFindZstdFrameEnd(
            ReadOnlySpan<byte> frameSrc,
            int headerLen,
            bool hasChecksum,
            out int frameLen,
            out ZstdError error)
        {
            frameLen = 0;
            error = ZstdError.Ok;

            int pos = headerLen;
            while (true)
            {
                if (pos + 3 > frameSrc.Length)
                {
                    error = ZstdError.Decode("truncated Zstd block header");
                    return false;
                }

                uint bh = (uint)frameSrc[pos]
                    | ((uint)frameSrc[pos + 1] << 8)
                    | ((uint)frameSrc[pos + 2] << 16);
                pos += 3;

                bool lastBlock = (bh & 1u) != 0u;
                uint blockType = (bh >> 1) & 3u;
                uint blockSize = bh >> 3;

                if (blockType == 3u)
                {
                    error = ZstdError.Decode("reserved Zstd block type");
                    return false;
                }

                // RFC 8878 §3.1.1.2: Raw (0) and Compressed (2) carry Block_Size bytes; RLE (1) carries 1 byte.
                long wireLen = blockType == 1u ? 1L : (long)blockSize;
                if ((long)pos + wireLen > frameSrc.Length)
                {
                    error = ZstdError.Decode("truncated Zstd block data");
                    return false;
                }

                pos += (int)wireLen;
                if (lastBlock)
                    break;
            }

            if (hasChecksum)
            {
                if (pos + 4 > frameSrc.Length)
                {
                    error = ZstdError.Decode("truncated Zstd content checksum");
                    return false;
                }
                pos += 4;
            }

            frameLen = pos;
            return true;
        }

        /// <inheritdoc />
        public bool TryGetDeclaredSize(ReadOnlySpan<byte> src, out ulong declaredSize, out ZstdError error)
        {
            declaredSize = 0ul;
            error = ZstdError.Ok;

            if (src.IsEmpty)
                return true;

            if (!TryParseFrameHeader(src, out ParsedFrameHeader header, out error))
                return false;

            // Match C++ ZSTD_getFrameContentSize() + xuastc_ldr_check_side_content_sizes():
            // skippable first frame yields 0; a standard frame without Frame_Content_Size
            // (ZSTD_CONTENTSIZE_UNKNOWN) is rejected.
            if (header.IsSkippable)
            {
                if (src.Length < 8 || 8ul + (ulong)header.SkippablePayloadLen > (ulong)(uint)src.Length)
                {
                    error = ZstdError.Decode("truncated Zstd skippable frame");
                    return false;
                }
                declaredSize = 0ul;
                return true;
            }

            if (!header.HasFcs)
            {
                error = ZstdError.Decode("Zstd frame content size is unknown");
                return false;
            }

            declaredSize = header.DeclaredSize;
            return true;
        }

        /// <inheritdoc />
        public bool TryDecompress(ReadOnlySpan<byte> src, int maxOutput, out byte[] decompressed, out ZstdError error)
        {
            decompressed = Array.Empty<byte>();
            error = ZstdError.Ok;

            if (maxOutput < 0)
            {
                error = ZstdError.OutputTooLarge(maxOutput);
                return false;
            }

            if (src.IsEmpty)
                return true;

            // Match C++ ZSTD_getFrameContentSize() + ZSTD_decompress():
            // Determine the exact expected total output size strictly from frame 0.
            // - Skippable frame 0 -> expectedTotal = 0.
            // - Standard frame 0 without FCS -> reject (ZSTD_CONTENTSIZE_UNKNOWN).
            // - Standard frame 0 with FCS = N -> expectedTotal = N (checked <= maxOutput upfront).
            // All frames in src are then decompressed and total output must equal expectedTotal exactly.
            if (!TryParseFrameHeader(src, out ParsedFrameHeader firstHdr, out error))
                return false;

            ulong expectedTotal;
            if (firstHdr.IsSkippable)
            {
                expectedTotal = 0ul;
            }
            else if (!firstHdr.HasFcs)
            {
                error = ZstdError.Decode("Zstd frame content size is unknown");
                return false;
            }
            else
            {
                expectedTotal = firstHdr.DeclaredSize;
            }

            if (expectedTotal > (ulong)maxOutput)
            {
                error = ZstdError.DeclaredSizeTooLarge(expectedTotal, (ulong)maxOutput);
                return false;
            }

            long expectedTotalI64 = (long)expectedTotal;
            byte[]? inputCopy = null;
            byte[]? chunk = null;
            MemoryStream? outputStream = null;

            try
            {
                int offset = 0;
                long totalOut = 0L;

                while (offset < src.Length)
                {
                    ReadOnlySpan<byte> remainingSrc = src.Slice(offset);
                    ParsedFrameHeader hdr;
                    if (offset == 0)
                    {
                        hdr = firstHdr;
                    }
                    else if (!TryParseFrameHeader(remainingSrc, out hdr, out error))
                    {
                        return false;
                    }

                    // RFC 8878 §3.1.2: skip skippable frames directly.
                    if (hdr.IsSkippable)
                    {
                        long skipTotal = (long)hdr.HeaderLen + hdr.SkippablePayloadLen;
                        if (skipTotal > remainingSrc.Length)
                        {
                            error = ZstdError.Decode("truncated Zstd skippable frame");
                            return false;
                        }
                        offset += (int)skipTotal;
                        continue;
                    }

                    // A subsequent frame declaring more bytes than remain in expectedTotal cannot fit
                    // the C++ ZSTD_decompress(dst, expectedTotal, ...) output buffer.
                    ulong remainingExpected = expectedTotal - (ulong)totalOut;
                    if (hdr.HasFcs && hdr.DeclaredSize > remainingExpected)
                    {
                        ulong actualAtLeast = (ulong)totalOut + hdr.DeclaredSize;
                        if (actualAtLeast < (ulong)totalOut)
                            actualAtLeast = ulong.MaxValue;
                        error = ZstdError.ContentSizeMismatch(expectedTotal, actualAtLeast);
                        return false;
                    }

                    // Locate this frame's compressed boundary so each frame is validated and decompressed individually.
                    if (!TryFindZstdFrameEnd(remainingSrc, hdr.HeaderLen, hdr.HasChecksum, out int frameLen, out error))
                        return false;

                    if (inputCopy is null)
                    {
                        inputCopy = ArrayPool<byte>.Shared.Rent(src.Length);
                        src.CopyTo(inputCopy);
                    }
                    if (chunk is null)
                    {
                        chunk = ArrayPool<byte>.Shared.Rent(ReadChunkBytes);
                    }
                    if (outputStream is null)
                    {
                        int initialCapacity = expectedTotal > 0ul
                            ? (int)Math.Min(expectedTotal, (ulong)MaxInitialCapacity)
                            : 0;
                        outputStream = new MemoryStream(initialCapacity);
                    }

                    long frameOut = 0L;
                    try
                    {
                        using var frameStream = new MemoryStream(inputCopy, offset, frameLen, writable: false);
                        using var zstdStream = new DecompressionStream(frameStream);
                        zstdStream.SetParameter(ZSTD_dParameter.ZSTD_d_windowLogMax, MAX_WINDOW_LOG);

                        while (true)
                        {
                            long remainingPlusOne = expectedTotalI64 - totalOut + 1L;
                            int toRead = remainingPlusOne < ReadChunkBytes ? (int)remainingPlusOne : ReadChunkBytes;
                            int n = zstdStream.Read(chunk, 0, toRead);
                            if (n == 0)
                                break;

                            frameOut += n;
                            totalOut += n;
                            if (totalOut > expectedTotalI64)
                            {
                                error = ZstdError.ContentSizeMismatch(expectedTotal, (ulong)totalOut);
                                return false;
                            }

                            outputStream.Write(chunk, 0, n);
                        }
                    }
                    catch (ZstdException ex)
                    {
                        error = MapZstdException(ex, inputCopy, offset, frameLen, in hdr, chunk);
                        return false;
                    }
                    catch (Exception ex) when (ex is InvalidDataException || ex is IOException || ex is ArgumentException)
                    {
                        if (ex.InnerException is ZstdException innerZstd)
                        {
                            error = MapZstdException(innerZstd, inputCopy, offset, frameLen, in hdr, chunk);
                            return false;
                        }
                        error = ZstdError.Decode(ex.Message);
                        return false;
                    }

                    if (hdr.HasFcs && (ulong)frameOut != hdr.DeclaredSize)
                    {
                        error = ZstdError.ContentSizeMismatch(hdr.DeclaredSize, (ulong)frameOut);
                        return false;
                    }

                    offset += frameLen;
                }

                if ((ulong)totalOut != expectedTotal)
                {
                    error = ZstdError.ContentSizeMismatch(expectedTotal, (ulong)totalOut);
                    return false;
                }

                decompressed = outputStream is null ? Array.Empty<byte>() : outputStream.ToArray();
                return true;
            }
            catch (OutOfMemoryException)
            {
                error = ZstdError.OutOfMemory();
                return false;
            }
            finally
            {
                outputStream?.Dispose();
                if (chunk is not null)
                    ArrayPool<byte>.Shared.Return(chunk);
                if (inputCopy is not null)
                    ArrayPool<byte>.Shared.Return(inputCopy);
            }
        }

        private static ZstdError MapZstdException(
            ZstdException ex,
            byte[] inputCopy,
            int frameOffset,
            int frameLen,
            in ParsedFrameHeader hdr,
            byte[] chunk)
        {
            switch (ex.Code)
            {
                case ZSTD_ErrorCode.ZSTD_error_checksum_wrong:
                    return ZstdError.ChecksumMismatch();
                case ZSTD_ErrorCode.ZSTD_error_memory_allocation:
                    return ZstdError.OutOfMemory();
                case ZSTD_ErrorCode.ZSTD_error_srcSize_wrong:
                case ZSTD_ErrorCode.ZSTD_error_corruption_detected:
                case ZSTD_ErrorCode.ZSTD_error_dstSize_tooSmall:
                    // libzstd/ZstdSharp reports FCS mismatches as corruption_detected or dstSize_tooSmall
                    // (and srcSize_wrong in single-shot). On this cold error path, verify whether stripping
                    // only the header FCS field decodes cleanly to a different length.
                    if (hdr.HasFcs && !hdr.SingleSegment && hdr.FcsSize > 0
                        && TryProbeContentSizeMismatch(inputCopy, frameOffset, frameLen, in hdr, chunk, out ulong actual))
                    {
                        return ZstdError.ContentSizeMismatch(hdr.DeclaredSize, actual);
                    }
                    return ZstdError.Decode(ex.Message);
                default:
                    return ZstdError.Decode(ex.Message);
            }
        }

        // Cold error-path diagnostic: copies the single frame with RFC 8878 FCS_Flag cleared (preserving
        // Window_Descriptor, Dictionary_ID, Content_Checksum_Flag, all blocks, and checksum) and streams into
        // the caller's scratch chunk up to DeclaredSize + 1 bytes to distinguish true ContentSizeMismatch from
        // block/checksum corruption without false positives.
        private static bool TryProbeContentSizeMismatch(
            byte[] inputCopy,
            int frameOffset,
            int frameLen,
            in ParsedFrameHeader hdr,
            byte[] chunk,
            out ulong actual)
        {
            actual = 0ul;
            int patchedLen = frameLen - hdr.FcsSize;
            if (patchedLen <= 5 || hdr.FcsOffset < 5 || hdr.HeaderLen > frameLen)
                return false;

            byte[]? patched = null;
            try
            {
                patched = ArrayPool<byte>.Shared.Rent(patchedLen);
                Buffer.BlockCopy(inputCopy, frameOffset, patched, 0, hdr.FcsOffset);
                patched[4] = (byte)(patched[4] & 0x3F); // Clear RFC 8878 FCS_Flag (bits 6..7); Single_Segment is 0.
                int bodyLen = frameLen - hdr.HeaderLen;
                if (bodyLen > 0)
                    Buffer.BlockCopy(inputCopy, frameOffset + hdr.HeaderLen, patched, hdr.FcsOffset, bodyLen);

                ulong limit = hdr.DeclaredSize < ulong.MaxValue ? hdr.DeclaredSize + 1ul : ulong.MaxValue;
                ulong probeOut = 0ul;

                using var ms = new MemoryStream(patched, 0, patchedLen, writable: false);
                using var ds = new DecompressionStream(ms);
                ds.SetParameter(ZSTD_dParameter.ZSTD_d_windowLogMax, MAX_WINDOW_LOG);

                while (probeOut < limit)
                {
                    ulong rem = limit - probeOut;
                    int toRead = rem < (ulong)ReadChunkBytes ? (int)rem : ReadChunkBytes;
                    int n = ds.Read(chunk, 0, toRead);
                    if (n == 0)
                        break;
                    probeOut += (ulong)(uint)n;
                }

                if (probeOut != hdr.DeclaredSize)
                {
                    actual = probeOut;
                    return true;
                }
                return false;
            }
            catch (Exception ex) when (ex is ZstdException
                || ex is InvalidDataException
                || ex is IOException
                || ex is ArgumentException)
            {
                return false;
            }
            finally
            {
                if (patched is not null)
                    ArrayPool<byte>.Shared.Return(patched);
            }
        }
    }
}
