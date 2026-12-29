// Bc7uLogBlk.cs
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

// C++: transcoder/basisu_transcoder_internal.h (bc7u::log_bc7_block)
//      & transcoder/basisu_transcoder.cpp 
// Rust: rust/bc7f/src/bc7u/log_blk.rs

using System;
using System.Diagnostics;
using System.Runtime.CompilerServices;
using BasisUniversal.AstcHelpers;

namespace BasisUniversal.Bc7f
{
    /// <summary>
    /// A logical BC7 block directly corresponding to the data packed into a physical BC7 block.
    /// Implemented as a reusable <c>sealed class</c> with flat fixed-size arrays for zero-GC reuse.
    /// C++: <c>bc7u::log_bc7_block</c> (<c>basisu_transcoder_internal.h</c>) | Rust: <c>bc7u::log_blk::LogBc7Block</c>
    /// </summary>
    public sealed class LogBc7Block : IEquatable<LogBc7Block>
    {
        /// <summary>0-7, -1 = invalid. C++: <c>m_mode</c>.</summary>
        public sbyte Mode;
        /// <summary>1-3 subsets. C++: <c>m_num_partitions</c>.</summary>
        public byte NumPartitions;
        /// <summary>0, 4, or 6. C++: <c>m_pattern_bits</c>.</summary>
        public byte PatternBits;
        /// <summary>0-15 (mode 0) or 0-63 (modes 1-3, 7). C++: <c>m_pattern_index</c>.</summary>
        public byte PatternIndex;
        /// <summary>1-2. C++: <c>m_num_planes</c>.</summary>
        public byte NumPlanes;
        /// <summary>0-3 for mode 4/5, 0 for other modes. C++: <c>m_dp_rotation_index</c>.</summary>
        public byte DpRotationIndex;
        /// <summary>
        /// 0 or 1 for mode 4 (which weight plane holds RGB weights; the other holds alpha), otherwise 0.
        /// C++: <c>m_mode4_index_selector</c>.
        /// </summary>
        public byte Mode4IndexSelector;
        /// <summary><c>[rgb or a]</c>, 0 or 4-8 (before mode 4/5 component rotation). C++: <c>m_endpoint_bits[2]</c>.</summary>
        public readonly byte[] EndpointBits = new byte[2];
        /// <summary>
        /// Flattened <c>[subset][l or h][component]</c> (3 * 2 * 4 = 24 bytes), index <c>(subset &lt;&lt; 3) | (lh &lt;&lt; 2) | comp</c>.
        /// C++: <c>m_endpoints[3][2][4]</c>.
        /// </summary>
        public readonly byte[] Endpoints = new byte[3 * 2 * 4];
        /// <summary><c>[plane]</c>, 2-4. C++: <c>m_weight_bits[2]</c>.</summary>
        public readonly byte[] WeightBits = new byte[2];
        /// <summary>
        /// Flattened <c>[plane][texel_index]</c> (2 * 16 = 32 bytes), index <c>(plane &lt;&lt; 4) | texel</c>.
        /// C++: <c>m_weights[2][16]</c>.
        /// </summary>
        public readonly byte[] Weights = new byte[2 * 16];
        /// <summary>0-6, total p-bits for all subsets. C++: <c>m_num_pbits</c>.</summary>
        public byte NumPbits;
        /// <summary>True: p-bits shared per endpoint pair; false: unique p-bit per endpoint. C++: <c>m_shared_pbits</c>.</summary>
        public bool SharedPbits;
        /// <summary>The p-bits (length 6). C++: <c>m_pbits[6]</c>.</summary>
        public readonly byte[] Pbits = new byte[6];

        /// <summary>Gets endpoint component <c>m_endpoints[subset][lh][comp]</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public byte GetEndpoint(int subset, int lh, int comp)
        {
            if (unchecked((uint)subset) >= 3u)
                throw new ArgumentOutOfRangeException(nameof(subset));
            if (unchecked((uint)lh) >= 2u)
                throw new ArgumentOutOfRangeException(nameof(lh));
            if (unchecked((uint)comp) >= 4u)
                throw new ArgumentOutOfRangeException(nameof(comp));
            return Endpoints[(subset << 3) | (lh << 2) | comp];
        }

        /// <summary>Sets endpoint component <c>m_endpoints[subset][lh][comp]</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public void SetEndpoint(int subset, int lh, int comp, byte value)
        {
            if (unchecked((uint)subset) >= 3u)
                throw new ArgumentOutOfRangeException(nameof(subset));
            if (unchecked((uint)lh) >= 2u)
                throw new ArgumentOutOfRangeException(nameof(lh));
            if (unchecked((uint)comp) >= 4u)
                throw new ArgumentOutOfRangeException(nameof(comp));
            Endpoints[(subset << 3) | (lh << 2) | comp] = value;
        }

        /// <summary>Gets the 4-channel endpoint <c>m_endpoints[subset][lh]</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public ColorRgba GetEndpointColor(int subset, int lh)
        {
            if (unchecked((uint)subset) >= 3u)
                throw new ArgumentOutOfRangeException(nameof(subset));
            if (unchecked((uint)lh) >= 2u)
                throw new ArgumentOutOfRangeException(nameof(lh));
            int o = (subset << 3) | (lh << 2);
            return new ColorRgba(Endpoints[o], Endpoints[o + 1], Endpoints[o + 2], Endpoints[o + 3]);
        }

        /// <summary>Sets the 4-channel endpoint <c>m_endpoints[subset][lh]</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public void SetEndpointColor(int subset, int lh, ColorRgba c)
        {
            if (unchecked((uint)subset) >= 3u)
                throw new ArgumentOutOfRangeException(nameof(subset));
            if (unchecked((uint)lh) >= 2u)
                throw new ArgumentOutOfRangeException(nameof(lh));
            int o = (subset << 3) | (lh << 2);
            Endpoints[o] = c.R;
            Endpoints[o + 1] = c.G;
            Endpoints[o + 2] = c.B;
            Endpoints[o + 3] = c.A;
        }

        /// <summary>Gets weight <c>m_weights[plane][texel]</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public byte GetWeight(int plane, int texel)
        {
            if (unchecked((uint)plane) >= 2u)
                throw new ArgumentOutOfRangeException(nameof(plane));
            if (unchecked((uint)texel) >= 16u)
                throw new ArgumentOutOfRangeException(nameof(texel));
            return Weights[(plane << 4) | texel];
        }

        /// <summary>Sets weight <c>m_weights[plane][texel]</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public void SetWeight(int plane, int texel, byte value)
        {
            if (unchecked((uint)plane) >= 2u)
                throw new ArgumentOutOfRangeException(nameof(plane));
            if (unchecked((uint)texel) >= 16u)
                throw new ArgumentOutOfRangeException(nameof(texel));
            Weights[(plane << 4) | texel] = value;
        }

        /// <summary>Returns a 16-byte span over <c>m_weights[plane][0..16]</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public Span<byte> GetWeightsSpan(int plane)
        {
            if (unchecked((uint)plane) >= 2u)
                throw new ArgumentOutOfRangeException(nameof(plane));
            return Weights.AsSpan(plane << 4, 16);
        }

        /// <summary>C++: <c>log_bc7_block::is_valid</c> (basisu_transcoder_internal.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public bool IsValid() => Mode >= 0;

        /// <summary>C++: <c>log_bc7_block::is_dual_plane</c> (basisu_transcoder_internal.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public bool IsDualPlane() => NumPlanes == 2;

        /// <summary>C++: <c>log_bc7_block::get_num_weight_vals</c> (basisu_transcoder_internal.h): <c>1 &lt;&lt; m_weight_bits[planeIndex]</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public uint GetNumWeightVals(uint planeIndex)
        {
            Debug.Assert(planeIndex < 2u);
            return planeIndex < 2u ? DetOps.Shl32(1u, WeightBits[(int)planeIndex]) : 0u;
        }

        /// <summary>C++: <c>log_bc7_block::get_num_endpoint_vals</c> (basisu_transcoder_internal.h): <c>1 &lt;&lt; m_endpoint_bits[rgbOrAIndex]</c>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public uint GetNumEndpointVals(uint rgbOrAIndex)
        {
            Debug.Assert(rgbOrAIndex < 2u);
            return rgbOrAIndex < 2u ? DetOps.Shl32(1u, EndpointBits[(int)rgbOrAIndex]) : 0u;
        }

        /// <summary>C++: <c>log_bc7_block::get_vector_weight_plane_index</c> (basisu_transcoder_internal.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public uint GetVectorWeightPlaneIndex() => Mode4IndexSelector;

        /// <summary>C++: <c>log_bc7_block::get_scalar_weight_plane_index</c> (basisu_transcoder_internal.h): <c>1 - m_mode4_index_selector</c> (u32 wrap).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public uint GetScalarWeightPlaneIndex() => unchecked(1u - (uint)Mode4IndexSelector);

        /// <summary>
        /// The color channel separately interpolated on the scalar plane, or -1 if single plane.
        /// C++: <c>log_bc7_block::get_color_component_selector</c> (basisu_transcoder_internal.h).
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public int GetColorComponentSelector()
        {
            return IsDualPlane() ? unchecked((int)(((uint)DpRotationIndex + 3u) & 3u)) : -1;
        }

        /// <summary>
        /// For endpoint channel <paramref name="c"/> (NOT decoded texel channel), which weight plane interpolates it.
        /// C++: <c>log_bc7_block::get_endpoint_channel_weight_plane</c> (basisu_transcoder_internal.h).
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public uint GetEndpointChannelWeightPlane(uint c)
        {
            Debug.Assert(c <= 3u);
            if (!IsDualPlane())
                return 0u;
            if (c == 3u)
                return unchecked(1u - (uint)Mode4IndexSelector);
            return Mode4IndexSelector;
        }

        /// <summary>
        /// For each fully decoded pixel, the weight plane used for decoded channel <paramref name="c"/>,
        /// taking mode 4/5 channel rotation and mode 4 index selector into account.
        /// C++: <c>log_bc7_block::get_decoded_channel_weight_plane</c> (basisu_transcoder_internal.h).
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public uint GetDecodedChannelWeightPlane(uint c)
        {
            Debug.Assert(c <= 3u);
            if (!IsDualPlane())
                return 0u;
            uint ccsIndex = unchecked(((uint)DpRotationIndex + 3u) & 3u);
            if (c != ccsIndex)
                return Mode4IndexSelector;
            return unchecked(1u - (uint)Mode4IndexSelector);
        }

        /// <summary>C++: <c>log_bc7_block::has_alpha</c> (basisu_transcoder_internal.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public bool HasAlpha() => EndpointBits[1] != 0;

        /// <summary>C++: <c>log_bc7_block::get_num_comps</c> (basisu_transcoder_internal.h): 3 or 4.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public uint GetNumComps() => EndpointBits[1] != 0 ? 4u : 3u;

        /// <summary>C++: <c>log_bc7_block::get_num_pbits_per_subset</c> (basisu_transcoder_internal.h).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public uint GetNumPbitsPerSubset() => NumPbits != 0 ? (SharedPbits ? 1u : 2u) : 0u;

        /// <summary>Resets every field and array element to zero (<see cref="Mode"/> = 0, not -1). C++: <c>clear</c> (basisu_transcoder_internal.h).</summary>
        public void Clear()
        {
            Mode = 0;
            NumPartitions = 0;
            PatternBits = 0;
            PatternIndex = 0;
            NumPlanes = 0;
            DpRotationIndex = 0;
            Mode4IndexSelector = 0;
            EndpointBits[0] = 0;
            EndpointBits[1] = 0;
            Array.Clear(Endpoints, 0, Endpoints.Length);
            WeightBits[0] = 0;
            WeightBits[1] = 0;
            Array.Clear(Weights, 0, Weights.Length);
            NumPbits = 0;
            SharedPbits = false;
            Array.Clear(Pbits, 0, Pbits.Length);
        }

        /// <summary>Copies all fields and arrays from <paramref name="other"/> without allocating.</summary>
        public void CopyFrom(LogBc7Block other)
        {
            Mode = other.Mode;
            NumPartitions = other.NumPartitions;
            PatternBits = other.PatternBits;
            PatternIndex = other.PatternIndex;
            NumPlanes = other.NumPlanes;
            DpRotationIndex = other.DpRotationIndex;
            Mode4IndexSelector = other.Mode4IndexSelector;
            EndpointBits[0] = other.EndpointBits[0];
            EndpointBits[1] = other.EndpointBits[1];
            Buffer.BlockCopy(other.Endpoints, 0, Endpoints, 0, Endpoints.Length);
            WeightBits[0] = other.WeightBits[0];
            WeightBits[1] = other.WeightBits[1];
            Buffer.BlockCopy(other.Weights, 0, Weights, 0, Weights.Length);
            NumPbits = other.NumPbits;
            SharedPbits = other.SharedPbits;
            Buffer.BlockCopy(other.Pbits, 0, Pbits, 0, Pbits.Length);
        }

        /// <summary>Allocates a deep copy of this logical block.</summary>
        public LogBc7Block Clone()
        {
            var copy = new LogBc7Block();
            copy.CopyFrom(this);
            return copy;
        }

        /// <inheritdoc />
        public bool Equals(LogBc7Block? other)
        {
            if (other is null)
                return false;
            if (ReferenceEquals(this, other))
                return true;
            return Mode == other.Mode
                && NumPartitions == other.NumPartitions
                && PatternBits == other.PatternBits
                && PatternIndex == other.PatternIndex
                && NumPlanes == other.NumPlanes
                && DpRotationIndex == other.DpRotationIndex
                && Mode4IndexSelector == other.Mode4IndexSelector
                && EndpointBits[0] == other.EndpointBits[0]
                && EndpointBits[1] == other.EndpointBits[1]
                && Endpoints.AsSpan().SequenceEqual(other.Endpoints)
                && WeightBits[0] == other.WeightBits[0]
                && WeightBits[1] == other.WeightBits[1]
                && Weights.AsSpan().SequenceEqual(other.Weights)
                && NumPbits == other.NumPbits
                && SharedPbits == other.SharedPbits
                && Pbits.AsSpan().SequenceEqual(other.Pbits);
        }

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is LogBc7Block other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode()
        {
            var hc = new HashCode();
            hc.Add(Mode);
            hc.Add(NumPartitions);
            hc.Add(PatternBits);
            hc.Add(PatternIndex);
            hc.Add(NumPlanes);
            hc.Add(DpRotationIndex);
            hc.Add(Mode4IndexSelector);
            hc.Add(EndpointBits[0]);
            hc.Add(EndpointBits[1]);
            for (int i = 0; i < Endpoints.Length; i++)
                hc.Add(Endpoints[i]);
            hc.Add(WeightBits[0]);
            hc.Add(WeightBits[1]);
            for (int i = 0; i < Weights.Length; i++)
                hc.Add(Weights[i]);
            hc.Add(NumPbits);
            hc.Add(SharedPbits);
            for (int i = 0; i < Pbits.Length; i++)
                hc.Add(Pbits[i]);
            return hc.ToHashCode();
        }
    }

    /// <summary>
    /// Endpoint bit-width descriptor per BC7 mode.
    /// C++: <c>bc7u::endpoint_format</c> (basisu_transcoder_internal.h) | Rust: <c>bc7u::log_blk::EndpointFormat</c>
    /// </summary>
    public readonly struct EndpointFormat : IEquatable<EndpointFormat>
    {
        /// <summary>RGB endpoint bits. C++: <c>m_num_rgb_bits</c>.</summary>
        public readonly byte NumRgbBits;
        /// <summary>Alpha endpoint bits (0 = no alpha). C++: <c>m_num_a_bits</c>.</summary>
        public readonly byte NumABits;
        /// <summary>p-bits per subset: 0, 1 (shared), or 2 (unique). C++: <c>m_num_pbits</c>.</summary>
        public readonly byte NumPbits;

        /// <summary>Creates an endpoint format descriptor.</summary>
        public EndpointFormat(byte numRgbBits, byte numABits, byte numPbits)
        {
            NumRgbBits = numRgbBits;
            NumABits = numABits;
            NumPbits = numPbits;
        }

        /// <inheritdoc />
        public bool Equals(EndpointFormat other) =>
            NumRgbBits == other.NumRgbBits && NumABits == other.NumABits && NumPbits == other.NumPbits;

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is EndpointFormat other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode() => HashCode.Combine(NumRgbBits, NumABits, NumPbits);

        public static bool operator ==(EndpointFormat a, EndpointFormat b) => a.Equals(b);
        public static bool operator !=(EndpointFormat a, EndpointFormat b) => !a.Equals(b);
    }

    /// <summary>
    /// Logical BC7 block unpacking, decoding, DPCM, canonicalization, validation, and physical packing.
    /// C++: <c>bc7u</c> (<c>basisu_transcoder.cpp</c>) | Rust: <c>rust/bc7f/src/bc7u/log_blk.rs</c>
    /// </summary>
    public static class Bc7uLogBlk
    {
        internal static readonly EndpointFormat[] s_endpointFormats =
        {
            new EndpointFormat(4, 0, 2), // 0 (unique pbits)
            new EndpointFormat(6, 0, 1), // 1 (shared pbits)
            new EndpointFormat(5, 0, 0), // 2
            new EndpointFormat(7, 0, 2), // 3 (unique pbits)
            new EndpointFormat(5, 6, 0), // 4
            new EndpointFormat(7, 8, 0), // 5
            new EndpointFormat(7, 7, 2), // 6 (unique pbits)
            new EndpointFormat(5, 5, 2), // 7 (unique pbits)
        };

        /// <summary>C++: <c>bc7u::g_endpoint_formats</c> (basisu_transcoder.cpp).</summary>
        public static ReadOnlySpan<EndpointFormat> G_ENDPOINT_FORMATS => s_endpointFormats;

        /// <summary>
        /// BC7 weight index -&gt; normalized [0, 64] weight; 0 for bit count outside 2-4 (asserted).
        /// C++: <c>bc7u::dequant_weight</c> (basisu_transcoder.cpp) | Rust: <c>log_blk::dequant_weight</c>
        /// </summary>
        public static int DequantWeight(uint w, uint numWeightBits)
        {
            uint[]? tab = numWeightBits switch
            {
                2u => Bc7Tables.s_bc7Weights2,
                3u => Bc7Tables.s_bc7Weights3,
                4u => Bc7Tables.s_bc7Weights4,
                _ => null,
            };
            if (tab is null)
            {
                Debug.Assert(false, FormattableString.Invariant($"DequantWeight: bad bit count {numWeightBits}"));
                return 0;
            }
            Debug.Assert(w < (uint)tab.Length);
            return w < (uint)tab.Length ? (int)tab[w] : 0;
        }

        private static class WeightQuantHolder
        {
            internal static readonly byte[][] Value = InitWeightQuant();
        }

        /// <summary>
        /// Returns the 65-entry read-only weight quantization table for <paramref name="numWeightBits"/> (2, 3, or 4),
        /// or an empty span if outside 2..4.
        /// C++: <c>bc7u::g_weight_quant[numWeightBits - 2]</c> (basisu_transcoder.cpp) | Rust: <c>log_blk::g_weight_quant</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static ReadOnlySpan<byte> GetWeightQuantTable(uint numWeightBits)
        {
            if (numWeightBits < 2u || numWeightBits > 4u)
                return ReadOnlySpan<byte>.Empty;
            return WeightQuantHolder.Value[numWeightBits - 2u];
        }

        /// <summary>
        /// Builds the <c>[3][65]</c> weight quantization table (ties to lower index).
        /// C++: <c>bc7u::init_weight_quant</c> (basisu_transcoder.cpp) | Rust: <c>log_blk::init_weight_quant</c>
        /// </summary>
        public static byte[][] InitWeightQuant()
        {
            var t = new byte[3][];
            unchecked
            {
                for (uint numWeightBits = 2u; numWeightBits <= 4u; numWeightBits++)
                {
                    var row = new byte[65];
                    uint numWeightVals = 1u << (int)numWeightBits;
                    for (int de = 0; de <= 64; de++)
                    {
                        uint bestIdx = 0u;
                        uint bestErr = uint.MaxValue;
                        for (uint idx = 0u; idx < numWeightVals; idx++)
                        {
                            int dequant = DequantWeight(idx, numWeightBits);
                            int diff = de - dequant;
                            uint err = (uint)(diff < 0 ? -diff : diff);
                            if (err < bestErr)
                            {
                                bestErr = err;
                                bestIdx = idx;
                            }
                        }
                        row[de] = (byte)bestIdx;
                    }
                    t[numWeightBits - 2u] = row;
                }
            }
            return t;
        }

        /// <summary>
        /// Quantizes a normalized [0, 64] weight (silently clamped) to the nearest BC7 weight index of
        /// <paramref name="numWeightBits"/> (2-4) bits.
        /// C++: <c>bc7u::quant_weight</c> (basisu_transcoder_internal.h) | Rust: <c>log_blk::quant_weight</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static byte QuantWeight(int val, uint numWeightBits)
        {
            Debug.Assert(numWeightBits >= 2u && numWeightBits <= 4u);
            if (numWeightBits < 2u || numWeightBits > 4u)
                return 0;
            int clamped = val < 0 ? 0 : (val > 64 ? 64 : val);
            return WeightQuantHolder.Value[numWeightBits - 2u][clamped];
        }

        /// <summary>
        /// Reads 0-8 bits LSB-first at <paramref name="bitOfs"/> of <paramref name="p"/>, advancing it.
        /// Returns 0 without advancing if the field would cross bit 128.
        /// C++: <c>bc7u::fetch_bits</c> (basisu_transcoder.cpp) | Rust: <c>log_blk::fetch_bits</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static byte FetchBits(in Bc7Block p, uint numBits, ref uint bitOfs)
        {
            if (numBits == 0u)
                return 0;

            Debug.Assert(numBits >= 1u && numBits <= 8u);

            unchecked
            {
                if (bitOfs > 128u || (bitOfs + numBits) > 128u)
                {
                    Debug.Assert(false, "FetchBits: past the block");
                    return 0;
                }

                int byteOfs = (int)(bitOfs >> 3);
                uint b0 = p[byteOfs];
                uint b1 = p[byteOfs + 1 < 15 ? byteOfs + 1 : 15];
                uint b = (b0 | (b1 << 8)) >> (int)(bitOfs & 7u);
                uint res = b & (DetOps.Shl32(1u, (int)numBits) - 1u);

                bitOfs += numBits;
                return (byte)res;
            }
        }

        /// <summary>
        /// Unpacks a physical BC7 block into <paramref name="logBlk"/>.
        /// Returns false (with <c>Mode == -1</c>, all else 0) for an invalid block (byte 0 == 0).
        /// C++: <c>bc7u::unpack_bc7(const void* pPhys_block, log_bc7_block&amp; log_blk)</c> (basisu_transcoder.cpp)
        /// | Rust: <c>log_blk::unpack_bc7_log</c>
        /// </summary>
        public static bool UnpackBc7Log(in Bc7Block phys, LogBc7Block logBlk)
        {
            logBlk.Clear();

            int mode = Bc7u.DetermineBc7Mode(in phys);
            logBlk.Mode = unchecked((sbyte)mode);
            if (mode < 0)
                return false;

            unchecked
            {
                uint bitOfs = (uint)mode + 1u;

                switch (mode)
                {
                    case 0:
                    case 2:
                    {
                        logBlk.NumPartitions = 3;
                        logBlk.PatternBits = (byte)(mode == 0 ? 4 : 6);
                        logBlk.NumPlanes = 1;
                        logBlk.EndpointBits[0] = (byte)(mode == 0 ? 4 : 5);
                        int numPbits = mode == 0 ? 6 : 0;
                        logBlk.NumPbits = (byte)numPbits;
                        logBlk.WeightBits[0] = (byte)(mode == 0 ? 3 : 2);

                        logBlk.PatternIndex = FetchBits(in phys, logBlk.PatternBits, ref bitOfs);

                        uint eb = logBlk.EndpointBits[0];
                        for (int c = 0; c < 3; c++)
                        {
                            for (int s = 0; s < 3; s++)
                            {
                                for (int e = 0; e < 2; e++)
                                    logBlk.SetEndpoint(s, e, c, FetchBits(in phys, eb, ref bitOfs));
                            }
                        }

                        for (int p = 0; p < numPbits; p++)
                            logBlk.Pbits[p] = FetchBits(in phys, 1u, ref bitOfs);

                        int pi = logBlk.PatternIndex;
                        int a1 = Bc7Tables.G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_1[pi];
                        int a2 = Bc7Tables.G_BC7_TABLE_ANCHOR_INDEX_THIRD_SUBSET_2[pi];
                        uint wb = logBlk.WeightBits[0];
                        for (int i = 0; i < 16; i++)
                        {
                            uint nbits = (i == 0 || i == a1 || i == a2) ? (wb - 1u) : wb;
                            logBlk.SetWeight(0, i, FetchBits(in phys, nbits, ref bitOfs));
                        }
                        break;
                    }
                    case 1:
                    case 3:
                    case 7:
                    {
                        logBlk.NumPartitions = 2;
                        logBlk.PatternBits = 6;
                        logBlk.NumPlanes = 1;
                        logBlk.EndpointBits[0] = (byte)(mode == 7 ? 5 : (mode == 1 ? 6 : 7));
                        logBlk.EndpointBits[1] = (byte)(mode == 7 ? 5 : 0);
                        logBlk.NumPbits = (byte)(mode == 1 ? 2 : 4);
                        logBlk.SharedPbits = mode == 1;
                        logBlk.WeightBits[0] = (byte)(mode == 1 ? 3 : 2);

                        logBlk.PatternIndex = FetchBits(in phys, logBlk.PatternBits, ref bitOfs);

                        int numComps = mode == 7 ? 4 : 3;
                        uint eb = logBlk.EndpointBits[0];
                        for (int c = 0; c < numComps; c++)
                        {
                            for (int s = 0; s < 2; s++)
                            {
                                for (int e = 0; e < 2; e++)
                                    logBlk.SetEndpoint(s, e, c, FetchBits(in phys, eb, ref bitOfs));
                            }
                        }

                        for (int p = 0; p < logBlk.NumPbits; p++)
                            logBlk.Pbits[p] = FetchBits(in phys, 1u, ref bitOfs);

                        int anchor = Bc7Tables.G_BC7_TABLE_ANCHOR_INDEX_SECOND_SUBSET[logBlk.PatternIndex];
                        uint wb = logBlk.WeightBits[0];
                        for (int i = 0; i < 16; i++)
                        {
                            uint nbits = (i == 0 || i == anchor) ? (wb - 1u) : wb;
                            logBlk.SetWeight(0, i, FetchBits(in phys, nbits, ref bitOfs));
                        }
                        break;
                    }
                    case 4:
                    case 5:
                    {
                        logBlk.NumPartitions = 1;
                        logBlk.NumPlanes = 2;
                        logBlk.EndpointBits[0] = (byte)(mode == 4 ? 5 : 7);
                        logBlk.EndpointBits[1] = (byte)(mode == 4 ? 6 : 8);
                        logBlk.WeightBits[0] = 2;
                        logBlk.WeightBits[1] = (byte)(mode == 4 ? 3 : 2);

                        logBlk.DpRotationIndex = FetchBits(in phys, 2u, ref bitOfs);
                        logBlk.Mode4IndexSelector = mode == 4 ? FetchBits(in phys, 1u, ref bitOfs) : (byte)0;

                        for (int c = 0; c < 4; c++)
                        {
                            uint eb = logBlk.EndpointBits[c == 3 ? 1 : 0];
                            for (int e = 0; e < 2; e++)
                                logBlk.SetEndpoint(0, e, c, FetchBits(in phys, eb, ref bitOfs));
                        }

                        for (int planeIndex = 0; planeIndex < 2; planeIndex++)
                        {
                            uint wb = logBlk.WeightBits[planeIndex];
                            for (int i = 0; i < 16; i++)
                                logBlk.SetWeight(planeIndex, i, FetchBits(in phys, i == 0 ? (wb - 1u) : wb, ref bitOfs));
                        }
                        break;
                    }
                    default:
                    {
                        // Mode 6
                        logBlk.NumPartitions = 1;
                        logBlk.NumPlanes = 1;
                        logBlk.EndpointBits[0] = 7;
                        logBlk.EndpointBits[1] = 7;
                        logBlk.NumPbits = 2;
                        logBlk.WeightBits[0] = 4;

                        for (int c = 0; c < 4; c++)
                        {
                            logBlk.SetEndpoint(0, 0, c, FetchBits(in phys, 7u, ref bitOfs));
                            logBlk.SetEndpoint(0, 1, c, FetchBits(in phys, 7u, ref bitOfs));
                        }

                        for (int p = 0; p < 2; p++)
                            logBlk.Pbits[p] = FetchBits(in phys, 1u, ref bitOfs);

                        for (int w = 0; w < 16; w++)
                            logBlk.SetWeight(0, w, FetchBits(in phys, w == 0 ? 3u : 4u, ref bitOfs));
                        break;
                    }
                }

                Debug.Assert(bitOfs == 128u);
                return true;
            }
        }

        /// <summary>
        /// Dequantizes subset <paramref name="subset"/>'s two endpoints to 8-bit RGBA (raw; alpha is 255 for 3-component blocks).
        /// C++: <c>bc7u::unpack_endpoints</c> (basisu_transcoder.cpp) | Rust: <c>log_blk::unpack_endpoints</c>
        /// </summary>
        public static void UnpackEndpoints(LogBc7Block logBlk, Span<ColorRgba> endpoints, uint subset)
        {
            Debug.Assert(subset < logBlk.NumPartitions);
            if (subset >= 3u)
            {
                Debug.Assert(false, FormattableString.Invariant($"UnpackEndpoints: subset {subset} >= 3"));
                return;
            }

            unchecked
            {
                int s = (int)subset;
                int numComps = (int)logBlk.GetNumComps();
                Span<byte> buf = stackalloc byte[8];
                buf[3] = 255;
                buf[7] = 255;

                for (int e = 0; e < 2; e++)
                {
                    for (int c = 0; c < numComps; c++)
                    {
                        uint bits = logBlk.EndpointBits[c == 3 ? 1 : 0];
                        uint v = logBlk.GetEndpoint(s, e, c);
                        if (logBlk.NumPbits != 0)
                        {
                            int pi = logBlk.SharedPbits ? s : (s * 2 + e);
                            buf[e * 4 + c] = (byte)Bc7u.Bc7DequantPbit(v, logBlk.Pbits[pi], bits);
                        }
                        else
                        {
                            buf[e * 4 + c] = (byte)Bc7u.Bc7Dequant(v, bits);
                        }
                    }
                }

                endpoints[0] = new ColorRgba(buf[0], buf[1], buf[2], buf[3]);
                endpoints[1] = new ColorRgba(buf[4], buf[5], buf[6], buf[7]);
            }
        }

        /// <summary>
        /// Quantizes two 8-bit RGBA endpoints into mode <paramref name="modeIndex"/>'s endpoint format using
        /// the float p-bit search. Does not apply any mode 4/5 channel swap.
        /// C++: <c>bc7u::pack_endpoints</c> (basisu_transcoder.cpp) | Rust: <c>log_blk::pack_endpoints</c>
        /// </summary>
        public static void PackEndpoints(
            uint modeIndex,
            ReadOnlySpan<ColorRgba> src,
            Span<ColorRgba> dst,
            Span<byte> dstPbits)
        {
            Debug.Assert(modeIndex < 8u);
            if (modeIndex >= 8u)
                return;

            EndpointFormat fmt = s_endpointFormats[modeIndex];
            uint numRgbBits = fmt.NumRgbBits;
            uint numABits = fmt.NumABits;
            uint numPbits = fmt.NumPbits;
            uint numComps = numABits != 0u ? 4u : 3u;

            const float S_SCALE = 1.0f / 255.0f;

            Span<float> xl = stackalloc float[4];
            Span<float> xh = stackalloc float[4];
            for (int c = 0; c < 4; c++)
            {
                xl[c] = (float)((float)src[0][c] * S_SCALE);
                xh[c] = (float)((float)src[1][c] * S_SCALE);
            }

            unchecked
            {
                if (numPbits == 0u)
                {
                    float rgbScale = (float)((1 << (int)numRgbBits) - 1);
                    float aScale = (float)((1 << (int)numABits) - 1);

                    Span<byte> d0 = stackalloc byte[4];
                    Span<byte> d1 = stackalloc byte[4];
                    for (int c = 0; c < 4; c++)
                    {
                        float scale = c == 3 ? aScale : rgbScale;
                        d0[c] = (byte)ClampI(Bc7fPack.FastRoundfInt((float)(xl[c] * scale)), 0, 255);
                        d1[c] = (byte)ClampI(Bc7fPack.FastRoundfInt((float)(xh[c] * scale)), 0, 255);
                    }

                    dst[0] = new ColorRgba(d0[0], d0[1], d0[2], d0[3]);
                    dst[1] = new ColorRgba(d1[0], d1[1], d1[2], d1[3]);
                    dstPbits[0] = 0;
                    dstPbits[1] = 0;
                }
                else if (numPbits == 1u)
                {
                    Debug.Assert(modeIndex == 1u);
                    Span<uint> bestPbits = stackalloc uint[2];
                    Bc7fPack.DetermineSharedPbits(
                        numComps, numRgbBits, xl, xh, out ColorRgba bestMin, out ColorRgba bestMax, bestPbits);
                    dst[0] = bestMin;
                    dst[1] = bestMax;
                    dstPbits[0] = (byte)bestPbits[0];
                    dstPbits[1] = (byte)bestPbits[0];
                }
                else
                {
                    Debug.Assert(numPbits == 2u);
                    Span<uint> bestPbits = stackalloc uint[2];
                    Bc7fPack.DetermineUniquePbits(
                        numComps, numRgbBits, xl, xh, out ColorRgba bestMin, out ColorRgba bestMax, bestPbits);
                    dst[0] = bestMin;
                    dst[1] = bestMax;
                    dstPbits[0] = (byte)bestPbits[0];
                    dstPbits[1] = (byte)bestPbits[1];
                }
            }
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static int ClampI(int value, int low, int high)
        {
            if (value < low)
                return low;
            if (value > high)
                return high;
            return value;
        }

        /// <summary>
        /// Quantizes an 8-bit value to a <c>comp_bits + 1</c>-bit BC7 endpoint lattice point with parity <paramref name="p"/>.
        /// C++: <c>bc7u::quant_endpoint_pbit</c> (basisu_transcoder.cpp) | Rust: <c>log_blk::quant_endpoint_pbit</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int QuantEndpointPbit(uint v8, int p, int iscalep)
        {
            unchecked
            {
                int k = ((int)v8 * iscalep + 255 - 255 * p) / 510;
                return ClampI(k * 2 + p, p, iscalep - 1 + p);
            }
        }

        /// <summary>
        /// Quantizes an 8-bit value for no-p-bit modes (2, 4, 5): exact rational form of <c>fast_roundf_int(v / 255 * maxv)</c>.
        /// C++: <c>bc7u::quant_endpoint</c> (basisu_transcoder.cpp) | Rust: <c>log_blk::quant_endpoint</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint QuantEndpoint(uint v8, uint numBits)
        {
            unchecked
            {
                uint maxv = DetOps.Shl32(1u, (int)numBits) - 1u;
                return (v8 * maxv * 2u + 255u) / 510u;
            }
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static int ScaleInt(int xq, uint totalBits)
        {
            unchecked
            {
                uint shl = 8u - totalBits;
                int s = shl >= 32u ? 0 : (xq << (int)shl);
                int shr = totalBits >= 32u ? 0 : (s >> (int)totalBits);
                return s | shr;
            }
        }

        /// <summary>
        /// Exact integer form of <see cref="Bc7fPack.DetermineUniquePbits"/>.
        /// C++: <c>bc7u::determine_unique_pbits_int</c> (basisu_transcoder.cpp) | Rust: <c>log_blk::determine_unique_pbits_int</c>
        /// </summary>
        public static void DetermineUniquePbitsInt(
            uint totalComps,
            uint compBits,
            ColorRgba xl,
            ColorRgba xh,
            out ColorRgba bestMinColor,
            out ColorRgba bestMaxColor,
            Span<uint> bestPbits)
        {
            Debug.Assert(totalComps <= 4u && compBits <= 7u);
            int nComps = totalComps < 4u ? (int)totalComps : 4;

            unchecked
            {
                uint totalBits = compBits + 1u;
                int iscalep = (int)DetOps.Shl32(1u, (int)totalBits) - 1;

                ulong bestErr0 = ulong.MaxValue;
                ulong bestErr1 = ulong.MaxValue;

                Span<byte> minOut = stackalloc byte[4];
                Span<byte> maxOut = stackalloc byte[4];
                Span<int> xMin = stackalloc int[4];
                Span<int> xMax = stackalloc int[4];
                Span<int> sL = stackalloc int[4];
                Span<int> sH = stackalloc int[4];

                for (int p = 0; p < 2; p++)
                {
                    for (int c = 0; c < 4; c++)
                    {
                        xMin[c] = QuantEndpointPbit(xl[c], p, iscalep);
                        xMax[c] = QuantEndpointPbit(xh[c], p, iscalep);
                        sL[c] = ScaleInt(xMin[c], totalBits);
                        sH[c] = ScaleInt(xMax[c], totalBits);
                    }

                    ulong err0 = 0ul;
                    ulong err1 = 0ul;
                    for (int i = 0; i < nComps; i++)
                    {
                        long d0 = (long)sL[i] - (long)xl[i];
                        long d1 = (long)sH[i] - (long)xh[i];
                        err0 += (ulong)(d0 * d0);
                        err1 += (ulong)(d1 * d1);
                    }

                    if (err0 < bestErr0)
                    {
                        bestErr0 = err0;
                        bestPbits[0] = (uint)p;
                        for (int j = 0; j < 4; j++)
                            minOut[j] = (byte)(xMin[j] >> 1);
                    }

                    if (err1 < bestErr1)
                    {
                        bestErr1 = err1;
                        bestPbits[1] = (uint)p;
                        for (int j = 0; j < 4; j++)
                            maxOut[j] = (byte)(xMax[j] >> 1);
                    }
                }

                bestMinColor = new ColorRgba(minOut[0], minOut[1], minOut[2], minOut[3]);
                bestMaxColor = new ColorRgba(maxOut[0], maxOut[1], maxOut[2], maxOut[3]);
            }
        }

        /// <summary>
        /// Exact integer form of <see cref="Bc7fPack.DetermineSharedPbits"/>.
        /// C++: <c>bc7u::determine_shared_pbits_int</c> (basisu_transcoder.cpp) | Rust: <c>log_blk::determine_shared_pbits_int</c>
        /// </summary>
        public static void DetermineSharedPbitsInt(
            uint totalComps,
            uint compBits,
            ColorRgba xl,
            ColorRgba xh,
            out ColorRgba bestMinColor,
            out ColorRgba bestMaxColor,
            Span<uint> bestPbits)
        {
            Debug.Assert(totalComps <= 4u && compBits <= 7u);
            int nComps = totalComps < 4u ? (int)totalComps : 4;

            unchecked
            {
                uint totalBits = compBits + 1u;
                int iscalep = (int)DetOps.Shl32(1u, (int)totalBits) - 1;

                ulong bestErr = ulong.MaxValue;

                Span<byte> minOut = stackalloc byte[4];
                Span<byte> maxOut = stackalloc byte[4];
                Span<int> xMin = stackalloc int[4];
                Span<int> xMax = stackalloc int[4];
                Span<int> sL = stackalloc int[4];
                Span<int> sH = stackalloc int[4];

                for (int p = 0; p < 2; p++)
                {
                    for (int c = 0; c < 4; c++)
                    {
                        xMin[c] = QuantEndpointPbit(xl[c], p, iscalep);
                        xMax[c] = QuantEndpointPbit(xh[c], p, iscalep);
                        sL[c] = ScaleInt(xMin[c], totalBits);
                        sH[c] = ScaleInt(xMax[c], totalBits);
                    }

                    ulong err = 0ul;
                    for (int i = 0; i < nComps; i++)
                    {
                        long d0 = (long)sL[i] - (long)xl[i];
                        long d1 = (long)sH[i] - (long)xh[i];
                        err += (ulong)(d0 * d0 + d1 * d1);
                    }

                    if (err < bestErr)
                    {
                        bestErr = err;
                        bestPbits[0] = (uint)p;
                        bestPbits[1] = (uint)p;
                        for (int j = 0; j < 4; j++)
                        {
                            minOut[j] = (byte)(xMin[j] >> 1);
                            maxOut[j] = (byte)(xMax[j] >> 1);
                        }
                    }
                }

                bestMinColor = new ColorRgba(minOut[0], minOut[1], minOut[2], minOut[3]);
                bestMaxColor = new ColorRgba(maxOut[0], maxOut[1], maxOut[2], maxOut[3]);
            }
        }

        /// <summary>
        /// All-integer endpoint quantizer (no float math), used by <see cref="EndpointDpcm"/>.
        /// C++: <c>bc7u::pack_endpoints_int</c> (basisu_transcoder.cpp) | Rust: <c>log_blk::pack_endpoints_int</c>
        /// </summary>
        public static void PackEndpointsInt(
            uint modeIndex,
            ReadOnlySpan<ColorRgba> src,
            Span<ColorRgba> dst,
            Span<byte> dstPbits)
        {
            Debug.Assert(modeIndex < 8u);
            if (modeIndex >= 8u)
                return;

            EndpointFormat fmt = s_endpointFormats[modeIndex];
            uint numComps = fmt.NumABits != 0 ? 4u : 3u;

            dstPbits[0] = 0;
            dstPbits[1] = 0;

            unchecked
            {
                if (fmt.NumPbits == 0)
                {
                    Span<byte> d0 = stackalloc byte[4];
                    Span<byte> d1 = stackalloc byte[4];
                    for (int c = 0; c < 4; c++)
                    {
                        uint nbits = c == 3 ? fmt.NumABits : fmt.NumRgbBits;
                        d0[c] = nbits != 0u ? (byte)QuantEndpoint(src[0][c], nbits) : (byte)0;
                        d1[c] = nbits != 0u ? (byte)QuantEndpoint(src[1][c], nbits) : (byte)0;
                    }
                    dst[0] = new ColorRgba(d0[0], d0[1], d0[2], d0[3]);
                    dst[1] = new ColorRgba(d1[0], d1[1], d1[2], d1[3]);
                }
                else
                {
                    Span<uint> pbits = stackalloc uint[2];
                    ColorRgba dstLo;
                    ColorRgba dstHi;
                    if (fmt.NumPbits == 1)
                    {
                        DetermineSharedPbitsInt(numComps, fmt.NumRgbBits, src[0], src[1], out dstLo, out dstHi, pbits);
                    }
                    else
                    {
                        DetermineUniquePbitsInt(numComps, fmt.NumRgbBits, src[0], src[1], out dstLo, out dstHi, pbits);
                    }
                    dst[0] = dstLo;
                    dst[1] = dstHi;
                    dstPbits[0] = (byte)pbits[0];
                    dstPbits[1] = (byte)pbits[1];
                }
            }
        }

        /// <summary>
        /// DPCM-codes (<paramref name="decodeFlag"/> = false) or decodes (<paramref name="decodeFlag"/> = true)
        /// subset <paramref name="subsetIndex"/>'s endpoints and p-bits of <paramref name="logBlk"/> against
        /// subset <paramref name="predictorSubsetIndex"/> of <paramref name="predictorLogBlk"/>.
        /// C++: <c>bc7u::endpoint_dpcm</c> (basisu_transcoder.cpp) | Rust: <c>log_blk::endpoint_dpcm</c>
        /// </summary>
        public static void EndpointDpcm(
            bool decodeFlag,
            LogBc7Block predictorLogBlk,
            uint predictorSubsetIndex,
            LogBc7Block logBlk,
            uint subsetIndex,
            Span<byte> residuals,
            out uint numResiduals,
            Span<byte> bits,
            out uint numPbits)
        {
            Debug.Assert(predictorLogBlk.IsValid());
            Debug.Assert(logBlk.IsValid());

            numResiduals = 0u;
            numPbits = 0u;

            uint modeIndex = unchecked((uint)(int)logBlk.Mode);
            Debug.Assert(modeIndex < 8u);
            if (modeIndex >= 8u)
                return;
            if (subsetIndex >= 3u)
            {
                Debug.Assert(false, FormattableString.Invariant($"EndpointDpcm: subsetIndex {subsetIndex} >= 3"));
                return;
            }

            unchecked
            {
                EndpointFormat fmt = s_endpointFormats[modeIndex];
                int si = (int)subsetIndex;

                Span<ColorRgba> predEndpoints = stackalloc ColorRgba[2];
                UnpackEndpoints(predictorLogBlk, predEndpoints, predictorSubsetIndex);

                if (predictorLogBlk.IsDualPlane())
                {
                    int predCcsIndex = predictorLogBlk.GetColorComponentSelector();
                    predEndpoints[0] = predEndpoints[0].SwapChannels(predCcsIndex, 3);
                    predEndpoints[1] = predEndpoints[1].SwapChannels(predCcsIndex, 3);
                }

                int ccsIndex = logBlk.GetColorComponentSelector();
                if (logBlk.IsDualPlane())
                {
                    predEndpoints[0] = predEndpoints[0].SwapChannels(ccsIndex, 3);
                    predEndpoints[1] = predEndpoints[1].SwapChannels(ccsIndex, 3);
                }

                Span<ColorRgba> packedEndpoints = stackalloc ColorRgba[2];
                Span<byte> packedPbits = stackalloc byte[2];
                PackEndpointsInt(modeIndex, predEndpoints, packedEndpoints, packedPbits);

                int numComps = (int)logBlk.GetNumComps();
                numResiduals = (uint)(numComps * 2);
                numPbits = fmt.NumPbits;
                Debug.Assert(numPbits * logBlk.NumPartitions == logBlk.NumPbits);
                int npb = fmt.NumPbits;

                int gChannel = 1;
                int aChannel = 3;
                if (logBlk.IsDualPlane())
                {
                    Debug.Assert(numComps == 4);
                    aChannel = ccsIndex;
                    if (ccsIndex == 1)
                        gChannel = 3;
                }
                else
                {
                    Debug.Assert(numComps >= 3);
                }

                if (residuals.Length < (int)numResiduals)
                    throw new ArgumentException("residuals span is shorter than required residual count.", nameof(residuals));
                if (bits.Length < npb)
                    throw new ArgumentException("bits span is shorter than required p-bit count.", nameof(bits));

                if (decodeFlag)
                {
                    Span<byte> tempResiduals = stackalloc byte[8];
                    residuals.Slice(0, (int)numResiduals).CopyTo(tempResiduals);

                    for (int c = 0; c < numComps; c++)
                    {
                        if (c == gChannel || c == aChannel)
                            continue;
                        tempResiduals[c * 2] = (byte)(tempResiduals[c * 2] + tempResiduals[gChannel * 2]);
                        tempResiduals[c * 2 + 1] = (byte)(tempResiduals[c * 2 + 1] + tempResiduals[gChannel * 2 + 1]);
                    }

                    for (int c = 0; c < numComps; c++)
                    {
                        uint nbits = logBlk.EndpointBits[c == 3 ? 1 : 0];
                        uint mask = DetOps.Shl32(1u, (int)nbits) - 1u;
                        logBlk.SetEndpoint(si, 0, c, (byte)(((uint)tempResiduals[c * 2] + packedEndpoints[0][c]) & mask));
                        logBlk.SetEndpoint(si, 1, c, (byte)(((uint)tempResiduals[c * 2 + 1] + packedEndpoints[1][c]) & mask));
                    }

                    for (int p = 0; p < npb; p++)
                        logBlk.Pbits[si * npb + p] = (byte)((bits[p] + packedPbits[p]) & 1);
                }
                else
                {
                    for (int c = 0; c < numComps; c++)
                    {
                        residuals[c * 2] = (byte)(logBlk.GetEndpoint(si, 0, c) - packedEndpoints[0][c]);
                        residuals[c * 2 + 1] = (byte)(logBlk.GetEndpoint(si, 1, c) - packedEndpoints[1][c]);
                    }

                    for (int c = 0; c < numComps; c++)
                    {
                        if (c == gChannel || c == aChannel)
                            continue;
                        residuals[c * 2] = (byte)(residuals[c * 2] - residuals[gChannel * 2]);
                        residuals[c * 2 + 1] = (byte)(residuals[c * 2 + 1] - residuals[gChannel * 2 + 1]);
                    }

                    for (int p = 0; p < npb; p++)
                        bits[p] = (byte)((logBlk.Pbits[si * npb + p] - packedPbits[p]) & 1);
                }
            }
        }

        /// <summary>
        /// Clears <paramref name="logBlk"/> and sets mode <paramref name="mode"/>'s configuration.
        /// C++: <c>bc7u::init_log_blk</c> (basisu_transcoder.cpp) | Rust: <c>log_blk::init_log_blk</c>
        /// </summary>
        public static void InitLogBlk(LogBc7Block logBlk, uint mode)
        {
            logBlk.Clear();
            if (mode >= 8u)
            {
                Debug.Assert(false, FormattableString.Invariant($"InitLogBlk: bad mode {mode}"));
                logBlk.Mode = -1;
                return;
            }

            unchecked
            {
                int m = (int)mode;
                EndpointFormat fmt = G_ENDPOINT_FORMATS[m];
                logBlk.Mode = (sbyte)mode;
                logBlk.NumPartitions = Bc7Tables.G_BC7_NUM_SUBSETS[m];
                logBlk.NumPlanes = (byte)(mode == 4u || mode == 5u ? 2 : 1);
                logBlk.NumPbits = (byte)(logBlk.NumPartitions * fmt.NumPbits);
                logBlk.PatternBits = Bc7Tables.G_BC7_PARTITION_BITS[m];
                logBlk.EndpointBits[0] = fmt.NumRgbBits;
                logBlk.EndpointBits[1] = fmt.NumABits;
                logBlk.WeightBits[0] = Bc7Tables.G_BC7_COLOR_INDEX_BITCOUNT[m];
                logBlk.WeightBits[1] = logBlk.NumPlanes == 2 ? Bc7Tables.G_BC7_ALPHA_INDEX_BITCOUNT[m] : (byte)0;
                logBlk.SharedPbits = fmt.NumPbits == 1;
            }
        }

        /// <summary>
        /// Creates a mode 5 logical block decoding to the solid color <paramref name="c"/>.
        /// C++: <c>bc7u::create_solid_blk</c> (basisu_transcoder.cpp) | Rust: <c>log_blk::create_solid_blk</c>
        /// </summary>
        public static void CreateSolidBlk(LogBc7Block logBlk, ColorRgba c)
        {
            InitLogBlk(logBlk, 5u);

            EndpointErr[] t = Bc7Tables.OptimalEndpoints._mode5;
            for (int ch = 0; ch < 3; ch++)
            {
                EndpointErr e = t[c[ch]];
                logBlk.SetEndpoint(0, 0, ch, e.Lo);
                logBlk.SetEndpoint(0, 1, ch, e.Hi);
            }

            logBlk.SetEndpoint(0, 0, 3, c.A);
            logBlk.SetEndpoint(0, 1, 3, c.A);

            logBlk.GetWeightsSpan(0).Fill(1);
        }

        /// <summary>
        /// True if single subset and every plane's weights are all equal.
        /// C++: <c>bc7u::is_solid_blk</c> (basisu_transcoder.cpp) | Rust: <c>log_blk::is_solid_blk</c>
        /// </summary>
        public static bool IsSolidBlk(LogBc7Block logBlk)
        {
            Debug.Assert(logBlk.IsValid());

            if (logBlk.NumPartitions > 1)
                return false;

            int numPlanes = logBlk.NumPlanes < 2 ? logBlk.NumPlanes : 2;
            for (int p = 0; p < numPlanes; p++)
            {
                byte w0 = logBlk.GetWeight(p, 0);
                for (int w = 1; w < 16; w++)
                {
                    if (w0 != logBlk.GetWeight(p, w))
                        return false;
                }
            }

            return true;
        }

        /// <summary>
        /// True if the block's configuration matches its mode exactly and every pattern index,
        /// rotation, endpoint, and weight is in range.
        /// C++: <c>bc7u::validate_log_blk</c> (basisu_transcoder.cpp) | Rust: <c>log_blk::validate_log_blk</c>
        /// </summary>
        public static bool ValidateLogBlk(LogBc7Block logBlk)
        {
            int mode = logBlk.Mode;
            if (mode < 0 || mode > 7)
                return false;

            EndpointFormat fmt = G_ENDPOINT_FORMATS[mode];
            byte expectedNumPartitions = Bc7Tables.G_BC7_NUM_SUBSETS[mode];
            byte expectedNumPlanes = (byte)(mode == 4 || mode == 5 ? 2 : 1);
            byte expectedNumPbits = (byte)(expectedNumPartitions * fmt.NumPbits);
            byte expectedPatternBits = Bc7Tables.G_BC7_PARTITION_BITS[mode];
            byte expectedWeightBits0 = Bc7Tables.G_BC7_COLOR_INDEX_BITCOUNT[mode];
            byte expectedWeightBits1 = expectedNumPlanes == 2 ? Bc7Tables.G_BC7_ALPHA_INDEX_BITCOUNT[mode] : (byte)0;
            bool expectedSharedPbits = fmt.NumPbits == 1;

            if (logBlk.NumPartitions != expectedNumPartitions
                || logBlk.NumPlanes != expectedNumPlanes
                || logBlk.NumPbits != expectedNumPbits
                || logBlk.PatternBits != expectedPatternBits
                || logBlk.EndpointBits[0] != fmt.NumRgbBits
                || logBlk.EndpointBits[1] != fmt.NumABits
                || logBlk.WeightBits[0] != expectedWeightBits0
                || logBlk.WeightBits[1] != expectedWeightBits1
                || logBlk.SharedPbits != expectedSharedPbits)
            {
                return false;
            }

            if ((uint)logBlk.PatternIndex >= (1u << logBlk.PatternBits))
                return false;

            if (logBlk.NumPlanes == 2)
            {
                if (logBlk.DpRotationIndex >= 4)
                    return false;
            }
            else if (logBlk.DpRotationIndex > 0)
            {
                return false;
            }

            // PORTING NOTE (C++ quirk, ported as is): Mode4IndexSelector and Pbits[] are not range checked.

            for (int s = 0; s < logBlk.NumPartitions; s++)
            {
                for (int e = 0; e < 2; e++)
                {
                    for (int c = 0; c < 4; c++)
                    {
                        if ((uint)logBlk.GetEndpoint(s, e, c) >= (1u << logBlk.EndpointBits[c == 3 ? 1 : 0]))
                            return false;
                    }
                }
            }

            for (int p = 0; p < logBlk.NumPlanes; p++)
            {
                uint totalWeights = 1u << logBlk.WeightBits[p];
                for (int w = 0; w < 16; w++)
                {
                    if ((uint)logBlk.GetWeight(p, w) >= totalWeights)
                        return false;
                }
            }

            return true;
        }

        /// <summary>
        /// Stores subset <paramref name="subset"/>'s packed endpoints and p-bits into <paramref name="logBlk"/>.
        /// C++: <c>bc7u::set_endpoints</c> (basisu_transcoder.cpp) | Rust: <c>log_blk::set_endpoints</c>
        /// </summary>
        public static void SetEndpoints(
            LogBc7Block logBlk,
            uint subset,
            ReadOnlySpan<ColorRgba> endpoints,
            ReadOnlySpan<byte> pbits)
        {
            Debug.Assert(subset < logBlk.NumPartitions);
            if (subset >= 3u)
            {
                Debug.Assert(false, FormattableString.Invariant($"SetEndpoints: subset {subset} >= 3"));
                return;
            }

            int s = (int)subset;
            for (int e = 0; e < 2; e++)
            {
                for (int c = 0; c < 4; c++)
                {
                    uint numEndpointBits = logBlk.EndpointBits[c == 3 ? 1 : 0];
                    if (numEndpointBits == 0u)
                    {
                        logBlk.SetEndpoint(s, e, c, 0);
                    }
                    else
                    {
                        Debug.Assert(endpoints[e][c] < DetOps.Shl32(1u, (int)numEndpointBits));
                        logBlk.SetEndpoint(s, e, c, endpoints[e][c]);
                    }
                }
            }

            if (logBlk.NumPbits != 0)
            {
                int numPbitsPerSubset = (int)logBlk.GetNumPbitsPerSubset();
                for (int p = 0; p < numPbitsPerSubset; p++)
                {
                    Debug.Assert(pbits[p] <= 1);
                    logBlk.Pbits[s * numPbitsPerSubset + p] = pbits[p];
                }
            }
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static uint TexelSubset(LogBc7Block logBlk, int i)
        {
            int idx = logBlk.PatternIndex * 16 + i;
            byte[]? tab = logBlk.NumPartitions switch
            {
                2 => Bc7Tables.s_bc7Partition2,
                3 => Bc7Tables.s_bc7Partition3,
                _ => null,
            };
            if (tab is null)
                return 0u;
            Debug.Assert(idx < tab.Length);
            return (uint)idx < (uint)tab.Length ? tab[idx] : 0u;
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static bool TexelDecodeIndicesOk(LogBc7Block logBlk)
        {
            return logBlk.Mode4IndexSelector <= 1 && logBlk.DpRotationIndex <= 4;
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static ColorRgba DecodeTexel(LogBc7Block logBlk, ColorRgba ep0, ColorRgba ep1, int i, uint numComps)
        {
            unchecked
            {
                int sel = logBlk.Mode4IndexSelector;
                uint wSel = logBlk.GetWeight(sel, i);
                uint wbSel = logBlk.WeightBits[sel];

                byte r = (byte)Bc7u.Bc7Interp(ep0.R, ep1.R, wSel, wbSel);
                byte g = (byte)Bc7u.Bc7Interp(ep0.G, ep1.G, wSel, wbSel);
                byte b = (byte)Bc7u.Bc7Interp(ep0.B, ep1.B, wSel, wbSel);
                byte a = 255;

                if (numComps == 4u)
                {
                    int plane = logBlk.NumPlanes == 2 ? (1 - sel) : 0;
                    a = (byte)Bc7u.Bc7Interp(ep0.A, ep1.A, logBlk.GetWeight(plane, i), logBlk.WeightBits[plane]);
                }

                var res = new ColorRgba(r, g, b, a);
                if (logBlk.DpRotationIndex != 0)
                    res = res.SwapChannels(3, logBlk.DpRotationIndex - 1);
                return res;
            }
        }

        /// <summary>
        /// Decodes a logical BC7 block to 4x4 RGBA8 pixels.
        /// Returns false with all-zero pixels for an invalid block (<c>Mode &lt; 0</c>) or out-of-range fields.
        /// C++: <c>bc7u::unpack_bc7(const log_bc7_block&amp; log_blk, color_rgba* pPixels)</c> (basisu_transcoder.cpp)
        /// | Rust: <c>log_blk::unpack_bc7_log_to_pixels</c>
        /// </summary>
        public static bool UnpackBc7LogToPixels(LogBc7Block logBlk, Span<ColorRgba> pixels)
        {
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16", nameof(pixels));

            if (logBlk.Mode < 0)
            {
                Debug.Assert(false, "UnpackBc7LogToPixels: invalid block");
                pixels.Slice(0, 16).Clear();
                return false;
            }

            if (logBlk.NumPartitions < 1 || logBlk.NumPartitions > 3 || !TexelDecodeIndicesOk(logBlk))
            {
                Debug.Assert(false, "UnpackBc7LogToPixels: out of range block fields");
                pixels.Slice(0, 16).Clear();
                return false;
            }

            uint numComps = logBlk.GetNumComps();

            Span<ColorRgba> endpoints = stackalloc ColorRgba[6]; // [subset * 2 + colorIndex]
            for (uint subset = 0u; subset < logBlk.NumPartitions; subset++)
            {
                UnpackEndpoints(logBlk, endpoints.Slice((int)subset * 2, 2), subset);
            }

            for (int i = 0; i < 16; i++)
            {
                int subset = (int)TexelSubset(logBlk, i);
                pixels[i] = DecodeTexel(logBlk, endpoints[subset * 2], endpoints[subset * 2 + 1], i, numComps);
            }

            return true;
        }

        /// <summary>
        /// Decodes the single texel (<paramref name="x"/>, <paramref name="y"/>).
        /// Returns false with a zero pixel for an invalid block or out-of-range coordinates/fields.
        /// C++: <c>bc7u::unpack_bc7_texel</c> (basisu_transcoder.cpp) | Rust: <c>log_blk::unpack_bc7_texel</c>
        /// </summary>
        public static bool UnpackBc7Texel(LogBc7Block logBlk, out ColorRgba pixel, uint x, uint y)
        {
            if (logBlk.Mode < 0)
            {
                Debug.Assert(false, "UnpackBc7Texel: invalid block");
                pixel = default;
                return false;
            }

            uint idx = unchecked(x + y * 4u);
            if (idx >= 16u || !TexelDecodeIndicesOk(logBlk))
            {
                Debug.Assert(false, "UnpackBc7Texel: out of range texel or block fields");
                pixel = default;
                return false;
            }

            int i = (int)idx;
            uint numComps = logBlk.GetNumComps();
            uint subset = TexelSubset(logBlk, i);

            Span<ColorRgba> endpoints = stackalloc ColorRgba[2];
            UnpackEndpoints(logBlk, endpoints, subset);

            pixel = DecodeTexel(logBlk, endpoints[0], endpoints[1], i, numComps);
            return true;
        }

        /// <summary>
        /// Convenience overload returning the decoded texel at (<paramref name="x"/>, <paramref name="y"/>),
        /// or <c>default</c> on invalid block / out-of-range coordinates.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static ColorRgba UnpackBc7Texel(LogBc7Block logBlk, uint x, uint y)
        {
            UnpackBc7Texel(logBlk, out ColorRgba pixel, x, y);
            return pixel;
        }

        /// <summary>
        /// Returns the subset index of texel (<paramref name="x"/>, <paramref name="y"/>).
        /// C++: <c>bc7u::get_texel_subset</c> (basisu_transcoder.cpp) | Rust: <c>log_blk::get_texel_subset</c>
        /// </summary>
        public static uint GetTexelSubset(LogBc7Block logBlk, uint x, uint y)
        {
            uint i = unchecked(x + y * 4u);
            if (i >= 16u)
            {
                Debug.Assert(false, FormattableString.Invariant($"GetTexelSubset: bad texel ({x}, {y})"));
                return 0u;
            }
            return TexelSubset(logBlk, (int)i);
        }

        /// <summary>
        /// Swaps endpoints and inverts weights as needed so endpoint 0's component sum &lt;= endpoint 1's,
        /// per subset (single plane) or per plane (dual plane). Lossless in pixel space.
        /// C++: <c>bc7u::canonicalize_endpoints</c> (basisu_transcoder.cpp) | Rust: <c>log_blk::canonicalize_endpoints</c>
        /// </summary>
        public static void CanonicalizeEndpoints(LogBc7Block logBlk)
        {
            Debug.Assert(logBlk.IsValid());

            unchecked
            {
                Span<ColorRgba> e = stackalloc ColorRgba[2];

                if (logBlk.NumPlanes > 1)
                {
                    Debug.Assert(logBlk.NumPartitions == 1);
                    Debug.Assert(logBlk.NumPbits == 0);

                    UnpackEndpoints(logBlk, e, 0u);

                    uint numPlanes = logBlk.NumPlanes < 2 ? logBlk.NumPlanes : 2u;
                    for (uint p = 0u; p < numPlanes; p++)
                    {
                        uint l0 = 0u;
                        uint l1 = 0u;
                        for (uint c = 0u; c < 4u; c++)
                        {
                            if (logBlk.GetEndpointChannelWeightPlane(c) == p)
                            {
                                l0 += e[0][(int)c];
                                l1 += e[1][(int)c];
                            }
                        }

                        if (l0 <= l1)
                            continue;

                        for (uint c = 0u; c < 4u; c++)
                        {
                            if (logBlk.GetEndpointChannelWeightPlane(c) == p)
                            {
                                byte t = logBlk.GetEndpoint(0, 0, (int)c);
                                logBlk.SetEndpoint(0, 0, (int)c, logBlk.GetEndpoint(0, 1, (int)c));
                                logBlk.SetEndpoint(0, 1, (int)c, t);
                            }
                        }

                        uint maxWeightVal = logBlk.GetNumWeightVals(p) - 1u;
                        for (int w = 0; w < 16; w++)
                        {
                            byte wv = logBlk.GetWeight((int)p, w);
                            logBlk.SetWeight((int)p, w, (byte)(maxWeightVal - wv));
                        }
                    }
                }
                else
                {
                    int numComps = (int)logBlk.GetNumComps();
                    int numParts = logBlk.NumPartitions < 3 ? logBlk.NumPartitions : 3;

                    for (int s = 0; s < numParts; s++)
                    {
                        UnpackEndpoints(logBlk, e, (uint)s);

                        uint l0 = 0u;
                        uint l1 = 0u;
                        for (int c = 0; c < numComps; c++)
                        {
                            l0 += e[0][c];
                            l1 += e[1][c];
                        }

                        if (l0 <= l1)
                            continue;

                        for (int c = 0; c < numComps; c++)
                        {
                            byte t = logBlk.GetEndpoint(s, 0, c);
                            logBlk.SetEndpoint(s, 0, c, logBlk.GetEndpoint(s, 1, c));
                            logBlk.SetEndpoint(s, 1, c, t);
                        }

                        if (logBlk.GetNumPbitsPerSubset() == 2u)
                        {
                            byte tp = logBlk.Pbits[s * 2];
                            logBlk.Pbits[s * 2] = logBlk.Pbits[s * 2 + 1];
                            logBlk.Pbits[s * 2 + 1] = tp;
                        }

                        uint maxWeightVal = logBlk.GetNumWeightVals(0u) - 1u;

                        if (logBlk.NumPartitions == 1)
                        {
                            for (int w = 0; w < 16; w++)
                            {
                                byte wv = logBlk.GetWeight(0, w);
                                logBlk.SetWeight(0, w, (byte)(maxWeightVal - wv));
                            }
                        }
                        else
                        {
                            for (uint w = 0u; w < 16u; w++)
                            {
                                uint texelS = GetTexelSubset(logBlk, w & 3u, w >> 2);
                                if (texelS == (uint)s)
                                {
                                    byte wv = logBlk.GetWeight(0, (int)w);
                                    logBlk.SetWeight(0, (int)w, (byte)(maxWeightVal - wv));
                                }
                            }
                        }
                    }
                }
            }
        }

        /// <summary>
        /// Packs a logical BC7 block into <paramref name="physBytes"/> (must have length &gt;= 16).
        /// On invalid block (<c>Mode &lt; 0</c>, <c>Mode &gt; 7</c>, or mode 4 with <c>Mode4IndexSelector &gt; 1</c>),
        /// writes 16 zero bytes to <paramref name="physBytes"/> and returns <c>false</c> (matching C++ and Rust).
        /// C++: <c>bc7u::pack_bc7(const log_bc7_block&amp; log_blk, void* pPhys_block)</c> (basisu_transcoder.cpp)
        /// | Rust: <c>log_blk::pack_bc7</c>
        /// </summary>
        public static bool PackBc7(LogBc7Block logBlk, Span<byte> physBytes)
        {
            if (physBytes.Length < 16)
                throw new ArgumentException("physBytes must have length >= 16.", nameof(physBytes));
            Bc7Block phys = default;
            bool ok = PackBc7(logBlk, ref phys);
            phys.CopyTo(physBytes);
            return ok;
        }

        /// <summary>
        /// Packs a logical BC7 block into <paramref name="phys"/>.
        /// On invalid block (<c>Mode &lt; 0</c>, <c>Mode &gt; 7</c>, or mode 4 with <c>Mode4IndexSelector &gt; 1</c>),
        /// zeros <paramref name="phys"/> (all 16 bytes 0) and returns <c>false</c> (matching C++ and Rust).
        /// C++: <c>bc7u::pack_bc7(const log_bc7_block&amp; log_blk, void* pPhys_block)</c> (basisu_transcoder.cpp)
        /// | Rust: <c>log_blk::pack_bc7</c>
        /// </summary>
        public static bool PackBc7(LogBc7Block logBlk, ref Bc7Block phys)
        {
            sbyte mode = logBlk.Mode;
            if (mode < 0)
            {
                Debug.Assert(false, "PackBc7: invalid block");
                phys = default;
                return false;
            }

            uint partId = logBlk.PatternIndex;

            switch (mode)
            {
                case 0:
                case 2:
                {
                    Span<uint> lr = stackalloc uint[3] { logBlk.GetEndpoint(0, 0, 0), logBlk.GetEndpoint(1, 0, 0), logBlk.GetEndpoint(2, 0, 0) };
                    Span<uint> lg = stackalloc uint[3] { logBlk.GetEndpoint(0, 0, 1), logBlk.GetEndpoint(1, 0, 1), logBlk.GetEndpoint(2, 0, 1) };
                    Span<uint> lb = stackalloc uint[3] { logBlk.GetEndpoint(0, 0, 2), logBlk.GetEndpoint(1, 0, 2), logBlk.GetEndpoint(2, 0, 2) };
                    Span<uint> hr = stackalloc uint[3] { logBlk.GetEndpoint(0, 1, 0), logBlk.GetEndpoint(1, 1, 0), logBlk.GetEndpoint(2, 1, 0) };
                    Span<uint> hg = stackalloc uint[3] { logBlk.GetEndpoint(0, 1, 1), logBlk.GetEndpoint(1, 1, 1), logBlk.GetEndpoint(2, 1, 1) };
                    Span<uint> hb = stackalloc uint[3] { logBlk.GetEndpoint(0, 1, 2), logBlk.GetEndpoint(1, 1, 2), logBlk.GetEndpoint(2, 1, 2) };

                    if (mode == 0)
                    {
                        Span<uint> pbits = stackalloc uint[6]
                        {
                            logBlk.Pbits[0], logBlk.Pbits[1], logBlk.Pbits[2],
                            logBlk.Pbits[3], logBlk.Pbits[4], logBlk.Pbits[5],
                        };
                        Bc7fPack.EncodeMode0RgbBlock(
                            out phys, partId, lr, lg, lb, hr, hg, hb, pbits, logBlk.GetWeightsSpan(0));
                    }
                    else
                    {
                        Bc7fPack.EncodeMode2RgbBlock(
                            out phys, partId, lr, lg, lb, hr, hg, hb, logBlk.GetWeightsSpan(0));
                    }
                    return true;
                }
                case 1:
                case 3:
                {
                    Span<uint> lr = stackalloc uint[2] { logBlk.GetEndpoint(0, 0, 0), logBlk.GetEndpoint(1, 0, 0) };
                    Span<uint> lg = stackalloc uint[2] { logBlk.GetEndpoint(0, 0, 1), logBlk.GetEndpoint(1, 0, 1) };
                    Span<uint> lb = stackalloc uint[2] { logBlk.GetEndpoint(0, 0, 2), logBlk.GetEndpoint(1, 0, 2) };
                    Span<uint> hr = stackalloc uint[2] { logBlk.GetEndpoint(0, 1, 0), logBlk.GetEndpoint(1, 1, 0) };
                    Span<uint> hg = stackalloc uint[2] { logBlk.GetEndpoint(0, 1, 1), logBlk.GetEndpoint(1, 1, 1) };
                    Span<uint> hb = stackalloc uint[2] { logBlk.GetEndpoint(0, 1, 2), logBlk.GetEndpoint(1, 1, 2) };

                    if (mode == 1)
                    {
                        Bc7fPack.EncodeMode1RgbBlock(
                            out phys, partId, lr, lg, lb, hr, hg, hb,
                            logBlk.Pbits[0], logBlk.Pbits[1], logBlk.GetWeightsSpan(0));
                    }
                    else
                    {
                        Span<uint> pbits = stackalloc uint[4]
                        {
                            logBlk.Pbits[0], logBlk.Pbits[1], logBlk.Pbits[2], logBlk.Pbits[3],
                        };
                        Bc7fPack.EncodeMode3RgbBlock(
                            out phys, partId, lr, lg, lb, hr, hg, hb, pbits, logBlk.GetWeightsSpan(0));
                    }
                    return true;
                }
                case 4:
                {
                    int sel = logBlk.Mode4IndexSelector;
                    if (sel > 1)
                    {
                        Debug.Assert(false, FormattableString.Invariant($"PackBc7: mode 4 index selector {sel} > 1"));
                        phys = default;
                        return false;
                    }
                    // Always wants RGB weights first, then A
                    Bc7fPack.EncodeMode4RgbaBlock(
                        out phys,
                        logBlk.GetEndpoint(0, 0, 0), logBlk.GetEndpoint(0, 0, 1),
                        logBlk.GetEndpoint(0, 0, 2), logBlk.GetEndpoint(0, 0, 3),
                        logBlk.GetEndpoint(0, 1, 0), logBlk.GetEndpoint(0, 1, 1),
                        logBlk.GetEndpoint(0, 1, 2), logBlk.GetEndpoint(0, 1, 3),
                        logBlk.GetWeightsSpan(sel),
                        logBlk.GetWeightsSpan(1 - sel),
                        logBlk.DpRotationIndex,
                        logBlk.Mode4IndexSelector);
                    return true;
                }
                case 5:
                {
                    Bc7fPack.EncodeMode5RgbaBlock(
                        out phys,
                        logBlk.GetEndpoint(0, 0, 0), logBlk.GetEndpoint(0, 0, 1),
                        logBlk.GetEndpoint(0, 0, 2), logBlk.GetEndpoint(0, 0, 3),
                        logBlk.GetEndpoint(0, 1, 0), logBlk.GetEndpoint(0, 1, 1),
                        logBlk.GetEndpoint(0, 1, 2), logBlk.GetEndpoint(0, 1, 3),
                        logBlk.GetWeightsSpan(0),
                        logBlk.GetWeightsSpan(1),
                        logBlk.DpRotationIndex);
                    return true;
                }
                case 6:
                {
                    Bc7fPack.EncodeMode6RgbaBlock(
                        out phys,
                        logBlk.GetEndpoint(0, 0, 0), logBlk.GetEndpoint(0, 0, 1),
                        logBlk.GetEndpoint(0, 0, 2), logBlk.GetEndpoint(0, 0, 3),
                        logBlk.Pbits[0],
                        logBlk.GetEndpoint(0, 1, 0), logBlk.GetEndpoint(0, 1, 1),
                        logBlk.GetEndpoint(0, 1, 2), logBlk.GetEndpoint(0, 1, 3),
                        logBlk.Pbits[1],
                        logBlk.GetWeightsSpan(0));
                    return true;
                }
                case 7:
                {
                    Span<uint> lr = stackalloc uint[2] { logBlk.GetEndpoint(0, 0, 0), logBlk.GetEndpoint(1, 0, 0) };
                    Span<uint> lg = stackalloc uint[2] { logBlk.GetEndpoint(0, 0, 1), logBlk.GetEndpoint(1, 0, 1) };
                    Span<uint> lb = stackalloc uint[2] { logBlk.GetEndpoint(0, 0, 2), logBlk.GetEndpoint(1, 0, 2) };
                    Span<uint> la = stackalloc uint[2] { logBlk.GetEndpoint(0, 0, 3), logBlk.GetEndpoint(1, 0, 3) };
                    Span<uint> hr = stackalloc uint[2] { logBlk.GetEndpoint(0, 1, 0), logBlk.GetEndpoint(1, 1, 0) };
                    Span<uint> hg = stackalloc uint[2] { logBlk.GetEndpoint(0, 1, 1), logBlk.GetEndpoint(1, 1, 1) };
                    Span<uint> hb = stackalloc uint[2] { logBlk.GetEndpoint(0, 1, 2), logBlk.GetEndpoint(1, 1, 2) };
                    Span<uint> ha = stackalloc uint[2] { logBlk.GetEndpoint(0, 1, 3), logBlk.GetEndpoint(1, 1, 3) };
                    Span<uint> pbits = stackalloc uint[4]
                    {
                        logBlk.Pbits[0], logBlk.Pbits[1], logBlk.Pbits[2], logBlk.Pbits[3],
                    };
                    Bc7fPack.EncodeMode7RgbaBlock(
                        out phys, partId, lr, lg, lb, la, hr, hg, hb, ha, pbits, logBlk.GetWeightsSpan(0));
                    return true;
                }
                default:
                {
                    Debug.Assert(false, FormattableString.Invariant($"PackBc7: bad mode {mode}"));
                    phys = default;
                    return false;
                }
            }
        }

        /// <summary>
        /// True if <paramref name="a"/>'s mode/configuration matches <paramref name="b"/>'s.
        /// C++: <c>bc7u::compare_block_configs</c> (basisu_transcoder.cpp) | Rust: <c>log_blk::compare_block_configs</c>
        /// </summary>
        public static bool CompareBlockConfigs(LogBc7Block a, LogBc7Block b, bool comparePartitionIndex = true)
        {
            Debug.Assert(a.IsValid() && b.IsValid());
            if (!a.IsValid() || !b.IsValid())
                return false;

            if (a.Mode != b.Mode)
                return false;

            if (a.NumPartitions != b.NumPartitions || a.PatternBits != b.PatternBits)
                return false;

            if (comparePartitionIndex && a.PatternIndex != b.PatternIndex)
                return false;

            return a.NumPlanes == b.NumPlanes
                && a.DpRotationIndex == b.DpRotationIndex
                && a.Mode4IndexSelector == b.Mode4IndexSelector
                && a.EndpointBits[0] == b.EndpointBits[0]
                && a.EndpointBits[1] == b.EndpointBits[1]
                && a.WeightBits[0] == b.WeightBits[0]
                && a.WeightBits[1] == b.WeightBits[1]
                && a.NumPbits == b.NumPbits
                && a.SharedPbits == b.SharedPbits;
        }

        /// <summary>
        /// Compares all 4 components of each subset's endpoints.
        /// C++: <c>bc7u::compare_block_endpoints</c> (basisu_transcoder.cpp) | Rust: <c>log_blk::compare_block_endpoints</c>
        /// </summary>
        public static bool CompareBlockEndpoints(LogBc7Block a, LogBc7Block b)
        {
            if (a.NumPartitions != b.NumPartitions
                || a.EndpointBits[0] != b.EndpointBits[0]
                || a.EndpointBits[1] != b.EndpointBits[1])
            {
                return false;
            }

            int n = a.NumPartitions < 3 ? a.NumPartitions : 3;
            return a.Endpoints.AsSpan(0, n * 8).SequenceEqual(b.Endpoints.AsSpan(0, n * 8));
        }

        /// <summary>
        /// C++: <c>bc7u::compare_block_pbits</c> (basisu_transcoder.cpp) | Rust: <c>log_blk::compare_block_pbits</c>.
        /// </summary>
        public static bool CompareBlockPbits(LogBc7Block a, LogBc7Block b)
        {
            if (a.NumPbits != b.NumPbits || a.SharedPbits != b.SharedPbits)
                return false;

            int n = a.NumPbits < 6 ? a.NumPbits : 6;
            return a.Pbits.AsSpan(0, n).SequenceEqual(b.Pbits.AsSpan(0, n));
        }

        /// <summary>
        /// C++: <c>bc7u::compare_block_weights</c> (basisu_transcoder.cpp) | Rust: <c>log_blk::compare_block_weights</c>.
        /// </summary>
        public static bool CompareBlockWeights(LogBc7Block a, LogBc7Block b)
        {
            if (a.NumPlanes != b.NumPlanes
                || a.WeightBits[0] != b.WeightBits[0]
                || a.WeightBits[1] != b.WeightBits[1])
            {
                return false;
            }

            int n = a.NumPlanes < 2 ? a.NumPlanes : 2;
            return a.Weights.AsSpan(0, n * 16).SequenceEqual(b.Weights.AsSpan(0, n * 16));
        }

        /// <summary>
        /// Compares configuration (including pattern index), endpoints, p-bits, and weights.
        /// C++: <c>bc7u::compare_block_full</c> (basisu_transcoder.cpp) | Rust: <c>log_blk::compare_block_full</c>
        /// </summary>
        public static bool CompareBlockFull(LogBc7Block a, LogBc7Block b)
        {
            return CompareBlockConfigs(a, b, true)
                && CompareBlockEndpoints(a, b)
                && CompareBlockPbits(a, b)
                && CompareBlockWeights(a, b);
        }
    }
}
