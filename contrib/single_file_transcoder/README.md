# Single File Basis Universal Transcoder

The script `combine.py` creates an _amalgamated_ C++ source file that can be used with or without `basisu_transcoder.h`. This _isn't_ a header-only file but it does offer a similar level of simplicity when integrating into a project.

A pre-amalgamated `basisu_transcoder.cpp` is committed directly in this directory (superseding the former `contrib/previewers/lib/basisu_transcoder.cpp`, with Zstd left as `#include "../zstd/zstd.h"` via `-k ../../zstd/zstd.h` so third-party Zstd headers are never mixed into our file). To regenerate `basisu_transcoder.cpp` from the transcoder sources:
```
cd basis_universal/contrib/single_file_transcoder

python3 combine.py -r ../../transcoder -k ../../zstd/zstd.h -o basisu_transcoder.cpp basisu_transcoder-in.cpp
```
Then add the resulting file to your project (see the [example files](examples)).

The transcoder requires C++17 (`-std=c++17` with gcc/clang, `/std:c++17` with MSVC) and assumes default IEEE-754 round-to-nearest-even (`FE_TONEAREST`) rounding; compile it with `-fno-strict-aliasing` under gcc/clang, and do not enable fast-math (`-ffast-math`, `-Ofast`, `-ffinite-math-only`, `/fp:fast` — compile-time `#error`; `-DBASISU_ALLOW_UNSAFE_FP_MATH` overrides for testing). On targets with hardware FMA (ARM64/AArch64, RISC-V, or x86-64 with `-mfma`/`-march=native`), we recommend also passing `-ffp-contract=off` on gcc/clang (MSVC's default `/fp:precise` already disables FMA contraction) for bit-exact scalar-vs-SIMD and cross-ISA / cross-compiler output (`#pragma STDC FP_CONTRACT OFF` alone is ignored by GCC and overridden by Clang's `-ffp-contract=fast`; omitting `-ffp-contract=off` preserves full quality, but output may not be bitwise exact vs. the SIMD kernels and triggers a startup `stderr` warning unless `-DBASISU_DETECT_FP_CONTRACTION=0` is defined). Zstd support (`BASISD_SUPPORT_KTX2_ZSTD`) is enabled by default, so add an include path resolving `../zstd/zstd.h` (e.g. `-I../../../transcoder` from `examples/`, or place `zstd/zstd.h` at `../zstd/zstd.h` relative to `basisu_transcoder.cpp`'s directory) and compile the Zstd single-file decoder [`zstd/zstddeclib.c`](../../zstd/zstddeclib.c) as C, without the C++ options. Alternatively, to use a system or external `libzstd` (>= 1.4.0) instead of the vendored `zstd/`, define `-DBASISD_USE_EXTERNAL_ZSTD=1` (includes `<zstd.h>`, or define `-DBASISU_ZSTD_HEADER=...` to a custom include token such as `<zstd/zstd.h>` or `"my_zstd.h"`) and link `-lzstd` without compiling `zstd/zstddeclib.c`. For example, from the `examples` directory:
```
cc -c ../../../zstd/zstddeclib.c
c++ -std=c++17 -fno-strict-aliasing -ffp-contract=off -I../../../transcoder simple.cpp zstddeclib.o
```
To build without Zstd (and without `zstddeclib.c`), define `BASISD_SUPPORT_KTX2_ZSTD=0`: Zstd supercompressed KTX2 files, and XUASTC LDR or XUBC7 data using Zstd, then cannot be transcoded. `create_transcoder.sh` compiles and runs `simple.cpp` with Zstd, as above.

If certain features will _never_ be enabled, e.g. ETC1S to BC7 with `BASISD_SUPPORT_BC7_MODE5=0`, then `combine.py` can be told to exclude their table files with the `-x` option (write to a custom output path so you don't overwrite the tracked canonical `basisu_transcoder.cpp`):
```
python3 combine.py -r ../../transcoder -k ../../zstd/zstd.h -x basisu_transcoder_tables_bc7_m5_color.inc -x basisu_transcoder_tables_bc7_m5_alpha.inc -o custom_basisu_transcoder.cpp basisu_transcoder-in.cpp
```
Only exclude a table file when its feature is also turned off in that build (e.g. compile with `-DBASISD_SUPPORT_BC7_MODE5=0`), otherwise the build fails. `create_transcoder.sh` and the examples exclude nothing.

The combiner script can also generate separate amalgamated header and source files, using the `-k` option to keep the specified inline directive, and `-p` to keep the `#pragma once` directives in the header (use a separate output path/directory if running inside this repo checkout):
```
python3 combine.py -r ../../transcoder -o basisu_transcoder.h -p ../../transcoder/basisu_transcoder.h

python3 combine.py -r ../../transcoder -k ../../zstd/zstd.h -k basisu_transcoder.h -o custom_basisu_transcoder.cpp basisu_transcoder-in.cpp
```
Use `basisu_transcoder-in.cpp` as the source input (it defines `BASISU_ASTC_HELPERS_IMPLEMENTATION` before the kept header), and pass the same `-r` and `-x` options to both commands.

Note: the amalgamation script requires Python 3.8 or newer. It was tested on Windows and Mac.

Why?
----

Because all it now takes to support Basis Universal is the addition of a single file, two if using the header, with no configuration or further build steps (the out-of-the-box defaults tailor the included formats for various platforms).

The library is small, adding, for example, around 250kB to an Emscripten compiled WebAssembly project (with transcoding disabled for BC7 and ATC; disabling ASTC will remove a further 64kB, and `gzip` will approximately half the `wasm` file).
