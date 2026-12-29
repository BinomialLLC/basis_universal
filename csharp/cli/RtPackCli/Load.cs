// Load.cs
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

// Rust: rust/rt-pack-cli/src/load.rs

using System;
using System.IO;
using System.Runtime.InteropServices;
using StbImageSharp;

namespace BasisUniversal.RtPackCli
{
    /// <summary>
    /// The input image formats supported via stock <c>StbImageSharp</c>, chosen by file name extension.
    /// Rust: <c>load::InputFormat</c>
    /// </summary>
    internal enum InputFormat
    {
        /// <summary><c>.png</c>.</summary>
        Png,
        /// <summary><c>.jpg</c>, <c>.jpeg</c>, <c>.jfif</c>.</summary>
        Jpeg,
        /// <summary><c>.tga</c>.</summary>
        Tga,
        /// <summary><c>.bmp</c>.</summary>
        Bmp,
    }

    /// <summary>
    /// Image loading via stock <c>StbImageSharp</c> (zero custom file format parsing).
    /// Enforces <see cref="MAX_DIMENSION"/> and <see cref="MAX_ALLOC"/> before allocating decoded pixels.
    /// Rust: <c>load</c>
    /// </summary>
    internal static class ImageLoader
    {
        /// <summary><c>basisu</c>'s largest supported texture side (<c>BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION</c>).</summary>
        public const uint MAX_DIMENSION = 16384u;

        /// <summary>Decoder allocation and input file size limit (3 GiB).</summary>
        public const ulong MAX_ALLOC = 3ul << 30;

        // Maximum single managed byte[] length on .NET (Array.MaxLength = 0x7FFFFFC7).
        private const ulong MaxManagedArrayLength = 0x7FFFFFC7ul;

        /// <summary>
        /// <c>basisu</c>'s <c>string_get_extension()</c> on a file name: the text after the last <c>'.'</c>
        /// (empty if the last <c>'.'</c> is in a directory name or there is none).
        /// Both separators count on Windows, only <c>'/'</c> elsewhere.
        /// </summary>
        public static string BasisuExtension(string name)
        {
            if (string.IsNullOrEmpty(name))
                return string.Empty;

            int sep = RuntimeInformation.IsOSPlatform(OSPlatform.Windows)
                ? name.LastIndexOfAny(new[] { '\\', '/' })
                : name.LastIndexOf('/');
            int dot = name.LastIndexOf('.');
            if (dot < 0 || (sep >= 0 && dot <= sep))
                return string.Empty;

            return dot + 1 < name.Length ? name.Substring(dot + 1) : string.Empty;
        }

        /// <summary>
        /// Maps an input file name to an <see cref="InputFormat"/> by its extension.
        /// Returns <c>null</c> if the extension is not an image type rt-pack reads.
        /// </summary>
        public static InputFormat? FormatFor(string name)
        {
            string ext = BasisuExtension(name);
            if (OptionsParser.EqualsIgnoreAsciiCase(ext, "png"))
                return InputFormat.Png;
            if (OptionsParser.EqualsIgnoreAsciiCase(ext, "jpg")
                || OptionsParser.EqualsIgnoreAsciiCase(ext, "jpeg")
                || OptionsParser.EqualsIgnoreAsciiCase(ext, "jfif"))
                return InputFormat.Jpeg;
            if (OptionsParser.EqualsIgnoreAsciiCase(ext, "tga"))
                return InputFormat.Tga;
            if (OptionsParser.EqualsIgnoreAsciiCase(ext, "bmp"))
                return InputFormat.Bmp;
            return null;
        }

        private static readonly byte[] s_pngSignature = { 0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A };
        private static readonly byte[] s_gif87a = { (byte)'G', (byte)'I', (byte)'F', (byte)'8', (byte)'7', (byte)'a' };
        private static readonly byte[] s_gif89a = { (byte)'G', (byte)'I', (byte)'F', (byte)'8', (byte)'9', (byte)'a' };
        private static readonly byte[] s_psdMagic = { (byte)'8', (byte)'B', (byte)'P', (byte)'S' };
        private static readonly byte[] s_hdrRadiance = { (byte)'#', (byte)'?', (byte)'R', (byte)'A', (byte)'D', (byte)'I', (byte)'A', (byte)'N', (byte)'C', (byte)'E' };
        private static readonly byte[] s_hdrRgbe = { (byte)'#', (byte)'?', (byte)'R', (byte)'G', (byte)'B', (byte)'E' };
        private static readonly byte[] s_picMagic = { 0x53, 0x80, 0xF6, 0x34 };
        private static readonly byte[] s_riffMagic = { (byte)'R', (byte)'I', (byte)'F', (byte)'F' };
        private static readonly byte[] s_webpMagic = { (byte)'W', (byte)'E', (byte)'B', (byte)'P' };
        private static readonly byte[] s_qoiMagic = { (byte)'q', (byte)'o', (byte)'i', (byte)'f' };

        private static bool StartsWith(ReadOnlySpan<byte> data, ReadOnlySpan<byte> prefix) =>
            data.Length >= prefix.Length && data.Slice(0, prefix.Length).SequenceEqual(prefix);

        private static bool HasPngSignature(ReadOnlySpan<byte> bytes) => StartsWith(bytes, s_pngSignature);

        private static bool HasJpegSignature(ReadOnlySpan<byte> bytes) =>
            bytes.Length >= 3 && bytes[0] == 0xFF && bytes[1] == 0xD8 && bytes[2] == 0xFF;

        private static bool HasBmpSignature(ReadOnlySpan<byte> bytes) =>
            bytes.Length >= 2 && bytes[0] == (byte)'B' && bytes[1] == (byte)'M';

        private static bool HasOtherContainerSignature(ReadOnlySpan<byte> bytes)
        {
            if (HasPngSignature(bytes) || HasJpegSignature(bytes) || HasBmpSignature(bytes))
                return true;
            if (StartsWith(bytes, s_gif87a) || StartsWith(bytes, s_gif89a))
                return true;
            if (StartsWith(bytes, s_psdMagic) || StartsWith(bytes, s_picMagic) || StartsWith(bytes, s_qoiMagic))
                return true;
            if (StartsWith(bytes, s_hdrRadiance) || StartsWith(bytes, s_hdrRgbe))
                return true;
            if (bytes.Length >= 2 && bytes[0] == (byte)'P' && bytes[1] >= (byte)'1' && bytes[1] <= (byte)'6')
                return true;
            if (bytes.Length >= 12 && StartsWith(bytes, s_riffMagic) && bytes.Slice(8, 4).SequenceEqual(s_webpMagic))
                return true;
            return false;
        }

        /// <summary>
        /// Enforces strict format-by-extension dispatch without content sniffing:
        /// verifies the container magic matches <paramref name="format"/> before invoking <c>StbImageSharp</c>,
        /// so misnamed files (e.g. a PNG renamed to <c>.jpg</c>) or corrupt non-TGA files never sniff or
        /// fall through into <c>StbImageSharp</c>'s headerless TGA decoder.
        /// </summary>
        private static bool MatchesExpectedFormat(ReadOnlySpan<byte> bytes, InputFormat format, out string? error)
        {
            error = null;
            switch (format)
            {
                case InputFormat.Png:
                    if (!HasPngSignature(bytes))
                    {
                        error = "file data is not a PNG image";
                        return false;
                    }
                    return true;
                case InputFormat.Jpeg:
                    if (!HasJpegSignature(bytes))
                    {
                        error = "file data is not a JPEG image";
                        return false;
                    }
                    return true;
                case InputFormat.Bmp:
                    if (!HasBmpSignature(bytes))
                    {
                        error = "file data is not a BMP image";
                        return false;
                    }
                    return true;
                case InputFormat.Tga:
                    if (bytes.Length < 18 || HasOtherContainerSignature(bytes))
                    {
                        error = "file data is not a TGA image";
                        return false;
                    }
                    return true;
                default:
                    error = "unsupported image format";
                    return false;
            }
        }

        /// <summary>
        /// Decodes image bytes with stock <c>StbImageSharp</c>, enforcing strict extension-based format matching,
        /// <see cref="MAX_DIMENSION"/>, and <see cref="MAX_ALLOC"/> before allocating the decoded pixel buffer.
        /// </summary>
        public static bool TryDecode(byte[] bytes, InputFormat format, out Raster? raster, out string? error)
        {
            raster = null;
            error = null;

            if (bytes is null || !MatchesExpectedFormat(bytes, format, out error))
                return false;

            try
            {
                using var ms = new MemoryStream(bytes, writable: false);
                ImageInfo? infoOpt = ImageInfo.FromStream(ms);
                if (!infoOpt.HasValue)
                {
                    error = "unsupported or invalid image data";
                    return false;
                }

                ImageInfo info = infoOpt.Value;
                if (info.Width <= 0 || info.Height <= 0)
                {
                    error = FormattableString.Invariant($"invalid image dimensions {info.Width}x{info.Height}");
                    return false;
                }

                uint w = (uint)info.Width;
                uint h = (uint)info.Height;
                if (w > MAX_DIMENSION || h > MAX_DIMENSION)
                {
                    error = FormattableString.Invariant(
                        $"image dimensions {w}x{h} exceed limit {MAX_DIMENSION}x{MAX_DIMENSION}");
                    return false;
                }

                int infoComps = (int)info.ColorComponents;
                ulong compCount = (infoComps >= 1 && infoComps <= 4) ? (ulong)infoComps : 4ul;
                ulong bytesPerChannel = info.BitsPerChannel > 16 ? 4ul : (info.BitsPerChannel > 8 ? 2ul : 1ul);
                ulong decodedBytes = (ulong)w * (ulong)h * compCount;
                ulong peakBytes = decodedBytes * bytesPerChannel;
                if (peakBytes > MAX_ALLOC || decodedBytes > MaxManagedArrayLength)
                {
                    error = FormattableString.Invariant(
                        $"image allocation ({peakBytes} bytes) exceeds limit");
                    return false;
                }

                ms.Position = 0;
                ImageResult result = ImageResult.FromStream(ms, ColorComponents.Default);
                if (result is null || result.Data is null)
                {
                    error = "image decoder returned no pixel data";
                    return false;
                }

                if (result.Width <= 0 || result.Height <= 0)
                {
                    error = FormattableString.Invariant($"invalid decoded dimensions {result.Width}x{result.Height}");
                    return false;
                }

                uint rw = (uint)result.Width;
                uint rh = (uint)result.Height;
                if (rw > MAX_DIMENSION || rh > MAX_DIMENSION)
                {
                    error = FormattableString.Invariant(
                        $"image dimensions {rw}x{rh} exceed limit {MAX_DIMENSION}x{MAX_DIMENSION}");
                    return false;
                }

                int comp = (int)result.Comp;
                if (comp < 1 || comp > 4)
                {
                    error = FormattableString.Invariant($"unsupported decoded component count {comp}");
                    return false;
                }

                ulong expectedBytes = (ulong)rw * (ulong)rh * (ulong)comp;
                if ((ulong)result.Data.Length != expectedBytes)
                {
                    error = FormattableString.Invariant(
                        $"decoded pixel buffer length {result.Data.Length} does not match {rw}x{rh}x{comp}");
                    return false;
                }

                raster = Raster.ToRaster(result);
                return true;
            }
            catch (OutOfMemoryException)
            {
                error = "out of memory while decoding image";
                return false;
            }
#pragma warning disable CA1031 // Catch stock decoder exceptions cleanly so no partial output is written (mirrors Rust catch_unwind).
            catch (Exception ex)
            {
                error = string.IsNullOrEmpty(ex.Message) ? "the image decoder failed" : ex.Message;
                return false;
            }
#pragma warning restore CA1031
        }
    }
}
