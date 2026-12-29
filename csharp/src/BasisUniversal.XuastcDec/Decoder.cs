// Decoder.cs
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

// C++: basist::ktx2_transcoder::transcode_image_level (basisu_transcoder.cpp)
// Rust: rust/xuastc-dec/src/decoder.rs

using System;
using System.Collections.Generic;
using System.Runtime.CompilerServices;
using BasisUniversal.AstcHelpers;
using BasisUniversal.XuastcDec.Ktx2;
using BasisUniversal.XuastcDec.Xuastc;

namespace BasisUniversal.XuastcDec
{
    /// <summary>
    /// How the RGBA8 / BC7 output is deblocked.
    /// Rust: <c>xuastc_dec::Deblocking</c>
    /// </summary>
    public enum Deblocking
    {
        /// <summary>The file decides: deblock iff its <c>DeblockFilterID</c> key gives filter index 1.</summary>
        FileDefault = 0,
        /// <summary>Always deblock. C++: <c>cDecodeFlagsForceDeblockFiltering</c>.</summary>
        ForceOn = 1,
        /// <summary>Never deblock. C++: <c>cDecodeFlagsNoDeblockFiltering</c>.</summary>
        ForceOff = 2,
    }

    /// <summary>Extension helpers for <see cref="Deblocking"/>.</summary>
    public static class DeblockingExtensions
    {
        /// <summary>The C++ decode flags this choice corresponds to.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint DecodeFlags(this Deblocking deblocking) => deblocking switch
        {
            Deblocking.FileDefault => 0u,
            Deblocking.ForceOn => Deblock.DECODE_FLAGS_FORCE_DEBLOCK_FILTERING,
            Deblocking.ForceOff => Deblock.DECODE_FLAGS_NO_DEBLOCK_FILTERING,
            _ => 0u,
        };
    }

    /// <summary>
    /// Decode parameters for <see cref="Decoder"/>.
    /// Both <see cref="CreateDefault"/> and <c>default(DecodeParams)</c> select Unity-WebGL-safe serial execution
    /// (<see cref="Threads"/> = <c>1</c>); set <see cref="Threads"/> = <c>0</c> explicitly to opt into
    /// auto-CPU-count multithreading.
    /// Rust: <c>xuastc_dec::DecodeParams</c>
    /// </summary>
    public struct DecodeParams : IEquatable<DecodeParams>
    {
        /// <summary>RGBA8 / BC7 deblocking policy (ignored by ASTC passthrough). Default: <see cref="Deblocking.FileDefault"/>.</summary>
        public Deblocking Deblocking;

        // Involution over {0, 1}: raw 0 <-> Threads 1 (serial default), raw 1 <-> Threads 0 (all CPUs),
        // all other values stored verbatim so default(DecodeParams) == CreateDefault().
        private int _threadsRaw;

        /// <summary>
        /// Thread count: <c>1</c> (or any negative value) = pure serial on the calling thread with zero thread spawning
        /// (Unity-WebGL-safe default, including <c>default(DecodeParams)</c>); <c>0</c> = all logical CPUs
        /// (<see cref="Environment.ProcessorCount"/>); <c>N &gt;= 2</c> = up to <c>N</c> workers for striped decoding,
        /// deblocking, and BC7 band encoding.
        /// Output bytes never depend on <see cref="Threads"/>.
        /// </summary>
        public int Threads
        {
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            readonly get => _threadsRaw == 0 ? 1 : (_threadsRaw == 1 ? 0 : _threadsRaw);
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            set => _threadsRaw = value == 1 ? 0 : (value == 0 ? 1 : value);
        }

        /// <summary>
        /// Budget: the most image pixels (<c>width * height</c>) an image may have, checked before opening the stream
        /// or allocating. <c>null</c> = <see cref="Decoder.DEFAULT_MAX_PIXELS"/> (16384 x 16384).
        /// </summary>
        public ulong? MaxPixels;

        /// <summary>
        /// BC7 output (<see cref="Decoder.TryDecodeBc7"/>) only: C++ <c>cDecodeFlagsHighQuality</c>
        /// (<c>C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL</c>) instead of default <c>C_PACK_BC7_FLAG_DEFAULT</c>.
        /// </summary>
        public bool Bc7HighQuality;

        /// <summary>
        /// BC7 output only: C++ <c>cDecodeFlagsBC7ExactOpaqueAlpha</c> (<c>C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA</c>):
        /// every opaque 4x4 block decodes with alpha 255 exactly.
        /// </summary>
        public bool Bc7ExactOpaqueAlpha;

        /// <summary>
        /// Optional custom parallel-for dispatcher <c>(int itemCount, Action&lt;int&gt; body)</c> for Unity Jobs or Godot
        /// <c>WorkerThreadPool</c> integration. Invoked instead of CLR <c>Parallel.For</c> for multi-stripe decoding,
        /// multi-band deblocking, and multi-band BC7 encoding whenever <see cref="Threads"/> is <c>0</c> or <c>&gt;= 2</c>
        /// and work splits into &gt;= 2 items. Setting <see cref="ParallelFor"/> while leaving <see cref="Threads"/> at its
        /// default <c>1</c> runs serially without invoking the delegate.
        /// <para>
        /// <b>Synchronization contract:</b> <see cref="ParallelFor"/> <b>must</b> execute every <c>body(index)</c>
        /// for <c>0 &lt;= index &lt; itemCount</c> and wait for all workers to finish synchronously before returning.
        /// </para>
        /// </summary>
        public Action<int, Action<int>>? ParallelFor;

        /// <summary>Returns Unity-WebGL-safe serial defaults (<c>Threads = 1</c>, file-default deblocking, default pixel budget).</summary>
        public static DecodeParams CreateDefault()
        {
            return new DecodeParams
            {
                Deblocking = Deblocking.FileDefault,
                Threads = 1,
                MaxPixels = null,
                Bc7HighQuality = false,
                Bc7ExactOpaqueAlpha = false,
                ParallelFor = null,
            };
        }

        /// <summary>Builder helper: returns a copy with <see cref="Deblocking"/> set.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly DecodeParams WithDeblocking(Deblocking deblocking)
        {
            DecodeParams copy = this;
            copy.Deblocking = deblocking;
            return copy;
        }

        /// <summary>Builder helper: returns a copy with <see cref="Threads"/> set.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly DecodeParams WithThreads(int threads)
        {
            DecodeParams copy = this;
            copy.Threads = threads;
            return copy;
        }

        /// <summary>Builder helper: returns a copy with <see cref="MaxPixels"/> set.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly DecodeParams WithMaxPixels(ulong? maxPixels)
        {
            DecodeParams copy = this;
            copy.MaxPixels = maxPixels;
            return copy;
        }

        /// <summary>Builder helper: returns a copy with <see cref="Bc7HighQuality"/> set.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly DecodeParams WithBc7HighQuality(bool on)
        {
            DecodeParams copy = this;
            copy.Bc7HighQuality = on;
            return copy;
        }

        /// <summary>Builder helper: returns a copy with <see cref="Bc7ExactOpaqueAlpha"/> set.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly DecodeParams WithBc7ExactOpaqueAlpha(bool on)
        {
            DecodeParams copy = this;
            copy.Bc7ExactOpaqueAlpha = on;
            return copy;
        }

        /// <summary>Builder helper: returns a copy with <see cref="ParallelFor"/> set.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly DecodeParams WithParallelFor(Action<int, Action<int>>? parallelFor)
        {
            DecodeParams copy = this;
            copy.ParallelFor = parallelFor;
            return copy;
        }

        /// <summary>The effective pixel budget.</summary>
        public readonly ulong PixelBudget => MaxPixels ?? Decoder.DEFAULT_MAX_PIXELS;

        /// <summary>
        /// The effective thread count: <c>0</c> -&gt; <see cref="Environment.ProcessorCount"/> (&gt;= 1);
        /// negative or <c>1</c> -&gt; <c>1</c>; <c>&gt;= 2</c> -&gt; <see cref="Threads"/>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly uint EffectiveThreads()
        {
            if (Threads == 0)
            {
                int n = Environment.ProcessorCount;
                return n > 1 ? (uint)n : 1u;
            }
            if (Threads <= 1)
                return 1u;
            return (uint)Threads;
        }

        /// <inheritdoc />
        public readonly bool Equals(DecodeParams other) =>
            Deblocking == other.Deblocking
            && Threads == other.Threads
            && MaxPixels == other.MaxPixels
            && Bc7HighQuality == other.Bc7HighQuality
            && Bc7ExactOpaqueAlpha == other.Bc7ExactOpaqueAlpha
            && Equals(ParallelFor, other.ParallelFor);

        /// <inheritdoc />
        public readonly override bool Equals(object? obj) => obj is DecodeParams other && Equals(other);

        /// <inheritdoc />
        public readonly override int GetHashCode() =>
            HashCode.Combine(Deblocking, Threads, MaxPixels, Bc7HighQuality, Bc7ExactOpaqueAlpha, ParallelFor);

        /// <summary>Value equality.</summary>
        public static bool operator ==(DecodeParams left, DecodeParams right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(DecodeParams left, DecodeParams right) => !left.Equals(right);
    }

    /// <summary>
    /// Variant discriminator of <see cref="DecodeError"/>.
    /// Rust: <c>xuastc_dec::DecodeError</c>
    /// </summary>
    public enum DecodeErrorCode
    {
        /// <summary>No error.</summary>
        None = 0,
        /// <summary>The KTX2 container was rejected.</summary>
        Ktx2 = 1,
        /// <summary>Caller error: the image index (level, layer, face) is out of range.</summary>
        IndexOutOfRange = 2,
        /// <summary>The image's XUASTC LDR stream was rejected (or disagreed with the container).</summary>
        Stream = 3,
        /// <summary>A decoded logical block could not be decoded to texels.</summary>
        BlockDecode = 4,
        /// <summary>A decoded logical block could not be packed to a physical ASTC block.</summary>
        BlockPack = 5,
        /// <summary>The deblocking filter refused the image.</summary>
        Deblock = 6,
        /// <summary>The image exceeds the caller's pixel budget (<see cref="DecodeParams.MaxPixels"/>).</summary>
        TooLarge = 7,
        /// <summary>An output buffer could not be allocated.</summary>
        OutOfMemory = 8,
        /// <summary>An internal invariant failed.</summary>
        Internal = 9,
    }

    /// <summary>
    /// Why an image could not be opened or decoded by <see cref="Decoder"/>.
    /// Rust: <c>xuastc_dec::DecodeError</c>
    /// </summary>
    public readonly struct DecodeError : IEquatable<DecodeError>
    {
        /// <summary>No error sentinel.</summary>
        public static readonly DecodeError Ok = default;

        private readonly uint _level;
        private readonly uint _layer;
        private readonly uint _face;
        private readonly uint _bx;
        private readonly uint _by;
        private readonly ulong _pixels;
        private readonly ulong _maxPixels;
        private readonly Ktx2Error _ktx2;
        private readonly XuastcError _stream;
        private readonly AstcError _astc;
        private readonly DeblockError _deblock;
        private readonly string? _detail;

        /// <summary>The specific error variant.</summary>
        public DecodeErrorCode Code { get; }

        private DecodeError(
            DecodeErrorCode code,
            uint level = 0u,
            uint layer = 0u,
            uint face = 0u,
            uint bx = 0u,
            uint by = 0u,
            ulong pixels = 0ul,
            ulong maxPixels = 0ul,
            Ktx2Error ktx2 = default,
            XuastcError stream = default,
            AstcError astc = AstcError.None,
            DeblockError deblock = DeblockError.None,
            string? detail = null)
        {
            Code = code;
            _level = level;
            _layer = layer;
            _face = face;
            _bx = bx;
            _by = by;
            _pixels = pixels;
            _maxPixels = maxPixels;
            _ktx2 = ktx2;
            _stream = stream;
            _astc = astc;
            _deblock = deblock;
            _detail = detail;
        }

        /// <summary>True when <see cref="Code"/> is <see cref="DecodeErrorCode.None"/>.</summary>
        public bool IsOk => Code == DecodeErrorCode.None;

        /// <summary>High-level error category matching Rust <c>DecodeError::kind()</c>.</summary>
        public DecodeErrorKind ErrorKind => Code switch
        {
            DecodeErrorCode.None => DecodeErrorKind.None,
            DecodeErrorCode.Ktx2 => _ktx2.ErrorKind,
            DecodeErrorCode.IndexOutOfRange => DecodeErrorKind.InvalidArgument,
            DecodeErrorCode.Stream => _stream.ErrorKind,
            DecodeErrorCode.BlockDecode => DecodeErrorKind.CorruptData,
            DecodeErrorCode.BlockPack => DecodeErrorKind.CorruptData,
            DecodeErrorCode.Deblock => _deblock.GetKind(),
            DecodeErrorCode.TooLarge => DecodeErrorKind.LimitExceeded,
            DecodeErrorCode.OutOfMemory => DecodeErrorKind.OutOfMemory,
            DecodeErrorCode.Internal => DecodeErrorKind.Internal,
            _ => DecodeErrorKind.Internal,
        };

        /// <summary>Underlying KTX2 error when <see cref="Code"/> is <see cref="DecodeErrorCode.Ktx2"/>.</summary>
        public Ktx2Error Ktx2Error => _ktx2;
        /// <summary>Mip level index.</summary>
        public uint Level => _level;
        /// <summary>Array layer index.</summary>
        public uint Layer => _layer;
        /// <summary>Cube face index.</summary>
        public uint Face => _face;
        /// <summary>Block column for <see cref="DecodeErrorCode.BlockDecode"/> / <see cref="DecodeErrorCode.BlockPack"/>.</summary>
        public uint Bx => _bx;
        /// <summary>Block row for <see cref="DecodeErrorCode.BlockDecode"/> / <see cref="DecodeErrorCode.BlockPack"/>.</summary>
        public uint By => _by;
        /// <summary>Underlying stream error when <see cref="Code"/> is <see cref="DecodeErrorCode.Stream"/>.</summary>
        public XuastcError StreamError => _stream;
        /// <summary>Underlying ASTC error for <see cref="DecodeErrorCode.BlockDecode"/> / <see cref="DecodeErrorCode.BlockPack"/>.</summary>
        public AstcError AstcError => _astc;
        /// <summary>Underlying deblock error when <see cref="Code"/> is <see cref="DecodeErrorCode.Deblock"/>.</summary>
        public DeblockError DeblockError => _deblock;
        /// <summary>Image pixel count for <see cref="DecodeErrorCode.TooLarge"/>.</summary>
        public ulong Pixels => _pixels;
        /// <summary>Pixel budget for <see cref="DecodeErrorCode.TooLarge"/>.</summary>
        public ulong MaxPixels => _maxPixels;
        /// <summary>Detail message for <see cref="DecodeErrorCode.Internal"/>.</summary>
        public string? Detail => _detail;

        /// <summary>Creates a <see cref="DecodeErrorCode.Ktx2"/> error.</summary>
        public static DecodeError FromKtx2(Ktx2Error err) => new DecodeError(DecodeErrorCode.Ktx2, ktx2: err);

        /// <summary>Creates a <see cref="DecodeErrorCode.IndexOutOfRange"/> error.</summary>
        public static DecodeError IndexOutOfRange(uint level, uint layer, uint face) =>
            new DecodeError(DecodeErrorCode.IndexOutOfRange, level: level, layer: layer, face: face);

        /// <summary>Creates a <see cref="DecodeErrorCode.Stream"/> error.</summary>
        public static DecodeError Stream(uint level, uint layer, uint face, XuastcError err) =>
            new DecodeError(DecodeErrorCode.Stream, level: level, layer: layer, face: face, stream: err);

        /// <summary>Creates a <see cref="DecodeErrorCode.BlockDecode"/> error.</summary>
        public static DecodeError BlockDecode(uint level, uint layer, uint face, uint bx, uint by, AstcError err) =>
            new DecodeError(DecodeErrorCode.BlockDecode, level: level, layer: layer, face: face, bx: bx, by: by, astc: err);

        /// <summary>Creates a <see cref="DecodeErrorCode.BlockPack"/> error.</summary>
        public static DecodeError BlockPack(uint level, uint layer, uint face, uint bx, uint by, AstcError err) =>
            new DecodeError(DecodeErrorCode.BlockPack, level: level, layer: layer, face: face, bx: bx, by: by, astc: err);

        /// <summary>Creates a <see cref="DecodeErrorCode.Deblock"/> error.</summary>
        public static DecodeError DeblockFailure(DeblockError err) =>
            new DecodeError(DecodeErrorCode.Deblock, deblock: err);

        /// <summary>Creates a <see cref="DecodeErrorCode.TooLarge"/> error.</summary>
        public static DecodeError TooLarge(ulong pixels, ulong maxPixels) =>
            new DecodeError(DecodeErrorCode.TooLarge, pixels: pixels, maxPixels: maxPixels);

        /// <summary>Creates a <see cref="DecodeErrorCode.OutOfMemory"/> error.</summary>
        public static DecodeError OutOfMemory() => new DecodeError(DecodeErrorCode.OutOfMemory);

        /// <summary>Creates a <see cref="DecodeErrorCode.Internal"/> error.</summary>
        public static DecodeError Internal(string message) =>
            new DecodeError(DecodeErrorCode.Internal, detail: message ?? string.Empty);

        /// <inheritdoc />
        public override string ToString()
        {
            return Code switch
            {
                DecodeErrorCode.None => "ok",
                DecodeErrorCode.Ktx2 => _ktx2.ToString(),
                DecodeErrorCode.IndexOutOfRange => FormattableString.Invariant($"image (level {_level}, layer {_layer}, face {_face}) out of range"),
                DecodeErrorCode.Stream => FormattableString.Invariant($"level {_level} layer {_layer} face {_face}: {_stream}"),
                DecodeErrorCode.BlockDecode => FormattableString.Invariant($"level {_level} layer {_layer} face {_face}: block ({_bx}, {_by}) texel decode failed: {_astc}"),
                DecodeErrorCode.BlockPack => FormattableString.Invariant($"level {_level} layer {_layer} face {_face}: block ({_bx}, {_by}) ASTC pack failed: {_astc}"),
                DecodeErrorCode.Deblock => FormattableString.Invariant($"deblocking: {_deblock.Describe()}"),
                DecodeErrorCode.TooLarge => FormattableString.Invariant($"image of {_pixels} pixels exceeds the budget of {_maxPixels}"),
                DecodeErrorCode.OutOfMemory => "out of memory",
                DecodeErrorCode.Internal => FormattableString.Invariant($"internal error: {_detail}"),
                _ => "unknown decode error",
            };
        }

        /// <inheritdoc />
        public bool Equals(DecodeError other) =>
            Code == other.Code
            && _level == other._level
            && _layer == other._layer
            && _face == other._face
            && _bx == other._bx
            && _by == other._by
            && _pixels == other._pixels
            && _maxPixels == other._maxPixels
            && _ktx2.Equals(other._ktx2)
            && _stream.Equals(other._stream)
            && _astc == other._astc
            && _deblock == other._deblock
            && string.Equals(_detail, other._detail, StringComparison.Ordinal);

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is DecodeError other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode()
        {
            var hc = new HashCode();
            hc.Add(Code);
            hc.Add(_level);
            hc.Add(_layer);
            hc.Add(_face);
            hc.Add(_bx);
            hc.Add(_by);
            hc.Add(_pixels);
            hc.Add(_maxPixels);
            hc.Add(_ktx2);
            hc.Add(_stream);
            hc.Add(_astc);
            hc.Add(_deblock);
            hc.Add(_detail);
            return hc.ToHashCode();
        }

        /// <summary>Value equality.</summary>
        public static bool operator ==(DecodeError left, DecodeError right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(DecodeError left, DecodeError right) => !left.Equals(right);
    }

    /// <summary>
    /// Exception thrown by throwing overloads of <see cref="Decoder"/>.
    /// </summary>
    public sealed class DecodeException : Exception
    {
        /// <summary>The structured <see cref="DecodeError"/>.</summary>
        public DecodeError Error { get; }

        /// <summary>Initializes a new instance of <see cref="DecodeException"/>.</summary>
        public DecodeException()
            : base("XUASTC decode error")
        {
            Error = DecodeError.Internal("XUASTC decode error");
        }

        /// <summary>Initializes a new instance of <see cref="DecodeException"/> with a message.</summary>
        public DecodeException(string message)
            : base(message)
        {
            Error = DecodeError.Internal(message ?? "XUASTC decode error");
        }

        /// <summary>Initializes a new instance of <see cref="DecodeException"/> with a message and inner exception.</summary>
        public DecodeException(string message, Exception innerException)
            : base(message, innerException)
        {
            Error = DecodeError.Internal(message ?? "XUASTC decode error");
        }

        /// <summary>Initializes a new instance of <see cref="DecodeException"/> from a <see cref="DecodeError"/>.</summary>
        public DecodeException(DecodeError error)
            : base(error.ToString())
        {
            Error = error;
        }
    }

    /// <summary>
    /// An image decoded to physical ASTC blocks.
    /// Rust: <c>xuastc_dec::AstcImage</c>
    /// </summary>
    public sealed class AstcImage
    {
        /// <summary>Image width in texels (the level's KTX2 width).</summary>
        public readonly uint Width;
        /// <summary>Image height in texels.</summary>
        public readonly uint Height;
        /// <summary>Block width.</summary>
        public readonly uint BlockWidth;
        /// <summary>Block height.</summary>
        public readonly uint BlockHeight;
        /// <summary>Blocks per row.</summary>
        public readonly uint NumBlocksX;
        /// <summary>Block rows.</summary>
        public readonly uint NumBlocksY;
        /// <summary><c>NumBlocksX * NumBlocksY</c> 16-byte physical blocks, raster order (the <c>.astc</c> payload).</summary>
        public readonly byte[] Blocks;
        /// <summary>The level stream's facts and header.</summary>
        public readonly LevelInfo LevelInfo;

        internal AstcImage(
            uint width,
            uint height,
            uint blockWidth,
            uint blockHeight,
            uint numBlocksX,
            uint numBlocksY,
            byte[] blocks,
            LevelInfo levelInfo)
        {
            Width = width;
            Height = height;
            BlockWidth = blockWidth;
            BlockHeight = blockHeight;
            NumBlocksX = numBlocksX;
            NumBlocksY = numBlocksY;
            Blocks = blocks;
            LevelInfo = levelInfo;
        }

        /// <summary>
        /// The image as an <c>.astc</c> file (ARM / astcenc container): 16-byte header followed by <see cref="Blocks"/>.
        /// </summary>
        public byte[] ToAstcFile()
        {
            if (!TryToAstcFile(out byte[] file, out DecodeError error))
                throw new DecodeException(error);
            return file;
        }

        /// <summary>Fallible <c>.astc</c> file builder.</summary>
        public bool TryToAstcFile(out byte[] file, out DecodeError error)
        {
            long totalLen = 16L + Blocks.Length;
            if (totalLen > int.MaxValue)
            {
                file = Array.Empty<byte>();
                error = DecodeError.OutOfMemory();
                return false;
            }
            try
            {
                var buf = new byte[(int)totalLen];
                buf[0] = 0x13;
                buf[1] = 0xAB;
                buf[2] = 0xA1;
                buf[3] = 0x5C;
                buf[4] = unchecked((byte)BlockWidth);
                buf[5] = unchecked((byte)BlockHeight);
                buf[6] = 1;
                WriteU24Le(buf, 7, Width);
                WriteU24Le(buf, 10, Height);
                WriteU24Le(buf, 13, 1u);
                Buffer.BlockCopy(Blocks, 0, buf, 16, Blocks.Length);
                file = buf;
                error = DecodeError.Ok;
                return true;
            }
            catch (OutOfMemoryException)
            {
                file = Array.Empty<byte>();
                error = DecodeError.OutOfMemory();
                return false;
            }
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static void WriteU24Le(byte[] dst, int ofs, uint v)
        {
            unchecked
            {
                dst[ofs + 0] = (byte)(v & 0xFFu);
                dst[ofs + 1] = (byte)((v >> 8) & 0xFFu);
                dst[ofs + 2] = (byte)((v >> 16) & 0xFFu);
            }
        }
    }

    /// <summary>
    /// An image decoded to RGBA8.
    /// Rust: <c>xuastc_dec::Rgba8Image</c>
    /// </summary>
    public sealed class Rgba8Image
    {
        /// <summary>Width in pixels (the level's KTX2 width).</summary>
        public readonly uint Width;
        /// <summary>Height in pixels.</summary>
        public readonly uint Height;
        /// <summary><c>Width * Height * 4</c> bytes, R G B A, rows top to bottom, no padding.</summary>
        public readonly byte[] Pixels;
        /// <summary>True if the deblocking filter was applied.</summary>
        public readonly bool Deblocked;
        /// <summary>The level stream's facts and header (<see cref="LevelHeader.SrgbDecodeProfile"/> chose sRGB8 vs LDR8).</summary>
        public readonly LevelInfo LevelInfo;

        internal Rgba8Image(uint width, uint height, byte[] pixels, bool deblocked, LevelInfo levelInfo)
        {
            Width = width;
            Height = height;
            Pixels = pixels;
            Deblocked = deblocked;
            LevelInfo = levelInfo;
        }
    }

    /// <summary>
    /// An XUASTC LDR <c>.ktx2</c> file opened for decoding to physical ASTC blocks, RGBA8 pixels, or BC7 blocks.
    /// <para>
    /// Arithmetic-only files (syntaxes 0 and 3) decode with <c>zstd: null</c> (zero external dependencies).
    /// Zstd files (syntaxes 1, 2, 4, 5) require an <see cref="IZstdDecompressor"/> (e.g. <c>ZstdSharpDecompressor.Instance</c>).
    /// </para>
    /// C++: <c>basist::ktx2_transcoder</c> | Rust: <c>xuastc_dec::Decoder</c>
    /// </summary>
    public sealed partial class Decoder
    {
        /// <summary>
        /// Default pixel budget (<see cref="DecodeParams.MaxPixels"/> == <c>null</c>): 16384 x 16384 = 2^28 pixels.
        /// </summary>
        public const ulong DEFAULT_MAX_PIXELS = 16384ul * 16384ul;

        internal static readonly XuastcError SinkFailed = XuastcError.Internal("decoder sink failed (error stored in the sink)");
        private const int MaxBlockBytes = (int)(AstcConstants.MAX_BLOCK_DIM * AstcConstants.MAX_BLOCK_DIM * 4u);

        private readonly Ktx2.Ktx2 _ktx2;
        private readonly IZstdDecompressor? _zstd;

        private Decoder(Ktx2.Ktx2 ktx2, IZstdDecompressor? zstd)
        {
            _ktx2 = ktx2;
            _zstd = zstd;
        }

        /// <summary>Opens <paramref name="data"/> without throwing.</summary>
        public static bool TryOpen(
            ReadOnlyMemory<byte> data,
            out Decoder? decoder,
            out DecodeError error,
            IZstdDecompressor? zstd = null)
        {
            DetOps.EnsureFpEnvironmentChecked();
            if (!BasisUniversal.XuastcDec.Ktx2.Ktx2.TryParse(data, out BasisUniversal.XuastcDec.Ktx2.Ktx2? ktx2, out Ktx2Error kerr) || ktx2 is null)
            {
                decoder = null;
                error = DecodeError.FromKtx2(kerr);
                return false;
            }
            decoder = new Decoder(ktx2, zstd);
            error = DecodeError.Ok;
            return true;
        }

        /// <summary><c>byte[]</c> convenience overload of <see cref="TryOpen(ReadOnlyMemory{byte}, out Decoder?, out DecodeError, IZstdDecompressor?)"/>.</summary>
        public static bool TryOpen(
            byte[]? data,
            out Decoder? decoder,
            out DecodeError error,
            IZstdDecompressor? zstd = null) =>
            TryOpen(data is null ? ReadOnlyMemory<byte>.Empty : new ReadOnlyMemory<byte>(data), out decoder, out error, zstd);

        /// <summary>Opens <paramref name="data"/>, throwing <see cref="DecodeException"/> on error.</summary>
        public static Decoder Open(ReadOnlyMemory<byte> data, IZstdDecompressor? zstd = null)
        {
            if (!TryOpen(data, out Decoder? decoder, out DecodeError error, zstd) || decoder is null)
                throw new DecodeException(error);
            return decoder;
        }

        /// <summary><c>byte[]</c> convenience overload of <see cref="Open(ReadOnlyMemory{byte}, IZstdDecompressor?)"/>.</summary>
        public static Decoder Open(byte[]? data, IZstdDecompressor? zstd = null) =>
            Open(data is null ? ReadOnlyMemory<byte>.Empty : new ReadOnlyMemory<byte>(data), zstd);

        /// <summary>Wraps an already parsed <see cref="Ktx2.Ktx2"/> container.</summary>
        public static Decoder FromKtx2(Ktx2.Ktx2 ktx2, IZstdDecompressor? zstd = null)
        {
            DetOps.EnsureFpEnvironmentChecked();
            if (ktx2 is null)
                throw new ArgumentNullException(nameof(ktx2));
            return new Decoder(ktx2, zstd);
        }

        /// <summary>The parsed KTX2 container.</summary>
        public Ktx2.Ktx2 Ktx2 => _ktx2;

        /// <summary>The configured <see cref="IZstdDecompressor"/>, or <c>null</c> for arithmetic-only decoding.</summary>
        public IZstdDecompressor? Zstd => _zstd;

        /// <summary>
        /// Every image as <c>(Level, Layer, Face)</c>, level-major (level 0 first; within a level by layer, then face).
        /// </summary>
        public IEnumerable<(uint Level, uint Layer, uint Face)> GetImageIds()
        {
            uint levels = _ktx2.Levels;
            uint layers = _ktx2.Layers > 0u ? _ktx2.Layers : 1u;
            uint faces = _ktx2.Faces;
            for (uint l = 0u; l < levels; l++)
            {
                for (uint y = 0u; y < layers; y++)
                {
                    for (uint f = 0u; f < faces; f++)
                    {
                        yield return (l, y, f);
                    }
                }
            }
        }

        /// <summary>True if the RGBA8 / BC7 output will deblock under <paramref name="deblocking"/>.</summary>
        public bool WillDeblock(Deblocking deblocking) =>
            Deblock.Ktx2WillDeblock(
                DeblockTarget.NonAstc,
                _ktx2.BlockWidth,
                _ktx2.BlockHeight,
                deblocking.DecodeFlags(),
                _ktx2.DeblockingFilterIndex);

        /// <summary>
        /// Validates the stream of image <c>(level, layer, face)</c> and returns its <see cref="LevelInfo"/> without
        /// decoding blocks (does decompress Zstd side streams to validate them).
        /// </summary>
        public bool TryInspect(uint level, uint layer, uint face, out LevelInfo info, out DecodeError error)
        {
            info = default;
            if (!TryGetImage(level, layer, face, out Ktx2Image img, out error))
                return false;
            if (!TryPrepare(in img, ulong.MaxValue, out PreparedLevel? prep, out error) || prep is null)
                return false;
            info = prep.Info;
            return true;
        }

        /// <summary>Throwing overload of <see cref="TryInspect"/>.</summary>
        public LevelInfo Inspect(uint level, uint layer, uint face)
        {
            if (!TryInspect(level, layer, face, out LevelInfo info, out DecodeError error))
                throw new DecodeException(error);
            return info;
        }

        /// <summary>
        /// Decodes image <c>(level, layer, face)</c> to physical ASTC blocks of the source block size (passthrough; never deblocked).
        /// </summary>
        public bool TryDecodeAstc(
            uint level,
            uint layer,
            uint face,
            in DecodeParams decodeParams,
            out AstcImage? image,
            out DecodeError error)
        {
            image = null;
            if (!TryGetImage(level, layer, face, out Ktx2Image img, out error))
                return false;
            if (!TryPrepare(in img, decodeParams.PixelBudget, out PreparedLevel? prep, out error) || prep is null)
                return false;

            uint nbx = img.BlocksX;
            IReadOnlyList<StripeRows> stripeRows = prep.StripeRows;
            var sinks = new AstcSink[stripeRows.Count];
            for (int i = 0; i < stripeRows.Count; i++)
            {
                StripeRows r = stripeRows[i];
                ulong capU64 = (ulong)(r.EndRow - r.FirstRow) * (ulong)nbx * 16ul;
                int cap = capU64 > (ulong)int.MaxValue ? int.MaxValue : (int)capU64;
                sinks[i] = new AstcSink(cap, r.FirstRow, nbx);
            }

            if (!TryRunSinks(in img, prep, in decodeParams, sinks, s => s.Err, pack: true, out error))
                return false;

            ulong total = (ulong)nbx * (ulong)img.BlocksY * 16ul;
            var bands = new GrowByteBuffer[sinks.Length];
            for (int i = 0; i < sinks.Length; i++)
                bands[i] = sinks[i].Out;
            if (!TryConcatBands(bands, total, out byte[] blocks, out error))
                return false;

            image = new AstcImage(
                img.Width,
                img.Height,
                img.BlockWidth,
                img.BlockHeight,
                nbx,
                img.BlocksY,
                blocks,
                prep.Info);
            return true;
        }

        /// <summary>
        /// Decodes image <c>(level, layer, face)</c> to physical ASTC blocks using default parameters
        /// (<see cref="DecodeParams.CreateDefault"/>: Unity-WebGL-safe serial <c>Threads = 1</c>).
        /// </summary>
        public bool TryDecodeAstc(
            uint level,
            uint layer,
            uint face,
            out AstcImage? image,
            out DecodeError error)
        {
            DecodeParams p = DecodeParams.CreateDefault();
            return TryDecodeAstc(level, layer, face, in p, out image, out error);
        }

        /// <summary>Throwing overload of <see cref="TryDecodeAstc(uint, uint, uint, in DecodeParams, out AstcImage?, out DecodeError)"/>.</summary>
        public AstcImage DecodeAstc(uint level, uint layer, uint face, in DecodeParams decodeParams)
        {
            if (!TryDecodeAstc(level, layer, face, in decodeParams, out AstcImage? image, out DecodeError error) || image is null)
                throw new DecodeException(error);
            return image;
        }

        /// <summary>Throwing overload of <see cref="TryDecodeAstc(uint, uint, uint, out AstcImage?, out DecodeError)"/> with default parameters.</summary>
        public AstcImage DecodeAstc(uint level, uint layer, uint face)
        {
            DecodeParams p = DecodeParams.CreateDefault();
            return DecodeAstc(level, layer, face, in p);
        }

        /// <summary>
        /// Decodes image <c>(level, layer, face)</c> to RGBA8 (<c>Width * Height * 4</c> bytes), deblocked per <see cref="DecodeParams.Deblocking"/>.
        /// </summary>
        public bool TryDecodeRgba8(
            uint level,
            uint layer,
            uint face,
            in DecodeParams decodeParams,
            out Rgba8Image? image,
            out DecodeError error)
        {
            image = null;
            if (!TryGetImage(level, layer, face, out Ktx2Image img, out error))
                return false;
            if (!TryPrepare(in img, decodeParams.PixelBudget, out PreparedLevel? prep, out error) || prep is null)
                return false;

            LevelInfo info = prep.Info;
            bool deblock = WillDeblock(decodeParams.Deblocking);
            uint bw = img.BlockWidth;
            uint bh = img.BlockHeight;

            uint cw;
            uint ch;
            if (deblock)
            {
                ulong w64 = (ulong)img.BlocksX * (ulong)bw;
                ulong h64 = (ulong)img.BlocksY * (ulong)bh;
                if (w64 > uint.MaxValue || h64 > uint.MaxValue)
                {
                    error = DecodeError.OutOfMemory();
                    return false;
                }
                cw = (uint)w64;
                ch = (uint)h64;
            }
            else
            {
                cw = img.Width;
                ch = img.Height;
            }

            DecodeMode mode = info.Header.SrgbDecodeProfile ? DecodeMode.DECODE_MODE_SRGB8 : DecodeMode.DECODE_MODE_LDR8;
            IReadOnlyList<StripeRows> stripeRows = prep.StripeRows;
            var sinks = new RgbaSink[stripeRows.Count];
            for (int i = 0; i < stripeRows.Count; i++)
            {
                StripeRows r = stripeRows[i];
                ulong y0 = (ulong)r.FirstRow * (ulong)bh;
                if (y0 > (ulong)ch) y0 = ch;
                ulong y1 = (ulong)r.EndRow * (ulong)bh;
                if (y1 > (ulong)ch) y1 = ch;
                ulong capU64 = (y1 - y0) * (ulong)cw * 4ul;
                int cap = capU64 > (ulong)int.MaxValue ? int.MaxValue : (int)capU64;
                sinks[i] = new RgbaSink(cap, (uint)y0, cw, ch, bw, bh, mode);
            }

            if (!TryRunSinks(in img, prep, in decodeParams, sinks, s => s.Err, pack: false, out error))
                return false;

            var bands = new GrowByteBuffer[sinks.Length];
            for (int i = 0; i < sinks.Length; i++)
                bands[i] = sinks[i].Out;
            if (!TryConcatBands(bands, (ulong)cw * (ulong)ch * 4ul, out byte[] canvas, out error))
                return false;

            if (!deblock)
            {
                image = new Rgba8Image(img.Width, img.Height, canvas, deblocked: false, info);
                return true;
            }

            if (!TryDeblockPadded(in img, in info, canvas, in decodeParams, out byte[] deblockedBuf, out error))
                return false;

            if (!TryCropRgba8(deblockedBuf, cw, img.Width, img.Height, out byte[] cropped, out error))
                return false;

            image = new Rgba8Image(img.Width, img.Height, cropped, deblocked: true, info);
            return true;
        }

        /// <summary>
        /// Decodes image <c>(level, layer, face)</c> to RGBA8 using default parameters
        /// (<see cref="DecodeParams.CreateDefault"/>: Unity-WebGL-safe serial <c>Threads = 1</c>, file-default deblocking).
        /// </summary>
        public bool TryDecodeRgba8(
            uint level,
            uint layer,
            uint face,
            out Rgba8Image? image,
            out DecodeError error)
        {
            DecodeParams p = DecodeParams.CreateDefault();
            return TryDecodeRgba8(level, layer, face, in p, out image, out error);
        }

        /// <summary>Throwing overload of <see cref="TryDecodeRgba8(uint, uint, uint, in DecodeParams, out Rgba8Image?, out DecodeError)"/>.</summary>
        public Rgba8Image DecodeRgba8(uint level, uint layer, uint face, in DecodeParams decodeParams)
        {
            if (!TryDecodeRgba8(level, layer, face, in decodeParams, out Rgba8Image? image, out DecodeError error) || image is null)
                throw new DecodeException(error);
            return image;
        }

        /// <summary>Throwing overload of <see cref="TryDecodeRgba8(uint, uint, uint, out Rgba8Image?, out DecodeError)"/> with default parameters.</summary>
        public Rgba8Image DecodeRgba8(uint level, uint layer, uint face)
        {
            DecodeParams p = DecodeParams.CreateDefault();
            return DecodeRgba8(level, layer, face, in p);
        }

        // ---------------------------------------------------------------------
        // Internal shared helpers (used by Decoder.cs and DecoderBc7.cs)

        internal bool TryGetImage(uint level, uint layer, uint face, out Ktx2Image img, out DecodeError error)
        {
            if (!_ktx2.TryGetImage(level, layer, face, out img, out Ktx2Error kerr))
            {
                error = kerr.Kind == Ktx2ErrorKind.IndexOutOfRange
                    ? DecodeError.IndexOutOfRange(level, layer, face)
                    : DecodeError.FromKtx2(kerr);
                return false;
            }
            error = DecodeError.Ok;
            return true;
        }

        internal static bool CheckPixelBudget(uint width, uint height, ulong maxPixels, out DecodeError error)
        {
            ulong pixels = (ulong)width * (ulong)height;
            if (pixels > maxPixels)
            {
                error = DecodeError.TooLarge(pixels, maxPixels);
                return false;
            }
            error = DecodeError.Ok;
            return true;
        }

        internal bool TryPrepare(in Ktx2Image img, ulong maxPixels, out PreparedLevel? prep, out DecodeError error)
        {
            prep = null;
            if (!CheckPixelBudget(img.Width, img.Height, maxPixels, out error))
                return false;

            ulong blocks = (ulong)img.BlocksX * (ulong)img.BlocksY;
            if (blocks < 1ul)
                blocks = 1ul;
            var expect = new ExpectedLayout(img.BlockWidth, img.BlockHeight, img.BlocksX, img.BlocksY);
            if (!PreparedLevel.TryCreate(img.Data, out prep, out XuastcError xerr, expect: expect, maxBlocks: blocks, zstd: _zstd))
            {
                error = DecodeError.Stream(img.Level, img.Layer, img.Face, xerr);
                return false;
            }
            error = DecodeError.Ok;
            return true;
        }

        internal static bool TryRunSinks<TSink>(
            in Ktx2Image img,
            PreparedLevel prep,
            in DecodeParams decodeParams,
            TSink[] sinks,
            Func<TSink, (uint Bx, uint By, AstcError Err)?> getSinkErr,
            bool pack,
            out DecodeError error)
            where TSink : IBlockSink
        {
            LevelDecodeParams levelParams = LevelDecodeParams.CreateDefault()
                .WithThreads(decodeParams.Threads)
                .WithParallelFor(decodeParams.ParallelFor);

            if (prep.TryDecodeWithSinks(in levelParams, sinks, out XuastcError xerr))
            {
                error = DecodeError.Ok;
                return true;
            }

            if (xerr == SinkFailed)
            {
                for (int i = 0; i < sinks.Length; i++)
                {
                    (uint Bx, uint By, AstcError Err)? se = getSinkErr(sinks[i]);
                    if (se.HasValue)
                    {
                        error = pack
                            ? DecodeError.BlockPack(img.Level, img.Layer, img.Face, se.Value.Bx, se.Value.By, se.Value.Err)
                            : DecodeError.BlockDecode(img.Level, img.Layer, img.Face, se.Value.Bx, se.Value.By, se.Value.Err);
                        return false;
                    }
                }
                error = DecodeError.Stream(img.Level, img.Layer, img.Face, XuastcError.Internal("lost sink error"));
                return false;
            }

            error = DecodeError.Stream(img.Level, img.Layer, img.Face, xerr);
            return false;
        }

        internal static bool TryAllocBytes(ulong n, out byte[] buf, out DecodeError error)
        {
            if (n > (ulong)int.MaxValue)
            {
                buf = Array.Empty<byte>();
                error = DecodeError.OutOfMemory();
                return false;
            }
            try
            {
                buf = new byte[(int)n];
                error = DecodeError.Ok;
                return true;
            }
            catch (OutOfMemoryException)
            {
                buf = Array.Empty<byte>();
                error = DecodeError.OutOfMemory();
                return false;
            }
        }

        internal static bool TryConcatBands(GrowByteBuffer[] bands, ulong total, out byte[] output, out DecodeError error)
        {
            output = Array.Empty<byte>();
            if (total > (ulong)int.MaxValue)
            {
                error = DecodeError.OutOfMemory();
                return false;
            }
            int totalInt = (int)total;

            long sum = 0;
            for (int i = 0; i < bands.Length; i++)
                sum += bands[i].Length;
            if (sum != totalInt)
            {
                error = DecodeError.Internal("stripes did not cover the image");
                return false;
            }

            if (bands.Length == 1 && bands[0].Buffer.Length == totalInt)
            {
                output = bands[0].Buffer;
                error = DecodeError.Ok;
                return true;
            }

            if (!TryAllocBytes(total, out byte[] dst, out error))
                return false;
            int pos = 0;
            for (int i = 0; i < bands.Length; i++)
            {
                int len = bands[i].Length;
                if (len > 0)
                {
                    Buffer.BlockCopy(bands[i].Buffer, 0, dst, pos, len);
                    pos += len;
                }
            }
            output = dst;
            error = DecodeError.Ok;
            return true;
        }

        internal static bool TryDeblockPadded(
            in Ktx2Image img,
            in LevelInfo info,
            byte[] canvas,
            in DecodeParams decodeParams,
            out byte[] output,
            out DecodeError error)
        {
            output = Array.Empty<byte>();
            DeblockError gerr = DeblockGeometry.TryFromBlockGrid(
                img.BlocksX,
                img.BlocksY,
                info.Header.BlockWidth,
                info.Header.BlockHeight,
                out DeblockGeometry g);
            if (gerr != DeblockError.None)
            {
                error = DecodeError.DeblockFailure(gerr);
                return false;
            }

            if (!TryAllocBytes((ulong)(uint)canvas.Length, out byte[] dst, out error))
                return false;

            uint effThreads = decodeParams.EffectiveThreads();
            DeblockError derr = effThreads > 1u
                ? Deblock.XuastcDeblockFilterParallelInto(in g, canvas, dst, effThreads, decodeParams.ParallelFor)
                : Deblock.XuastcDeblockFilterInto(in g, canvas, dst);
            if (derr != DeblockError.None)
            {
                error = derr == DeblockError.Internal
                    ? DecodeError.Internal("deblock band not processed")
                    : DecodeError.DeblockFailure(derr);
                return false;
            }

            output = dst;
            error = DecodeError.Ok;
            return true;
        }

        private static bool TryCropRgba8(byte[] buf, uint pitchPx, uint wPx, uint hPx, out byte[] output, out DecodeError error)
        {
            output = Array.Empty<byte>();
            ulong pitch = (ulong)pitchPx * 4ul;
            ulong w = (ulong)wPx * 4ul;
            ulong h = hPx;
            if (w > pitch || pitch * h > (ulong)(uint)buf.Length)
            {
                error = DecodeError.Internal("crop: buffer smaller than the padded image");
                return false;
            }
            ulong dstBytes = w * h;
            if (w == pitch && (ulong)(uint)buf.Length == dstBytes)
            {
                output = buf;
                error = DecodeError.Ok;
                return true;
            }

            if (!TryAllocBytes(dstBytes, out byte[] dst, out error))
                return false;

            int srcPitch = (int)pitch;
            int rowBytes = (int)w;
            int rows = (int)h;
            for (int y = 0; y < rows; y++)
            {
                Buffer.BlockCopy(buf, y * srcPitch, dst, y * rowBytes, rowBytes);
            }
            output = dst;
            error = DecodeError.Ok;
            return true;
        }

        // ---------------------------------------------------------------------
        // Capped geometric byte buffer & sinks

        internal sealed class GrowByteBuffer
        {
            public byte[] Buffer = Array.Empty<byte>();
            public int Length;
            private readonly int _cap;

            public GrowByteBuffer(int cap)
            {
                _cap = cap;
            }

            public XuastcError ReserveGrow(int additional, int step)
            {
                long neededL = (long)Length + additional;
                if (neededL <= Buffer.Length)
                    return XuastcError.Ok;
                if (neededL > int.MaxValue)
                    return XuastcError.OutOfMemory();

                int needed = (int)neededL;
                long doubled = (long)Buffer.Length * 2L;
                long targetL = needed;
                if (doubled > targetL) targetL = doubled;
                if (step > targetL) targetL = step;
                if (_cap > 0 && targetL > _cap && needed <= _cap)
                    targetL = _cap;
                if (targetL > int.MaxValue)
                    targetL = int.MaxValue;

                try
                {
                    var next = new byte[(int)targetL];
                    if (Length > 0)
                        System.Buffer.BlockCopy(Buffer, 0, next, 0, Length);
                    Buffer = next;
                    return XuastcError.Ok;
                }
                catch (OutOfMemoryException)
                {
                    return XuastcError.OutOfMemory();
                }
            }

            public XuastcError GrowZeroed(int additional, int step)
            {
                XuastcError err = ReserveGrow(additional, step);
                if (!err.IsOk)
                    return err;
                // Newly allocated arrays are zeroed; Length only increases so [Length..Length+additional) is already zero.
                Length += additional;
                return XuastcError.Ok;
            }
        }

        private sealed class AstcSink : IBlockSink
        {
            public readonly GrowByteBuffer Out;
            private readonly uint _firstRow;
            private readonly uint _nbx;
            public (uint Bx, uint By, AstcError Err)? Err;

            public AstcSink(int cap, uint firstRow, uint nbx)
            {
                Out = new GrowByteBuffer(cap);
                _firstRow = firstRow;
                _nbx = nbx;
            }

            public XuastcError Put(uint bx, uint by, LogAstcBlock blk, BlockMeta meta)
            {
                AstcError perr = Pack.PackAstcBlockXuastcLdrInternal(blk, out AstcBlock phys, out _);
                if (perr != AstcError.None)
                {
                    Err = (bx, by, perr);
                    return SinkFailed;
                }
                if (by < _firstRow)
                    return XuastcError.Internal("astc sink row");
                ulong i = ((ulong)(by - _firstRow) * (ulong)_nbx + (ulong)bx) * 16ul;
                if (i != (ulong)(uint)Out.Length)
                    return XuastcError.Internal("astc sink order");

                int step = (int)Math.Min((ulong)_nbx * 16ul, (ulong)int.MaxValue);
                XuastcError rerr = Out.ReserveGrow(16, step);
                if (!rerr.IsOk)
                    return rerr;

                phys.CopyTo(Out.Buffer.AsSpan(Out.Length, 16));
                Out.Length += 16;
                return XuastcError.Ok;
            }
        }

        internal sealed class RgbaSink : IBlockSink
        {
            public readonly GrowByteBuffer Out;
            private readonly uint _y0;
            private readonly uint _canvasW;
            private readonly uint _canvasH;
            private readonly uint _bw;
            private readonly uint _bh;
            private readonly DecodeMode _mode;
            private readonly byte[] _px = new byte[MaxBlockBytes];
            public (uint Bx, uint By, AstcError Err)? Err;

            public RgbaSink(int cap, uint y0, uint canvasW, uint canvasH, uint bw, uint bh, DecodeMode mode)
            {
                Out = new GrowByteBuffer(cap);
                _y0 = y0;
                _canvasW = canvasW;
                _canvasH = canvasH;
                _bw = bw;
                _bh = bh;
                _mode = mode;
            }

            public XuastcError Put(uint bx, uint by, LogAstcBlock blk, BlockMeta meta)
            {
                AstcError derr = Decode.DecodeBlockQuiet(blk, PixelsMut.FromRgba8(_px), _bw, _bh, _mode);
                if (derr != AstcError.None)
                {
                    Err = (bx, by, derr);
                    return SinkFailed;
                }

                ulong yTop = (ulong)by * (ulong)_bh;
                ulong rowBytes = (ulong)_canvasW * 4ul;
                if (bx == 0u)
                {
                    if (yTop < _y0 || yTop >= _canvasH)
                        return XuastcError.Internal("rgba sink order");
                    ulong top = (yTop - _y0) * rowBytes;
                    if (top != (ulong)(uint)Out.Length)
                        return XuastcError.Internal("rgba sink order");
                    ulong rows = _canvasH - yTop;
                    if (rows > _bh) rows = _bh;
                    ulong nU64 = rows * rowBytes;
                    ulong stepU64 = (ulong)_bh * rowBytes;
                    if (nU64 > (ulong)int.MaxValue || stepU64 > (ulong)int.MaxValue)
                        return XuastcError.OutOfMemory();
                    XuastcError gerr = Out.GrowZeroed((int)nU64, (int)stepU64);
                    if (!gerr.IsOk)
                        return gerr;
                }

                ulong x0 = (ulong)bx * (ulong)_bw;
                if (x0 >= _canvasW)
                    return XuastcError.Ok;

                ulong cols = _canvasW - x0;
                if (cols > _bw) cols = _bw;
                int rowLen = (int)(cols * 4ul);
                int srcPitch = (int)(_bw * 4u);

                for (ulong r = 0ul; r < _bh; r++)
                {
                    ulong y = yTop + r;
                    if (y >= _canvasH)
                        break;
                    if (y < _y0)
                        return XuastcError.Internal("rgba sink index");
                    ulong bandRow = y - _y0;
                    ulong dU64 = (bandRow * (ulong)_canvasW + x0) * 4ul;
                    if (dU64 + (ulong)(uint)rowLen > (ulong)(uint)Out.Length)
                        return XuastcError.Internal("rgba sink index");
                    int d = (int)dU64;
                    int s = (int)r * srcPitch;
                    Buffer.BlockCopy(_px, s, Out.Buffer, d, rowLen);
                }

                return XuastcError.Ok;
            }
        }
    }
}
