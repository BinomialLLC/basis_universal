// Bc7fAstc.cs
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

// C++: transcoder/basisu_transcoder.cpp (namespace bc7f: fast_pack_astc and helpers)
// Rust: rust/xuastc-dec/src/bc7f_astc/mod.rs

using System;
using System.Diagnostics;
using System.Runtime.CompilerServices;
using BasisUniversal.AstcHelpers;
using BasisUniversal.Bc7f;

namespace BasisUniversal.Bc7fAstc
{
    /// <summary>
    /// One endpoint ISE range's two dequant tables, copied into fixed 256-entry arrays
    /// (<see cref="IseToVal"/> zero-padded past the range's level count).
    /// C++: <c>astc_helpers::g_dequant_tables.get_endpoint_tab(range)</c> | Rust: <c>bc7f_astc::EndpointTab</c>
    /// </summary>
    internal sealed class EndpointTab
    {
        /// <summary>C++ <c>m_val_to_ise</c>: value 0..=255 -&gt; nearest ISE symbol (256 entries).</summary>
        internal readonly byte[] ValToIse;

        /// <summary>C++ <c>m_ISE_to_val</c>: ISE symbol -&gt; value 0..=255 (256 entries, 0 past level count).</summary>
        internal readonly byte[] IseToVal;

        internal EndpointTab(byte[] valToIse, byte[] iseToVal)
        {
            ValToIse = valToIse;
            IseToVal = iseToVal;
        }
    }

    /// <summary>
    /// Weight grid chosen for a 4x4 block.
    /// C++: <c>bc7f::astc_weight_grid_2d</c> (basisu_transcoder.cpp) | Rust: <c>bc7f_astc::AstcWeightGrid2d</c>
    /// </summary>
    public enum AstcWeightGrid2d
    {
        /// <summary>C++ <c>ASTC_WEIGHT_GRID_4X4</c> (0): full 4x4 grid.</summary>
        Grid4x4 = 0,
        /// <summary>C++ <c>ASTC_WEIGHT_GRID_4X3</c> (1): 4 wide, 3 high (rows 1 and 2 averaged).</summary>
        Grid4x3 = 1,
        /// <summary>C++ <c>ASTC_WEIGHT_GRID_3X4</c> (2): 3 wide, 4 high (columns 1 and 2 averaged).</summary>
        Grid3x4 = 2,
    }

    /// <summary>
    /// Precomputed tables initialized by C++ <c>bc7f::init_astc_transcode_tables</c> (basisu_transcoder.cpp).
    /// Rust: <c>bc7f_astc::AstcTranscodeTables</c>
    /// </summary>
    internal sealed class AstcTranscodeTables
    {
        /// <summary>C++ <c>g_astc_row2_deq_sse</c>: 4-weight 2-bit line -&gt; dequantized infill SSE (256 entries).</summary>
        internal readonly ushort[] Row2DeqSse;
        /// <summary>C++ <c>g_astc_row2_deq_max</c>: 4-weight 2-bit line -&gt; max dequantized infill delta (256 entries).</summary>
        internal readonly byte[] Row2DeqMax;
        /// <summary>C++ <c>g_astc_w2_to_q4_ise</c>: <c>[inv][w2]</c> -&gt; 4-level ISE weight symbol.</summary>
        internal readonly byte[][] W2ToQ4Ise;
        /// <summary>C++ <c>g_astc_w2_to_q5_ise</c>: <c>[inv][w2]</c> -&gt; 5-level ISE weight symbol.</summary>
        internal readonly byte[][] W2ToQ5Ise;
        /// <summary>C++ <c>g_astc_w2_to_q6_ise</c>: <c>[inv][w2]</c> -&gt; 6-level ISE weight symbol.</summary>
        internal readonly byte[][] W2ToQ6Ise;
        /// <summary>C++ <c>g_astc_w3_to_q4_ise</c>: <c>[inv][w3]</c> -&gt; 4-level ISE weight symbol.</summary>
        internal readonly byte[][] W3ToQ4Ise;
        /// <summary>C++ <c>g_astc_w3_to_q5_ise</c>: <c>[inv][w3]</c> -&gt; 5-level ISE weight symbol.</summary>
        internal readonly byte[][] W3ToQ5Ise;
        /// <summary>C++ <c>g_astc_w3_to_q6_ise</c>: <c>[inv][w3]</c> -&gt; 6-level ISE weight symbol.</summary>
        internal readonly byte[][] W3ToQ6Ise;
        /// <summary>C++ <c>g_astc_ep_err_160</c>: signed quantization error at <c>BISE_160_LEVELS</c> (256 entries).</summary>
        internal readonly sbyte[] EpErr160;
        /// <summary>C++ <c>g_astc_ep_err_48</c>: signed quantization error at <c>BISE_48_LEVELS</c> (256 entries).</summary>
        internal readonly sbyte[] EpErr48;
        /// <summary>C++ <c>g_astc_ep_err_16</c>: signed quantization error at <c>BISE_16_LEVELS</c> (256 entries).</summary>
        internal readonly sbyte[] EpErr16;
        /// <summary>C++ <c>g_astc_ep_err_8</c>: signed quantization error at <c>BISE_8_LEVELS</c> (256 entries).</summary>
        internal readonly sbyte[] EpErr8;

        internal AstcTranscodeTables(
            ushort[] row2DeqSse,
            byte[] row2DeqMax,
            byte[][] w2ToQ4Ise,
            byte[][] w2ToQ5Ise,
            byte[][] w2ToQ6Ise,
            byte[][] w3ToQ4Ise,
            byte[][] w3ToQ5Ise,
            byte[][] w3ToQ6Ise,
            sbyte[] epErr160,
            sbyte[] epErr48,
            sbyte[] epErr16,
            sbyte[] epErr8)
        {
            Row2DeqSse = row2DeqSse;
            Row2DeqMax = row2DeqMax;
            W2ToQ4Ise = w2ToQ4Ise;
            W2ToQ5Ise = w2ToQ5Ise;
            W2ToQ6Ise = w2ToQ6Ise;
            W3ToQ4Ise = w3ToQ4Ise;
            W3ToQ5Ise = w3ToQ5Ise;
            W3ToQ6Ise = w3ToQ6Ise;
            EpErr160 = epErr160;
            EpErr48 = epErr48;
            EpErr16 = epErr16;
            EpErr8 = epErr8;
        }
    }

    /// <summary>
    /// Real-time ASTC LDR 4x4 encoder and BC7 -&gt; ASTC LDR 4x4 transcoder.
    /// Pure managed, zero-<c>unsafe</c>, bit-exact port of C++ <c>bc7f::fast_pack_astc</c> and Rust <c>xuastc_dec::bc7f_astc</c>.
    /// </summary>
    public static class Bc7fAstcEncoder
    {
        static Bc7fAstcEncoder() => DetOps.EnsureFpEnvironmentChecked();

        /// <summary>
        /// Default <c>bc7f</c> flags used by <see cref="FastPackAstcLog"/> when <c>bc7fOverrideFlags == 0</c>:
        /// <see cref="Bc7Flags.C_PACK_BC7_FLAG_DEFAULT"/> | <see cref="Bc7Flags.C_PACK_BC7_FLAG_ASTC_COMPATIBLE"/>.
        /// C++: basisu_transcoder.cpp | Rust: <c>FAST_PACK_ASTC_DEFAULT_BC7F_FLAGS</c>
        /// </summary>
        public const uint FAST_PACK_ASTC_DEFAULT_BC7F_FLAGS =
            Bc7Flags.C_PACK_BC7_FLAG_DEFAULT | Bc7Flags.C_PACK_BC7_FLAG_ASTC_COMPATIBLE;

        /// <summary>C++ <c>bc7f::s_astc_w2_64</c> (basisu_transcoder.cpp): 2-bit BC7 weights in 0..=64 space.</summary>
        internal static readonly byte[] S_ASTC_W2_64 = { 0, 21, 43, 64 };

        /// <summary>C++ <c>bc7f::s_astc_w3_64</c> (basisu_transcoder.cpp): 3-bit BC7 weights in 0..=64 space (zero-padded to 16 entries).</summary>
        internal static readonly byte[] S_ASTC_W3_64 = { 0, 9, 18, 27, 37, 46, 55, 64, 0, 0, 0, 0, 0, 0, 0, 0 };

        /// <summary>C++ <c>bc7f::s_astc_w4_64</c> (basisu_transcoder.cpp): 4-bit BC7 weights in 0..=64 space.</summary>
        internal static readonly byte[] S_ASTC_W4_64 = { 0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64 };

        /// <summary>C++ <c>bc7f::s_astc_w3_err2_q4</c> (basisu_transcoder.cpp): squared weight error of 3-bit BC7 weights quantized to 4 levels.</summary>
        internal static readonly byte[] S_ASTC_W3_ERR2_Q4 = { 0, 81, 9, 36, 36, 9, 81, 0 };

        /// <summary>C++ <c>bc7f::s_astc_w3_err2_q5</c> (basisu_transcoder.cpp): squared weight error of 3-bit BC7 weights quantized to 5 levels.</summary>
        internal static readonly byte[] S_ASTC_W3_ERR2_Q5 = { 0, 49, 4, 25, 25, 4, 49, 0 };

        /// <summary>C++ <c>bc7f::s_astc_w3_err2_q6</c> (basisu_transcoder.cpp): squared weight error of 3-bit BC7 weights quantized to 6 levels.</summary>
        internal static readonly byte[] S_ASTC_W3_ERR2_Q6 = { 0, 9, 36, 4, 4, 36, 9, 0 };

        /// <summary>
        /// C++ <c>bc7f::s_bc7_2subsets_to_common_pattern</c> (basisu_transcoder.cpp): BC7 2-subset pattern 0..52 -&gt;
        /// index into <see cref="Bc7Tables.G_ASTC_BC7_COMMON_PARTITIONS2"/>, -1 if ASTC has no such pattern.
        /// </summary>
        internal static readonly short[] S_BC7_2SUBSETS_TO_COMMON_PATTERN =
        {
            0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, -1, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, -1, -1,
            26, -1, -1, 27, 28, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 29,
        };

        /// <summary>
        /// C++ <c>s_pWeight_to_ise</c> (basisu_transcoder.cpp): 4-bit BC7 weight -&gt; nearest ISE symbol of the 12-level weight range.
        /// </summary>
        internal static readonly byte[] S_P_WEIGHT_TO_ISE = { 0, 4, 8, 8, 2, 6, 10, 10, 11, 11, 7, 3, 9, 9, 5, 1 };

        private static readonly byte[] S_MODE4_EP_C8 =
        {
            (byte)AstcConstants.BISE_160_LEVELS,
            (byte)AstcConstants.BISE_48_LEVELS,
            (byte)AstcConstants.BISE_16_LEVELS,
        };

        private static readonly byte[] S_MODE4_EP_C12 =
        {
            (byte)AstcConstants.BISE_48_LEVELS,
            (byte)AstcConstants.BISE_16_LEVELS,
            (byte)AstcConstants.BISE_8_LEVELS,
        };

        private static readonly byte[] S_MODE4_W_RNGS =
        {
            (byte)AstcConstants.BISE_4_LEVELS,
            (byte)AstcConstants.BISE_5_LEVELS,
            (byte)AstcConstants.BISE_6_LEVELS,
        };

        // Per-thread reusable scratch LogAstcBlock to achieve zero heap allocations on per-block hot paths.
        [ThreadStatic]
        private static LogAstcBlock? s_tlsLogBlk;

#if DEBUG
        [ThreadStatic]
        private static LogBc7Block? s_tlsDebugLogBc7Blk;
#endif

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static LogAstcBlock GetScratchLogBlk()
        {
            LogAstcBlock? blk = s_tlsLogBlk;
            if (blk is null)
            {
                blk = new LogAstcBlock();
                s_tlsLogBlk = blk;
            }
            return blk;
        }

        // ---------------------------------------------------------------------
        // Lazy dequant & transcode table holders (lock-free, zero-GC hot path)

        private static class EndpointTabsHolder
        {
            internal static readonly EndpointTab[] Tabs = Build();

            private static EndpointTab[] Build()
            {
                DetOps.EnsureFpEnvironmentChecked();
                var tabs = new EndpointTab[21];
                for (uint r = 0u; r < 21u; r++)
                {
                    byte[] valToIse = new byte[256];
                    byte[] iseToVal = new byte[256];
                    DequantTable? src = AstcTables.G_DEQUANT_TABLES.GetEndpointTab(r);
                    if (src is not null)
                    {
                        int nVal = Math.Min(256, src.ValToIse.Length);
                        src.ValToIse.Slice(0, nVal).CopyTo(valToIse);
                        int nIse = Math.Min(256, src.IseToVal.Length);
                        src.IseToVal.Slice(0, nIse).CopyTo(iseToVal);
                    }
                    tabs[(int)r] = new EndpointTab(valToIse, iseToVal);
                }
                return tabs;
            }
        }

        private static class WeightValToIseHolder
        {
            internal static readonly byte[] Zero = new byte[65];
            internal static readonly byte[][] Tabs = Build();

            private static byte[][] Build()
            {
                var tabs = new byte[12][];
                for (uint r = 0u; r < 12u; r++)
                {
                    byte[] a = new byte[65];
                    DequantTable? src = AstcTables.G_DEQUANT_TABLES.GetWeightTab(r);
                    if (src is not null)
                    {
                        int n = Math.Min(65, src.ValToIse.Length);
                        src.ValToIse.Slice(0, n).CopyTo(a);
                    }
                    tabs[(int)r] = a;
                }
                return tabs;
            }
        }

        private static class AstcTranscodeTablesHolder
        {
            internal static readonly AstcTranscodeTables Instance = Build();

            private static byte[][] FillWmap2(uint rng)
            {
                byte[] wt = GetWeightValToIse(rng);
                byte[][] dst = { new byte[4], new byte[4] };
                for (int inv = 0; inv < 2; inv++)
                {
                    for (int k = 0; k < 4; k++)
                    {
                        int v = inv != 0 ? 64 - S_ASTC_W2_64[k] : S_ASTC_W2_64[k];
                        dst[inv][k] = wt[v];
                    }
                }
                return dst;
            }

            private static byte[][] FillWmap3(uint rng)
            {
                byte[] wt = GetWeightValToIse(rng);
                byte[][] dst = { new byte[8], new byte[8] };
                for (int inv = 0; inv < 2; inv++)
                {
                    for (int k = 0; k < 8; k++)
                    {
                        int v = inv != 0 ? 64 - S_ASTC_W3_64[k] : S_ASTC_W3_64[k];
                        dst[inv][k] = wt[v];
                    }
                }
                return dst;
            }

            private static sbyte[] FillEpErr(uint rng)
            {
                EndpointTab et = GetEndpointTab(rng);
                sbyte[] dst = new sbyte[256];
                unchecked
                {
                    for (int v = 0; v < 256; v++)
                        dst[v] = (sbyte)((int)et.IseToVal[et.ValToIse[v]] - v);
                }
                return dst;
            }

            private static AstcTranscodeTables Build()
            {
                DetOps.EnsureFpEnvironmentChecked();
                ushort[] row2DeqSse = new ushort[256];
                byte[] row2DeqMax = new byte[256];
                unchecked
                {
                    for (int a = 0; a < 4; a++)
                    {
                        for (int b = 0; b < 4; b++)
                        {
                            for (int c = 0; c < 4; c++)
                            {
                                for (int d = 0; d < 4; d++)
                                {
                                    int idx = a | (b << 2) | (c << 4) | (d << 6);
                                    int w0 = S_ASTC_W2_64[a];
                                    int w1 = S_ASTC_W2_64[(b + c + 1) >> 1];
                                    int w2 = S_ASTC_W2_64[d];
                                    int d1 = ((5 * w0 + 11 * w1 + 8) >> 4) - S_ASTC_W2_64[b];
                                    if (d1 < 0) d1 = -d1;
                                    int d2 = ((11 * w1 + 5 * w2 + 8) >> 4) - S_ASTC_W2_64[c];
                                    if (d2 < 0) d2 = -d2;
                                    row2DeqSse[idx] = (ushort)(d1 * d1 + d2 * d2);
                                    row2DeqMax[idx] = (byte)(d1 > d2 ? d1 : d2);
                                }
                            }
                        }
                    }
                }

                return new AstcTranscodeTables(
                    row2DeqSse,
                    row2DeqMax,
                    FillWmap2(AstcConstants.BISE_4_LEVELS),
                    FillWmap2(AstcConstants.BISE_5_LEVELS),
                    FillWmap2(AstcConstants.BISE_6_LEVELS),
                    FillWmap3(AstcConstants.BISE_4_LEVELS),
                    FillWmap3(AstcConstants.BISE_5_LEVELS),
                    FillWmap3(AstcConstants.BISE_6_LEVELS),
                    FillEpErr(AstcConstants.BISE_160_LEVELS),
                    FillEpErr(AstcConstants.BISE_48_LEVELS),
                    FillEpErr(AstcConstants.BISE_16_LEVELS),
                    FillEpErr(AstcConstants.BISE_8_LEVELS));
            }
        }

        /// <summary>
        /// The dequant tables of endpoint ISE range <paramref name="range"/> (4..=20); an all-zero table otherwise.
        /// Rust: <c>bc7f_astc::endpoint_tab</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        internal static EndpointTab GetEndpointTab(uint range)
        {
            EndpointTab[] tabs = EndpointTabsHolder.Tabs;
            return (range >= 4u && range < (uint)tabs.Length) ? tabs[(int)range] : tabs[0];
        }

        /// <summary>
        /// The <c>m_val_to_ise</c> table (weight value 0..=64 -&gt; nearest ISE symbol) of weight ISE range
        /// <paramref name="range"/> (0..=11); an all-zero 65-entry array otherwise.
        /// Rust: <c>bc7f_astc::weight_val_to_ise</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        internal static byte[] GetWeightValToIse(uint range)
        {
            byte[][] tabs = WeightValToIseHolder.Tabs;
            return range < (uint)tabs.Length ? tabs[(int)range] : WeightValToIseHolder.Zero;
        }

        /// <summary>
        /// Precomputed ASTC transcode lookup tables (initialized once lazily, lock-free).
        /// Rust: <c>bc7f_astc::astc_transcode_tables</c>
        /// </summary>
        internal static AstcTranscodeTables TranscodeTables => AstcTranscodeTablesHolder.Instance;

        // ---------------------------------------------------------------------
        // Weight grid helpers (basisu_transcoder.cpp)

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static void Swap(Span<byte> s, int i, int j)
        {
            byte tmp = s[i];
            s[i] = s[j];
            s[j] = tmp;
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static uint AbsDiffU32(int a, int b)
        {
            unchecked
            {
                int d = a - b;
                return (uint)(d < 0 ? -d : d);
            }
        }

        /// <summary>
        /// Squared error of downsampling 4 weights to 3 (exact ends, averaged middle) and upsampling with ASTC's 3-&gt;4 infill.
        /// C++: <c>bc7f::eval_line_sse_3tap_avg</c> (basisu_transcoder.cpp) | Rust: <c>eval_line_sse_3tap_avg</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint EvalLineSse3TapAvg(ReadOnlySpan<byte> line4)
        {
            if (line4.Length < 4)
                throw new ArgumentException("line4 must have length >= 4.", nameof(line4));
            unchecked
            {
                int c0 = line4[0];
                int c1 = (line4[1] + line4[2] + 1) >> 1;
                int c2 = line4[3];

                int p1 = (5 * c0 + 11 * c1 + 8) >> 4;
                int p2 = (11 * c1 + 5 * c2 + 8) >> 4;

                int d1 = p1 - line4[1];
                int d2 = p2 - line4[2];

                return (uint)(d1 * d1 + d2 * d2);
            }
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static uint EvalLineSse3TapAvg4(byte l0, byte l1, byte l2, byte l3)
        {
            unchecked
            {
                int c0 = l0;
                int c1 = (l1 + l2 + 1) >> 1;
                int c2 = l3;

                int p1 = (5 * c0 + 11 * c1 + 8) >> 4;
                int p2 = (11 * c1 + 5 * c2 + 8) >> 4;

                int d1 = p1 - l1;
                int d2 = p2 - l2;

                return (uint)(d1 * d1 + d2 * d2);
            }
        }

        /// <summary>
        /// <see cref="EvalLineSse3TapAvg"/> summed over the 4 columns.
        /// C++: <c>bc7f::eval_block_sse_as_4x3</c> (basisu_transcoder.cpp) | Rust: <c>eval_block_sse_as_4x3</c>
        /// </summary>
        public static uint EvalBlockSseAs4x3(ReadOnlySpan<byte> weights16)
        {
            if (weights16.Length < 16)
                throw new ArgumentException("weights16 must have length >= 16.", nameof(weights16));
            uint err = 0u;
            unchecked
            {
                for (int x = 0; x < 4; x++)
                    err += EvalLineSse3TapAvg4(weights16[x], weights16[x + 4], weights16[x + 8], weights16[x + 12]);
            }
            return err;
        }

        /// <summary>
        /// <see cref="EvalLineSse3TapAvg"/> summed over the 4 rows.
        /// C++: <c>bc7f::eval_block_sse_as_3x4</c> (basisu_transcoder.cpp) | Rust: <c>eval_block_sse_as_3x4</c>
        /// </summary>
        public static uint EvalBlockSseAs3x4(ReadOnlySpan<byte> weights16)
        {
            if (weights16.Length < 16)
                throw new ArgumentException("weights16 must have length >= 16.", nameof(weights16));
            uint err = 0u;
            unchecked
            {
                for (int y = 0; y < 4; y++)
                {
                    int b = y << 2;
                    err += EvalLineSse3TapAvg4(weights16[b], weights16[b + 1], weights16[b + 2], weights16[b + 3]);
                }
            }
            return err;
        }

        /// <summary>
        /// Chooses 4x3 or 3x4 (lower error, 4x3 on a tie) if its error is &lt;= <paramref name="maxInteriorSse"/>, else 4x4.
        /// C++: <c>bc7f::choose_astc_weight_grid_4x4_block</c> (basisu_transcoder.cpp) | Rust: <c>choose_astc_weight_grid_4x4_block</c>
        /// </summary>
        public static AstcWeightGrid2d ChooseAstcWeightGrid4x4Block(ReadOnlySpan<byte> weights16, uint maxInteriorSse)
        {
            uint err4x3 = EvalBlockSseAs4x3(weights16);
            uint err3x4 = EvalBlockSseAs3x4(weights16);

            bool ok4x3 = err4x3 <= maxInteriorSse;
            bool ok3x4 = err3x4 <= maxInteriorSse;

            if (ok4x3 && ok3x4)
                return err4x3 <= err3x4 ? AstcWeightGrid2d.Grid4x3 : AstcWeightGrid2d.Grid3x4;
            if (ok4x3)
                return AstcWeightGrid2d.Grid4x3;
            if (ok3x4)
                return AstcWeightGrid2d.Grid3x4;
            return AstcWeightGrid2d.Grid4x4;
        }

        /// <summary>
        /// Evaluates 3x4 and 4x3 dequantized weight infill SSE and max delta for a 4x4 block of 2-bit weights (0..=3).
        /// C++: <c>bc7f::eval_block2_deq_lut</c> (basisu_transcoder.cpp) | Rust: <c>eval_block2_deq_lut</c>
        /// </summary>
        public static void EvalBlock2DeqLut(
            ReadOnlySpan<byte> weights16,
            out uint sse34,
            out uint max34,
            out uint sse43,
            out uint max43)
        {
            if (weights16.Length < 16)
                throw new ArgumentException("weights16 must have length >= 16.", nameof(weights16));

            AstcTranscodeTables tabs = AstcTranscodeTablesHolder.Instance;
            ushort[] rowSse = tabs.Row2DeqSse;
            byte[] rowMax = tabs.Row2DeqMax;

            uint s34 = 0u, m34 = 0u, s43 = 0u, m43 = 0u;
            unchecked
            {
                for (int y = 0; y < 4; y++)
                {
                    int b = y * 4;
                    byte w0 = weights16[b];
                    byte w1 = weights16[b + 1];
                    byte w2 = weights16[b + 2];
                    byte w3 = weights16[b + 3];
                    Debug.Assert(w0 < 4 && w1 < 4 && w2 < 4 && w3 < 4);
                    int k = (w0 & 3) | ((w1 & 3) << 2) | ((w2 & 3) << 4) | ((w3 & 3) << 6);
                    s34 += rowSse[k];
                    uint rm = rowMax[k];
                    if (rm > m34) m34 = rm;
                }

                for (int x = 0; x < 4; x++)
                {
                    byte w0 = weights16[x];
                    byte w1 = weights16[x + 4];
                    byte w2 = weights16[x + 8];
                    byte w3 = weights16[x + 12];
                    Debug.Assert(w0 < 4 && w1 < 4 && w2 < 4 && w3 < 4);
                    int k = (w0 & 3) | ((w1 & 3) << 2) | ((w2 & 3) << 4) | ((w3 & 3) << 6);
                    s43 += rowSse[k];
                    uint rm = rowMax[k];
                    if (rm > m43) m43 = rm;
                }
            }

            sse34 = s34;
            max34 = m34;
            sse43 = s43;
            max43 = m43;
        }

        /// <summary>
        /// Evaluates 3x4 and 4x3 dequantized weight infill SSE and max delta for 3-bit or 4-bit weights using
        /// <paramref name="wtab"/> (<see cref="S_ASTC_W3_64"/> or <see cref="S_ASTC_W4_64"/>).
        /// C++: <c>bc7f::eval_block_deq64</c> (basisu_transcoder.cpp) | Rust: <c>eval_block_deq64</c>
        /// </summary>
        public static void EvalBlockDeq64(
            ReadOnlySpan<byte> weights16,
            ReadOnlySpan<byte> wtab,
            out uint sse34,
            out uint max34,
            out uint sse43,
            out uint max43)
        {
            if (weights16.Length < 16)
                throw new ArgumentException("weights16 must have length >= 16.", nameof(weights16));
            if (wtab.Length < 16)
                throw new ArgumentException("wtab must have length >= 16.", nameof(wtab));

            uint s34 = 0u, m34 = 0u, s43 = 0u, m43 = 0u;
            unchecked
            {
                for (int y = 0; y < 4; y++)
                {
                    int b = y << 2;
                    int p0 = weights16[b] & 15;
                    int p1 = weights16[b + 1] & 15;
                    int p2 = weights16[b + 2] & 15;
                    int p3 = weights16[b + 3] & 15;
                    int w0 = wtab[p0];
                    int w1 = wtab[(p1 + p2 + 1) >> 1];
                    int w2 = wtab[p3];
                    int d1 = ((5 * w0 + 11 * w1 + 8) >> 4) - wtab[p1];
                    if (d1 < 0) d1 = -d1;
                    int d2 = ((11 * w1 + 5 * w2 + 8) >> 4) - wtab[p2];
                    if (d2 < 0) d2 = -d2;
                    s34 += (uint)(d1 * d1 + d2 * d2);
                    uint mx = (uint)(d1 > d2 ? d1 : d2);
                    if (mx > m34) m34 = mx;
                }

                for (int x = 0; x < 4; x++)
                {
                    int p0 = weights16[x] & 15;
                    int p1 = weights16[x + 4] & 15;
                    int p2 = weights16[x + 8] & 15;
                    int p3 = weights16[x + 12] & 15;
                    int w0 = wtab[p0];
                    int w1 = wtab[(p1 + p2 + 1) >> 1];
                    int w2 = wtab[p3];
                    int d1 = ((5 * w0 + 11 * w1 + 8) >> 4) - wtab[p1];
                    if (d1 < 0) d1 = -d1;
                    int d2 = ((11 * w1 + 5 * w2 + 8) >> 4) - wtab[p2];
                    if (d2 < 0) d2 = -d2;
                    s43 += (uint)(d1 * d1 + d2 * d2);
                    uint mx = (uint)(d1 > d2 ? d1 : d2);
                    if (mx > m43) m43 = mx;
                }
            }

            sse34 = s34;
            max34 = m34;
            sse43 = s43;
            max43 = m43;
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static bool BcNoClamp(ColorRgba col)
        {
            int tr = col.R * 2 - col.B;
            int tg = col.G * 2 - col.B;
            return tr >= 0 && tr <= 255 && tg >= 0 && tg <= 255;
        }

        private static uint EpSseFor(
            sbyte[] errLut,
            ColorRgba ep0,
            ColorRgba ep1,
            int nc,
            uint ccs,
            bool useBcEst,
            int m00P0,
            int m11P0,
            int m01P0,
            int m00P1,
            int m11P1,
            int m01P1)
        {
            int s = 0;
            unchecked
            {
                for (int c = 0; c < nc; c++)
                {
                    int m00, m11, m01;
                    if ((uint)c == ccs)
                    {
                        m00 = m00P1;
                        m11 = m11P1;
                        m01 = m01P1;
                    }
                    else
                    {
                        m00 = m00P0;
                        m11 = m11P0;
                        m01 = m01P0;
                    }

                    int c0 = ep0[c];
                    int c1 = ep1[c];
                    int e0 = errLut[c0];
                    int e1 = errLut[c1];
                    if (useBcEst && c < 2)
                    {
                        int b0 = ep0.B + errLut[ep0.B];
                        int b1 = ep1.B + errLut[ep1.B];
                        int t0 = Endpoints.Clamp(2 * c0 - b0, 0, 255);
                        int t1 = Endpoints.Clamp(2 * c1 - b1, 0, 255);
                        e0 = ((t0 + errLut[t0] + b0) >> 1) - c0;
                        e1 = ((t1 + errLut[t1] + b1) >> 1) - c1;
                    }
                    int term = m00 * e0 * e0 + m11 * e1 * e1 + 2 * m01 * e0 * e1;
                    s += (term + 2048) >> 12;
                }
                return s > 0 ? (uint)s : 0u;
            }
        }

        /// <summary>
        /// Fast analytical Mode 4 4x4 dual-plane weight/endpoint precision selector (0 = Q4, 1 = Q5, 2 = Q6).
        /// C++: <c>bc7f::select_mode4_q_analytical</c> (basisu_transcoder.cpp) | Rust: <c>select_mode4_q_analytical</c>
        /// </summary>
        public static int SelectMode4QAnalytical(
            ReadOnlySpan<ColorRgba> endpoints,
            ReadOnlySpan<byte> weights,
            ReadOnlySpan<byte> aWeights,
            uint indexMode,
            uint ccs,
            bool opaqueAlpha)
        {
            if (endpoints.Length < 2)
                throw new ArgumentException("endpoints must have length >= 2.", nameof(endpoints));
            if (weights.Length < 16)
                throw new ArgumentException("weights must have length >= 16.", nameof(weights));
            if (aWeights.Length < 16)
                throw new ArgumentException("aWeights must have length >= 16.", nameof(aWeights));

            AstcTranscodeTables tabs = AstcTranscodeTablesHolder.Instance;
            int nc = opaqueAlpha ? 3 : 4;
            ReadOnlySpan<byte> pW3 = indexMode != 0u ? weights : aWeights;
            ReadOnlySpan<byte> pW2 = indexMode != 0u ? aWeights : weights;
            ColorRgba ep0 = endpoints[0];
            ColorRgba ep1 = endpoints[1];

            unchecked
            {
                uint span2P0 = 0u, span2P1 = 0u;
                for (int c = 0; c < nc; c++)
                {
                    uint d = AbsDiffU32(ep1[c], ep0[c]);
                    if ((uint)c == ccs)
                        span2P1 += d * d;
                    else
                        span2P0 += d * d;
                }
                uint span2_3 = indexMode != 0u ? span2P0 : span2P1;
                uint span2_2 = indexMode != 0u ? span2P1 : span2P0;

                uint wsse3Q4 = 0u, wsse3Q5 = 0u, wsse3Q6 = 0u, n2Mid = 0u;
                int m00P0 = 0, m11P0 = 0, m01P0 = 0;
                int m00P1 = 0, m11P1 = 0, m01P1 = 0;
                for (int i = 0; i < 16; i++)
                {
                    Debug.Assert(pW3[i] < 8 && pW2[i] < 4);
                    int w3 = pW3[i] & 7;
                    wsse3Q4 += S_ASTC_W3_ERR2_Q4[w3];
                    wsse3Q5 += S_ASTC_W3_ERR2_Q5[w3];
                    wsse3Q6 += S_ASTC_W3_ERR2_Q6[w3];
                    int w2 = pW2[i] & 3;
                    n2Mid += ((uint)(w2 + 1) >> 1) & 1u;

                    int v0 = indexMode != 0u ? S_ASTC_W3_64[w3] : S_ASTC_W2_64[w2];
                    int u0 = 64 - v0;
                    m00P0 += u0 * u0;
                    m11P0 += v0 * v0;
                    m01P0 += u0 * v0;

                    int v1 = indexMode != 0u ? S_ASTC_W2_64[w2] : S_ASTC_W3_64[w3];
                    int u1 = 64 - v1;
                    m00P1 += u1 * u1;
                    m11P1 += v1 * v1;
                    m01P1 += u1 * v1;
                }

                uint dwQ4 = (span2_3 * wsse3Q4) >> 12;
                uint dwQ5 = (span2_3 * wsse3Q5 + span2_2 * (n2Mid * 25u)) >> 12;
                uint dwQ6 = (span2_3 * wsse3Q6 + span2_2 * (n2Mid * 16u)) >> 12;

                bool useBcEst = BcNoClamp(ep0) && BcNoClamp(ep1);

                uint totQ4, totQ5, totQ6;
                if (opaqueAlpha)
                {
                    totQ4 = dwQ4 + EpSseFor(tabs.EpErr160, ep0, ep1, nc, ccs, useBcEst, m00P0, m11P0, m01P0, m00P1, m11P1, m01P1);
                    totQ5 = dwQ5 + EpSseFor(tabs.EpErr48, ep0, ep1, nc, ccs, useBcEst, m00P0, m11P0, m01P0, m00P1, m11P1, m01P1);
                    totQ6 = dwQ6 + EpSseFor(tabs.EpErr16, ep0, ep1, nc, ccs, useBcEst, m00P0, m11P0, m01P0, m00P1, m11P1, m01P1);
                }
                else
                {
                    totQ4 = dwQ4 + EpSseFor(tabs.EpErr48, ep0, ep1, nc, ccs, useBcEst, m00P0, m11P0, m01P0, m00P1, m11P1, m01P1);
                    totQ5 = dwQ5 + EpSseFor(tabs.EpErr16, ep0, ep1, nc, ccs, useBcEst, m00P0, m11P0, m01P0, m00P1, m11P1, m01P1);
                    totQ6 = dwQ6 + EpSseFor(tabs.EpErr8, ep0, ep1, nc, ccs, useBcEst, m00P0, m11P0, m01P0, m00P1, m11P1, m01P1);
                }

                if (totQ4 <= totQ5 && totQ4 <= totQ6)
                    return 0;
                if (totQ5 <= totQ6)
                    return 1;
                return 2;
            }
        }

        /// <summary>
        /// 16 weights -&gt; a 4x3 grid (rows 1 and 2 averaged, rounding up), each <c>^ invW</c>.
        /// C++: <c>bc7f::bc7_weights_4x4_to_4x3_avg_u</c> (basisu_transcoder.cpp) | Rust: <c>bc7_weights_4x4_to_4x3_avg_u</c>
        /// </summary>
        public static void Bc7Weights4x4To4x3AvgU(ReadOnlySpan<byte> s, Span<byte> d, byte invW)
        {
            if (s.Length < 16)
                throw new ArgumentException("s must have length >= 16.", nameof(s));
            if (d.Length < 12)
                throw new ArgumentException("d must have length >= 12.", nameof(d));

            unchecked
            {
                // Row 0
                d[0] = (byte)(s[0] ^ invW);
                d[1] = (byte)(s[1] ^ invW);
                d[2] = (byte)(s[2] ^ invW);
                d[3] = (byte)(s[3] ^ invW);

                // Row 1 (avg rows 1+2)
                d[4] = (byte)(((byte)(((uint)s[4] + (uint)s[8] + 1u) >> 1)) ^ invW);
                d[5] = (byte)(((byte)(((uint)s[5] + (uint)s[9] + 1u) >> 1)) ^ invW);
                d[6] = (byte)(((byte)(((uint)s[6] + (uint)s[10] + 1u) >> 1)) ^ invW);
                d[7] = (byte)(((byte)(((uint)s[7] + (uint)s[11] + 1u) >> 1)) ^ invW);

                // Row 2
                d[8] = (byte)(s[12] ^ invW);
                d[9] = (byte)(s[13] ^ invW);
                d[10] = (byte)(s[14] ^ invW);
                d[11] = (byte)(s[15] ^ invW);
            }
        }

        /// <summary>
        /// 16 weights -&gt; a 3x4 grid (columns 1 and 2 averaged, rounding up), each <c>^ invW</c>.
        /// C++: <c>bc7f::bc7_weights_4x4_to_3x4_avg_u</c> (basisu_transcoder.cpp) | Rust: <c>bc7_weights_4x4_to_3x4_avg_u</c>
        /// </summary>
        public static void Bc7Weights4x4To3x4AvgU(ReadOnlySpan<byte> s, Span<byte> d, byte invW)
        {
            if (s.Length < 16)
                throw new ArgumentException("s must have length >= 16.", nameof(s));
            if (d.Length < 12)
                throw new ArgumentException("d must have length >= 12.", nameof(d));

            unchecked
            {
                // Row 0
                d[0] = (byte)(s[0] ^ invW);
                d[1] = (byte)(((byte)(((uint)s[1] + (uint)s[2] + 1u) >> 1)) ^ invW);
                d[2] = (byte)(s[3] ^ invW);

                // Row 1
                d[3] = (byte)(s[4] ^ invW);
                d[4] = (byte)(((byte)(((uint)s[5] + (uint)s[6] + 1u) >> 1)) ^ invW);
                d[5] = (byte)(s[7] ^ invW);

                // Row 2
                d[6] = (byte)(s[8] ^ invW);
                d[7] = (byte)(((byte)(((uint)s[9] + (uint)s[10] + 1u) >> 1)) ^ invW);
                d[8] = (byte)(s[11] ^ invW);

                // Row 3
                d[9] = (byte)(s[12] ^ invW);
                d[10] = (byte)(((byte)(((uint)s[13] + (uint)s[14] + 1u) >> 1)) ^ invW);
                d[11] = (byte)(s[15] ^ invW);
            }
        }

        /// <summary>
        /// Makes <paramref name="logBlk"/> an LDR void-extent block of the 8-bit color (each channel replicated
        /// to 16 bits: <c>(ushort)(c | (c &lt;&lt; 8))</c>).
        /// C++: <c>bc7f::set_solid</c> (basisu_transcoder.cpp) | Rust: <c>bc7f_astc::set_solid</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static void SetSolid(LogAstcBlock logBlk, uint r, uint g, uint b, uint a)
        {
            logBlk.SolidColorFlagLdr = true;
            unchecked
            {
                logBlk.SolidColor[0] = (ushort)(r | (r << 8));
                logBlk.SolidColor[1] = (ushort)(g | (g << 8));
                logBlk.SolidColor[2] = (ushort)(b | (b << 8));
                logBlk.SolidColor[3] = (ushort)(a | (a << 8));
            }
        }

        // ---------------------------------------------------------------------
        // Endpoint encoders & weight mapper (basisu_transcoder.cpp)

        /// <summary>
        /// Encodes the endpoint pair <c>src[0]</c> (low), <c>src[1]</c> (high) as CEM 8 (RGB direct) or 12 (RGBA direct)
        /// ISE values into <paramref name="dst"/>, with blue contraction unless it clamps (or makes no difference);
        /// returns <c>true</c> if the weights must be inverted.
        /// C++: <c>bc7f::cem_encode_bc</c> (basisu_transcoder.cpp) | Rust: <c>bc7f_astc::cem_encode_bc</c>
        /// </summary>
        public static bool CemEncodeBc(
            uint cem,
            Span<byte> dst,
            ReadOnlySpan<ColorRgba> src,
            uint endpointIseRange,
            ReadOnlySpan<byte> endpointToIse,
            ReadOnlySpan<byte> endpointFromIse)
        {
            Debug.Assert(cem == 8u || cem == 12u);
            Debug.Assert(endpointIseRange < AstcConstants.BISE_256_LEVELS);
            int needed = cem == 12u ? 8 : 6;
            if (dst.Length < needed || src.Length < 2 || endpointToIse.Length < 256 || endpointFromIse.Length < 256)
            {
                Debug.Assert(false, "CemEncodeBc: dst, src, or table too short");
                return false;
            }

            ColorRgba l = src[0];
            int encLb = endpointFromIse[endpointToIse[l.B]];

            ColorRgba h = src[1];
            int encHb = endpointFromIse[endpointToIse[h.B]];

            bool didClamp = false;
            ColorRgba encL = XuastcEndpoints.BlueContractEnc(l, ref didClamp, encLb);
            ColorRgba encH = XuastcEndpoints.BlueContractEnc(h, ref didClamp, encHb);

            bool desiredBc = true;
            if (didClamp)
            {
                desiredBc = false;
                encL = l;
                encH = h;
            }

            dst[0] = endpointToIse[encL.R];
            dst[1] = endpointToIse[encH.R];
            dst[2] = endpointToIse[encL.G];
            dst[3] = endpointToIse[encH.G];
            dst[4] = endpointToIse[encL.B];
            dst[5] = endpointToIse[encH.B];

            if (cem == 12u)
            {
                dst[6] = endpointToIse[encL.A];
                dst[7] = endpointToIse[encH.A];
            }

            uint rgbSum0 = (uint)endpointFromIse[dst[0]] + (uint)endpointFromIse[dst[2]] + (uint)endpointFromIse[dst[4]];
            uint rgbSum1 = (uint)endpointFromIse[dst[1]] + (uint)endpointFromIse[dst[3]] + (uint)endpointFromIse[dst[5]];

            bool invertWeights = false;
            bool actualBc = rgbSum1 < rgbSum0;

            if (actualBc != desiredBc)
            {
                if (desiredBc && rgbSum0 == rgbSum1)
                {
                    // just disable BC, swapping will make no difference
                    dst[0] = endpointToIse[l.R];
                    dst[1] = endpointToIse[h.R];
                    dst[2] = endpointToIse[l.G];
                    dst[3] = endpointToIse[h.G];
                    dst[4] = endpointToIse[l.B];
                    dst[5] = endpointToIse[h.B];

                    rgbSum0 = (uint)endpointFromIse[dst[0]] + (uint)endpointFromIse[dst[2]] + (uint)endpointFromIse[dst[4]];
                    rgbSum1 = (uint)endpointFromIse[dst[1]] + (uint)endpointFromIse[dst[3]] + (uint)endpointFromIse[dst[5]];

                    if (rgbSum1 < rgbSum0)
                    {
                        invertWeights = true;
                        Swap(dst, 0, 1);
                        Swap(dst, 2, 3);
                        Swap(dst, 4, 5);
                        if (cem == 12u)
                            Swap(dst, 6, 7);
                    }

                    desiredBc = false;
                }
                else
                {
                    Swap(dst, 0, 1);
                    Swap(dst, 2, 3);
                    Swap(dst, 4, 5);
                    if (cem == 12u)
                        Swap(dst, 6, 7);

                    // if desiredBc=true there's a double endpoint swap here now, so no inversion
                    if (!desiredBc)
                        invertWeights = true;
                }
            }
            else if (desiredBc)
            {
                invertWeights = true;
            }

            Debug.Assert(Endpoints.UsedBlueContraction(cem, dst, endpointIseRange) == desiredBc);

            return invertWeights;
        }

        /// <summary>
        /// Encodes the endpoint pair <c>src[0]</c>, <c>src[1]</c> as CEM 8 / 12 ISE values into <paramref name="dst"/>
        /// without blue contraction (swapping the endpoints if their sums would trigger it); returns <c>true</c> if
        /// the weights must be inverted.
        /// C++: <c>bc7f::cem_encode_no_bc</c> (basisu_transcoder.cpp) | Rust: <c>bc7f_astc::cem_encode_no_bc</c>
        /// </summary>
        public static bool CemEncodeNoBc(
            uint cem,
            Span<byte> dst,
            ReadOnlySpan<ColorRgba> src,
            uint endpointIseRange,
            ReadOnlySpan<byte> endpointToIse,
            ReadOnlySpan<byte> endpointFromIse)
        {
            Debug.Assert(cem == 8u || cem == 12u);
            int needed = cem == 12u ? 8 : 6;
            if (dst.Length < needed || src.Length < 2 || endpointToIse.Length < 256 || endpointFromIse.Length < 256)
            {
                Debug.Assert(false, "CemEncodeNoBc: dst, src, or table too short");
                return false;
            }

            ColorRgba l = src[0];
            ColorRgba h = src[1];

            dst[0] = endpointToIse[l.R];
            dst[1] = endpointToIse[h.R];
            dst[2] = endpointToIse[l.G];
            dst[3] = endpointToIse[h.G];
            dst[4] = endpointToIse[l.B];
            dst[5] = endpointToIse[h.B];

            if (cem == 12u)
            {
                dst[6] = endpointToIse[l.A];
                dst[7] = endpointToIse[h.A];
            }

            uint rgbSum0 = (uint)endpointFromIse[dst[0]] + (uint)endpointFromIse[dst[2]] + (uint)endpointFromIse[dst[4]];
            uint rgbSum1 = (uint)endpointFromIse[dst[1]] + (uint)endpointFromIse[dst[3]] + (uint)endpointFromIse[dst[5]];

            bool invertWeights = false;
            if (rgbSum1 < rgbSum0)
            {
                Swap(dst, 0, 1);
                Swap(dst, 2, 3);
                Swap(dst, 4, 5);
                if (cem == 12u)
                    Swap(dst, 6, 7);
                invertWeights = true;
            }

            Debug.Assert(Endpoints.UsedBlueContraction(cem, dst, endpointIseRange) == false);

            return invertWeights;
        }

        /// <summary>
        /// For a 4x4 block with 1-3 subsets of one CEM, projects each pixel's RGB onto its subset's decoded endpoint
        /// line and quantizes it to the block's weight range (16 ISE symbols, raster order).
        /// C++: <c>bc7f::map_astc_block_weights_rgb</c> (basisu_transcoder.cpp) | Rust: <c>bc7f_astc::map_astc_block_weights_rgb</c>
        /// </summary>
        public static void MapAstcBlockWeightsRgb(
            ReadOnlySpan<ColorRgba> pixels,
            Span<byte> weights,
            LogAstcBlock logBlk,
            ReadOnlySpan<byte> endpointFromIse)
        {
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16.", nameof(pixels));
            if (weights.Length < 16)
                throw new ArgumentException("weights must have length >= 16.", nameof(weights));
            if (endpointFromIse.Length < 256)
                throw new ArgumentException("endpointFromIse must have length >= 256.", nameof(endpointFromIse));

            uint numSubsets = logBlk.NumPartitions;
            uint cemIndex = logBlk.ColorEndpointModes[0];
            Debug.Assert(numSubsets >= 1u && numSubsets <= 3u);

            Span<int> dr = stackalloc int[4];
            Span<int> dg = stackalloc int[4];
            Span<int> db = stackalloc int[4];
            Span<int> sofs = stackalloc int[4];
            Span<float> f = stackalloc float[4];

            uint numValsPerEndpoint = AstcConstants.GetNumCemValues(cemIndex);
            uint totalEndpointValsU = unchecked(numValsPerEndpoint * numSubsets);
            Debug.Assert(totalEndpointValsU <= AstcConstants.MAX_ENDPOINT_VALS);
            int totalEndpointVals = (int)(totalEndpointValsU < AstcConstants.MAX_ENDPOINT_VALS
                ? totalEndpointValsU
                : AstcConstants.MAX_ENDPOINT_VALS);

            Span<byte> dequantEndpoints = stackalloc byte[(int)AstcConstants.MAX_ENDPOINT_VALS];
            byte[] blkEndpoints = logBlk.Endpoints;
            for (int i = 0; i < totalEndpointVals; i++)
                dequantEndpoints[i] = endpointFromIse[blkEndpoints[i]];

            Span<int> de = stackalloc int[8];
            int subsetLimit = (int)(numSubsets < 3u ? numSubsets : 3u);
            unchecked
            {
                for (int s = 0; s < subsetLimit; s++)
                {
                    Debug.Assert(logBlk.ColorEndpointModes[s] == cemIndex);
                    int start = s * (int)numValsPerEndpoint;
                    if (start > (int)AstcConstants.MAX_ENDPOINT_VALS)
                        start = (int)AstcConstants.MAX_ENDPOINT_VALS;
                    _ = Endpoints.DecodeEndpoint(cemIndex, de, dequantEndpoints.Slice(start));

                    dr[s] = de[1] - de[0];
                    dg[s] = de[3] - de[2];
                    db[s] = de[5] - de[4];

                    // Explicit binary32 math
                    f[s] = (float)(64.0f / ((float)((float)(dr[s] * dr[s] + dg[s] * dg[s] + db[s] * db[s]) + 0.00000125f)));
                    sofs[s] = -(de[0] * dr[s] + de[2] * dg[s] + de[4] * db[s]);
                }

                byte[] weightTab = GetWeightValToIse(logBlk.WeightIseRange);
                uint partId = logBlk.PartitionId;

                for (uint i = 0u; i < 16u; i++)
                {
                    int subset = (Partition.GetPrecomputedTexelPartition(4u, 4u, partId, i & 3u, i >> 2, numSubsets) ?? 0) & 3;
                    ColorRgba px = pixels[(int)i];
                    int dot = (int)px.R * dr[subset] + (int)px.G * dg[subset] + (int)px.B * db[subset] + sofs[subset];
                    int sel = DetOps.F32ToI32Sat((float)((float)((float)dot * f[subset]) + 0.5f));
                    if (sel < 0)
                        sel = 0;
                    else if (sel > 64)
                        sel = 64;
                    weights[(int)i] = weightTab[sel];
                }
            }
        }

        // ---------------------------------------------------------------------
        // Latent BC7 -> ASTC mode transcoders (basisu_transcoder.cpp)

        /// <summary>
        /// 3-subset ASTC body for BC7 modes 0 and 2 (base+scale, base+offset or RGB direct, 4x4 or exact-infill 4x3 / 3x4).
        /// C++: <c>bc7f::fast_pack_astc_3subsets_body</c> (basisu_transcoder.cpp) | Rust: <c>fast_pack_astc_3subsets_body</c>
        /// </summary>
        public static bool FastPackAstc3SubsetsBody(
            LogAstcBlock logBlk,
            uint commonIdx,
            ReadOnlySpan<ColorRgba> endpoints,
            ReadOnlySpan<ColorRgba> pixels)
        {
            if (endpoints.Length < 6)
                throw new ArgumentException("endpoints must have length >= 6.", nameof(endpoints));
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16.", nameof(pixels));

            AstcBc7CommonPartition3Desc commonDesc = Bc7Tables.G_ASTC_BC7_COMMON_PARTITIONS3[(int)commonIdx];
            logBlk.PartitionId = commonDesc.Astc;
            ReadOnlySpan<byte> subsetPerm = Bc7Tables.GetAstcToBc7PartitionIndexPermTable(commonDesc.AstcToBc7Perm);

            logBlk.NumPartitions = 3;

            bool usedBaseScale = true;
            logBlk.ColorEndpointModes[0] = (byte)AstcConstants.CEM_LDR_RGB_BASE_SCALE;
            logBlk.ColorEndpointModes[1] = (byte)AstcConstants.CEM_LDR_RGB_BASE_SCALE;
            logBlk.ColorEndpointModes[2] = (byte)AstcConstants.CEM_LDR_RGB_BASE_SCALE;

            EndpointTab tab256 = GetEndpointTab(AstcConstants.BISE_256_LEVELS);
            Span<byte> srcEndpoints = stackalloc byte[6];
            Span<byte> dequantEndpoints4 = stackalloc byte[4];
            Span<int> de = stackalloc int[8];
            Span<byte> tempWeights = stackalloc byte[16];

            unchecked
            {
                for (uint pass = 0u; pass < 2u; pass++)
                {
                    if (pass == 0u)
                    {
                        logBlk.EndpointIseRange = (byte)AstcConstants.BISE_32_LEVELS;
                        logBlk.WeightIseRange = (byte)AstcConstants.BISE_8_LEVELS;
                    }
                    else
                    {
                        logBlk.EndpointIseRange = (byte)AstcConstants.BISE_40_LEVELS;
                        logBlk.WeightIseRange = (byte)AstcConstants.BISE_4_LEVELS;
                    }

                    byte[] endpointFromIse = GetEndpointTab(logBlk.EndpointIseRange).IseToVal;
                    usedBaseScale = true;

                    for (int astcSubset = 0; astcSubset < 3; astcSubset++)
                    {
                        int bc7Subset = subsetPerm[astcSubset];
                        CemEncodeNoBc(
                            AstcConstants.CEM_LDR_RGB_DIRECT,
                            srcEndpoints,
                            endpoints.Slice(bc7Subset * 2),
                            AstcConstants.BISE_256_LEVELS,
                            tab256.ValToIse,
                            tab256.IseToVal);

                        bool bcClamped = false;
                        bool baseOfsClamped = false;
                        uint range = logBlk.EndpointIseRange;
                        if (!XuastcEndpoints.ConvertEndpointsAcrossCemsFlags(
                                AstcConstants.CEM_LDR_RGB_DIRECT,
                                AstcConstants.BISE_256_LEVELS,
                                srcEndpoints,
                                AstcConstants.CEM_LDR_RGB_BASE_SCALE,
                                range,
                                logBlk.Endpoints.AsSpan(astcSubset * 4),
                                true,
                                false,
                                true,
                                ref bcClamped,
                                ref baseOfsClamped))
                        {
                            usedBaseScale = false;
                            break;
                        }

                        int lIdx = bc7Subset * 2;
                        int hIdx = lIdx + 1;
                        ColorRgba epL = endpoints[lIdx];
                        ColorRgba epH = endpoints[hIdx];
                        int sumL = epL.R + epL.G + epL.B;
                        int sumH = epH.R + epH.G + epH.B;
                        ColorRgba pl = sumL > sumH ? epH : epL;

                        int epBase = astcSubset * 4;
                        for (int i = 0; i < 4; i++)
                            dequantEndpoints4[i] = endpointFromIse[logBlk.Endpoints[epBase + i]];

                        _ = Endpoints.DecodeEndpoint(AstcConstants.CEM_LDR_RGB_BASE_SCALE, de, dequantEndpoints4);

                        int dr = pl.R - de[0];
                        int dg = pl.G - de[2];
                        int db = pl.B - de[4];
                        int dist2 = dr * dr + dg * dg + db * db;
                        if (dist2 > 256 * 3)
                        {
                            usedBaseScale = false;
                            break;
                        }
                    }

                    if (!usedBaseScale)
                        break;

                    MapAstcBlockWeightsRgb(pixels, tempWeights, logBlk, endpointFromIse);
                    if (pass != 0u)
                    {
                        tempWeights.CopyTo(logBlk.Weights);
                    }
                    else
                    {
                        AstcWeightGrid2d gridRes = ChooseAstcWeightGrid4x4Block(tempWeights, 0u);
                        if (gridRes >= AstcWeightGrid2d.Grid4x3)
                        {
                            if (gridRes == AstcWeightGrid2d.Grid3x4)
                            {
                                logBlk.GridWidth = 3;
                                Bc7Weights4x4To3x4AvgU(tempWeights, logBlk.Weights, 0);
                                break;
                            }
                            Debug.Assert(gridRes == AstcWeightGrid2d.Grid4x3);
                            logBlk.GridHeight = 3;
                            Bc7Weights4x4To4x3AvgU(tempWeights, logBlk.Weights, 0);
                            break;
                        }
                    }
                }

                if (!usedBaseScale)
                {
                    bool usedBaseOfs = true;

                    // try base+ofs 3x4 or 4x3
                    {
                        logBlk.ColorEndpointModes[0] = (byte)AstcConstants.CEM_LDR_RGB_BASE_PLUS_OFFSET;
                        logBlk.ColorEndpointModes[1] = (byte)AstcConstants.CEM_LDR_RGB_BASE_PLUS_OFFSET;
                        logBlk.ColorEndpointModes[2] = (byte)AstcConstants.CEM_LDR_RGB_BASE_PLUS_OFFSET;

                        logBlk.EndpointIseRange = (byte)AstcConstants.BISE_16_LEVELS;
                        logBlk.WeightIseRange = (byte)AstcConstants.BISE_4_LEVELS;

                        byte[] endpointFromIse = GetEndpointTab(logBlk.EndpointIseRange).IseToVal;

                        for (int astcSubset = 0; astcSubset < 3; astcSubset++)
                        {
                            int bc7Subset = subsetPerm[astcSubset];
                            CemEncodeNoBc(
                                AstcConstants.CEM_LDR_RGB_DIRECT,
                                srcEndpoints,
                                endpoints.Slice(bc7Subset * 2),
                                AstcConstants.BISE_256_LEVELS,
                                tab256.ValToIse,
                                tab256.IseToVal);

                            bool bcClamped = false;
                            bool baseOfsClamped = false;
                            uint range = logBlk.EndpointIseRange;
                            if (!XuastcEndpoints.ConvertEndpointsAcrossCemsFlags(
                                    AstcConstants.CEM_LDR_RGB_DIRECT,
                                    AstcConstants.BISE_256_LEVELS,
                                    srcEndpoints,
                                    AstcConstants.CEM_LDR_RGB_BASE_PLUS_OFFSET,
                                    range,
                                    logBlk.Endpoints.AsSpan(astcSubset * 6),
                                    true,
                                    true,
                                    true,
                                    ref bcClamped,
                                    ref baseOfsClamped))
                            {
                                baseOfsClamped = true;
                            }

                            if (baseOfsClamped)
                            {
                                usedBaseOfs = false;
                                break;
                            }
                        }

                        if (usedBaseOfs)
                            MapAstcBlockWeightsRgb(pixels, tempWeights, logBlk, endpointFromIse);
                    }

                    if (!usedBaseOfs)
                    {
                        // try rgb direct 3x4 or 4x3
                        logBlk.ColorEndpointModes[0] = (byte)AstcConstants.CEM_LDR_RGB_DIRECT;
                        logBlk.ColorEndpointModes[1] = (byte)AstcConstants.CEM_LDR_RGB_DIRECT;
                        logBlk.ColorEndpointModes[2] = (byte)AstcConstants.CEM_LDR_RGB_DIRECT;

                        logBlk.EndpointIseRange = (byte)AstcConstants.BISE_16_LEVELS;
                        logBlk.WeightIseRange = (byte)AstcConstants.BISE_4_LEVELS;

                        uint range = logBlk.EndpointIseRange;
                        EndpointTab tab = GetEndpointTab(range);

                        for (int astcSubset = 0; astcSubset < 3; astcSubset++)
                        {
                            int bc7Subset = subsetPerm[astcSubset];
                            CemEncodeBc(
                                AstcConstants.CEM_LDR_RGB_DIRECT,
                                logBlk.Endpoints.AsSpan(astcSubset * 6),
                                endpoints.Slice(bc7Subset * 2),
                                range,
                                tab.ValToIse,
                                tab.IseToVal);
                        }

                        MapAstcBlockWeightsRgb(pixels, tempWeights, logBlk, tab.IseToVal);
                    }

                    AstcWeightGrid2d gridRes = ChooseAstcWeightGrid4x4Block(tempWeights, 0u);
                    if (gridRes >= AstcWeightGrid2d.Grid4x3)
                    {
                        if (gridRes == AstcWeightGrid2d.Grid3x4)
                        {
                            logBlk.GridWidth = 3;
                            Bc7Weights4x4To3x4AvgU(tempWeights, logBlk.Weights, 0);
                        }
                        else
                        {
                            Debug.Assert(gridRes == AstcWeightGrid2d.Grid4x3);
                            logBlk.GridHeight = 3;
                            Bc7Weights4x4To4x3AvgU(tempWeights, logBlk.Weights, 0);
                        }
                    }
                    else
                    {
                        // use 4x4
                        usedBaseOfs = true;

                        {
                            logBlk.ColorEndpointModes[0] = (byte)AstcConstants.CEM_LDR_RGB_BASE_PLUS_OFFSET;
                            logBlk.ColorEndpointModes[1] = (byte)AstcConstants.CEM_LDR_RGB_BASE_PLUS_OFFSET;
                            logBlk.ColorEndpointModes[2] = (byte)AstcConstants.CEM_LDR_RGB_BASE_PLUS_OFFSET;

                            logBlk.EndpointIseRange = (byte)AstcConstants.BISE_12_LEVELS;
                            logBlk.WeightIseRange = (byte)AstcConstants.BISE_4_LEVELS;

                            byte[] endpointFromIse = GetEndpointTab(logBlk.EndpointIseRange).IseToVal;

                            for (int astcSubset = 0; astcSubset < 3; astcSubset++)
                            {
                                int bc7Subset = subsetPerm[astcSubset];
                                CemEncodeNoBc(
                                    AstcConstants.CEM_LDR_RGB_DIRECT,
                                    srcEndpoints,
                                    endpoints.Slice(bc7Subset * 2),
                                    AstcConstants.BISE_256_LEVELS,
                                    tab256.ValToIse,
                                    tab256.IseToVal);

                                bool bcClamped = false;
                                bool baseOfsClamped = false;
                                uint range = logBlk.EndpointIseRange;
                                if (!XuastcEndpoints.ConvertEndpointsAcrossCemsFlags(
                                        AstcConstants.CEM_LDR_RGB_DIRECT,
                                        AstcConstants.BISE_256_LEVELS,
                                        srcEndpoints,
                                        AstcConstants.CEM_LDR_RGB_BASE_PLUS_OFFSET,
                                        range,
                                        logBlk.Endpoints.AsSpan(astcSubset * 6),
                                        true,
                                        true,
                                        true,
                                        ref bcClamped,
                                        ref baseOfsClamped))
                                {
                                    baseOfsClamped = true;
                                }

                                if (baseOfsClamped)
                                {
                                    usedBaseOfs = false;
                                    break;
                                }
                            }

                            if (usedBaseOfs)
                            {
                                MapAstcBlockWeightsRgb(pixels, tempWeights, logBlk, endpointFromIse);
                                tempWeights.CopyTo(logBlk.Weights);
                            }
                        }

                        if (!usedBaseOfs)
                        {
                            logBlk.ColorEndpointModes[0] = (byte)AstcConstants.CEM_LDR_RGB_DIRECT;
                            logBlk.ColorEndpointModes[1] = (byte)AstcConstants.CEM_LDR_RGB_DIRECT;
                            logBlk.ColorEndpointModes[2] = (byte)AstcConstants.CEM_LDR_RGB_DIRECT;

                            logBlk.EndpointIseRange = (byte)AstcConstants.BISE_12_LEVELS;
                            logBlk.WeightIseRange = (byte)AstcConstants.BISE_4_LEVELS;

                            uint range = logBlk.EndpointIseRange;
                            EndpointTab tab = GetEndpointTab(range);

                            for (int astcSubset = 0; astcSubset < 3; astcSubset++)
                            {
                                int bc7Subset = subsetPerm[astcSubset];
                                CemEncodeBc(
                                    AstcConstants.CEM_LDR_RGB_DIRECT,
                                    logBlk.Endpoints.AsSpan(astcSubset * 6),
                                    endpoints.Slice(bc7Subset * 2),
                                    range,
                                    tab.ValToIse,
                                    tab.IseToVal);
                            }

                            MapAstcBlockWeightsRgb(pixels, tempWeights, logBlk, tab.IseToVal);
                            tempWeights.CopyTo(logBlk.Weights);
                        }
                    }
                }
            }

            return true;
        }

        /// <summary>
        /// BC7 mode 0 / 2 (3 subsets) -&gt; 3-subset ASTC block. Returns <c>false</c> (setting
        /// <see cref="LogAstcBlock.ErrorFlag"/>) if the BC7 pattern has no ASTC equivalent.
        /// C++: <c>bc7f::fast_pack_astc_3subsets</c> (basisu_transcoder.cpp) | Rust: <c>fast_pack_astc_3subsets</c>
        /// </summary>
        public static bool FastPackAstc3Subsets(
            uint mode,
            LogAstcBlock logBlk,
            in Bc7Block bc7Block,
            ReadOnlySpan<ColorRgba> pixels,
            bool hasPixels)
        {
            if (hasPixels && pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16.", nameof(pixels));

            const int ENDPOINTS = 6;
            const int COMPS = 3;
            uint endpointBits = mode == 0u ? 4u : 5u;
            uint pbitsN = mode == 0u ? 6u : 0u;

            uint bitOffset = unchecked(mode + 1u);
            uint part = Bc7u.ReadBits32(in bc7Block, ref bitOffset, mode == 0u ? 4u : 6u);

            uint r = 0u;
            while (r < Bc7Tables.TOTAL_ASTC_BC7_COMMON_PARTITIONS3)
            {
                if (Bc7Tables.G_ASTC_BC7_COMMON_PARTITIONS3[(int)r].Bc7 == part)
                    break;
                r++;
            }

            if (r == Bc7Tables.TOTAL_ASTC_BC7_COMMON_PARTITIONS3)
            {
                logBlk.ErrorFlag = true;
                return false;
            }

            Span<ColorRgba> blockTexels = stackalloc ColorRgba[16];
            if (!hasPixels)
            {
                if (!Bc7u.UnpackBc7(in bc7Block, blockTexels))
                    return false;
            }

            Span<byte> epRaw = stackalloc byte[ENDPOINTS * 4];
            for (int c = 0; c < COMPS; c++)
            {
                for (int e = 0; e < ENDPOINTS; e++)
                    epRaw[e * 4 + c] = (byte)Bc7u.ReadBits32(in bc7Block, ref bitOffset, endpointBits);
            }

            Span<uint> pbits = stackalloc uint[6];
            for (int p = 0; p < (int)pbitsN; p++)
                pbits[p] = Bc7u.ReadBits32(in bc7Block, ref bitOffset, 1u);

            Span<ColorRgba> endpoints = stackalloc ColorRgba[ENDPOINTS];
            for (int e = 0; e < ENDPOINTS; e++)
            {
                int o = e * 4;
                byte cr, cg, cb;
                if (pbitsN != 0u)
                {
                    uint pb = pbits[e];
                    cr = (byte)Bc7u.Bc7DequantPbit(epRaw[o], pb, endpointBits);
                    cg = (byte)Bc7u.Bc7DequantPbit(epRaw[o + 1], pb, endpointBits);
                    cb = (byte)Bc7u.Bc7DequantPbit(epRaw[o + 2], pb, endpointBits);
                }
                else
                {
                    cr = (byte)Bc7u.Bc7Dequant(epRaw[o], endpointBits);
                    cg = (byte)Bc7u.Bc7Dequant(epRaw[o + 1], endpointBits);
                    cb = (byte)Bc7u.Bc7Dequant(epRaw[o + 2], endpointBits);
                }
                endpoints[e] = new ColorRgba(cr, cg, cb, 255);
            }

            return FastPackAstc3SubsetsBody(logBlk, r, endpoints, hasPixels ? pixels : blockTexels);
        }

        /// <summary>
        /// 2-subset RGB ASTC body for BC7 modes 1 and 3 (exact-infill RGB direct 4x3 / 3x4, else base+offset or RGB direct 4x4).
        /// C++: <c>bc7f::fast_pack_astc_2subsets_body</c> (basisu_transcoder.cpp) | Rust: <c>fast_pack_astc_2subsets_body</c>
        /// </summary>
        public static bool FastPackAstc2SubsetsBody(
            uint mode,
            LogAstcBlock logBlk,
            uint commonIdx,
            ReadOnlySpan<ColorRgba> endpoints,
            ReadOnlySpan<ColorRgba> pixels)
        {
            if (endpoints.Length < 4)
                throw new ArgumentException("endpoints must have length >= 4.", nameof(endpoints));
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16.", nameof(pixels));

            uint weightBits = mode == 1u ? 3u : 2u;
            AstcBc7CommonPartition2Desc commonDesc = Bc7Tables.G_ASTC_BC7_COMMON_PARTITIONS2[(int)commonIdx];
            logBlk.PartitionId = commonDesc.Astc;
            bool invertSubsetsFlag = commonDesc.Invert;

            logBlk.NumPartitions = 2;
            logBlk.ColorEndpointModes[0] = (byte)AstcConstants.CEM_LDR_RGB_DIRECT;
            logBlk.ColorEndpointModes[1] = (byte)AstcConstants.CEM_LDR_RGB_DIRECT;

            Span<byte> tempWeights = stackalloc byte[16];

            {
                if (weightBits == 2u)
                {
                    logBlk.EndpointIseRange = (byte)AstcConstants.BISE_64_LEVELS;
                    logBlk.WeightIseRange = (byte)AstcConstants.BISE_4_LEVELS;
                }
                else
                {
                    logBlk.EndpointIseRange = (byte)AstcConstants.BISE_32_LEVELS;
                    logBlk.WeightIseRange = (byte)AstcConstants.BISE_8_LEVELS;
                }

                uint range0 = logBlk.EndpointIseRange;
                EndpointTab tab0 = GetEndpointTab(range0);

                CemEncodeBc(
                    AstcConstants.CEM_LDR_RGB_DIRECT,
                    logBlk.Endpoints.AsSpan(0),
                    endpoints,
                    range0,
                    tab0.ValToIse,
                    tab0.IseToVal);
                CemEncodeBc(
                    AstcConstants.CEM_LDR_RGB_DIRECT,
                    logBlk.Endpoints.AsSpan(6),
                    endpoints.Slice(2),
                    range0,
                    tab0.ValToIse,
                    tab0.IseToVal);

                if (invertSubsetsFlag)
                {
                    for (int i = 0; i < 6; i++)
                        Swap(logBlk.Endpoints, i, i + 6);
                }

                MapAstcBlockWeightsRgb(pixels, tempWeights, logBlk, tab0.IseToVal);

                AstcWeightGrid2d gridRes = ChooseAstcWeightGrid4x4Block(tempWeights, 0u);
                if (gridRes >= AstcWeightGrid2d.Grid4x3)
                {
                    if (gridRes == AstcWeightGrid2d.Grid3x4)
                    {
                        logBlk.GridWidth = 3;
                        Bc7Weights4x4To3x4AvgU(tempWeights, logBlk.Weights, 0);
                    }
                    else
                    {
                        Debug.Assert(gridRes == AstcWeightGrid2d.Grid4x3);
                        logBlk.GridHeight = 3;
                        Bc7Weights4x4To4x3AvgU(tempWeights, logBlk.Weights, 0);
                    }
                    return true;
                }
            }

            // rgb direct 4x4
            if (weightBits == 2u)
            {
                logBlk.EndpointIseRange = (byte)AstcConstants.BISE_40_LEVELS;
                logBlk.WeightIseRange = (byte)AstcConstants.BISE_4_LEVELS;
            }
            else
            {
                logBlk.EndpointIseRange = (byte)AstcConstants.BISE_32_LEVELS;
                logBlk.WeightIseRange = (byte)AstcConstants.BISE_5_LEVELS;
            }

            uint range = logBlk.EndpointIseRange;
            EndpointTab tab = GetEndpointTab(range);
            EndpointTab tab256 = GetEndpointTab(AstcConstants.BISE_256_LEVELS);
            Span<byte> srcEndpoints = stackalloc byte[6];

            bool useBaseOfs = true;
            for (int astcSubset = 0; astcSubset < 2; astcSubset++)
            {
                CemEncodeNoBc(
                    AstcConstants.CEM_LDR_RGB_DIRECT,
                    srcEndpoints,
                    endpoints.Slice(astcSubset * 2),
                    AstcConstants.BISE_256_LEVELS,
                    tab256.ValToIse,
                    tab256.IseToVal);

                bool bcClamped = false;
                bool baseOfsClamped = false;
                if (!XuastcEndpoints.ConvertEndpointsAcrossCemsFlags(
                        AstcConstants.CEM_LDR_RGB_DIRECT,
                        AstcConstants.BISE_256_LEVELS,
                        srcEndpoints,
                        AstcConstants.CEM_LDR_RGB_BASE_PLUS_OFFSET,
                        range,
                        logBlk.Endpoints.AsSpan(astcSubset * 6),
                        true,
                        true,
                        true,
                        ref bcClamped,
                        ref baseOfsClamped))
                {
                    baseOfsClamped = true;
                }

                if (baseOfsClamped)
                {
                    useBaseOfs = false;
                    break;
                }
            }

            if (useBaseOfs)
            {
                logBlk.ColorEndpointModes[0] = (byte)AstcConstants.CEM_LDR_RGB_BASE_PLUS_OFFSET;
                logBlk.ColorEndpointModes[1] = (byte)AstcConstants.CEM_LDR_RGB_BASE_PLUS_OFFSET;
            }
            else
            {
                Debug.Assert(logBlk.ColorEndpointModes[0] == AstcConstants.CEM_LDR_RGB_DIRECT);
                Debug.Assert(logBlk.ColorEndpointModes[1] == AstcConstants.CEM_LDR_RGB_DIRECT);

                CemEncodeBc(
                    AstcConstants.CEM_LDR_RGB_DIRECT,
                    logBlk.Endpoints.AsSpan(0),
                    endpoints,
                    range,
                    tab.ValToIse,
                    tab.IseToVal);
                CemEncodeBc(
                    AstcConstants.CEM_LDR_RGB_DIRECT,
                    logBlk.Endpoints.AsSpan(6),
                    endpoints.Slice(2),
                    range,
                    tab.ValToIse,
                    tab.IseToVal);
            }

            if (invertSubsetsFlag)
            {
                for (int i = 0; i < 6; i++)
                    Swap(logBlk.Endpoints, i, i + 6);
            }

            MapAstcBlockWeightsRgb(pixels, tempWeights, logBlk, tab.IseToVal);
            tempWeights.CopyTo(logBlk.Weights);
            return true;
        }

        /// <summary>
        /// BC7 mode 1 / 3 (2 subsets, RGB) -&gt; 2-subset ASTC block. Returns <c>false</c> (setting
        /// <see cref="LogAstcBlock.ErrorFlag"/>) if the BC7 pattern has no ASTC equivalent.
        /// C++: <c>bc7f::fast_pack_astc_2subsets</c> (basisu_transcoder.cpp) | Rust: <c>fast_pack_astc_2subsets</c>
        /// </summary>
        public static bool FastPackAstc2Subsets(
            uint mode,
            LogAstcBlock logBlk,
            in Bc7Block bc7Block,
            ReadOnlySpan<ColorRgba> pixels,
            bool hasPixels)
        {
            if (hasPixels && pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16.", nameof(pixels));

            const int ENDPOINTS = 4;
            int comps = mode == 7u ? 4 : 3;
            uint endpointBits = mode == 7u ? 5u : (mode == 1u ? 6u : 7u);
            uint pbitsN = mode == 1u ? 2u : 4u;
            bool sharedPbits = mode == 1u;

            uint bitOffset = unchecked(mode + 1u);
            uint part = Bc7u.ReadBits32(in bc7Block, ref bitOffset, 6u);

            if (part >= 53u)
            {
                logBlk.ErrorFlag = true;
                return false;
            }

            int r = S_BC7_2SUBSETS_TO_COMMON_PATTERN[(int)part];
            if (r < 0)
            {
                logBlk.ErrorFlag = true;
                return false;
            }

            Debug.Assert(Bc7Tables.G_ASTC_BC7_COMMON_PARTITIONS2[r].Bc7 == part);

            Span<ColorRgba> blockTexels = stackalloc ColorRgba[16];
            if (!hasPixels)
            {
                if (!Bc7u.UnpackBc7(in bc7Block, blockTexels))
                    return false;
            }

            Span<byte> epRaw = stackalloc byte[ENDPOINTS * 4];
            for (int c = 0; c < comps; c++)
            {
                for (int e = 0; e < ENDPOINTS; e++)
                    epRaw[e * 4 + c] = (byte)Bc7u.ReadBits32(in bc7Block, ref bitOffset, endpointBits);
            }

            Span<uint> pbits = stackalloc uint[4];
            for (int p = 0; p < (int)pbitsN; p++)
                pbits[p] = Bc7u.ReadBits32(in bc7Block, ref bitOffset, 1u);

            int alphaComp = mode == 7u ? 4 : 3;
            Span<ColorRgba> endpoints = stackalloc ColorRgba[ENDPOINTS];
            for (int e = 0; e < ENDPOINTS; e++)
            {
                int o = e * 4;
                uint pb = pbits[sharedPbits ? (e >> 1) : e];
                byte cr = (byte)Bc7u.Bc7DequantPbit(epRaw[o], pb, endpointBits);
                byte cg = (byte)Bc7u.Bc7DequantPbit(epRaw[o + 1], pb, endpointBits);
                byte cb = (byte)Bc7u.Bc7DequantPbit(epRaw[o + 2], pb, endpointBits);
                byte ca = alphaComp == 3 ? (byte)255 : (byte)Bc7u.Bc7DequantPbit(epRaw[o + 3], pb, endpointBits);
                endpoints[e] = new ColorRgba(cr, cg, cb, ca);
            }

            return FastPackAstc2SubsetsBody(mode, logBlk, (uint)r, endpoints, hasPixels ? pixels : blockTexels);
        }

        /// <summary>
        /// BC7 mode 7 (2 subsets, RGBA) -&gt; 2-subset ASTC block using blue-contraction endpoint encoding and
        /// <c>SpanV2</c> dequantized weight/grid selection.
        /// C++: <c>bc7f::fast_pack_astc_mode7_body</c> (basisu_transcoder.cpp) | Rust: <c>fast_pack_astc_mode7_body</c>
        /// </summary>
        public static void FastPackAstcMode7Body(
            LogAstcBlock logBlk,
            uint commonIdx,
            ReadOnlySpan<ColorRgba> endpoints,
            ReadOnlySpan<byte> weights)
        {
            if (endpoints.Length < 4)
                throw new ArgumentException("endpoints must have length >= 4.", nameof(endpoints));
            if (weights.Length < 16)
                throw new ArgumentException("weights must have length >= 16.", nameof(weights));

            const uint WEIGHT_MASK = 3u;

            AstcBc7CommonPartition2Desc commonDesc = Bc7Tables.G_ASTC_BC7_COMMON_PARTITIONS2[(int)commonIdx];
            logBlk.PartitionId = commonDesc.Astc;
            bool invertSubsetsFlag = commonDesc.Invert;

            logBlk.NumPartitions = 2;
            logBlk.ColorEndpointModes[0] = 12;
            logBlk.ColorEndpointModes[1] = 12;
            logBlk.WeightIseRange = (byte)AstcConstants.BISE_4_LEVELS;

            bool use4x4TwoSubsetsFlag = false;
            Span<uint> invw = stackalloc uint[2];
            Span<byte> tempWeights = stackalloc byte[16];

            unchecked
            {
                {
                    logBlk.EndpointIseRange = (byte)AstcConstants.BISE_24_LEVELS;
                    uint range = logBlk.EndpointIseRange;
                    EndpointTab tab = GetEndpointTab(range);

                    invw[0] = CemEncodeBc(12u, logBlk.Endpoints.AsSpan(0), endpoints, range, tab.ValToIse, tab.IseToVal)
                        ? WEIGHT_MASK
                        : 0u;
                    invw[1] = CemEncodeBc(12u, logBlk.Endpoints.AsSpan(8), endpoints.Slice(2), range, tab.ValToIse, tab.IseToVal)
                        ? WEIGHT_MASK
                        : 0u;

                    if (invertSubsetsFlag)
                    {
                        for (int i = 0; i < 8; i++)
                            Swap(logBlk.Endpoints, i, i + 8);
                        uint t = invw[0];
                        invw[0] = invw[1];
                        invw[1] = t;
                    }

                    uint partId = logBlk.PartitionId;
                    for (uint i = 0u; i < 16u; i++)
                    {
                        uint bc7W = weights[(int)i];
                        int subset = Partition.GetPrecomputedTexelPartition(4u, 4u, partId, i & 3u, i >> 2, 2u) ?? 0;
                        uint mask = (uint)subset < 2u ? invw[subset] : 0u;
                        tempWeights[(int)i] = (byte)(bc7W ^ mask);
                    }

                    EvalBlock2DeqLut(tempWeights, out uint s34, out uint m34, out uint s43, out uint m43);
                    uint span2Avg = 0u;
                    uint maxC = 0u;
                    for (int s = 0; s < 2; s++)
                    {
                        uint s2 = 0u;
                        ColorRgba epL = endpoints[s * 2];
                        ColorRgba epH = endpoints[s * 2 + 1];
                        for (int c = 0; c < 4; c++)
                        {
                            uint d = AbsDiffU32(epH[c], epL[c]);
                            s2 += d * d;
                            if (d > maxC)
                                maxC = d;
                        }
                        span2Avg += s2;
                    }
                    span2Avg >>= 1;

                    uint d34 = (span2Avg * s34) >> 12;
                    uint d43 = (span2Avg * s43) >> 12;
                    uint pk34 = (maxC * m34) >> 6;
                    uint pk43 = (maxC * m43) >> 6;
                    bool ok34 = d34 <= 380u && pk34 <= 4u;
                    bool ok43 = d43 <= 380u && pk43 <= 4u;

                    int gridChoice = 0;
                    if (ok34 && ok43)
                        gridChoice = d43 <= d34 ? 2 : 1;
                    else if (ok43)
                        gridChoice = 2;
                    else if (ok34)
                        gridChoice = 1;

                    if (gridChoice == 1)
                    {
                        logBlk.GridWidth = 3;
                        Bc7Weights4x4To3x4AvgU(tempWeights, logBlk.Weights, 0);
                    }
                    else if (gridChoice == 2)
                    {
                        logBlk.GridHeight = 3;
                        Bc7Weights4x4To4x3AvgU(tempWeights, logBlk.Weights, 0);
                    }
                    else
                    {
                        use4x4TwoSubsetsFlag = true;
                    }
                }

                if (use4x4TwoSubsetsFlag)
                {
                    logBlk.EndpointIseRange = (byte)AstcConstants.BISE_16_LEVELS;
                    uint range = logBlk.EndpointIseRange;
                    EndpointTab tab = GetEndpointTab(range);

                    invw[0] = CemEncodeBc(12u, logBlk.Endpoints.AsSpan(0), endpoints, range, tab.ValToIse, tab.IseToVal)
                        ? WEIGHT_MASK
                        : 0u;
                    invw[1] = CemEncodeBc(12u, logBlk.Endpoints.AsSpan(8), endpoints.Slice(2), range, tab.ValToIse, tab.IseToVal)
                        ? WEIGHT_MASK
                        : 0u;

                    if (invertSubsetsFlag)
                    {
                        for (int i = 0; i < 8; i++)
                            Swap(logBlk.Endpoints, i, i + 8);
                        uint t = invw[0];
                        invw[0] = invw[1];
                        invw[1] = t;
                    }

                    uint partId = logBlk.PartitionId;
                    for (uint i = 0u; i < 16u; i++)
                    {
                        uint bc7W = weights[(int)i];
                        int subset = Partition.GetPrecomputedTexelPartition(4u, 4u, partId, i & 3u, i >> 2, 2u) ?? 0;
                        uint mask = (uint)subset < 2u ? invw[subset] : 0u;
                        logBlk.Weights[(int)i] = (byte)(bc7W ^ mask);
                    }
                }
            }
        }

        /// <summary>
        /// True if all 16 primary weights are equal AND all 16 secondary weights are equal.
        /// C++: <c>bc7f::bc7_dual_plane_is_solid</c> (basisu_transcoder.cpp) | Rust: <c>bc7_dual_plane_is_solid</c>
        /// </summary>
        public static bool Bc7DualPlaneIsSolid(ReadOnlySpan<byte> weights, ReadOnlySpan<byte> aWeights)
        {
            if (weights.Length < 16)
                throw new ArgumentException("weights must have length >= 16.", nameof(weights));
            if (aWeights.Length < 16)
                throw new ArgumentException("aWeights must have length >= 16.", nameof(aWeights));

            byte w0 = weights[0];
            byte aw0 = aWeights[0];
            for (int i = 1; i < 16; i++)
            {
                if (weights[i] != w0 || aWeights[i] != aw0)
                    return false;
            }
            return true;
        }

        /// <summary>
        /// Computes the decoded solid RGBA color of a constant-weight Mode 4 / 5 block from its dequantized
        /// (pre-rotation) endpoints, rotation, and weight values.
        /// C++: <c>bc7f::bc7_dual_plane_solid_color</c> (basisu_transcoder.cpp) | Rust: <c>bc7_dual_plane_solid_color</c>
        /// </summary>
        public static ColorRgba Bc7DualPlaneSolidColor(
            ReadOnlySpan<ColorRgba> dequantEndpoints,
            uint compRot,
            uint w0,
            uint aw0,
            uint weightBits0,
            uint weightBits1)
        {
            if (dequantEndpoints.Length < 2)
                throw new ArgumentException("dequantEndpoints must have length >= 2.", nameof(dequantEndpoints));

            ColorRgba e0 = dequantEndpoints[0];
            ColorRgba e1 = dequantEndpoints[1];
            byte r = (byte)Bc7u.Bc7Interp(e0.R, e1.R, w0, weightBits0);
            byte g = (byte)Bc7u.Bc7Interp(e0.G, e1.G, w0, weightBits0);
            byte b = (byte)Bc7u.Bc7Interp(e0.B, e1.B, w0, weightBits0);
            byte a = (byte)Bc7u.Bc7Interp(e0.A, e1.A, aw0, weightBits1);
            var solidColor = new ColorRgba(r, g, b, a);
            if (compRot >= 1u)
            {
                int cr = unchecked((int)(compRot - 1u)) & 3;
                solidColor = solidColor.SwapChannels(3, cr);
            }
            return solidColor;
        }

        /// <summary>
        /// BC7 mode 4 / 5 dual-plane transcode body.
        /// C++: <c>bc7f::fast_pack_astc_mode4_5_body</c> (basisu_transcoder.cpp) | Rust: <c>fast_pack_astc_mode4_5_body</c>
        /// </summary>
        public static void FastPackAstcMode4_5Body(
            uint mode,
            LogAstcBlock logBlk,
            uint compRot,
            uint indexMode,
            Span<ColorRgba> endpoints,
            ReadOnlySpan<byte> weights,
            ReadOnlySpan<byte> aWeights)
        {
            if (endpoints.Length < 2)
                throw new ArgumentException("endpoints must have length >= 2.", nameof(endpoints));
            if (weights.Length < 16)
                throw new ArgumentException("weights must have length >= 16.", nameof(weights));
            if (aWeights.Length < 16)
                throw new ArgumentException("aWeights must have length >= 16.", nameof(aWeights));

            const uint WEIGHT_BITS = 2u;
            uint aWeightBits = mode == 4u ? 3u : 2u;
            uint wb0 = indexMode != 0u ? aWeightBits : WEIGHT_BITS;
            uint wb1 = indexMode != 0u ? WEIGHT_BITS : aWeightBits;

            if (Bc7DualPlaneIsSolid(weights, aWeights))
            {
                ColorRgba solidColor = Bc7DualPlaneSolidColor(endpoints, compRot, weights[0], aWeights[0], wb0, wb1);
                SetSolid(logBlk, solidColor.R, solidColor.G, solidColor.B, solidColor.A);
                return;
            }

            if (compRot >= 1u)
            {
                int cr = unchecked((int)(compRot - 1u)) & 3;
                endpoints[0] = endpoints[0].SwapChannels(3, cr);
                endpoints[1] = endpoints[1].SwapChannels(3, cr);
            }

            uint ccs = unchecked(compRot - 1u) & 3u;
            bool opaqueAlpha = endpoints[0].A == 255 && endpoints[1].A == 255;
            int nc = opaqueAlpha ? 3 : 4;
            uint cem = opaqueAlpha ? 8u : 12u;
            bool uses3BitWeights = wb0 == 3u || wb1 == 3u;

            // If the separate dual-plane channel is constant, emit a single-plane block instead of wasting half the bit budget.
            if (endpoints[0][(int)ccs] == endpoints[1][(int)ccs])
            {
                uint spEpRng = (!opaqueAlpha && wb0 == 3u)
                    ? AstcConstants.BISE_192_LEVELS
                    : AstcConstants.BISE_256_LEVELS;
                logBlk.NumPartitions = 1;
                logBlk.DualPlane = false;
                logBlk.ColorEndpointModes[0] = (byte)cem;
                logBlk.EndpointIseRange = (byte)spEpRng;
                logBlk.WeightIseRange = (byte)(wb0 == 3u ? AstcConstants.BISE_8_LEVELS : AstcConstants.BISE_4_LEVELS);

                EndpointTab etab = GetEndpointTab(spEpRng);
                bool invw = spEpRng < AstcConstants.BISE_256_LEVELS
                    ? CemEncodeBc(cem, logBlk.Endpoints, endpoints, spEpRng, etab.ValToIse, etab.IseToVal)
                    : CemEncodeNoBc(cem, logBlk.Endpoints, endpoints, spEpRng, etab.ValToIse, etab.IseToVal);

                byte wmask = unchecked((byte)((1u << (int)wb0) - 1u));
                for (int w = 0; w < 16; w++)
                    logBlk.Weights[w] = invw ? (byte)(weights[w] ^ wmask) : weights[w];
                return;
            }

            logBlk.NumPartitions = 1;
            logBlk.DualPlane = true;
            logBlk.ColorComponentSelector = (byte)ccs;
            logBlk.ColorEndpointModes[0] = (byte)cem;

            unchecked
            {
                uint span2P0 = 0u, span2P1 = 0u, maxC0 = 0u, maxC1 = 0u;
                ColorRgba ep0 = endpoints[0];
                ColorRgba ep1 = endpoints[1];
                for (int c = 0; c < nc; c++)
                {
                    uint d = AbsDiffU32(ep1[c], ep0[c]);
                    if ((uint)c == ccs)
                    {
                        span2P1 += d * d;
                        if (d > maxC1) maxC1 = d;
                    }
                    else
                    {
                        span2P0 += d * d;
                        if (d > maxC0) maxC0 = d;
                    }
                }

                uint s0_34, m0_34, s0_43, m0_43;
                uint s1_34, m1_34, s1_43, m1_43;
                if (wb0 == 2u)
                    EvalBlock2DeqLut(weights, out s0_34, out m0_34, out s0_43, out m0_43);
                else
                    EvalBlockDeq64(weights, S_ASTC_W3_64, out s0_34, out m0_34, out s0_43, out m0_43);

                if (wb1 == 2u)
                    EvalBlock2DeqLut(aWeights, out s1_34, out m1_34, out s1_43, out m1_43);
                else
                    EvalBlockDeq64(aWeights, S_ASTC_W3_64, out s1_34, out m1_34, out s1_43, out m1_43);

                uint d34 = (span2P0 * s0_34 + span2P1 * s1_34) >> 12;
                uint d43 = (span2P0 * s0_43 + span2P1 * s1_43) >> 12;
                uint pk34a = (maxC0 * m0_34) >> 6;
                uint pk34b = (maxC1 * m1_34) >> 6;
                uint pk34 = pk34a > pk34b ? pk34a : pk34b;
                uint pk43a = (maxC0 * m0_43) >> 6;
                uint pk43b = (maxC1 * m1_43) >> 6;
                uint pk43 = pk43a > pk43b ? pk43a : pk43b;

                int gridChoice = 0;
                if (uses3BitWeights)
                {
                    bool ok34 = (s0_34 + s1_34) == 0u || (d34 <= 32u && pk34 <= 4u);
                    bool ok43 = (s0_43 + s1_43) == 0u || (d43 <= 32u && pk43 <= 4u);
                    if (ok34 && ok43)
                        gridChoice = d34 <= d43 ? 1 : 2;
                    else if (ok34)
                        gridChoice = 1;
                    else if (ok43)
                        gridChoice = 2;
                }
                else
                {
                    uint budget = opaqueAlpha ? 4u : 90u;
                    bool ok34 = d34 <= budget && pk34 <= 4u;
                    bool ok43 = d43 <= budget && pk43 <= 4u;
                    if (ok34 && ok43)
                        gridChoice = d34 <= d43 ? 1 : 2;
                    else if (ok34)
                        gridChoice = 1;
                    else if (ok43)
                        gridChoice = 2;
                }

                AstcTranscodeTables tabs = AstcTranscodeTablesHolder.Instance;

                if (gridChoice != 0)
                {
                    Span<byte> weights0 = stackalloc byte[12];
                    Span<byte> weights1 = stackalloc byte[12];
                    if (gridChoice == 1)
                    {
                        logBlk.GridWidth = 3;
                        Bc7Weights4x4To3x4AvgU(weights, weights0, 0);
                        Bc7Weights4x4To3x4AvgU(aWeights, weights1, 0);
                    }
                    else
                    {
                        logBlk.GridHeight = 3;
                        Bc7Weights4x4To4x3AvgU(weights, weights0, 0);
                        Bc7Weights4x4To4x3AvgU(aWeights, weights1, 0);
                    }

                    if (opaqueAlpha)
                    {
                        logBlk.EndpointIseRange = (byte)(uses3BitWeights ? AstcConstants.BISE_64_LEVELS : AstcConstants.BISE_256_LEVELS);
                        logBlk.WeightIseRange = (byte)(uses3BitWeights ? AstcConstants.BISE_8_LEVELS : AstcConstants.BISE_4_LEVELS);
                    }
                    else
                    {
                        logBlk.EndpointIseRange = (byte)(uses3BitWeights ? AstcConstants.BISE_48_LEVELS : AstcConstants.BISE_192_LEVELS);
                        logBlk.WeightIseRange = (byte)(uses3BitWeights ? AstcConstants.BISE_6_LEVELS : AstcConstants.BISE_4_LEVELS);
                    }

                    uint range = logBlk.EndpointIseRange;
                    EndpointTab etab = GetEndpointTab(range);
                    byte[] wtab = GetWeightValToIse(logBlk.WeightIseRange);
                    bool invw = range < AstcConstants.BISE_256_LEVELS
                        ? CemEncodeBc(cem, logBlk.Endpoints, endpoints, range, etab.ValToIse, etab.IseToVal)
                        : CemEncodeNoBc(cem, logBlk.Endpoints, endpoints, range, etab.ValToIse, etab.IseToVal);

                    int w0Max = (1 << (int)wb0) - 1;
                    int w0Half = w0Max >> 1;
                    int w1Max = (1 << (int)wb1) - 1;
                    int w1Half = w1Max >> 1;

                    for (int w = 0; w < 12; w++)
                    {
                        int w0 = (weights0[w] * 64 + w0Half) / w0Max;
                        int w1 = (weights1[w] * 64 + w1Half) / w1Max;
                        if (invw)
                        {
                            w0 = 64 - w0;
                            w1 = 64 - w1;
                        }
                        logBlk.Weights[w * 2] = wtab[w0];
                        logBlk.Weights[w * 2 + 1] = wtab[w1];
                    }
                }
                else if (!uses3BitWeights)
                {
                    logBlk.EndpointIseRange = (byte)(opaqueAlpha ? AstcConstants.BISE_160_LEVELS : AstcConstants.BISE_48_LEVELS);
                    logBlk.WeightIseRange = (byte)AstcConstants.BISE_4_LEVELS;

                    uint range = logBlk.EndpointIseRange;
                    EndpointTab etab = GetEndpointTab(range);
                    int invw = CemEncodeBc(cem, logBlk.Endpoints, endpoints, range, etab.ValToIse, etab.IseToVal) ? 1 : 0;
                    byte[] map = tabs.W2ToQ4Ise[invw];
                    for (int w = 0; w < 16; w++)
                    {
                        logBlk.Weights[w * 2] = map[weights[w] & 3];
                        logBlk.Weights[w * 2 + 1] = map[aWeights[w] & 3];
                    }
                }
                else
                {
                    int bestQ = SelectMode4QAnalytical(endpoints, weights, aWeights, indexMode, ccs, opaqueAlpha);

                    logBlk.EndpointIseRange = opaqueAlpha ? S_MODE4_EP_C8[bestQ] : S_MODE4_EP_C12[bestQ];
                    logBlk.WeightIseRange = S_MODE4_W_RNGS[bestQ];

                    uint range = logBlk.EndpointIseRange;
                    EndpointTab etab = GetEndpointTab(range);
                    int invw = CemEncodeBc(cem, logBlk.Endpoints, endpoints, range, etab.ValToIse, etab.IseToVal) ? 1 : 0;

                    byte[] pMap0;
                    byte[] pMap1;
                    if (bestQ == 0)
                    {
                        pMap0 = wb0 == 3u ? tabs.W3ToQ4Ise[invw] : tabs.W2ToQ4Ise[invw];
                        pMap1 = wb1 == 3u ? tabs.W3ToQ4Ise[invw] : tabs.W2ToQ4Ise[invw];
                    }
                    else if (bestQ == 1)
                    {
                        pMap0 = wb0 == 3u ? tabs.W3ToQ5Ise[invw] : tabs.W2ToQ5Ise[invw];
                        pMap1 = wb1 == 3u ? tabs.W3ToQ5Ise[invw] : tabs.W2ToQ5Ise[invw];
                    }
                    else
                    {
                        pMap0 = wb0 == 3u ? tabs.W3ToQ6Ise[invw] : tabs.W2ToQ6Ise[invw];
                        pMap1 = wb1 == 3u ? tabs.W3ToQ6Ise[invw] : tabs.W2ToQ6Ise[invw];
                    }

                    byte mask0 = (byte)(wb0 == 3u ? 7 : 3);
                    byte mask1 = (byte)(wb1 == 3u ? 7 : 3);
                    for (int w = 0; w < 16; w++)
                    {
                        logBlk.Weights[w * 2] = pMap0[weights[w] & mask0];
                        logBlk.Weights[w * 2 + 1] = pMap1[aWeights[w] & mask1];
                    }
                }
            }
        }

        // ---------------------------------------------------------------------
        // Top-level entry points (5 C++/Rust overloads + batch helper)

        /// <summary>
        /// Latent BC7 -&gt; logical ASTC LDR 4x4 transcode of one block. When <paramref name="hasPixels"/> is <c>false</c>,
        /// 2- and 3-subset modes decode <paramref name="bc7"/> only after confirming the partition pattern is mappable.
        /// Returns <c>false</c> (setting <see cref="LogAstcBlock.ErrorFlag"/>) on invalid BC7 blocks or unmappable
        /// 2/3-subset patterns.
        /// C++: <c>bc7f::fast_pack_astc(const bc7_block&amp;, log_astc_block&amp;, const color_rgba*)</c> (basisu_transcoder.cpp)
        /// | Rust: <c>fast_pack_astc_from_bc7_log_with_pixels</c>
        /// </summary>
        public static bool FastPackAstcFromBc7LogWithPixels(
            in Bc7Block bc7,
            LogAstcBlock logBlk,
            ReadOnlySpan<ColorRgba> pixels,
            bool hasPixels)
        {
            if (hasPixels && pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16.", nameof(pixels));

            logBlk.Clear();
            logBlk.GridWidth = 4;
            logBlk.GridHeight = 4;

            int mode = Bc7u.DetermineBc7Mode(in bc7);

            switch (mode)
            {
                case 7:
                {
                    const int ENDPOINTS = 4;
                    const int COMPS = 4;
                    const uint WEIGHT_BITS = 2u;
                    const uint ENDPOINT_BITS = 5u;
                    const int PBITS = 4;

                    uint bitOffset = 8u;
                    uint part = Bc7u.ReadBits32(in bc7, ref bitOffset, 6u);

                    if (part >= 53u)
                    {
                        logBlk.ErrorFlag = true;
                        return false;
                    }

                    int r = S_BC7_2SUBSETS_TO_COMMON_PATTERN[(int)part];
                    if (r < 0)
                    {
                        logBlk.ErrorFlag = true;
                        return false;
                    }

                    Debug.Assert(Bc7Tables.G_ASTC_BC7_COMMON_PARTITIONS2[r].Bc7 == part);

                    Span<byte> epRaw = stackalloc byte[ENDPOINTS * 4];
                    for (int c = 0; c < COMPS; c++)
                    {
                        for (int e = 0; e < ENDPOINTS; e++)
                            epRaw[e * 4 + c] = (byte)Bc7u.ReadBits32(in bc7, ref bitOffset, ENDPOINT_BITS);
                    }

                    Span<uint> pbits = stackalloc uint[4];
                    for (int p = 0; p < PBITS; p++)
                        pbits[p] = Bc7u.ReadBits32(in bc7, ref bitOffset, 1u);

                    Span<byte> weights = stackalloc byte[16];
                    int anchor1 = Bc7Tables.G_BC7_TABLE_ANCHOR_INDEX_SECOND_SUBSET[(int)part];
                    for (int i = 0; i < 16; i++)
                    {
                        weights[i] = (byte)Bc7u.ReadBits32(
                            in bc7,
                            ref bitOffset,
                            (i == 0 || i == anchor1) ? (WEIGHT_BITS - 1u) : WEIGHT_BITS);
                    }

                    Debug.Assert(bitOffset == 128u);

                    Span<ColorRgba> endpoints = stackalloc ColorRgba[ENDPOINTS];
                    for (int e = 0; e < ENDPOINTS; e++)
                    {
                        int o = e * 4;
                        uint pb = pbits[e];
                        endpoints[e] = new ColorRgba(
                            (byte)Bc7u.Bc7DequantPbit(epRaw[o], pb, ENDPOINT_BITS),
                            (byte)Bc7u.Bc7DequantPbit(epRaw[o + 1], pb, ENDPOINT_BITS),
                            (byte)Bc7u.Bc7DequantPbit(epRaw[o + 2], pb, ENDPOINT_BITS),
                            (byte)Bc7u.Bc7DequantPbit(epRaw[o + 3], pb, ENDPOINT_BITS));
                    }

                    FastPackAstcMode7Body(logBlk, (uint)r, endpoints, weights);
                    return true;
                }

                case 0:
                case 2:
                    return FastPackAstc3Subsets((uint)mode, logBlk, in bc7, pixels, hasPixels);

                case 1:
                case 3:
                    return FastPackAstc2Subsets((uint)mode, logBlk, in bc7, pixels, hasPixels);

                case 4:
                case 5:
                {
                    const int ENDPOINTS = 2;
                    const int COMPS = 4;
                    const uint WEIGHT_BITS = 2u;
                    uint aWeightBits = mode == 4 ? 3u : 2u;
                    uint endpointBits = mode == 4 ? 5u : 7u;
                    uint aEndpointBits = mode == 4 ? 6u : 8u;

                    uint bitOffset = unchecked((uint)mode + 1u);
                    uint compRot = Bc7u.ReadBits32(in bc7, ref bitOffset, 2u);
                    uint indexMode = mode == 4 ? Bc7u.ReadBits32(in bc7, ref bitOffset, 1u) : 0u;

                    Span<byte> epRaw = stackalloc byte[ENDPOINTS * 4];
                    for (int c = 0; c < COMPS; c++)
                    {
                        uint bits = c == 3 ? aEndpointBits : endpointBits;
                        for (int e = 0; e < ENDPOINTS; e++)
                            epRaw[e * 4 + c] = (byte)Bc7u.ReadBits32(in bc7, ref bitOffset, bits);
                    }

                    uint wb0 = indexMode != 0u ? aWeightBits : WEIGHT_BITS;
                    uint wb1 = indexMode != 0u ? WEIGHT_BITS : aWeightBits;
                    uint firstBits = (indexMode & 1u) != 0u ? wb1 : wb0;
                    uint secondBits = (indexMode & 1u) != 0u ? wb0 : wb1;

                    Span<byte> weights = stackalloc byte[16];
                    Span<byte> aWeights = stackalloc byte[16];

                    for (int i = 0; i < 16; i++)
                    {
                        byte v = (byte)Bc7u.ReadBits32(in bc7, ref bitOffset, firstBits - (i == 0 ? 1u : 0u));
                        if (indexMode != 0u)
                            aWeights[i] = v;
                        else
                            weights[i] = v;
                    }

                    for (int i = 0; i < 16; i++)
                    {
                        byte v = (byte)Bc7u.ReadBits32(in bc7, ref bitOffset, secondBits - (i == 0 ? 1u : 0u));
                        if (indexMode != 0u)
                            weights[i] = v;
                        else
                            aWeights[i] = v;
                    }

                    Debug.Assert(bitOffset == 128u);

                    Span<ColorRgba> endpoints = stackalloc ColorRgba[ENDPOINTS];
                    for (int e = 0; e < ENDPOINTS; e++)
                    {
                        int o = e * 4;
                        endpoints[e] = new ColorRgba(
                            (byte)Bc7u.Bc7Dequant(epRaw[o], endpointBits),
                            (byte)Bc7u.Bc7Dequant(epRaw[o + 1], endpointBits),
                            (byte)Bc7u.Bc7Dequant(epRaw[o + 2], endpointBits),
                            (byte)Bc7u.Bc7Dequant(epRaw[o + 3], aEndpointBits));
                    }

#if DEBUG
                    {
                        LogBc7Block? dbgBlk = s_tlsDebugLogBc7Blk;
                        if (dbgBlk is null)
                        {
                            dbgBlk = new LogBc7Block();
                            s_tlsDebugLogBc7Blk = dbgBlk;
                        }
                        dbgBlk.Clear();
                        if (Bc7uLogBlk.UnpackBc7Log(in bc7, dbgBlk))
                        {
                            bool solidFast = Bc7DualPlaneIsSolid(weights, aWeights);
                            Debug.Assert(solidFast == Bc7u.IsSolidBlk(dbgBlk));
                            if (solidFast)
                            {
                                ColorRgba refSolid = Bc7uLogBlk.UnpackBc7Texel(dbgBlk, 0u, 0u);
                                ColorRgba fastSolid = Bc7DualPlaneSolidColor(endpoints, compRot, weights[0], aWeights[0], wb0, wb1);
                                Debug.Assert(refSolid == fastSolid);
                            }
                        }
                    }
#endif

                    FastPackAstcMode4_5Body((uint)mode, logBlk, compRot, indexMode, endpoints, weights, aWeights);
                    return true;
                }

                case 6:
                {
                    Span<byte> weights = stackalloc byte[16];
                    for (int i = 0; i < 16; i++)
                        weights[i] = (byte)Bc7u.M6Field(in bc7, Bc7u.M6_INDEX_OFS[i], Bc7u.M6_INDEX_BITS[i]);

                    logBlk.NumPartitions = 1;

                    uint p0 = Bc7u.M6Field(in bc7, Bc7u.M6_P0_OFS, 1u);
                    int r0 = (int)Bc7fCommon.From7P(Bc7u.M6Field(in bc7, Bc7u.M6_R0_OFS, Bc7u.M6_ENDPOINT_BITS), p0);
                    int g0 = (int)Bc7fCommon.From7P(Bc7u.M6Field(in bc7, Bc7u.M6_G0_OFS, Bc7u.M6_ENDPOINT_BITS), p0);
                    int b0 = (int)Bc7fCommon.From7P(Bc7u.M6Field(in bc7, Bc7u.M6_B0_OFS, Bc7u.M6_ENDPOINT_BITS), p0);

                    uint p1 = Bc7u.M6Field(in bc7, Bc7u.M6_P1_OFS, 1u);
                    int r1 = (int)Bc7fCommon.From7P(Bc7u.M6Field(in bc7, Bc7u.M6_R1_OFS, Bc7u.M6_ENDPOINT_BITS), p1);
                    int g1 = (int)Bc7fCommon.From7P(Bc7u.M6Field(in bc7, Bc7u.M6_G1_OFS, Bc7u.M6_ENDPOINT_BITS), p1);
                    int b1 = (int)Bc7fCommon.From7P(Bc7u.M6Field(in bc7, Bc7u.M6_B1_OFS, Bc7u.M6_ENDPOINT_BITS), p1);

                    uint a0Raw = Bc7u.M6Field(in bc7, Bc7u.M6_A0_OFS, Bc7u.M6_ENDPOINT_BITS);
                    uint a1Raw = Bc7u.M6Field(in bc7, Bc7u.M6_A1_OFS, Bc7u.M6_ENDPOINT_BITS);

                    Span<ColorRgba> endpoints = stackalloc ColorRgba[2];

                    if (a0Raw < 127u || a1Raw < 127u)
                    {
                        logBlk.ColorEndpointModes[0] = 12;
                        logBlk.EndpointIseRange = (byte)AstcConstants.BISE_96_LEVELS;
                        logBlk.WeightIseRange = (byte)AstcConstants.BISE_12_LEVELS;

                        uint range = logBlk.EndpointIseRange;
                        EndpointTab tab = GetEndpointTab(range);

                        int a0 = (int)Bc7fCommon.From7P(a0Raw, p0);
                        int a1 = (int)Bc7fCommon.From7P(a1Raw, p1);

                        endpoints[0] = new ColorRgba((byte)r0, (byte)g0, (byte)b0, (byte)a0);
                        endpoints[1] = new ColorRgba((byte)r1, (byte)g1, (byte)b1, (byte)a1);

                        byte invw = CemEncodeBc(12u, logBlk.Endpoints, endpoints, range, tab.ValToIse, tab.IseToVal)
                            ? (byte)15
                            : (byte)0;

                        for (int w = 0; w < 16; w++)
                            logBlk.Weights[w] = S_P_WEIGHT_TO_ISE[(weights[w] ^ invw) & 15];

                        return true;
                    }

                    unchecked
                    {
                        uint dr = AbsDiffU32(r1, r0);
                        uint dg = AbsDiffU32(g1, g0);
                        uint db = AbsDiffU32(b1, b0);
                        uint span2 = dr * dr + dg * dg + db * db;
                        uint maxC = dr > dg ? dr : dg;
                        if (db > maxC) maxC = db;

                        EvalBlockDeq64(weights, S_ASTC_W4_64, out uint s34, out uint m34, out uint s43, out uint m43);
                        uint d34 = (span2 * s34) >> 12;
                        uint d43 = (span2 * s43) >> 12;
                        uint pk34 = (maxC * m34) >> 6;
                        uint pk43 = (maxC * m43) >> 6;
                        bool ok34 = d34 <= 2u && pk34 <= 2u;
                        bool ok43 = d43 <= 2u && pk43 <= 2u;

                        int gridChoice = 0;
                        if (ok34 && ok43)
                            gridChoice = d43 <= d34 ? 2 : 1;
                        else if (ok43)
                            gridChoice = 2;
                        else if (ok34)
                            gridChoice = 1;

                        endpoints[0] = new ColorRgba((byte)r0, (byte)g0, (byte)b0, 255);
                        endpoints[1] = new ColorRgba((byte)r1, (byte)g1, (byte)b1, 255);

                        if (gridChoice != 0)
                        {
                            if (gridChoice == 1)
                                logBlk.GridWidth = 3;
                            else
                                logBlk.GridHeight = 3;

                            logBlk.ColorEndpointModes[0] = 8;
                            logBlk.EndpointIseRange = (byte)AstcConstants.BISE_256_LEVELS;
                            logBlk.WeightIseRange = (byte)AstcConstants.BISE_16_LEVELS;

                            uint range = logBlk.EndpointIseRange;
                            EndpointTab tab = GetEndpointTab(range);

                            byte invw = CemEncodeNoBc(8u, logBlk.Endpoints, endpoints, range, tab.ValToIse, tab.IseToVal)
                                ? (byte)15
                                : (byte)0;

                            if (gridChoice == 1)
                                Bc7Weights4x4To3x4AvgU(weights, logBlk.Weights, invw);
                            else
                                Bc7Weights4x4To4x3AvgU(weights, logBlk.Weights, invw);
                        }
                        else
                        {
                            logBlk.ColorEndpointModes[0] = 8;
                            logBlk.EndpointIseRange = (byte)AstcConstants.BISE_192_LEVELS;
                            logBlk.WeightIseRange = (byte)AstcConstants.BISE_16_LEVELS;

                            uint range = logBlk.EndpointIseRange;
                            EndpointTab tab = GetEndpointTab(range);

                            byte invw = CemEncodeBc(8u, logBlk.Endpoints, endpoints, range, tab.ValToIse, tab.IseToVal)
                                ? (byte)15
                                : (byte)0;

                            for (int w = 0; w < 16; w++)
                                logBlk.Weights[w] = (byte)(weights[w] ^ invw);
                        }
                    }

                    return true;
                }

                default:
                    // Invalid BC7 block (reserved mode, first byte 0): failure return, never assert.
                    logBlk.ErrorFlag = true;
                    return false;
            }
        }

        /// <summary>
        /// Encodes 16 RGBA8 pixels (raster order) to a logical ASTC LDR 4x4 block. Solid blocks emit an LDR void extent.
        /// C++: <c>bc7f::fast_pack_astc(log_astc_block&amp;, const color_rgba*, uint32_t = 0)</c> (basisu_transcoder.cpp)
        /// | Rust: <c>fast_pack_astc_log</c>
        /// </summary>
        public static bool FastPackAstcLog(
            LogAstcBlock logBlk,
            ReadOnlySpan<ColorRgba> pixels,
            uint bc7fOverrideFlags = 0u)
        {
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16.", nameof(pixels));

            logBlk.Clear();

            ColorRgba fc = pixels[0];
            if (fc == pixels[15])
            {
                int k = 1;
                while (k < 15)
                {
                    if (pixels[k] != fc)
                        break;
                    k++;
                }

                if (k == 15)
                {
                    SetSolid(logBlk, fc.R, fc.G, fc.B, fc.A);
                    return true;
                }
            }

            logBlk.GridWidth = 4;
            logBlk.GridHeight = 4;

            uint flags = bc7fOverrideFlags == 0u
                ? FAST_PACK_ASTC_DEFAULT_BC7F_FLAGS
                : (bc7fOverrideFlags | Bc7Flags.C_PACK_BC7_FLAG_ASTC_COMPATIBLE);

            Bc7fAnalytical.FastPackBc7AutoRgba(out Bc7Block bc7Block, pixels, flags);
            return FastPackAstcFromBc7LogWithPixels(in bc7Block, logBlk, pixels, true);
        }

        /// <summary>
        /// Real-time ASTC LDR 4x4 encoding: encodes 16 RGBA8 pixels into one 16-byte physical <see cref="AstcBlock"/>.
        /// On failure, outputs an all-zero block and returns <c>false</c>.
        /// C++: <c>bc7f::fast_pack_astc(void*, const color_rgba*, uint32_t = 0)</c> (basisu_transcoder.cpp) | Rust: <c>fast_pack_astc</c>
        /// </summary>
        public static bool FastPackAstc(
            out AstcBlock astcBlock,
            ReadOnlySpan<ColorRgba> pixels,
            uint bc7fOverrideFlags = 0u)
        {
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16.", nameof(pixels));

            LogAstcBlock logBlk = GetScratchLogBlk();
            if (!FastPackAstcLog(logBlk, pixels, bc7fOverrideFlags))
            {
                Debug.Assert(false, "FastPackAstc: the ASTC-compatible BC7 block did not map to ASTC");
                astcBlock = default;
                return false;
            }

            if (Pack.PackAstcBlockQuiet(logBlk, out AstcBlock phys) != AstcError.None)
            {
                astcBlock = default;
                return false;
            }

            astcBlock = phys;
            return true;
        }

        /// <summary>
        /// Real-time ASTC LDR 4x4 encoding: encodes 16 RGBA8 pixels into <paramref name="astcBlock16"/> (16 bytes).
        /// Validates span lengths upfront before writing; on failure, zeroes the 16 output bytes and returns <c>false</c>.
        /// C++: <c>bc7f::fast_pack_astc(void*, const color_rgba*, uint32_t = 0)</c> (basisu_transcoder.cpp) | Rust: <c>fast_pack_astc</c>
        /// </summary>
        public static bool FastPackAstc(
            Span<byte> astcBlock16,
            ReadOnlySpan<ColorRgba> pixels,
            uint bc7fOverrideFlags = 0u)
        {
            if (astcBlock16.Length < 16)
                throw new ArgumentException("astcBlock16 must have length >= 16.", nameof(astcBlock16));
            if (pixels.Length < 16)
                throw new ArgumentException("pixels must have length >= 16.", nameof(pixels));

            bool ok = FastPackAstc(out AstcBlock phys, pixels, bc7fOverrideFlags);
            if (ok)
            {
                phys.CopyTo(astcBlock16);
                return true;
            }

            astcBlock16.Slice(0, 16).Clear();
            return false;
        }

        /// <summary>
        /// BC7 -&gt; logical ASTC LDR 4x4 transcoding. First tries latent transcoding; on an unmappable 2/3-subset
        /// pattern, decodes and re-encodes with <see cref="FastPackAstcLog"/> passing <paramref name="bc7fOverrideFlags"/>
        /// unchanged. Returns <c>false</c> (setting <see cref="LogAstcBlock.ErrorFlag"/>) for an invalid BC7 block.
        /// C++: <c>bc7f::fast_pack_astc(log_astc_block&amp;, const bc7_block&amp;, uint32_t = 0)</c> (basisu_transcoder.cpp)
        /// | Rust: <c>fast_pack_astc_from_bc7_log</c>
        /// </summary>
        public static bool FastPackAstcFromBc7Log(
            LogAstcBlock logAstcBlk,
            in Bc7Block bc7,
            uint bc7fOverrideFlags = 0u)
        {
            bool packStatus = FastPackAstcFromBc7LogWithPixels(in bc7, logAstcBlk, ReadOnlySpan<ColorRgba>.Empty, false);
            if (!packStatus)
            {
                Span<ColorRgba> blockTexels = stackalloc ColorRgba[16];
                if (!Bc7u.UnpackBc7(in bc7, blockTexels))
                {
                    logAstcBlk.ErrorFlag = true;
                    return false;
                }

                // Pass bc7fOverrideFlags unchanged (C++ commit f6f31bd7): 0 selects FAST_PACK_ASTC_DEFAULT_BC7F_FLAGS.
                if (!FastPackAstcLog(logAstcBlk, blockTexels, bc7fOverrideFlags))
                {
                    Debug.Assert(false, "FastPackAstcFromBc7Log: ASTC-compatible fallback re-encode failed");
                    logAstcBlk.ErrorFlag = true;
                    return false;
                }
            }

            return true;
        }

        /// <summary>
        /// BC7 -&gt; physical ASTC LDR 4x4 transcoding into <paramref name="astcBlock"/>.
        /// An invalid BC7 block (byte 0 == 0) yields an all-zero block and <c>false</c>.
        /// C++: <c>bc7f::fast_pack_astc(void*, const bc7_block&amp;, uint32_t = 0)</c> (basisu_transcoder.cpp)
        /// | Rust: <c>fast_pack_astc_from_bc7</c>
        /// </summary>
        public static bool FastPackAstcFromBc7(
            out AstcBlock astcBlock,
            in Bc7Block bc7,
            uint bc7fOverrideFlags = 0u)
        {
            LogAstcBlock logBlk = GetScratchLogBlk();
            if (!FastPackAstcFromBc7Log(logBlk, in bc7, bc7fOverrideFlags))
            {
                astcBlock = default;
                return false;
            }

            if (Pack.PackAstcBlockQuiet(logBlk, out AstcBlock phys) != AstcError.None)
            {
                astcBlock = default;
                return false;
            }

            astcBlock = phys;
            return true;
        }

        /// <summary>
        /// BC7 -&gt; physical ASTC LDR 4x4 transcoding into <paramref name="astcBlock16"/> (16 bytes).
        /// Validates span length upfront before writing; on failure, zeroes the 16 output bytes and returns <c>false</c>.
        /// C++: <c>bc7f::fast_pack_astc(void*, const bc7_block&amp;, uint32_t = 0)</c> (basisu_transcoder.cpp)
        /// | Rust: <c>fast_pack_astc_from_bc7</c>
        /// </summary>
        public static bool FastPackAstcFromBc7(
            Span<byte> astcBlock16,
            in Bc7Block bc7,
            uint bc7fOverrideFlags = 0u)
        {
            if (astcBlock16.Length < 16)
                throw new ArgumentException("astcBlock16 must have length >= 16.", nameof(astcBlock16));

            bool ok = FastPackAstcFromBc7(out AstcBlock phys, in bc7, bc7fOverrideFlags);
            if (ok)
            {
                phys.CopyTo(astcBlock16);
                return true;
            }

            astcBlock16.Slice(0, 16).Clear();
            return false;
        }

        /// <summary>
        /// BC7 -&gt; physical ASTC LDR 4x4 transcoding from a 16-byte span into <paramref name="astcBlock16"/> (16 bytes).
        /// Validates both span lengths upfront before writing; on failure, zeroes the 16 output bytes and returns <c>false</c>.
        /// </summary>
        public static bool FastPackAstcFromBc7(
            Span<byte> astcBlock16,
            ReadOnlySpan<byte> bc7Bytes16,
            uint bc7fOverrideFlags = 0u)
        {
            if (astcBlock16.Length < 16)
                throw new ArgumentException("astcBlock16 must have length >= 16.", nameof(astcBlock16));
            if (bc7Bytes16.Length < 16)
                throw new ArgumentException("bc7Bytes16 must have length >= 16.", nameof(bc7Bytes16));

            Bc7Block bc7 = Bc7Block.FromBytes(bc7Bytes16);
            return FastPackAstcFromBc7(astcBlock16, in bc7, bc7fOverrideFlags);
        }

        /// <summary>
        /// BC7 -&gt; physical ASTC LDR 4x4 transcoding from a 16-byte span into <paramref name="astcBlock"/>.
        /// </summary>
        public static bool FastPackAstcFromBc7(
            out AstcBlock astcBlock,
            ReadOnlySpan<byte> bc7Bytes16,
            uint bc7fOverrideFlags = 0u)
        {
            if (bc7Bytes16.Length < 16)
                throw new ArgumentException("bc7Bytes16 must have length >= 16.", nameof(bc7Bytes16));

            Bc7Block bc7 = Bc7Block.FromBytes(bc7Bytes16);
            return FastPackAstcFromBc7(out astcBlock, in bc7, bc7fOverrideFlags);
        }

        /// <summary>
        /// Transcodes an array of 16-byte BC7 blocks into 16-byte ASTC LDR 4x4 blocks in order.
        /// Safe for arbitrary in-place or overlapping <paramref name="bc7Blocks"/> and <paramref name="astcBlocks"/>
        /// spans (both aligned and unaligned positive/negative offsets).
        /// Invalid BC7 blocks yield all-zero ASTC blocks and increment <paramref name="failedCount"/>.
        /// Returns <c>false</c> (without writing <paramref name="astcBlocks"/>) if <c>bc7Blocks.Length % 16 != 0</c>
        /// or <c>astcBlocks.Length &lt; bc7Blocks.Length</c>.
        /// Rust: <c>bc7f_astc::bc7_to_astc_4x4_blocks</c>
        /// </summary>
        public static bool Bc7ToAstc4x4Blocks(
            ReadOnlySpan<byte> bc7Blocks,
            Span<byte> astcBlocks,
            uint bc7fOverrideFlags,
            out int failedCount)
        {
            failedCount = 0;
            if ((bc7Blocks.Length & 15) != 0 || astcBlocks.Length < bc7Blocks.Length)
                return false;

            int failed = 0;
            bool reverse = bc7Blocks.Overlaps(astcBlocks.Slice(0, bc7Blocks.Length), out int elementOffset) && elementOffset > 0;
            if (reverse)
            {
                for (int ofs = bc7Blocks.Length - 16; ofs >= 0; ofs -= 16)
                {
                    Bc7Block src = Bc7Block.FromBytes(bc7Blocks.Slice(ofs, 16));
                    if (!FastPackAstcFromBc7(astcBlocks.Slice(ofs, 16), in src, bc7fOverrideFlags))
                        failed++;
                }
            }
            else
            {
                for (int ofs = 0; ofs < bc7Blocks.Length; ofs += 16)
                {
                    Bc7Block src = Bc7Block.FromBytes(bc7Blocks.Slice(ofs, 16));
                    if (!FastPackAstcFromBc7(astcBlocks.Slice(ofs, 16), in src, bc7fOverrideFlags))
                        failed++;
                }
            }

            failedCount = failed;
            return true;
        }
    }
}
