// AstcConstants.cs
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

// C++: transcoder/basisu_astc_helpers.h (constants, enums, inline helpers)
// Rust: rust/xuastc-dec/src/astc_helpers/mod.rs

using System;
using System.Diagnostics;
using System.Runtime.CompilerServices;

namespace BasisUniversal.AstcHelpers
{
    /// <summary>
    /// Colour endpoint modes (CEMs).
    /// C++: <c>astc_helpers::cems</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>astc_helpers::Cems</c>
    /// </summary>
    public enum Cem : uint
    {
        /// <summary>CEM 0: LDR luminance, direct.</summary>
        CEM_LDR_LUM_DIRECT = 0,
        /// <summary>CEM 1: LDR luminance, base + offset.</summary>
        CEM_LDR_LUM_BASE_PLUS_OFS = 1,
        /// <summary>CEM 2: HDR luminance, large range.</summary>
        CEM_HDR_LUM_LARGE_RANGE = 2,
        /// <summary>CEM 3: HDR luminance, small range.</summary>
        CEM_HDR_LUM_SMALL_RANGE = 3,
        /// <summary>CEM 4: LDR luminance + alpha, direct.</summary>
        CEM_LDR_LUM_ALPHA_DIRECT = 4,
        /// <summary>CEM 5: LDR luminance + alpha, base + offset.</summary>
        CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS = 5,
        /// <summary>CEM 6: LDR RGB, base + scale.</summary>
        CEM_LDR_RGB_BASE_SCALE = 6,
        /// <summary>CEM 7: HDR RGB, base + scale.</summary>
        CEM_HDR_RGB_BASE_SCALE = 7,
        /// <summary>CEM 8: LDR RGB, direct.</summary>
        CEM_LDR_RGB_DIRECT = 8,
        /// <summary>CEM 9: LDR RGB, base + offset.</summary>
        CEM_LDR_RGB_BASE_PLUS_OFFSET = 9,
        /// <summary>CEM 10: LDR RGB, base + scale plus two alphas.</summary>
        CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A = 10,
        /// <summary>CEM 11: HDR RGB.</summary>
        CEM_HDR_RGB = 11,
        /// <summary>CEM 12: LDR RGBA, direct.</summary>
        CEM_LDR_RGBA_DIRECT = 12,
        /// <summary>CEM 13: LDR RGBA, base + offset.</summary>
        CEM_LDR_RGBA_BASE_PLUS_OFFSET = 13,
        /// <summary>CEM 14: HDR RGB + LDR alpha.</summary>
        CEM_HDR_RGB_LDR_ALPHA = 14,
        /// <summary>CEM 15: HDR RGB + HDR alpha.</summary>
        CEM_HDR_RGB_HDR_ALPHA = 15,
    }

    /// <summary>
    /// BISE (ISE) ranges: weights use 0..=11, endpoints use 4..=20.
    /// C++: <c>astc_helpers::bise_levels</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>astc_helpers::BiseLevels</c>
    /// </summary>
    public enum IseRange : uint
    {
        /// <summary>ISE range 0: 2 levels.</summary>
        BISE_2_LEVELS = 0,
        /// <summary>ISE range 1: 3 levels.</summary>
        BISE_3_LEVELS = 1,
        /// <summary>ISE range 2: 4 levels.</summary>
        BISE_4_LEVELS = 2,
        /// <summary>ISE range 3: 5 levels.</summary>
        BISE_5_LEVELS = 3,
        /// <summary>ISE range 4: 6 levels.</summary>
        BISE_6_LEVELS = 4,
        /// <summary>ISE range 5: 8 levels.</summary>
        BISE_8_LEVELS = 5,
        /// <summary>ISE range 6: 10 levels.</summary>
        BISE_10_LEVELS = 6,
        /// <summary>ISE range 7: 12 levels.</summary>
        BISE_12_LEVELS = 7,
        /// <summary>ISE range 8: 16 levels.</summary>
        BISE_16_LEVELS = 8,
        /// <summary>ISE range 9: 20 levels.</summary>
        BISE_20_LEVELS = 9,
        /// <summary>ISE range 10: 24 levels.</summary>
        BISE_24_LEVELS = 10,
        /// <summary>ISE range 11: 32 levels.</summary>
        BISE_32_LEVELS = 11,
        /// <summary>ISE range 12: 40 levels.</summary>
        BISE_40_LEVELS = 12,
        /// <summary>ISE range 13: 48 levels.</summary>
        BISE_48_LEVELS = 13,
        /// <summary>ISE range 14: 64 levels.</summary>
        BISE_64_LEVELS = 14,
        /// <summary>ISE range 15: 80 levels.</summary>
        BISE_80_LEVELS = 15,
        /// <summary>ISE range 16: 96 levels.</summary>
        BISE_96_LEVELS = 16,
        /// <summary>ISE range 17: 128 levels.</summary>
        BISE_128_LEVELS = 17,
        /// <summary>ISE range 18: 160 levels.</summary>
        BISE_160_LEVELS = 18,
        /// <summary>ISE range 19: 192 levels.</summary>
        BISE_192_LEVELS = 19,
        /// <summary>ISE range 20: 256 levels.</summary>
        BISE_256_LEVELS = 20,
    }

    /// <summary>
    /// ASTC 2D block-size indices, ordered by texel count (NOT the usual graphics-API order).
    /// C++: anonymous enum <c>astc_helpers::cBLOCK_SIZE_*</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>BlockSizeIndex</c>
    /// </summary>
    public enum BlockSizeIndex : uint
    {
        /// <summary>4x4 (16 texels).</summary>
        BLOCK_SIZE_4X4 = 0,
        /// <summary>5x4 (20 texels).</summary>
        BLOCK_SIZE_5X4 = 1,
        /// <summary>5x5 (25 texels).</summary>
        BLOCK_SIZE_5X5 = 2,
        /// <summary>6x5 (30 texels).</summary>
        BLOCK_SIZE_6X5 = 3,
        /// <summary>6x6 (36 texels).</summary>
        BLOCK_SIZE_6X6 = 4,
        /// <summary>8x5 (40 texels).</summary>
        BLOCK_SIZE_8X5 = 5,
        /// <summary>8x6 (48 texels).</summary>
        BLOCK_SIZE_8X6 = 6,
        /// <summary>10x5 (50 texels).</summary>
        BLOCK_SIZE_10X5 = 7,
        /// <summary>10x6 (60 texels).</summary>
        BLOCK_SIZE_10X6 = 8,
        /// <summary>8x8 (64 texels).</summary>
        BLOCK_SIZE_8X8 = 9,
        /// <summary>10x8 (80 texels).</summary>
        BLOCK_SIZE_10X8 = 10,
        /// <summary>10x10 (100 texels).</summary>
        BLOCK_SIZE_10X10 = 11,
        /// <summary>12x10 (120 texels).</summary>
        BLOCK_SIZE_12X10 = 12,
        /// <summary>12x12 (144 texels).</summary>
        BLOCK_SIZE_12X12 = 13,
        /// <summary>Total number of block sizes (14).</summary>
        TOTAL_BLOCK_SIZES = 14,
    }

    /// <summary>
    /// Colour component selector of dual-plane blocks: the named channel uses weight plane 1.
    /// C++: <c>astc_helpers::ccs</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>astc_helpers::Ccs</c>
    /// </summary>
    public enum Ccs : uint
    {
        /// <summary>Red uses plane 1.</summary>
        CCS_GBA_R = 0,
        /// <summary>Green uses plane 1.</summary>
        CCS_RBA_G = 1,
        /// <summary>Blue uses plane 1.</summary>
        CCS_RGA_B = 2,
        /// <summary>Alpha uses plane 1.</summary>
        CCS_RGB_A = 3,
    }

    /// <summary>
    /// Flags for <c>PackAstcBlock</c>.
    /// C++: anonymous enum <c>astc_helpers::cValidate*</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>PackFlags</c>
    /// </summary>
    [Flags]
    public enum PackFlags : uint
    {
        /// <summary>No special validation flags.</summary>
        None = 0,
        /// <summary>Stop after the endpoint ISE checks (validation only).</summary>
        VALIDATE_EARLY_OUT_AT_ENDPOINT_ISE_CHECKS = 1,
        /// <summary>Skip the final endpoint and weight packing.</summary>
        VALIDATE_SKIP_FINAL_ENDPOINT_WEIGHT_PACKING = 2,
    }

    /// <summary>
    /// Texel output format of <c>DecodeBlock</c>.
    /// C++: <c>astc_helpers::decode_mode</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>DecodeMode</c>
    /// </summary>
    public enum DecodeMode : uint
    {
        /// <summary>RGBA8 with sRGB-profile interpolation (not valid on HDR blocks).</summary>
        DECODE_MODE_SRGB8 = 0,
        /// <summary>RGBA8 with the linear (unorm8) profile (not valid on HDR blocks).</summary>
        DECODE_MODE_LDR8 = 1,
        /// <summary>RGBA half floats (valid on all LDR / HDR blocks).</summary>
        DECODE_MODE_HDR16 = 2,
        /// <summary>One packed RGB9E5 <c>uint</c> per texel.</summary>
        DECODE_MODE_RGB9E5 = 3,
    }

    /// <summary>
    /// Which part of the streamlined XUASTC LDR packer's own contract failed (SPEC A.8.5 checks 1-8).
    /// C++: <c>pack_astc_block_xuastc_ldr_internal</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>StreamlinedCheck</c>
    /// </summary>
    public enum StreamlinedCheck
    {
        /// <summary>No check failed.</summary>
        None = 0,
        /// <summary>Check 1: error flag, HDR solid flag or suboptimal-CEM flag set.</summary>
        Flags = 1,
        /// <summary>Check 2: partition count outside 1..=4, CEM &gt; 15, or CEMs not all equal.</summary>
        PartitionsOrCems = 2,
        /// <summary>Check 3: weight ISE range &gt; 11 or endpoint ISE range outside 4..=20.</summary>
        IseRanges = 3,
        /// <summary>Check 4: dual plane with CCS &gt; 3 or more than 3 partitions, or CCS != 0 without dual plane.</summary>
        DualPlane = 4,
        /// <summary>Check 5: weight count outside 1..=64, or more than 18 endpoint values.</summary>
        Counts = 5,
        /// <summary>Check 6: weight bits outside 24..=96, or the endpoint ISE range is not the derived one.</summary>
        EndpointRangeNotDerived = 6,
        /// <summary>Check 7: an endpoint or weight value is not below its range's level count.</summary>
        ValueOutOfRange = 7,
        /// <summary>Check 8: more than one partition with partition id &gt;= 1024, or one partition with non-zero id.</summary>
        PartitionId = 8,
    }

    /// <summary>
    /// Every rejection / failure of the <c>astc_helpers</c> port (plus <see cref="None"/> for zero-GC success returns).
    /// Rust: <c>astc_helpers::AstcError</c> (<c>mod.rs</c>)
    /// </summary>
    public enum AstcError
    {
        /// <summary>Success (no error).</summary>
        None = 0,
        /// <summary>Invalid ASTC block size.</summary>
        InvalidBlockSize = 1,
        /// <summary>Reserved block mode.</summary>
        ReservedBlockMode = 2,
        /// <summary>Void-extent block with invalid reserved bits.</summary>
        VoidExtentReservedBits = 3,
        /// <summary>Void-extent block with invalid coordinates.</summary>
        VoidExtentBadCoords = 4,
        /// <summary>HDR void-extent block with a NaN or infinite colour.</summary>
        VoidExtentNanInf = 5,
        /// <summary>Weight grid larger than the block.</summary>
        GridExceedsBlock = 6,
        /// <summary>Invalid weight grid dimensions.</summary>
        InvalidGrid = 7,
        /// <summary>Invalid number of weights.</summary>
        InvalidWeightCount = 8,
        /// <summary>Dual plane with four partitions.</summary>
        DualPlaneFourPartitions = 9,
        /// <summary>Block fields do not fit in 128 bits.</summary>
        NotEnoughBits = 10,
        /// <summary>More than 18 endpoint values.</summary>
        TooManyEndpointValues = 11,
        /// <summary>Endpoint ISE range too low.</summary>
        EndpointRangeTooLow = 12,
        /// <summary>Logical block has its error flag set.</summary>
        ErrorFlagSet = 13,
        /// <summary>Invalid partition count.</summary>
        InvalidPartitionCount = 14,
        /// <summary>Invalid weight ISE range.</summary>
        InvalidWeightRange = 15,
        /// <summary>Invalid endpoint ISE range.</summary>
        InvalidEndpointRange = 16,
        /// <summary>Invalid ISE range.</summary>
        InvalidIseRange = 17,
        /// <summary>Invalid colour component selector.</summary>
        InvalidCcs = 18,
        /// <summary>Block mode cannot be encoded.</summary>
        UnencodableBlockMode = 19,
        /// <summary>Invalid partition id.</summary>
        InvalidPartitionId = 20,
        /// <summary>Invalid colour endpoint mode.</summary>
        InvalidCem = 21,
        /// <summary>Colour endpoint modes span more than two adjacent classes.</summary>
        CemClassSpan = 22,
        /// <summary>Suboptimal CEM encoding requested for a single-partition block.</summary>
        SuboptimalSinglePartition = 23,
        /// <summary>Endpoint ISE range mismatch against derived range.</summary>
        EndpointRangeMismatch = 24,
        /// <summary>Endpoint or weight value out of range.</summary>
        ValueOutOfRange = 25,
        /// <summary>HDR content decoded in an LDR decode mode.</summary>
        HdrInLdrMode = 26,
        /// <summary>Block violates the XUASTC LDR decoder preconditions.</summary>
        NotXuastcLdr = 27,
        /// <summary>Streamlined XUASTC LDR packer contract failed.</summary>
        StreamlinedContract = 28,
        /// <summary>Invalid decode mode.</summary>
        InvalidDecodeMode = 29,
        /// <summary>Invalid texel rectangle.</summary>
        InvalidRect = 30,
        /// <summary>Buffer too small.</summary>
        BufferTooSmall = 31,
        /// <summary>Block decoder used before init.</summary>
        DecoderNotInitialized = 32,
        /// <summary>Block or texel does not match the block decoder's configuration.</summary>
        ConfigMismatch = 33,
        /// <summary>Logical block has both the LDR and the HDR solid flags set.</summary>
        ConflictingSolidFlags = 34,
        /// <summary>Single-plane logical block with a non-zero colour component selector.</summary>
        SinglePlaneCcs = 35,
    }

    /// <summary>
    /// Scalar constants, enum numeric constants, and inline helpers of <c>astc_helpers</c>.
    /// C++: <c>transcoder/basisu_astc_helpers.h</c> | Rust: <c>astc_helpers/mod.rs</c>
    /// </summary>
    public static class AstcConstants
    {
        // ---------------------------------------------------------------------
        // Scalar constants (basisu_astc_helpers.h | mod.rs)

        /// <summary>Minimum dimension of a block's weight grid. C++: <c>MIN_GRID_DIM</c> (basisu_astc_helpers.h).</summary>
        public const uint MIN_GRID_DIM = 2;
        /// <summary>Smallest valid block dimension in texels. C++: <c>MIN_BLOCK_DIM</c> (basisu_astc_helpers.h).</summary>
        public const uint MIN_BLOCK_DIM = 4;
        /// <summary>Largest valid block dimension in texels. C++: <c>MAX_BLOCK_DIM</c> (basisu_astc_helpers.h).</summary>
        public const uint MAX_BLOCK_DIM = 12;
        /// <summary>Largest number of texels in a block (144). C++: <c>MAX_BLOCK_PIXELS</c> (basisu_astc_helpers.h).</summary>
        public const uint MAX_BLOCK_PIXELS = MAX_BLOCK_DIM * MAX_BLOCK_DIM;
        /// <summary>Maximum number of weight-grid values (both planes). C++: <c>MAX_GRID_WEIGHTS</c> (basisu_astc_helpers.h).</summary>
        public const uint MAX_GRID_WEIGHTS = 64;
        /// <summary>Maximum ISE values any single CEM needs. C++: <c>MAX_CEM_ENDPOINT_VALS</c> (basisu_astc_helpers.h).</summary>
        public const uint MAX_CEM_ENDPOINT_VALS = 8;

        /// <summary>ISE values of CEM 0. C++: <c>NUM_MODE0_ENDPOINTS</c> (basisu_astc_helpers.h).</summary>
        public const uint NUM_MODE0_ENDPOINTS = 2;
        /// <summary>ISE values of CEM 4. C++: <c>NUM_MODE4_ENDPOINTS</c> (basisu_astc_helpers.h).</summary>
        public const uint NUM_MODE4_ENDPOINTS = 4;
        /// <summary>ISE values of CEM 6 (LDR RGB). C++: <c>NUM_MODE6_ENDPOINTS</c> (basisu_astc_helpers.h).</summary>
        public const uint NUM_MODE6_ENDPOINTS = 4;
        /// <summary>ISE values of CEM 8 (LDR RGB). C++: <c>NUM_MODE8_ENDPOINTS</c> (basisu_astc_helpers.h).</summary>
        public const uint NUM_MODE8_ENDPOINTS = 6;
        /// <summary>ISE values of CEM 9 (LDR RGB). C++: <c>NUM_MODE9_ENDPOINTS</c> (basisu_astc_helpers.h).</summary>
        public const uint NUM_MODE9_ENDPOINTS = 6;
        /// <summary>ISE values of CEM 10 (LDR RGBA). C++: <c>NUM_MODE10_ENDPOINTS</c> (basisu_astc_helpers.h).</summary>
        public const uint NUM_MODE10_ENDPOINTS = 6;
        /// <summary>ISE values of CEM 12 (LDR RGBA). C++: <c>NUM_MODE12_ENDPOINTS</c> (basisu_astc_helpers.h).</summary>
        public const uint NUM_MODE12_ENDPOINTS = 8;
        /// <summary>ISE values of CEM 13 (LDR RGBA). C++: <c>NUM_MODE13_ENDPOINTS</c> (basisu_astc_helpers.h).</summary>
        public const uint NUM_MODE13_ENDPOINTS = 8;
        /// <summary>ISE values of CEM 11 (HDR). C++: <c>NUM_MODE11_ENDPOINTS</c> (basisu_astc_helpers.h).</summary>
        public const uint NUM_MODE11_ENDPOINTS = 6;
        /// <summary>ISE values of CEM 7 (HDR). C++: <c>NUM_MODE7_ENDPOINTS</c> (basisu_astc_helpers.h).</summary>
        public const uint NUM_MODE7_ENDPOINTS = 4;

        /// <summary>Most levels of any weight ISE range. C++: <c>MAX_WEIGHTS</c> (basisu_astc_helpers.h).</summary>
        public const uint MAX_WEIGHTS = 32;
        /// <summary>Dequantized grid weights range over 0..=64. C++: <c>MAX_WEIGHT_INTERPOLANT_VALUE</c> (basisu_astc_helpers.h).</summary>
        public const uint MAX_WEIGHT_INTERPOLANT_VALUE = 64;
        /// <summary>The 14 2D block sizes ASTC supports. C++: <c>NUM_ASTC_BLOCK_SIZES</c> (basisu_astc_helpers.h).</summary>
        public const uint NUM_ASTC_BLOCK_SIZES = 14;
        /// <summary>Number of BISE (ISE) ranges, 0..=20. C++: <c>TOTAL_ISE_RANGES</c> (basisu_astc_helpers.h).</summary>
        public const uint TOTAL_ISE_RANGES = 21;

        // BISE range numeric constants (basisu_astc_helpers.h | mod.rs)
        public const uint BISE_2_LEVELS = 0;
        public const uint BISE_3_LEVELS = 1;
        public const uint BISE_4_LEVELS = 2;
        public const uint BISE_5_LEVELS = 3;
        public const uint BISE_6_LEVELS = 4;
        public const uint BISE_8_LEVELS = 5;
        public const uint BISE_10_LEVELS = 6;
        public const uint BISE_12_LEVELS = 7;
        public const uint BISE_16_LEVELS = 8;
        public const uint BISE_20_LEVELS = 9;
        public const uint BISE_24_LEVELS = 10;
        public const uint BISE_32_LEVELS = 11;
        public const uint BISE_40_LEVELS = 12;
        public const uint BISE_48_LEVELS = 13;
        public const uint BISE_64_LEVELS = 14;
        public const uint BISE_80_LEVELS = 15;
        public const uint BISE_96_LEVELS = 16;
        public const uint BISE_128_LEVELS = 17;
        public const uint BISE_160_LEVELS = 18;
        public const uint BISE_192_LEVELS = 19;
        public const uint BISE_256_LEVELS = 20;

        /// <summary>Lowest valid endpoint ISE range (BISE_6_LEVELS). C++: <c>FIRST_VALID_ENDPOINT_ISE_RANGE</c> (basisu_astc_helpers.h).</summary>
        public const uint FIRST_VALID_ENDPOINT_ISE_RANGE = BISE_6_LEVELS;
        /// <summary>Highest valid endpoint ISE range (BISE_256_LEVELS). C++: <c>LAST_VALID_ENDPOINT_ISE_RANGE</c> (basisu_astc_helpers.h).</summary>
        public const uint LAST_VALID_ENDPOINT_ISE_RANGE = BISE_256_LEVELS;
        /// <summary>Number of valid endpoint ISE ranges (17). C++: <c>TOTAL_ENDPOINT_ISE_RANGES</c> (basisu_astc_helpers.h).</summary>
        public const uint TOTAL_ENDPOINT_ISE_RANGES = LAST_VALID_ENDPOINT_ISE_RANGE - FIRST_VALID_ENDPOINT_ISE_RANGE + 1;

        /// <summary>Lowest valid weight ISE range (BISE_2_LEVELS). C++: <c>FIRST_VALID_WEIGHT_ISE_RANGE</c> (basisu_astc_helpers.h).</summary>
        public const uint FIRST_VALID_WEIGHT_ISE_RANGE = BISE_2_LEVELS;
        /// <summary>Highest valid weight ISE range (BISE_32_LEVELS). C++: <c>LAST_VALID_WEIGHT_ISE_RANGE</c> (basisu_astc_helpers.h).</summary>
        public const uint LAST_VALID_WEIGHT_ISE_RANGE = BISE_32_LEVELS;
        /// <summary>Number of valid weight ISE ranges (12). C++: <c>TOTAL_WEIGHT_ISE_RANGES</c> (basisu_astc_helpers.h).</summary>
        public const uint TOTAL_WEIGHT_ISE_RANGES = LAST_VALID_WEIGHT_ISE_RANGE - FIRST_VALID_WEIGHT_ISE_RANGE + 1;

        /// <summary>Most partitions (subsets) of a single-plane block. C++: <c>MAX_PARTITIONS</c> (basisu_astc_helpers.h).</summary>
        public const uint MAX_PARTITIONS = 4;
        /// <summary>Most partitions of a dual-plane block. C++: <c>MAX_DUAL_PLANE_PARTITIONS</c> (basisu_astc_helpers.h).</summary>
        public const uint MAX_DUAL_PLANE_PARTITIONS = 3;
        /// <summary>Number of partition pattern seeds (10 bits). C++: <c>NUM_PARTITION_PATTERNS</c> (basisu_astc_helpers.h).</summary>
        public const uint NUM_PARTITION_PATTERNS = 1024;
        /// <summary>Most endpoint ISE values in one block. C++: <c>MAX_ENDPOINT_VALS</c> (basisu_astc_helpers.h).</summary>
        public const uint MAX_ENDPOINT_VALS = 18;
        /// <summary>Largest RGB9E5 component value (65408). C++: <c>MAX_RGB9E5</c> (basisu_astc_helpers.h).</summary>
        public const int MAX_RGB9E5 = 0xFF80;

        // CEM numeric constants (basisu_astc_helpers.h | mod.rs)
        public const uint CEM_LDR_LUM_DIRECT = 0;
        public const uint CEM_LDR_LUM_BASE_PLUS_OFS = 1;
        public const uint CEM_HDR_LUM_LARGE_RANGE = 2;
        public const uint CEM_HDR_LUM_SMALL_RANGE = 3;
        public const uint CEM_LDR_LUM_ALPHA_DIRECT = 4;
        public const uint CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS = 5;
        public const uint CEM_LDR_RGB_BASE_SCALE = 6;
        public const uint CEM_HDR_RGB_BASE_SCALE = 7;
        public const uint CEM_LDR_RGB_DIRECT = 8;
        public const uint CEM_LDR_RGB_BASE_PLUS_OFFSET = 9;
        public const uint CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A = 10;
        public const uint CEM_HDR_RGB = 11;
        public const uint CEM_LDR_RGBA_DIRECT = 12;
        public const uint CEM_LDR_RGBA_BASE_PLUS_OFFSET = 13;
        public const uint CEM_HDR_RGB_LDR_ALPHA = 14;
        public const uint CEM_HDR_RGB_HDR_ALPHA = 15;

        // Block-size index numeric constants (basisu_astc_helpers.h | mod.rs)
        public const uint BLOCK_SIZE_4X4 = 0;
        public const uint BLOCK_SIZE_5X4 = 1;
        public const uint BLOCK_SIZE_5X5 = 2;
        public const uint BLOCK_SIZE_6X5 = 3;
        public const uint BLOCK_SIZE_6X6 = 4;
        public const uint BLOCK_SIZE_8X5 = 5;
        public const uint BLOCK_SIZE_8X6 = 6;
        public const uint BLOCK_SIZE_10X5 = 7;
        public const uint BLOCK_SIZE_10X6 = 8;
        public const uint BLOCK_SIZE_8X8 = 9;
        public const uint BLOCK_SIZE_10X8 = 10;
        public const uint BLOCK_SIZE_10X10 = 11;
        public const uint BLOCK_SIZE_12X10 = 12;
        public const uint BLOCK_SIZE_12X12 = 13;
        public const uint TOTAL_BLOCK_SIZES = 14;

        // CCS numeric constants (basisu_astc_helpers.h | mod.rs)
        public const uint CCS_GBA_R = 0;
        public const uint CCS_RBA_G = 1;
        public const uint CCS_RGA_B = 2;
        public const uint CCS_RGB_A = 3;

        // Pack flag numeric constants (basisu_astc_helpers.h | mod.rs)
        public const uint VALIDATE_EARLY_OUT_AT_ENDPOINT_ISE_CHECKS = 1;
        public const uint VALIDATE_SKIP_FINAL_ENDPOINT_WEIGHT_PACKING = 2;

        // Decode mode numeric constants (basisu_astc_helpers.h | mod.rs)
        public const uint DECODE_MODE_SRGB8 = 0;
        public const uint DECODE_MODE_LDR8 = 1;
        public const uint DECODE_MODE_HDR16 = 2;
        public const uint DECODE_MODE_RGB9E5 = 3;

        // ---------------------------------------------------------------------
        // Caller parameter error helper (mod.rs:assert_no_caller_error)

        /// <summary>
        /// Debug builds: asserts that <paramref name="err"/> is not classified as a caller parameter error.
        /// Release builds: compiled out. Data-driven callers invoke the <c>*Quiet</c> entry points directly.
        /// Rust: <c>astc_helpers::assert_no_caller_error</c> (<c>mod.rs</c>)
        /// </summary>
        [Conditional("DEBUG")]
        internal static void AssertNoCallerError(AstcError err, string func, Func<AstcError, bool> isCallerError)
        {
            if (err != AstcError.None)
            {
                Debug.Assert(!isCallerError(err), FormattableString.Invariant($"{func}: caller parameter error: {Describe(err)}"));
            }
        }

        // ---------------------------------------------------------------------
        // Inline header helpers (basisu_astc_helpers.h | mod.rs)

        /// <summary>
        /// Open-interval bounds check: returns <paramref name="v"/> unchanged (never throws).
        /// C++: <c>astc_helpers::bounds_check(int, int, int)</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>bounds_check</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int BoundsCheck(int v, int l, int h)
        {
            _ = l;
            _ = h;
            return v;
        }

        /// <summary>
        /// Unsigned overload of <see cref="BoundsCheck(int, int, int)"/>; returns <paramref name="v"/> unchanged.
        /// C++: <c>astc_helpers::bounds_check(uint32_t, uint32_t, uint32_t)</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>bounds_check_u32</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint BoundsCheck(uint v, uint l, uint h)
        {
            _ = l;
            _ = h;
            return v;
        }

        /// <summary>
        /// Bits <paramref name="low"/>..=<paramref name="high"/> of <paramref name="val"/>.
        /// Returns <c>null</c> if <paramref name="low"/> is outside 0..31 or width is outside 1..32.
        /// C++: <c>astc_helpers::get_bits</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>get_bits</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint? GetBits(uint val, int low, int high)
        {
            long numBits = (long)high - (long)low + 1L;
            if (numBits < 1L || numBits > 32L)
                return null;
            if (low < 0 || low >= 32)
                return null;
            uint shifted = val >> low;
            int nb = (int)numBits;
            return nb == 32 ? shifted : shifted & ((1u << nb) - 1u);
        }

        /// <summary>
        /// Number of levels of ISE range <paramref name="iseRange"/> (<see cref="AstcTables.G_BISE_LEVELS"/>);
        /// <c>null</c> for a range outside 0..=20.
        /// C++: <c>astc_helpers::get_ise_levels</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>get_ise_levels</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint? GetIseLevels(uint iseRange)
        {
            if (iseRange >= TOTAL_ISE_RANGES)
                return null;
            return AstcTables.s_biseLevels[(int)iseRange];
        }

        /// <summary>
        /// Number of bits a BISE sequence of <paramref name="count"/> values of ISE range <paramref name="range"/> takes:
        /// <c>bits * count + (trits * 8 * count + 4) / 5 + (quints * 7 * count + 2) / 3</c> (division truncates toward zero).
        /// Returns <c>null</c> for <paramref name="range"/> outside 0..=20 or if <c>int</c> arithmetic would overflow.
        /// C++: <c>astc_helpers::get_ise_sequence_bits</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>get_ise_sequence_bits</c>
        /// </summary>
        public static int? GetIseSequenceBits(int count, int range)
        {
            if (range < 0 || range >= (int)TOTAL_ISE_RANGES)
                return null;
            var row = AstcTables.s_iseRangeTable[range];
            int bits = row.Bits;
            int trits = row.Trits;
            int quints = row.Quints;

            long totalBits = (long)bits * count;
            if (totalBits < int.MinValue || totalBits > int.MaxValue)
                return null;

            long t1 = (long)(trits * 8) * count;
            if (t1 < int.MinValue || t1 > int.MaxValue)
                return null;
            long t2 = t1 + 4L;
            if (t2 < int.MinValue || t2 > int.MaxValue)
                return null;
            totalBits += t2 / 5L;
            if (totalBits < int.MinValue || totalBits > int.MaxValue)
                return null;

            long q1 = (long)(quints * 7) * count;
            if (q1 < int.MinValue || q1 > int.MaxValue)
                return null;
            long q2 = q1 + 2L;
            if (q2 < int.MinValue || q2 > int.MaxValue)
                return null;
            totalBits += q2 / 3L;
            if (totalBits < int.MinValue || totalBits > int.MaxValue)
                return null;

            return (int)totalBits;
        }

        /// <summary>
        /// Number of endpoint ISE values of colour endpoint mode <paramref name="cem"/>: <c>2 + 2 * (cem &gt;&gt; 2)</c>.
        /// C++: <c>astc_helpers::get_num_cem_values</c> (<c>basisu_astc_helpers.h</c>) | Rust: <c>get_num_cem_values</c>
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint GetNumCemValues(uint cem) => unchecked(2u + 2u * (cem >> 2));

        /// <summary>Human-readable description of <paramref name="check"/> (mirrors Rust <c>Display</c>).</summary>
        public static string Describe(this StreamlinedCheck check)
        {
            switch (check)
            {
                case StreamlinedCheck.None: return "none";
                case StreamlinedCheck.Flags: return "check 1: error, HDR solid or suboptimal-CEM flag set";
                case StreamlinedCheck.PartitionsOrCems: return "check 2: partition count or CEMs";
                case StreamlinedCheck.IseRanges: return "check 3: weight or endpoint ISE range";
                case StreamlinedCheck.DualPlane: return "check 4: dual plane / colour component selector";
                case StreamlinedCheck.Counts: return "check 5: weight or endpoint value count";
                case StreamlinedCheck.EndpointRangeNotDerived: return "check 6: weight bits or endpoint ISE range not the derived one";
                case StreamlinedCheck.ValueOutOfRange: return "check 7: endpoint or weight value out of range";
                case StreamlinedCheck.PartitionId: return "check 8: partition id";
                default: return "unknown streamlined check";
            }
        }

        /// <summary>Human-readable description of <paramref name="err"/> (mirrors Rust <c>Display</c>).</summary>
        public static string Describe(this AstcError err)
        {
            switch (err)
            {
                case AstcError.None: return "none";
                case AstcError.InvalidBlockSize: return "invalid ASTC block size";
                case AstcError.ReservedBlockMode: return "reserved block mode";
                case AstcError.VoidExtentReservedBits: return "void-extent block with invalid reserved bits";
                case AstcError.VoidExtentBadCoords: return "void-extent block with invalid coordinates";
                case AstcError.VoidExtentNanInf: return "HDR void-extent block with a NaN or infinite colour";
                case AstcError.GridExceedsBlock: return "weight grid larger than the block";
                case AstcError.InvalidGrid: return "invalid weight grid dimensions";
                case AstcError.InvalidWeightCount: return "invalid number of weights";
                case AstcError.DualPlaneFourPartitions: return "dual plane with four partitions";
                case AstcError.NotEnoughBits: return "block fields do not fit in 128 bits";
                case AstcError.TooManyEndpointValues: return "more than 18 endpoint values";
                case AstcError.EndpointRangeTooLow: return "endpoint ISE range too low";
                case AstcError.ErrorFlagSet: return "logical block has its error flag set";
                case AstcError.InvalidPartitionCount: return "invalid partition count";
                case AstcError.InvalidWeightRange: return "invalid weight ISE range";
                case AstcError.InvalidEndpointRange: return "invalid endpoint ISE range";
                case AstcError.InvalidIseRange: return "invalid ISE range";
                case AstcError.InvalidCcs: return "invalid colour component selector";
                case AstcError.UnencodableBlockMode: return "block mode cannot be encoded";
                case AstcError.InvalidPartitionId: return "invalid partition id";
                case AstcError.InvalidCem: return "invalid colour endpoint mode";
                case AstcError.CemClassSpan: return "colour endpoint modes span more than two adjacent classes";
                case AstcError.SuboptimalSinglePartition: return "suboptimal CEM encoding requested for a single-partition block";
                case AstcError.EndpointRangeMismatch: return "endpoint ISE range mismatch";
                case AstcError.ValueOutOfRange: return "endpoint or weight value out of range";
                case AstcError.HdrInLdrMode: return "HDR content decoded in an LDR decode mode";
                case AstcError.NotXuastcLdr: return "block violates the XUASTC LDR decoder preconditions";
                case AstcError.StreamlinedContract: return "streamlined XUASTC LDR packer contract failed";
                case AstcError.InvalidDecodeMode: return "invalid decode mode";
                case AstcError.InvalidRect: return "invalid texel rectangle";
                case AstcError.BufferTooSmall: return "buffer too small";
                case AstcError.DecoderNotInitialized: return "block decoder used before init";
                case AstcError.ConfigMismatch: return "block or texel does not match the block decoder's configuration";
                case AstcError.ConflictingSolidFlags: return "logical block has both the LDR and the HDR solid flags set";
                case AstcError.SinglePlaneCcs: return "single-plane logical block with a non-zero colour component selector";
                default: return "unknown ASTC error";
            }
        }
    }
}
