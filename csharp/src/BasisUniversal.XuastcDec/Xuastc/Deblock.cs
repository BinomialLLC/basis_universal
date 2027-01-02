// Deblock.cs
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

// C++: transcoder/basisu_transcoder.cpp (deblock_block_region_interior,
//      xuastc_deblock_filter, xuastc_deblock_filter_band_task,
//      xuastc_deblock_filter_banded, xuastc_deblock_filter_parallel,
//      xuastc_astc_ldr_deblock_policy, xuastc_astc_ldr_is_astc_passthrough,
//      basis_will_deblock, ktx2_resolve_deblock_flags,
//      ktx2_transcoder::will_deblock)
// Rust: rust/xuastc-dec/src/xuastc/deblock.rs

using System;
using System.Buffers;
using System.Diagnostics;
using System.Runtime.CompilerServices;
using System.Threading.Tasks;

namespace BasisUniversal.XuastcDec.Xuastc
{
    /// <summary>
    /// Validation errors for the XUASTC LDR / ASTC LDR CPU deblocking filter.
    /// Rust: <c>xuastc::deblock::DeblockError</c>
    /// </summary>
    public enum DeblockError
    {
        /// <summary>Success (no error).</summary>
        None = 0,
        /// <summary>The filter tile size is outside <see cref="Deblock.MIN_FILTER_BLOCK_DIM"/>..=<see cref="Deblock.MAX_FILTER_BLOCK_DIM"/>.</summary>
        InvalidFilterBlockSize = 1,
        /// <summary>The image is larger than <see cref="Deblock.MAX_IMAGE_DIM"/> in a dimension, or its RGBA8 byte size overflows address space.</summary>
        ImageTooLarge = 2,
        /// <summary>The source slice is not <c>width * height * 4</c> bytes.</summary>
        SrcLength = 3,
        /// <summary>The destination slice (whole image or band) has the wrong length.</summary>
        DstLength = 4,
        /// <summary>A band's tile row range is empty or outside the image.</summary>
        InvalidBand = 5,
        /// <summary>An internal invariant failed (for example, a custom <see cref="DeblockParams.ParallelFor"/> skipped a band).</summary>
        Internal = 6,
    }

    /// <summary>Formatting and <see cref="DecodeErrorKind"/> mapping for <see cref="DeblockError"/>.</summary>
    public static class DeblockErrorExtensions
    {
        /// <summary>
        /// High-level category matching Rust <c>DeblockError::kind()</c>:
        /// <see cref="DecodeErrorKind.LimitExceeded"/> for <see cref="DeblockError.ImageTooLarge"/>,
        /// <see cref="DecodeErrorKind.Internal"/> for <see cref="DeblockError.Internal"/>,
        /// else <see cref="DecodeErrorKind.InvalidArgument"/>.
        /// </summary>
        public static DecodeErrorKind GetKind(this DeblockError err)
        {
            return err switch
            {
                DeblockError.None => DecodeErrorKind.None,
                DeblockError.ImageTooLarge => DecodeErrorKind.LimitExceeded,
                DeblockError.Internal => DecodeErrorKind.Internal,
                _ => DecodeErrorKind.InvalidArgument,
            };
        }

        /// <summary>Human-readable error description.</summary>
        public static string Describe(this DeblockError err)
        {
            return err switch
            {
                DeblockError.None => "ok",
                DeblockError.InvalidFilterBlockSize => "invalid deblocking filter block size (each dimension must be 3..=65535)",
                DeblockError.ImageTooLarge => "image is too large to deblock",
                DeblockError.SrcLength => "deblock source length does not match width * height * 4",
                DeblockError.DstLength => "deblock destination length does not match expected size",
                DeblockError.InvalidBand => "invalid deblock band tile row range",
                DeblockError.Internal => "internal deblock error (band not processed)",
                _ => "unknown deblock error",
            };
        }
    }

    /// <summary>
    /// Output kind of a transcode for deblocking policy decisions.
    /// Rust: <c>xuastc::deblock::DeblockTarget</c>
    /// </summary>
    public enum DeblockTarget
    {
        /// <summary>Any non-ASTC target: uncompressed RGBA8 (<c>cTFRGBA32</c>), BC7, ETC, etc.</summary>
        NonAstc = 0,
        /// <summary>ASTC LDR 4x4 (<c>cTFASTC_LDR_4x4_RGBA</c>).</summary>
        AstcLdr4x4 = 1,
        /// <summary>Any other ASTC LDR target (<c>cTFASTC_LDR_5x4_RGBA</c> .. <c>12x12</c>).</summary>
        AstcLdrOther = 2,
    }

    /// <summary>
    /// Validated filter request: image dimensions, filter tile size, and derived tile counts.
    /// Decoders deblocking a decoded level MUST use <see cref="TryFromBlockGrid"/> on the padded block-grid
    /// image and crop afterwards; <see cref="TryCreate"/> accepts any image size (partial tiles allowed).
    /// Rust: <c>xuastc::deblock::DeblockGeometry</c>
    /// </summary>
    public readonly struct DeblockGeometry : IEquatable<DeblockGeometry>
    {
        /// <summary>Image width in pixels.</summary>
        public readonly uint Width;

        /// <summary>Image height in pixels.</summary>
        public readonly uint Height;

        /// <summary>Filter tile width (<c>fbw</c>).</summary>
        public readonly uint Fbw;

        /// <summary>Filter tile height (<c>fbh</c>).</summary>
        public readonly uint Fbh;

        /// <summary>Filter tiles per row: <c>ceil(width / fbw)</c>.</summary>
        public readonly uint NumBlocksX;

        /// <summary>Filter tile rows: <c>ceil(height / fbh)</c>.</summary>
        public readonly uint NumBlocksY;

        /// <summary>Bytes per row: <c>width * 4</c>.</summary>
        public readonly ulong RowBytes;

        /// <summary>Bytes of the whole RGBA8 image: <c>width * height * 4</c>.</summary>
        public readonly ulong ImageBytes;

        private DeblockGeometry(
            uint width,
            uint height,
            uint fbw,
            uint fbh,
            uint numBlocksX,
            uint numBlocksY,
            ulong rowBytes,
            ulong imageBytes)
        {
            Width = width;
            Height = height;
            Fbw = fbw;
            Fbh = fbh;
            NumBlocksX = numBlocksX;
            NumBlocksY = numBlocksY;
            RowBytes = rowBytes;
            ImageBytes = imageBytes;
        }

        /// <summary>
        /// Validates an RGBA8 image of <paramref name="width"/> x <paramref name="height"/> pixels filtered with
        /// <paramref name="fbw"/> x <paramref name="fbh"/> tiles.
        /// Byte-size overflow is checked against address-space bounds (<see cref="uint.MaxValue"/> when
        /// <see cref="IntPtr.Size"/> &lt; 8; <see cref="ulong.MaxValue"/> on 64-bit processes).
        /// Rust: <c>DeblockGeometry::new</c>
        /// </summary>
        public static DeblockError TryCreate(uint width, uint height, uint fbw, uint fbh, out DeblockGeometry geometry)
        {
            geometry = default;
            if (fbw < Deblock.MIN_FILTER_BLOCK_DIM || fbw > Deblock.MAX_FILTER_BLOCK_DIM
                || fbh < Deblock.MIN_FILTER_BLOCK_DIM || fbh > Deblock.MAX_FILTER_BLOCK_DIM)
            {
                return DeblockError.InvalidFilterBlockSize;
            }

            if (width > Deblock.MAX_IMAGE_DIM || height > Deblock.MAX_IMAGE_DIM)
                return DeblockError.ImageTooLarge;

            ulong sizeMax = IntPtr.Size >= 8 ? ulong.MaxValue : uint.MaxValue;
            ulong rowBytes = (ulong)width * 4ul;
            if (rowBytes > sizeMax)
                return DeblockError.ImageTooLarge;

            ulong imageBytes;
            if (height == 0u || rowBytes == 0ul)
            {
                imageBytes = 0ul;
            }
            else
            {
                if ((ulong)height > sizeMax / rowBytes)
                    return DeblockError.ImageTooLarge;
                imageBytes = rowBytes * (ulong)height;
            }

            geometry = new DeblockGeometry(
                width,
                height,
                fbw,
                fbh,
                Deblock.DivCeil(width, fbw),
                Deblock.DivCeil(height, fbh),
                rowBytes,
                imageBytes);
            return DeblockError.None;
        }

        /// <summary>
        /// Validates the padded block-grid image of <paramref name="numBlocksX"/> x <paramref name="numBlocksY"/> blocks
        /// of <paramref name="blockWidth"/> x <paramref name="blockHeight"/> pixels.
        /// Rust: <c>DeblockGeometry::from_block_grid</c>
        /// </summary>
        public static DeblockError TryFromBlockGrid(
            uint numBlocksX,
            uint numBlocksY,
            uint blockWidth,
            uint blockHeight,
            out DeblockGeometry geometry)
        {
            geometry = default;
            ulong w = (ulong)numBlocksX * (ulong)blockWidth;
            ulong h = (ulong)numBlocksY * (ulong)blockHeight;
            if (w > uint.MaxValue || h > uint.MaxValue)
                return DeblockError.ImageTooLarge;

            return TryCreate((uint)w, (uint)h, blockWidth, blockHeight, out geometry);
        }

        /// <summary>Pixel rows <c>[y0, y1)</c> covered by tile rows <c>[byBegin, byEnd)</c>, clipped to the image.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        internal (uint Y0, uint Y1) BandPixelRows(uint byBegin, uint byEnd)
        {
            ulong y0u = (ulong)byBegin * (ulong)Fbh;
            ulong y1u = (ulong)byEnd * (ulong)Fbh;
            uint y0 = y0u < (ulong)Height ? (uint)y0u : Height;
            uint y1 = y1u < (ulong)Height ? (uint)y1u : Height;
            return (y0, y1);
        }

        /// <summary>Bytes of pixel rows <c>[y0, y1)</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        internal ulong RowsBytes(uint y0, uint y1)
        {
            if (y1 <= y0)
                return 0ul;
            return (ulong)(y1 - y0) * RowBytes;
        }

        /// <inheritdoc />
        public bool Equals(DeblockGeometry other)
        {
            return Width == other.Width
                && Height == other.Height
                && Fbw == other.Fbw
                && Fbh == other.Fbh
                && NumBlocksX == other.NumBlocksX
                && NumBlocksY == other.NumBlocksY
                && RowBytes == other.RowBytes
                && ImageBytes == other.ImageBytes;
        }

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is DeblockGeometry other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode() => HashCode.Combine(Width, Height, Fbw, Fbh);

        public static bool operator ==(DeblockGeometry a, DeblockGeometry b) => a.Equals(b);
        public static bool operator !=(DeblockGeometry a, DeblockGeometry b) => !a.Equals(b);
    }

    /// <summary>
    /// Execution parameters for <see cref="Deblock.DeblockImage(in DeblockGeometry, ReadOnlySpan{byte}, Span{byte}, in DeblockParams)"/>.
    /// Both <see cref="CreateDefault"/> and <c>default(DeblockParams)</c> select Unity-WebGL-safe serial execution
    /// (<see cref="Threads"/> = <c>1</c>); set <see cref="Threads"/> = <c>0</c> explicitly to opt into
    /// auto-CPU-count multithreading (<see cref="Environment.ProcessorCount"/>).
    /// </summary>
    public struct DeblockParams : IEquatable<DeblockParams>
    {
        // Involution over {0, 1}: raw 0 <-> Threads 1 (serial default), raw 1 <-> Threads 0 (all CPUs),
        // all other values stored verbatim so default(DeblockParams) == CreateDefault().
        private int _threadsRaw;

        /// <summary>
        /// Thread count: <c>1</c> (or any negative value) = pure serial on the calling thread with zero thread spawning
        /// (Unity-WebGL-safe default, including <c>default(DeblockParams)</c>); <c>0</c> = all logical CPUs
        /// (<see cref="Environment.ProcessorCount"/>); <c>N &gt;= 2</c> = up to <c>N</c> workers (capped at
        /// <see cref="Deblock.MAX_DEBLOCK_THREADS"/>).
        /// Output bytes are strictly deterministic and never depend on <see cref="Threads"/>.
        /// </summary>
        public int Threads
        {
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            readonly get => _threadsRaw == 0 ? 1 : (_threadsRaw == 1 ? 0 : _threadsRaw);
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            set => _threadsRaw = value == 1 ? 0 : (value == 0 ? 1 : value);
        }

        /// <summary>
        /// Optional explicit tile rows per band: <c>0</c> (default) selects the C++ parallel band formula
        /// (<see cref="Deblock.DeblockBlockRowsPerBand"/>); <c>&gt; 0</c> forces explicit banding with that band height.
        /// </summary>
        public uint BlockRowsPerBand;

        /// <summary>
        /// Optional custom parallel-for dispatcher <c>(int bandCount, Action&lt;int&gt; body)</c> for Unity Jobs or Godot
        /// <c>WorkerThreadPool</c> integration. Invoked instead of CLR <see cref="Parallel.For(int, int, ParallelOptions, Action{int})"/>
        /// whenever multi-band parallelism activates (<see cref="Threads"/> is <c>0</c> or <c>&gt;= 2</c>, and the image
        /// splits into &gt;= 2 bands). Setting <see cref="ParallelFor"/> while leaving <see cref="Threads"/> at its default
        /// <c>1</c> runs serially without invoking the delegate.
        /// <para>
        /// <b>Synchronization contract:</b> <see cref="ParallelFor"/> <b>must</b> execute every <c>body(bandIndex)</c>
        /// for <c>0 &lt;= bandIndex &lt; bandCount</c> and wait for all workers to finish synchronously before returning.
        /// </para>
        /// </summary>
        public Action<int, Action<int>>? ParallelFor;

        /// <summary>Returns Unity-WebGL-safe serial defaults (<c>Threads = 1</c>, auto banding, no parallel hook).</summary>
        public static DeblockParams CreateDefault()
        {
            return new DeblockParams
            {
                Threads = 1,
                BlockRowsPerBand = 0u,
                ParallelFor = null,
            };
        }

        /// <summary>Builder helper: returns a copy with <see cref="Threads"/> set.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly DeblockParams WithThreads(int threads)
        {
            DeblockParams copy = this;
            copy.Threads = threads;
            return copy;
        }

        /// <summary>Builder helper: returns a copy with <see cref="BlockRowsPerBand"/> set.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly DeblockParams WithBlockRowsPerBand(uint blockRowsPerBand)
        {
            DeblockParams copy = this;
            copy.BlockRowsPerBand = blockRowsPerBand;
            return copy;
        }

        /// <summary>Builder helper: returns a copy with <see cref="ParallelFor"/> set.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly DeblockParams WithParallelFor(Action<int, Action<int>>? parallelFor)
        {
            DeblockParams copy = this;
            copy.ParallelFor = parallelFor;
            return copy;
        }

        /// <inheritdoc />
        public readonly bool Equals(DeblockParams other)
        {
            return Threads == other.Threads
                && BlockRowsPerBand == other.BlockRowsPerBand
                && Equals(ParallelFor, other.ParallelFor);
        }

        /// <inheritdoc />
        public readonly override bool Equals(object? obj) => obj is DeblockParams other && Equals(other);

        /// <inheritdoc />
        public readonly override int GetHashCode() => HashCode.Combine(Threads, BlockRowsPerBand, ParallelFor);

        public static bool operator ==(DeblockParams a, DeblockParams b) => a.Equals(b);
        public static bool operator !=(DeblockParams a, DeblockParams b) => !a.Equals(b);
    }

    /// <summary>
    /// Pure managed, zero-<c>unsafe</c> XUASTC LDR / ASTC LDR CPU deblocking filter on RGBA8 images,
    /// its banded / parallel forms, and the deblocking policy helpers.
    /// Byte-identical to C++ <c>xuastc_deblock_filter*</c> and Rust <c>xuastc::deblock</c>.
    /// </summary>
    public static class Deblock
    {
        /// <summary>Disable CPU deblocking (wins over <see cref="DECODE_FLAGS_FORCE_DEBLOCK_FILTERING"/>). C++: <c>cDecodeFlagsNoDeblockFiltering</c>.</summary>
        public const uint DECODE_FLAGS_NO_DEBLOCK_FILTERING = 128u;

        /// <summary>Always deblock (every block size). C++: <c>cDecodeFlagsForceDeblockFiltering</c>.</summary>
        public const uint DECODE_FLAGS_FORCE_DEBLOCK_FILTERING = 512u;

        /// <summary>Low-level default block texel threshold (10x8 and larger deblock). C++: <c>BASISU_DEBLOCKING_BLOCK_SIZE_THRESHOLD</c>.</summary>
        public const uint BASISU_DEBLOCKING_BLOCK_SIZE_THRESHOLD = 80u;

        /// <summary>Minimum filter tiles per band for parallel deblocking. C++: <c>BASISU_XUASTC_LDR_MIN_DEBLOCK_BLOCKS_PER_BAND</c>.</summary>
        public const uint BASISU_XUASTC_LDR_MIN_DEBLOCK_BLOCKS_PER_BAND = 256u;

        /// <summary>Minimum filter tile rows per band of the parallel filter. C++: <c>XUASTC_DEBLOCK_MIN_BLOCK_ROWS_PER_BAND</c>.</summary>
        public const uint XUASTC_DEBLOCK_MIN_BLOCK_ROWS_PER_BAND = 2u;

        /// <summary>Maximum threads used by banded / parallel filters (matches C++ <c>min(total_threads, 1024)</c>).</summary>
        public const uint MAX_DEBLOCK_THREADS = 1024u;

        /// <summary>Smallest filter tile width / height (C++ asserts <c>fbw &gt;= 3</c>, <c>fbh &gt;= 3</c>).</summary>
        public const uint MIN_FILTER_BLOCK_DIM = 3u;

        /// <summary>Largest filter tile width / height accepted.</summary>
        public const uint MAX_FILTER_BLOCK_DIM = 65535u;

        /// <summary>Largest image width / height accepted (<c>int.MaxValue</c>).</summary>
        public const uint MAX_IMAGE_DIM = int.MaxValue;

        // Maximum single managed byte[] allocation length on .NET (Array.MaxLength = 0x7FFFFFC7).
        private const int MaxManagedArrayLength = 0x7FFFFFC7;

        // ---------------------------------------------------------------------
        // High-level DeblockImage API (RtEncode-style DeblockParams + safe overlap)
        // ---------------------------------------------------------------------

        /// <summary>
        /// Deblocks RGBA8 image <paramref name="src"/> into <paramref name="dst"/> according to <paramref name="deblockParams"/>.
        /// Serial (<c>Threads == 1</c>) with non-overlapping buffers performs zero heap allocations.
        /// Overlapping <paramref name="src"/> and <paramref name="dst"/> (including in-place <c>src == dst</c>) are safely
        /// handled via a temporary pooled snapshot of <paramref name="src"/>.
        /// </summary>
        public static DeblockError DeblockImage(
            in DeblockGeometry g,
            ReadOnlySpan<byte> src,
            Span<byte> dst,
            in DeblockParams deblockParams)
        {
            uint totalThreads = EffectiveThreads(deblockParams.Threads);
            if (deblockParams.BlockRowsPerBand > 0u)
                return XuastcDeblockFilterBandedInto(in g, src, dst, totalThreads, deblockParams.BlockRowsPerBand, deblockParams.ParallelFor);

            return XuastcDeblockFilterParallelInto(in g, src, dst, totalThreads, deblockParams.ParallelFor);
        }

        /// <summary>
        /// Zero-copy <see cref="ReadOnlyMemory{T}"/> / <see cref="Memory{T}"/> overload of <see cref="DeblockImage(in DeblockGeometry, ReadOnlySpan{byte}, Span{byte}, in DeblockParams)"/>.
        /// Non-overlapping buffers execute parallel bands directly into disjoint rows of <paramref name="dst"/> with zero full-image copies.
        /// </summary>
        public static DeblockError DeblockImage(
            in DeblockGeometry g,
            ReadOnlyMemory<byte> src,
            Memory<byte> dst,
            in DeblockParams deblockParams)
        {
            uint totalThreads = EffectiveThreads(deblockParams.Threads);
            if (deblockParams.BlockRowsPerBand > 0u)
                return XuastcDeblockFilterBandedInto(in g, src, dst, totalThreads, deblockParams.BlockRowsPerBand, deblockParams.ParallelFor);

            return XuastcDeblockFilterParallelInto(in g, src, dst, totalThreads, deblockParams.ParallelFor);
        }

        /// <summary>
        /// Zero-copy <c>byte[]</c> overload of <see cref="DeblockImage(in DeblockGeometry, ReadOnlySpan{byte}, Span{byte}, in DeblockParams)"/>.
        /// </summary>
        public static DeblockError DeblockImage(
            in DeblockGeometry g,
            byte[] src,
            byte[] dst,
            in DeblockParams deblockParams)
        {
            if (src is null)
                throw new ArgumentNullException(nameof(src));
            if (dst is null)
                throw new ArgumentNullException(nameof(dst));

            return DeblockImage(in g, new ReadOnlyMemory<byte>(src), new Memory<byte>(dst), in deblockParams);
        }

        // ---------------------------------------------------------------------
        // 1-to-1 Rust / C++ filter entry points
        // ---------------------------------------------------------------------

        /// <summary>
        /// Deblocks the RGBA8 image <paramref name="src"/> into <paramref name="dst"/> serially.
        /// Safely handles overlapping <paramref name="src"/> and <paramref name="dst"/> (including in-place).
        /// C++: <c>xuastc_deblock_filter</c> | Rust: <c>xuastc_deblock_filter_into</c>
        /// </summary>
        public static DeblockError XuastcDeblockFilterInto(
            in DeblockGeometry g,
            ReadOnlySpan<byte> src,
            Span<byte> dst)
        {
            DeblockError err = CheckSrcDst(in g, src.Length, dst.Length);
            if (err != DeblockError.None)
                return err;

            if (g.ImageBytes == 0ul)
                return DeblockError.None;

            if (!src.Overlaps(dst))
            {
                FilterBand(in g, src, 0u, g.NumBlocksY, dst);
                return DeblockError.None;
            }

            int imageBytes = (int)g.ImageBytes;
            if (imageBytes > MaxManagedArrayLength)
                throw new ArgumentException("Overlapping src and dst spans exceeding max managed array length are not supported.", nameof(src));

            byte[]? srcRented = null;
            try
            {
                srcRented = ArrayPool<byte>.Shared.Rent(imageBytes);
                src.CopyTo(srcRented);
                FilterBand(in g, srcRented.AsSpan(0, imageBytes), 0u, g.NumBlocksY, dst);
            }
            finally
            {
                if (srcRented is not null)
                    ArrayPool<byte>.Shared.Return(srcRented);
            }

            return DeblockError.None;
        }

        /// <summary>
        /// Filters one band — tile rows <c>[byBegin, byEnd)</c> — of <paramref name="src"/> into <paramref name="dstBand"/>,
        /// which holds exactly the clipped pixel rows of those tile rows.
        /// Safely handles overlapping <paramref name="src"/> and <paramref name="dstBand"/>.
        /// C++: <c>xuastc_deblock_filter_band_task</c> | Rust: <c>xuastc_deblock_filter_band_task</c>
        /// </summary>
        public static DeblockError XuastcDeblockFilterBandTask(
            in DeblockGeometry g,
            ReadOnlySpan<byte> src,
            uint byBegin,
            uint byEnd,
            Span<byte> dstBand)
        {
            if ((ulong)(uint)src.Length != g.ImageBytes)
                return DeblockError.SrcLength;

            if (byBegin >= byEnd || byEnd > g.NumBlocksY)
                return DeblockError.InvalidBand;

            (uint y0, uint y1) = g.BandPixelRows(byBegin, byEnd);
            ulong expected = g.RowsBytes(y0, y1);
            if ((ulong)(uint)dstBand.Length != expected)
                return DeblockError.DstLength;

            if (expected == 0ul)
                return DeblockError.None;

            if (!src.Overlaps(dstBand))
            {
                FilterBand(in g, src, byBegin, byEnd, dstBand);
                return DeblockError.None;
            }

            int imageBytes = (int)g.ImageBytes;
            if (imageBytes > MaxManagedArrayLength)
                throw new ArgumentException("Overlapping src and dstBand spans exceeding max managed array length are not supported.", nameof(src));

            byte[]? srcRented = null;
            try
            {
                srcRented = ArrayPool<byte>.Shared.Rent(imageBytes);
                src.CopyTo(srcRented);
                FilterBand(in g, srcRented.AsSpan(0, imageBytes), byBegin, byEnd, dstBand);
            }
            finally
            {
                if (srcRented is not null)
                    ArrayPool<byte>.Shared.Return(srcRented);
            }

            return DeblockError.None;
        }

        /// <summary>
        /// Deblocks <paramref name="src"/> into <paramref name="dst"/> in bands of <paramref name="blockRowsPerBand"/> tile rows
        /// on up to <paramref name="numThreads"/> threads (or via <paramref name="parallelFor"/> when supplied and banding activates).
        /// Byte-identical to <see cref="XuastcDeblockFilterInto"/> for every band size and thread count.
        /// C++: <c>xuastc_deblock_filter_banded</c> | Rust: <c>xuastc_deblock_filter_banded_into</c>
        /// </summary>
        public static DeblockError XuastcDeblockFilterBandedInto(
            in DeblockGeometry g,
            ReadOnlySpan<byte> src,
            Span<byte> dst,
            uint numThreads,
            uint blockRowsPerBand,
            Action<int, Action<int>>? parallelFor = null)
        {
            DeblockError err = CheckSrcDst(in g, src.Length, dst.Length);
            if (err != DeblockError.None)
                return err;

            if (g.ImageBytes == 0ul)
                return DeblockError.None;

            uint rowsPerBand = blockRowsPerBand > 1u ? blockRowsPerBand : 1u;
            uint numBands = DivCeil(g.NumBlocksY, rowsPerBand);

            if (numThreads <= 1u || numBands <= 1u || g.ImageBytes > (ulong)MaxManagedArrayLength)
            {
                return RunSerialBands(in g, src, dst, rowsPerBand, numBands);
            }

            int imageBytes = (int)g.ImageBytes;
            byte[]? srcRented = null;
            byte[]? dstRented = null;
            try
            {
                srcRented = ArrayPool<byte>.Shared.Rent(imageBytes);
                dstRented = ArrayPool<byte>.Shared.Rent(imageBytes);
                src.CopyTo(srcRented);
                DeblockError parErr = RunParallelBands(
                    in g,
                    new ReadOnlyMemory<byte>(srcRented, 0, imageBytes),
                    new Memory<byte>(dstRented, 0, imageBytes),
                    rowsPerBand,
                    numBands,
                    numThreads,
                    parallelFor);
                if (parErr != DeblockError.None)
                    return parErr;
                dstRented.AsSpan(0, imageBytes).CopyTo(dst);
            }
            finally
            {
                if (dstRented is not null)
                    ArrayPool<byte>.Shared.Return(dstRented);
                if (srcRented is not null)
                    ArrayPool<byte>.Shared.Return(srcRented);
            }

            return DeblockError.None;
        }

        /// <summary>
        /// Zero-copy <see cref="ReadOnlyMemory{T}"/> / <see cref="Memory{T}"/> overload of
        /// <see cref="XuastcDeblockFilterBandedInto(in DeblockGeometry, ReadOnlySpan{byte}, Span{byte}, uint, uint, Action{int, Action{int}}?)"/>.
        /// </summary>
        public static DeblockError XuastcDeblockFilterBandedInto(
            in DeblockGeometry g,
            ReadOnlyMemory<byte> src,
            Memory<byte> dst,
            uint numThreads,
            uint blockRowsPerBand,
            Action<int, Action<int>>? parallelFor = null)
        {
            DeblockError err = CheckSrcDst(in g, src.Length, dst.Length);
            if (err != DeblockError.None)
                return err;

            if (g.ImageBytes == 0ul)
                return DeblockError.None;

            uint rowsPerBand = blockRowsPerBand > 1u ? blockRowsPerBand : 1u;
            uint numBands = DivCeil(g.NumBlocksY, rowsPerBand);

            ReadOnlySpan<byte> srcSpan = src.Span;
            Span<byte> dstSpan = dst.Span;
            bool overlaps = srcSpan.Overlaps(dstSpan);

            if (numThreads <= 1u || numBands <= 1u)
            {
                return RunSerialBands(in g, srcSpan, dstSpan, rowsPerBand, numBands);
            }

            if (!overlaps)
            {
                return RunParallelBands(in g, src, dst, rowsPerBand, numBands, numThreads, parallelFor);
            }

            int imageBytes = (int)g.ImageBytes;
            if (imageBytes > MaxManagedArrayLength)
                throw new ArgumentException("Overlapping src and dst buffers exceeding max managed array length are not supported.", nameof(src));

            byte[]? srcRented = null;
            try
            {
                srcRented = ArrayPool<byte>.Shared.Rent(imageBytes);
                srcSpan.CopyTo(srcRented);
                return RunParallelBands(
                    in g,
                    new ReadOnlyMemory<byte>(srcRented, 0, imageBytes),
                    dst,
                    rowsPerBand,
                    numBands,
                    numThreads,
                    parallelFor);
            }
            finally
            {
                if (srcRented is not null)
                    ArrayPool<byte>.Shared.Return(srcRented);
            }
        }

        /// <summary>
        /// Zero-copy <c>byte[]</c> overload of
        /// <see cref="XuastcDeblockFilterBandedInto(in DeblockGeometry, ReadOnlySpan{byte}, Span{byte}, uint, uint, Action{int, Action{int}}?)"/>.
        /// </summary>
        public static DeblockError XuastcDeblockFilterBandedInto(
            in DeblockGeometry g,
            byte[] src,
            byte[] dst,
            uint numThreads,
            uint blockRowsPerBand,
            Action<int, Action<int>>? parallelFor = null)
        {
            if (src is null)
                throw new ArgumentNullException(nameof(src));
            if (dst is null)
                throw new ArgumentNullException(nameof(dst));

            return XuastcDeblockFilterBandedInto(
                in g,
                new ReadOnlyMemory<byte>(src),
                new Memory<byte>(dst),
                numThreads,
                blockRowsPerBand,
                parallelFor);
        }

        /// <summary>
        /// Band size (tile rows per band) used by the C++ parallel filter with <paramref name="totalThreads"/> threads,
        /// or <c>null</c> when it runs the serial filter instead (<c>totalThreads &lt;= 1</c> or a single band).
        /// C++: <c>xuastc_deblock_filter_parallel</c> (basisu_transcoder.cpp) | Rust: <c>deblock_block_rows_per_band</c>
        /// </summary>
        public static uint? DeblockBlockRowsPerBand(in DeblockGeometry g, uint totalThreads)
        {
            if (totalThreads <= 1u)
                return null;

            uint numBlocksX = g.NumBlocksX;
            uint numBlocksY = g.NumBlocksY;
            uint cappedThreads = totalThreads < MAX_DEBLOCK_THREADS ? totalThreads : MAX_DEBLOCK_THREADS;
            uint targetNumBands = cappedThreads * 4u;
            ulong denomX = numBlocksX > 1u ? (ulong)numBlocksX : 1ul;
            ulong minBlockRows = ((ulong)BASISU_XUASTC_LDR_MIN_DEBLOCK_BLOCKS_PER_BAND + (ulong)numBlocksX - 1ul) / denomX;
            uint clampedMinRows = minBlockRows < (ulong)numBlocksY ? (uint)minBlockRows : numBlocksY;
            uint ceilDiv = DivCeil(numBlocksY, targetNumBands);
            uint blockRowsPerBand = ceilDiv > clampedMinRows ? ceilDiv : clampedMinRows;
            if (blockRowsPerBand < XUASTC_DEBLOCK_MIN_BLOCK_ROWS_PER_BAND)
                blockRowsPerBand = XUASTC_DEBLOCK_MIN_BLOCK_ROWS_PER_BAND;

            return blockRowsPerBand >= numBlocksY ? (uint?)null : blockRowsPerBand;
        }

        /// <summary>
        /// Deblocks <paramref name="src"/> into <paramref name="dst"/> using the C++ job-pool banding rule.
        /// Byte-identical to <see cref="XuastcDeblockFilterInto"/>.
        /// C++: <c>xuastc_deblock_filter_parallel</c> | Rust: <c>xuastc_deblock_filter_parallel_into</c>
        /// </summary>
        public static DeblockError XuastcDeblockFilterParallelInto(
            in DeblockGeometry g,
            ReadOnlySpan<byte> src,
            Span<byte> dst,
            uint totalThreads,
            Action<int, Action<int>>? parallelFor = null)
        {
            uint? rows = DeblockBlockRowsPerBand(in g, totalThreads);
            if (!rows.HasValue)
                return XuastcDeblockFilterInto(in g, src, dst);

            return XuastcDeblockFilterBandedInto(in g, src, dst, totalThreads, rows.Value, parallelFor);
        }

        /// <summary>
        /// Zero-copy <see cref="ReadOnlyMemory{T}"/> / <see cref="Memory{T}"/> overload of
        /// <see cref="XuastcDeblockFilterParallelInto(in DeblockGeometry, ReadOnlySpan{byte}, Span{byte}, uint, Action{int, Action{int}}?)"/>.
        /// </summary>
        public static DeblockError XuastcDeblockFilterParallelInto(
            in DeblockGeometry g,
            ReadOnlyMemory<byte> src,
            Memory<byte> dst,
            uint totalThreads,
            Action<int, Action<int>>? parallelFor = null)
        {
            uint? rows = DeblockBlockRowsPerBand(in g, totalThreads);
            if (!rows.HasValue)
                return XuastcDeblockFilterInto(in g, src.Span, dst.Span);

            return XuastcDeblockFilterBandedInto(in g, src, dst, totalThreads, rows.Value, parallelFor);
        }

        /// <summary>
        /// Zero-copy <c>byte[]</c> overload of
        /// <see cref="XuastcDeblockFilterParallelInto(in DeblockGeometry, ReadOnlySpan{byte}, Span{byte}, uint, Action{int, Action{int}}?)"/>.
        /// </summary>
        public static DeblockError XuastcDeblockFilterParallelInto(
            in DeblockGeometry g,
            byte[] src,
            byte[] dst,
            uint totalThreads,
            Action<int, Action<int>>? parallelFor = null)
        {
            if (src is null)
                throw new ArgumentNullException(nameof(src));
            if (dst is null)
                throw new ArgumentNullException(nameof(dst));

            return XuastcDeblockFilterParallelInto(
                in g,
                new ReadOnlyMemory<byte>(src),
                new Memory<byte>(dst),
                totalThreads,
                parallelFor);
        }

        // ---------------------------------------------------------------------
        // Policy (C++ basisu_transcoder.cpp | Rust deblock.rs)
        // ---------------------------------------------------------------------

        /// <summary>
        /// Low-level deblocking policy: <see cref="DECODE_FLAGS_NO_DEBLOCK_FILTERING"/> wins, then
        /// <see cref="DECODE_FLAGS_FORCE_DEBLOCK_FILTERING"/>, else blocks with at least
        /// <see cref="BASISU_DEBLOCKING_BLOCK_SIZE_THRESHOLD"/> texels (10x8 and larger) deblock.
        /// C++: <c>xuastc_astc_ldr_deblock_policy</c> (basisu_transcoder.cpp) | Rust: <c>xuastc_astc_ldr_deblock_policy</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool XuastcAstcLdrDeblockPolicy(uint srcBlockWidth, uint srcBlockHeight, uint decodeFlags)
        {
            if ((decodeFlags & DECODE_FLAGS_NO_DEBLOCK_FILTERING) != 0u)
                return false;

            return (decodeFlags & DECODE_FLAGS_FORCE_DEBLOCK_FILTERING) != 0u
                || unchecked(srcBlockWidth * srcBlockHeight) >= BASISU_DEBLOCKING_BLOCK_SIZE_THRESHOLD;
        }

        /// <summary>
        /// Returns <c>true</c> if the ASTC LDR target is a passthrough of the source's blocks (never deblocked)
        /// rather than a decode and 4x4 re-encode.
        /// C++: <c>xuastc_astc_ldr_is_astc_passthrough</c> (basisu_transcoder.cpp) | Rust: <c>xuastc_astc_ldr_is_astc_passthrough</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool XuastcAstcLdrIsAstcPassthrough(
            bool dstIsAstc,
            bool dstIsAstc4x4,
            uint srcBlockWidth,
            uint srcBlockHeight,
            bool deblockFiltering)
        {
            bool astc4x4Reencode = dstIsAstc4x4 && ((srcBlockWidth != 4u) || (srcBlockHeight != 4u) || deblockFiltering);
            return dstIsAstc && !astc4x4Reencode;
        }

        /// <summary>
        /// Returns <c>true</c> if a transcode of an XUASTC LDR / ASTC LDR source to <paramref name="target"/>
        /// will deblock under the low-level policy (.basis files, or KTX2 flags already resolved).
        /// C++: <c>basis_will_deblock</c> (basisu_transcoder.cpp) | Rust: <c>basis_will_deblock</c>
        /// </summary>
        public static bool BasisWillDeblock(
            DeblockTarget target,
            uint srcBlockWidth,
            uint srcBlockHeight,
            uint decodeFlags)
        {
            bool deblockFiltering = XuastcAstcLdrDeblockPolicy(srcBlockWidth, srcBlockHeight, decodeFlags);
            bool dstIsAstc = target != DeblockTarget.NonAstc;
            bool dstIsAstc4x4 = target == DeblockTarget.AstcLdr4x4;
            if (XuastcAstcLdrIsAstcPassthrough(dstIsAstc, dstIsAstc4x4, srcBlockWidth, srcBlockHeight, deblockFiltering))
                return false;

            return deblockFiltering;
        }

        /// <summary>
        /// KTX2: resolves the file's <paramref name="deblockingFilterIndex"/> into a deblocking flag when the caller
        /// passed neither <see cref="DECODE_FLAGS_FORCE_DEBLOCK_FILTERING"/> nor <see cref="DECODE_FLAGS_NO_DEBLOCK_FILTERING"/>.
        /// C++: <c>ktx2_resolve_deblock_flags</c> (basisu_transcoder.cpp) | Rust: <c>ktx2_resolve_deblock_flags</c>
        /// </summary>
        public static uint Ktx2ResolveDeblockFlags(
            uint decodeFlags,
            uint deblockingFilterIndex,
            uint srcBlockWidth,
            uint srcBlockHeight,
            bool dstIsAstcLdr4x4)
        {
            if ((decodeFlags & (DECODE_FLAGS_FORCE_DEBLOCK_FILTERING | DECODE_FLAGS_NO_DEBLOCK_FILTERING)) != 0u)
                return decodeFlags;

            bool native4x4Astc = (srcBlockWidth == 4u) && (srcBlockHeight == 4u) && dstIsAstcLdr4x4;
            uint resolved = (deblockingFilterIndex >= 1u) && !native4x4Astc
                ? DECODE_FLAGS_FORCE_DEBLOCK_FILTERING
                : DECODE_FLAGS_NO_DEBLOCK_FILTERING;
            return decodeFlags | resolved;
        }

        /// <summary>
        /// Returns <c>true</c> if a KTX2 XUASTC LDR / ASTC LDR transcode to <paramref name="target"/> will deblock.
        /// C++: <c>ktx2_transcoder::will_deblock</c> (basisu_transcoder.cpp) | Rust: <c>ktx2_will_deblock</c>
        /// </summary>
        public static bool Ktx2WillDeblock(
            DeblockTarget target,
            uint srcBlockWidth,
            uint srcBlockHeight,
            uint decodeFlags,
            uint deblockingFilterIndex)
        {
            uint flags = Ktx2ResolveDeblockFlags(
                decodeFlags,
                deblockingFilterIndex,
                srcBlockWidth,
                srcBlockHeight,
                target == DeblockTarget.AstcLdr4x4);
            return BasisWillDeblock(target, srcBlockWidth, srcBlockHeight, flags);
        }

        // ---------------------------------------------------------------------
        // Internal pixel filter & helpers
        // ---------------------------------------------------------------------

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        internal static uint DivCeil(uint a, uint b)
        {
            if (a == 0u)
                return 0u;
            return (uint)(((ulong)a + (ulong)b - 1ul) / (ulong)b);
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        internal static byte CornerTap(uint sum)
        {
            uint v = (sum + 3u) / 6u;
            return v < 255u ? (byte)v : (byte)255;
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        internal static byte EdgeTap(byte a, byte b, byte c)
        {
            return (byte)(((uint)a + (uint)b + (uint)c + 1u) / 3u);
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static uint EffectiveThreads(int threads)
        {
            if (threads == 0)
            {
                int n = Environment.ProcessorCount;
                return n > 1 ? (uint)n : 1u;
            }
            if (threads <= 1)
                return 1u;
            return (uint)threads;
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static DeblockError CheckSrcDst(in DeblockGeometry g, int srcLen, int dstLen)
        {
            if ((ulong)(uint)srcLen != g.ImageBytes)
                return DeblockError.SrcLength;
            if ((ulong)(uint)dstLen != g.ImageBytes)
                return DeblockError.DstLength;
            return DeblockError.None;
        }

        private static DeblockError RunSerialBands(
            in DeblockGeometry g,
            ReadOnlySpan<byte> src,
            Span<byte> dst,
            uint rowsPerBand,
            uint numBands)
        {
            if (!src.Overlaps(dst))
            {
                ExecuteSerialBands(in g, src, dst, rowsPerBand, numBands);
                return DeblockError.None;
            }

            int imageBytes = (int)g.ImageBytes;
            if (imageBytes > MaxManagedArrayLength)
                throw new ArgumentException("Overlapping src and dst spans exceeding max managed array length are not supported.", nameof(src));

            byte[]? srcRented = null;
            try
            {
                srcRented = ArrayPool<byte>.Shared.Rent(imageBytes);
                src.CopyTo(srcRented);
                ExecuteSerialBands(in g, srcRented.AsSpan(0, imageBytes), dst, rowsPerBand, numBands);
            }
            finally
            {
                if (srcRented is not null)
                    ArrayPool<byte>.Shared.Return(srcRented);
            }

            return DeblockError.None;
        }

        private static void ExecuteSerialBands(
            in DeblockGeometry g,
            ReadOnlySpan<byte> src,
            Span<byte> dst,
            uint rowsPerBand,
            uint numBands)
        {
            for (uint band = 0u; band < numBands; band++)
            {
                ulong byBeginU64 = (ulong)band * (ulong)rowsPerBand;
                uint byBegin = byBeginU64 < (ulong)g.NumBlocksY ? (uint)byBeginU64 : g.NumBlocksY;
                ulong byEndU64 = byBeginU64 + (ulong)rowsPerBand;
                uint byEnd = byEndU64 < (ulong)g.NumBlocksY ? (uint)byEndU64 : g.NumBlocksY;
                (uint y0, uint y1) = g.BandPixelRows(byBegin, byEnd);
                int byteOfs = (int)((ulong)y0 * g.RowBytes);
                int byteLen = (int)g.RowsBytes(y0, y1);
                FilterBand(in g, src, byBegin, byEnd, dst.Slice(byteOfs, byteLen));
            }
        }

        private static DeblockError RunParallelBands(
            in DeblockGeometry g,
            ReadOnlyMemory<byte> srcMem,
            Memory<byte> dstMem,
            uint rowsPerBand,
            uint numBands,
            uint numThreads,
            Action<int, Action<int>>? parallelFor)
        {
            DeblockGeometry gCopy = g;
            int numBandsInt = (int)numBands;
            bool[] completed = new bool[numBandsInt];

            Action<int> bandAction = bandIndex =>
            {
                if (bandIndex < 0 || bandIndex >= numBandsInt)
                    throw new ArgumentOutOfRangeException(nameof(bandIndex));

                ulong byBeginU64 = (ulong)(uint)bandIndex * (ulong)rowsPerBand;
                uint byBegin = byBeginU64 < (ulong)gCopy.NumBlocksY ? (uint)byBeginU64 : gCopy.NumBlocksY;
                ulong byEndU64 = byBeginU64 + (ulong)rowsPerBand;
                uint byEnd = byEndU64 < (ulong)gCopy.NumBlocksY ? (uint)byEndU64 : gCopy.NumBlocksY;
                (uint y0, uint y1) = gCopy.BandPixelRows(byBegin, byEnd);
                int byteOfs = (int)((ulong)y0 * gCopy.RowBytes);
                int byteLen = (int)gCopy.RowsBytes(y0, y1);
                FilterBand(in gCopy, srcMem.Span, byBegin, byEnd, dstMem.Span.Slice(byteOfs, byteLen));
                completed[bandIndex] = true;
            };

            if (parallelFor != null)
            {
                parallelFor(numBandsInt, bandAction);
            }
            else
            {
                uint maxWorkers = numThreads < MAX_DEBLOCK_THREADS ? numThreads : MAX_DEBLOCK_THREADS;
                if (maxWorkers > numBands)
                    maxWorkers = numBands;

                var options = new ParallelOptions { MaxDegreeOfParallelism = (int)maxWorkers };
                Parallel.For(0, numBandsInt, options, bandAction);
            }

            for (int i = 0; i < numBandsInt; i++)
            {
                if (!completed[i])
                    return DeblockError.Internal;
            }

            return DeblockError.None;
        }

        private static void FilterBand(
            in DeblockGeometry g,
            ReadOnlySpan<byte> src,
            uint byBegin,
            uint byEnd,
            Span<byte> dstBand)
        {
            if (g.Width == 0u || g.Height == 0u)
                return;

            (uint y0U, _) = g.BandPixelRows(byBegin, byEnd);
            int width = (int)g.Width;
            int height = (int)g.Height;
            int fbw = (int)g.Fbw;
            int fbh = (int)g.Fbh;
            int y0 = (int)y0U;

            for (uint by = byBegin; by < byEnd; by++)
            {
                int py = (int)((ulong)by * (ulong)g.Fbh);
                for (uint bx = 0u; bx < g.NumBlocksX; bx++)
                {
                    int px = (int)((ulong)bx * (ulong)g.Fbw);
                    DeblockBlockRegionInterior(fbw, fbh, src, width, height, px, py, dstBand, y0);
                }
            }
        }

        private static void DeblockBlockRegionInterior(
            int fbw,
            int fbh,
            ReadOnlySpan<byte> src,
            int w,
            int h,
            int bx,
            int by,
            Span<byte> dst,
            int dstY0)
        {
            Debug.Assert(bx >= 0 && bx < w && by >= 0 && by < h && fbw >= 3 && fbh >= 3);

            int xLeft = bx;
            long xRightL = (long)bx + fbw - 1L;
            int yTop = by;
            long yBottomL = (long)by + fbh - 1L;
            int maxX = w - 1;
            int maxY = h - 1;

            // --- Four corners (basisu_transcoder.cpp): 5-tap cross (L + 2C + R + U + D + 3) / 6.
            WriteCorner(src, w, maxX, maxY, xLeft, yTop, dst, dstY0);
            if (xRightL < w)
                WriteCorner(src, w, maxX, maxY, (int)xRightL, yTop, dst, dstY0);
            if (yBottomL < h)
            {
                WriteCorner(src, w, maxX, maxY, xLeft, (int)yBottomL, dst, dstY0);
                if (xRightL < w)
                    WriteCorner(src, w, maxX, maxY, (int)xRightL, (int)yBottomL, dst, dstY0);
            }

            // --- Top and bottom rows strictly between corners (basisu_transcoder.cpp): vertical 3-tap (U, C, D).
            int xEnd = xRightL < w ? (int)xRightL : w;
            WriteHorizEdgeRow(src, w, maxY, xLeft + 1, xEnd, yTop, dst, dstY0);
            if (yBottomL < h)
                WriteHorizEdgeRow(src, w, maxY, xLeft + 1, xEnd, (int)yBottomL, dst, dstY0);

            // --- Left and right columns strictly between corners (basisu_transcoder.cpp): horizontal 3-tap (L, C, R).
            int yEnd = yBottomL < h ? (int)yBottomL : h;
            WriteVertEdgeCol(src, w, maxX, xLeft, yTop + 1, yEnd, dst, dstY0);
            if (xRightL < w)
                WriteVertEdgeCol(src, w, maxX, (int)xRightL, yTop + 1, yEnd, dst, dstY0);

            // --- Interior: copy directly from source (basisu_transcoder.cpp).
            if (xEnd > xLeft + 1)
            {
                int copyBytes = (xEnd - (xLeft + 1)) * 4;
                int xStart = xLeft + 1;
                for (int sy = yTop + 1; sy < yEnd; sy++)
                {
                    int sOfs = (sy * w + xStart) * 4;
                    int dOfs = ((sy - dstY0) * w + xStart) * 4;
                    src.Slice(sOfs, copyBytes).CopyTo(dst.Slice(dOfs, copyBytes));
                }
            }
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static void WriteCorner(
            ReadOnlySpan<byte> src,
            int w,
            int maxX,
            int maxY,
            int sx,
            int sy,
            Span<byte> dst,
            int dstY0)
        {
            int lx = sx > 0 ? sx - 1 : 0;
            int rx = sx < maxX ? sx + 1 : maxX;
            int uy = sy > 0 ? sy - 1 : 0;
            int dy = sy < maxY ? sy + 1 : maxY;

            int rowOfs = sy * w;
            int iL = (rowOfs + lx) * 4;
            int iC = (rowOfs + sx) * 4;
            int iR = (rowOfs + rx) * 4;
            int iU = (uy * w + sx) * 4;
            int iD = (dy * w + sx) * 4;
            int dOfs = ((sy - dstY0) * w + sx) * 4;

            dst[dOfs + 0] = CornerTap((uint)src[iL + 0] + 2u * src[iC + 0] + src[iR + 0] + src[iU + 0] + src[iD + 0]);
            dst[dOfs + 1] = CornerTap((uint)src[iL + 1] + 2u * src[iC + 1] + src[iR + 1] + src[iU + 1] + src[iD + 1]);
            dst[dOfs + 2] = CornerTap((uint)src[iL + 2] + 2u * src[iC + 2] + src[iR + 2] + src[iU + 2] + src[iD + 2]);
            dst[dOfs + 3] = CornerTap((uint)src[iL + 3] + 2u * src[iC + 3] + src[iR + 3] + src[iU + 3] + src[iD + 3]);
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static void WriteHorizEdgeRow(
            ReadOnlySpan<byte> src,
            int w,
            int maxY,
            int xBegin,
            int xEnd,
            int sy,
            Span<byte> dst,
            int dstY0)
        {
            if (xBegin >= xEnd)
                return;

            int uy = sy > 0 ? sy - 1 : 0;
            int dy = sy < maxY ? sy + 1 : maxY;
            int rowU = uy * w;
            int rowC = sy * w;
            int rowD = dy * w;
            int dstRow = (sy - dstY0) * w;

            for (int sx = xBegin; sx < xEnd; sx++)
            {
                int iU = (rowU + sx) * 4;
                int iC = (rowC + sx) * 4;
                int iD = (rowD + sx) * 4;
                int dOfs = (dstRow + sx) * 4;

                dst[dOfs + 0] = EdgeTap(src[iU + 0], src[iC + 0], src[iD + 0]);
                dst[dOfs + 1] = EdgeTap(src[iU + 1], src[iC + 1], src[iD + 1]);
                dst[dOfs + 2] = EdgeTap(src[iU + 2], src[iC + 2], src[iD + 2]);
                dst[dOfs + 3] = EdgeTap(src[iU + 3], src[iC + 3], src[iD + 3]);
            }
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static void WriteVertEdgeCol(
            ReadOnlySpan<byte> src,
            int w,
            int maxX,
            int sx,
            int yBegin,
            int yEnd,
            Span<byte> dst,
            int dstY0)
        {
            if (yBegin >= yEnd)
                return;

            int lx = sx > 0 ? sx - 1 : 0;
            int rx = sx < maxX ? sx + 1 : maxX;

            for (int sy = yBegin; sy < yEnd; sy++)
            {
                int row = sy * w;
                int iL = (row + lx) * 4;
                int iC = (row + sx) * 4;
                int iR = (row + rx) * 4;
                int dOfs = ((sy - dstY0) * w + sx) * 4;

                dst[dOfs + 0] = EdgeTap(src[iL + 0], src[iC + 0], src[iR + 0]);
                dst[dOfs + 1] = EdgeTap(src[iL + 1], src[iC + 1], src[iR + 1]);
                dst[dOfs + 2] = EdgeTap(src[iL + 2], src[iC + 2], src[iR + 2]);
                dst[dOfs + 3] = EdgeTap(src[iL + 3], src[iC + 3], src[iR + 3]);
            }
        }
    }
}
