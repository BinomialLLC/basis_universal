// Dct.cs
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

// C++: transcoder/basisu_transcoder.cpp (grid_weight_dct),
//      transcoder/basisu_transcoder_internal.h,
//      transcoder/basisu_idct_scalar.h (idct_2d_scalar, idct_weight_index_scalar)
// Rust: rust/xuastc-dec/src/xuastc/dct.rs

using System;
using System.Diagnostics;
using System.Runtime.CompilerServices;
using BasisUniversal.AstcHelpers;

namespace BasisUniversal.XuastcDec.Xuastc
{
    /// <summary>
    /// Why a weight plane could not be reconstructed by <see cref="GridWeightDct"/>.
    /// Rust: <c>xuastc::dct::DctError</c>
    /// </summary>
    public enum DctError
    {
        /// <summary>Success (no error).</summary>
        None = 0,
        /// <summary>The block size is not 4..=12 x 4..=12.</summary>
        InvalidBlockSize = 1,
        /// <summary>The grid is not in the block size's DCT table (outside 2..=block dims, or more than 64 weights).</summary>
        InvalidGridDims = 2,
        /// <summary><c>PlaneIndex</c> is not below the plane count, or the planes' weights exceed 64.</summary>
        InvalidPlane = 3,
        /// <summary>The weight ISE range is not 0..=11.</summary>
        InvalidWeightRange = 4,
        /// <summary>A zero run moves past the last coefficient (<c>run + position &gt; grid weights</c>).</summary>
        RunOverflow = 5,
        /// <summary>The output slice is shorter than <c>grid weights * planes</c>.</summary>
        OutputTooSmall = 6,
    }

    /// <summary>Formatting and classification helpers for <see cref="DctError"/>.</summary>
    public static class DctErrorExtensions
    {
        /// <summary>Human-readable description matching Rust <c>DctError</c> <c>Display</c>.</summary>
        public static string Describe(this DctError err)
        {
            return err switch
            {
                DctError.None => "ok",
                DctError.InvalidBlockSize => "DCT: block size is not 4..12 x 4..12",
                DctError.InvalidGridDims => "DCT: weight grid dimensions not supported for this block size",
                DctError.InvalidPlane => "DCT: invalid weight plane index or plane count",
                DctError.InvalidWeightRange => "DCT: weight ISE range is not 0..11",
                DctError.RunOverflow => "DCT: coefficient zero run moves past the last coefficient",
                DctError.OutputTooSmall => "DCT: output weight slice is too small",
                _ => "DCT: unknown error",
            };
        }

        /// <summary>High-level <see cref="DecodeErrorKind"/> category for <paramref name="err"/>.</summary>
        public static DecodeErrorKind GetKind(this DctError err)
        {
            return err switch
            {
                DctError.None => DecodeErrorKind.None,
                DctError.RunOverflow => DecodeErrorKind.CorruptData,
                _ => DecodeErrorKind.InvalidArgument,
            };
        }
    }

    /// <summary>
    /// One decoded AC coefficient symbol: a zero run, then a nonzero coefficient.
    /// C++: <c>dct_syms::coeff</c> | Rust: <c>DctCoeff</c>
    /// </summary>
    public struct DctCoeff : IEquatable<DctCoeff>
    {
        /// <summary>Zero coefficients skipped (in zigzag order) before this one.</summary>
        public ushort NumZeros;

        /// <summary>The quantized coefficient (streams produce +-1..=256; any <c>short</c> is accepted).</summary>
        public short Coeff;

        /// <summary>Constructs a coefficient symbol.</summary>
        public DctCoeff(ushort numZeros, short coeff)
        {
            NumZeros = numZeros;
            Coeff = coeff;
        }

        /// <inheritdoc />
        public readonly bool Equals(DctCoeff other) => NumZeros == other.NumZeros && Coeff == other.Coeff;

        /// <inheritdoc />
        public readonly override bool Equals(object? obj) => obj is DctCoeff other && Equals(other);

        /// <inheritdoc />
        public readonly override int GetHashCode() => HashCode.Combine(NumZeros, Coeff);

        public static bool operator ==(DctCoeff a, DctCoeff b) => a.Equals(b);
        public static bool operator !=(DctCoeff a, DctCoeff b) => !a.Equals(b);
    }

    /// <summary>
    /// One weight plane's decoded DCT symbols (zero-allocation span view).
    /// C++: <c>dct_syms</c> | Rust: <c>DctSyms</c>
    /// </summary>
    public readonly ref struct DctSyms
    {
        /// <summary>
        /// The DC (mean) symbol. Nominally <c>0..GridWeightDct.GetNumWeightDcLevels(range)</c>;
        /// any value is accepted (the weights clamp), matching C++ and Rust.
        /// </summary>
        public readonly uint DcSym;

        /// <summary>The AC coefficients in decode order.</summary>
        public readonly ReadOnlySpan<DctCoeff> Coeffs;

        /// <summary>Constructs a plane symbol view.</summary>
        public DctSyms(uint dcSym, ReadOnlySpan<DctCoeff> coeffs)
        {
            DcSym = dcSym;
            Coeffs = coeffs;
        }
    }

    /// <summary>
    /// Block-level inputs of one plane's DCT reconstruction.
    /// Rust: <c>DctPlaneParams</c>
    /// </summary>
    public struct DctPlaneParams : IEquatable<DctPlaneParams>
    {
        /// <summary>Weight grid width (<c>2..=block width</c>).</summary>
        public uint GridWidth;

        /// <summary>Weight grid height (<c>2..=block height</c>).</summary>
        public uint GridHeight;

        /// <summary>Dual plane block (2 weight planes, interleaved in the output).</summary>
        public bool DualPlane;

        /// <summary>The plane to reconstruct (0, or 1 for a dual plane block).</summary>
        public uint PlaneIndex;

        /// <summary>The weight ISE range (<c>0..=11</c>, <c>BISE_2_LEVELS..=BISE_32_LEVELS</c>).</summary>
        public uint WeightIseRange;

        /// <summary>The plane's endpoint span length (C++: <c>get_max_span_len</c>).</summary>
        public float SpanLen;

        /// <inheritdoc />
        public readonly bool Equals(DctPlaneParams other)
        {
            return GridWidth == other.GridWidth
                && GridHeight == other.GridHeight
                && DualPlane == other.DualPlane
                && PlaneIndex == other.PlaneIndex
                && WeightIseRange == other.WeightIseRange
                && SpanLen.Equals(other.SpanLen);
        }

        /// <inheritdoc />
        public readonly override bool Equals(object? obj) => obj is DctPlaneParams other && Equals(other);

        /// <inheritdoc />
        public readonly override int GetHashCode()
        {
            return HashCode.Combine(GridWidth, GridHeight, DualPlane, PlaneIndex, WeightIseRange, SpanLen);
        }

        public static bool operator ==(DctPlaneParams a, DctPlaneParams b) => a.Equals(b);
        public static bool operator !=(DctPlaneParams a, DctPlaneParams b) => !a.Equals(b);
    }

    /// <summary>
    /// Optional intermediate details of one DCT reconstruction, for tests and cross-checks.
    /// Rust: <c>DctTrace</c>
    /// </summary>
    public sealed class DctTrace
    {
        /// <summary><see cref="GridWeightDct.ComputeLevelScale"/> for this plane.</summary>
        public float LevelScale;

        /// <summary>The DC mean weight (<c>dc_sym / scale</c>, binary32 <c>float</c>).</summary>
        public float MeanWeight;

        /// <summary>Number of AC coefficients placed.</summary>
        public int NumCoeffs;

        /// <summary>Raster index (<c>x + y * GridWidth</c>) of each placed coefficient, in decode order.</summary>
        public readonly byte[] CoeffIdx = new byte[GridWeightDct.MAX_GRID_WEIGHTS];

        /// <summary>Quant step <c>L</c> of each placed coefficient.</summary>
        public readonly int[] Quant = new int[GridWeightDct.MAX_GRID_WEIGHTS];

        /// <summary>Largest <c>|coefficient|</c> placed (C++: <c>block_stats::m_max_ac_coeff</c>).</summary>
        public uint MaxAcCoeff;

        /// <summary>The IDCT output before the mean is added, raster order (<c>GridWidth * GridHeight</c> entries used).</summary>
        public readonly float[] Idct = new float[GridWeightDct.MAX_GRID_WEIGHTS];

        /// <summary>Resets all fields and arrays to zero.</summary>
        public void Reset()
        {
            LevelScale = 0.0f;
            MeanWeight = 0.0f;
            NumCoeffs = 0;
            MaxAcCoeff = 0u;
            Array.Clear(CoeffIdx, 0, CoeffIdx.Length);
            Array.Clear(Quant, 0, Quant.Length);
            Array.Clear(Idct, 0, Idct.Length);
        }
    }

    /// <summary>
    /// Per block-size XUASTC LDR DCT weight-grid reconstruction state: bilinearly sampled JPEG quant table
    /// and zigzag orders for every supported grid (<c>2..=block dims</c>, at most 64 weights).
    /// Bit-for-bit identical (0 ULP binary32 <c>float</c>) to C++ <c>basisu_idct_scalar.h</c> / SIMD and Rust <c>dct.rs</c>.
    /// C++: <c>basist::astc_ldr_t::grid_weight_dct</c> | Rust: <c>xuastc::dct::GridWeightDct</c>
    /// </summary>
    public sealed class GridWeightDct
    {
        /// <summary>Largest number of weights in an ASTC weight grid (all planes together, 64).</summary>
        public const int MAX_GRID_WEIGHTS = (int)AstcConstants.MAX_GRID_WEIGHTS;

        /// <summary>Largest final reconstructed weight value (<c>0..=64</c>).</summary>
        public const byte MAX_WEIGHT_VALUE = 64;

        private const uint MaxGridWeightsU32 = AstcConstants.MAX_GRID_WEIGHTS;
        private const float DeadzoneAlpha = 0.5f;
        private const float Inv100 = 1.0f / 100.0f;
        private const int NumGridSlots = 11 * 11;

        /// <summary>
        /// Weight quant compensation per weight ISE range (C++ <c>g_scale_quant_steps</c>, exact binary32 literals).
        /// </summary>
        internal static readonly float[] G_SCALE_QUANT_STEPS =
        {
            1.5133314f,
            1.4119881f,
            1.3558822f,
            1.3174316f,
            1.2883595f,
            1.245731f,
            1.2148141f,
            1.1906792f,
            1.1543165f,
            1.1273499f,
            1.1060157f,
            1.0734897f,
        };

        /// <summary>
        /// JPEG baseline luma quant table (DC entry modified from 16 to 4), <c>[row j, col i]</c>.
        /// C++: <c>g_baseline_jpeg_y</c>
        /// </summary>
        internal static readonly byte[,] G_BASELINE_JPEG_Y =
        {
            { 4, 11, 10, 16, 24, 40, 51, 61 },
            { 12, 12, 14, 19, 26, 58, 60, 55 },
            { 14, 13, 16, 24, 40, 57, 69, 56 },
            { 14, 17, 22, 29, 51, 87, 80, 62 },
            { 18, 22, 37, 56, 68, 109, 103, 77 },
            { 24, 35, 55, 64, 81, 104, 113, 92 },
            { 49, 64, 78, 87, 103, 121, 120, 101 },
            { 72, 92, 95, 98, 112, 100, 103, 99 },
        };

        static GridWeightDct()
        {
            DetOps.EnsureFpEnvironmentChecked();
        }

        private readonly uint _blockWidth;
        private readonly uint _blockHeight;
        internal readonly float[] _quantBaseTab;
        private readonly byte[] _zigzag; // flat [NumGridSlots * MAX_GRID_WEIGHTS]

        private GridWeightDct(uint blockWidth, uint blockHeight, float[] quantBaseTab, byte[] zigzag)
        {
            _blockWidth = blockWidth;
            _blockHeight = blockHeight;
            _quantBaseTab = quantBaseTab;
            _zigzag = zigzag;
        }

        /// <summary>
        /// Creates DCT state for a <paramref name="blockWidth"/> x <paramref name="blockHeight"/> block (each <c>4..=12</c>).
        /// C++: <c>grid_weight_dct::init</c> | Rust: <c>GridWeightDct::new</c>
        /// </summary>
        public static DctError TryCreate(uint blockWidth, uint blockHeight, out GridWeightDct? dct)
        {
            if (blockWidth < AstcConstants.MIN_BLOCK_DIM || blockWidth > AstcConstants.MAX_BLOCK_DIM
                || blockHeight < AstcConstants.MIN_BLOCK_DIM || blockHeight > AstcConstants.MAX_BLOCK_DIM)
            {
                dct = null;
                return DctError.InvalidBlockSize;
            }

            // sample_quant_table_state::init: m_sx = 8.0f / (float)Bx (binary32).
            float sx = (float)(8.0f / SmallF32(blockWidth));
            float sy = (float)(8.0f / SmallF32(blockHeight));

            const int tabLen = (int)(AstcConstants.MAX_BLOCK_DIM * AstcConstants.MAX_BLOCK_DIM);
            var quantBaseTab = new float[tabLen];
            for (int pos = 0; pos < tabLen; pos++)
            {
                uint x = (uint)pos % AstcConstants.MAX_BLOCK_DIM;
                uint y = (uint)pos / AstcConstants.MAX_BLOCK_DIM;
                quantBaseTab[pos] = SampleJpegBase((float)(SmallF32(x) * sx), (float)(SmallF32(y) * sy));
            }

            var zigzag = new byte[NumGridSlots * MAX_GRID_WEIGHTS];
            var result = new GridWeightDct(blockWidth, blockHeight, quantBaseTab, zigzag);
            for (uint h = AstcConstants.MIN_GRID_DIM; h <= blockHeight; h++)
            {
                for (uint w = AstcConstants.MIN_GRID_DIM; w <= blockWidth; w++)
                {
                    if (result.IsSupportedGrid(w, h))
                    {
                        int slotOfs = GridSlot(w, h) * MAX_GRID_WEIGHTS;
                        _ = GenerateZigzagOrder(w, h, zigzag.AsSpan(slotOfs, MAX_GRID_WEIGHTS));
                    }
                }
            }

            dct = result;
            return DctError.None;
        }

        /// <summary>The block width this state was built for.</summary>
        public uint BlockWidth => _blockWidth;

        /// <summary>The block height this state was built for.</summary>
        public uint BlockHeight => _blockHeight;

        /// <inheritdoc />
        public override string ToString()
        {
            return FormattableString.Invariant($"GridWeightDct {{ BlockWidth = {_blockWidth}, BlockHeight = {_blockHeight} }}");
        }

        /// <summary>
        /// Number of DC (mean) levels for a weight ISE range: 9 for ranges <c>0..=5</c> (up to 8 levels), else 33.
        /// C++: <c>grid_weight_dct::get_num_weight_dc_levels</c> | Rust: <c>get_num_weight_dc_levels</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint GetNumWeightDcLevels(uint weightIseRange)
        {
            return weightIseRange <= AstcConstants.BISE_8_LEVELS ? 9u : 33u;
        }

        /// <summary>
        /// Adaptive quantization scale of one plane (all binary32 <c>float</c>, exact C++/Rust operation order).
        /// Returns <c>null</c> for a weight ISE range outside <c>0..=11</c>.
        /// C++: <c>grid_weight_dct::compute_level_scale</c> | Rust: <c>compute_level_scale</c>
        /// </summary>
        public static float? ComputeLevelScale(float q, float spanLen, uint weightIseRange)
        {
            if (weightIseRange >= (uint)G_SCALE_QUANT_STEPS.Length)
                return null;

            float steps = G_SCALE_QUANT_STEPS[(int)weightIseRange];
            // basisu::clamp(q, 1.0f, 100.0f): NaN stays NaN in both C++ and Rust.
            float qc = DetOps.ClampF(q, 1.0f, 100.0f);
            float levelScale;
            if (qc < 50.0f)
            {
                levelScale = (float)(5000.0f / qc);
            }
            else
            {
                float twoQ = (float)(2.0f * qc);
                levelScale = (float)(200.0f - twoQ);
            }
            levelScale = (float)(levelScale * Inv100); // exact f32 0.01f multiply (not divide by 100)
            // basisu::maximum(span_len, 14.0f): (a > b) ? a : b
            float span = spanLen > 14.0f ? spanLen : 14.0f;
            float adaptiveFactor = (float)(64.0f / span);
            adaptiveFactor = (float)(adaptiveFactor * steps);
            levelScale = (float)(levelScale * adaptiveFactor);
            return levelScale;
        }

        /// <summary>
        /// Zigzag scan of a <paramref name="width"/> x <paramref name="height"/> grid: writes <c>width * height</c>
        /// raster indices (<c>x + y * width</c>) to <paramref name="outOrder"/> and returns that count, or <c>null</c>
        /// if a dimension is 0, the grid exceeds 64 entries, or <paramref name="outOrder"/> is too short.
        /// C++: <c>generate_zigzag_order</c> | Rust: <c>generate_zigzag_order</c>
        /// </summary>
        public static int? GenerateZigzagOrder(uint width, uint height, Span<byte> outOrder)
        {
            if (width == 0u || height == 0u)
                return null;

            ulong totalU64 = (ulong)width * (ulong)height;
            if (totalU64 > MaxGridWeightsU32)
                return null;

            int total = (int)totalU64;
            if (outOrder.Length < total)
                return null;

            int idx = 0;
            uint numDiags = width + height - 1u;
            for (uint s = 0u; s < numDiags; s++)
            {
                uint xStart = s < height ? 0u : s - height + 1u;
                uint xEnd = s < width ? s : width - 1u;
                if ((s & 1u) == 1u)
                {
                    for (uint x = xEnd + 1u; x > xStart;)
                    {
                        x--;
                        outOrder[idx++] = (byte)(x + (s - x) * width);
                    }
                }
                else
                {
                    for (uint x = xStart; x <= xEnd; x++)
                    {
                        outOrder[idx++] = (byte)(x + (s - x) * width);
                    }
                }
            }

            Debug.Assert(idx == total);
            return total;
        }

        /// <summary>
        /// True if the DCT supports a <paramref name="gridWidth"/> x <paramref name="gridHeight"/> weight grid in this block size
        /// (<c>2..=block dims</c>, at most 64 weights).
        /// Rust: <c>GridWeightDct::is_supported_grid</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public bool IsSupportedGrid(uint gridWidth, uint gridHeight)
        {
            return gridWidth >= AstcConstants.MIN_GRID_DIM && gridWidth <= _blockWidth
                && gridHeight >= AstcConstants.MIN_GRID_DIM && gridHeight <= _blockHeight
                && gridWidth * gridHeight <= MaxGridWeightsU32;
        }

        /// <summary>
        /// Quant step <c>L</c> of coefficient <c>(x, y)</c>: 1 when <c>q &gt;= 100</c> or out-of-range <c>x</c>/<c>y</c>,
        /// else <c>max(1, F32ToI32Sat(base(x, y) * levelScale + 0.5f))</c> in binary32 <c>float</c>.
        /// C++: <c>grid_weight_dct::sample_quant_table_precomputed</c> | Rust: <c>sample_quant_table_precomputed</c>
        /// </summary>
        public int SampleQuantTablePrecomputed(float q, float levelScale, uint x, uint y)
        {
            if (q >= 100.0f || x >= AstcConstants.MAX_BLOCK_DIM || y >= AstcConstants.MAX_BLOCK_DIM)
                return 1;

            int pos = (int)(x + y * AstcConstants.MAX_BLOCK_DIM);
            float baseVal = _quantBaseTab[pos];
            float prod = (float)(baseVal * levelScale);
            int quant = DetOps.F32ToI32Sat((float)(prod + 0.5f));
            return quant > 1 ? quant : 1;
        }

        /// <summary>
        /// Reconstructs one weight plane from its DCT symbols, writing <c>GridWidth * GridHeight</c> weight VALUES
        /// (<c>0..=64</c>, raster order) to <c>weights[PlaneIndex + i * planes]</c>.
        /// On any error, <paramref name="weights"/> is untouched.
        /// C++: <c>grid_weight_dct::decode_block_weights</c> | Rust: <c>GridWeightDct::decode_block_weights</c>
        /// </summary>
        public DctError DecodeBlockWeights(
            float q,
            in DctPlaneParams planeParams,
            in DctSyms syms,
            Span<byte> weights)
        {
            return DecodeBlockWeightsTraced(q, in planeParams, in syms, weights, null);
        }

        /// <summary>
        /// Same as <see cref="DecodeBlockWeights"/>, optionally populating <paramref name="trace"/> with intermediate values.
        /// Rust: <c>GridWeightDct::decode_block_weights_traced</c>
        /// </summary>
        public DctError DecodeBlockWeightsTraced(
            float q,
            in DctPlaneParams planeParams,
            in DctSyms syms,
            Span<byte> weights,
            DctTrace? trace)
        {
            uint gw = planeParams.GridWidth;
            uint gh = planeParams.GridHeight;

            if (!IsSupportedGrid(gw, gh))
                return DctError.InvalidGridDims;

            int total = (int)(gw * gh); // <= 64
            int numPlanes = planeParams.DualPlane ? 2 : 1;
            if (planeParams.PlaneIndex >= (uint)numPlanes || total * numPlanes > MAX_GRID_WEIGHTS)
                return DctError.InvalidPlane;
            int plane = (int)planeParams.PlaneIndex;

            float? levelScaleOpt = ComputeLevelScale(q, planeParams.SpanLen, planeParams.WeightIseRange);
            if (!levelScaleOpt.HasValue)
                return DctError.InvalidWeightRange;
            float levelScale = levelScaleOpt.Value;

            if (weights.Length < total * numPlanes)
                return DctError.OutputTooSmall;

            float[]? basisH = DctBasis.GetBasis(gh);
            float[]? basisW = DctBasis.GetBasis(gw);
            if (basisH is null || basisW is null)
                return DctError.InvalidGridDims;

            // DC mean: (float)dc_sym / scale, scale = 1/8 (ranges up to 8 levels) or 1/2.
            float scale = planeParams.WeightIseRange <= AstcConstants.BISE_8_LEVELS ? 0.125f : 0.5f;
            float meanWeight = (float)((float)syms.DcSym / scale);

            int zigBase = GridSlot(gw, gh) * MAX_GRID_WEIGHTS;

            int nH = (int)gh;
            int nW = (int)gw;
            Span<float> coeffVals = stackalloc float[MAX_GRID_WEIGHTS];
            Span<int> rowOfs = stackalloc int[MAX_GRID_WEIGHTS];
            Span<int> colOfs = stackalloc int[MAX_GRID_WEIGHTS];
            Span<byte> coeffIdx = stackalloc byte[MAX_GRID_WEIGHTS];
            Span<int> quantOf = stackalloc int[MAX_GRID_WEIGHTS];
            int numCoeffs = 0;
            uint maxAcCoeff = 0u;
            int zigIdx = 1;

            ReadOnlySpan<DctCoeff> coeffs = syms.Coeffs;
            for (int ci = 0; ci < coeffs.Length; ci++)
            {
                DctCoeff c = coeffs[ci];
                int runLen = c.NumZeros;
                if (runLen + zigIdx > total)
                    return DctError.RunOverflow;

                zigIdx += runLen;
                if (zigIdx >= total)
                    break; // the run reached the end: C++ stops here without an error

                byte dctIdx = _zigzag[zigBase + zigIdx];
                uint x = dctIdx % gw;
                uint y = dctIdx / gw;
                int quant = SampleQuantTablePrecomputed(q, levelScale, x, y);
                float val = DequantDeadzone(c.Coeff, quant, x, y);

                coeffVals[numCoeffs] = val;
                rowOfs[numCoeffs] = (int)y * nH;
                colOfs[numCoeffs] = (int)x * nW;
                coeffIdx[numCoeffs] = dctIdx;
                quantOf[numCoeffs] = quant;

                uint absC = c.Coeff < 0 ? (uint)(-(int)c.Coeff) : (uint)c.Coeff;
                if (absC > maxAcCoeff)
                    maxAcCoeff = absC;

                numCoeffs++;
                zigIdx++;
            }

            Span<float> idct = stackalloc float[MAX_GRID_WEIGHTS];
            Idct2dOuterProduct(
                basisH,
                basisW,
                nH,
                nW,
                coeffVals,
                rowOfs,
                colOfs,
                numCoeffs,
                meanWeight,
                plane,
                numPlanes,
                idct,
                weights);

            if (trace != null)
            {
                trace.LevelScale = levelScale;
                trace.MeanWeight = meanWeight;
                trace.NumCoeffs = numCoeffs;
                trace.MaxAcCoeff = maxAcCoeff;
                coeffIdx.CopyTo(trace.CoeffIdx);
                quantOf.CopyTo(trace.Quant);
                idct.CopyTo(trace.Idct);
            }

            return DctError.None;
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static int GridSlot(uint w, uint h)
        {
            return (int)((w - AstcConstants.MIN_GRID_DIM) + (h - AstcConstants.MIN_GRID_DIM) * 11u);
        }

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static float SmallF32(uint v)
        {
            Debug.Assert(v <= (1u << 24));
            return (float)v;
        }

        /// <summary>
        /// Bilinear sample of <see cref="G_BASELINE_JPEG_Y"/> at <c>(rx, ry)</c> (both &gt;= 0), binary32 <c>float</c>
        /// in exact C++/Rust operation order (no FMA contraction).
        /// </summary>
        private static float SampleJpegBase(float rx, float ry)
        {
            float i = rx < 7.0f ? rx : 7.0f;
            float j = ry < 7.0f ? ry : 7.0f;
            int i0 = DetOps.F32ToI32Sat(i);
            int j0 = DetOps.F32ToI32Sat(j);
            float ti = (float)(i - (float)i0);
            float tj = (float)(j - (float)j0);
            int i1 = i0 + 1 < 7 ? i0 + 1 : 7;
            int j1 = j0 + 1 < 7 ? j0 + 1 : 7;

            float q00 = (float)G_BASELINE_JPEG_Y[j0, i0];
            float q01 = (float)G_BASELINE_JPEG_Y[j0, i1];
            float q10 = (float)G_BASELINE_JPEG_Y[j1, i0];
            float q11 = (float)G_BASELINE_JPEG_Y[j1, i1];

            float oneMinusTi = (float)(1.0f - ti);
            float a = (float)(((float)(oneMinusTi * q00)) + ((float)(ti * q01)));
            float b = (float)(((float)(oneMinusTi * q10)) + ((float)(ti * q11)));
            float oneMinusTj = (float)(1.0f - tj);
            return (float)(((float)(oneMinusTj * a)) + ((float)(tj * b)));
        }

        /// <summary>
        /// Dead-zone dequantization in binary32 <c>float</c>.
        /// C++: <c>grid_weight_dct::dequant_deadzone</c> | Rust: <c>dequant_deadzone</c>
        /// </summary>
        internal static float DequantDeadzone(short coeff, int quant, uint x, uint y)
        {
            float c = (float)coeff;
            float l = (float)quant;
            if ((x == 1u && y == 0u) || (x == 0u && y == 1u))
                return (float)(c * l);
            if (coeff == 0 || quant <= 0)
                return 0.0f;

            float tau = (float)(DeadzoneAlpha * l);
            uint absCoeff = coeff < 0 ? (uint)(-(int)coeff) : (uint)coeff;
            float mag = (float)(tau + ((float)((float)absCoeff * l)));
            return coeff < 0 ? -mag : mag;
        }

        /// <summary>
        /// Fused sparse outer-product 2D IDCT in decode order, bit-for-bit identical to C++ <c>basisu_idct_scalar.h</c>
        /// (and SSE4.1 / ARM64 NEON / WASM SIMD128) and Rust <c>idct_2d_outer_product</c>.
        /// <c>0.0f + (...)</c> canonicalizes <c>-0.0f</c> to <c>+0.0f</c>.
        /// </summary>
        internal static void Idct2dOuterProduct(
            ReadOnlySpan<float> basisH,
            ReadOnlySpan<float> basisW,
            int nH,
            int nW,
            ReadOnlySpan<float> coeffVals,
            ReadOnlySpan<int> rowOfs,
            ReadOnlySpan<int> colOfs,
            int numCoeffs,
            float meanWeight,
            int plane,
            int numPlanes,
            Span<float> idct,
            Span<byte> weights)
        {
            int total = nH * nW;
            if (numCoeffs == 0)
            {
                byte sym = FinalWeight(0.0f, meanWeight);
                for (int i = 0; i < total; i++)
                {
                    idct[i] = 0.0f;
                    weights[plane + i * numPlanes] = sym;
                }
                return;
            }

            float val0 = coeffVals[0];
            int ro0 = rowOfs[0];
            int co0 = colOfs[0];

            if (numCoeffs == 1)
            {
                for (int r = 0; r < nH; r++)
                {
                    float s = (float)(basisH[ro0 + r] * val0);
                    int rowBase = r * nW;
                    for (int c = 0; c < nW; c++)
                    {
                        float prod = (float)(s * basisW[co0 + c]);
                        float v = (float)(0.0f + prod);
                        idct[rowBase + c] = v;
                        weights[plane + (rowBase + c) * numPlanes] = FinalWeight(v, meanWeight);
                    }
                }
                return;
            }

            Span<float> acc = stackalloc float[(int)AstcConstants.MAX_BLOCK_DIM];
            for (int r = 0; r < nH; r++)
            {
                float s0 = (float)(basisH[ro0 + r] * val0);
                for (int c = 0; c < nW; c++)
                {
                    float prod = (float)(s0 * basisW[co0 + c]);
                    acc[c] = (float)(0.0f + prod);
                }

                for (int i = 1; i < numCoeffs; i++)
                {
                    float val = coeffVals[i];
                    int ro = rowOfs[i];
                    int co = colOfs[i];
                    float s = (float)(basisH[ro + r] * val);
                    for (int c = 0; c < nW; c++)
                    {
                        float prod = (float)(s * basisW[co + c]);
                        acc[c] = (float)(acc[c] + prod);
                    }
                }

                int rowBase = r * nW;
                for (int c = 0; c < nW; c++)
                {
                    float v = acc[c];
                    idct[rowBase + c] = v;
                    weights[plane + (rowBase + c) * numPlanes] = FinalWeight(v, meanWeight);
                }
            }
        }

        /// <summary>
        /// <c>clamp((int)((v + meanWeight) + 0.5f), 0, 64)</c> in binary32 <c>float</c>, truncating toward zero,
        /// matching C++ <c>idct_weight_index_scalar()</c> and Rust <c>final_weight()</c>.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        private static byte FinalWeight(float v, float meanWeight)
        {
            float t = (float)(((float)(v + meanWeight)) + 0.5f);
            t = t > 0.0f ? t : 0.0f;
            const float maxW = MAX_WEIGHT_VALUE;
            t = t < maxW ? t : maxW;
            return (byte)(int)t;
        }
    }
}
