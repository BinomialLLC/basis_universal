// Pixels.cs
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

// Rust: rust/rt-pack-cli/src/pixels.rs

using System;
using StbImageSharp;

namespace BasisUniversal.RtPackCli
{
    /// <summary>
    /// An 8-bit raster: <c>Width * Height * NumComps</c> bytes, tight rows, top row first.
    /// Rust: <c>pixels::Raster</c>
    /// </summary>
    internal sealed class Raster
    {
        // Maximum single managed byte[] length on .NET (Array.MaxLength = 0x7FFFFFC7).
        private const int MaxManagedArrayLength = 0x7FFFFFC7;

        /// <summary>Width in pixels.</summary>
        public uint Width { get; }

        /// <summary>Height in pixels.</summary>
        public uint Height { get; }

        /// <summary>1 (gray), 2 (gray, alpha), 3 (RGB), or 4 (RGBA).</summary>
        public uint NumComps { get; private set; }

        /// <summary>The pixel bytes (tightly packed rows, top row first).</summary>
        public byte[] Data { get; private set; }

        public Raster(uint width, uint height, uint numComps, byte[] data)
        {
            Width = width;
            Height = height;
            NumComps = numComps;
            Data = data;
        }

        /// <summary>Bytes per row; returns <c>false</c> if it does not fit <see cref="int"/>.</summary>
        public bool TryGetRowBytes(out int rowBytes)
        {
            ulong rb = (ulong)Width * (ulong)NumComps;
            if (rb > (ulong)int.MaxValue)
            {
                rowBytes = 0;
                return false;
            }
            rowBytes = (int)rb;
            return true;
        }

        /// <summary>Whether any pixel's alpha is below 255 (<c>basisu</c>'s <c>image::has_alpha()</c>; gray and RGB have none).</summary>
        public bool HasAlpha()
        {
            byte[] data = Data;
            if (NumComps == 2u)
            {
                for (int i = 1; i < data.Length; i += 2)
                {
                    if (data[i] != 255)
                        return true;
                }
                return false;
            }
            if (NumComps == 4u)
            {
                for (int i = 3; i < data.Length; i += 4)
                {
                    if (data[i] != 255)
                        return true;
                }
                return false;
            }
            return false;
        }

        /// <summary>Flips the image vertically in place (<c>-y_flip</c>): rows are swapped pairwise without copying the whole image.</summary>
        public void FlipY()
        {
            if (!TryGetRowBytes(out int row) || row <= 0)
                return;

            byte[] data = Data;
            int rows = data.Length / row;
            if (rows < 2)
                return;

            byte[] tmp = new byte[row];
            int half = rows / 2;
            for (int i = 0; i < half; i++)
            {
                int j = rows - 1 - i;
                int topOfs = i * row;
                int botOfs = j * row;
                Buffer.BlockCopy(data, topOfs, tmp, 0, row);
                Buffer.BlockCopy(data, botOfs, data, topOfs, row);
                Buffer.BlockCopy(tmp, 0, data, botOfs, row);
            }
        }

        /// <summary>
        /// Turns the raster into RGBA with <paramref name="swizzle"/> applied and alpha forced to 255
        /// (<c>-no_alpha</c> in effect: <c>basisu_pack</c> swizzles first, then sets alpha).
        /// Matches Rust <c>Raster::make_rgba_swizzled_opaque</c>.
        /// </summary>
        public bool TryMakeRgbaSwizzledOpaque(byte[] swizzle, out string? error)
        {
            error = null;
            int n = NumComps < 1u ? 1 : (NumComps > 4u ? 4 : (int)NumComps);
            byte[] srcData = Data;
            int pixels = srcData.Length / n;
            ulong totalU64 = (ulong)(uint)pixels * 4ul;
            if (totalU64 > (ulong)MaxManagedArrayLength)
            {
                error = "the image is too large for this platform";
                return false;
            }

            int total = (int)totalU64;
            byte s0 = swizzle[0];
            byte s1 = swizzle[1];
            byte s2 = swizzle[2];

            if (n == 4)
            {
                for (int p = 0; p < pixels; p++)
                {
                    int ofs = p * 4;
                    byte r = srcData[ofs];
                    byte g = srcData[ofs + 1];
                    byte b = srcData[ofs + 2];
                    byte a = srcData[ofs + 3];
                    srcData[ofs] = SelectChannel(r, g, b, a, s0);
                    srcData[ofs + 1] = SelectChannel(r, g, b, a, s1);
                    srcData[ofs + 2] = SelectChannel(r, g, b, a, s2);
                    srcData[ofs + 3] = 255;
                }
                NumComps = 4u;
                return true;
            }

            byte[] dst;
            try
            {
                dst = new byte[total];
            }
            catch (OutOfMemoryException ex)
            {
                error = ex.Message;
                return false;
            }

            for (int p = 0; p < pixels; p++)
            {
                int srcOfs = p * n;
                byte r, g, b, a;
                if (n == 1)
                {
                    byte gray = srcData[srcOfs];
                    r = gray;
                    g = gray;
                    b = gray;
                    a = 255;
                }
                else if (n == 2)
                {
                    byte gray = srcData[srcOfs];
                    r = gray;
                    g = gray;
                    b = gray;
                    a = srcData[srcOfs + 1];
                }
                else
                {
                    r = srcData[srcOfs];
                    g = srcData[srcOfs + 1];
                    b = srcData[srcOfs + 2];
                    a = 255;
                }

                int dstOfs = p * 4;
                dst[dstOfs] = SelectChannel(r, g, b, a, s0);
                dst[dstOfs + 1] = SelectChannel(r, g, b, a, s1);
                dst[dstOfs + 2] = SelectChannel(r, g, b, a, s2);
                dst[dstOfs + 3] = 255;
            }

            Data = dst;
            NumComps = 4u;
            return true;
        }

        private static byte SelectChannel(byte r, byte g, byte b, byte a, byte idx)
        {
            return idx switch
            {
                0 => r,
                1 => g,
                2 => b,
                3 => a,
                _ => 0,
            };
        }

        /// <summary>Converts a decoded <see cref="ImageResult"/> to a <see cref="Raster"/>.</summary>
        public static Raster ToRaster(ImageResult img)
        {
            uint numComps = img.Comp switch
            {
                ColorComponents.Grey => 1u,
                ColorComponents.GreyAlpha => 2u,
                ColorComponents.RedGreenBlue => 3u,
                _ => 4u,
            };
            return new Raster((uint)img.Width, (uint)img.Height, numComps, img.Data);
        }
    }
}
