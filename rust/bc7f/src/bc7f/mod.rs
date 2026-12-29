// bc7f/mod.rs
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

//! The BC7 encoder: C++ namespace `bc7f` of `transcoder/basisu_transcoder.cpp`, scalar path
//! (`BASISU_BC7F_PERF_STATS` = 0), ported as a straight translation.
//!
//! Modules:
//! * [`pack`]: the physical block packers and the p-bit searches (`basisu_transcoder.cpp`);
//! * [`common`]: constants, from/to quantizers, `init()` tables, least squares, `eval_weights_*`, the analytical SSE
//!   estimates, `calc_sse` (`basisu_transcoder.cpp`);
//! * [`mode13_02`]: the 2- and 3-subset RGB modes (`basisu_transcoder.cpp`);
//! * [`mode45_7`]: dual plane (modes 4/5) and mode 7 (`basisu_transcoder.cpp`);
//! * [`analytical`]: the top-level encoders `fast_pack_bc7_*` (`basisu_transcoder.cpp`).
//!
//! Not ported: the direct ASTC -> BC7 ("latent") transcoders and the perf statistics (`basisu_transcoder.cpp`).
//! `fast_pack_astc` (the real-time ASTC LDR 4x4 encoder and the BC7 -> ASTC LDR 4x4 transcoder) needs `astc_helpers`,
//! so it lives in the `xuastc-dec` crate (`xuastc_dec::bc7f_astc`).

pub mod analytical;
pub mod common;
pub mod mode13_02;
pub mod mode45_7;
pub mod pack;

pub use analytical::{
    fast_pack_bc7_auto_rgb, fast_pack_bc7_auto_rgba, fast_pack_bc7_rgb_analytical,
    fast_pack_bc7_rgb_partial_analytical, fast_pack_bc7_rgba_analytical, fast_pack_bc7_rgba_partial_analytical,
};
pub use common::{calc_sse, init};

// The low-level encoder configuration flags: C++ `bc7f::cPackBC7Flag*` (basisu_transcoder_internal.h), same values.

/// C++ `cPackBC7FlagUse2SubsetsRGB`: use mode 1/3 for RGB blocks.
pub const C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB: u32 = 1;
/// C++ `cPackBC7FlagUse2SubsetsRGBA`: use mode 7 for RGBA blocks.
pub const C_PACK_BC7_FLAG_USE_2_SUBSETS_RGBA: u32 = 2;
/// C++ `cPackBC7FlagUse3SubsetsRGB`: also use mode 0/2 (needs [`C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB`]).
pub const C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB: u32 = 4;
/// C++ `cPackBC7FlagUseDualPlaneRGB`: mode 4/5 for RGB blocks.
pub const C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGB: u32 = 8;
/// C++ `cPackBC7FlagUseDualPlaneRGBA`: mode 4/5 for RGBA blocks.
pub const C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGBA: u32 = 16;
/// C++ `cPackBC7FlagPBitOpt`: p-bit optimization on some modes.
pub const C_PACK_BC7_FLAG_PBIT_OPT: u32 = 32;
/// C++ `cPackBC7FlagPBitOptMode6`: p-bit optimization on mode 6 (opaque alpha may decode as 254, see
/// [`C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA`]).
pub const C_PACK_BC7_FLAG_PBIT_OPT_MODE6: u32 = 64;
/// C++ `cPackBC7FlagUseTrivialMode6`: trivial mode 6 encoder on very low variance blocks.
pub const C_PACK_BC7_FLAG_USE_TRIVIAL_MODE6: u32 = 128;
/// C++ `cPackBC7FlagPartiallyAnalyticalRGB`.
pub const C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB: u32 = 256;
/// C++ `cPackBC7FlagPartiallyAnalyticalRGBA`.
pub const C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA: u32 = 512;
/// C++ `cPackBC7FlagNonAnalyticalRGB` (needs [`C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB`]).
pub const C_PACK_BC7_FLAG_NON_ANALYTICAL_RGB: u32 = 1024;
/// C++ `cPackBC7FlagNonAnalyticalRGBA` (needs [`C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA`]).
pub const C_PACK_BC7_FLAG_NON_ANALYTICAL_RGBA: u32 = 2048;
/// C++ `cPackBC7FlagASTCCompatible`: only 2/3-subset patterns in common with ASTC LDR 4x4.
pub const C_PACK_BC7_FLAG_ASTC_COMPATIBLE: u32 = 4096;
/// C++ `cPackBC7FlagDisableRGBDualPlane`: no RGB dual plane channels (A is OK).
pub const C_PACK_BC7_FLAG_DISABLE_RGB_DUAL_PLANE: u32 = 8192;
/// C++ `cPackBC7FlagExactOpaqueAlpha`: every opaque input block decodes with alpha 255 exactly (`basisu_transcoder_internal.h`).
pub const C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA: u32 = 16384;

/// C++ `cPackBC7FlagDefaultFastest`.
pub const C_PACK_BC7_FLAG_DEFAULT_FASTEST: u32 = C_PACK_BC7_FLAG_USE_TRIVIAL_MODE6;
/// C++ `cPackBC7FlagDefaultFaster`.
pub const C_PACK_BC7_FLAG_DEFAULT_FASTER: u32 =
    C_PACK_BC7_FLAG_PBIT_OPT | C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGBA | C_PACK_BC7_FLAG_USE_TRIVIAL_MODE6;
/// C++ `cPackBC7FlagDefaultFast`.
pub const C_PACK_BC7_FLAG_DEFAULT_FAST: u32 = C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB
    | C_PACK_BC7_FLAG_USE_2_SUBSETS_RGBA
    | C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGBA
    | C_PACK_BC7_FLAG_PBIT_OPT
    | C_PACK_BC7_FLAG_USE_TRIVIAL_MODE6;
/// C++ `cPackBC7FlagDefault` (the transcoder's default BC7 flags).
pub const C_PACK_BC7_FLAG_DEFAULT: u32 =
    (C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB | C_PACK_BC7_FLAG_USE_2_SUBSETS_RGBA | C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB)
        | (C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGB | C_PACK_BC7_FLAG_USE_DUAL_PLANE_RGBA)
        | (C_PACK_BC7_FLAG_PBIT_OPT | C_PACK_BC7_FLAG_PBIT_OPT_MODE6)
        | C_PACK_BC7_FLAG_USE_TRIVIAL_MODE6;
/// C++ `cPackBC7FlagDefaultPartiallyAnalytical` (the transcoder's `cDecodeFlagsHighQuality` BC7 flags).
pub const C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL: u32 =
    C_PACK_BC7_FLAG_DEFAULT | (C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB | C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA);
/// C++ `cPackBC7FlagDefaultNonAnalytical`.
pub const C_PACK_BC7_FLAG_DEFAULT_NON_ANALYTICAL: u32 = (C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL
    | (C_PACK_BC7_FLAG_NON_ANALYTICAL_RGB | C_PACK_BC7_FLAG_NON_ANALYTICAL_RGBA))
    & !C_PACK_BC7_FLAG_USE_TRIVIAL_MODE6;

/// The `bc7f` flags of the C++ real-time encoders' two user options, exactly as `basist::rt_encode_params`
/// (`set_high_quality()`, `m_bc7_exact_opaque_alpha`; `basisu_rt_encode.inl`) and the transcoder (`cDecodeFlagsHighQuality`,
/// `cDecodeFlagsBC7ExactOpaqueAlpha`, `basisu_transcoder.cpp`) map them for BC7: [`C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL`] if
/// `high_quality` (slower, usually higher quality) else [`C_PACK_BC7_FLAG_DEFAULT`], plus
/// [`C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA`] if `exact_opaque_alpha` (opaque blocks always decode alpha 255; costs about
/// 0.1-0.2 dB RGB PSNR). For the ASTC LDR 4x4 encoder (`xuastc_dec::bc7f_astc::fast_pack_astc`) the C++
/// `rt_encode_params::m_astc_bc7f_flags` default is [`C_PACK_BC7_FLAG_DEFAULT`] and `set_high_quality()` leaves it
/// unchanged (the partially analytical mode measured lower PSNR there).
///
/// ```
/// use bc7f::bc7f::{C_PACK_BC7_FLAG_DEFAULT, C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA, rt_encode_bc7f_flags};
/// assert_eq!(rt_encode_bc7f_flags(false, true), C_PACK_BC7_FLAG_DEFAULT | C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA);
/// ```
#[must_use]
pub fn rt_encode_bc7f_flags(high_quality: bool, exact_opaque_alpha: bool) -> u32 {
    (if high_quality { C_PACK_BC7_FLAG_DEFAULT_PARTIALLY_ANALYTICAL } else { C_PACK_BC7_FLAG_DEFAULT })
        | if exact_opaque_alpha { C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA } else { 0 }
}

/// C++ `bc7f_flags_valid()` (`basisu_rt_encode.inl`): only the known `C_PACK_BC7_FLAG_*` bits, `USE_3_SUBSETS_RGB` only
/// with `USE_2_SUBSETS_RGB`, `NON_ANALYTICAL_RGB(A)` only with `PARTIALLY_ANALYTICAL_RGB(A)` (the C++ real-time encoder
/// rejects other values as caller errors; the encoders themselves accept any value, `0` included: mode 5 for solid
/// blocks, mode 6 for all others).
#[must_use]
pub fn bc7f_flags_valid(flags: u32) -> bool {
    if (flags & !((C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA << 1) - 1)) != 0 {
        return false;
    }
    if (flags & C_PACK_BC7_FLAG_USE_3_SUBSETS_RGB) != 0 && (flags & C_PACK_BC7_FLAG_USE_2_SUBSETS_RGB) == 0 {
        return false;
    }
    if (flags & C_PACK_BC7_FLAG_NON_ANALYTICAL_RGB) != 0 && (flags & C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGB) == 0 {
        return false;
    }
    if (flags & C_PACK_BC7_FLAG_NON_ANALYTICAL_RGBA) != 0 && (flags & C_PACK_BC7_FLAG_PARTIALLY_ANALYTICAL_RGBA) == 0 {
        return false;
    }
    true
}
