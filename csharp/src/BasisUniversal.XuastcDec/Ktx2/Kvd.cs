// Kvd.cs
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

// Rust: rust/xuastc-dec/src/ktx2/kvd.rs

using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.Text;

namespace BasisUniversal.XuastcDec.Ktx2
{
    /// <summary>
    /// One key/value entry, zero-copy slicing the file bytes.
    /// Rust: <c>xuastc_dec::ktx2::KeyValue</c>
    /// </summary>
    public readonly struct Ktx2KeyValue : IEquatable<Ktx2KeyValue>
    {
        /// <summary>The key bytes, without the NUL terminator (never contains a NUL).</summary>
        public ReadOnlyMemory<byte> Key { get; }

        /// <summary>The value bytes, exactly as in the file (<c>keyAndValueByteLength - key.Length - 1</c> bytes).</summary>
        public ReadOnlyMemory<byte> Value { get; }

        /// <summary>File offset of the entry's <c>keyAndValueByteLength</c> field.</summary>
        public uint EntryOffset { get; }

        /// <summary>Initializes a <see cref="Ktx2KeyValue"/>.</summary>
        public Ktx2KeyValue(ReadOnlyMemory<byte> key, ReadOnlyMemory<byte> value, uint entryOffset)
        {
            Key = key;
            Value = value;
            EntryOffset = entryOffset;
        }

        /// <summary>The key as UTF-8, or <c>null</c> if it is not valid UTF-8 (a <see cref="Ktx2WarningKind.KvdKeyNotUtf8"/>).</summary>
        public string? KeyStr => Kvd.TryDecodeUtf8(Key.Span);

        /// <summary>The value with one trailing NUL removed (if present), as UTF-8; <c>null</c> if it is not valid UTF-8.</summary>
        public string? ValueStr
        {
            get
            {
                ReadOnlySpan<byte> v = Value.Span;
                if (v.Length > 0 && v[v.Length - 1] == 0)
                {
                    v = v.Slice(0, v.Length - 1);
                }
                return Kvd.TryDecodeUtf8(v);
            }
        }

        /// <summary>Byte-content equality (compares key bytes, value bytes, and entry offset).</summary>
        public bool Equals(Ktx2KeyValue other) =>
            EntryOffset == other.EntryOffset
            && Key.Span.SequenceEqual(other.Key.Span)
            && Value.Span.SequenceEqual(other.Value.Span);

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is Ktx2KeyValue other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode() =>
            HashCode.Combine(
                EntryOffset,
                ReadOnlyMemoryByteComparer.Instance.GetHashCode(Key),
                ReadOnlyMemoryByteComparer.Instance.GetHashCode(Value));

        /// <summary>Value equality.</summary>
        public static bool operator ==(Ktx2KeyValue left, Ktx2KeyValue right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(Ktx2KeyValue left, Ktx2KeyValue right) => !left.Equals(right);
    }

    /// <summary>
    /// The <c>KTXanimData</c> value (KTX section 5.8): three little-endian <c>uint</c>s.
    /// Rust: <c>xuastc_dec::ktx2::AnimData</c>
    /// </summary>
    public readonly struct AnimData : IEquatable<AnimData>
    {
        /// <summary>Frame duration in <see cref="Timescale"/> units.</summary>
        public uint Duration { get; }

        /// <summary>Time units per second.</summary>
        public uint Timescale { get; }

        /// <summary>Loop count (0 = loop forever).</summary>
        public uint LoopCount { get; }

        /// <summary>Initializes an <see cref="AnimData"/>.</summary>
        public AnimData(uint duration, uint timescale, uint loopCount)
        {
            Duration = duration;
            Timescale = timescale;
            LoopCount = loopCount;
        }

        /// <summary>Decodes a 12-byte value; <c>null</c> for any other length.</summary>
        public static AnimData? FromValue(ReadOnlySpan<byte> value)
        {
            if (value.Length != 12)
            {
                return null;
            }
            return new AnimData(
                BinaryPrimitives.ReadUInt32LittleEndian(value.Slice(0, 4)),
                BinaryPrimitives.ReadUInt32LittleEndian(value.Slice(4, 4)),
                BinaryPrimitives.ReadUInt32LittleEndian(value.Slice(8, 4)));
        }

        /// <inheritdoc />
        public bool Equals(AnimData other) =>
            Duration == other.Duration && Timescale == other.Timescale && LoopCount == other.LoopCount;

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is AnimData other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode() => HashCode.Combine(Duration, Timescale, LoopCount);

        /// <summary>Value equality.</summary>
        public static bool operator ==(AnimData left, AnimData right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(AnimData left, AnimData right) => !left.Equals(right);
    }

    /// <summary>
    /// Byte-content equality comparer for <see cref="ReadOnlyMemory{T}"/> of <see cref="byte"/>.
    /// Uses <see cref="MemoryExtensions.SequenceEqual{T}(ReadOnlySpan{T}, ReadOnlySpan{T})"/> and
    /// <see cref="HashCode"/> (DoS-resistant randomized seed) over the byte contents, never reference identity.
    /// </summary>
    internal sealed class ReadOnlyMemoryByteComparer : IEqualityComparer<ReadOnlyMemory<byte>>
    {
        public static readonly ReadOnlyMemoryByteComparer Instance = new ReadOnlyMemoryByteComparer();

        private ReadOnlyMemoryByteComparer()
        {
        }

        public bool Equals(ReadOnlyMemory<byte> x, ReadOnlyMemory<byte> y) => x.Span.SequenceEqual(y.Span);

        public int GetHashCode(ReadOnlyMemory<byte> obj)
        {
            ReadOnlySpan<byte> s = obj.Span;
            var hc = new HashCode();
            hc.Add(s.Length);
            int i = 0;
            int end4 = s.Length & ~3;
            while (i < end4)
            {
                hc.Add(BinaryPrimitives.ReadUInt32LittleEndian(s.Slice(i, 4)));
                i += 4;
            }
            if (i < s.Length)
            {
                uint tail = 0u;
                int shift = 0;
                while (i < s.Length)
                {
                    tail |= (uint)s[i] << shift;
                    shift += 8;
                    i++;
                }
                hc.Add(tail);
            }
            return hc.ToHashCode();
        }
    }

    /// <summary>
    /// Key/value data constants and helpers (KTX section 3.11).
    /// Rust: <c>xuastc_dec::ktx2::kvd</c>
    /// </summary>
    public static class Kvd
    {
        /// <summary>The deblocking filter key. C++: <c>BASISU_DEBLOCK_FILTER_ID_NAME</c>.</summary>
        public const string DeblockFilterIdKey = "DeblockFilterID";

        /// <summary>The KTX video/animation key (KTX section 5.8).</summary>
        public const string AnimDataKey = "KTXanimData";

        internal static readonly byte[] DeblockFilterIdKeyBytes = Encoding.ASCII.GetBytes(DeblockFilterIdKey);
        internal static readonly byte[] AnimDataKeyBytes = Encoding.ASCII.GetBytes(AnimDataKey);

        /// <summary>
        /// The deblocking filter index for a <c>DeblockFilterID</c> value, with the exact C++ rule (Q5).
        /// <c>"1"</c> and <c>"1\0..."</c> yield 1; everything else yields 0.
        /// Rust: <c>deblock_filter_index_from_value</c>.
        /// </summary>
        public static uint DeblockFilterIndexFromValue(ReadOnlySpan<byte> value)
        {
            if (value.Length == 1 && value[0] == (byte)'1')
            {
                return 1u;
            }
            if (value.Length >= 2 && value[0] == (byte)'1' && value[1] == 0)
            {
                return 1u;
            }
            return 0u;
        }

        /// <summary>
        /// Strict RFC 3629 UTF-8 validation matching Rust <c>core::str::from_utf8</c> (zero allocations, zero exceptions).
        /// Rejects overlong sequences, UTF-16 surrogates (U+D800..U+DFFF), and code points above U+10FFFF.
        /// </summary>
        internal static bool IsValidUtf8(ReadOnlySpan<byte> bytes)
        {
            int i = 0;
            int len = bytes.Length;
            while (i < len)
            {
                byte b0 = bytes[i];
                if (b0 < 0x80)
                {
                    i++;
                }
                else if (b0 >= 0xC2 && b0 <= 0xDF)
                {
                    if (i + 1 >= len || (bytes[i + 1] & 0xC0) != 0x80)
                    {
                        return false;
                    }
                    i += 2;
                }
                else if (b0 == 0xE0)
                {
                    if (i + 2 >= len || bytes[i + 1] < 0xA0 || bytes[i + 1] > 0xBF || (bytes[i + 2] & 0xC0) != 0x80)
                    {
                        return false;
                    }
                    i += 3;
                }
                else if ((b0 >= 0xE1 && b0 <= 0xEC) || (b0 >= 0xEE && b0 <= 0xEF))
                {
                    if (i + 2 >= len || (bytes[i + 1] & 0xC0) != 0x80 || (bytes[i + 2] & 0xC0) != 0x80)
                    {
                        return false;
                    }
                    i += 3;
                }
                else if (b0 == 0xED)
                {
                    if (i + 2 >= len || bytes[i + 1] < 0x80 || bytes[i + 1] > 0x9F || (bytes[i + 2] & 0xC0) != 0x80)
                    {
                        return false;
                    }
                    i += 3;
                }
                else if (b0 == 0xF0)
                {
                    if (i + 3 >= len
                        || bytes[i + 1] < 0x90 || bytes[i + 1] > 0xBF
                        || (bytes[i + 2] & 0xC0) != 0x80
                        || (bytes[i + 3] & 0xC0) != 0x80)
                    {
                        return false;
                    }
                    i += 4;
                }
                else if (b0 >= 0xF1 && b0 <= 0xF3)
                {
                    if (i + 3 >= len
                        || (bytes[i + 1] & 0xC0) != 0x80
                        || (bytes[i + 2] & 0xC0) != 0x80
                        || (bytes[i + 3] & 0xC0) != 0x80)
                    {
                        return false;
                    }
                    i += 4;
                }
                else if (b0 == 0xF4)
                {
                    if (i + 3 >= len
                        || bytes[i + 1] < 0x80 || bytes[i + 1] > 0x8F
                        || (bytes[i + 2] & 0xC0) != 0x80
                        || (bytes[i + 3] & 0xC0) != 0x80)
                    {
                        return false;
                    }
                    i += 4;
                }
                else
                {
                    return false;
                }
            }
            return true;
        }

        internal static string? TryDecodeUtf8(ReadOnlySpan<byte> bytes)
        {
            if (!IsValidUtf8(bytes))
            {
                return null;
            }
            return bytes.Length == 0 ? string.Empty : Encoding.UTF8.GetString(bytes);
        }

        /// <summary>
        /// Parses the key/value data, mirroring C++ <c>ktx2_transcoder::read_key_values</c> and Rust <c>kvd::parse</c>.
        /// </summary>
        internal static bool TryParse(
            ReadOnlyMemory<byte> data,
            uint kvdOfs,
            uint kvdLen,
            ParseState st,
            out List<Ktx2KeyValue> kvs,
            out Ktx2Error error)
        {
            kvs = new List<Ktx2KeyValue>();
            error = Ktx2Error.Ok;

            if (kvdLen == 0u)
            {
                if (kvdOfs != 0u)
                {
                    error = Ktx2Error.KvdOffsetWithoutLength(kvdOfs);
                    return false;
                }
                return true;
            }
            if (kvdOfs < (uint)Ktx2.HeaderSize)
            {
                error = Ktx2Error.RegionOffsetTooLow(Ktx2Region.Kvd, kvdOfs);
                return false;
            }
            ulong fileLen = (ulong)(uint)data.Length;
            if ((ulong)kvdOfs + (ulong)kvdLen > fileLen)
            {
                error = Ktx2Error.RegionOutOfBounds(Ktx2Region.Kvd, kvdOfs, kvdLen, fileLen);
                return false;
            }

            try
            {
                ReadOnlySpan<byte> span = data.Span;
                // Positions are file offsets; kvdOfs + kvdLen <= fileLen <= int.MaxValue.
                uint pos = kvdOfs;
                uint left = kvdLen;
                // KTX section 3.11's formula: the sum of 4 + keyAndValueByteLength rounded up to a multiple of 4.
                ulong formulaTotal = 0ul;
                while (left > 4u)
                {
                    uint entryOffset = pos;
                    uint l = BinaryPrimitives.ReadUInt32LittleEndian(span.Slice((int)pos, 4));
                    pos += 4u;
                    left -= 4u;
                    if (l < 2u)
                    {
                        error = Ktx2Error.KvdEntryTooShort(entryOffset, l);
                        return false;
                    }
                    if (left < l)
                    {
                        error = Ktx2Error.KvdEntryTruncated(entryOffset, l, left);
                        return false;
                    }
                    formulaTotal += 4ul + (((ulong)l + 3ul) & ~3ul);

                    if (kvs.Count >= (int)Ktx2.MaxKeyValueEntries)
                    {
                        error = Ktx2Error.KvdTooManyEntries(Ktx2.MaxKeyValueEntries);
                        return false;
                    }

                    ReadOnlySpan<byte> entry = span.Slice((int)pos, (int)l);
                    int nul = entry.IndexOf((byte)0);
                    if (nul < 0)
                    {
                        error = Ktx2Error.KvdKeyNotTerminated(entryOffset);
                        return false;
                    }
                    if (nul == 0)
                    {
                        error = Ktx2Error.KvdEmptyKey(entryOffset);
                        return false;
                    }

                    ReadOnlyMemory<byte> keyMem = data.Slice((int)pos, nul);
                    ReadOnlyMemory<byte> valMem = data.Slice((int)pos + nul + 1, (int)l - nul - 1);
                    kvs.Add(new Ktx2KeyValue(keyMem, valMem, entryOffset));

                    pos += l;
                    left -= l;
                    uint alignment = (4u - (pos & 3u)) & 3u;
                    if (left < alignment)
                    {
                        error = Ktx2Error.KvdPaddingTruncated(entryOffset);
                        return false;
                    }
                    // KTX section 3.11.3: valuePadding "Contains between 0 and 3 bytes of value 0x00".
                    for (uint pi = 0u; pi < alignment; pi++)
                    {
                        byte pv = span[(int)(pos + pi)];
                        if (pv != 0)
                        {
                            error = Ktx2Error.KvdPaddingNotZero(entryOffset, pos + pi, pv);
                            return false;
                        }
                    }
                    pos += alignment;
                    left -= alignment;
                }

                if (left != 0u)
                {
                    error = Ktx2Error.KvdTrailingBytes(pos, left);
                    return false;
                }
                if (formulaTotal != (ulong)kvdLen)
                {
                    error = Ktx2Error.KvdLengthMismatch(kvdOfs, kvdLen, formulaTotal);
                    return false;
                }

                // Duplicate keys are an error (KTX 3.11: keys are unique).
                // Byte-content equality via ReadOnlyMemoryByteComparer (NEVER reference equality), O(n), first duplicate in file order reported.
                var seen = new HashSet<ReadOnlyMemory<byte>>(kvs.Count, ReadOnlyMemoryByteComparer.Instance);
                for (int i = 0; i < kvs.Count; i++)
                {
                    if (!seen.Add(kvs[i].Key))
                    {
                        error = Ktx2Error.KvdDuplicateKey(kvs[i].EntryOffset, (uint)i);
                        return false;
                    }
                }

                // KTX 3.11 conformance (S3, S4), warnings only: sorted by unsigned byte order (= code point for UTF-8), UTF-8 keys.
                for (int i = 0; i < kvs.Count; i++)
                {
                    uint index = (uint)i;
                    ReadOnlySpan<byte> keySpan = kvs[i].Key.Span;
                    if (!IsValidUtf8(keySpan))
                    {
                        st.Warn(Ktx2Warning.KvdKeyNotUtf8(index));
                    }
                    if (i > 0 && kvs[i - 1].Key.Span.SequenceCompareTo(keySpan) > 0)
                    {
                        st.Warn(Ktx2Warning.KvdKeyOrder(index));
                    }
                }

                return true;
            }
            catch (OutOfMemoryException)
            {
                error = Ktx2Error.OutOfMemory();
                return false;
            }
        }

        /// <summary>
        /// Finds the index of the first entry with byte-equal key (file order), or -1 if absent.
        /// C++: <c>ktx2_transcoder::find_key</c>.
        /// </summary>
        internal static int FindIndex(IReadOnlyList<Ktx2KeyValue> kvs, ReadOnlySpan<byte> key)
        {
            for (int i = 0; i < kvs.Count; i++)
            {
                if (kvs[i].Key.Span.SequenceEqual(key))
                {
                    return i;
                }
            }
            return -1;
        }
    }
}
