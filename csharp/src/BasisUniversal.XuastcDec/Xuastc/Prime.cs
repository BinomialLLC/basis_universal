// Prime.cs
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

// C++: transcoder/basisu_transcoder.cpp , transcoder/basisu_transcoder_internal.h 
// Rust: rust/xuastc-dec/src/xuastc/prime.rs

using System;
using System.Diagnostics;
using System.Threading;
using BasisUniversal.AstcHelpers;

namespace BasisUniversal.XuastcDec.Xuastc
{
    /// <summary>
    /// One model family of the prior.
    /// C++: <c>arith::xuastc_ldr_prior_family</c> (basisu_transcoder.cpp) | Rust: <c>XuastcLdrPriorFamily</c>
    /// </summary>
    public readonly struct XuastcLdrPriorFamily : IEquatable<XuastcLdrPriorFamily>
    {
        /// <summary><c>Prime.PRIOR_SHAPE_*</c>.</summary>
        public readonly byte Shape;
        /// <summary>Size of the family's model array.</summary>
        public readonly byte NumModels;
        /// <summary>Total pseudo-count (strength) is <c>1 &lt;&lt; StrengthLog2</c>.</summary>
        public readonly byte StrengthLog2;
        /// <summary>Table / bell shapes: offset into <see cref="Prime.G_PRIOR_WEIGHTS"/>.</summary>
        public readonly byte TabOfs;
        /// <summary>Table length.</summary>
        public readonly byte TabLen;
        /// <summary>Table stride per model.</summary>
        public readonly byte TabStride;
        /// <summary>Table shape: offset into <see cref="Prime.G_PRIOR_CTX_SYMS"/> (0xFF = none).</summary>
        public readonly byte CtxOfs;
        /// <summary>Shape parameter p0.</summary>
        public readonly ushort P0;
        /// <summary>Shape parameter p1.</summary>
        public readonly ushort P1;
        /// <summary>Shape parameter p2.</summary>
        public readonly ushort P2;

        /// <summary>Constructs one prior family descriptor.</summary>
        public XuastcLdrPriorFamily(
            byte shape,
            byte numModels,
            byte strengthLog2,
            byte tabOfs,
            byte tabLen,
            byte tabStride,
            byte ctxOfs,
            ushort p0,
            ushort p1,
            ushort p2)
        {
            Shape = shape;
            NumModels = numModels;
            StrengthLog2 = strengthLog2;
            TabOfs = tabOfs;
            TabLen = tabLen;
            TabStride = tabStride;
            CtxOfs = ctxOfs;
            P0 = p0;
            P1 = p1;
            P2 = p2;
        }

        /// <inheritdoc />
        public bool Equals(XuastcLdrPriorFamily other) =>
            Shape == other.Shape
            && NumModels == other.NumModels
            && StrengthLog2 == other.StrengthLog2
            && TabOfs == other.TabOfs
            && TabLen == other.TabLen
            && TabStride == other.TabStride
            && CtxOfs == other.CtxOfs
            && P0 == other.P0
            && P1 == other.P1
            && P2 == other.P2;

        /// <inheritdoc />
        public override bool Equals(object? obj) => obj is XuastcLdrPriorFamily other && Equals(other);

        /// <inheritdoc />
        public override int GetHashCode()
        {
            var hc = new HashCode();
            hc.Add(Shape);
            hc.Add(NumModels);
            hc.Add(StrengthLog2);
            hc.Add(TabOfs);
            hc.Add(TabLen);
            hc.Add(TabStride);
            hc.Add(CtxOfs);
            hc.Add(P0);
            hc.Add(P1);
            hc.Add(P2);
            return hc.ToHashCode();
        }

        /// <summary>Value equality.</summary>
        public static bool operator ==(XuastcLdrPriorFamily left, XuastcLdrPriorFamily right) => left.Equals(right);

        /// <summary>Value inequality.</summary>
        public static bool operator !=(XuastcLdrPriorFamily left, XuastcLdrPriorFamily right) => !left.Equals(right);
    }

    /// <summary>
    /// The primed counts of every data model: model <c>k</c> (in family order) gets <c>Counts[Ofs[k]..Ofs[k + 1]]</c>.
    /// C++: <c>g_prior_counts</c> / <c>g_prior_count_ofs</c> (basisu_transcoder.cpp) | Rust: <c>XuastcLdrPriorCounts</c>
    /// </summary>
    public sealed class XuastcLdrPriorCounts
    {
        /// <summary>All 2933 counts, each in 1..=1024.</summary>
        internal readonly ushort[] Counts;
        /// <summary>Start of each model's counts; <c>Ofs[64] == 2933</c>.</summary>
        internal readonly ushort[] Ofs;

        internal XuastcLdrPriorCounts(ushort[] counts, ushort[] ofs)
        {
            Counts = counts;
            Ofs = ofs;
        }

        /// <summary>Read-only view of all 2933 counts, each in 1..=1024.</summary>
        public ReadOnlySpan<ushort> CountsSpan => Counts;

        /// <summary>Read-only view of the start offset of each model's counts (<c>OfsSpan[64] == 2933</c>).</summary>
        public ReadOnlySpan<ushort> OfsSpan => Ofs;

        /// <summary>Data model <paramref name="k"/>'s counts (family order), or <c>false</c> if <paramref name="k"/> is out of range.</summary>
        public bool TryGetModelCounts(int k, out ReadOnlySpan<ushort> counts)
        {
            if ((uint)k >= Prime.XUASTC_LDR_PRIOR_NUM_DATA_MODELS)
            {
                counts = ReadOnlySpan<ushort>.Empty;
                return false;
            }
            int start = Ofs[k];
            int end = Ofs[k + 1];
            counts = Counts.AsSpan(start, end - start);
            return true;
        }
    }

    /// <summary>
    /// Span views over all 14 data-model families and 5 bit-model families primed by <see cref="Prime.XuastcLdrPrimeModels"/>.
    /// Data models with 0 symbols are skipped.
    /// C++: <c>arith::xuastc_ldr_prior_models</c> (basisu_transcoder_internal.h) | Rust: <c>XuastcLdrPriorModels&lt;'a&gt;</c>
    /// </summary>
    public ref struct XuastcLdrPriorModels
    {
        /// <summary><c>[1]</c> block mode (<c>xuastc_mode</c>).</summary>
        public Span<ArithDataModel> Mode;
        /// <summary><c>[4]</c> solid colour DPCM (R, G, B, A).</summary>
        public Span<ArithDataModel> SolidDpcm;
        /// <summary><c>[17]</c> endpoint DPCM residuals (endpoint ISE ranges 4..=20).</summary>
        public Span<ArithDataModel> EndpointDpcm;
        /// <summary><c>[12]</c> weight DPCM residuals (weight ISE ranges 0..=11).</summary>
        public Span<ArithDataModel> WeightDpcm;
        /// <summary><c>[8]</c> base CEM index.</summary>
        public Span<ArithDataModel> Cem;
        /// <summary><c>[3]</c> subset count.</summary>
        public Span<ArithDataModel> Subset;
        /// <summary><c>[5]</c> dual plane channel.</summary>
        public Span<ArithDataModel> Ccs;
        /// <summary><c>[2]</c> grid size.</summary>
        public Span<ArithDataModel> GridSize;
        /// <summary><c>[3]</c> grid anisotropy.</summary>
        public Span<ArithDataModel> GridAniso;
        /// <summary><c>[1]</c> DCT run length (64 = EOB).</summary>
        public Span<ArithDataModel> DctRunLen;
        /// <summary><c>[1]</c> DCT AC magnitude - 1.</summary>
        public Span<ArithDataModel> DctCoeffMag;
        /// <summary><c>[2]</c> DCT DC (<c>DCT_MEAN_LEVELS0/1</c> levels).</summary>
        public Span<ArithDataModel> DctMean;
        /// <summary><c>[1]</c> endpoint reuse delta.</summary>
        public Span<ArithDataModel> EndpointReuseDelta;
        /// <summary><c>[4]</c> config reuse.</summary>
        public Span<ArithDataModel> ConfigReuse;
        /// <summary><c>[1]</c> <c>is_base_ofs</c>.</summary>
        public Span<ArithBitModel> IsBaseOfs;
        /// <summary><c>[1]</c> <c>use_dpcm_endpoints</c>.</summary>
        public Span<ArithBitModel> UseDpcmEndpoints;
        /// <summary><c>[4]</c> <c>use_dct</c>.</summary>
        public Span<ArithBitModel> UseDct;
        /// <summary><c>[4]</c> <c>endpoints_use_bc</c>.</summary>
        public Span<ArithBitModel> EndpointsUseBc;
        /// <summary><c>[4]</c> <c>use_part_hash</c>.</summary>
        public Span<ArithBitModel> UsePartHash;
    }

    /// <summary>
    /// One complete owned primed model set (64 data models + 14 bit models) used by the self-check and tests.
    /// Rust: <c>XuastcLdrPrimedModelSet</c>
    /// </summary>
    public sealed class XuastcLdrPrimedModelSet
    {
        /// <summary>The 64 data models in family order.</summary>
        public readonly ArithDataModel[] Data;
        /// <summary>The 14 bit models in family order.</summary>
        public readonly ArithBitModel[] Bits;

        private XuastcLdrPrimedModelSet(ArithDataModel[] data, ArithBitModel[] bits)
        {
            Data = data;
            Bits = bits;
        }

        /// <summary>
        /// Initializes every model like the decoder (<see cref="Prime.G_PRIOR_HASH_FAMILIES"/>) and, if
        /// <paramref name="primed"/>, primes them. If <paramref name="hybrid"/>, leaves weight DPCM (family 3) and
        /// DCT mean (family 11) uninitialized (0 symbols).
        /// C++: <c>xuastc_ldr_hash_primed_models</c> (basisu_transcoder.cpp) | Rust: <c>XuastcLdrPrimedModelSet::new</c>
        /// </summary>
        public static ArithError TryCreate(bool primed, bool hybrid, out XuastcLdrPrimedModelSet set)
        {
            var data = new ArithDataModel[Prime.XUASTC_LDR_PRIOR_NUM_DATA_MODELS];
            int idx = 0;
            for (int f = 0; f < Prime.G_PRIOR_HASH_FAMILIES.GetLength(0); f++)
            {
                int count = Prime.G_PRIOR_HASH_FAMILIES[f, 0];
                bool faster = Prime.G_PRIOR_HASH_FAMILIES[f, 2] != 0;
                for (int m = 0; m < count; m++)
                {
                    var model = new ArithDataModel();
                    if (!(hybrid && (f == 3 || f == 11)))
                    {
                        ArithError err = model.Init(Prime.XuastcLdrPriorNumSyms(f, m), faster);
                        if (err != ArithError.None)
                        {
                            set = new XuastcLdrPrimedModelSet(Array.Empty<ArithDataModel>(), Array.Empty<ArithBitModel>());
                            return err;
                        }
                    }
                    data[idx++] = model;
                }
            }
            var bits = ArithBitModel.CreateArray(Prime.XUASTC_LDR_PRIOR_NUM_BIT_MODELS);
            set = new XuastcLdrPrimedModelSet(data, bits);
            if (primed)
            {
                XuastcLdrPriorModels view = set.AsPriorModels();
                return Prime.XuastcLdrPrimeModelsUnchecked(ref view);
            }
            return ArithError.None;
        }

        /// <summary>Returns a <see cref="XuastcLdrPriorModels"/> span view over this model set.</summary>
        public XuastcLdrPriorModels AsPriorModels()
        {
            return new XuastcLdrPriorModels
            {
                Mode = Data.AsSpan(0, 1),
                SolidDpcm = Data.AsSpan(1, 4),
                EndpointDpcm = Data.AsSpan(5, 17),
                WeightDpcm = Data.AsSpan(22, 12),
                Cem = Data.AsSpan(34, 8),
                Subset = Data.AsSpan(42, 3),
                Ccs = Data.AsSpan(45, 5),
                GridSize = Data.AsSpan(50, 2),
                GridAniso = Data.AsSpan(52, 3),
                DctRunLen = Data.AsSpan(55, 1),
                DctCoeffMag = Data.AsSpan(56, 1),
                DctMean = Data.AsSpan(57, 2),
                EndpointReuseDelta = Data.AsSpan(59, 1),
                ConfigReuse = Data.AsSpan(60, 4),
                IsBaseOfs = Bits.AsSpan(0, 1),
                UseDpcmEndpoints = Bits.AsSpan(1, 1),
                UseDct = Bits.AsSpan(2, 4),
                EndpointsUseBc = Bits.AsSpan(6, 4),
                UsePartHash = Bits.AsSpan(10, 4),
            };
        }

        /// <summary>
        /// FNV-1a 64 of the complete state: every data model in family order, then every bit model.
        /// C++: <c>xuastc_ldr_hash_primed_models</c> (basisu_transcoder.cpp)
        /// </summary>
        public ulong HashState()
        {
            ulong h = Arith.FNV1A_64_OFFSET_BASIS;
            for (int i = 0; i < Data.Length; i++)
                h = Data[i].HashState(h);
            for (int i = 0; i < Bits.Length; i++)
                h = Bits[i].HashState(h);
            return h;
        }

        /// <summary>Deep copy.</summary>
        public XuastcLdrPrimedModelSet Clone()
        {
            var data = new ArithDataModel[Data.Length];
            for (int i = 0; i < Data.Length; i++)
                data[i] = Data[i].Clone();
            var bits = new ArithBitModel[Bits.Length];
            Array.Copy(Bits, bits, Bits.Length);
            return new XuastcLdrPrimedModelSet(data, bits);
        }

        /// <summary>Element-wise state equality.</summary>
        public bool ContentEquals(XuastcLdrPrimedModelSet? other)
        {
            if (other is null || Data.Length != other.Data.Length || Bits.Length != other.Bits.Length)
                return false;
            for (int i = 0; i < Data.Length; i++)
            {
                if (!Data[i].ContentEquals(other.Data[i]))
                    return false;
            }
            return Bits.AsSpan().SequenceEqual(other.Bits);
        }
    }

    /// <summary>
    /// The single (non-array) models of a primed stripe.
    /// C++: <c>astc_ldr_t::xuastc_ldr_primed_single_models</c> (basisu_transcoder.cpp) | Rust: <c>XuastcLdrPrimedSingleModels</c>
    /// </summary>
    public sealed class XuastcLdrPrimedSingleModels
    {
        /// <summary><c>mode_model</c> (6 symbols).</summary>
        public ArithDataModel Mode = new ArithDataModel();
        /// <summary><c>dct_run_len_model</c> (65 symbols).</summary>
        public ArithDataModel DctRunLen = new ArithDataModel();
        /// <summary><c>dct_coeff_mag</c> (255 symbols).</summary>
        public ArithDataModel DctCoeffMag = new ArithDataModel();
        /// <summary><c>endpoint_reuse_delta_model</c> (32 symbols).</summary>
        public ArithDataModel EndpointReuseDelta = new ArithDataModel();
        /// <summary><c>is_base_ofs_model</c>.</summary>
        public ArithBitModel IsBaseOfs = ArithBitModel.Create();
        /// <summary><c>use_dpcm_endpoints_model</c>.</summary>
        public ArithBitModel UseDpcmEndpoints = ArithBitModel.Create();
    }

    /// <summary>
    /// The array models of a stripe primed in place by <see cref="Prime.XuastcLdrPrimeStripeModels"/>.
    /// C++: pointer arguments of <c>xuastc_ldr_prime_stripe_models</c> (basisu_transcoder.cpp) | Rust: <c>XuastcLdrStripeArrayModels&lt;'a&gt;</c>
    /// </summary>
    public ref struct XuastcLdrStripeArrayModels
    {
        /// <summary><c>solid_color_dpcm_model[4]</c>.</summary>
        public Span<ArithDataModel> SolidDpcm;
        /// <summary><c>dpcm_endpoint_models[17]</c>.</summary>
        public Span<ArithDataModel> EndpointDpcm;
        /// <summary><c>raw_weight_models[12]</c> (uninitialized in hybrid stripes: skipped).</summary>
        public Span<ArithDataModel> WeightDpcm;
        /// <summary><c>cem_index_model[8]</c>.</summary>
        public Span<ArithDataModel> Cem;
        /// <summary><c>subset_index_model[3]</c>.</summary>
        public Span<ArithDataModel> Subset;
        /// <summary><c>ccs_index_model[5]</c>.</summary>
        public Span<ArithDataModel> Ccs;
        /// <summary><c>grid_size_model[2]</c>.</summary>
        public Span<ArithDataModel> GridSize;
        /// <summary><c>grid_aniso_model[3]</c>.</summary>
        public Span<ArithDataModel> GridAniso;
        /// <summary><c>weight_mean_models[2]</c> (uninitialized in hybrid stripes: skipped).</summary>
        public Span<ArithDataModel> DctMean;
        /// <summary><c>config_reuse_model[4]</c>.</summary>
        public Span<ArithDataModel> ConfigReuse;
        /// <summary><c>use_dct_model[4]</c>.</summary>
        public Span<ArithBitModel> UseDct;
        /// <summary><c>endpoints_use_bc_models[4]</c>.</summary>
        public Span<ArithBitModel> UseBc;
        /// <summary><c>use_part_hash_model[4]</c>.</summary>
        public Span<ArithBitModel> UsePartHash;
    }

    /// <summary>
    /// XUASTC LDR model priming ("prior set 0", striped containers flags bit 0, syntaxes 3 and 4) and its
    /// golden-hash self-check (<c>0xAD08C07FA7083F41</c>).
    /// C++: <c>basist::arith</c> (basisu_transcoder.cpp) | Rust: <c>xuastc::prime</c>
    /// </summary>
    public static class Prime
    {
        /// <summary>Prior shape: DPCM residuals with wrap-around.</summary>
        public const byte PRIOR_SHAPE_DPCM = 0;
        /// <summary>Prior shape: weight table (1 past its end) plus p0 on context symbol.</summary>
        public const byte PRIOR_SHAPE_TABLE = 1;
        /// <summary>Prior shape: DCT run lengths geometric with ratio p0/4096; EOB gets 2/5 of total.</summary>
        public const byte PRIOR_SHAPE_RUN = 2;
        /// <summary>Prior shape: DCT AC magnitudes <c>2^24 / (m * m * (m + 3) / 4 + 1)</c>.</summary>
        public const byte PRIOR_SHAPE_MAG = 3;
        /// <summary>Prior shape: bell around centre.</summary>
        public const byte PRIOR_SHAPE_BELL = 4;

        /// <summary>C++: <c>astc_helpers::TOTAL_ENDPOINT_ISE_RANGES</c> (17).</summary>
        public const int TOTAL_ENDPOINT_ISE_RANGES = (int)AstcConstants.TOTAL_ENDPOINT_ISE_RANGES;
        /// <summary>C++: <c>astc_helpers::TOTAL_WEIGHT_ISE_RANGES</c> (12).</summary>
        public const int TOTAL_WEIGHT_ISE_RANGES = (int)AstcConstants.TOTAL_WEIGHT_ISE_RANGES;
        /// <summary>C++: <c>astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE</c> (4).</summary>
        public const int FIRST_VALID_ENDPOINT_ISE_RANGE = (int)AstcConstants.FIRST_VALID_ENDPOINT_ISE_RANGE;
        /// <summary>C++: <c>astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE</c> (0).</summary>
        public const int FIRST_VALID_WEIGHT_ISE_RANGE = (int)AstcConstants.FIRST_VALID_WEIGHT_ISE_RANGE;

        /// <summary>C++: <c>astc_ldr_t::xuastc_mode::cMODE_TOTAL</c> (basisu_transcoder_internal.h).</summary>
        public const ushort XUASTC_MODE_TOTAL = 6;
        /// <summary>C++: <c>astc_ldr_t::OTM_NUM_CEMS</c> (basisu_transcoder_internal.h).</summary>
        public const ushort OTM_NUM_CEMS = 14;
        /// <summary>C++: <c>astc_ldr_t::OTM_NUM_SUBSETS</c> (basisu_transcoder_internal.h).</summary>
        public const ushort OTM_NUM_SUBSETS = 3;
        /// <summary>C++: <c>astc_ldr_t::OTM_NUM_CCS</c> (basisu_transcoder_internal.h).</summary>
        public const ushort OTM_NUM_CCS = 5;
        /// <summary>C++: <c>astc_ldr_t::OTM_NUM_GRID_SIZES</c> (basisu_transcoder_internal.h).</summary>
        public const ushort OTM_NUM_GRID_SIZES = 2;
        /// <summary>C++: <c>astc_ldr_t::OTM_NUM_GRID_ANISOS</c> (basisu_transcoder_internal.h).</summary>
        public const ushort OTM_NUM_GRID_ANISOS = 3;
        /// <summary>C++: <c>astc_ldr_t::DCT_MEAN_LEVELS0</c> (basisu_transcoder_internal.h).</summary>
        public const uint DCT_MEAN_LEVELS0 = 9u;
        /// <summary>C++: <c>astc_ldr_t::DCT_MEAN_LEVELS1</c> (basisu_transcoder_internal.h).</summary>
        public const uint DCT_MEAN_LEVELS1 = 33u;
        /// <summary>C++: <c>astc_6x6_hdr::NUM_REUSE_XY_DELTAS</c>.</summary>
        public const ushort NUM_REUSE_XY_DELTAS = 32;
        /// <summary>C++: <c>astc_ldr_t::cMaxConfigReuseNeighbors</c> (basisu_transcoder_internal.h).</summary>
        public const ushort MAX_CONFIG_REUSE_NEIGHBORS = 3;
        /// <summary>DCT run length alphabet (64 = EOB), basisu_transcoder.cpp.</summary>
        public const uint DCT_RUN_LEN_SYMS = 65u;
        /// <summary>DCT AC magnitude alphabet, basisu_transcoder.cpp.</summary>
        public const uint DCT_COEFF_MAG_SYMS = 255u;

        /// <summary>C++: <c>arith::XUASTC_LDR_PRIOR_NUM_DATA_MODELS</c> (basisu_transcoder.cpp).</summary>
        public const int XUASTC_LDR_PRIOR_NUM_DATA_MODELS = 64;
        /// <summary>C++: <c>arith::XUASTC_LDR_PRIOR_NUM_BIT_MODELS</c> (basisu_transcoder.cpp).</summary>
        public const int XUASTC_LDR_PRIOR_NUM_BIT_MODELS = 14;
        /// <summary>C++: <c>arith::XUASTC_LDR_PRIOR_NUM_COUNTS</c> (basisu_transcoder.cpp).</summary>
        public const int XUASTC_LDR_PRIOR_NUM_COUNTS = 2933;
        /// <summary>C++: <c>arith::XUASTC_LDR_PRIMED_MODELS_GOLDEN_HASH</c> (basisu_transcoder.cpp).</summary>
        public const ulong XUASTC_LDR_PRIMED_MODELS_GOLDEN_HASH = 0xAD08C07FA7083F41ul;
        /// <summary>Total pseudo-count of every primed bit model. C++: <c>BIT_STRENGTH</c> (basisu_transcoder.cpp).</summary>
        public const uint BIT_STRENGTH = 16u;

        /// <summary>C++: <c>arith::g_prior_weights</c> (basisu_transcoder.cpp).</summary>
        internal static readonly ushort[] G_PRIOR_WEIGHTS =
        {
            64, 927, 2, 2, 2, 3, // [0] mode: SOLID, RAW, REUSE L/U/D, RUN
            60, 2, 2, 2, 60, 2, 60, 2, 60, 2, 2, 2, 60, 2, // [6] CEM: common LDR CEMs 0/4/6/8/12
            4, 2, 1, // [20] subset count
            100, 40, 30, 10, 1, // [23] CCS
            15, 15, // [28] grid size
            3, 2, 2, // [30] grid anisotropy
            4096, 3862, 3236, 2411, 1597, 940, 492, 229, 95, 35, 11, 3, 1, // [33] DCT mean bell
            345, 74, 49, 44, 23, 32, 63, 116, 45, 19, 12, 10, 9, 12, 15, 19, 16, 10, 8, 6, 6, 7, 8, 8, 8, 7, 5, 5, 5, 5, 5,
            6, // [46] endpoint reuse delta (g_reuse_xy_deltas order)
            45, 40, 57, 857, 342, 81, 55, 522, 101, 288, 48, 563, 582, 122, 24, 272, // [78] config reuse per context
        };

        /// <summary>C++: <c>arith::g_prior_ctx_syms</c> (basisu_transcoder.cpp).</summary>
        internal static readonly byte[] G_PRIOR_CTX_SYMS =
        {
            0, 4, 6, 8, 9, 10, 12, 13, // [0] CEM
            0, 0xFF, 0xFF, 0xFF, 0xFF, // [8] CCS
            0, 1, 2, // [13] previous value is the context
        };

        /// <summary>The 14 data model families in <see cref="XuastcLdrPriorModels"/> order. C++: <c>g_prior_families</c> (basisu_transcoder.cpp).</summary>
        internal static readonly XuastcLdrPriorFamily[] G_PRIOR_FAMILIES =
        {
            new XuastcLdrPriorFamily(PRIOR_SHAPE_TABLE, 1, 5, 0, 6, 0, 0xFF, 0, 0, 0),
            new XuastcLdrPriorFamily(PRIOR_SHAPE_DPCM, 4, 10, 0, 0, 0, 0xFF, 2339, 0, 3),
            new XuastcLdrPriorFamily(PRIOR_SHAPE_DPCM, (byte)TOTAL_ENDPOINT_ISE_RANGES, 10, 0, 0, 0, 0xFF, 1282, 198, 4),
            new XuastcLdrPriorFamily(PRIOR_SHAPE_DPCM, (byte)TOTAL_WEIGHT_ISE_RANGES, 7, 0, 0, 0, 0xFF, 1854, 403, 0),
            new XuastcLdrPriorFamily(PRIOR_SHAPE_TABLE, 8, 4, 6, 14, 0, 0, 700, 0, 0),
            new XuastcLdrPriorFamily(PRIOR_SHAPE_TABLE, (byte)OTM_NUM_SUBSETS, 4, 20, 3, 0, 13, 4, 0, 0),
            new XuastcLdrPriorFamily(PRIOR_SHAPE_TABLE, (byte)OTM_NUM_CCS, 4, 23, 5, 0, 8, 500, 0, 0),
            new XuastcLdrPriorFamily(PRIOR_SHAPE_TABLE, (byte)OTM_NUM_GRID_SIZES, 4, 28, 2, 0, 13, 70, 0, 0),
            new XuastcLdrPriorFamily(PRIOR_SHAPE_TABLE, (byte)OTM_NUM_GRID_ANISOS, 4, 30, 3, 0, 13, 4, 0, 0),
            new XuastcLdrPriorFamily(PRIOR_SHAPE_RUN, 1, 10, 0, 0, 0, 0xFF, 1438, 0, 0),
            new XuastcLdrPriorFamily(PRIOR_SHAPE_MAG, 1, 10, 0, 0, 0, 0xFF, 0, 0, 0),
            new XuastcLdrPriorFamily(PRIOR_SHAPE_BELL, 2, 8, 33, 13, 0, 0xFF, 0, 0, 0),
            new XuastcLdrPriorFamily(PRIOR_SHAPE_TABLE, 1, 8, 46, 32, 0, 0xFF, 0, 0, 0),
            new XuastcLdrPriorFamily(PRIOR_SHAPE_TABLE, 4, 4, 78, 4, 4, 0xFF, 0, 0, 0),
        };

        /// <summary>C++: <c>arith::g_prior_hash_families</c> (basisu_transcoder.cpp).</summary>
        internal static readonly ushort[,] G_PRIOR_HASH_FAMILIES =
        {
            { 1, XUASTC_MODE_TOTAL, 0 },
            { 4, 256, 1 },
            { (ushort)TOTAL_ENDPOINT_ISE_RANGES, 0, 0 },
            { (ushort)TOTAL_WEIGHT_ISE_RANGES, 1, 0 },
            { 8, OTM_NUM_CEMS, 0 },
            { OTM_NUM_SUBSETS, OTM_NUM_SUBSETS, 0 },
            { OTM_NUM_CCS, OTM_NUM_CCS, 0 },
            { OTM_NUM_GRID_SIZES, OTM_NUM_GRID_SIZES, 0 },
            { OTM_NUM_GRID_ANISOS, OTM_NUM_GRID_ANISOS, 0 },
            { 1, 65, 0 },
            { 1, 255, 0 },
            { 2, 0xFFFF, 0 },
            { 1, NUM_REUSE_XY_DELTAS, 0 },
            { 4, MAX_CONFIG_REUSE_NEIGHBORS + 1, 0 },
        };

        /// <summary>Bit model family sizes. C++: <c>s_bit_family_sizes</c> (basisu_transcoder.cpp).</summary>
        internal static readonly int[] BIT_FAMILY_SIZES = { 1, 1, 4, 4, 4 };

        /// <summary>P(1) in percent per bit model in family order. C++: <c>s_bit_p1_percent</c> (basisu_transcoder.cpp).</summary>
        internal static readonly byte[] BIT_P1_PERCENT =
        {
            3,  // is_base_ofs
            98, // use_dpcm_endpoints
            16, 64, 56, 95, // use_dct
            23, 61, 60, 82, // endpoints_use_bc
            31, 31, 31, 31, // use_part_hash
        };

        private static readonly Lazy<XuastcLdrPriorCounts> s_priorCounts =
            new Lazy<XuastcLdrPriorCounts>(InitPriorCounts, LazyThreadSafetyMode.ExecutionAndPublication);

        private static readonly Lazy<bool> s_selfCheck =
            new Lazy<bool>(() => XuastcLdrHashPrimedModels() == XUASTC_LDR_PRIMED_MODELS_GOLDEN_HASH, LazyThreadSafetyMode.ExecutionAndPublication);

        /// <summary>The primed counts of every data model (initialized once, thread-safely).</summary>
        public static XuastcLdrPriorCounts G_PRIOR_COUNTS => s_priorCounts.Value;

        /// <summary>
        /// Alphabet size of data model <paramref name="m"/> of family <paramref name="f"/> (0 if out of range).
        /// C++: <c>arith::xuastc_ldr_prior_num_syms</c> (basisu_transcoder.cpp)
        /// </summary>
        public static uint XuastcLdrPriorNumSyms(int f, int m)
        {
            if ((uint)f >= (uint)G_PRIOR_HASH_FAMILIES.GetLength(0))
                return 0u;
            int famCount = G_PRIOR_HASH_FAMILIES[f, 0];
            if ((uint)m >= (uint)famCount)
                return 0u;
            ushort kind = G_PRIOR_HASH_FAMILIES[f, 1];
            return kind switch
            {
                0 => AstcTables.G_BISE_LEVELS[FIRST_VALID_ENDPOINT_ISE_RANGE + m],
                1 => AstcTables.G_BISE_LEVELS[FIRST_VALID_WEIGHT_ISE_RANGE + m],
                0xFFFF => m != 0 ? DCT_MEAN_LEVELS1 : DCT_MEAN_LEVELS0,
                _ => kind,
            };
        }

        /// <summary>
        /// <c>c1 = clamp((p1% * 16 + 50) / 100, 1, 15)</c>, <c>c0 = 16 - c1</c> for bit model <paramref name="k"/>.
        /// C++: bit model loop of <c>xuastc_ldr_prime_models_internal</c> (basisu_transcoder.cpp)
        /// </summary>
        public static bool TryGetPriorBitCounts(int k, out uint c0, out uint c1)
        {
            if ((uint)k >= (uint)BIT_P1_PERCENT.Length)
            {
                c0 = 0u;
                c1 = 0u;
                return false;
            }
            uint p = BIT_P1_PERCENT[k];
            uint v = (p * BIT_STRENGTH + 50u) / 100u;
            if (v < 1u)
                v = 1u;
            else if (v > BIT_STRENGTH - 1u)
                v = BIT_STRENGTH - 1u;
            c1 = v;
            c0 = BIT_STRENGTH - c1;
            return true;
        }

        /// <summary>
        /// Builds the 2933 primed counts table identically to C++ <c>xuastc_ldr_init_prior_counts</c> (basisu_transcoder.cpp).
        /// </summary>
        private static XuastcLdrPriorCounts InitPriorCounts()
        {
            DetOps.EnsureFpEnvironmentChecked();

            const int MaxPrimedSyms = 256;
            var counts = new ushort[XUASTC_LDR_PRIOR_NUM_COUNTS];
            var ofs = new ushort[XUASTC_LDR_PRIOR_NUM_DATA_MODELS + 1];
            var w = new uint[MaxPrimedSyms];
            int numCounts = 0;
            int modelIndex = 0;

            for (int f = 0; f < G_PRIOR_FAMILIES.Length; f++)
            {
                XuastcLdrPriorFamily fam = G_PRIOR_FAMILIES[f];
                Debug.Assert(fam.NumModels == G_PRIOR_HASH_FAMILIES[f, 0]);
                for (int m = 0; m < fam.NumModels; m++)
                {
                    int n = (int)XuastcLdrPriorNumSyms(f, m);
                    Debug.Assert(n >= 2 && n <= MaxPrimedSyms && numCounts + n <= XUASTC_LDR_PRIOR_NUM_COUNTS);
                    Debug.Assert(modelIndex < XUASTC_LDR_PRIOR_NUM_DATA_MODELS);

                    switch (fam.Shape)
                    {
                        case PRIOR_SHAPE_DPCM:
                        {
                            uint rho = (uint)fam.P0 + (uint)fam.P1 * Arith.FloorLog2I((uint)n);
                            Debug.Assert(rho < 4096u);
                            uint g = 4096u;
                            int half = n >> 1;
                            for (int d = 0; d <= half; d++)
                            {
                                w[d] = g + fam.P2;
                                if (d != 0)
                                    w[n - d] = g + fam.P2;
                                g = (g * rho) >> 12;
                            }
                            break;
                        }
                        case PRIOR_SHAPE_TABLE:
                        {
                            int baseIdx = fam.TabOfs + m * fam.TabStride;
                            for (int i = 0; i < n; i++)
                                w[i] = i < fam.TabLen ? G_PRIOR_WEIGHTS[baseIdx + i] : 1u;
                            byte ctxSym = fam.CtxOfs == 0xFF ? (byte)0xFF : G_PRIOR_CTX_SYMS[fam.CtxOfs + m];
                            if (ctxSym < n)
                                w[ctxSym] += fam.P0;
                            break;
                        }
                        case PRIOR_SHAPE_RUN:
                        {
                            uint g = 4096u;
                            uint total = 0u;
                            for (int i = 0; i < n - 1; i++)
                            {
                                w[i] = g;
                                total += g;
                                g = (g * fam.P0) >> 12;
                            }
                            w[n - 1] = (total * 2u) / 5u;
                            break;
                        }
                        case PRIOR_SHAPE_MAG:
                        {
                            for (int i = 0; i < n; i++)
                            {
                                uint mag = (uint)(i + 1);
                                w[i] = (1u << 24) / (mag * mag * (mag + 3u) / 4u + 1u);
                            }
                            break;
                        }
                        case PRIOR_SHAPE_BELL:
                        {
                            int last = fam.TabLen - 1;
                            for (int j = 0; j < n; j++)
                            {
                                int a = 2 * j;
                                int b = n - 1;
                                int dist2 = a >= b ? (a - b) : (b - a);
                                int k = (dist2 * 25 + n) / (2 * n);
                                w[j] = G_PRIOR_WEIGHTS[fam.TabOfs + (k < last ? k : last)];
                            }
                            break;
                        }
                        default:
                            throw new InvalidOperationException("Unknown XUASTC LDR prior shape.");
                    }

                    ulong strength = 1ul << fam.StrengthLog2;
                    ulong totalWeight = 0ul;
                    for (int i = 0; i < n; i++)
                        totalWeight += w[i];
                    Debug.Assert(totalWeight != 0ul);

                    ofs[modelIndex] = (ushort)numCounts;
                    for (int i = 0; i < n; i++)
                    {
                        ushort c = (ushort)((w[i] * strength + (totalWeight >> 1)) / totalWeight);
                        counts[numCounts++] = c != 0 ? c : (ushort)1;
                    }
                    modelIndex++;
                }
            }

            Debug.Assert(modelIndex == XUASTC_LDR_PRIOR_NUM_DATA_MODELS && numCounts == XUASTC_LDR_PRIOR_NUM_COUNTS);
            ofs[modelIndex] = (ushort)numCounts;
            return new XuastcLdrPriorCounts(counts, ofs);
        }

        private static ArithError ValidateDataFamily(
            Span<ArithDataModel> slice,
            int expectedModels,
            XuastcLdrPriorCounts priorCounts,
            ref int modelIdx)
        {
            if (slice.Length != expectedModels)
                return ArithError.PrimeFamilySize;
            for (int i = 0; i < slice.Length; i++)
            {
                ArithDataModel model = slice[i];
                if (model is null)
                    return ArithError.PrimeAlphabetMismatch;
                int n = (int)model.GetNumDataSyms();
                int want = priorCounts.TryGetModelCounts(modelIdx, out ReadOnlySpan<ushort> expected)
                    ? expected.Length
                    : 0;
                if (n != 0 && n != want)
                    return ArithError.PrimeAlphabetMismatch;
                modelIdx++;
            }
            return ArithError.None;
        }

        private static ArithError PrimeDataFamily(
            Span<ArithDataModel> slice,
            XuastcLdrPriorCounts priorCounts,
            ref int modelIdx)
        {
            for (int i = 0; i < slice.Length; i++)
            {
                ArithDataModel model = slice[i];
                if (model.GetNumDataSyms() != 0u)
                {
                    if (!priorCounts.TryGetModelCounts(modelIdx, out ReadOnlySpan<ushort> counts))
                        return ArithError.PrimeAlphabetMismatch;
                    ArithError err = model.Prime(counts);
                    if (err != ArithError.None)
                        return err;
                }
                modelIdx++;
            }
            return ArithError.None;
        }

        private static ArithError PrimeBitFamily(Span<ArithBitModel> slice, ref int bitIdx)
        {
            for (int i = 0; i < slice.Length; i++)
            {
                if (!TryGetPriorBitCounts(bitIdx, out uint c0, out uint c1))
                    return ArithError.PrimeFamilySize;
                ArithError err = slice[i].Prime(c0, c1);
                if (err != ArithError.None)
                    return err;
                bitIdx++;
            }
            return ArithError.None;
        }

        internal static ArithError XuastcLdrPrimeModelsUnchecked(ref XuastcLdrPriorModels models)
        {
            XuastcLdrPriorCounts priorCounts = G_PRIOR_COUNTS;

            // Validate everything before mutating any model (atomic on error).
            int k = 0;
            ArithError err;
            if ((err = ValidateDataFamily(models.Mode, G_PRIOR_FAMILIES[0].NumModels, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = ValidateDataFamily(models.SolidDpcm, G_PRIOR_FAMILIES[1].NumModels, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = ValidateDataFamily(models.EndpointDpcm, G_PRIOR_FAMILIES[2].NumModels, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = ValidateDataFamily(models.WeightDpcm, G_PRIOR_FAMILIES[3].NumModels, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = ValidateDataFamily(models.Cem, G_PRIOR_FAMILIES[4].NumModels, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = ValidateDataFamily(models.Subset, G_PRIOR_FAMILIES[5].NumModels, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = ValidateDataFamily(models.Ccs, G_PRIOR_FAMILIES[6].NumModels, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = ValidateDataFamily(models.GridSize, G_PRIOR_FAMILIES[7].NumModels, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = ValidateDataFamily(models.GridAniso, G_PRIOR_FAMILIES[8].NumModels, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = ValidateDataFamily(models.DctRunLen, G_PRIOR_FAMILIES[9].NumModels, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = ValidateDataFamily(models.DctCoeffMag, G_PRIOR_FAMILIES[10].NumModels, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = ValidateDataFamily(models.DctMean, G_PRIOR_FAMILIES[11].NumModels, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = ValidateDataFamily(models.EndpointReuseDelta, G_PRIOR_FAMILIES[12].NumModels, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = ValidateDataFamily(models.ConfigReuse, G_PRIOR_FAMILIES[13].NumModels, priorCounts, ref k)) != ArithError.None) return err;

            if (models.IsBaseOfs.Length != BIT_FAMILY_SIZES[0]
                || models.UseDpcmEndpoints.Length != BIT_FAMILY_SIZES[1]
                || models.UseDct.Length != BIT_FAMILY_SIZES[2]
                || models.EndpointsUseBc.Length != BIT_FAMILY_SIZES[3]
                || models.UsePartHash.Length != BIT_FAMILY_SIZES[4])
            {
                return ArithError.PrimeFamilySize;
            }

            // Apply priming.
            k = 0;
            if ((err = PrimeDataFamily(models.Mode, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = PrimeDataFamily(models.SolidDpcm, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = PrimeDataFamily(models.EndpointDpcm, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = PrimeDataFamily(models.WeightDpcm, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = PrimeDataFamily(models.Cem, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = PrimeDataFamily(models.Subset, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = PrimeDataFamily(models.Ccs, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = PrimeDataFamily(models.GridSize, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = PrimeDataFamily(models.GridAniso, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = PrimeDataFamily(models.DctRunLen, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = PrimeDataFamily(models.DctCoeffMag, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = PrimeDataFamily(models.DctMean, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = PrimeDataFamily(models.EndpointReuseDelta, priorCounts, ref k)) != ArithError.None) return err;
            if ((err = PrimeDataFamily(models.ConfigReuse, priorCounts, ref k)) != ArithError.None) return err;

            int bk = 0;
            if ((err = PrimeBitFamily(models.IsBaseOfs, ref bk)) != ArithError.None) return err;
            if ((err = PrimeBitFamily(models.UseDpcmEndpoints, ref bk)) != ArithError.None) return err;
            if ((err = PrimeBitFamily(models.UseDct, ref bk)) != ArithError.None) return err;
            if ((err = PrimeBitFamily(models.EndpointsUseBc, ref bk)) != ArithError.None) return err;
            if ((err = PrimeBitFamily(models.UsePartHash, ref bk)) != ArithError.None) return err;

            return ArithError.None;
        }

        /// <summary>
        /// Primes a complete model set and hashes its state (FNV-1a 64); returns 0 if priming failed.
        /// C++: <c>arith::xuastc_ldr_hash_primed_models</c> (basisu_transcoder.cpp)
        /// </summary>
        public static ulong XuastcLdrHashPrimedModels()
        {
            if (XuastcLdrPrimedModelSet.TryCreate(true, false, out XuastcLdrPrimedModelSet set) != ArithError.None)
                return 0ul;
            return set.HashState();
        }

        /// <summary>
        /// True if the primed state hashes to <see cref="XUASTC_LDR_PRIMED_MODELS_GOLDEN_HASH"/>; computed once per process.
        /// C++: <c>arith::xuastc_ldr_prime_models_self_check</c> (basisu_transcoder.cpp)
        /// </summary>
        public static bool XuastcLdrPrimeModelsSelfCheck() => s_selfCheck.Value;

        /// <summary>
        /// Primes a stripe's models with prior set 0 (only initial counts change; update schedules stay).
        /// Models with 0 symbols are skipped. Fails closed if the golden-hash self-check fails.
        /// C++: <c>arith::xuastc_ldr_prime_models</c> (basisu_transcoder.cpp)
        /// </summary>
        public static ArithError XuastcLdrPrimeModels(ref XuastcLdrPriorModels models)
        {
            if (!XuastcLdrPrimeModelsSelfCheck())
                return ArithError.PrimeSelfCheckFailed;
            return XuastcLdrPrimeModelsUnchecked(ref models);
        }

        /// <summary>
        /// Primes a stripe's array models in place and returns the freshly initialized &amp; primed single models.
        /// C++: <c>astc_ldr_t::xuastc_ldr_prime_stripe_models</c> (basisu_transcoder.cpp)
        /// </summary>
        public static ArithError XuastcLdrPrimeStripeModels(
            ref XuastcLdrStripeArrayModels arrayModels,
            out XuastcLdrPrimedSingleModels singles)
        {
            singles = new XuastcLdrPrimedSingleModels();
            ArithError err;
            if ((err = singles.Mode.Init(XUASTC_MODE_TOTAL, false)) != ArithError.None) return err;
            if ((err = singles.DctRunLen.Init(DCT_RUN_LEN_SYMS, false)) != ArithError.None) return err;
            if ((err = singles.DctCoeffMag.Init(DCT_COEFF_MAG_SYMS, false)) != ArithError.None) return err;
            if ((err = singles.EndpointReuseDelta.Init(NUM_REUSE_XY_DELTAS, false)) != ArithError.None) return err;

            // Wrap the 4 single ArithDataModel references and 2 single ArithBitModel values into length-1 spans.
            var singleData = new ArithDataModel[4]
            {
                singles.Mode,
                singles.DctRunLen,
                singles.DctCoeffMag,
                singles.EndpointReuseDelta,
            };
            Span<ArithBitModel> singleBits = stackalloc ArithBitModel[2];
            singleBits[0] = singles.IsBaseOfs;
            singleBits[1] = singles.UseDpcmEndpoints;

            var m = new XuastcLdrPriorModels
            {
                Mode = singleData.AsSpan(0, 1),
                SolidDpcm = arrayModels.SolidDpcm,
                EndpointDpcm = arrayModels.EndpointDpcm,
                WeightDpcm = arrayModels.WeightDpcm,
                Cem = arrayModels.Cem,
                Subset = arrayModels.Subset,
                Ccs = arrayModels.Ccs,
                GridSize = arrayModels.GridSize,
                GridAniso = arrayModels.GridAniso,
                DctRunLen = singleData.AsSpan(1, 1),
                DctCoeffMag = singleData.AsSpan(2, 1),
                DctMean = arrayModels.DctMean,
                EndpointReuseDelta = singleData.AsSpan(3, 1),
                ConfigReuse = arrayModels.ConfigReuse,
                IsBaseOfs = singleBits.Slice(0, 1),
                UseDpcmEndpoints = singleBits.Slice(1, 1),
                UseDct = arrayModels.UseDct,
                EndpointsUseBc = arrayModels.UseBc,
                UsePartHash = arrayModels.UsePartHash,
            };

            err = XuastcLdrPrimeModels(ref m);
            if (err != ArithError.None)
                return err;

            singles.IsBaseOfs = singleBits[0];
            singles.UseDpcmEndpoints = singleBits[1];
            return ArithError.None;
        }
    }
}
