// Ktx2Tests.cs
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

// Unit tests ported 1-to-1 from rust/xuastc-dec/src/ktx2/tests.rs

using System;
using System.Buffers.Binary;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Runtime.CompilerServices;
using System.Text;
using BasisUniversal.XuastcDec;
using BasisUniversal.XuastcDec.Ktx2;
using Xunit;

namespace BasisUniversal.Tests
{
    public class Ktx2Tests
    {
        private sealed class Spec
        {
            public uint Width = 64u;
            public uint Height = 32u;
            public uint Layers = 0u;
            public uint Faces = 1u;
            public uint Levels = 1u;
            public (byte W, byte H) Block = (6, 6);
            public uint Scheme = Ktx2.SsXuastcLdr;
            public byte Transfer = Ktx2.TransferSrgb;
            public byte Chan = Ktx2.ChannelRgb;
            public List<(byte[] Key, byte[] Val)> Kvs = new List<(byte[], byte[])>
            {
                (Encoding.ASCII.GetBytes("KTXwriter"), Encoding.ASCII.GetBytes("test\0")),
            };
            public byte[] KvdTail = Array.Empty<byte>();
            public bool KvdNoFinalPad;
        }

        private const int OfsVk = 12;
        private const int OfsType = 16;
        private const int OfsW = 20;
        private const int OfsH = 24;
        private const int OfsD = 28;
        private const int OfsLayers = 32;
        private const int OfsFaces = 36;
        private const int OfsLevels = 40;
        private const int OfsScheme = 44;
        private const int OfsDfdOfs = 48;
        private const int OfsDfdLen = 52;
        private const int OfsKvdOfs = 56;
        private const int OfsKvdLen = 60;
        private const int OfsSgdOfs = 64;
        private const int OfsSgdLen = 72;

        private static void Put32(byte[] b, int o, uint v) =>
            BinaryPrimitives.WriteUInt32LittleEndian(b.AsSpan(o, 4), v);

        private static void Put64(byte[] b, int o, ulong v) =>
            BinaryPrimitives.WriteUInt64LittleEndian(b.AsSpan(o, 8), v);

        private static uint Get32(byte[] b, int o) =>
            BinaryPrimitives.ReadUInt32LittleEndian(b.AsSpan(o, 4));

        private static ulong Get64(byte[] b, int o) =>
            BinaryPrimitives.ReadUInt64LittleEndian(b.AsSpan(o, 8));

        private static void Append32(List<byte> buf, uint v)
        {
            buf.Add(unchecked((byte)(v & 0xFFu)));
            buf.Add(unchecked((byte)((v >> 8) & 0xFFu)));
            buf.Add(unchecked((byte)((v >> 16) & 0xFFu)));
            buf.Add(unchecked((byte)((v >> 24) & 0xFFu)));
        }

        private static uint ImageLen(uint i) => 3u + (i % 5u);

        private static (byte[] Key, byte[] Val) Kv(string k, byte[] v) =>
            (Encoding.UTF8.GetBytes(k), (byte[])v.Clone());

        private static (byte[] Key, byte[] Val) Kv(string k, string asciiVal) =>
            (Encoding.UTF8.GetBytes(k), Encoding.UTF8.GetBytes(asciiVal));

        private static byte[] Build(Spec s)
        {
            int n = (int)s.Levels;
            uint ipl = Math.Max(s.Layers, 1u) * s.Faces;
            uint images = ipl * s.Levels;
            int descSize = s.Scheme == Ktx2.SsBasisLz ? 8 : 12;

            var f = new List<byte>(80 + 24 * n + 256);
            for (int i = 0; i < 80 + 24 * n; i++)
            {
                f.Add(0);
            }
            for (int i = 0; i < 12; i++)
            {
                f[i] = Ktx2.Identifier[i];
            }

            // DFD
            int dfdOfs = f.Count;
            uint[] words =
            {
                44u,
                0u,
                2u | (40u << 16),
                (uint)Ktx2.DfdModelXuastcLdr | (1u << 8) | ((uint)s.Transfer << 16),
                (uint)(s.Block.W - 1) | ((uint)(s.Block.H - 1) << 8),
                16u,
                0u,
                0x007F_0000u | ((uint)s.Chan << 24),
                0u,
                0u,
                0xFFFF_FFFFu,
            };
            for (int i = 0; i < words.Length; i++)
            {
                Append32(f, words[i]);
            }

            // KVD
            int kvdOfs = f.Count;
            for (int i = 0; i < s.Kvs.Count; i++)
            {
                (byte[] k, byte[] v) = s.Kvs[i];
                uint l = (uint)(k.Length + 1 + v.Length);
                Append32(f, l);
                f.AddRange(k);
                f.Add(0);
                f.AddRange(v);
                if (s.KvdNoFinalPad && i + 1 == s.Kvs.Count)
                {
                    break;
                }
                while ((f.Count % 4) != 0)
                {
                    f.Add(0);
                }
            }
            f.AddRange(s.KvdTail);
            int kvdLen = f.Count - kvdOfs;

            // SGD, 8-aligned
            while ((f.Count % 8) != 0)
            {
                f.Add(0);
            }
            int sgdOfs = f.Count;
            int sgdLen = (int)images * descSize;
            for (int i = 0; i < sgdLen; i++)
            {
                f.Add(0);
            }

            // Levels, smallest first, images tightly packed.
            var levelOffsets = new ulong[n];
            var levelLengths = new ulong[n];
            var imgRelOffsets = new uint[images];
            var imgLengths = new uint[images];
            var imgSyntaxes = new byte[images];

            for (int lvIdx = n - 1; lvIdx >= 0; lvIdx--)
            {
                uint level = (uint)lvIdx;
                int levelOfs = f.Count;
                for (uint j = 0u; j < ipl; j++)
                {
                    uint i = level * ipl + j;
                    uint rel = (uint)(f.Count - levelOfs);
                    uint len = ImageLen(i);
                    byte syntax = (byte)(i % 6u);
                    f.Add(syntax);
                    byte fill = unchecked((byte)(i & 0xFFu));
                    for (uint b = 1u; b < len; b++)
                    {
                        f.Add(fill);
                    }
                    imgRelOffsets[i] = rel;
                    imgLengths[i] = len;
                    imgSyntaxes[i] = syntax;
                }
                levelOffsets[lvIdx] = (ulong)levelOfs;
                levelLengths[lvIdx] = (ulong)(f.Count - levelOfs);
            }

            byte[] arr = f.ToArray();
            Put32(arr, OfsVk, 0u);
            Put32(arr, OfsType, 1u);
            Put32(arr, OfsW, s.Width);
            Put32(arr, OfsH, s.Height);
            Put32(arr, OfsD, 0u);
            Put32(arr, OfsLayers, s.Layers);
            Put32(arr, OfsFaces, s.Faces);
            Put32(arr, OfsLevels, s.Levels);
            Put32(arr, OfsScheme, s.Scheme);
            Put32(arr, OfsDfdOfs, (uint)dfdOfs);
            Put32(arr, OfsDfdLen, 44u);
            if (kvdLen > 0)
            {
                Put32(arr, OfsKvdOfs, (uint)kvdOfs);
                Put32(arr, OfsKvdLen, (uint)kvdLen);
            }
            Put64(arr, OfsSgdOfs, (ulong)sgdOfs);
            Put64(arr, OfsSgdLen, (ulong)sgdLen);

            for (int lvIdx = 0; lvIdx < n; lvIdx++)
            {
                int li = 80 + 24 * lvIdx;
                Put64(arr, li, levelOffsets[lvIdx]);
                Put64(arr, li + 8, levelLengths[lvIdx]);
                Put64(arr, li + 16, 0ul);
            }
            for (uint i = 0u; i < images; i++)
            {
                int d = sgdOfs + (int)i * descSize;
                Put32(arr, d, imgRelOffsets[i]);
                Put32(arr, d + 4, imgLengths[i]);
                if (descSize == 12)
                {
                    Put32(arr, d + 8, 0x100u | imgSyntaxes[i]);
                }
            }
            return arr;
        }

        private static Ktx2Error ParseErr(byte[] f)
        {
            bool ok = Ktx2.TryParse(f, out Ktx2? _, out Ktx2Error err);
            Assert.False(ok, "expected a rejection");
            return err;
        }

        private static Ktx2Error ParseErr(ReadOnlyMemory<byte> f)
        {
            bool ok = Ktx2.TryParse(f, out Ktx2? _, out Ktx2Error err);
            Assert.False(ok, "expected a rejection");
            return err;
        }

        private static string FindRepoRoot([CallerFilePath] string sourceFile = "")
        {
            foreach (string? start in new[] { Path.GetDirectoryName(sourceFile), AppContext.BaseDirectory, Directory.GetCurrentDirectory() })
            {
                string? dir = start;
                while (!string.IsNullOrEmpty(dir))
                {
                    if (File.Exists(Path.Combine(dir, "transcoder", "basisu_transcoder.cpp"))
                        && Directory.Exists(Path.Combine(dir, "test_files")))
                    {
                        return dir;
                    }
                    dir = Directory.GetParent(dir)?.FullName;
                }
            }
            throw new InvalidOperationException("Could not locate basis_universal repository root");
        }

        [Fact]
        public void MinimalFileParsesWithAllFields()
        {
            byte[] f = Build(new Spec());
            Ktx2 k = Ktx2.Parse(f);
            Assert.Empty(k.Warnings);
            Assert.Equal((64u, 32u, 1u, 0u, 1u), (k.Width, k.Height, k.Levels, k.Layers, k.Faces));
            Assert.Equal((6u, 6u), (k.BlockWidth, k.BlockHeight));
            Assert.Equal(0u, k.VkFormat);
            Assert.Equal(5u, k.SupercompressionScheme);
            Assert.Equal((byte)169, k.DfdColorModel);
            Assert.Equal((byte)1, k.DfdColorPrimaries);
            Assert.Equal("BT709", Dfd.ColorPrimariesName(k.DfdColorPrimaries));
            Assert.Equal((byte)2, k.DfdTransferFunc);
            Assert.True(k.IsSrgb);
            Assert.Equal((byte)0, k.DfdFlags);
            Assert.Equal(1u, k.DfdTotalSamples);
            Assert.Equal(((byte)0, (byte)0), (k.DfdChannelId0, k.DfdChannelId1));
            Assert.Equal("RGB", Dfd.ChannelIdName(k.DfdChannelId0));
            Assert.False(k.HasAlpha);
            Assert.False(k.IsVideo);
            Assert.Null(k.AnimData);
            Assert.Equal(0u, k.DeblockingFilterIndex);
            Assert.Single(k.KeyValues);
            Assert.Equal("KTXwriter", k.KeyValues[0].KeyStr);
            Assert.True(k.KeyValues[0].Value.Span.SequenceEqual(Encoding.ASCII.GetBytes("test\0")));
            Assert.Equal("test", k.KeyValues[0].ValueStr);
            ReadOnlyMemory<byte>? found = k.FindKey("KTXwriter");
            Assert.True(found.HasValue);
            Assert.True(found!.Value.Span.SequenceEqual(Encoding.ASCII.GetBytes("test\0")));
            Assert.Null(k.FindKey("nope"));
            Assert.Equal(ImageTableKind.Std, k.ImageTableKind);
            Assert.Equal(1u, k.ImageCount);

            Dfd dfd = k.Dfd;
            Assert.Equal(44, dfd.Bytes.Length);
            Assert.Equal((0u, 0u, 2u, 40u), (dfd.VendorId, dfd.DescriptorType, dfd.VersionNumber, dfd.DescriptorBlockSize));
            Assert.Equal(new uint[] { 6, 6, 1, 1 }, dfd.TexelBlockDimensions());
            Assert.Equal(new byte[] { 16, 0, 0, 0, 0, 0, 0, 0 }, dfd.BytesPlanes());
            DfdSample? sOpt = dfd.Sample(0);
            Assert.True(sOpt.HasValue);
            DfdSample s = sOpt!.Value;
            Assert.Equal(((ushort)0, 128u, (byte)0, (byte)0), (s.BitOffset, s.BitLength, s.ChannelId, s.Qualifiers));
            Assert.Equal((0u, 0xFFFF_FFFFu), (s.SampleLower, s.SampleUpper));
            Assert.Single(dfd.Samples());
            Assert.Null(dfd.Sample(1));

            Assert.True(k.TryGetImage(0u, 0u, 0u, out Ktx2Image img, out _));
            Assert.Equal((64u, 32u, 11u, 6u), (img.Width, img.Height, img.BlocksX, img.BlocksY));
            Assert.Equal(3, img.Data.Length);
            Assert.Equal((byte)0, img.Span[0]);
            Assert.Equal(0x100u, img.Profile);

            Assert.True(k.TryGetImageLevelInfo(0u, 0u, 0u, out ImageLevelInfo info, out _));
            Assert.Equal((66u, 36u, 66u), (info.Width, info.Height, info.TotalBlocks));
        }

        [Fact]
        public void IterationOrderAndOffsetsMipCubeArray()
        {
            byte[] f = Build(new Spec { Width = 40u, Height = 40u, Layers = 2u, Faces = 6u, Levels = 4u });
            Ktx2 k = Ktx2.Parse(f);
            Assert.Empty(k.Warnings);
            Assert.Equal(12u, k.ImagesPerLevel);
            Assert.Equal(48u, k.ImageCount);

            List<Ktx2Image> imgs = k.GetImages().ToList();
            Assert.Equal(48, imgs.Count);
            for (uint i = 0u; i < 48u; i++)
            {
                Ktx2Image img = imgs[(int)i];
                Assert.Equal(i, img.Index);
                Assert.Equal((i / 12u, (i % 12u) / 6u, i % 6u), (img.Level, img.Layer, img.Face));
                Assert.Equal(ImageLen(i), (uint)img.Data.Length);
                Assert.Equal((byte)(i % 6u), img.Span[0]);
                Assert.Equal(Math.Max(40u >> (int)img.Level, 1u), img.Width);
                Assert.True(k.TryGetImageIndex(img.Level, img.Layer, img.Face, out uint idx, out _));
                Assert.Equal(i, idx);
                LevelIndex lv = k.LevelIndices[(int)img.Level];
                Assert.True(img.FileOffset >= lv.ByteOffset && img.FileOffset < lv.ByteOffset + lv.ByteLength);
            }
            Assert.Equal(48, k.GetImageDescs().Count());
            Assert.False(k.TryGetImage(4u, 0u, 0u, out _, out Ktx2Error e1));
            Assert.Equal(Ktx2ErrorKind.IndexOutOfRange, e1.Kind);
            Assert.False(k.TryGetImage(0u, 2u, 0u, out _, out Ktx2Error e2));
            Assert.Equal(Ktx2ErrorKind.IndexOutOfRange, e2.Kind);
            Assert.False(k.TryGetImage(0u, 0u, 6u, out _, out Ktx2Error e3));
            Assert.Equal(Ktx2ErrorKind.IndexOutOfRange, e3.Kind);
            Assert.True(k.TryGetImageLevelInfo(3u, 1u, 5u, out _, out _));
        }

        [Fact]
        public void LevelsClampTo1x1()
        {
            byte[] f = Build(new Spec { Width = 5u, Height = 3u, Levels = 3u, Block = (4, 4) });
            Ktx2 k = Ktx2.Parse(f);
            Assert.True(k.TryGetImageLevelInfo(2u, 0u, 0u, out ImageLevelInfo i, out _));
            Assert.Equal((1u, 1u, 1u, 1u), (i.OrigWidth, i.OrigHeight, i.NumBlocksX, i.NumBlocksY));
        }

        [Fact]
        public void HeaderChecksMirrorCpp()
        {
            byte[] baseBytes = Build(new Spec());
            Ktx2Error With(int o, uint v)
            {
                byte[] copy = (byte[])baseBytes.Clone();
                Put32(copy, o, v);
                return ParseErr(copy);
            }

            Ktx2Error smallErr = ParseErr(new ReadOnlyMemory<byte>(baseBytes, 0, 80));
            Assert.Equal(Ktx2Error.FileTooSmall(80ul), smallErr);

            byte[] badId = (byte[])baseBytes.Clone();
            badId[5] ^= 1;
            Assert.Equal(Ktx2Error.BadIdentifier(), ParseErr(badId));

            Assert.Equal(Ktx2Error.UnsupportedVkFormat(157u), With(OfsVk, 157u));
            Assert.Equal(Ktx2Error.BadTypeSize(4u), With(OfsType, 4u));
            Assert.Equal(Ktx2ErrorKind.Not2d, With(OfsW, 0u).Kind);
            Assert.Equal(Ktx2ErrorKind.Not2d, With(OfsD, 1u).Kind);
            Assert.Equal(Ktx2ErrorKind.TextureTooLarge, With(OfsH, 16385u).Kind);
            Assert.Equal(Ktx2Error.BadFaceCount(2u), With(OfsFaces, 2u));
            Assert.Equal(Ktx2ErrorKind.CubemapNotSquare, With(OfsFaces, 6u).Kind);
            Assert.Equal(Ktx2Error.LevelCountZero(), With(OfsLevels, 0u));
            Assert.Equal(Ktx2Error.LevelCountTooHigh(17u), With(OfsLevels, 17u));
            Assert.Equal(Ktx2Error.TooManyLayers(65536u), With(OfsLayers, 65536u));
            Assert.Equal(Ktx2Error.UnsupportedScheme(3u), With(OfsScheme, 3u));
            Assert.Equal(Ktx2Error.UnsupportedScheme(7u), With(OfsScheme, 7u));
            Assert.Equal(Ktx2Error.NoImageTable(0u), With(OfsScheme, 0u));
            // Scheme 2 needs uncompressedByteLength != 0 first.
            Assert.Equal(Ktx2Error.UncompressedLengthZero(0u), With(OfsScheme, 2u));
            Assert.Equal(Ktx2Error.BadDfdLength(48u), With(OfsDfdLen, 48u));

            Ktx2Error dfdLow = With(OfsDfdOfs, 40u);
            Assert.Equal(Ktx2ErrorKind.RegionOffsetTooLow, dfdLow.Kind);
            Assert.Equal(Ktx2Region.Dfd, dfdLow.Region);

            Ktx2Error dfdOob = With(OfsDfdOfs, uint.MaxValue - 10u);
            Assert.Equal(Ktx2ErrorKind.RegionOutOfBounds, dfdOob.Kind);
            Assert.Equal(Ktx2Region.Dfd, dfdOob.Region);

            // Wrapping subtraction kvdByteOffset - dfdByteOffset under CheckForOverflowUnderflow=true
            Assert.Equal(Ktx2ErrorKind.DfdKvdGap, With(OfsKvdOfs, 0u).Kind);

            byte[] f1 = (byte[])baseBytes.Clone();
            Put64(f1, OfsSgdOfs, 10ul);
            Ktx2Error sgdLow = ParseErr(f1);
            Assert.Equal(Ktx2ErrorKind.RegionOffsetTooLow, sgdLow.Kind);
            Assert.Equal(Ktx2Region.Sgd, sgdLow.Region);

            byte[] f2 = (byte[])baseBytes.Clone();
            Put64(f2, OfsSgdLen, ulong.MaxValue);
            Ktx2Error sgdOob = ParseErr(f2);
            Assert.Equal(Ktx2ErrorKind.RegionOutOfBounds, sgdOob.Kind);
            Assert.Equal(Ktx2Region.Sgd, sgdOob.Region);

            byte[] f3 = (byte[])baseBytes.Clone();
            Put64(f3, OfsSgdLen, 0ul);
            Assert.Equal(Ktx2ErrorKind.SgdOffsetWithoutLength, ParseErr(f3).Kind);
            Put64(f3, OfsSgdOfs, 0ul);
            Ktx2Error sgdZero = ParseErr(f3);
            Assert.Equal(Ktx2ErrorKind.RegionOffsetTooLow, sgdZero.Kind);
            Assert.Equal(Ktx2Region.Sgd, sgdZero.Region);
        }

        [Fact]
        public void LevelIndexChecksMirrorCpp()
        {
            byte[] baseBytes = Build(new Spec { Levels = 2u });
            const int li = 80;

            byte[] f1 = (byte[])baseBytes.Clone();
            Put64(f1, li, 79ul);
            Ktx2Error e1 = ParseErr(f1);
            Assert.Equal(Ktx2ErrorKind.RegionOffsetTooLow, e1.Kind);
            Assert.Equal(Ktx2Region.Level(0u), e1.Region);

            byte[] f2 = (byte[])baseBytes.Clone();
            Put64(f2, li + 8, 0ul);
            Assert.Equal(Ktx2Error.LevelZeroLength(0u), ParseErr(f2));

            byte[] f3 = (byte[])baseBytes.Clone();
            Put64(f3, li + 8, ulong.MaxValue);
            Ktx2Error e3 = ParseErr(f3);
            Assert.Equal(Ktx2ErrorKind.RegionOutOfBounds, e3.Kind);
            Assert.Equal(Ktx2Region.Level(0u), e3.Region);

            byte[] f4 = (byte[])baseBytes.Clone();
            Put64(f4, li + 16, 1ul);
            Assert.Equal(Ktx2Error.UncompressedLengthNotZero(0u, 1ul), ParseErr(f4));

            byte[] f5 = (byte[])baseBytes.Clone();
            Put64(f5, li + 16, 2048ul << 20);
            Assert.Equal(Ktx2Error.UncompressedLengthTooLarge(0u, 2048ul << 20), ParseErr(f5));

            byte[] f6 = Build(new Spec());
            Put32(f6, OfsW, 16384u);
            Put32(f6, OfsLevels, 15u);
            Ktx2Error e6 = ParseErr(f6);
            Assert.Equal(Ktx2ErrorKind.RegionOutOfBounds, e6.Kind);
            Assert.Equal(Ktx2Region.HeaderAndLevelIndex, e6.Region);
        }

        [Fact]
        public void DfdChecksMirrorCpp()
        {
            byte[] baseBytes = Build(new Spec());
            int dfd = (int)Get32(baseBytes, OfsDfdOfs);

            byte[] f1 = (byte[])baseBytes.Clone();
            Put32(f1, dfd, 60u);
            Ktx2Error e1 = ParseErr(f1);
            Assert.Equal(Ktx2ErrorKind.DfdTotalSizeMismatch, e1.Kind);
            Assert.Equal(60u, e1.TotalSize);

            byte[] f2 = (byte[])baseBytes.Clone();
            f2[dfd + 14] = 3;
            Assert.Equal(Ktx2Error.BadTransferFunction(3), ParseErr(f2));

            byte[] f3 = (byte[])baseBytes.Clone();
            f3[dfd + 12] = 163; // ETC1S
            Assert.Equal(Ktx2Error.NotXuastcLdr(163), ParseErr(f3));

            byte[] f4 = (byte[])baseBytes.Clone();
            f4[dfd + 16] = 6; // 7x6
            Assert.Equal(Ktx2Error.BadBlockSize(7u, 6u), ParseErr(f4));

            // Basic descriptor block header fields (KTX 2.0 section 3.10.5) are hard errors matching C++.
            byte[] fVid = (byte[])baseBytes.Clone();
            Put32(fVid, dfd + 4, 1u); // vendorId = 1
            Assert.Equal(Ktx2Error.BadDfdHeader(1u, 0u, 2u, 40u), ParseErr(fVid));

            byte[] fDt = (byte[])baseBytes.Clone();
            Put32(fDt, dfd + 4, 256u << 17); // descriptorType = 256
            Assert.Equal(Ktx2Error.BadDfdHeader(0u, 256u, 2u, 40u), ParseErr(fDt));

            byte[] fVer = (byte[])baseBytes.Clone();
            fVer[dfd + 8] = 3; // versionNumber = 3
            Assert.Equal(Ktx2Error.BadDfdHeader(0u, 0u, 3u, 40u), ParseErr(fVer));

            byte[] fBsz = (byte[])baseBytes.Clone();
            Put32(fBsz, dfd + 8, 2u | (99u << 16)); // descriptorBlockSize = 99 != 40
            Assert.Equal(Ktx2Error.BadDfdHeader(0u, 0u, 2u, 99u), ParseErr(fBsz));

            // Remaining odd DFD values are only warnings (C++ ignores them).
            byte[] f5 = (byte[])baseBytes.Clone();
            f5[dfd + 18] = 1;    // texelBlockDimension2
            f5[dfd + 31] = 0x15; // channel id 5 (RRRG) + linear qualifier
            Ktx2 k = Ktx2.Parse(f5);
            Assert.True(k.HasAlpha);
            Assert.Equal((byte)5, k.DfdChannelId0);
            DfdField[] fields = k.Warnings
                .Where(w => w.Kind == Ktx2WarningKind.DfdUnusualValue)
                .Select(w => w.Field)
                .ToArray();
            Assert.Equal(
                new[]
                {
                    DfdField.TexelBlockDimension2,
                    DfdField.SampleChannelId,
                    DfdField.SampleQualifiers,
                },
                fields);
        }

        [Fact]
        public void AlphaAndLinear()
        {
            byte[] f = Build(new Spec { Chan = Ktx2.ChannelRgba, Transfer = Ktx2.TransferLinear });
            Ktx2 k = Ktx2.Parse(f);
            Assert.True(k.HasAlpha);
            Assert.False(k.IsSrgb);
            Assert.True(k.TryGetImageLevelInfo(0u, 0u, 0u, out ImageLevelInfo info, out _));
            Assert.True(info.AlphaFlag);
            Assert.Empty(k.Warnings);
        }

        [Fact]
        public void TwoSampleDfdIsAcceptedWithWarning()
        {
            byte[] baseBytes = Build(new Spec());
            int dfd = (int)Get32(baseBytes, OfsDfdOfs);
            var buf = new List<byte>(baseBytes.Length + 16);
            buf.AddRange(baseBytes.Take(dfd + 44));
            buf.AddRange(new byte[] { 0x00, 0x00, 0x7F, 0x07, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF });
            buf.AddRange(baseBytes.Skip(dfd + 44));
            byte[] f = buf.ToArray();

            Put32(f, dfd, 60u);
            Put32(f, dfd + 8, 2u | (56u << 16)); // descriptorBlockSize = dfdTotalSize - 4 = 56
            Put32(f, OfsDfdLen, 60u);
            uint kvdOfs = Get32(f, OfsKvdOfs);
            ulong sgdOfs = Get64(f, OfsSgdOfs);
            ulong lvlOfs = Get64(f, 80);
            Put32(f, OfsKvdOfs, kvdOfs + 16u);
            Put64(f, OfsSgdOfs, sgdOfs + 16ul);
            Put64(f, 80, lvlOfs + 16ul);

            Ktx2 k = Ktx2.Parse(f);
            Assert.Equal(2, k.Dfd.SampleCount);
            Assert.Equal((byte)7, k.Dfd.Sample(1)!.Value.ChannelId);
            Assert.Equal(1u, k.DfdTotalSamples);
            Assert.Equal((byte)0, k.DfdChannelId1);
            Assert.Contains(Ktx2Warning.DfdTwoSamples(), k.Warnings);

            // With descriptorBlockSize still 40 on a 60-byte DFD, it is now rejected (BadDfdHeader).
            Put32(f, dfd + 8, 2u | (40u << 16));
            Assert.Equal(Ktx2Error.BadDfdHeader(0u, 0u, 2u, 40u), ParseErr(f));
        }

        [Fact]
        public void KvdChecksMirrorCpp()
        {
            byte[] baseBytes = Build(new Spec());
            int kvd = (int)Get32(baseBytes, OfsKvdOfs);

            byte[] f1 = (byte[])baseBytes.Clone();
            Put32(f1, kvd, 1u);
            Ktx2Error e1 = ParseErr(f1);
            Assert.Equal(Ktx2ErrorKind.KvdEntryTooShort, e1.Kind);
            Assert.Equal(1ul, e1.Length);

            byte[] f2 = (byte[])baseBytes.Clone();
            Put32(f2, kvd, 100u);
            Ktx2Error e2 = ParseErr(f2);
            Assert.Equal(Ktx2ErrorKind.KvdEntryTruncated, e2.Kind);
            Assert.Equal(100ul, e2.Length);

            byte[] f3 = (byte[])baseBytes.Clone();
            f3[kvd + 4 + 9] = (byte)'x';
            Assert.True(Ktx2.TryParse(f3, out _, out _));

            byte[] f4 = (byte[])baseBytes.Clone();
            Put32(f4, kvd, 9u);
            Assert.Equal(Ktx2ErrorKind.KvdKeyNotTerminated, ParseErr(f4).Kind);

            byte[] f5 = (byte[])baseBytes.Clone();
            uint kvdLen = Get32(f5, OfsKvdLen);
            Put32(f5, OfsKvdLen, kvdLen - 1u);
            Assert.Equal(Ktx2ErrorKind.KvdPaddingTruncated, ParseErr(f5).Kind);

            byte[] f6 = (byte[])baseBytes.Clone();
            Put32(f6, OfsKvdLen, 0u);
            Assert.Equal(Ktx2ErrorKind.KvdOffsetWithoutLength, ParseErr(f6).Kind);
            byte[] noKvd = Build(new Spec { Kvs = new List<(byte[], byte[])>() });
            Ktx2 k6 = Ktx2.Parse(noKvd);
            Assert.Empty(k6.KeyValues);

            byte[] f7 = (byte[])baseBytes.Clone();
            Put32(f7, OfsKvdOfs, 8u);
            Assert.Equal(Ktx2ErrorKind.DfdKvdGap, ParseErr(f7).Kind);
        }

        private static byte[] ShiftKvd(byte[] f, uint drop)
        {
            int dfd = (int)Get32(f, OfsDfdOfs);
            int kvd = (int)Get32(f, OfsKvdOfs);
            uint kvdLen = Get32(f, OfsKvdLen);
            int end = kvd + (int)kvdLen;

            var o = new List<byte>(f.Length + 1);
            o.AddRange(f.Take(dfd));
            o.Add(0);
            o.AddRange(f.Skip(dfd).Take(end - (int)drop - dfd));
            o.AddRange(f.Skip(end));
            byte[] arr = o.ToArray();

            Put32(arr, OfsDfdOfs, (uint)(dfd + 1));
            Put32(arr, OfsKvdOfs, (uint)(kvd + 1));
            Put32(arr, OfsKvdLen, kvdLen - drop);
            int levels = (int)Math.Max(Get32(f, 40), 1u);
            for (int i = 0; i < levels; i++)
            {
                uint ofs = Get32(f, 80 + i * 24);
                Put32(arr, 80 + i * 24, ofs + 1u - drop);
            }
            uint sgd = Get32(f, OfsSgdOfs);
            Put32(arr, OfsSgdOfs, sgd + 1u - drop);
            return arr;
        }

        [Fact]
        public void KvdPaddingMustBeZero()
        {
            byte[] baseBytes = Build(new Spec
            {
                Kvs = new List<(byte[], byte[])> { Kv("KTXwriter", "abc"), Kv("kk", "x") },
            });
            Assert.Equal(2, Ktx2.Parse(baseBytes).KeyValues.Count);
            uint kvd = Get32(baseBytes, OfsKvdOfs);

            foreach ((uint i, byte val) in new[] { (0u, (byte)0x01), (1u, (byte)0x80), (2u, (byte)0xFF) })
            {
                byte[] f = (byte[])baseBytes.Clone();
                f[(int)(kvd + 17u + i)] = val;
                Assert.Equal(Ktx2Error.KvdPaddingNotZero(kvd, kvd + 17u + i, val), ParseErr(f));
            }

            byte[] f2 = Build(new Spec
            {
                Kvs = new List<(byte[], byte[])> { Kv("KTXwriter", "abc"), Kv("kk", "xy") },
            });
            Assert.True(Ktx2.TryParse(f2, out _, out _));
            byte[] g = (byte[])f2.Clone();
            uint second = kvd + 20u;
            g[(int)(second + 4u + 5u + 2u)] = 7;
            Assert.Equal(Ktx2Error.KvdPaddingNotZero(second, second + 11u, 7), ParseErr(g));

            string msg = Ktx2Error.KvdPaddingNotZero(132u, 149u, 0xAB).ToString();
            Assert.Equal("key/value entry at 132: padding byte at 149 is 0xAB, not 0x00", msg);
        }

        [Fact]
        public void KvdUnalignedOffset()
        {
            byte[] baseBytes = Build(new Spec
            {
                Kvs = new List<(byte[], byte[])> { Kv("KTXwriter", "abc") },
            });
            Assert.True(Ktx2.TryParse(baseBytes, out _, out _));
            uint dfd = Get32(baseBytes, OfsDfdOfs);
            uint kvd = Get32(baseBytes, OfsKvdOfs);
            Assert.Equal(0u, kvd % 4u);

            byte[] f0 = ShiftKvd(baseBytes, 0u);
            Assert.Equal(Ktx2Error.DfdOffsetMismatch(dfd, dfd + 1u), ParseErr(f0));

            // Directly exercise Kvd.TryParse at an unaligned offset to verify both KvdTrailingBytes and KvdLengthMismatch.
            var st = new ParseState();
            Assert.False(Kvd.TryParse(f0, kvd + 1u, 20u, st, out _, out Ktx2Error e0));
            Assert.Equal(Ktx2Error.KvdTrailingBytes(kvd + 1u + 19u, 1u), e0);

            byte[] f1 = ShiftKvd(baseBytes, 1u);
            Assert.False(Kvd.TryParse(f1, kvd + 1u, 19u, st, out _, out Ktx2Error e1));
            Assert.Equal(Ktx2Error.KvdLengthMismatch(kvd + 1u, 19u, 20ul), e1);

            string msg = Ktx2Error.KvdLengthMismatch(133u, 19u, 20ul).ToString();
            Assert.Equal(
                "kvdByteLength 19 does not match its entries (20 bytes by KTX section 3.11): the key/value data starts at offset 133, not a multiple of 4",
                msg);
        }

        [Fact]
        public void KvdTrailingBytesDuplicatesAndOrder()
        {
            byte[] f = Build(new Spec
            {
                Kvs = new List<(byte[], byte[])>
                {
                    Kv("b", "1\0"),
                    Kv("a", "2\0"),
                    Kv("c", "3\0"),
                    Kv("Z", "x\0"),
                },
            });
            Ktx2 k = Ktx2.Parse(f);
            Assert.Equal(4, k.KeyValues.Count);
            Assert.True(k.FindKey("b")!.Value.Span.SequenceEqual(Encoding.ASCII.GetBytes("1\0")));
            Assert.True(k.KeyValues[3].Key.Span.SequenceEqual(Encoding.ASCII.GetBytes("Z")));
            Assert.True(k.KeyValues[3].Value.Span.SequenceEqual(Encoding.ASCII.GetBytes("x\0")));
            Assert.Equal(
                new[] { Ktx2Warning.KvdKeyOrder(1u), Ktx2Warning.KvdKeyOrder(3u) },
                k.Warnings);

            // Duplicate keys (tests byte-content equality, NEVER reference equality!)
            (List<(byte[], byte[])> Kvs, uint ExpectedIdx)[] dupCases =
            {
                (new List<(byte[], byte[])> { Kv("a", "1"), Kv("a", "1") }, 1u),
                (new List<(byte[], byte[])> { Kv("a", "1"), Kv("b", "2"), Kv("c", "3"), Kv("a", "4") }, 3u),
                (new List<(byte[], byte[])> { Kv("KTXwriter", "one"), Kv("KTXwriter", "two") }, 1u),
                (new List<(byte[], byte[])> { Kv("k", ""), Kv("k", ""), Kv("k", "") }, 1u),
            };
            foreach ((List<(byte[], byte[])> kvs, uint expectedIdx) in dupCases)
            {
                byte[] df = Build(new Spec { Kvs = kvs });
                uint firstEntry = Get32(df, OfsKvdOfs);
                Ktx2Error err = ParseErr(df);
                Assert.Equal(Ktx2ErrorKind.KvdDuplicateKey, err.Kind);
                Assert.Equal(expectedIdx, err.Index);
                Assert.True(err.Offset > firstEntry);
            }

            // Empty keys
            (List<(byte[], byte[])> Kvs, int Nth)[] emptyCases =
            {
                (new List<(byte[], byte[])> { Kv("", "x") }, 0),
                (new List<(byte[], byte[])> { Kv("", "x"), Kv("", "y") }, 0),
                (new List<(byte[], byte[])> { Kv("KTXwriter", "abc"), Kv("", "xyz") }, 1),
            };
            foreach ((List<(byte[], byte[])> kvs, int nth) in emptyCases)
            {
                byte[] ef = Build(new Spec { Kvs = kvs });
                uint kvdOfs = Get32(ef, OfsKvdOfs);
                uint expectedOffset = nth == 0 ? kvdOfs : kvdOfs + 20u;
                Assert.Equal(Ktx2Error.KvdEmptyKey(expectedOffset), ParseErr(ef));
            }

            // Prefix keys are distinct
            byte[] pf = Build(new Spec
            {
                Kvs = new List<(byte[], byte[])> { Kv("a", "1"), Kv("ab", "2"), Kv("abc", "3") },
            });
            Assert.Equal(3, Ktx2.Parse(pf).KeyValues.Count);

            // Non-UTF-8 key
            byte[] uf = Build(new Spec
            {
                Kvs = new List<(byte[], byte[])> { (new byte[] { 0xFF, 0xFE }, Array.Empty<byte>()) },
            });
            Ktx2 uk = Ktx2.Parse(uf);
            Assert.Contains(Ktx2Warning.KvdKeyNotUtf8(0u), uk.Warnings);
            Assert.Null(uk.KeyValues[0].KeyStr);

            // Trailing bytes: shortened entry leaves 4 bytes over
            byte[] tf = Build(new Spec { Kvs = new List<(byte[], byte[])> { Kv("KTXwriter", "abc") } });
            uint kvd = Get32(tf, OfsKvdOfs);
            Put32(tf, (int)kvd, 12u);
            Assert.Equal(Ktx2Error.KvdTrailingBytes(kvd + 16u, 4u), ParseErr(tf));

            // 1-3 stray bytes and lone 4-byte tails
            var two = new List<(byte[], byte[])> { Kv("KTXwriter", "abc"), Kv("kk", "x") };
            byte[][] tails =
            {
                new byte[] { 0 },
                new byte[] { 0, 0 },
                new byte[] { 0xAB, 0xCD, 0xEF },
                new byte[] { 0, 0, 0, 0 },
                new byte[] { 8, 0, 0, 0 },
                new byte[] { 0xFF, 0xFF, 0xFF, 0xFF },
            };
            foreach (byte[] tail in tails)
            {
                byte[] bf = Build(new Spec { Kvs = new List<(byte[], byte[])>(two), KvdTail = tail });
                uint bkvd = Get32(bf, OfsKvdOfs);
                Assert.Equal(Ktx2Error.KvdTrailingBytes(bkvd + 28u, (uint)tail.Length), ParseErr(bf));
            }

            Assert.Equal("1 stray byte at 5, after the last key/value entry", Ktx2Error.KvdTrailingBytes(5u, 1u).ToString());
            Assert.Equal("3 stray bytes at 5, after the last key/value entry", Ktx2Error.KvdTrailingBytes(5u, 3u).ToString());

            byte[] okTwo = Build(new Spec { Kvs = two });
            Ktx2 kTwo = Ktx2.Parse(okTwo);
            Assert.Equal(2, kTwo.KeyValues.Count);
            Assert.Empty(kTwo.Warnings);

            byte[] noKvd = Build(new Spec { Kvs = new List<(byte[], byte[])>() });
            Assert.Equal(0u, Get32(noKvd, OfsKvdLen));
            Assert.Empty(Ktx2.Parse(noKvd).KeyValues);

            byte[] noPad = Build(new Spec { Kvs = new List<(byte[], byte[])> { Kv("KTXwriter", "abc") }, KvdNoFinalPad = true });
            Assert.Equal(Ktx2ErrorKind.KvdPaddingTruncated, ParseErr(noPad).Kind);
        }

        [Fact]
        public void DeblockFilterIdQuirk()
        {
            (byte[] Val, uint Index, bool Warns)[] cases =
            {
                (Encoding.ASCII.GetBytes("1"), 1u, false),
                (Encoding.ASCII.GetBytes("1\0"), 1u, false),
                (Encoding.ASCII.GetBytes("0"), 0u, false),
                (Encoding.ASCII.GetBytes("0\0"), 0u, false),
                (Encoding.ASCII.GetBytes("1\0\0"), 1u, true),
                (Encoding.ASCII.GetBytes("1\0junk"), 1u, true),
                (Array.Empty<byte>(), 0u, true),
                (Encoding.ASCII.GetBytes("11"), 0u, true),
                (Encoding.ASCII.GetBytes("2\0"), 0u, true),
            };
            foreach ((byte[] val, uint index, bool warns) in cases)
            {
                Assert.Equal(index, Kvd.DeblockFilterIndexFromValue(val));
                byte[] f = Build(new Spec
                {
                    Kvs = new List<(byte[], byte[])> { Kv("DeblockFilterID", val), Kv("KTXwriter", "t\0") },
                });
                Ktx2 k = Ktx2.Parse(f);
                Assert.Equal(index, k.DeblockingFilterIndex);
                bool warned = k.Warnings.Any(w => w.Kind == Ktx2WarningKind.UnusualDeblockFilterId);
                Assert.Equal(warns, warned);
            }

            byte[] dup = Build(new Spec
            {
                Kvs = new List<(byte[], byte[])> { Kv("DeblockFilterID", "0\0"), Kv("DeblockFilterID", "1\0") },
            });
            Ktx2Error err = ParseErr(dup);
            Assert.Equal(Ktx2ErrorKind.KvdDuplicateKey, err.Kind);
            Assert.Equal(1u, err.Index);
        }

        [Fact]
        public void AnimDataTest()
        {
            byte[] v = new byte[12];
            Put32(v, 0, 1000u);
            Put32(v, 4, 30000u);
            Put32(v, 8, 0u);
            byte[] f = Build(new Spec
            {
                Layers = 3u,
                Kvs = new List<(byte[], byte[])> { Kv("KTXanimData", v), Kv("KTXwriter", "t\0") },
            });
            Ktx2 k = Ktx2.Parse(f);
            Assert.True(k.IsVideo);
            Assert.Equal(new AnimData(1000u, 30000u, 0u), k.AnimData);
            Assert.Empty(k.Warnings);

            byte[] f2 = Build(new Spec { Kvs = new List<(byte[], byte[])> { Kv("KTXanimData", "short") } });
            Ktx2 k2 = Ktx2.Parse(f2);
            Assert.True(k2.IsVideo);
            Assert.Null(k2.AnimData);
            Assert.Contains(Ktx2Warning.AnimDataLength(5u), k2.Warnings);
            Assert.Contains(Ktx2Warning.AnimDataNotArray(), k2.Warnings);
        }

        [Fact]
        public void SchemesTest()
        {
            byte[] f1 = Build(new Spec { Scheme = Ktx2.SsBasisLz, Levels = 3u });
            Ktx2 k1 = Ktx2.Parse(f1);
            Assert.Equal(ImageTableKind.Legacy, k1.ImageTableKind);
            Assert.All(k1.GetImages(), img => Assert.Null(img.Profile));
            Assert.Empty(k1.Warnings);

            foreach (uint scheme in new[] { Ktx2.SsUastcHdr6x6i, Ktx2.SsXubc7 })
            {
                byte[] f = Build(new Spec { Scheme = scheme });
                Assert.Equal(Ktx2Error.SchemeModelMismatch(scheme), ParseErr(f));
            }

            byte[] f5 = Build(new Spec());
            Put32(f5, OfsScheme, 1u);
            Assert.Equal(Ktx2Error.ImageTableLength(8ul, 12ul), ParseErr(f5));
        }

        [Fact]
        public void ImageChecksAndStricterClass()
        {
            byte[] baseBytes = Build(new Spec { Levels = 2u });
            int sgd = (int)Get64(baseBytes, OfsSgdOfs);

            byte[] f1 = (byte[])baseBytes.Clone();
            Put32(f1, sgd + 4, 0u);
            Assert.Equal(Ktx2Error.ImageZeroLength(0u), ParseErr(f1));

            // Image 1 (level 1, stored first) extends into level 0: inside the file, outside its level.
            byte[] f2 = (byte[])baseBytes.Clone();
            Put32(f2, sgd + 12 + 4, ImageLen(1u) + 1u);
            Ktx2Error e2 = ParseErr(f2);
            Assert.Equal(Ktx2ErrorKind.ImageOutsideLevel, e2.Kind);
            Assert.Equal(1u, e2.Index);
            Assert.Equal(1u, e2.Level);
            Assert.True(e2.WithinFile);

            // Image 0 (level 0 ends at EOF) extends past the file.
            byte[] f3 = (byte[])baseBytes.Clone();
            Put32(f3, sgd + 4, ImageLen(0u) + 1u);
            Ktx2Error e3 = ParseErr(f3);
            Assert.Equal(Ktx2ErrorKind.ImageOutsideLevel, e3.Kind);
            Assert.Equal(0u, e3.Index);
            Assert.Equal(0u, e3.Level);
            Assert.False(e3.WithinFile);

            // Profile mismatch: warning only.
            byte[] f4 = (byte[])baseBytes.Clone();
            Put32(f4, sgd + 8, 0x205u);
            Ktx2 k4 = Ktx2.Parse(f4);
            Assert.Equal(new[] { Ktx2Warning.ProfileMismatch(0u, 0x205u, 0) }, k4.Warnings);
        }

        [Fact]
        public void MaxLevelCountIsExact()
        {
            (uint W, uint H, uint D, uint N)[] cases =
            {
                (1u, 1u, 0u, 1u),
                (2u, 1u, 0u, 2u),
                (1u, 2u, 0u, 2u),
                (3u, 3u, 0u, 2u),
                (4u, 4u, 0u, 3u),
                (5u, 5u, 0u, 3u),
                (7u, 7u, 0u, 3u),
                (8u, 8u, 0u, 4u),
                (255u, 255u, 0u, 8u),
                (256u, 256u, 0u, 9u),
                (257u, 257u, 0u, 9u),
                (511u, 1u, 0u, 9u),
                (512u, 1u, 0u, 10u),
                (16383u, 16383u, 0u, 14u),
                (16384u, 16384u, 0u, 15u),
                (1u, 16384u, 0u, 15u),
                (16384u, 1u, 0u, 15u),
                (61u, 37u, 0u, 6u),
                (4u, 4u, 1u, 3u),
                (4u, 4u, 16u, 5u),
                (1u, 1u, 1u, 1u),
                (0u, 0u, 0u, 0u),
                (uint.MaxValue, 1u, 0u, 32u),
                (0x8000_0000u, 0u, 0u, 32u),
                (0x7FFF_FFFFu, 0u, 0u, 31u),
            };
            foreach ((uint w, uint h, uint d, uint n) in cases)
            {
                Assert.Equal(n, Ktx2.MaxLevelCount(w, h, d));
                Assert.Equal(n, Ktx2.MaxLevelCount(h, w, d));
                Assert.Equal(n, Ktx2.MaxLevelCount(d, h, w));
            }
            for (uint m = 1u; m <= 4096u; m++)
            {
                uint floorLog2 = 0u;
                while ((2ul << (int)floorLog2) <= m)
                {
                    floorLog2++;
                }
                Assert.Equal(floorLog2 + 1u, Ktx2.MaxLevelCount(m, 1u, 0u));
            }
        }

        [Fact]
        public void TooManyLevelsIsAnError()
        {
            (uint W, uint H, (byte, byte) Block, uint Max)[] cases =
            {
                (1u, 1u, (4, 4), 1u),
                (4u, 4u, (4, 4), 3u),
                (8u, 8u, (4, 4), 4u),
                (5u, 5u, (4, 4), 3u),
                (3u, 3u, (4, 4), 2u),
                (61u, 37u, (6, 6), 6u),
                (256u, 1u, (4, 4), 9u),
                (1u, 256u, (4, 4), 9u),
                (257u, 257u, (8, 8), 9u),
            };
            foreach ((uint w, uint h, (byte, byte) block, uint max) in cases)
            {
                byte[] ok = Build(new Spec { Width = w, Height = h, Block = block, Levels = max });
                Ktx2 k = Ktx2.Parse(ok);
                Assert.Empty(k.Warnings);
                Assert.Equal(max, k.Levels);

                byte[] bad = Build(new Spec { Width = w, Height = h, Block = block, Levels = max + 1u });
                Assert.Equal(Ktx2Error.TooManyLevels(max + 1u, max), ParseErr(bad));
            }

            for (uint levels = 5u; levels <= Ktx2.MaxSupportedLevelCount; levels++)
            {
                byte[] f = Build(new Spec { Width = 8u, Height = 8u, Block = (4, 4), Levels = levels });
                Ktx2Error e = ParseErr(f);
                Assert.Equal(Ktx2Error.TooManyLevels(levels, 4u), e);
                Assert.Equal(DecodeErrorKind.InvalidContainer, e.ErrorKind);
                Assert.Contains(FormattableString.Invariant($"levelCount {levels} exceeds 4"), e.ToString(), StringComparison.Ordinal);
            }

            byte[] overMax = Build(new Spec { Width = 8u, Height = 8u, Block = (4, 4), Levels = 4u });
            Put32(overMax, 40, 17u);
            Assert.Equal(Ktx2Error.LevelCountTooHigh(17u), ParseErr(overMax));

            byte[] okCube = Build(new Spec { Width = 40u, Height = 40u, Layers = 2u, Faces = 6u, Levels = 6u });
            Assert.Equal(6u, Ktx2.Parse(okCube).Levels);
            byte[] badCube = Build(new Spec { Width = 40u, Height = 40u, Layers = 2u, Faces = 6u, Levels = 7u });
            Assert.Equal(Ktx2Error.TooManyLevels(7u, 6u), ParseErr(badCube));
        }

        [Fact]
        public void ConformanceWarningsTest()
        {
            // Trailing bytes after level 0 remain allowed (C++ basisu_transcoder.cpp) with a warning.
            byte[] baseBytes = Build(new Spec());
            byte[] withTrail = new byte[baseBytes.Length + 3];
            Buffer.BlockCopy(baseBytes, 0, withTrail, 0, baseBytes.Length);
            Ktx2 k1 = Ktx2.Parse(withTrail);
            Assert.Equal(new[] { Ktx2Warning.TrailingBytes(3ul) }, k1.Warnings);

            // Overlap: level 0 pointed at the SGD bytes is now a hard error (LevelOffsetMismatch).
            byte[] ov = (byte[])baseBytes.Clone();
            ulong sgd = Get64(ov, OfsSgdOfs);
            ulong lvlOfs = Get64(ov, 80);
            Put64(ov, 80, sgd);
            ulong lvlLen = Get64(ov, 88);
            Put64(ov, 88, lvlOfs + lvlLen - sgd);
            Assert.Equal(Ktx2Error.LevelOffsetMismatch(0u, lvlOfs, sgd), ParseErr(ov));
        }

        [Fact]
        public void ContainerLayoutChecksMirrorCpp()
        {
            byte[] baseBytes = Build(new Spec { Levels = 3u, Kvs = new List<(byte[], byte[])> { Kv("KTXwriter", "test\0") } });
            Assert.Empty(Ktx2.Parse(baseBytes).Warnings);

            // 1. Gap before DFD (dfdByteOffset != 80 + 24 * levelCount)
            uint dfdOfs = Get32(baseBytes, OfsDfdOfs);
            var buf1 = new List<byte>(baseBytes.Length + 8);
            buf1.AddRange(baseBytes.Take((int)dfdOfs));
            buf1.AddRange(new byte[8]);
            buf1.AddRange(baseBytes.Skip((int)dfdOfs));
            byte[] f1 = buf1.ToArray();
            Put32(f1, OfsDfdOfs, dfdOfs + 8u);
            Put32(f1, OfsKvdOfs, Get32(baseBytes, OfsKvdOfs) + 8u);
            Put64(f1, OfsSgdOfs, Get64(baseBytes, OfsSgdOfs) + 8ul);
            for (int lv = 0; lv < 3; lv++)
            {
                Put64(f1, 80 + 24 * lv, Get64(baseBytes, 80 + 24 * lv) + 8ul);
            }
            Assert.Equal(Ktx2Error.DfdOffsetMismatch(dfdOfs, dfdOfs + 8u), ParseErr(f1));

            // 2. SGD not on next 8-byte boundary (extra 8 bytes after KVD)
            ulong sgdOfs = Get64(baseBytes, OfsSgdOfs);
            var buf2 = new List<byte>(baseBytes.Length + 8);
            buf2.AddRange(baseBytes.Take((int)sgdOfs));
            buf2.AddRange(new byte[8]);
            buf2.AddRange(baseBytes.Skip((int)sgdOfs));
            byte[] f2 = buf2.ToArray();
            Put64(f2, OfsSgdOfs, sgdOfs + 8ul);
            for (int lv = 0; lv < 3; lv++)
            {
                Put64(f2, 80 + 24 * lv, Get64(baseBytes, 80 + 24 * lv) + 8ul);
            }
            Assert.Equal(Ktx2Error.SgdOffsetMismatch(sgdOfs, sgdOfs + 8ul), ParseErr(f2));

            // 3. SGD misaligned by 4
            var buf3 = new List<byte>(baseBytes.Length + 4);
            buf3.AddRange(baseBytes.Take((int)sgdOfs));
            buf3.AddRange(new byte[4]);
            buf3.AddRange(baseBytes.Skip((int)sgdOfs));
            byte[] f3 = buf3.ToArray();
            Put64(f3, OfsSgdOfs, sgdOfs + 4ul);
            for (int lv = 0; lv < 3; lv++)
            {
                Put64(f3, 80 + 24 * lv, Get64(baseBytes, 80 + 24 * lv) + 4ul);
            }
            Assert.Equal(Ktx2Error.SgdOffsetMismatch(sgdOfs, sgdOfs + 4ul), ParseErr(f3));

            // 4. Non-zero sgdPadding byte (no KVD -> DFD ends at 80+24*3+44 = 196, 4 bytes of sgdPadding)
            byte[] padBase = Build(new Spec { Levels = 3u, Kvs = new List<(byte[], byte[])>() });
            ulong padSgd = Get64(padBase, OfsSgdOfs);
            ulong padDfdEnd = (ulong)Get32(padBase, OfsDfdOfs) + (ulong)Get32(padBase, OfsDfdLen);
            Assert.Equal(4ul, padSgd - padDfdEnd);
            Assert.True(Ktx2.TryParse(padBase, out _, out _));
            byte[] f4 = (byte[])padBase.Clone();
            f4[(int)(padDfdEnd + 2ul)] = 0x5A;
            Assert.Equal(Ktx2Error.SgdPaddingNotZero(padDfdEnd + 2ul, 0x5A), ParseErr(f4));

            // 5. Gap before smallest level (level 2)
            ulong lv2Ofs = Get64(baseBytes, 80 + 24 * 2);
            var buf5 = new List<byte>(baseBytes.Length + 1);
            buf5.AddRange(baseBytes.Take((int)lv2Ofs));
            buf5.Add(0);
            buf5.AddRange(baseBytes.Skip((int)lv2Ofs));
            byte[] f5 = buf5.ToArray();
            for (int lv = 0; lv < 3; lv++)
            {
                Put64(f5, 80 + 24 * lv, Get64(baseBytes, 80 + 24 * lv) + 1ul);
            }
            Assert.Equal(Ktx2Error.LevelOffsetMismatch(2u, lv2Ofs, lv2Ofs + 1ul), ParseErr(f5));

            // 6. Gap before level 0
            ulong lv0Ofs = Get64(baseBytes, 80);
            var buf6 = new List<byte>(baseBytes.Length + 4);
            buf6.AddRange(baseBytes.Take((int)lv0Ofs));
            buf6.AddRange(new byte[4]);
            buf6.AddRange(baseBytes.Skip((int)lv0Ofs));
            byte[] f6 = buf6.ToArray();
            Put64(f6, 80, lv0Ofs + 4ul);
            Assert.Equal(Ktx2Error.LevelOffsetMismatch(0u, lv0Ofs, lv0Ofs + 4ul), ParseErr(f6));

            // 7. Levels stored largest-first instead of smallest-first
            byte[] f7 = (byte[])baseBytes.Clone();
            ulong lv0Len = Get64(baseBytes, 88);
            ulong lv1Len = Get64(baseBytes, 80 + 24 + 8);
            Put64(f7, 80, lv2Ofs);
            Put64(f7, 80 + 24, lv2Ofs + lv0Len);
            Put64(f7, 80 + 48, lv2Ofs + lv0Len + lv1Len);
            Assert.Equal(Ktx2Error.LevelOffsetMismatch(2u, lv2Ofs, lv2Ofs + lv0Len + lv1Len), ParseErr(f7));

            // 8. Level overlap (level 1 starts 1 byte inside level 2)
            byte[] f8 = (byte[])baseBytes.Clone();
            ulong lv1Ofs = Get64(baseBytes, 80 + 24);
            Put64(f8, 80 + 24, lv1Ofs - 1ul);
            Put64(f8, 80 + 24 + 8, lv1Len + 1ul);
            Assert.Equal(Ktx2Error.LevelOffsetMismatch(1u, lv1Ofs, lv1Ofs - 1ul), ParseErr(f8));
        }

        [Fact]
        public void Ktx2ExceptionNeverHasOkError()
        {
            var e0 = new Ktx2Exception();
            Assert.False(e0.Error.IsOk);
            Assert.Equal(Ktx2ErrorKind.Internal, e0.Error.Kind);
            Assert.Equal(DecodeErrorKind.Internal, e0.Error.ErrorKind);

            var e1 = new Ktx2Exception("custom message");
            Assert.False(e1.Error.IsOk);
            Assert.Equal(Ktx2ErrorKind.Internal, e1.Error.Kind);
            Assert.Equal("custom message", e1.Message);

            var inner = new InvalidOperationException("inner");
            var e2 = new Ktx2Exception("outer", inner);
            Assert.False(e2.Error.IsOk);
            Assert.Equal(Ktx2ErrorKind.Internal, e2.Error.Kind);
            Assert.Same(inner, e2.InnerException);

            var eOk = new Ktx2Exception(Ktx2Error.Ok);
            Assert.False(eOk.Error.IsOk);
            Assert.Equal(Ktx2ErrorKind.Internal, eOk.Error.Kind);

            var eBad = new Ktx2Exception(Ktx2Error.BadIdentifier());
            Assert.False(eBad.Error.IsOk);
            Assert.Equal(Ktx2ErrorKind.BadIdentifier, eBad.Error.Kind);
        }

        [Fact]
        public void EveryTruncationIsRejectedWithoutException()
        {
            byte[] f = Build(new Spec { Width = 40u, Height = 40u, Layers = 2u, Faces = 6u, Levels = 3u });
            Assert.True(Ktx2.TryParse(f, out _, out _));
            for (int n = 0; n < f.Length; n++)
            {
                bool ok = Ktx2.TryParse(new ReadOnlyMemory<byte>(f, 0, n), out _, out _);
                Assert.False(ok, FormattableString.Invariant($"truncated to {n}"));
            }
        }

        [Fact]
        public void EveryByteFlipNeverThrows()
        {
            byte[] f = Build(new Spec { Width = 40u, Height = 40u, Layers = 2u, Faces = 6u, Levels = 3u });
            int metadataEnd = (int)(Get64(f, OfsSgdOfs) + Get64(f, OfsSgdLen));
            byte[] masks = { 0x01, 0x80, 0xFF };
            byte[] g = new byte[f.Length];
            for (int i = 0; i < metadataEnd; i++)
            {
                foreach (byte mask in masks)
                {
                    Buffer.BlockCopy(f, 0, g, 0, f.Length);
                    g[i] ^= mask;
                    if (Ktx2.TryParse(g, out Ktx2? k, out _) && k != null)
                    {
                        foreach (Ktx2Image img in k.GetImages())
                        {
                            Assert.NotEqual(0, img.Data.Length);
                        }
                        _ = k.AnimData;
                        _ = k.Dfd.Samples().Count();
                    }
                }
            }
        }

        [Fact]
        public void RandomMutationsNeverThrow()
        {
            byte[] baseBytes = Build(new Spec
            {
                Width = 40u,
                Height = 20u,
                Layers = 3u,
                Levels = 2u,
                Kvs = new List<(byte[], byte[])> { Kv("KTXwriter", "x\0") },
            });
            ulong state = 0x9E37_79B9_7F4A_7C15ul;
            uint Next()
            {
                unchecked
                {
                    state = state * 6_364_136_223_846_793_005ul + 1_442_695_040_888_963_407ul;
                    return (uint)(state >> 33);
                }
            }

            int accepted = 0;
            uint[] interesting = { 0u, 1u, uint.MaxValue, 0x8000_0000u, 0u };
            for (int iter = 0; iter < 20_000; iter++)
            {
                byte[] g = (byte[])baseBytes.Clone();
                int len = g.Length;
                uint edits = 1u + (Next() % 4u);
                for (uint e = 0u; e < edits; e++)
                {
                    int pos = (int)(Next() % (uint)len);
                    uint v = Next();
                    uint op = v % 3u;
                    if (op == 0u)
                    {
                        g[pos] = unchecked((byte)(v >> 8));
                    }
                    else if (op == 1u)
                    {
                        int p = pos & ~3;
                        if (p + 4 <= len)
                        {
                            interesting[4] = v >> 4;
                            Put32(g, p, interesting[(v >> 2) % 5u]);
                        }
                    }
                    else
                    {
                        len = Math.Max(pos, 1);
                    }
                }
                if (Ktx2.TryParse(new ReadOnlyMemory<byte>(g, 0, len), out Ktx2? k, out _) && k != null)
                {
                    accepted++;
                    Assert.Equal(k.ImageCount, (uint)k.GetImages().Count());
                }
            }
            Assert.True(accepted > 0);
        }

        [Fact]
        public void FileTooLargeIsReportedNotTruncated()
        {
            ulong len = 1ul << 33;
            Ktx2Error e = Ktx2Error.FileTooLarge(len);
            Assert.Contains("too large", e.ToString(), StringComparison.Ordinal);
            Assert.Equal(DecodeErrorKind.LimitExceeded, e.ErrorKind);
        }

        [Fact]
        public void LegacyV2TestFiles()
        {
            if (!string.IsNullOrEmpty(Environment.GetEnvironmentVariable("XUASTC_DEC_SKIP_TEST_FILES")))
            {
                return;
            }
            string repoRoot = FindRepoRoot();
            string dir = Path.Combine(repoRoot, "test_files");
            foreach (string name in new[] { "lake_xuastc_arith.ktx2", "lake_xuastc_zstd.ktx2" })
            {
                string path = Path.Combine(dir, name);
                byte[] bytes = File.ReadAllBytes(path);
                Ktx2 k = Ktx2.Parse(bytes);
                Assert.Equal(Ktx2.SsXuastcLdr, k.SupercompressionScheme);
                Assert.Equal(ImageTableKind.Std, k.ImageTableKind);
                Assert.Empty(k.Warnings);
                Assert.Equal(k.ImageCount, (uint)k.GetImages().Count());
            }
        }

        [Fact]
        public void StreamHeaderCheckTest()
        {
            byte[] f = Build(new Spec { Chan = Ktx2.ChannelRgba, Levels = 2u });
            Ktx2 k = Ktx2.Parse(f);

            Assert.True(k.TryCheckStreamHeader(1u, true, true, out List<Ktx2Warning> w0, out _));
            Assert.Empty(w0);

            Assert.True(k.TryCheckStreamHeader(1u, false, false, out List<Ktx2Warning> w1, out _));
            Assert.Equal(
                new[]
                {
                    Ktx2Warning.StreamSrgbMismatch(1u, true, false),
                    Ktx2Warning.StreamAlphaMismatch(1u, true, false),
                },
                w1);

            Assert.True(k.TryCheckStreamHeader(0u, true, false, out List<Ktx2Warning> w2, out _));
            Assert.Equal(new[] { Ktx2Warning.StreamAlphaMismatch(0u, true, false) }, w2);

            Assert.False(k.TryCheckStreamHeader(2u, true, true, out _, out Ktx2Error err));
            Assert.Equal(Ktx2ErrorKind.IndexOutOfRange, err.Kind);
            Assert.Equal(2u, err.Level);
        }

        [Fact]
        public void DisplayMessagesAreNonEmpty()
        {
            Ktx2Error[] errs =
            {
                Ktx2Error.BadIdentifier(),
                Ktx2Error.RegionOutOfBounds(Ktx2Region.Level(3u), 1ul, 2ul, 3ul),
                Ktx2Error.ImageOutsideLevel(1u, 0u, 0u, 9u, 4ul, false),
            };
            foreach (Ktx2Error e in errs)
            {
                Assert.NotEqual(0, e.ToString().Length);
            }
            Assert.Contains("variant 2", Ktx2Warning.ProfileMismatch(0u, 0x203u, 2).ToString(), StringComparison.Ordinal);
            Assert.Equal(
                "image 1: DFD says sRGB true, the stream header says sRGB false (the stream wins)",
                Ktx2Warning.StreamSrgbMismatch(1u, true, false).ToString());
            Assert.Equal(
                "image 1: DFD says alpha true, the stream header says alpha false (the stream wins)",
                Ktx2Warning.StreamAlphaMismatch(1u, true, false).ToString());
        }

        [Fact]
        public void KvdEntryCountCapAndDuplicates()
        {
            // C++ BASISU_MAX_KEY_VALUE_ENTRIES = 4096: 4096 unique sorted keys succeed, 4097 fail with KvdTooManyEntries.
            const int n = (int)Ktx2.MaxKeyValueEntries;
            var kvs = new List<(byte[], byte[])>(n + 1);
            for (int i = 0; i < n; i++)
            {
                kvs.Add((Encoding.ASCII.GetBytes(FormattableString.Invariant($"k{i:D7}")), Array.Empty<byte>()));
            }
            byte[] f = Build(new Spec { Kvs = kvs });
            Ktx2 k = Ktx2.Parse(f);
            Assert.Equal(n, k.KeyValues.Count);
            Assert.Empty(k.Warnings);

            var dupKvs = new List<(byte[], byte[])>(kvs);
            dupKvs[n - 1] = ((byte[])dupKvs[5].Item1.Clone(), Encoding.ASCII.GetBytes("d"));
            byte[] fDup = Build(new Spec { Kvs = dupKvs });
            Ktx2Error errDup = ParseErr(fDup);
            Assert.Equal(Ktx2ErrorKind.KvdDuplicateKey, errDup.Kind);
            Assert.Equal((uint)(n - 1), errDup.Index);

            kvs.Add((Encoding.ASCII.GetBytes(FormattableString.Invariant($"k{n:D7}")), Array.Empty<byte>()));
            byte[] fOver = Build(new Spec { Kvs = kvs });
            Ktx2Error errOver = ParseErr(fOver);
            Assert.Equal(Ktx2Error.KvdTooManyEntries(Ktx2.MaxKeyValueEntries), errOver);
            Assert.Equal(DecodeErrorKind.LimitExceeded, errOver.ErrorKind);
        }

        [Fact]
        public void KvdMaxEntriesNonUtf8AndOomKind()
        {
            const int n = (int)Ktx2.MaxKeyValueEntries;
            static byte[] MakeKey(int i) => new byte[]
            {
                0xFF,
                unchecked((byte)(1 + (i >> 14))),
                unchecked((byte)(1 + ((i >> 7) & 0x7F))),
                unchecked((byte)(1 + (i & 0x7F))),
            };

            var kvs = new List<(byte[], byte[])>(n + 1);
            for (int i = 0; i < n; i++)
            {
                kvs.Add((MakeKey(i), Array.Empty<byte>()));
            }
            byte[] f = Build(new Spec { Kvs = kvs });
            Ktx2 k = Ktx2.Parse(f);
            Assert.Equal(n, k.KeyValues.Count);
            Assert.Equal(n, k.Warnings.Count);
            Assert.Equal(Ktx2Warning.KvdKeyNotUtf8((uint)(n - 1)), k.Warnings[n - 1]);

            kvs.Add((MakeKey(7), Array.Empty<byte>()));
            byte[] fOver = Build(new Spec { Kvs = kvs });
            Assert.Equal(Ktx2Error.KvdTooManyEntries(Ktx2.MaxKeyValueEntries), ParseErr(fOver));
            Assert.Equal(DecodeErrorKind.OutOfMemory, Ktx2Error.OutOfMemory().ErrorKind);
        }

        [Fact]
        public void AllErrorKindsMapToExpectedDecodeErrorKind()
        {
            Assert.Equal(DecodeErrorKind.None, Ktx2Error.Ok.ErrorKind);

            // Unsupported (5 variants)
            Assert.Equal(DecodeErrorKind.Unsupported, Ktx2Error.UnsupportedVkFormat(1u).ErrorKind);
            Assert.Equal(DecodeErrorKind.Unsupported, Ktx2Error.Not2d(0u, 1u, 0u).ErrorKind);
            Assert.Equal(DecodeErrorKind.Unsupported, Ktx2Error.UnsupportedScheme(3u).ErrorKind);
            Assert.Equal(DecodeErrorKind.Unsupported, Ktx2Error.NoImageTable(0u).ErrorKind);
            Assert.Equal(DecodeErrorKind.Unsupported, Ktx2Error.NotXuastcLdr(163).ErrorKind);

            // LimitExceeded (6 variants)
            Assert.Equal(DecodeErrorKind.LimitExceeded, Ktx2Error.FileTooLarge(1ul << 33).ErrorKind);
            Assert.Equal(DecodeErrorKind.LimitExceeded, Ktx2Error.TextureTooLarge(20000u, 1u).ErrorKind);
            Assert.Equal(DecodeErrorKind.LimitExceeded, Ktx2Error.LevelCountTooHigh(17u).ErrorKind);
            Assert.Equal(DecodeErrorKind.LimitExceeded, Ktx2Error.TooManyLayers(65536u).ErrorKind);
            Assert.Equal(DecodeErrorKind.LimitExceeded, Ktx2Error.UncompressedLengthTooLarge(0u, 2048ul << 20).ErrorKind);
            Assert.Equal(DecodeErrorKind.LimitExceeded, Ktx2Error.KvdTooManyEntries(4096u).ErrorKind);

            // InvalidArgument (1 variant)
            Assert.Equal(DecodeErrorKind.InvalidArgument, Ktx2Error.IndexOutOfRange(0u, 0u, 0u).ErrorKind);

            // OutOfMemory (1 variant)
            Assert.Equal(DecodeErrorKind.OutOfMemory, Ktx2Error.OutOfMemory().ErrorKind);

            // Internal (1 variant)
            Assert.Equal(DecodeErrorKind.Internal, Ktx2Error.Internal().ErrorKind);
            Assert.NotEmpty(Ktx2Error.Internal().ToString());

            // InvalidContainer (37 variants)
            Ktx2Error[] invalidContainer =
            {
                Ktx2Error.FileTooSmall(10ul),
                Ktx2Error.BadIdentifier(),
                Ktx2Error.BadTypeSize(2u),
                Ktx2Error.BadFaceCount(3u),
                Ktx2Error.CubemapNotSquare(4u, 8u),
                Ktx2Error.LevelCountZero(),
                Ktx2Error.TooManyLevels(5u, 4u),
                Ktx2Error.SchemeModelMismatch(4u),
                Ktx2Error.SgdOffsetWithoutLength(100ul),
                Ktx2Error.SgdOffsetMismatch(376ul, 384ul),
                Ktx2Error.SgdPaddingNotZero(198ul, 0x5A),
                Ktx2Error.LevelOffsetMismatch(0u, 5289ul, 5305ul),
                Ktx2Error.RegionOffsetTooLow(Ktx2Region.Dfd, 10ul),
                Ktx2Error.RegionOutOfBounds(Ktx2Region.Sgd, 80ul, 100ul, 100ul),
                Ktx2Error.LevelZeroLength(0u),
                Ktx2Error.UncompressedLengthNotZero(0u, 1ul),
                Ktx2Error.UncompressedLengthZero(0u),
                Ktx2Error.BadDfdLength(48u),
                Ktx2Error.DfdOffsetMismatch(104u, 112u),
                Ktx2Error.DfdTotalSizeMismatch(60u, 44u),
                Ktx2Error.DfdKvdGap(44u, 48u),
                Ktx2Error.BadDfdHeader(1u, 0u, 2u, 40u),
                Ktx2Error.BadTransferFunction(3),
                Ktx2Error.BadBlockSize(7u, 6u),
                Ktx2Error.KvdOffsetWithoutLength(100u),
                Ktx2Error.KvdEntryTooShort(100u, 1u),
                Ktx2Error.KvdEntryTruncated(100u, 20u, 10u),
                Ktx2Error.KvdKeyNotTerminated(100u),
                Ktx2Error.KvdEmptyKey(100u),
                Ktx2Error.KvdPaddingTruncated(100u),
                Ktx2Error.KvdPaddingNotZero(100u, 110u, 1),
                Ktx2Error.KvdTrailingBytes(120u, 2u),
                Ktx2Error.KvdDuplicateKey(120u, 1u),
                Ktx2Error.KvdLengthMismatch(101u, 19u, 20ul),
                Ktx2Error.ImageTableLength(12ul, 8ul),
                Ktx2Error.ImageZeroLength(0u),
                Ktx2Error.ImageOutsideLevel(0u, 0u, 0u, 10u, 5ul, false),
            };
            Assert.Equal(37, invalidContainer.Length);
            foreach (Ktx2Error e in invalidContainer)
            {
                Assert.Equal(DecodeErrorKind.InvalidContainer, e.ErrorKind);
                Assert.NotEmpty(e.ToString());
            }
            // Verify every Ktx2ErrorKind value is accounted for: 1 (None) + 5 + 6 + 1 + 1 + 1 + 37 = 52
            Assert.Equal(52, Enum.GetValues(typeof(Ktx2ErrorKind)).Length);
        }

        [Fact]
        public void Utf8ValidationMatchesRfc3629()
        {
            Assert.True(Kvd.IsValidUtf8(Array.Empty<byte>()));
            Assert.True(Kvd.IsValidUtf8(Encoding.UTF8.GetBytes("hello")));
            Assert.True(Kvd.IsValidUtf8(Encoding.UTF8.GetBytes("\u00FF\u20AC\U0001F600")));
            // Overlong 2-byte NUL (C0 80) and overlong '/' (C0 AF)
            Assert.False(Kvd.IsValidUtf8(new byte[] { 0xC0, 0x80 }));
            Assert.False(Kvd.IsValidUtf8(new byte[] { 0xC1, 0xBF }));
            // Overlong 3-byte (E0 9F BF)
            Assert.False(Kvd.IsValidUtf8(new byte[] { 0xE0, 0x9F, 0xBF }));
            // UTF-16 surrogate U+D800 (ED A0 80) and U+DFFF (ED BF BF)
            Assert.False(Kvd.IsValidUtf8(new byte[] { 0xED, 0xA0, 0x80 }));
            Assert.False(Kvd.IsValidUtf8(new byte[] { 0xED, 0xBF, 0xBF }));
            // Just before and after surrogates: U+D7FF (ED 9F BF) and U+E000 (EE 80 80)
            Assert.True(Kvd.IsValidUtf8(new byte[] { 0xED, 0x9F, 0xBF }));
            Assert.True(Kvd.IsValidUtf8(new byte[] { 0xEE, 0x80, 0x80 }));
            // Overlong 4-byte (F0 8F BF BF) and > U+10FFFF (F4 90 80 80)
            Assert.False(Kvd.IsValidUtf8(new byte[] { 0xF0, 0x8F, 0xBF, 0xBF }));
            Assert.False(Kvd.IsValidUtf8(new byte[] { 0xF4, 0x90, 0x80, 0x80 }));
            // U+10FFFF (F4 8F BF BF)
            Assert.True(Kvd.IsValidUtf8(new byte[] { 0xF4, 0x8F, 0xBF, 0xBF }));
        }
    }
}
