// Arith.cs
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

// C++: transcoder/basisu_transcoder_internal.h (namespace basist::arith)
// Rust: rust/xuastc-dec/src/xuastc/arith.rs

using System;
using System.Diagnostics;
using System.Runtime.CompilerServices;
using BasisUniversal.AstcHelpers;

namespace BasisUniversal.XuastcDec.Xuastc
{
    /// <summary>
    /// Range coder and model setup errors (plus <see cref="None"/> for zero-GC success returns).
    /// C++: Debug asserts / <c>false</c> returns | Rust: <c>xuastc::arith::ArithError</c>
    /// </summary>
    public enum ArithError
    {
        /// <summary>No error.</summary>
        None = 0,
        /// <summary><c>ArithDecoder.TryInit</c>: stream shorter than 5 bytes (C++ returns false, basisu_transcoder_internal.h).</summary>
        BufferTooSmall = 1,
        /// <summary><c>ArithDataModel.Init</c>: alphabet size outside 2..=2048 (C++ Debug assert basisu_transcoder_internal.h).</summary>
        InvalidNumSyms = 2,
        /// <summary><c>ArithDataModel.Prime</c>: model has no symbols (C++ Debug assert basisu_transcoder_internal.h).</summary>
        ModelNotInitialized = 3,
        /// <summary><c>ArithDataModel.Prime</c>: counts length differs from alphabet size.</summary>
        PrimeCountsLength = 4,
        /// <summary><c>ArithDataModel.Prime</c>: count outside 1..=8192 (C++ Debug assert basisu_transcoder_internal.h).</summary>
        PrimeCountOutOfRange = 5,
        /// <summary><c>ArithBitModel.Prime</c>: <c>c0 == 0</c>, <c>c1 == 0</c>, or <c>c0 + c1 &gt;= BM_MAX_COUNT</c> (C++ Debug assert basisu_transcoder_internal.h).</summary>
        PrimeBitCounts = 6,
        /// <summary><c>Prime.XuastcLdrPrimeModels</c>: a model span's length differs from its family's model count.</summary>
        PrimeFamilySize = 7,
        /// <summary><c>Prime.XuastcLdrPrimeModels</c>: an initialized model's alphabet differs from the prior table's.</summary>
        PrimeAlphabetMismatch = 8,
        /// <summary><c>Prime.XuastcLdrPrimeModels</c>: the priming self-check (golden hash) failed.</summary>
        PrimeSelfCheckFailed = 9,
    }

    /// <summary>
    /// Constants, FNV-1a 64 helper, <c>floor_log2i</c>, and error formatting for the XUASTC LDR range decoder.
    /// C++: <c>basist::arith</c> (<c>basisu_transcoder_internal.h</c>) | Rust: <c>xuastc::arith</c>
    /// </summary>
    public static class Arith
    {
        /// <summary>C++: <c>arith::ArithMaxSyms</c> (basisu_transcoder_internal.h). Largest data model alphabet.</summary>
        public const uint ARITH_MAX_SYMS = 2048u;
        /// <summary>C++: <c>arith::DMLenShift</c> (basisu_transcoder_internal.h). Data model probability precision (bits).</summary>
        public const int DM_LEN_SHIFT = 15;
        /// <summary>C++: <c>arith::DMMaxCount</c> (basisu_transcoder_internal.h). Data model total-count limit (halving threshold).</summary>
        public const uint DM_MAX_COUNT = 1u << DM_LEN_SHIFT;
        /// <summary>C++: <c>arith::BMLenShift</c> (basisu_transcoder_internal.h). Bit model probability precision (bits).</summary>
        public const int BM_LEN_SHIFT = 13;
        /// <summary>C++: <c>arith::BMMaxCount</c> (basisu_transcoder_internal.h). Bit model count limit (halving threshold).</summary>
        public const uint BM_MAX_COUNT = 1u << BM_LEN_SHIFT;
        /// <summary>C++: <c>arith::ArithMinLen</c> (basisu_transcoder_internal.h). Renormalisation threshold of the range length.</summary>
        public const uint ARITH_MIN_LEN = 1u << 24;
        /// <summary>C++: <c>arith::ArithMaxLen</c> (basisu_transcoder_internal.h). The initial range length.</summary>
        public const uint ARITH_MAX_LEN = uint.MaxValue;
        /// <summary>C++: <c>arith::ArithMinExpectedDataBufSize</c> (basisu_transcoder_internal.h). Shortest stream <c>TryInit</c> accepts.</summary>
        public const int ARITH_MIN_EXPECTED_DATA_BUF_SIZE = 5;
        /// <summary>C++: <c>arith::cARITH_GAMMA_MAX_TAIL_CTX</c> (basisu_transcoder_internal.h).</summary>
        public const int ARITH_GAMMA_MAX_TAIL_CTX = 4;
        /// <summary>C++: <c>arith::cARITH_GAMMA_MAX_PREFIX_CTX</c> (basisu_transcoder_internal.h).</summary>
        public const int ARITH_GAMMA_MAX_PREFIX_CTX = 3;
        /// <summary>C++: <c>arith_dec::cMaxGetBitsLen</c> (basisu_transcoder_internal.h). Largest <c>GetBits</c> width.</summary>
        public const uint MAX_GET_BITS_LEN = 20u;

        /// <summary>
        /// The priming self-check's FNV-1a 64 start value, matching C++ <c>1469598103934665603ull</c>
        /// (<c>basisu_transcoder.cpp</c>) = <c>0x1465_0FB0_739D_0383</c>.
        /// NOTE: intentionally nonstandard (drops the last decimal digit of the standard basis) to match golden hash
        /// <c>0xAD08C07FA7083F41</c>. Never change this constant.
        /// </summary>
        public const ulong FNV1A_64_OFFSET_BASIS = 1_469_598_103_934_665_603ul;

        /// <summary>FNV-1a 64 prime (<c>basisu_transcoder_internal.h</c>).</summary>
        public const ulong FNV1A_64_PRIME = 1_099_511_628_211ul;

        /// <summary>
        /// One FNV-1a 64 step per byte of <paramref name="v"/>, little endian.
        /// C++: <c>arith::fnv1a_u32</c> (basisu_transcoder_internal.h) | Rust: <c>fnv1a_u32</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static ulong Fnv1aU32(ulong h, uint v)
        {
            unchecked
            {
                h ^= v & 0xFFu;
                h *= FNV1A_64_PRIME;
                h ^= (v >> 8) & 0xFFu;
                h *= FNV1A_64_PRIME;
                h ^= (v >> 16) & 0xFFu;
                h *= FNV1A_64_PRIME;
                h ^= (v >> 24) & 0xFFu;
                h *= FNV1A_64_PRIME;
                return h;
            }
        }

        /// <summary>
        /// Highest set bit's position; 0 for 0 and 1.
        /// C++: <c>basisu::floor_log2i</c> (<c>transcoder/basisu.h</c>) | Rust: <c>floor_log2i</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint FloorLog2I(uint v)
        {
            if (v <= 1u)
                return 0u;
            return unchecked((uint)(31 - DetOps.Clz32(v)));
        }

        /// <summary>Human-readable description of <paramref name="err"/> (mirrors Rust <c>Display</c>).</summary>
        public static string Describe(this ArithError err)
        {
            return err switch
            {
                ArithError.None => "ok",
                ArithError.BufferTooSmall => "range coder stream shorter than 5 bytes",
                ArithError.InvalidNumSyms => "data model alphabet size outside 2..=2048",
                ArithError.ModelNotInitialized => "data model not initialized",
                ArithError.PrimeCountsLength => "prime counts length differs from the alphabet size",
                ArithError.PrimeCountOutOfRange => "prime count outside 1..=8192",
                ArithError.PrimeBitCounts => "bit model prime counts invalid",
                ArithError.PrimeFamilySize => "model priming: a model array has the wrong length",
                ArithError.PrimeAlphabetMismatch => "model priming: a model's alphabet size differs from the prior's",
                ArithError.PrimeSelfCheckFailed => "model priming self-check failed",
                _ => "unknown arithmetic coder error",
            };
        }
    }

    /// <summary>
    /// Adaptive binary model.
    /// <para>
    /// Note: in C# 9.0, <c>default(ArithBitModel)</c> is all-zeros; always initialize with
    /// <see cref="Create"/>, <see cref="CreateArray"/>, <see cref="Init"/>, or <see cref="Reset"/>.
    /// </para>
    /// C++: <c>arith::arith_bit_model</c> (basisu_transcoder_internal.h) | Rust: <c>ArithBitModel</c>
    /// </summary>
    public struct ArithBitModel : IEquatable<ArithBitModel>
    {
        internal uint _bit0Prob;
        internal uint _bit0Count;
        internal uint _bitCount;
        internal int _bitsUntilUpdate;
        internal uint _updateInterval;

        /// <summary>Creates a reset binary model (1:1 flat state: prob 4096, count 1/2, interval &amp; countdown 4).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static ArithBitModel Create()
        {
            return new ArithBitModel
            {
                _bit0Prob = 1u << (Arith.BM_LEN_SHIFT - 1),
                _bit0Count = 1u,
                _bitCount = 2u,
                _bitsUntilUpdate = 4,
                _updateInterval = 4u,
            };
        }

        /// <summary>Creates an array of <paramref name="count"/> reset binary models.</summary>
        public static ArithBitModel[] CreateArray(int count)
        {
            if (count <= 0)
                return Array.Empty<ArithBitModel>();
            var arr = new ArithBitModel[count];
            ArithBitModel flat = Create();
            for (int i = 0; i < count; i++)
                arr[i] = flat;
            return arr;
        }

        /// <summary>C++: <c>arith_bit_model::init</c> (basisu_transcoder_internal.h): same as <see cref="Reset"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public void Init() => Reset();

        /// <summary>
        /// Resets to the flat 1:1 state: <c>bit0_count = 1</c>, <c>bit_count = 2</c>,
        /// <c>bit0_prob = 4096</c>, interval and countdown 4.
        /// C++: <c>arith_bit_model::reset</c> (basisu_transcoder_internal.h)
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public void Reset()
        {
            _bit0Prob = 1u << (Arith.BM_LEN_SHIFT - 1);
            _bit0Count = 1u;
            _bitCount = 2u;
            _bitsUntilUpdate = 4;
            _updateInterval = 4u;
        }

        /// <summary>
        /// Model priming: resets, then starts from <paramref name="c0"/> zeros and <paramref name="c1"/> ones
        /// (the update schedule stays reset's). Unchanged on error.
        /// C++: <c>arith_bit_model::prime</c> (basisu_transcoder_internal.h)
        /// </summary>
        public ArithError Prime(uint c0, uint c1)
        {
            if (c0 == 0u || c1 == 0u || (ulong)c0 + (ulong)c1 >= Arith.BM_MAX_COUNT)
                return ArithError.PrimeBitCounts;
            Reset();
            unchecked
            {
                _bit0Count = c0;
                _bitCount = c0 + c1;
                uint scale = 0x80000000u / _bitCount;
                _bit0Prob = (_bit0Count * scale) >> (31 - Arith.BM_LEN_SHIFT);
            }
            return ArithError.None;
        }

        /// <summary>
        /// FNV-1a 64 of the complete state: <c>bit0_prob</c>, <c>bit0_count</c>, <c>bit_count</c>,
        /// <c>bits_until_update</c>, <c>update_interval</c>.
        /// C++: <c>arith_bit_model::hash_state</c> (basisu_transcoder_internal.h)
        /// </summary>
        public readonly ulong HashState(ulong h)
        {
            unchecked
            {
                h = Arith.Fnv1aU32(h, _bit0Prob);
                h = Arith.Fnv1aU32(h, _bit0Count);
                h = Arith.Fnv1aU32(h, _bitCount);
                h = Arith.Fnv1aU32(h, (uint)_bitsUntilUpdate);
                return Arith.Fnv1aU32(h, _updateInterval);
            }
        }

        /// <summary>
        /// Halves the counts at <see cref="Arith.BM_MAX_COUNT"/>, recomputes <c>bit0_prob</c>, and grows
        /// the update interval (x 1.25, clamped to 4..=128).
        /// C++: <c>arith_bit_model::update</c> (basisu_transcoder_internal.h)
        /// </summary>
        public void Update()
        {
            Debug.Assert(_bitCount >= 2u && _bit0Count < _bitCount);
            unchecked
            {
                if (_bitCount >= Arith.BM_MAX_COUNT)
                {
                    _bitCount = (_bitCount + 1u) >> 1;
                    _bit0Count = (_bit0Count + 1u) >> 1;
                    if (_bit0Count == _bitCount)
                        _bitCount += 1u;
                }
                uint denom = _bitCount > 1u ? _bitCount : 1u;
                uint scale = 0x80000000u / denom;
                _bit0Prob = (_bit0Count * scale) >> (31 - Arith.BM_LEN_SHIFT);
                uint next = (5u * _updateInterval) >> 2;
                if (next < 4u)
                    next = 4u;
                else if (next > 128u)
                    next = 128u;
                _updateInterval = next;
                _bitsUntilUpdate = (int)_updateInterval;
            }
        }

        /// <summary>Probability of a 0 scaled to <see cref="Arith.BM_MAX_COUNT"/>.</summary>
        public readonly uint Bit0Prob => _bit0Prob;
        /// <summary>Live count of 0 bits.</summary>
        public readonly uint Bit0Count => _bit0Count;
        /// <summary>Live count of all bits.</summary>
        public readonly uint BitCount => _bitCount;
        /// <summary>Countdown to the next update.</summary>
        public readonly int BitsUntilUpdate => _bitsUntilUpdate;
        /// <summary>Bits between updates.</summary>
        public readonly uint UpdateInterval => _updateInterval;

        /// <inheritdoc />
        public readonly bool Equals(ArithBitModel other) =>
            _bit0Prob == other._bit0Prob
            && _bit0Count == other._bit0Count
            && _bitCount == other._bitCount
            && _bitsUntilUpdate == other._bitsUntilUpdate
            && _updateInterval == other._updateInterval;

        /// <inheritdoc />
        public override readonly bool Equals(object? obj) => obj is ArithBitModel other && Equals(other);

        /// <inheritdoc />
        public override readonly int GetHashCode() =>
            HashCode.Combine(_bit0Prob, _bit0Count, _bitCount, _bitsUntilUpdate, _updateInterval);

        /// <summary>Value equality.</summary>
        public static bool operator ==(ArithBitModel left, ArithBitModel right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(ArithBitModel left, ArithBitModel right) => !left.Equals(right);
    }

    /// <summary>
    /// The adaptive contexts of a gamma code: 3 for the unary prefix, 4 for the binary tail.
    /// C++: <c>arith::arith_gamma_contexts</c> (basisu_transcoder_internal.h) | Rust: <c>ArithGammaContexts</c>
    /// </summary>
    public sealed class ArithGammaContexts
    {
        /// <summary>C++ <c>m_ctx_prefix</c>: unary "continue" bits, context <c>min(k, 2)</c>.</summary>
        public readonly ArithBitModel[] CtxPrefix;
        /// <summary>C++ <c>m_ctx_tail</c>: binary suffix bits, context <c>min(i, 3)</c>.</summary>
        public readonly ArithBitModel[] CtxTail;

        /// <summary>Creates freshly reset gamma contexts.</summary>
        public ArithGammaContexts()
        {
            CtxPrefix = ArithBitModel.CreateArray(Arith.ARITH_GAMMA_MAX_PREFIX_CTX);
            CtxTail = ArithBitModel.CreateArray(Arith.ARITH_GAMMA_MAX_TAIL_CTX);
        }

        /// <summary>Resets all prefix and tail bit models.</summary>
        public void Reset()
        {
            for (int i = 0; i < CtxPrefix.Length; i++)
                CtxPrefix[i].Reset();
            for (int i = 0; i < CtxTail.Length; i++)
                CtxTail[i].Reset();
        }

        /// <summary>Deep copy.</summary>
        public ArithGammaContexts Clone()
        {
            var copy = new ArithGammaContexts();
            Array.Copy(CtxPrefix, copy.CtxPrefix, CtxPrefix.Length);
            Array.Copy(CtxTail, copy.CtxTail, CtxTail.Length);
            return copy;
        }

        /// <summary>Element-wise state equality.</summary>
        public bool ContentEquals(ArithGammaContexts? other)
        {
            if (other is null)
                return false;
            return CtxPrefix.AsSpan().SequenceEqual(other.CtxPrefix)
                && CtxTail.AsSpan().SequenceEqual(other.CtxTail);
        }
    }

    /// <summary>
    /// Adaptive multi-symbol model (2..=2048 symbols).
    /// C++: <c>arith::arith_data_model</c> (basisu_transcoder_internal.h) | Rust: <c>ArithDataModel</c>
    /// </summary>
    public sealed class ArithDataModel
    {
        internal uint _numDataSyms;
        internal uint[] _symFreqs = Array.Empty<uint>();
        internal uint _totalSymFreq;
        internal uint[] _cumSymFreqs = Array.Empty<uint>();
        internal uint _updateInterval;
        internal int _numSymsUntilNextUpdate;

        /// <summary>Creates an uninitialized model (0 symbols), matching C++ / Rust default.</summary>
        public ArithDataModel()
        {
        }

        /// <summary>
        /// Creates a model initialized with <paramref name="numSyms"/> symbols.
        /// C++: <c>arith_data_model(num_syms, faster_update)</c> (basisu_transcoder_internal.h) | Rust: <c>ArithDataModel::new</c>
        /// </summary>
        public static ArithError TryCreate(uint numSyms, bool fasterUpdate, out ArithDataModel model)
        {
            model = new ArithDataModel();
            return model.Init(numSyms, fasterUpdate);
        }

        /// <summary>Back to the uninitialized state (0 symbols). C++: <c>arith_data_model::clear</c> (basisu_transcoder_internal.h).</summary>
        public void Clear()
        {
            _numDataSyms = 0u;
            _symFreqs = Array.Empty<uint>();
            _totalSymFreq = 0u;
            _cumSymFreqs = Array.Empty<uint>();
            _updateInterval = 0u;
            _numSymsUntilNextUpdate = 0;
        }

        /// <summary>
        /// Sets the alphabet size and resets to flat counts. Unchanged on error.
        /// C++: <c>arith_data_model::init</c> (basisu_transcoder_internal.h)
        /// </summary>
        public ArithError Init(uint numSyms, bool fasterUpdate)
        {
            if (numSyms < 2u || numSyms > Arith.ARITH_MAX_SYMS)
                return ArithError.InvalidNumSyms;
            _numDataSyms = numSyms;
            int n = (int)numSyms;
            if (_symFreqs.Length != n)
                _symFreqs = new uint[n];
            if (_cumSymFreqs.Length != n + 1)
                _cumSymFreqs = new uint[n + 1];
            Reset(fasterUpdate);
            return ArithError.None;
        }

        /// <summary>
        /// Flat counts (1 each), then <see cref="Update"/>; if <paramref name="fasterUpdate"/>, sets interval to
        /// <c>clamp((n + 7) / 8, 4, (n + 6) * 8)</c>. No-op on an uninitialized model.
        /// C++: <c>arith_data_model::reset</c> (basisu_transcoder_internal.h)
        /// </summary>
        public void Reset(bool fasterUpdate)
        {
            if (_numDataSyms == 0u)
                return;
            for (int i = 0; i < _symFreqs.Length; i++)
                _symFreqs[i] = 1u;
            _totalSymFreq = _numDataSyms;
            _updateInterval = _numDataSyms;
            _numSymsUntilNextUpdate = 0;
            Update();
            if (fasterUpdate)
            {
                unchecked
                {
                    uint n = _numDataSyms;
                    uint v = (n + 7u) >> 3;
                    uint hi = (n + 6u) << 3;
                    if (v < 4u)
                        v = 4u;
                    else if (v > hi)
                        v = hi;
                    _updateInterval = v;
                    _numSymsUntilNextUpdate = (int)_updateInterval;
                }
            }
        }

        /// <summary>
        /// Model priming on an initialized model: sets counts from <paramref name="counts"/>, rebuilds cumulative
        /// frequencies, and preserves the update schedule set by <see cref="Init"/>. Unchanged on error.
        /// C++: <c>arith_data_model::prime</c> (basisu_transcoder_internal.h)
        /// </summary>
        public ArithError Prime(ReadOnlySpan<ushort> counts)
        {
            if (_numDataSyms == 0u)
                return ArithError.ModelNotInitialized;
            if (counts.Length != _symFreqs.Length)
                return ArithError.PrimeCountsLength;
            uint maxCount = Arith.DM_MAX_COUNT / 4u;
            for (int i = 0; i < counts.Length; i++)
            {
                uint c = counts[i];
                if (c == 0u || c > maxCount)
                    return ArithError.PrimeCountOutOfRange;
            }
            unchecked
            {
                uint total = 0u;
                for (int i = 0; i < counts.Length; i++)
                {
                    uint c = counts[i];
                    _symFreqs[i] = c;
                    total += c;
                }
                _totalSymFreq = total;
            }
            // Update() rebuilds cumulative frequencies but also advances the schedule: keep Init's (basisu_transcoder_internal.h).
            uint savedInterval = _updateInterval;
            int savedUntil = _numSymsUntilNextUpdate;
            Update();
            _updateInterval = savedInterval;
            _numSymsUntilNextUpdate = savedUntil;
            return ArithError.None;
        }

        /// <summary>
        /// Halves the counts while their total is &gt;= <see cref="Arith.DM_MAX_COUNT"/>, rebuilds cumulative
        /// frequencies, and grows the update interval (x 1.25, clamped to <c>4..=(n + 6) * 8</c>). No-op if uninitialized.
        /// C++: <c>arith_data_model::update</c> (basisu_transcoder_internal.h)
        /// </summary>
        public void Update()
        {
            if (_numDataSyms == 0u)
                return;
            unchecked
            {
                uint[] freqs = _symFreqs;
                uint[] cum = _cumSymFreqs;
                while (_totalSymFreq >= Arith.DM_MAX_COUNT)
                {
                    uint total = 0u;
                    for (int i = 0; i < freqs.Length; i++)
                    {
                        uint f = (freqs[i] + 1u) >> 1;
                        freqs[i] = f;
                        total += f;
                    }
                    _totalSymFreq = total;
                }
                uint denom = _totalSymFreq > 1u ? _totalSymFreq : 1u;
                uint scale = 0x80000000u / denom;
                uint sum = 0u;
                for (int i = 0; i < freqs.Length; i++)
                {
                    cum[i] = (scale * sum) >> (31 - Arith.DM_LEN_SHIFT);
                    sum += freqs[i];
                }
                Debug.Assert(sum == _totalSymFreq);
                if (cum.Length > 0)
                    cum[cum.Length - 1] = Arith.DM_MAX_COUNT;
                uint n = _numDataSyms;
                uint hi = (n + 6u) << 3;
                uint next = (5u * _updateInterval) >> 2;
                if (next < 4u)
                    next = 4u;
                else if (next > hi)
                    next = hi;
                _updateInterval = next;
                _numSymsUntilNextUpdate = (int)_updateInterval;
            }
        }

        /// <summary>The alphabet size (0: not initialized). C++: <c>get_num_data_syms</c> (basisu_transcoder_internal.h).</summary>
        public uint NumDataSyms => _numDataSyms;

        /// <summary>The alphabet size (0: not initialized). C++: <c>get_num_data_syms</c> (basisu_transcoder_internal.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public uint GetNumDataSyms() => _numDataSyms;

        /// <summary>
        /// FNV-1a 64 of the complete coding state.
        /// C++: <c>arith_data_model::hash_state</c> (basisu_transcoder_internal.h)
        /// </summary>
        public ulong HashState(ulong h)
        {
            unchecked
            {
                h = Arith.Fnv1aU32(h, _numDataSyms);
                for (int i = 0; i < _symFreqs.Length; i++)
                    h = Arith.Fnv1aU32(h, _symFreqs[i]);
                h = Arith.Fnv1aU32(h, _totalSymFreq);
                for (int i = 0; i < _cumSymFreqs.Length; i++)
                    h = Arith.Fnv1aU32(h, _cumSymFreqs[i]);
                h = Arith.Fnv1aU32(h, _updateInterval);
                return Arith.Fnv1aU32(h, (uint)_numSymsUntilNextUpdate);
            }
        }

        /// <summary>Live symbol counts (state inspection).</summary>
        public ReadOnlySpan<uint> SymFreqs => _symFreqs;
        /// <summary>Live total count (state inspection).</summary>
        public uint TotalSymFreq => _totalSymFreq;
        /// <summary>Cumulative frequencies (<c>n + 1</c> entries; state inspection).</summary>
        public ReadOnlySpan<uint> CumSymFreqs => _cumSymFreqs;
        /// <summary>Symbols between updates (state inspection).</summary>
        public uint UpdateInterval => _updateInterval;
        /// <summary>Countdown to the next update (state inspection).</summary>
        public int NumSymsUntilNextUpdate => _numSymsUntilNextUpdate;

        /// <summary>Deep copy.</summary>
        public ArithDataModel Clone()
        {
            var copy = new ArithDataModel
            {
                _numDataSyms = _numDataSyms,
                _totalSymFreq = _totalSymFreq,
                _updateInterval = _updateInterval,
                _numSymsUntilNextUpdate = _numSymsUntilNextUpdate,
            };
            if (_symFreqs.Length > 0)
            {
                copy._symFreqs = new uint[_symFreqs.Length];
                Array.Copy(_symFreqs, copy._symFreqs, _symFreqs.Length);
            }
            if (_cumSymFreqs.Length > 0)
            {
                copy._cumSymFreqs = new uint[_cumSymFreqs.Length];
                Array.Copy(_cumSymFreqs, copy._cumSymFreqs, _cumSymFreqs.Length);
            }
            return copy;
        }

        /// <summary>Element-wise state equality.</summary>
        public bool ContentEquals(ArithDataModel? other)
        {
            if (other is null)
                return false;
            return _numDataSyms == other._numDataSyms
                && _totalSymFreq == other._totalSymFreq
                && _updateInterval == other._updateInterval
                && _numSymsUntilNextUpdate == other._numSymsUntilNextUpdate
                && _symFreqs.AsSpan().SequenceEqual(other._symFreqs)
                && _cumSymFreqs.AsSpan().SequenceEqual(other._cumSymFreqs);
        }
    }

    /// <summary>
    /// Zero-allocation range decoder over one byte span.
    /// C++: <c>arith::arith_dec</c> (basisu_transcoder_internal.h) | Rust: <c>ArithDec&lt;'a&gt;</c>
    /// </summary>
    public ref struct ArithDecoder
    {
        private readonly ReadOnlySpan<byte> _buf;
        private int _cur;
        private uint _value;
        private uint _length;

        private ArithDecoder(ReadOnlySpan<byte> buf, int cur, uint value, uint length)
        {
            _buf = buf;
            _cur = cur;
            _value = value;
            _length = length;
        }

        /// <summary>
        /// Starts decoding <paramref name="buf"/>: <c>value</c> = big-endian bytes 0..4, <c>length</c> =
        /// <see cref="Arith.ARITH_MAX_LEN"/>, next byte 4.
        /// Returns <see cref="ArithError.BufferTooSmall"/> if shorter than 5 bytes.
        /// C++: <c>arith_dec::init</c> (basisu_transcoder_internal.h)
        /// </summary>
        public static ArithError TryInit(ReadOnlySpan<byte> buf, out ArithDecoder dec)
        {
            if (buf.Length < Arith.ARITH_MIN_EXPECTED_DATA_BUF_SIZE)
            {
                dec = default;
                return ArithError.BufferTooSmall;
            }
            uint value = unchecked(
                ((uint)buf[0] << 24)
                | ((uint)buf[1] << 16)
                | ((uint)buf[2] << 8)
                | buf[3]);
            dec = new ArithDecoder(buf, 4, value, Arith.ARITH_MAX_LEN);
            return ArithError.None;
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private uint NextByte()
        {
            if ((uint)_cur < (uint)_buf.Length)
                return _buf[_cur++];
            return 0u;
        }

        /// <summary>Shifts in bytes until <c>length &gt;= ARITH_MIN_LEN</c>. C++: <c>arith_dec::renorm</c> (basisu_transcoder_internal.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private void Renorm()
        {
            unchecked
            {
                do
                {
                    uint b = NextByte();
                    _value = (_value << 8) | b;
                    _length <<= 8;
                } while (_length < Arith.ARITH_MIN_LEN);
            }
        }

        /// <summary>C++: <c>arith_dec::renorm_01</c> (basisu_transcoder_internal.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private void Renorm01()
        {
            if (_length < Arith.ARITH_MIN_LEN)
                Renorm();
        }

        /// <summary>One equiprobable bit: halves the range. C++: <c>arith_dec::get_bit</c> (basisu_transcoder_internal.h).</summary>
        public uint GetBit()
        {
            unchecked
            {
                _length >>= 1;
                uint bit = _value >= _length ? 1u : 0u;
                if (bit != 0u)
                    _value -= _length;
                Renorm01();
                return bit;
            }
        }

        /// <summary>
        /// <paramref name="numBits"/> (1..=20) equiprobable bits. Outside 1..=20 returns 0 without touching state.
        /// C++: <c>arith_dec::get_bits</c> (basisu_transcoder_internal.h)
        /// </summary>
        public uint GetBits(uint numBits)
        {
            if (numBits < 1u || numBits > Arith.MAX_GET_BITS_LEN)
                return 0u;
            unchecked
            {
                _length >>= (int)numBits;
                uint denom = _length > 1u ? _length : 1u;
                uint v = _value / denom;
                _value -= _length * v;
                if (_length < Arith.ARITH_MIN_LEN)
                    Renorm();
                return v;
            }
        }

        /// <summary>
        /// Truncated binary code for <c>0..n</c>.
        /// C++: <c>arith_dec::decode_truncated_binary</c> (basisu_transcoder_internal.h)
        /// </summary>
        public uint DecodeTruncatedBinary(uint n)
        {
            unchecked
            {
                uint k = Arith.FloorLog2I(n);
                uint u = (uint)((1ul << (int)(k + 1u)) - (ulong)n);
                uint result = GetBits(k);
                if (result >= u)
                {
                    uint b = GetBits(1u);
                    result = ((result << 1) | b) - u;
                }
                return result;
            }
        }

        /// <summary>
        /// One bit with adaptive model <paramref name="dm"/>.
        /// C++: <c>arith_dec::decode_bit</c> (basisu_transcoder_internal.h)
        /// </summary>
        public uint DecodeBit(ref ArithBitModel dm)
        {
            unchecked
            {
                uint x = dm._bit0Prob * (_length >> Arith.BM_LEN_SHIFT);
                uint bit = _value >= x ? 1u : 0u;
                if (bit == 0u)
                {
                    _length = x;
                    dm._bit0Count += 1u;
                }
                else
                {
                    _value -= x;
                    _length -= x;
                }
                dm._bitCount += 1u;
                Renorm01();
                dm._bitsUntilUpdate -= 1;
                if (dm._bitsUntilUpdate <= 0)
                    dm.Update();
                return bit;
            }
        }

        /// <summary>
        /// Adaptive Elias gamma code (&gt;= 1). Returns 0 on corrupt prefix (&gt; 16).
        /// C++: <c>arith_dec::decode_gamma</c> (basisu_transcoder_internal.h)
        /// </summary>
        public uint DecodeGamma(ArithGammaContexts ctxs)
        {
            unchecked
            {
                uint k = 0u;
                while (true)
                {
                    int ci = (int)k < Arith.ARITH_GAMMA_MAX_PREFIX_CTX - 1
                        ? (int)k
                        : Arith.ARITH_GAMMA_MAX_PREFIX_CTX - 1;
                    if ((uint)ci >= (uint)ctxs.CtxPrefix.Length)
                        return 0u;
                    if (DecodeBit(ref ctxs.CtxPrefix[ci]) == 0u)
                        break;
                    k += 1u;
                    if (k > 16u)
                        return 0u;
                }
                uint n = 1u << (int)k;
                for (int i = (int)k - 1; i >= 0; i--)
                {
                    int ci = i < Arith.ARITH_GAMMA_MAX_TAIL_CTX - 1
                        ? i
                        : Arith.ARITH_GAMMA_MAX_TAIL_CTX - 1;
                    if ((uint)ci >= (uint)ctxs.CtxTail.Length)
                        return 0u;
                    uint bit = DecodeBit(ref ctxs.CtxTail[ci]);
                    n |= bit << i;
                }
                return n;
            }
        }

        /// <summary>
        /// One symbol with adaptive model <paramref name="dm"/>. On an uninitialized model (0 symbols), returns 0 and
        /// leaves both decoder and model untouched.
        /// C++: <c>arith_dec::decode_sym</c> (basisu_transcoder_internal.h)
        /// </summary>
        public uint DecodeSym(ArithDataModel dm)
        {
            uint[] cum = dm._cumSymFreqs;
            uint[] freqs = dm._symFreqs;
            int n = cum.Length > 0 ? cum.Length - 1 : 0;
            if (n == 0 || freqs.Length != n)
                return 0u;

            unchecked
            {
                uint l = _length >> Arith.DM_LEN_SHIFT;
                int lo = 0;
                int hi = n;
                while (hi - lo > 1)
                {
                    int mid = (lo + hi) >> 1;
                    if (l * cum[mid] > _value)
                        hi = mid;
                    else
                        lo = mid;
                }
                uint x = l * cum[lo];
                uint y = (lo + 1 == n) ? _length : (l * cum[lo + 1]);
                _value -= x;
                _length = y - x;
                Renorm01();
                freqs[lo] += 1u;
                dm._totalSymFreq += 1u;
                dm._numSymsUntilNextUpdate -= 1;
                if (dm._numSymsUntilNextUpdate <= 0)
                    dm.Update();
                return (uint)lo;
            }
        }

        /// <summary>The code value <c>m_value</c> (state inspection).</summary>
        public readonly uint Value => _value;
        /// <summary>The range length <c>m_length</c> (state inspection).</summary>
        public readonly uint Length => _length;
        /// <summary>Offset of the next byte to read (state inspection).</summary>
        public readonly int CurOfs => _cur;
        /// <summary>The stream length (state inspection).</summary>
        public readonly int BufSize => _buf.Length;
    }
}
