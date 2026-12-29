# bc7f

A safe-Rust port of Basis Universal's real-time analytical BC7 encoder (C++ namespace `bc7f`) and its BC7 decoder
(C++ namespace `bc7u`), bit-exact with `transcoder/basisu_transcoder.cpp`. Standalone: no dependencies (not even on
`xuastc-dec`, which uses it for its BC7 output).

**Status:** a straight port (same functions, control flow, math and operation order as the C++), cross-checked byte-for-byte against the C++ transcoder (random and real BC7
blocks, generated pixel blocks with 18 flag sets, and the XUASTC LDR -> BC7 transcodes of large test corpora).

## API

```rust
use bc7f::bc7f::{fast_pack_bc7_auto_rgba, C_PACK_BC7_FLAG_DEFAULT};
use bc7f::bc7u::unpack_bc7;

let pixels: [[u8; 4]; 16] = [[255, 128, 0, 255]; 16]; // one 4x4 block, RGBA8, raster order
let mut block = [0u8; 16];
fast_pack_bc7_auto_rgba(&mut block, &pixels, C_PACK_BC7_FLAG_DEFAULT);
let mut out = [[0u8; 4]; 16];
assert!(unpack_bc7(&block, &mut out));
```

* `bc7f::bc7f` (encoder; C++ names):
  * `fast_pack_bc7_auto_rgba(block, pixels, flags) -> u32`: routes to the RGB or RGBA encoder by the alpha values;
    `fast_pack_bc7_auto_rgb` for opaque blocks (no alpha detection). Both return the block's SSE from the partially
    analytical encoders, else 0;
  * `fast_pack_bc7_rgb_analytical`, `fast_pack_bc7_rgb_partial_analytical`, `fast_pack_bc7_rgba_analytical`,
    `fast_pack_bc7_rgba_partial_analytical`; `calc_sse`; `init()` (optional: the tables are computed on first use);
  * flags `C_PACK_BC7_FLAG_*` = the C++ `cPackBC7Flag*` (same values), with the presets
    `C_PACK_BC7_FLAG_DEFAULT` (the transcoder's default), `..._DEFAULT_PARTIALLY_ANALYTICAL` (the transcoder's
    `cDecodeFlagsHighQuality`), `..._DEFAULT_FASTEST` / `_FASTER` / `_FAST` / `_NON_ANALYTICAL`, and
    `C_PACK_BC7_FLAG_EXACT_OPAQUE_ALPHA` (opaque in, opaque out);
  * `rt_encode_bc7f_flags(high_quality, exact_opaque_alpha)`: the flags the C++ real-time encoder (`rt_encode_params`)
    and the transcoder use for those two user options; `bc7f_flags_valid(flags)`: the C++ real-time encoder's flag
    validation;
  * the lower levels (`pack`, `common`, `mode13_02`, `mode45_7`, `analytical`) are public for cross-checking and
    mirror the C++ one function per function (they keep the C++ caller contracts, see Safety below).
* `bc7f::bc7u` (decoder): `unpack_bc7(block, pixels) -> bool` (any 16 bytes; false, pixels untouched, only when the
  first byte is 0, like the C++), and the logical block layer `LogBc7Block`, `unpack_bc7_log`, `pack_bc7`,
  `unpack_bc7_log_to_pixels`, endpoint and weight helpers (the C++ overloads have suffixed names, see the module docs).
* `bc7f::tables`: the BC7 tables (static data generated from the C++, CRC-pinned; the solid-color tables computed like
  the C++ init).

Not ported: the C++ SSE 4.1 paths (compiled out by default), the perf statistics, the direct ASTC -> BC7 ("latent")
transcoders. `fast_pack_astc` (bc7f's real-time ASTC LDR 4x4 encoder and BC7 -> ASTC LDR 4x4 transcoder) needs
`astc_helpers`, so it is ported in the `xuastc-dec` crate (`xuastc_dec::bc7f_astc`).

Safety: `#![forbid(unsafe_code)]`; MSRV 1.87. The top-level API does not panic on any input in release builds:
`fast_pack_bc7_auto_rgba` / `fast_pack_bc7_auto_rgb` and the `fast_pack_bc7_*_analytical` encoders accept every pixel
value and flag combination, and `unpack_bc7` every 16-byte block (fixed-size arrays, indices bounded by construction);
the same holds for the BC7 -> ASTC transcode and `fast_pack_astc` in `xuastc_dec::bc7f_astc`. The lower-level public
helpers in `bc7u` and `bc7f` keep the C++ caller contracts: debug builds check them with `debug_assert!`, and
out-of-contract arguments may panic (for example `bc7u::quant_endpoint_pbit` with `iscalep < 1`).

## License

Copyright (C) 2019-2026 Binomial LLC. All Rights Reserved. Apache License, Version 2.0 (`../LICENSE`).
