// Prepared.cs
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

// C++: xuastc_decoded_image::decode with allow_parallel_decoding (basisu_transcoder.cpp)
// Rust: rust/xuastc-dec/src/xuastc/prepared.rs

using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Runtime.CompilerServices;
using System.Threading.Tasks;
using BasisUniversal.AstcHelpers;

namespace BasisUniversal.XuastcDec.Xuastc
{
    /// <summary>
    /// The block rows <c>[FirstRow, EndRow)</c> one stripe decodes. Stripes are consecutive and cover every row.
    /// Rust: <c>xuastc::StripeRows</c>
    /// </summary>
    public readonly struct StripeRows : IEquatable<StripeRows>
    {
        /// <summary>First block row.</summary>
        public readonly uint FirstRow;
        /// <summary>One past the last block row.</summary>
        public readonly uint EndRow;

        /// <summary>Constructs a <see cref="StripeRows"/> range.</summary>
        public StripeRows(uint firstRow, uint endRow)
        {
            FirstRow = firstRow;
            EndRow = endRow;
        }

        /// <inheritdoc />
        public bool Equals(StripeRows other) => FirstRow == other.FirstRow && EndRow == other.EndRow;

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is StripeRows other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode() => HashCode.Combine(FirstRow, EndRow);

        /// <summary>Value equality.</summary>
        public static bool operator ==(StripeRows left, StripeRows right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(StripeRows left, StripeRows right) => !left.Equals(right);
    }

    /// <summary>
    /// Execution parameters for <see cref="PreparedLevel"/> stripe decoding.
    /// Both <see cref="CreateDefault"/> and <c>default(LevelDecodeParams)</c> select Unity-WebGL-safe serial execution
    /// (<see cref="Threads"/> = <c>1</c>); set <see cref="Threads"/> = <c>0</c> explicitly to opt into
    /// auto-CPU-count multithreading (<see cref="Environment.ProcessorCount"/>).
    /// </summary>
    public struct LevelDecodeParams : IEquatable<LevelDecodeParams>
    {
        // Involution over {0, 1}: raw 0 <-> Threads 1 (serial default), raw 1 <-> Threads 0 (all CPUs),
        // all other values stored verbatim so default(LevelDecodeParams) == CreateDefault().
        private int _threadsRaw;

        /// <summary>
        /// Thread count: <c>1</c> (or any negative value) = pure serial on the calling thread with zero thread spawning
        /// (Unity-WebGL-safe default, including <c>default(LevelDecodeParams)</c>); <c>0</c> = all logical CPUs
        /// (<see cref="Environment.ProcessorCount"/>); <c>N &gt;= 2</c> = up to <c>N</c> workers (at most one per stripe).
        /// Output blocks never depend on <see cref="Threads"/>.
        /// </summary>
        public int Threads
        {
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            readonly get => _threadsRaw == 0 ? 1 : (_threadsRaw == 1 ? 0 : _threadsRaw);
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            set => _threadsRaw = value == 1 ? 0 : (value == 0 ? 1 : value);
        }

        /// <summary>
        /// Optional custom parallel-for dispatcher <c>(int stripeCount, Action&lt;int&gt; body)</c> for Unity Jobs or Godot
        /// <c>WorkerThreadPool</c> integration. Invoked instead of CLR <see cref="Parallel.For(int, int, ParallelOptions, Action{int})"/>
        /// whenever multi-stripe parallelism activates (<see cref="Threads"/> is <c>0</c> or <c>&gt;= 2</c>, and the level
        /// has &gt;= 2 stripes). Setting <see cref="ParallelFor"/> while leaving <see cref="Threads"/> at its default
        /// <c>1</c> runs serially without invoking the delegate.
        /// <para>
        /// <b>Synchronization contract:</b> <see cref="ParallelFor"/> <b>must</b> execute every <c>body(stripeIndex)</c>
        /// for <c>0 &lt;= stripeIndex &lt; stripeCount</c> and wait for all workers to finish synchronously before returning.
        /// </para>
        /// </summary>
        public Action<int, Action<int>>? ParallelFor;

        /// <summary>Returns Unity-WebGL-safe serial defaults (<c>Threads = 1</c>, no parallel hook).</summary>
        public static LevelDecodeParams CreateDefault()
        {
            return new LevelDecodeParams
            {
                Threads = 1,
                ParallelFor = null,
            };
        }

        /// <summary>Builder helper: returns a copy with <see cref="Threads"/> set.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly LevelDecodeParams WithThreads(int threads)
        {
            LevelDecodeParams copy = this;
            copy.Threads = threads;
            return copy;
        }

        /// <summary>Builder helper: returns a copy with <see cref="ParallelFor"/> set.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly LevelDecodeParams WithParallelFor(Action<int, Action<int>>? parallelFor)
        {
            LevelDecodeParams copy = this;
            copy.ParallelFor = parallelFor;
            return copy;
        }

        /// <summary>
        /// Resolves <see cref="Threads"/> to an effective worker count:
        /// <c>0</c> -&gt; <see cref="Environment.ProcessorCount"/> (&gt;= 1); negative or <c>1</c> -&gt; <c>1</c>; <c>&gt;= 2</c> -&gt; <c>Threads</c>.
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
        public readonly bool Equals(LevelDecodeParams other) =>
            Threads == other.Threads && Equals(ParallelFor, other.ParallelFor);

        /// <inheritdoc />
        public readonly override bool Equals(object? obj) => obj is LevelDecodeParams other && Equals(other);

        /// <inheritdoc />
        public readonly override int GetHashCode() => HashCode.Combine(Threads, ParallelFor);

        /// <summary>Value equality.</summary>
        public static bool operator ==(LevelDecodeParams left, LevelDecodeParams right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(LevelDecodeParams left, LevelDecodeParams right) => !left.Equals(right);
    }

    /// <summary>
    /// A level whose container, stripe headers, and Zstd side streams are validated (and decompressed), ready to decode.
    /// <para>
    /// Arithmetic-only streams (syntaxes 0 and 3) decode with <c>zstd: null</c>. Zstd streams (syntaxes 1, 2, 4, 5)
    /// require an <see cref="IZstdDecompressor"/> (e.g. <c>ZstdSharpDecompressor.Instance</c>) and cleanly return
    /// <see cref="ZstdErrorKind.MissingProvider"/> when <c>zstd</c> is <c>null</c>.
    /// </para>
    /// C++: validation part of <c>xuastc_ldr_decompress_image</c> (basisu_transcoder.cpp) + <c>xuastc_decoded_image::decode</c> .
    /// Rust: <c>xuastc::PreparedLevel</c>
    /// </summary>
    public sealed class PreparedLevel
    {
        private readonly Level.LevelPlan _plan;
        private readonly LevelInfo _info;
        private readonly StripeRows[] _rows;

        private PreparedLevel(Level.LevelPlan plan, LevelInfo info, StripeRows[] rows)
        {
            _plan = plan;
            _info = info;
            _rows = rows;
        }

        /// <summary>
        /// Validates the level stream <paramref name="data"/> without throwing.
        /// <paramref name="expect"/> and <paramref name="maxBlocks"/> (<c>null</c> = <see cref="Level.DEFAULT_MAX_BLOCKS"/>)
        /// are checked as soon as the level header is known, before any Zstd side stream is decompressed.
        /// </summary>
        public static bool TryCreate(
            ReadOnlyMemory<byte> data,
            out PreparedLevel? level,
            out XuastcError error,
            ExpectedLayout? expect = null,
            ulong? maxBlocks = null,
            IZstdDecompressor? zstd = null)
        {
            DetOps.EnsureFpEnvironmentChecked();
            level = null;
            var lim = new Level.Limits(expect, maxBlocks ?? Level.DEFAULT_MAX_BLOCKS);
            error = Level.CreatePlan(data, in lim, zstd, out Level.LevelPlan? plan);
            if (!error.IsOk || plan is null)
                return false;

            LevelInfo info = plan.GetInfo();
            var rows = new StripeRows[plan.Stripes.Length];
            for (int i = 0; i < plan.Stripes.Length; i++)
            {
                (uint firstRow, uint endRow) = plan.GetStripeRows(i);
                rows[i] = new StripeRows(firstRow, endRow);
            }

            level = new PreparedLevel(plan, info, rows);
            return true;
        }

        /// <summary><c>byte[]</c> convenience overload of <see cref="TryCreate(ReadOnlyMemory{byte}, out PreparedLevel?, out XuastcError, ExpectedLayout?, ulong?, IZstdDecompressor?)"/>.</summary>
        public static bool TryCreate(
            byte[]? data,
            out PreparedLevel? level,
            out XuastcError error,
            ExpectedLayout? expect = null,
            ulong? maxBlocks = null,
            IZstdDecompressor? zstd = null) =>
            TryCreate(data is null ? ReadOnlyMemory<byte>.Empty : new ReadOnlyMemory<byte>(data), out level, out error, expect, maxBlocks, zstd);

        /// <summary>
        /// Validates the level stream <paramref name="data"/>, throwing <see cref="XuastcException"/> on error.
        /// </summary>
        public static PreparedLevel Create(
            ReadOnlyMemory<byte> data,
            ExpectedLayout? expect = null,
            ulong? maxBlocks = null,
            IZstdDecompressor? zstd = null)
        {
            if (!TryCreate(data, out PreparedLevel? level, out XuastcError error, expect, maxBlocks, zstd) || level is null)
                throw new XuastcException(error);
            return level;
        }

        /// <summary><c>byte[]</c> convenience overload of <see cref="Create(ReadOnlyMemory{byte}, ExpectedLayout?, ulong?, IZstdDecompressor?)"/>.</summary>
        public static PreparedLevel Create(
            byte[]? data,
            ExpectedLayout? expect = null,
            ulong? maxBlocks = null,
            IZstdDecompressor? zstd = null) =>
            Create(data is null ? ReadOnlyMemory<byte>.Empty : new ReadOnlyMemory<byte>(data), expect, maxBlocks, zstd);

        /// <summary>The level's container facts and header.</summary>
        public LevelInfo Info => _info;

        /// <summary>The block rows of each stripe, in stripe order.</summary>
        public IReadOnlyList<StripeRows> StripeRows => _rows;

        /// <summary>
        /// Decodes every stripe into its own sink (<c>sinks[i]</c> receives stripe <c>i</c>'s blocks in raster order).
        /// For valid streams, output blocks are strictly deterministic and never depend on <paramref name="decodeParams"/>'s
        /// thread count.
        /// <para>
        /// <b>Multi-corrupt-stripe early-stop note:</b> When decoding multiple stripes in parallel
        /// (<see cref="LevelDecodeParams.Threads"/> is <c>0</c> or <c>&gt;= 2</c>), the first failing stripe signals
        /// early cancellation to sibling stripes and the first non-cancelled error in stripe order is returned.
        /// If two or more stripes are independently corrupt, whichever failing stripe completes before observing
        /// cancellation may be reported rather than strictly the lowest-indexed corrupt stripe.
        /// </para>
        /// </summary>
        public bool TryDecodeWithSinks<TSink>(in LevelDecodeParams decodeParams, TSink[] sinks, out XuastcError error)
            where TSink : IBlockSink
        {
            if (sinks is null)
            {
                error = XuastcError.InvalidArgument("one sink per stripe required");
                return false;
            }
            error = RunStripes(_plan, in decodeParams, sinks);
            return error.IsOk;
        }

        /// <summary>Convenience overload taking a thread count (<c>1</c> = serial default, <c>0</c> = all CPUs, negative coerced to <c>1</c>).</summary>
        public bool TryDecodeWithSinks<TSink>(int threads, TSink[] sinks, out XuastcError error)
            where TSink : IBlockSink
        {
            LevelDecodeParams p = LevelDecodeParams.CreateDefault().WithThreads(threads);
            return TryDecodeWithSinks(in p, sinks, out error);
        }

        /// <summary>Throwing overload of <see cref="TryDecodeWithSinks{TSink}(in LevelDecodeParams, TSink[], out XuastcError)"/>.</summary>
        public void DecodeWithSinks<TSink>(in LevelDecodeParams decodeParams, TSink[] sinks)
            where TSink : IBlockSink
        {
            if (!TryDecodeWithSinks(in decodeParams, sinks, out XuastcError error))
                throw new XuastcException(error);
        }

        /// <summary>Throwing overload taking a thread count.</summary>
        public void DecodeWithSinks<TSink>(int threads, TSink[] sinks)
            where TSink : IBlockSink
        {
            if (!TryDecodeWithSinks(threads, sinks, out XuastcError error))
                throw new XuastcException(error);
        }

        /// <summary>
        /// Decodes the whole level to logical ASTC blocks and their <see cref="BlockMeta"/>, row-major.
        /// </summary>
        public bool TryDecodeBlocks(in LevelDecodeParams decodeParams, out DecodedLevel? decoded, out XuastcError error)
        {
            error = Level.CollectBlocks(_plan, in decodeParams, out decoded);
            return error.IsOk;
        }

        /// <summary>Convenience overload taking a thread count (<c>1</c> = serial default, <c>0</c> = all CPUs, negative coerced to <c>1</c>).</summary>
        public bool TryDecodeBlocks(int threads, out DecodedLevel? decoded, out XuastcError error)
        {
            LevelDecodeParams p = LevelDecodeParams.CreateDefault().WithThreads(threads);
            return TryDecodeBlocks(in p, out decoded, out error);
        }

        /// <summary>Throwing overload of <see cref="TryDecodeBlocks(in LevelDecodeParams, out DecodedLevel?, out XuastcError)"/>.</summary>
        public DecodedLevel DecodeBlocks(in LevelDecodeParams decodeParams)
        {
            if (!TryDecodeBlocks(in decodeParams, out DecodedLevel? decoded, out XuastcError error) || decoded is null)
                throw new XuastcException(error);
            return decoded;
        }

        /// <summary>Throwing overload taking a thread count (defaults to serial <c>1</c>).</summary>
        public DecodedLevel DecodeBlocks(int threads = 1)
        {
            if (!TryDecodeBlocks(threads, out DecodedLevel? decoded, out XuastcError error) || decoded is null)
                throw new XuastcException(error);
            return decoded;
        }

        /// <summary>
        /// Decodes every stripe of <paramref name="plan"/> into <paramref name="sinks"/>[i], returning the first
        /// non-cancelled error in stripe order.
        /// Rust: <c>prepared::run_stripes</c>
        /// </summary>
        internal static XuastcError RunStripes<TSink>(
            Level.LevelPlan plan,
            in LevelDecodeParams decodeParams,
            TSink[] sinks)
            where TSink : IBlockSink
        {
            int n = sinks.Length;
            if (n != plan.Stripes.Length)
            {
                return XuastcError.InvalidArgument("one sink per stripe required");
            }

            uint effThreads = decodeParams.EffectiveThreads();
            int workers = effThreads < (uint)n ? (int)effThreads : n;
            if (workers <= 1)
            {
                for (int i = 0; i < n; i++)
                {
                    XuastcError err = plan.DecodeStripe(i, null, sinks[i]);
                    if (!err.IsOk)
                        return err;
                }
                return XuastcError.Ok;
            }

            var stop = new StopFlag();
            var results = new XuastcError[n];
            var completed = new bool[n];

            Action<int> stripeBody = i =>
            {
                if ((uint)i >= (uint)n)
                    throw new ArgumentOutOfRangeException(nameof(i));
                XuastcError r;
                try
                {
                    r = plan.DecodeStripe(i, stop, sinks[i]);
                }
                catch (OutOfMemoryException)
                {
                    r = XuastcError.OutOfMemory();
                }
                if (!r.IsOk)
                    stop.Stop();
                results[i] = r;
                completed[i] = true;
            };

            if (decodeParams.ParallelFor is not null)
            {
                decodeParams.ParallelFor(n, stripeBody);
            }
            else
            {
                var options = new ParallelOptions { MaxDegreeOfParallelism = workers };
                Parallel.For(0, n, options, stripeBody);
            }

            bool sawStopped = false;
            for (int i = 0; i < n; i++)
            {
                if (!completed[i])
                    return XuastcError.Internal("stripe not decoded");
                XuastcError r = results[i];
                if (r == BlockDec.Stopped)
                {
                    sawStopped = true;
                }
                else if (!r.IsOk)
                {
                    return r;
                }
            }
            if (sawStopped)
                return XuastcError.Internal("stripes stopped without an error");

            return XuastcError.Ok;
        }
    }
}
