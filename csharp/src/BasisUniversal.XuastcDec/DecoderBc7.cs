// DecoderBc7.cs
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

// C++: basisu_lowlevel_xuastc_ldr_transcoder::transcode_slice for cBC7 with cDecodeFlagXUASTCLDRDisableFastBC7Transcoding
// Rust: rust/xuastc-dec/src/decoder_bc7.rs

using System;
using System.Collections.Generic;
using System.Threading.Tasks;
using BasisUniversal.AstcHelpers;
using BasisUniversal.Bc7f;
using BasisUniversal.XuastcDec.Ktx2;
using BasisUniversal.XuastcDec.Xuastc;

namespace BasisUniversal.XuastcDec
{
    /// <summary>
    /// An image transcoded to BC7 (16-byte blocks).
    /// Rust: <c>xuastc_dec::Bc7Image</c>
    /// </summary>
    public sealed class Bc7Image
    {
        /// <summary>Image width in pixels (the level's KTX2 width).</summary>
        public readonly uint Width;
        /// <summary>Image height in pixels.</summary>
        public readonly uint Height;
        /// <summary>Blocks per row: <c>ceil(Width / 4)</c>.</summary>
        public readonly uint NumBlocksX;
        /// <summary>Block rows: <c>ceil(Height / 4)</c>.</summary>
        public readonly uint NumBlocksY;
        /// <summary><c>NumBlocksX * NumBlocksY</c> 16-byte BC7 blocks, raster order.</summary>
        public readonly byte[] Blocks;
        /// <summary>True if the deblocking filter was applied before BC7 encoding.</summary>
        public readonly bool Deblocked;
        /// <summary>The <c>bc7f</c> flags used (<see cref="Bc7Flags"/>).</summary>
        public readonly uint Bc7fFlags;
        /// <summary>The level stream's facts and header (<see cref="LevelHeader.HasAlpha"/> chose RGBA vs RGB encoder).</summary>
        public readonly LevelInfo LevelInfo;

        internal Bc7Image(
            uint width,
            uint height,
            uint numBlocksX,
            uint numBlocksY,
            byte[] blocks,
            bool deblocked,
            uint bc7fFlags,
            LevelInfo levelInfo)
        {
            Width = width;
            Height = height;
            NumBlocksX = numBlocksX;
            NumBlocksY = numBlocksY;
            Blocks = blocks;
            Deblocked = deblocked;
            Bc7fFlags = bc7fFlags;
            LevelInfo = levelInfo;
        }
    }

    public sealed partial class Decoder
    {
        private sealed class Bc7Sink : IBlockSink
        {
            public readonly RgbaSink Rgba;
            public readonly List<ColorRgba?>? Solid;

            public Bc7Sink(RgbaSink rgba, bool trackSolid)
            {
                Rgba = rgba;
                Solid = trackSolid ? new List<ColorRgba?>() : null;
            }

            public XuastcError Put(uint bx, uint by, LogAstcBlock blk, BlockMeta meta)
            {
                XuastcError err = Rgba.Put(bx, by, blk, meta);
                if (!err.IsOk)
                    return err;
                if (Solid is not null)
                {
                    try
                    {
                        if (blk.SolidColorFlagLdr)
                        {
                            Solid.Add(new ColorRgba(
                                unchecked((byte)(blk.SolidColor[0] >> 8)),
                                unchecked((byte)(blk.SolidColor[1] >> 8)),
                                unchecked((byte)(blk.SolidColor[2] >> 8)),
                                unchecked((byte)(blk.SolidColor[3] >> 8))));
                        }
                        else
                        {
                            Solid.Add(null);
                        }
                    }
                    catch (OutOfMemoryException)
                    {
                        return XuastcError.OutOfMemory();
                    }
                }
                return XuastcError.Ok;
            }
        }

        private readonly struct Bc7Fetch
        {
            public readonly bool Direct4x4;
            public readonly uint MaxY;

            private Bc7Fetch(bool direct4x4, uint maxY)
            {
                Direct4x4 = direct4x4;
                MaxY = maxY;
            }

            public static Bc7Fetch Direct => new Bc7Fetch(true, 0u);
            public static Bc7Fetch Clamped(uint maxY) => new Bc7Fetch(false, maxY);
        }

        private static DecodeError EncodeBc7Rows(
            Span<byte> output,
            ReadOnlySpan<byte> padded,
            uint pw,
            uint nbx,
            uint row0,
            uint row1,
            in Bc7Fetch fetch,
            ColorRgba?[] solid,
            bool hasAlpha,
            uint flags)
        {
            uint pwSafe = pw > 1u ? pw : 1u;
            uint ph = (uint)((ulong)(uint)padded.Length / 4ul / (ulong)pwSafe);
            Span<ColorRgba> px = stackalloc ColorRgba[16];

            for (uint by = row0; by < row1; by++)
            {
                for (uint bx = 0u; bx < nbx; bx++)
                {
                    ulong oU64 = ((ulong)(by - row0) * (ulong)nbx + (ulong)bx) * 16ul;
                    if (oU64 + 16ul > (ulong)(uint)output.Length)
                        return DecodeError.Internal("bc7 encode index");
                    Span<byte> dst = output.Slice((int)oU64, 16);

                    if (fetch.Direct4x4)
                    {
                        int si = (int)((ulong)by * (ulong)nbx + (ulong)bx);
                        if ((uint)si < (uint)solid.Length && solid[si].HasValue)
                        {
                            Bc7fPack.PackMode5Solid(dst, solid[si]!.Value);
                            continue;
                        }
                    }

                    for (uint y = 0u; y < 4u; y++)
                    {
                        for (uint x = 0u; x < 4u; x++)
                        {
                            uint sx;
                            uint sy;
                            if (fetch.Direct4x4)
                            {
                                sx = bx * 4u + x;
                                sy = by * 4u + y;
                            }
                            else
                            {
                                sx = bx * 4u + x;
                                if (sx >= pw) sx = pw - 1u;
                                sy = by * 4u + y;
                                if (sy >= fetch.MaxY) sy = fetch.MaxY - 1u;
                            }
                            if (sy >= ph)
                                return DecodeError.Internal("bc7 encode index");
                            ulong sU64 = ((ulong)sy * (ulong)pw + (ulong)sx) * 4ul;
                            if (sU64 + 4ul > (ulong)(uint)padded.Length)
                                return DecodeError.Internal("bc7 encode index");
                            int s = (int)sU64;
                            px[(int)(y * 4u + x)] = new ColorRgba(padded[s], padded[s + 1], padded[s + 2], padded[s + 3]);
                        }
                    }

                    if (hasAlpha)
                    {
                        Bc7fAnalytical.FastPackBc7AutoRgba(dst, px, flags);
                    }
                    else
                    {
                        // Stream header claims no alpha: force A = 255 before RGB-only bc7f encode (matches C++ xuastc_bc7f_force_opaque_4x4).
                        for (int i = 0; i < 16; i++)
                            px[i] = px[i].WithAlpha(255);
                        Bc7fAnalytical.FastPackBc7AutoRgb(dst, px, flags);
                    }
                }
            }

            return DecodeError.Ok;
        }

        private static DecodeError EncodeBc7Bands(
            byte[] output,
            byte[] padded,
            uint pw,
            uint nbx,
            uint nby,
            uint threads,
            Bc7Fetch fetch,
            ColorRgba?[] solid,
            bool hasAlpha,
            uint flags,
            Action<int, Action<int>>? parallelFor)
        {
            uint rowsPerBand = LevelHeader.DivCeil(nby, threads > 1u ? threads : 1u);
            uint numBands = LevelHeader.DivCeil(nby, rowsPerBand);
            if (numBands <= 1u)
                return EncodeBc7Rows(output, padded, pw, nbx, 0u, nby, in fetch, solid, hasAlpha, flags);

            int numBandsInt = (int)numBands;
            var results = new DecodeError[numBandsInt];
            var completed = new bool[numBandsInt];

            Action<int> bandBody = bandIdx =>
            {
                if ((uint)bandIdx >= (uint)numBandsInt)
                    throw new ArgumentOutOfRangeException(nameof(bandIdx));
                ulong r0U64 = (ulong)(uint)bandIdx * (ulong)rowsPerBand;
                uint row0 = r0U64 < nby ? (uint)r0U64 : nby;
                ulong r1U64 = r0U64 + rowsPerBand;
                uint row1 = r1U64 < nby ? (uint)r1U64 : nby;
                int ofs = (int)((ulong)row0 * (ulong)nbx * 16ul);
                int len = (int)((ulong)(row1 - row0) * (ulong)nbx * 16ul);
                results[bandIdx] = EncodeBc7Rows(
                    output.AsSpan(ofs, len),
                    padded,
                    pw,
                    nbx,
                    row0,
                    row1,
                    in fetch,
                    solid,
                    hasAlpha,
                    flags);
                completed[bandIdx] = true;
            };

            if (parallelFor is not null)
            {
                parallelFor(numBandsInt, bandBody);
            }
            else
            {
                uint maxWorkers = threads < numBands ? threads : numBands;
                var options = new ParallelOptions { MaxDegreeOfParallelism = (int)maxWorkers };
                Parallel.For(0, numBandsInt, options, bandBody);
            }

            for (int i = 0; i < numBandsInt; i++)
            {
                if (!completed[i])
                    return DecodeError.Internal("bc7 band not encoded");
                if (!results[i].IsOk)
                    return results[i];
            }

            return DecodeError.Ok;
        }

        /// <summary>
        /// Decodes image <c>(level, layer, face)</c> to RGBA8, deblocks it per <see cref="DecodeParams.Deblocking"/>,
        /// and encodes every 4x4 block to BC7 with <see cref="Bc7fAnalytical"/> (byte-identical to C++ <c>cTFBC7_RGBA</c>
        /// with <c>cDecodeFlagXUASTCLDRDisableFastBC7Transcoding</c>).
        /// </summary>
        public bool TryDecodeBc7(
            uint level,
            uint layer,
            uint face,
            in DecodeParams decodeParams,
            out Bc7Image? image,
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

            ulong pw64 = (ulong)img.BlocksX * (ulong)bw;
            ulong ph64 = (ulong)img.BlocksY * (ulong)bh;
            if (pw64 > uint.MaxValue || ph64 > uint.MaxValue)
            {
                error = DecodeError.OutOfMemory();
                return false;
            }
            uint pw = (uint)pw64;
            uint ph = (uint)ph64;
            bool direct4x4 = !deblock && bw == 4u && bh == 4u;
            DecodeMode mode = info.Header.SrgbDecodeProfile ? DecodeMode.DECODE_MODE_SRGB8 : DecodeMode.DECODE_MODE_LDR8;

            IReadOnlyList<StripeRows> stripeRows = prep.StripeRows;
            var sinks = new Bc7Sink[stripeRows.Count];
            for (int i = 0; i < stripeRows.Count; i++)
            {
                StripeRows r = stripeRows[i];
                ulong y0 = (ulong)r.FirstRow * (ulong)bh;
                ulong y1 = (ulong)r.EndRow * (ulong)bh;
                ulong capU64 = (y1 - y0) * (ulong)pw * 4ul;
                int cap = capU64 > (ulong)int.MaxValue ? int.MaxValue : (int)capU64;
                sinks[i] = new Bc7Sink(new RgbaSink(cap, (uint)y0, pw, ph, bw, bh, mode), direct4x4);
            }

            if (!TryRunSinks(in img, prep, in decodeParams, sinks, s => s.Rgba.Err, pack: false, out error))
                return false;

            ColorRgba?[] solid = Array.Empty<ColorRgba?>();
            if (direct4x4)
            {
                ulong expectedSolid = (ulong)img.BlocksX * (ulong)img.BlocksY;
                long totalSolid = 0;
                for (int i = 0; i < sinks.Length; i++)
                    totalSolid += sinks[i].Solid!.Count;
                if ((ulong)totalSolid != expectedSolid)
                {
                    error = DecodeError.Internal("bc7: solid block list does not cover the level");
                    return false;
                }
                try
                {
                    solid = new ColorRgba?[(int)expectedSolid];
                }
                catch (OutOfMemoryException)
                {
                    error = DecodeError.OutOfMemory();
                    return false;
                }
                int pos = 0;
                for (int i = 0; i < sinks.Length; i++)
                {
                    List<ColorRgba?> list = sinks[i].Solid!;
                    list.CopyTo(solid, pos);
                    pos += list.Count;
                }
            }

            var bands = new GrowByteBuffer[sinks.Length];
            for (int i = 0; i < sinks.Length; i++)
                bands[i] = sinks[i].Rgba.Out;
            if (!TryConcatBands(bands, (ulong)pw * (ulong)ph * 4ul, out byte[] padded, out error))
                return false;

            if (deblock)
            {
                if (!TryDeblockPadded(in img, in info, padded, in decodeParams, out byte[] deblockedPadded, out error))
                    return false;
                padded = deblockedPadded;
            }

            uint nbx = LevelHeader.DivCeil(img.Width, 4u);
            uint nby = LevelHeader.DivCeil(img.Height, 4u);
            Bc7Fetch fetch = deblock
                ? Bc7Fetch.Clamped(ph)
                : (direct4x4 ? Bc7Fetch.Direct : Bc7Fetch.Clamped(img.Height));

            uint flags = Bc7Flags.RtEncodeBc7fFlags(decodeParams.Bc7HighQuality, decodeParams.Bc7ExactOpaqueAlpha);
            bool hasAlpha = info.Header.HasAlpha;
            if (!TryAllocBytes((ulong)nbx * (ulong)nby * 16ul, out byte[] outBlocks, out error))
                return false;

            uint effThreads = decodeParams.EffectiveThreads();
            if (effThreads > Deblock.MAX_DEBLOCK_THREADS)
                effThreads = Deblock.MAX_DEBLOCK_THREADS;
            uint maxRows = nby > 1u ? nby : 1u;
            if (effThreads > maxRows)
                effThreads = maxRows;
            if (effThreads < 1u)
                effThreads = 1u;

            DecodeError encErr = effThreads <= 1u
                ? EncodeBc7Rows(outBlocks, padded, pw, nbx, 0u, nby, in fetch, solid, hasAlpha, flags)
                : EncodeBc7Bands(outBlocks, padded, pw, nbx, nby, effThreads, fetch, solid, hasAlpha, flags, decodeParams.ParallelFor);
            if (!encErr.IsOk)
            {
                error = encErr;
                return false;
            }

            image = new Bc7Image(img.Width, img.Height, nbx, nby, outBlocks, deblock, flags, info);
            error = DecodeError.Ok;
            return true;
        }

        /// <summary>
        /// Decodes image <c>(level, layer, face)</c> and transcodes to BC7 using default parameters
        /// (<see cref="DecodeParams.CreateDefault"/>: Unity-WebGL-safe serial <c>Threads = 1</c>, file-default deblocking).
        /// </summary>
        public bool TryDecodeBc7(
            uint level,
            uint layer,
            uint face,
            out Bc7Image? image,
            out DecodeError error)
        {
            DecodeParams p = DecodeParams.CreateDefault();
            return TryDecodeBc7(level, layer, face, in p, out image, out error);
        }

        /// <summary>Throwing overload of <see cref="TryDecodeBc7(uint, uint, uint, in DecodeParams, out Bc7Image?, out DecodeError)"/>.</summary>
        public Bc7Image DecodeBc7(uint level, uint layer, uint face, in DecodeParams decodeParams)
        {
            if (!TryDecodeBc7(level, layer, face, in decodeParams, out Bc7Image? image, out DecodeError error) || image is null)
                throw new DecodeException(error);
            return image;
        }

        /// <summary>Throwing overload of <see cref="TryDecodeBc7(uint, uint, uint, out Bc7Image?, out DecodeError)"/> with default parameters.</summary>
        public Bc7Image DecodeBc7(uint level, uint layer, uint face)
        {
            DecodeParams p = DecodeParams.CreateDefault();
            return DecodeBc7(level, layer, face, in p);
        }
    }
}
