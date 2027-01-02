#!/usr/bin/env python3
"""compare_golden_dumps.py - checks an x87/FMA build's expected output differences against the reference build (SSE/x64 without FMA contraction).

  1. Reference build: basisu_api_test --golden-dump <ref dir>          (also writes the reference RGBA32 images)
  2. Test build:      basisu_api_test --golden-dump <test dir> --golden-ref <ref dir>
  3. compare_golden_dumps.py <ref dir> <test dir> [--max-loss 0.1] [--max-loss-x87 0.25] [--max-loss-small 1.0] [--min-exact-psnr 60] [--max-block-loss 6]

Both dumps hold golden_psnr.txt: "<key> <PSNR dB> <worst 4x4 block PSNR dB> <pixels>", one line per golden row and level/layer/face
(and per bc7 identity preset), all measured against the same reference images (the reference build's RGBA32 output). FAILURE if:
  - the reference dump isn't from a reference build with its own images, the test dump isn't measured against reference images,
    or the reference dump has no golden rows;
  - a reference line is missing from the test dump;
  - a line's PSNR is more than --max-loss dB below the reference's (--max-loss-x87 for an x87 test build, whose 80-bit intermediates move
    the real-time encoders' choices more: about 0.11 dB on kodim01.dds's ETC1/ETC2 rows; --max-loss-small for images under 64x64 pixels);
  - a line that's exact in the reference build (99 dB: an RGBA32 row, the reference image itself) is below --min-exact-psnr dB;
  - its worst 4x4 block is more than --max-block-loss dB below the reference's worst block (or below --min-exact-psnr - --max-block-loss
    when the reference worst block is exact, >= 99 dB);
  - any PSNR is non-finite (NaN/Inf), any key is duplicated, or a test row's pixel count differs from the reference's.
Exit code: 0 SUCCESS, 1 FAILURE, 2 usage error or unreadable dump.
"""
import math, os, sys


def load(d):
    path = os.path.join(d, "golden_psnr.txt")
    rows, hdr = {}, {}
    with open(path) as f:
        for line in f:
            line = line.strip()
            if line.startswith("#"):
                for name in ("fp variant", "reference images"):
                    if line.startswith(f"# {name}:"):
                        hdr[name] = line.split(":", 1)[1].strip()
                continue
            if line:
                k, p, w, n = line.rsplit(" ", 3)
                if k in rows:
                    raise ValueError(f"duplicate key '{k}' in {path}")
                p_val, w_val, n_val = float(p), float(w), int(n)
                if not (math.isfinite(p_val) and math.isfinite(w_val)):
                    raise ValueError(f"non-finite PSNR for '{k}' in {path}: {p} {w}")
                if n_val < 0:
                    raise ValueError(f"negative pixel count for '{k}' in {path}: {n}")
                rows[k] = (p_val, w_val, n_val)
    return rows, hdr


def main(argv):
    opts = {"--max-loss": 0.1, "--max-loss-x87": 0.25, "--max-loss-small": 1.0, "--min-exact-psnr": 60.0, "--max-block-loss": 6.0}
    args = []
    i = 0
    while i < len(argv):
        if argv[i] in opts:
            if i + 1 >= len(argv):
                print(__doc__); return 2
            try:
                val = float(argv[i + 1])
            except ValueError:
                print(__doc__); return 2
            if not math.isfinite(val):
                print(__doc__); return 2
            opts[argv[i]] = val
            i += 2
        elif argv[i].startswith("-"):
            print(__doc__); return 2
        else:
            args.append(argv[i]); i += 1
    if len(args) != 2:
        print(__doc__); return 2
    try:
        ref, ref_hdr = load(args[0])
        test, test_hdr = load(args[1])
    except (OSError, ValueError) as e:
        print(f"can't read a dump: {e}")
        print("FAILURE")
        return 2

    fails = 0
    def fail(msg):
        nonlocal fails
        print(f"FAIL {msg}")
        fails += 1

    if ref_hdr.get("fp variant") != "reference":
        fail(f"the reference dump {args[0]} is from an '{ref_hdr.get('fp variant')}' build, not a reference build")
    if ref_hdr.get("reference images") != "own":
        fail(f"the reference dump {args[0]} was measured against other images ({ref_hdr.get('reference images')})")
    if not test_hdr.get("reference images"):
        fail(f"the test dump {args[1]} is missing the '# reference images:' header")
    elif test_hdr.get("reference images") == "own" and test_hdr.get("fp variant") != "reference":
        fail(f"the test dump {args[1]} was measured against its own images: run it with --golden-ref <reference dump dir>")
    if not any(k.startswith("golden/") for k in ref):
        fail(f"the reference dump {args[0]} has no golden rows (was it run with --golden-dump, i.e. --full and the golden group?)")

    worst, changed = (0.0, "-"), 0
    for k, (rp, rw, n) in sorted(ref.items()):
        if k not in test:
            fail(f"{k}: missing from the test dump")
            continue
        tp, tw, tn = test[k]
        if not (math.isfinite(rp) and math.isfinite(rw) and math.isfinite(tp) and math.isfinite(tw)):
            fail(f"{k}: non-finite PSNR (ref {rp}/{rw}, test {tp}/{tw})")
            continue
        if tn != n:
            fail(f"{k}: pixel count {tn} differs from reference {n}")
            continue
        d = tp - rp
        changed += (d != 0.0) or (tw != rw)
        if rp >= 99.0:
            if tp < opts["--min-exact-psnr"]:
                fail(f"{k}: {tp:.2f} dB from the reference build's image (limit {opts['--min-exact-psnr']} dB)")
        else:
            full_limit = opts["--max-loss-x87"] if test_hdr.get("fp variant") == "x87" else opts["--max-loss"]
            limit = full_limit if n >= 4096 else opts["--max-loss-small"]
            if d < worst[0]:
                worst = (d, k)
            if d < -limit:
                fail(f"{k}: PSNR {tp:.4f} dB is {-d:.4f} dB below the reference's {rp:.4f} dB (limit {limit} dB, {n} pixels)")
        if rw >= 99.0:
            exact_blk_min = opts["--min-exact-psnr"] - opts["--max-block-loss"]
            if tw < exact_blk_min:
                fail(f"{k}: worst 4x4 block {tw:.2f} dB on exact reference row (limit {exact_blk_min:.2f} dB)")
        elif tw < rw - opts["--max-block-loss"]:
            fail(f"{k}: worst 4x4 block {tw:.2f} dB vs the reference's {rw:.2f} dB (limit {opts['--max-block-loss']} dB)")
    extra = sorted(set(test) - set(ref))
    if extra:
        print(f"note: {len(extra)} line(s) only in the test dump (not compared), e.g. {extra[0]}")

    print(f"reference: {ref_hdr.get('fp variant')}, test: {test_hdr.get('fp variant')}: {len(ref)} lines ({changed} differ), "
          f"worst PSNR delta {worst[0]:+.4f} dB ({worst[1]}); {fails} failure(s)")
    print("FAILURE" if fails else "SUCCESS")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
