// Blocks.cs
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

// C++: transcoder/basisu_astc_helpers.h (astc_block, log_astc_block, pack_stats, set_ldr_solid_block)
// Rust: rust/xuastc-dec/src/astc_helpers/blocks.rs

using System;
using System.Buffers.Binary;
using System.Runtime.CompilerServices;

namespace BasisUniversal.AstcHelpers
{
    /// <summary>
    /// A 16-byte physical ASTC block stored as two little-endian 64-bit halves (<see cref="Lo"/>, <see cref="Hi"/>)
    /// for zero-GC, zero-<c>unsafe</c> value semantics. Bit <c>k</c> is bit <c>k &amp; 7</c> of byte <c>k &gt;&gt; 3</c>.
    /// C++: <c>astc_helpers::astc_block</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>blocks::AstcBlock</c>
    /// </summary>
    public struct AstcBlock : IEquatable<AstcBlock>
    {
        /// <summary>Low 8 bytes (bytes 0..7 in little-endian layout).</summary>
        public ulong Lo;
        /// <summary>High 8 bytes (bytes 8..15 in little-endian layout).</summary>
        public ulong Hi;

        /// <summary>Creates a block from its two little-endian 64-bit halves.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public AstcBlock(ulong lo, ulong hi)
        {
            Lo = lo;
            Hi = hi;
        }

        /// <summary>Reads 16 bytes in little-endian order into an <see cref="AstcBlock"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static AstcBlock FromBytes(ReadOnlySpan<byte> bytes)
        {
            if (bytes.Length < 16)
                throw new ArgumentException("Source span must have length >= 16.", nameof(bytes));
            return new AstcBlock(
                BinaryPrimitives.ReadUInt64LittleEndian(bytes),
                BinaryPrimitives.ReadUInt64LittleEndian(bytes.Slice(8)));
        }

        /// <summary>Constructs an <see cref="AstcBlock"/> from a <see cref="Uint128"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static AstcBlock FromUint128(Uint128 bits) => new AstcBlock(bits.Lo, bits.Hi);

        /// <summary>Views this block as a <see cref="Uint128"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly Uint128 ToUint128() => new Uint128(Lo, Hi);

        /// <summary>Writes the 16 block bytes in little-endian order into <paramref name="dst"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public readonly void CopyTo(Span<byte> dst)
        {
            if (dst.Length < 16)
                throw new ArgumentException("Destination span must have length >= 16.", nameof(dst));
            BinaryPrimitives.WriteUInt64LittleEndian(dst, Lo);
            BinaryPrimitives.WriteUInt64LittleEndian(dst.Slice(8), Hi);
        }

        /// <summary>Returns a newly allocated 16-byte array copy of this block.</summary>
        public readonly byte[] ToArray()
        {
            byte[] dst = new byte[16];
            CopyTo(dst);
            return dst;
        }

        /// <summary>Gets or sets byte <paramref name="index"/> (0..15) of the physical block.</summary>
        public byte this[int index]
        {
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            readonly get
            {
                if (index < 0 || index >= 16)
                    throw new ArgumentOutOfRangeException(nameof(index));
                unchecked
                {
                    return index < 8
                        ? (byte)(Lo >> (index * 8))
                        : (byte)(Hi >> ((index - 8) * 8));
                }
            }
            [MethodImpl(MethodImplOptions.AggressiveInlining)]
            set
            {
                if (index < 0 || index >= 16)
                    throw new ArgumentOutOfRangeException(nameof(index));
                unchecked
                {
                    if (index < 8)
                    {
                        int shift = index * 8;
                        Lo = (Lo & ~(0xFFul << shift)) | ((ulong)value << shift);
                    }
                    else
                    {
                        int shift = (index - 8) * 8;
                        Hi = (Hi & ~(0xFFul << shift)) | ((ulong)value << shift);
                    }
                }
            }
        }

        /// <inheritdoc />
        public readonly bool Equals(AstcBlock other) => Lo == other.Lo && Hi == other.Hi;

        /// <inheritdoc />
        public readonly override bool Equals(object? obj) => obj is AstcBlock other && Equals(other);

        /// <inheritdoc />
        public readonly override int GetHashCode() => HashCode.Combine(Lo, Hi);

        public static bool operator ==(AstcBlock a, AstcBlock b) => a.Lo == b.Lo && a.Hi == b.Hi;
        public static bool operator !=(AstcBlock a, AstcBlock b) => a.Lo != b.Lo || a.Hi != b.Hi;
    }

    /// <summary>
    /// A logical (unpacked) ASTC block. Implemented as a reusable <c>sealed class</c> with fixed-length arrays
    /// so callers can reuse instances across blocks with zero GC allocations and no large struct copies.
    /// Equality compares the active union member only (<see cref="SolidColor"/> when either solid flag is set,
    /// else <see cref="Weights"/>), matching Rust <c>LogAstcBlock::eq</c>.
    /// C++: <c>astc_helpers::log_astc_block</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>blocks::LogAstcBlock</c>
    /// </summary>
    public sealed class LogAstcBlock : IEquatable<LogAstcBlock>
    {
        /// <summary>C++: <c>m_error_flag</c> (basisu_astc_helpers.h).</summary>
        public bool ErrorFlag;
        /// <summary>LDR void-extent block. C++: <c>m_solid_color_flag_ldr</c> (basisu_astc_helpers.h).</summary>
        public bool SolidColorFlagLdr;
        /// <summary>HDR void-extent block. C++: <c>m_solid_color_flag_hdr</c> (basisu_astc_helpers.h).</summary>
        public bool SolidColorFlagHdr;
        /// <summary>User-defined value, not used by this module. C++: <c>m_user_mode</c> (basisu_astc_helpers.h).</summary>
        public byte UserMode;
        /// <summary>Weight-grid width. C++: <c>m_grid_width</c> (basisu_astc_helpers.h).</summary>
        public byte GridWidth;
        /// <summary>Weight-grid height. C++: <c>m_grid_height</c> (basisu_astc_helpers.h).</summary>
        public byte GridHeight;
        /// <summary>Two weight planes. C++: <c>m_dual_plane</c> (basisu_astc_helpers.h).</summary>
        public bool DualPlane;
        /// <summary>Weight ISE range (0..=11). C++: <c>m_weight_ise_range</c> (basisu_astc_helpers.h).</summary>
        public byte WeightIseRange;
        /// <summary>Endpoint ISE range (4..=20). C++: <c>m_endpoint_ise_range</c> (basisu_astc_helpers.h).</summary>
        public byte EndpointIseRange;
        /// <summary>Channel of weight plane 1 (dual plane only). C++: <c>m_color_component_selector</c> (basisu_astc_helpers.h).</summary>
        public byte ColorComponentSelector;
        /// <summary>Partitions (subsets), 1..=4. C++: <c>m_num_partitions</c> (basisu_astc_helpers.h).</summary>
        public byte NumPartitions;
        /// <summary>Multi-partition CEM encoding used although all CEMs are equal. C++: <c>m_uses_suboptimal_cem_encoding</c> (basisu_astc_helpers.h).</summary>
        public bool UsesSuboptimalCemEncoding;
        /// <summary>Partition seed (10 bits). C++: <c>m_partition_id</c> (basisu_astc_helpers.h).</summary>
        public ushort PartitionId;

        /// <summary>Each partition's CEM (length 4). C++: <c>m_color_endpoint_modes</c> (basisu_astc_helpers.h).</summary>
        public readonly byte[] ColorEndpointModes = new byte[AstcConstants.MAX_PARTITIONS];
        /// <summary>Weight-grid ISE symbols (length 64; dual plane: interleaved p0, p1). C++: <c>m_weights</c> (basisu_astc_helpers.h).</summary>
        public readonly byte[] Weights = new byte[AstcConstants.MAX_GRID_WEIGHTS];
        /// <summary>Void-extent colour (length 4; UNORM16 for LDR, FP16 bits for HDR). C++: <c>m_solid_color</c> (basisu_astc_helpers.h).</summary>
        public readonly ushort[] SolidColor = new ushort[4];
        /// <summary>Endpoint ISE symbols, partition-major (length 18). C++: <c>m_endpoints</c> (basisu_astc_helpers.h).</summary>
        public readonly byte[] Endpoints = new byte[AstcConstants.MAX_ENDPOINT_VALS];

        /// <summary>True if either solid flag is set, i.e. <see cref="SolidColor"/> is the active union member.</summary>
        public bool IsSolid => SolidColorFlagLdr || SolidColorFlagHdr;

        /// <summary>
        /// Resets every field and array element to zero without allocating.
        /// C++: <c>astc_helpers::log_astc_block::clear</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>LogAstcBlock::clear</c>
        /// </summary>
        public void Clear()
        {
            ErrorFlag = false;
            SolidColorFlagLdr = false;
            SolidColorFlagHdr = false;
            UserMode = 0;
            GridWidth = 0;
            GridHeight = 0;
            DualPlane = false;
            WeightIseRange = 0;
            EndpointIseRange = 0;
            ColorComponentSelector = 0;
            NumPartitions = 0;
            UsesSuboptimalCemEncoding = false;
            PartitionId = 0;
            Array.Clear(ColorEndpointModes, 0, ColorEndpointModes.Length);
            Array.Clear(Weights, 0, Weights.Length);
            Array.Clear(SolidColor, 0, SolidColor.Length);
            Array.Clear(Endpoints, 0, Endpoints.Length);
        }

        /// <summary>Copies all fields and arrays from <paramref name="other"/> without allocating.</summary>
        public void CopyFrom(LogAstcBlock other)
        {
            ErrorFlag = other.ErrorFlag;
            SolidColorFlagLdr = other.SolidColorFlagLdr;
            SolidColorFlagHdr = other.SolidColorFlagHdr;
            UserMode = other.UserMode;
            GridWidth = other.GridWidth;
            GridHeight = other.GridHeight;
            DualPlane = other.DualPlane;
            WeightIseRange = other.WeightIseRange;
            EndpointIseRange = other.EndpointIseRange;
            ColorComponentSelector = other.ColorComponentSelector;
            NumPartitions = other.NumPartitions;
            UsesSuboptimalCemEncoding = other.UsesSuboptimalCemEncoding;
            PartitionId = other.PartitionId;
            Buffer.BlockCopy(other.ColorEndpointModes, 0, ColorEndpointModes, 0, ColorEndpointModes.Length);
            Buffer.BlockCopy(other.Weights, 0, Weights, 0, Weights.Length);
            Array.Copy(other.SolidColor, SolidColor, SolidColor.Length);
            Buffer.BlockCopy(other.Endpoints, 0, Endpoints, 0, Endpoints.Length);
        }

        /// <summary>Allocates a deep copy of this block.</summary>
        public LogAstcBlock Clone()
        {
            var copy = new LogAstcBlock();
            copy.CopyFrom(this);
            return copy;
        }

        /// <summary>
        /// Active-member equality: compares <see cref="SolidColor"/> when either block has a solid flag set,
        /// else <see cref="Weights"/>; all other fields are always compared.
        /// Rust: <c>PartialEq for LogAstcBlock</c> (<c>blocks.rs</c>)
        /// </summary>
        public bool Equals(LogAstcBlock? other)
        {
            if (other is null)
                return false;
            if (ReferenceEquals(this, other))
                return true;

            bool active = (IsSolid || other.IsSolid)
                ? SolidColor.AsSpan().SequenceEqual(other.SolidColor)
                : Weights.AsSpan().SequenceEqual(other.Weights);

            return active
                && ErrorFlag == other.ErrorFlag
                && SolidColorFlagLdr == other.SolidColorFlagLdr
                && SolidColorFlagHdr == other.SolidColorFlagHdr
                && UserMode == other.UserMode
                && GridWidth == other.GridWidth
                && GridHeight == other.GridHeight
                && DualPlane == other.DualPlane
                && WeightIseRange == other.WeightIseRange
                && EndpointIseRange == other.EndpointIseRange
                && ColorComponentSelector == other.ColorComponentSelector
                && NumPartitions == other.NumPartitions
                && UsesSuboptimalCemEncoding == other.UsesSuboptimalCemEncoding
                && PartitionId == other.PartitionId
                && ColorEndpointModes.AsSpan().SequenceEqual(other.ColorEndpointModes)
                && Endpoints.AsSpan().SequenceEqual(other.Endpoints);
        }

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is LogAstcBlock other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode()
        {
            var hc = new HashCode();
            hc.Add(ErrorFlag);
            hc.Add(SolidColorFlagLdr);
            hc.Add(SolidColorFlagHdr);
            hc.Add(UserMode);
            hc.Add(GridWidth);
            hc.Add(GridHeight);
            hc.Add(DualPlane);
            hc.Add(WeightIseRange);
            hc.Add(EndpointIseRange);
            hc.Add(ColorComponentSelector);
            hc.Add(NumPartitions);
            hc.Add(UsesSuboptimalCemEncoding);
            hc.Add(PartitionId);
            if (IsSolid)
            {
                for (int i = 0; i < 4; i++)
                    hc.Add(SolidColor[i]);
            }
            else
            {
                for (int i = 0; i < Weights.Length; i++)
                    hc.Add(Weights[i]);
            }
            for (int i = 0; i < ColorEndpointModes.Length; i++)
                hc.Add(ColorEndpointModes[i]);
            for (int i = 0; i < Endpoints.Length; i++)
                hc.Add(Endpoints[i]);
            return hc.ToHashCode();
        }
    }

    /// <summary>
    /// Bit counts accumulated by the packers.
    /// C++: <c>astc_helpers::pack_stats</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>blocks::PackStats</c>
    /// </summary>
    public struct PackStats : IEquatable<PackStats>
    {
        /// <summary>C++: <c>m_header_bits</c> (basisu_astc_helpers.h).</summary>
        public uint HeaderBits;
        /// <summary>C++: <c>m_endpoint_bits</c> (basisu_astc_helpers.h).</summary>
        public uint EndpointBits;
        /// <summary>C++: <c>m_weight_bits</c> (basisu_astc_helpers.h).</summary>
        public uint WeightBits;

        /// <summary>Resets all counts to zero. C++: <c>pack_stats::clear</c> (basisu_astc_helpers.h).</summary>
        public void Clear()
        {
            HeaderBits = 0u;
            EndpointBits = 0u;
            WeightBits = 0u;
        }

        /// <inheritdoc />
        public readonly bool Equals(PackStats other) =>
            HeaderBits == other.HeaderBits && EndpointBits == other.EndpointBits && WeightBits == other.WeightBits;

        /// <inheritdoc />
        public readonly override bool Equals(object? obj) => obj is PackStats other && Equals(other);

        /// <inheritdoc />
        public readonly override int GetHashCode() => HashCode.Combine(HeaderBits, EndpointBits, WeightBits);

        public static bool operator ==(PackStats a, PackStats b) => a.Equals(b);
        public static bool operator !=(PackStats a, PackStats b) => !a.Equals(b);
    }

    /// <summary>
    /// Block helper methods.
    /// C++: <c>transcoder/basisu_astc_helpers.h</c> | Rust: <c>astc_helpers/blocks.rs</c>
    /// </summary>
    public static class Blocks
    {
        /// <summary>
        /// Makes <paramref name="blk"/> an LDR void-extent block of the 8-bit colour <c>(r, g, b, a)</c>:
        /// clears it, sets <see cref="LogAstcBlock.SolidColorFlagLdr"/>, and stores each component as <c>(ushort)(v | (v &lt;&lt; 8))</c>.
        /// C++: <c>astc_helpers::set_ldr_solid_block</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>blocks::set_ldr_solid_block</c>
        /// </summary>
        public static void SetLdrSolidBlock(LogAstcBlock blk, uint r, uint g, uint b, uint a)
        {
            blk.Clear();
            blk.SolidColorFlagLdr = true;
            unchecked
            {
                blk.SolidColor[0] = (ushort)(r | (r << 8));
                blk.SolidColor[1] = (ushort)(g | (g << 8));
                blk.SolidColor[2] = (ushort)(b | (b << 8));
                blk.SolidColor[3] = (ushort)(a | (a << 8));
            }
        }
    }
}
