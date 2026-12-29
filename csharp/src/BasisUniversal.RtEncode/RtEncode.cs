// RtEncode.cs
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

// C++: transcoder/basisu_transcoder.h & transcoder/basisu_rt_encode.inl (basisu_rt_encode_image, rt_encode_params)
// Rust: rust/rt-encode/src/lib.rs

using System;
using System.Buffers;
using System.Diagnostics;
using System.Runtime.CompilerServices;
using System.Threading.Tasks;
using BasisUniversal.Bc7f;
using BasisUniversal.Bc7fAstc;

[assembly: InternalsVisibleTo("BasisUniversal.Tests")]

namespace BasisUniversal.RtEncode
{
    /// <summary>
    /// Output GPU texture formats supported by the real-time raster encoder.
    /// C++: <c>transcoder_texture_format</c> | Rust: <c>rt_encode::Format</c>
    /// </summary>
    public enum RtFormat
    {
        /// <summary>BC7 RGBA (C++ <c>cTFBC7_RGBA</c>): <c>bc7f</c> real-time encoder.</summary>
        Bc7Rgba = 0,

        /// <summary>ASTC LDR 4x4 RGBA (C++ <c>cTFASTC_LDR_4x4_RGBA</c>): <c>bc7f::fast_pack_astc</c>.</summary>
        AstcLdr4x4Rgba = 1,
    }

    /// <summary>
    /// Caller validation errors for <see cref="RtEncoder.EncodeImage"/> and <see cref="RtEncoder.OutputSizeInBytes"/>.
    /// Checked before the first output write (output is untouched on any error), in the exact C++ check order.
    /// C++: <c>basisu_rt_encode_image()</c> return false | Rust: <c>rt_encode::Error</c>
    /// </summary>
    public enum RtEncodeError
    {
        /// <summary>Success (no error).</summary>
        None = 0,
        /// <summary>The format is not supported (see <see cref="RtEncoder.IsFormatSupported"/>).</summary>
        Unsupported = 1,
        /// <summary><c>width</c> or <c>height</c> is 0.</summary>
        ZeroSize = 2,
        /// <summary><c>numComps</c> is not in 1..4.</summary>
        NumComps = 3,
        /// <summary>A <see cref="RtEncodeParams"/> swizzle entry is not in 0..5 or <see cref="RtEncoder.SWIZZLE_DEFAULT"/> (0xFF).</summary>
        Swizzle = 4,
        /// <summary><see cref="RtEncodeParams.Bc7fFlags"/> is invalid.</summary>
        Bc7fFlags = 5,
        /// <summary><see cref="RtEncodeParams.AstcBc7fFlags"/> is invalid.</summary>
        AstcBc7fFlags = 6,
        /// <summary>A nonzero <c>srcRowPitchInBytes</c> is smaller than <c>width * numComps</c>.</summary>
        SrcPitch = 7,
        /// <summary>The source image size <c>(height - 1) * pitch + width * numComps</c> overflows address space (32-bit <see cref="uint.MaxValue"/> when <see cref="IntPtr.Size"/> &lt; 8; 64-bit <see cref="ulong.MaxValue"/> on 64-bit processes).</summary>
        SrcSizeOverflow = 8,
        /// <summary>The source buffer is shorter than <c>(height - 1) * pitch + width * numComps</c> bytes.</summary>
        SrcTooSmall = 9,
        /// <summary>A nonzero <c>dstRowPitchInBlocks</c> is smaller than <c>ceil(width / 4)</c>.</summary>
        DstPitch = 10,
        /// <summary>The output block count <c>(ceil(height / 4) - 1) * pitch + ceil(width / 4)</c> exceeds 32 bits.</summary>
        DstBlocksOverflow = 11,
        /// <summary>The output size in bytes overflows address space (32-bit <see cref="uint.MaxValue"/> when <see cref="IntPtr.Size"/> &lt; 8; 64-bit <see cref="long.MaxValue"/> on 64-bit processes).</summary>
        DstSizeOverflow = 12,
        /// <summary>The destination buffer holds fewer whole blocks (<c>dst.Length / 16</c>) than required.</summary>
        DstTooSmall = 13,
    }

    /// <summary>
    /// Real-time encoder settings. Both <see cref="CreateDefault"/> and <c>default(RtEncodeParams)</c> produce
    /// Unity-WebGL-safe defaults matching C++ <c>rt_encode_params::clear()</c> and Rust <c>Params::default()</c>
    /// (swizzle <c>(0xFF, 0xFF, 0xFF, 0xFF)</c>, <see cref="Bc7Flags.C_PACK_BC7_FLAG_DEFAULT"/>, and serial <c>Threads = 1</c>).
    /// C++: <c>basist::rt_encode_params</c> | Rust: <c>rt_encode::Params</c>
    /// </summary>
    public struct RtEncodeParams : IEquatable<RtEncodeParams>
    {
        // Bijective zero-default backing fields so default(RtEncodeParams) == CreateDefault():
        // - Swizzle bytes XORed with SWIZZLE_DEFAULT (0xFF)
        // - Flag masks XORed with C_PACK_BC7_FLAG_DEFAULT
        // - _threadsRaw swaps {0, 1}: raw 0 <-> Threads 1 (serial), raw 1 <-> Threads 0 (all CPUs)
        private byte _swizzle0Xor;
        private byte _swizzle1Xor;
        private byte _swizzle2Xor;
        private byte _swizzle3Xor;
        private uint _bc7fFlagsXor;
        private uint _astcBc7fFlagsXor;
        private int _threadsRaw;

        /// <summary>Output channel 0 (R) source: 0..3 (R/G/B/A), 4 (const 0), 5 (const 255), or 0xFF (default channel 0).</summary>
        public byte Swizzle0
        {
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            readonly get => unchecked((byte)(_swizzle0Xor ^ RtEncoder.SWIZZLE_DEFAULT));
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            set => _swizzle0Xor = unchecked((byte)(value ^ RtEncoder.SWIZZLE_DEFAULT));
        }

        /// <summary>Output channel 1 (G) source: 0..3 (R/G/B/A), 4 (const 0), 5 (const 255), or 0xFF (default channel 1).</summary>
        public byte Swizzle1
        {
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            readonly get => unchecked((byte)(_swizzle1Xor ^ RtEncoder.SWIZZLE_DEFAULT));
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            set => _swizzle1Xor = unchecked((byte)(value ^ RtEncoder.SWIZZLE_DEFAULT));
        }

        /// <summary>Output channel 2 (B) source: 0..3 (R/G/B/A), 4 (const 0), 5 (const 255), or 0xFF (default channel 2).</summary>
        public byte Swizzle2
        {
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            readonly get => unchecked((byte)(_swizzle2Xor ^ RtEncoder.SWIZZLE_DEFAULT));
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            set => _swizzle2Xor = unchecked((byte)(value ^ RtEncoder.SWIZZLE_DEFAULT));
        }

        /// <summary>Output channel 3 (A) source: 0..3 (R/G/B/A), 4 (const 0), 5 (const 255), or 0xFF (default channel 3).</summary>
        public byte Swizzle3
        {
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            readonly get => unchecked((byte)(_swizzle3Xor ^ RtEncoder.SWIZZLE_DEFAULT));
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            set => _swizzle3Xor = unchecked((byte)(value ^ RtEncoder.SWIZZLE_DEFAULT));
        }

        /// <summary>BC7 <c>bc7f</c> flag bitmask (<see cref="Bc7Flags"/>). Default: <see cref="Bc7Flags.C_PACK_BC7_FLAG_DEFAULT"/>.</summary>
        public uint Bc7fFlags
        {
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            readonly get => _bc7fFlagsXor ^ Bc7Flags.C_PACK_BC7_FLAG_DEFAULT;
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            set => _bc7fFlagsXor = value ^ Bc7Flags.C_PACK_BC7_FLAG_DEFAULT;
        }

        /// <summary>ASTC LDR 4x4 <c>bc7f</c> flag bitmask (<see cref="Bc7Flags"/>). Default: <see cref="Bc7Flags.C_PACK_BC7_FLAG_DEFAULT"/>.</summary>
        public uint AstcBc7fFlags
        {
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            readonly get => _astcBc7fFlagsXor ^ Bc7Flags.C_PACK_BC7_FLAG_DEFAULT;
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            set => _astcBc7fFlagsXor = value ^ Bc7Flags.C_PACK_BC7_FLAG_DEFAULT;
        }

        /// <summary>
        /// BC7: guarantees every fully opaque block (all 16 alphas == 255) decodes alpha 255 exactly
        /// (ORs <see cref="Bc7Flags.C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA"/> into <see cref="Bc7fFlags"/> after validation).
        /// </summary>
        public bool Bc7ExactOpaqueAlpha;

        /// <summary>
        /// Thread count: <c>1</c> (or any negative value) = pure serial on the calling thread with zero thread spawning
        /// (Unity-WebGL-safe default, including <c>default(RtEncodeParams)</c>, matching C++ <c>m_allow_job_pool = false</c>);
        /// <c>0</c> = all logical CPUs (<see cref="Environment.ProcessorCount"/>); <c>N &gt;= 2</c> = up to <c>N</c> workers
        /// (capped at <see cref="RtEncoder.MAX_THREADS"/>).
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
        /// Optional custom parallel-for dispatcher <c>(int bandCount, Action&lt;int&gt; body)</c> for Unity Jobs or Godot
        /// <c>WorkerThreadPool</c> integration. Invoked instead of CLR <see cref="Parallel.For(int, int, ParallelOptions, Action{int})"/>
        /// whenever banding activates (<see cref="Threads"/> is <c>0</c> or <c>&gt;= 2</c>, and the image has at least
        /// <see cref="RtEncoder.MIN_THREADED_BLOCKS"/> blocks and splits into &gt;= 2 bands). Setting <see cref="ParallelFor"/>
        /// alone while leaving <see cref="Threads"/> at its default <c>1</c> runs serially without invoking the delegate.
        /// <para>
        /// <b>Synchronization contract:</b> <see cref="ParallelFor"/> <b>must</b> execute every <c>body(bandIndex)</c>
        /// for <c>0 &lt;= bandIndex &lt; bandCount</c> and wait for all workers to finish synchronously before returning.
        /// Returning while worker threads are still executing causes use-after-return on pooled buffers.
        /// </para>
        /// </summary>
        public Action<int, Action<int>>? ParallelFor;

        /// <summary>Gets or sets all 4 swizzle channels as a tuple <c>(R, G, B, A)</c>.</summary>
        public (byte R, byte G, byte B, byte A) Swizzle
        {
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            readonly get => (Swizzle0, Swizzle1, Swizzle2, Swizzle3);
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            set
            {
                Swizzle0 = value.R;
                Swizzle1 = value.G;
                Swizzle2 = value.B;
                Swizzle3 = value.A;
            }
        }

        /// <summary>Returns default parameters matching C++ <c>rt_encode_params::clear()</c> and Rust <c>Params::default()</c>.</summary>
        public static RtEncodeParams CreateDefault()
        {
            return new RtEncodeParams
            {
                Swizzle0 = RtEncoder.SWIZZLE_DEFAULT,
                Swizzle1 = RtEncoder.SWIZZLE_DEFAULT,
                Swizzle2 = RtEncoder.SWIZZLE_DEFAULT,
                Swizzle3 = RtEncoder.SWIZZLE_DEFAULT,
                Bc7fFlags = Bc7Flags.C_PACK_BC7_FLAG_DEFAULT,
                AstcBc7fFlags = Bc7Flags.C_PACK_BC7_FLAG_DEFAULT,
                Bc7ExactOpaqueAlpha = false,
                Threads = 1,
                ParallelFor = null,
            };
        }

        /// <summary>Gets swizzle entry <paramref name="index"/> (0..3).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly byte GetSwizzle(int index)
        {
            return index switch
            {
                0 => Swizzle0,
                1 => Swizzle1,
                2 => Swizzle2,
                3 => Swizzle3,
                _ => throw new ArgumentOutOfRangeException(nameof(index)),
            };
        }

        /// <summary>Sets swizzle entry <paramref name="index"/> (0..3) to <paramref name="value"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public void SetSwizzle(int index, byte value)
        {
            switch (index)
            {
                case 0: Swizzle0 = value; break;
                case 1: Swizzle1 = value; break;
                case 2: Swizzle2 = value; break;
                case 3: Swizzle3 = value; break;
                default: throw new ArgumentOutOfRangeException(nameof(index));
            }
        }

        /// <summary>
        /// Matches C++ <c>rt_encode_params::set_high_quality()</c> for BC7/ASTC: sets <see cref="Bc7fFlags"/> to
        /// <see cref="Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL"/> when <paramref name="hq"/> is <c>true</c>,
        /// or <see cref="Bc7Flags.C_PACK_BC7_FLAG_DEFAULT"/> when <c>false</c>. All other fields are unchanged.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public void SetHighQuality(bool hq)
        {
            Bc7fFlags = hq
                ? Bc7Flags.C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL
                : Bc7Flags.C_PACK_BC7_FLAG_DEFAULT;
        }

        /// <summary>Builder helper: returns a copy with <see cref="SetHighQuality"/> applied.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly RtEncodeParams WithHighQuality(bool hq)
        {
            RtEncodeParams copy = this;
            copy.SetHighQuality(hq);
            return copy;
        }

        /// <summary>Builder helper: returns a copy with <see cref="Bc7fFlags"/> set.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly RtEncodeParams WithBc7fFlags(uint flags)
        {
            RtEncodeParams copy = this;
            copy.Bc7fFlags = flags;
            return copy;
        }

        /// <summary>Builder helper: returns a copy with <see cref="AstcBc7fFlags"/> set.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly RtEncodeParams WithAstcBc7fFlags(uint flags)
        {
            RtEncodeParams copy = this;
            copy.AstcBc7fFlags = flags;
            return copy;
        }

        /// <summary>Builder helper: returns a copy with <see cref="Bc7ExactOpaqueAlpha"/> set.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly RtEncodeParams WithBc7ExactOpaqueAlpha(bool on)
        {
            RtEncodeParams copy = this;
            copy.Bc7ExactOpaqueAlpha = on;
            return copy;
        }

        /// <summary>Builder helper: returns a copy with all 4 swizzle channels set.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly RtEncodeParams WithSwizzle(byte s0, byte s1, byte s2, byte s3)
        {
            RtEncodeParams copy = this;
            copy.Swizzle0 = s0;
            copy.Swizzle1 = s1;
            copy.Swizzle2 = s2;
            copy.Swizzle3 = s3;
            return copy;
        }

        /// <summary>Builder helper: returns a copy with <see cref="Threads"/> set.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly RtEncodeParams WithThreads(int threads)
        {
            RtEncodeParams copy = this;
            copy.Threads = threads;
            return copy;
        }

        /// <summary>Builder helper: returns a copy with <see cref="ParallelFor"/> set.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly RtEncodeParams WithParallelFor(Action<int, Action<int>>? parallelFor)
        {
            RtEncodeParams copy = this;
            copy.ParallelFor = parallelFor;
            return copy;
        }

        /// <summary>Returns <c>true</c> if both <see cref="Bc7fFlags"/> and <see cref="AstcBc7fFlags"/> are valid.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly bool AreFlagsValid()
        {
            return Bc7Flags.Bc7fFlagsValid(Bc7fFlags) && Bc7Flags.Bc7fFlagsValid(AstcBc7fFlags);
        }

        /// <inheritdoc />
        public readonly bool Equals(RtEncodeParams other)
        {
            return Swizzle0 == other.Swizzle0
                && Swizzle1 == other.Swizzle1
                && Swizzle2 == other.Swizzle2
                && Swizzle3 == other.Swizzle3
                && Bc7fFlags == other.Bc7fFlags
                && AstcBc7fFlags == other.AstcBc7fFlags
                && Bc7ExactOpaqueAlpha == other.Bc7ExactOpaqueAlpha
                && Threads == other.Threads
                && Equals(ParallelFor, other.ParallelFor);
        }

        /// <inheritdoc />
        public readonly override bool Equals(object? obj) => obj is RtEncodeParams other && Equals(other);

        /// <inheritdoc />
        public readonly override int GetHashCode()
        {
            var hc = new HashCode();
            hc.Add(Swizzle0);
            hc.Add(Swizzle1);
            hc.Add(Swizzle2);
            hc.Add(Swizzle3);
            hc.Add(Bc7fFlags);
            hc.Add(AstcBc7fFlags);
            hc.Add(Bc7ExactOpaqueAlpha);
            hc.Add(Threads);
            hc.Add(ParallelFor);
            return hc.ToHashCode();
        }

        public static bool operator ==(RtEncodeParams a, RtEncodeParams b) => a.Equals(b);
        public static bool operator !=(RtEncodeParams a, RtEncodeParams b) => !a.Equals(b);
    }

    /// <summary>
    /// Pure managed, zero-<c>unsafe</c> real-time raster encoder for BC7 RGBA and ASTC LDR 4x4 RGBA.
    /// Byte-identical to C++ <c>basisu_rt_encode_image()</c> and Rust <c>rt_encode::encode_image()</c>
    /// for every valid input, with identical caller validation errors and check order.
    /// </summary>
    public static class RtEncoder
    {
        /// <summary>Per-entry default sentinel for swizzle (C++ <c>cRTSwizzleDefault = 0xFF</c>): resolves to channel index <c>i</c>.</summary>
        public const byte SWIZZLE_DEFAULT = 0xFF;

        /// <summary>Swizzle constant-0 channel value (<c>4</c>).</summary>
        public const byte SWIZZLE_ZERO = 4;

        /// <summary>Swizzle constant-255 channel value (<c>5</c>).</summary>
        public const byte SWIZZLE_ONE = 5;

        /// <summary>Images with fewer than this many blocks are always encoded serially (C++ <c>BASISU_RT_ENCODE_MIN_THREADED_BLOCKS</c>).</summary>
        public const uint MIN_THREADED_BLOCKS = 1024u;

        /// <summary>Minimum blocks per band of a threaded encode (C++ <c>BASISU_RT_ENCODE_MIN_BLOCKS_PER_BAND</c>).</summary>
        public const uint MIN_BLOCKS_PER_BAND = 64u;

        /// <summary>Maximum threads one encode uses (the C++ band rule's <c>min(total_threads, 1024)</c> cap).</summary>
        public const uint MAX_THREADS = 1024u;

        // Maximum single managed byte[] allocation length on .NET (Array.MaxLength = 0x7FFFFFC7).
        private const int MaxManagedArrayLength = 0x7FFFFFC7;

        /// <summary>Returns <c>true</c> if <paramref name="fmt"/> is supported by <see cref="EncodeImage"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool IsFormatSupported(RtFormat fmt)
        {
            return fmt == RtFormat.Bc7Rgba || fmt == RtFormat.AstcLdr4x4Rgba;
        }

        /// <summary>Bytes per output block (C++ <c>basis_get_bytes_per_block_or_pixel()</c>): 16 for all supported formats.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int BytesPerBlock(RtFormat fmt)
        {
            return fmt switch
            {
                RtFormat.Bc7Rgba => 16,
                RtFormat.AstcLdr4x4Rgba => 16,
                _ => 0,
            };
        }

        /// <summary>Validates a <c>bc7f</c> flag bitmask (C++ <c>rt_enc::bc7f_flags_valid()</c>).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static bool IsBc7fFlagsValid(uint flags) => Bc7Flags.Bc7fFlagsValid(flags);

        /// <summary>Returns a human-readable diagnostic message matching Rust <c>rt_encode::Error</c> / C++ <c>basisu_rt_encode_image()</c>.</summary>
        public static string GetErrorMessage(RtEncodeError error)
        {
            return error switch
            {
                RtEncodeError.None => "ok",
                RtEncodeError.Unsupported => "fmt isn't supported (see IsFormatSupported())",
                RtEncodeError.ZeroSize => "width or height is 0",
                RtEncodeError.NumComps => "num_comps must be 1-4",
                RtEncodeError.Swizzle => "swizzle values must be 0-5 or SWIZZLE_DEFAULT (0xFF)",
                RtEncodeError.Bc7fFlags => "bc7f_flags is invalid",
                RtEncodeError.AstcBc7fFlags => "astc_bc7f_flags is invalid",
                RtEncodeError.SrcPitch => "src_row_pitch_in_bytes is smaller than width * num_comps",
                RtEncodeError.SrcSizeOverflow => "the source image's size doesn't fit in address space",
                RtEncodeError.SrcTooSmall => "the source slice is smaller than the source image",
                RtEncodeError.DstPitch => "dst_row_pitch_in_blocks is smaller than ceil(width / 4)",
                RtEncodeError.DstBlocksOverflow => "the output size in blocks doesn't fit in 32 bits",
                RtEncodeError.DstSizeOverflow => "the output size in bytes doesn't fit in address space",
                RtEncodeError.DstTooSmall => "dst is too small",
                _ => "unknown rt_encode error",
            };
        }

        /// <summary>
        /// Aligns <paramref name="width"/> and <paramref name="height"/> up to multiples of 4.
        /// Overflow-safe: a side above <c>uint.MaxValue - 3</c> is returned unchanged.
        /// Rust: <c>rt_encode::padded_dimensions()</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static (uint PaddedWidth, uint PaddedHeight) PaddedDimensions(uint width, uint height)
        {
            return (AlignUp4OrSame(width), AlignUp4OrSame(height));
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static uint AlignUp4OrSame(uint v)
        {
            if (v > uint.MaxValue - 3u)
                return v;
            return (v + 3u) & ~3u;
        }

        /// <summary>
        /// Computes the required destination buffer size in bytes for <paramref name="width"/> x <paramref name="height"/>
        /// with <paramref name="dstRowPitchInBlocks"/> (0 = tight): <c>((ceil(height/4) - 1) * pitch + ceil(width/4)) * 16</c>.
        /// C++: output half of <c>rt_enc::validate()</c> | Rust: <c>rt_encode::output_size_in_bytes()</c>
        /// </summary>
        public static RtEncodeError OutputSizeInBytes(
            RtFormat fmt,
            uint width,
            uint height,
            uint dstRowPitchInBlocks,
            out long totalBytes)
        {
            totalBytes = 0L;
            if (!IsFormatSupported(fmt))
                return RtEncodeError.Unsupported;
            if (width == 0u || height == 0u)
                return RtEncodeError.ZeroSize;

            RtEncodeError err = ComputeDstLayout(width, height, dstRowPitchInBlocks, BytesPerBlock(fmt), out DstLayout layout);
            if (err != RtEncodeError.None)
                return err;

            totalBytes = layout.TotalBytes;
            return RtEncodeError.None;
        }

        /// <summary>
        /// Encodes a <paramref name="width"/> x <paramref name="height"/> raster image (<paramref name="numComps"/> 1..4 bytes/texel)
        /// into <paramref name="dst"/>. Validates all inputs before writing a single byte to <paramref name="dst"/>.
        /// Serial (<c>Threads == 1</c>) performs zero heap allocations; when multi-band parallelism activates on a raw
        /// <see cref="Span{T}"/>, rents temporary buffers from <see cref="ArrayPool{T}.Shared"/> and copies only active
        /// block rows back into <paramref name="dst"/> (leaving inter-row and trailing padding untouched).
        /// For zero-copy multi-threaded encoding, use the <see cref="Memory{T}"/> or <c>byte[]</c> overload.
        /// C++: <c>basisu_rt_encode_image()</c> | Rust: <c>rt_encode::encode_image()</c>
        /// </summary>
        public static RtEncodeError EncodeImage(
            RtFormat fmt,
            ReadOnlySpan<byte> src,
            uint width,
            uint height,
            uint numComps,
            uint srcRowPitchInBytes,
            Span<byte> dst,
            uint dstRowPitchInBlocks,
            in RtEncodeParams encodeParams)
        {
            if (!IsFormatSupported(fmt))
                return RtEncodeError.Unsupported;

            RtEncodeError err = Validate(
                fmt,
                src.Length,
                width,
                height,
                numComps,
                srcRowPitchInBytes,
                dstRowPitchInBlocks,
                in encodeParams,
                out JobDesc job);
            if (err != RtEncodeError.None)
                return err;

            if (job.NeededBlocks > (ulong)(dst.Length / job.BytesPerBlock))
                return RtEncodeError.DstTooSmall;

            Debug.Assert(job.SpanBytes <= dst.Length);
            Debug.Assert(job.SrcNeeded <= src.Length);

            Bc7fCommon.Init();

            bool overlaps = src.Slice(0, job.SrcNeeded).Overlaps(dst.Slice(0, job.SpanBytes));
            uint totalThreads = EffectiveThreads(encodeParams.Threads);
            uint? rowsPerBandOpt = BlockRowsPerBand(job.NumBlocksX, job.NumBlocksY, totalThreads);

            if (!rowsPerBandOpt.HasValue || job.SrcNeeded > MaxManagedArrayLength || job.SpanBytes > MaxManagedArrayLength)
            {
                if (!overlaps)
                {
                    EncodeRows(in job, src, 0u, job.NumBlocksY, dst);
                    return RtEncodeError.None;
                }

                if (job.SrcNeeded > MaxManagedArrayLength)
                    throw new ArgumentException("Overlapping src and dst spans exceeding max managed array length are not supported.", nameof(src));

                byte[]? serialSrcRented = null;
                try
                {
                    serialSrcRented = ArrayPool<byte>.Shared.Rent(job.SrcNeeded);
                    src.Slice(0, job.SrcNeeded).CopyTo(serialSrcRented);
                    EncodeRows(in job, serialSrcRented.AsSpan(0, job.SrcNeeded), 0u, job.NumBlocksY, dst);
                }
                finally
                {
                    if (serialSrcRented is not null)
                        ArrayPool<byte>.Shared.Return(serialSrcRented);
                }

                return RtEncodeError.None;
            }

            uint rowsPerBand = rowsPerBandOpt.Value;
            byte[]? srcRented = null;
            byte[]? dstRented = null;
            try
            {
                srcRented = ArrayPool<byte>.Shared.Rent(job.SrcNeeded);
                dstRented = ArrayPool<byte>.Shared.Rent(job.SpanBytes);
                src.Slice(0, job.SrcNeeded).CopyTo(srcRented);
                RunParallel(
                    in job,
                    new ReadOnlyMemory<byte>(srcRented, 0, job.SrcNeeded),
                    new Memory<byte>(dstRented, 0, job.SpanBytes),
                    rowsPerBand,
                    totalThreads,
                    encodeParams.ParallelFor);

                // Copy only the encoded block rows back into dst so padding between rows (and past the last block) stays untouched.
                int rowBytes = unchecked((int)(job.NumBlocksX * (uint)job.BytesPerBlock));
                if (job.RowPitchBytes == rowBytes)
                {
                    dstRented.AsSpan(0, job.SpanBytes).CopyTo(dst);
                }
                else
                {
                    int nby = unchecked((int)job.NumBlocksY);
                    int pitch = job.RowPitchBytes;
                    for (int by = 0; by < nby; by++)
                    {
                        int rowOfs = by * pitch;
                        dstRented.AsSpan(rowOfs, rowBytes).CopyTo(dst.Slice(rowOfs, rowBytes));
                    }
                }
            }
            finally
            {
                if (dstRented is not null)
                    ArrayPool<byte>.Shared.Return(dstRented);
                if (srcRented is not null)
                    ArrayPool<byte>.Shared.Return(srcRented);
            }

            return RtEncodeError.None;
        }

        /// <summary>
        /// Zero-copy <see cref="ReadOnlyMemory{T}"/> / <see cref="Memory{T}"/> overload of <see cref="EncodeImage"/>.
        /// When <paramref name="src"/> and <paramref name="dst"/> do not overlap, parallel bands read directly from
        /// <paramref name="src"/> and write directly into disjoint block rows of <paramref name="dst"/> with zero full-image
        /// copies and zero <c>unsafe</c> code. Overlapping <paramref name="src"/> and <paramref name="dst"/> are safely
        /// handled by snapshotting <paramref name="src"/> into a temporary pooled buffer so serial and parallel output remain
        /// race-free and bit-exact. Custom <see cref="MemoryManager{T}"/> implementations must support thread-safe
        /// <c>.Span</c> access when <see cref="RtEncodeParams.Threads"/> enables parallel banding.
        /// </summary>
        public static RtEncodeError EncodeImage(
            RtFormat fmt,
            ReadOnlyMemory<byte> src,
            uint width,
            uint height,
            uint numComps,
            uint srcRowPitchInBytes,
            Memory<byte> dst,
            uint dstRowPitchInBlocks,
            in RtEncodeParams encodeParams)
        {
            if (!IsFormatSupported(fmt))
                return RtEncodeError.Unsupported;

            RtEncodeError err = Validate(
                fmt,
                src.Length,
                width,
                height,
                numComps,
                srcRowPitchInBytes,
                dstRowPitchInBlocks,
                in encodeParams,
                out JobDesc job);
            if (err != RtEncodeError.None)
                return err;

            if (job.NeededBlocks > (ulong)(dst.Length / job.BytesPerBlock))
                return RtEncodeError.DstTooSmall;

            Bc7fCommon.Init();

            ReadOnlySpan<byte> srcSpan = src.Span;
            Span<byte> dstSpan = dst.Span;
            bool overlaps = srcSpan.Slice(0, job.SrcNeeded).Overlaps(dstSpan.Slice(0, job.SpanBytes));

            uint totalThreads = EffectiveThreads(encodeParams.Threads);
            uint? rowsPerBandOpt = BlockRowsPerBand(job.NumBlocksX, job.NumBlocksY, totalThreads);

            if (!overlaps)
            {
                if (!rowsPerBandOpt.HasValue)
                {
                    EncodeRows(in job, srcSpan, 0u, job.NumBlocksY, dstSpan);
                    return RtEncodeError.None;
                }

                RunParallel(in job, src, dst, rowsPerBandOpt.Value, totalThreads, encodeParams.ParallelFor);
                return RtEncodeError.None;
            }

            if (job.SrcNeeded > MaxManagedArrayLength)
                throw new ArgumentException("Overlapping src and dst buffers exceeding max managed array length are not supported.", nameof(src));

            byte[]? srcRented = null;
            try
            {
                srcRented = ArrayPool<byte>.Shared.Rent(job.SrcNeeded);
                srcSpan.Slice(0, job.SrcNeeded).CopyTo(srcRented);
                if (!rowsPerBandOpt.HasValue)
                {
                    EncodeRows(in job, srcRented.AsSpan(0, job.SrcNeeded), 0u, job.NumBlocksY, dstSpan);
                }
                else
                {
                    RunParallel(
                        in job,
                        new ReadOnlyMemory<byte>(srcRented, 0, job.SrcNeeded),
                        dst,
                        rowsPerBandOpt.Value,
                        totalThreads,
                        encodeParams.ParallelFor);
                }
            }
            finally
            {
                if (srcRented is not null)
                    ArrayPool<byte>.Shared.Return(srcRented);
            }

            return RtEncodeError.None;
        }

        /// <summary>
        /// Zero-copy <c>byte[]</c> overload of <see cref="EncodeImage"/>.
        /// Encodes directly from <paramref name="src"/> into <paramref name="dst"/> with zero full-image copies.
        /// Throws <see cref="ArgumentNullException"/> if <paramref name="src"/> or <paramref name="dst"/> is <c>null</c>.
        /// </summary>
        public static RtEncodeError EncodeImage(
            RtFormat fmt,
            byte[] src,
            uint width,
            uint height,
            uint numComps,
            uint srcRowPitchInBytes,
            byte[] dst,
            uint dstRowPitchInBlocks,
            in RtEncodeParams encodeParams)
        {
            if (src is null)
                throw new ArgumentNullException(nameof(src));
            if (dst is null)
                throw new ArgumentNullException(nameof(dst));

            return EncodeImage(fmt, new ReadOnlyMemory<byte>(src), width, height, numComps, srcRowPitchInBytes, new Memory<byte>(dst), dstRowPitchInBlocks, in encodeParams);
        }

        /// <summary>
        /// Zero-copy <c>byte[]</c> slice overload of <see cref="EncodeImage"/>.
        /// Throws <see cref="ArgumentNullException"/> or <see cref="ArgumentOutOfRangeException"/> if array slice bounds are invalid.
        /// </summary>
        public static RtEncodeError EncodeImage(
            RtFormat fmt,
            byte[] src,
            int srcOffset,
            int srcLength,
            uint width,
            uint height,
            uint numComps,
            uint srcRowPitchInBytes,
            byte[] dst,
            int dstOffset,
            int dstLength,
            uint dstRowPitchInBlocks,
            in RtEncodeParams encodeParams)
        {
            if (src is null)
                throw new ArgumentNullException(nameof(src));
            if (dst is null)
                throw new ArgumentNullException(nameof(dst));

            var srcMem = new ReadOnlyMemory<byte>(src, srcOffset, srcLength);
            var dstMem = new Memory<byte>(dst, dstOffset, dstLength);
            return EncodeImage(fmt, srcMem, width, height, numComps, srcRowPitchInBytes, dstMem, dstRowPitchInBlocks, in encodeParams);
        }

        // ---------------------------------------------------------------------
        // Validation & layout (C++ rt_enc::validate(), Rust lib.rs)
        // ---------------------------------------------------------------------

        private struct DstLayout
        {
            public uint NumBlocksX;
            public uint NumBlocksY;
            public long RowPitchBytes;
            public ulong TotalBlocks;
            public long TotalBytes;
        }

        private static RtEncodeError ComputeDstLayout(
            uint width,
            uint height,
            uint dstRowPitchInBlocks,
            int bytesPerBlock,
            out DstLayout layout)
        {
            layout = default;

            uint nbx = (uint)(((ulong)width + 3ul) >> 2);
            uint nby = (uint)(((ulong)height + 3ul) >> 2);
            ulong dstPitch = dstRowPitchInBlocks != 0u ? (ulong)dstRowPitchInBlocks : (ulong)nbx;
            if (dstPitch < (ulong)nbx)
                return RtEncodeError.DstPitch;

            // (nby - 1) * dstPitch + nbx < 2^63: cannot overflow ulong.
            ulong totalBlocks = (ulong)(nby - 1u) * dstPitch + (ulong)nbx;
            if (totalBlocks > 0xFFFF_FFFFul)
                return RtEncodeError.DstBlocksOverflow;

            ulong bpb = (ulong)bytesPerBlock;
            ulong totalBytesU64 = totalBlocks * bpb;
            ulong sizeMax = IntPtr.Size >= 8 ? (ulong)long.MaxValue : uint.MaxValue;
            if (totalBytesU64 > sizeMax)
                return RtEncodeError.DstSizeOverflow;

            // With 2+ block rows, dstPitch * bpb <= totalBytes fits sizeMax; 1 row never uses pitch.
            ulong rowPitch = nby > 1u ? dstPitch : (ulong)nbx;
            ulong rowPitchBytesU64 = rowPitch * bpb;
            if (rowPitchBytesU64 > sizeMax)
                return RtEncodeError.DstSizeOverflow;

            layout = new DstLayout
            {
                NumBlocksX = nbx,
                NumBlocksY = nby,
                RowPitchBytes = (long)rowPitchBytesU64,
                TotalBlocks = totalBlocks,
                TotalBytes = (long)totalBytesU64,
            };
            return RtEncodeError.None;
        }

        private struct SrcDesc
        {
            public uint Width;
            public uint Height;
            public int NumComps;
            public int Pitch;
            public int Ofs0, Ofs1, Ofs2, Ofs3;
            public byte And0, And1, And2, And3;
            public byte Or0, Or1, Or2, Or3;
            public bool Identity4;

            public static SrcDesc Create(uint width, uint height, uint numComps, int pitch, byte s0, byte s1, byte s2, byte s3)
            {
                var d = new SrcDesc
                {
                    Width = width,
                    Height = height,
                    NumComps = (int)numComps,
                    Pitch = pitch,
                    Identity4 = numComps == 4u && s0 == 0 && s1 == 1 && s2 == 2 && s3 == 3,
                };

                InitChannel(numComps, s0, out d.Ofs0, out d.And0, out d.Or0);
                InitChannel(numComps, s1, out d.Ofs1, out d.And1, out d.Or1);
                InitChannel(numComps, s2, out d.Ofs2, out d.And2, out d.Or2);
                InitChannel(numComps, s3, out d.Ofs3, out d.And3, out d.Or3);
                return d;
            }

            private static void InitChannel(uint numComps, byte s, out int ofs, out byte andMask, out byte orMask)
            {
                Debug.Assert(s <= 5);
                if (s >= 4)
                {
                    ofs = 0;
                    andMask = 0;
                    orMask = s == 5 ? (byte)0xFF : (byte)0;
                    return;
                }

                int o = numComps switch
                {
                    1u => s < 3 ? 0 : -1,      // gray: g,g,g,255
                    2u => s < 3 ? 0 : 1,       // gray+alpha: g,g,g,a
                    3u => s < 3 ? (int)s : -1, // RGB: r,g,b,255
                    _ => (int)s,               // RGBA
                };

                if (o < 0)
                {
                    ofs = 0;
                    andMask = 0;
                    orMask = 0xFF;
                }
                else
                {
                    ofs = o;
                    andMask = 0xFF;
                    orMask = 0;
                }
            }

            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            private readonly ColorRgba FetchTexel(ReadOnlySpan<byte> pixels, int baseOfs)
            {
                byte r = (byte)((pixels[baseOfs + Ofs0] & And0) | Or0);
                byte g = (byte)((pixels[baseOfs + Ofs1] & And1) | Or1);
                byte b = (byte)((pixels[baseOfs + Ofs2] & And2) | Or2);
                byte a = (byte)((pixels[baseOfs + Ofs3] & And3) | Or3);
                return new ColorRgba(r, g, b, a);
            }

            public readonly void FetchBlock(ReadOnlySpan<byte> pixels, uint bx, uint by, Span<ColorRgba> px)
            {
                ulong x0 = (ulong)bx * 4ul;
                ulong y0 = (ulong)by * 4ul;
                int nc = NumComps;
                int pitch = Pitch;

                if (x0 + 3ul < (ulong)Width && y0 + 3ul < (ulong)Height)
                {
                    int blockOfs = (int)(y0 * (ulong)pitch + x0 * (ulong)nc);
                    if (Identity4)
                    {
                        for (int y = 0; y < 4; y++)
                        {
                            int rowOfs = blockOfs + y * pitch;
                            int dstRow = y * 4;
                            for (int x = 0; x < 4; x++)
                            {
                                int p = rowOfs + x * 4;
                                px[dstRow + x] = new ColorRgba(pixels[p], pixels[p + 1], pixels[p + 2], pixels[p + 3]);
                            }
                        }
                    }
                    else
                    {
                        for (int y = 0; y < 4; y++)
                        {
                            int rowOfs = blockOfs + y * pitch;
                            int dstRow = y * 4;
                            for (int x = 0; x < 4; x++)
                            {
                                px[dstRow + x] = FetchTexel(pixels, rowOfs + x * nc);
                            }
                        }
                    }
                    return;
                }

                // Partial right/bottom edge block: clamp to last column/row.
                ulong maxX = (ulong)(Width - 1u);
                ulong maxY = (ulong)(Height - 1u);
                int xo0 = (int)(Math.Min(x0, maxX) * (ulong)nc);
                int xo1 = (int)(Math.Min(x0 + 1ul, maxX) * (ulong)nc);
                int xo2 = (int)(Math.Min(x0 + 2ul, maxX) * (ulong)nc);
                int xo3 = (int)(Math.Min(x0 + 3ul, maxX) * (ulong)nc);

                for (int y = 0; y < 4; y++)
                {
                    ulong sy = Math.Min(y0 + (ulong)y, maxY);
                    int rowOfs = (int)(sy * (ulong)pitch);
                    int dstRow = y * 4;
                    px[dstRow + 0] = FetchTexel(pixels, rowOfs + xo0);
                    px[dstRow + 1] = FetchTexel(pixels, rowOfs + xo1);
                    px[dstRow + 2] = FetchTexel(pixels, rowOfs + xo2);
                    px[dstRow + 3] = FetchTexel(pixels, rowOfs + xo3);
                }
            }
        }

        private struct JobDesc
        {
            public SrcDesc Src;
            public RtFormat Format;
            public int BytesPerBlock;
            public uint NumBlocksX;
            public uint NumBlocksY;
            public int RowPitchBytes;
            public ulong NeededBlocks;
            public int SpanBytes;
            public int SrcNeeded;
            public uint Bc7fFlags;
            public uint AstcBc7fFlags;
            public bool AlphaConst255;
        }

        private static RtEncodeError Validate(
            RtFormat fmt,
            int srcLength,
            uint width,
            uint height,
            uint numComps,
            uint srcRowPitchInBytes,
            uint dstRowPitchInBlocks,
            in RtEncodeParams encodeParams,
            out JobDesc job)
        {
            job = default;

            if (width == 0u || height == 0u)
                return RtEncodeError.ZeroSize;
            if (numComps < 1u || numComps > 4u)
                return RtEncodeError.NumComps;

            if ((encodeParams.Swizzle0 > 5 && encodeParams.Swizzle0 != SWIZZLE_DEFAULT)
                || (encodeParams.Swizzle1 > 5 && encodeParams.Swizzle1 != SWIZZLE_DEFAULT)
                || (encodeParams.Swizzle2 > 5 && encodeParams.Swizzle2 != SWIZZLE_DEFAULT)
                || (encodeParams.Swizzle3 > 5 && encodeParams.Swizzle3 != SWIZZLE_DEFAULT))
            {
                return RtEncodeError.Swizzle;
            }

            if (!Bc7Flags.Bc7fFlagsValid(encodeParams.Bc7fFlags))
                return RtEncodeError.Bc7fFlags;
            if (!Bc7Flags.Bc7fFlagsValid(encodeParams.AstcBc7fFlags))
                return RtEncodeError.AstcBc7fFlags;

            // Source layout check (exact C++ / Rust order).
            ulong rowBytes = (ulong)width * (ulong)numComps;
            ulong srcPitch = srcRowPitchInBytes != 0u ? (ulong)srcRowPitchInBytes : rowBytes;
            if (srcPitch < rowBytes)
                return RtEncodeError.SrcPitch;

            ulong sizeMax = IntPtr.Size >= 8 ? ulong.MaxValue : uint.MaxValue;
            if (rowBytes > sizeMax || (ulong)(height - 1u) > (sizeMax - rowBytes) / srcPitch)
                return RtEncodeError.SrcSizeOverflow;

            ulong srcNeededU64 = (ulong)(height - 1u) * srcPitch + rowBytes;
            if (srcNeededU64 > (ulong)(uint)srcLength)
                return RtEncodeError.SrcTooSmall;

            int bpb = BytesPerBlock(fmt);
            RtEncodeError dstErr = ComputeDstLayout(width, height, dstRowPitchInBlocks, bpb, out DstLayout d);
            if (dstErr != RtEncodeError.None)
                return dstErr;

            // With height == 1, pitch is never multiplied by a nonzero row (so clamp safely to int.MaxValue).
            int pitchInt = height > 1u ? (int)srcPitch : (srcPitch <= int.MaxValue ? (int)srcPitch : int.MaxValue);

            byte s0 = encodeParams.Swizzle0 == SWIZZLE_DEFAULT ? (byte)0 : encodeParams.Swizzle0;
            byte s1 = encodeParams.Swizzle1 == SWIZZLE_DEFAULT ? (byte)1 : encodeParams.Swizzle1;
            byte s2 = encodeParams.Swizzle2 == SWIZZLE_DEFAULT ? (byte)2 : encodeParams.Swizzle2;
            byte s3 = encodeParams.Swizzle3 == SWIZZLE_DEFAULT ? (byte)3 : encodeParams.Swizzle3;

            SrcDesc srcDesc = SrcDesc.Create(width, height, numComps, pitchInt, s0, s1, s2, s3);

            // Note: dst.Length check happens in caller right after Validate() (matching Rust & C++ check order).
            // RowPitchBytes / SpanBytes are only used after dst.Length >= TotalBytes succeeds, where both fit in int.
            job = new JobDesc
            {
                Src = srcDesc,
                Format = fmt,
                BytesPerBlock = bpb,
                NumBlocksX = d.NumBlocksX,
                NumBlocksY = d.NumBlocksY,
                RowPitchBytes = d.RowPitchBytes <= int.MaxValue ? (int)d.RowPitchBytes : 0,
                NeededBlocks = d.TotalBlocks,
                SpanBytes = d.TotalBytes <= int.MaxValue ? (int)d.TotalBytes : 0,
                SrcNeeded = (int)srcNeededU64,
                Bc7fFlags = encodeParams.Bc7fFlags | (encodeParams.Bc7ExactOpaqueAlpha ? Bc7Flags.C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA : 0u),
                AstcBc7fFlags = encodeParams.AstcBc7fFlags,
                AlphaConst255 = srcDesc.Or3 == 0xFF,
            };
            return RtEncodeError.None;
        }

        internal static RtEncodeError ValidateForTests(
            RtFormat fmt,
            int srcLength,
            uint width,
            uint height,
            uint numComps,
            uint srcRowPitchInBytes,
            uint dstRowPitchInBlocks,
            in RtEncodeParams encodeParams,
            out bool alphaConst255)
        {
            RtEncodeError err = Validate(
                fmt,
                srcLength,
                width,
                height,
                numComps,
                srcRowPitchInBytes,
                dstRowPitchInBlocks,
                in encodeParams,
                out JobDesc job);
            alphaConst255 = err == RtEncodeError.None && job.AlphaConst255;
            return err;
        }

        // ---------------------------------------------------------------------
        // Encoding & banding (C++ rt_enc::encode_block/encode_rows/block_rows_per_band/run)
        // ---------------------------------------------------------------------

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static void EncodeBlock(in JobDesc job, ReadOnlySpan<ColorRgba> px, Span<byte> outBlock16)
        {
            if (job.Format == RtFormat.Bc7Rgba)
            {
                if (job.AlphaConst255)
                    Bc7fAnalytical.FastPackBc7AutoRgb(outBlock16, px, job.Bc7fFlags);
                else
                    Bc7fAnalytical.FastPackBc7AutoRgba(outBlock16, px, job.Bc7fFlags);
            }
            else
            {
                _ = Bc7fAstcEncoder.FastPackAstc(outBlock16, px, job.AstcBc7fFlags);
            }
        }

        private static void EncodeRows(
            in JobDesc job,
            ReadOnlySpan<byte> srcPixels,
            uint byBegin,
            uint byEnd,
            Span<byte> dstSpan)
        {
            Span<ColorRgba> px = stackalloc ColorRgba[16];
            uint nbx = job.NumBlocksX;
            int bpb = job.BytesPerBlock;
            int rowPitch = job.RowPitchBytes;

            for (uint by = byBegin; by < byEnd; by++)
            {
                int rowOfs = unchecked((int)(by * (uint)rowPitch));
                for (uint bx = 0u; bx < nbx; bx++)
                {
                    job.Src.FetchBlock(srcPixels, bx, by, px);
                    int blkOfs = rowOfs + unchecked((int)(bx * (uint)bpb));
                    EncodeBlock(in job, px, dstSpan.Slice(blkOfs, 16));
                }
            }
        }

        /// <summary>
        /// Computes block rows per band for <paramref name="totalThreads"/> threads, or <c>null</c> to encode serially.
        /// Mirrors C++ <c>rt_enc::block_rows_per_band()</c> and Rust <c>block_rows_per_band()</c> identically.
        /// </summary>
        internal static uint? BlockRowsPerBand(uint numBlocksX, uint numBlocksY, uint totalThreads)
        {
            if ((ulong)numBlocksX * (ulong)numBlocksY < (ulong)MIN_THREADED_BLOCKS)
                return null;
            if (totalThreads <= 1u)
                return null;

            uint cappedThreads = totalThreads < MAX_THREADS ? totalThreads : MAX_THREADS;
            uint targetNumBands = cappedThreads * 4u;
            uint denomX = numBlocksX > 1u ? numBlocksX : 1u;
            ulong minBlockRows = ((ulong)MIN_BLOCKS_PER_BAND + (ulong)numBlocksX - 1ul) / (ulong)denomX;
            uint minRows = (uint)(minBlockRows < (ulong)numBlocksY ? minBlockRows : (ulong)numBlocksY);
            uint ceilDiv = (uint)(((ulong)numBlocksY + (ulong)targetNumBands - 1ul) / (ulong)targetNumBands);
            uint rows = ceilDiv > minRows ? ceilDiv : minRows;
            if (rows < 1u)
                rows = 1u;

            return rows < numBlocksY ? rows : (uint?)null;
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

        private static void RunParallel(
            in JobDesc job,
            ReadOnlyMemory<byte> srcMem,
            Memory<byte> dstMem,
            uint rowsPerBand,
            uint totalThreads,
            Action<int, Action<int>>? parallelFor)
        {
            JobDesc jobCopy = job;
            uint numBands = (uint)(((ulong)jobCopy.NumBlocksY + (ulong)rowsPerBand - 1ul) / (ulong)rowsPerBand);
            int numBandsInt = (int)numBands;

            Action<int> bandAction = bandIndex =>
            {
                if (bandIndex < 0 || bandIndex >= numBandsInt)
                    throw new ArgumentOutOfRangeException(nameof(bandIndex));

                uint byBegin = (uint)bandIndex * rowsPerBand;
                ulong byEndU64 = (ulong)byBegin + (ulong)rowsPerBand;
                uint byEnd = byEndU64 < (ulong)jobCopy.NumBlocksY ? (uint)byEndU64 : jobCopy.NumBlocksY;
                EncodeRows(in jobCopy, srcMem.Span, byBegin, byEnd, dstMem.Span);
            };

            if (parallelFor != null)
            {
                parallelFor(numBandsInt, bandAction);
                return;
            }

            uint maxWorkersU = totalThreads < MAX_THREADS ? totalThreads : MAX_THREADS;
            if (maxWorkersU > numBands)
                maxWorkersU = numBands;

            var options = new ParallelOptions { MaxDegreeOfParallelism = (int)maxWorkersU };
            Parallel.For(0, numBandsInt, options, bandAction);
        }
    }
}
