#!/usr/bin/env python3
# Copyright (C) 2026 Binomial LLC
# SPDX-License-Identifier: Apache-2.0
"""
Copy only the clean, deployable WebGL demo site from webgl/ into webgl/live/
(or a custom destination), and optionally pack a .tar.gz / .tar / .zip archive.

Skips all CMake/FetchContent build junk (_deps/, CMakeFiles/, build_debug/,
Makefile, CMakeCache.txt, *.o, *.a) and repo/dev files (*.cpp, *.h,
CMakeLists.txt, *.sh, *.py, *.bat, test_*.mjs, demo-root README.md / preview.png).

Usage:
    python3 stage_deploy.py                          # stages into webgl/live/
    python3 stage_deploy.py /path/to/custom_dir      # stages into a custom dir
    python3 stage_deploy.py --tar webgl_live.tar.gz  # archive only (no webgl/live/ copy)
    python3 stage_deploy.py webgl/live --tar out.tgz # stage dir AND write archive
    python3 stage_deploy.py --zip webgl_live.zip     # zip archive only
    python3 stage_deploy.py --dry-run                # verify files/sizes without copying
"""

import argparse
import filecmp
import os
import pathlib
import shutil
import sys
import tarfile
import time
import zipfile

TOP_RUNTIME_FILES = [
    ".htaccess",
    "index.html",
    "favicon.ico",
    "image_license.txt",
    "url_options_help.js",
]

TRANSCODER_MODULES = (
    "basis_transcoder",
    "basis_transcoder_simd",
    "basis_transcoder_threads",
    "basis_transcoder_threads_simd",
    "basis_transcoder_threads_wasm64",
    "basis_transcoder_threads_wasm64_simd",
)

ENCODER_MODULES = (
    "basis_encoder",
    "basis_encoder_threads",
    "basis_encoder_threads_simd",
    "basis_encoder_threads_wasm64",
    "basis_encoder_threads_wasm64_simd",
)

# (relative build dir, explicit expected module basenames, required)
WASM_BUILD_DIRS = [
    ("transcoder/build", TRANSCODER_MODULES, True),
    ("encoder/build", ENCODER_MODULES, True),
    ("basisu_image/build", TRANSCODER_MODULES, True),
    ("exr/build", ("basisu_exr",), True),
    ("uhdr/build", ("basisu_uhdr",), False),  # optional (./build.sh basisu_uhdr)
]

DEMO_DIRS = [
    "basisu_image",
    "gltf",
    "ktx2_studio",
    "shader_deblocking",
    "texture_test",
    "video_test",
]

FORBIDDEN_DEST_SUBDIRS = set(DEMO_DIRS) | {"transcoder", "encoder", "exr", "uhdr"}

SKIP_DIR_NAMES = {
    "_deps",
    "CMakeFiles",
    "__pycache__",
    "node_modules",
    ".git",
}

SKIP_EXTS = {
    ".cpp", ".c", ".cc", ".cxx", ".h", ".hpp",
    ".py", ".pyc", ".pyo", ".bat", ".sh", ".mjs",
    ".o", ".obj", ".a", ".lib", ".pdb", ".map", ".cmake",
}

SKIP_NAMES = {
    "CMakeLists.txt",
    "CMakeCache.txt",
    "Makefile",
    ".gitignore",
    ".DS_Store",
    "Thumbs.db",
    "build_notes.txt",
    "stage_deploy.py",
}


def format_mb(num_bytes: int) -> str:
    return f"{num_bytes / 1048576.0:.1f} MB"


class ProgressPrinter:
    def __init__(self, label: str, total_files: int, total_bytes: int):
        self.label = label
        self.total_files = max(total_files, 1)
        self.total_bytes = max(total_bytes, 1)
        self.done_files = 0
        self.done_bytes = 0
        self.is_tty = sys.stdout.isatty()
        self.last_len = 0
        self.last_print = 0.0
        self.start_time = time.monotonic()

    def update(self, rel: str, file_bytes: int, force: bool = False):
        self.done_files += 1
        self.done_bytes += file_bytes
        now = time.monotonic()
        if not force and self.done_files > 1 and self.done_files < self.total_files:
            # On non-TTY streams print every ~10% or every 1.0s; on TTY throttle to 20 Hz
            min_dt = 0.05 if self.is_tty else 1.0
            if (now - self.last_print) < min_dt and file_bytes < 4 * 1048576:
                return
        self.last_print = now
        pct = 100.0 * self.done_bytes / self.total_bytes
        short_rel = rel if len(rel) <= 52 else "..." + rel[-49:]
        line = (
            f"{self.label} [{self.done_files:3d}/{self.total_files:3d} | "
            f"{pct:5.1f}% | {self.done_bytes / 1048576.0:5.1f}/{self.total_bytes / 1048576.0:5.1f} MB] "
            f"{short_rel}"
        )
        if self.is_tty:
            pad = max(0, self.last_len - len(line))
            sys.stdout.write("\r" + line + (" " * pad))
            sys.stdout.flush()
            self.last_len = len(line)
        else:
            print(line, flush=True)

    def finish(self):
        elapsed = max(time.monotonic() - self.start_time, 1e-6)
        if self.is_tty and self.last_len:
            sys.stdout.write("\n")
            sys.stdout.flush()
            self.last_len = 0
        return elapsed


def is_skipped_dir_part(part: str) -> bool:
    return part == "build" or part.startswith("build_") or part in SKIP_DIR_NAMES


def collect_files(webgl_root: pathlib.Path):
    """Return (entries, build_summary, missing_top, warnings)."""
    entries = []
    seen = set()
    missing_top = []
    warnings = []

    def add(src: pathlib.Path):
        rel = src.relative_to(webgl_root).as_posix()
        if rel not in seen:
            seen.add(rel)
            entries.append((src, rel))

    # 1. Top-level runtime site files (all required)
    for name in TOP_RUNTIME_FILES:
        p = webgl_root / name
        if p.is_file():
            add(p)
        else:
            missing_top.append(name)

    # 2. Built WASM + JS pairs using explicit module allowlists
    build_summary = []
    for rel_dir, expected_names, required in WASM_BUILD_DIRS:
        bdir = webgl_root / rel_dir
        present_names = []
        missing_names = []
        expected_files = set()

        for mod in expected_names:
            w = bdir / f"{mod}.wasm"
            j = bdir / f"{mod}.js"
            expected_files.add(w.name)
            expected_files.add(j.name)
            if w.is_file() and j.is_file():
                add(w)
                add(j)
                present_names.append(mod)
                # Optional worker sidecar for older Emscripten builds
                wk = bdir / f"{mod}.worker.js"
                if wk.is_file():
                    expected_files.add(wk.name)
                    add(wk)
            else:
                missing_names.append(mod)
                if w.is_file() != j.is_file():
                    warnings.append(f"Orphan build artifact in {rel_dir}: only one of {mod}.wasm / {mod}.js exists (skipped)")

        # Warn on any unexpected stray .wasm or .js files in the build dir (not copied)
        if bdir.is_dir():
            for stray in sorted(bdir.iterdir()):
                if stray.is_file() and stray.suffix in (".wasm", ".js") and stray.name not in expected_files:
                    warnings.append(f"Unexpected file in {rel_dir} (skipped): {stray.name}")

        build_summary.append((rel_dir, present_names, missing_names, len(expected_names), required))

    # 3. Demo directories (everything runtime; prune build*/ and junk dirs via os.walk so WSL/9p stays instant)
    for dname in DEMO_DIRS:
        ddir = webgl_root / dname
        if not ddir.is_dir():
            warnings.append(f"Demo directory missing: {dname}/")
            continue
        for cur_root, dirnames, filenames in os.walk(ddir):
            dirnames[:] = sorted(d for d in dirnames if not is_skipped_dir_part(d))
            cur_path = pathlib.Path(cur_root)
            for fname in sorted(filenames):
                p = cur_path / fname
                rel_parts = p.relative_to(webgl_root).parts
                if fname in SKIP_NAMES:
                    continue
                if p.suffix.lower() in SKIP_EXTS:
                    continue
                if fname.endswith(".d.ts"):
                    continue
                # Keep asset-level README attribution files, skip demo-root README.md and GitHub preview.png
                if len(rel_parts) == 2 and fname in ("README.md", "preview.png"):
                    continue
                add(p)

    return entries, build_summary, missing_top, warnings


def files_match(src: pathlib.Path, out: pathlib.Path) -> bool:
    if out.is_symlink() or not out.is_file():
        return False
    s_st, d_st = src.stat(), out.stat()
    if s_st.st_size != d_st.st_size:
        return False
    if s_st.st_mtime_ns == d_st.st_mtime_ns:
        return True
    if abs(s_st.st_mtime - d_st.st_mtime) < 2.0:
        return filecmp.cmp(str(src), str(out), shallow=False)
    return False


def validate_dest_path(dest: pathlib.Path, webgl_root: pathlib.Path) -> str:
    if dest == webgl_root:
        return f"Destination cannot be the webgl/ root itself ({dest})"
    if dest in webgl_root.parents:
        return f"Destination cannot be an ancestor of webgl/ ({dest})"
    if dest.exists() and not dest.is_dir():
        return f"Destination exists and is not a directory ({dest})"
    for sub in FORBIDDEN_DEST_SUBDIRS:
        sub_path = webgl_root / sub
        if dest == sub_path or sub_path in dest.parents:
            return f"Destination {dest} cannot be inside source subdir {sub_path}"
    return ""


def validate_archive_path(arch: pathlib.Path, webgl_root: pathlib.Path, stage_dest, src_paths) -> str:
    if arch.exists() and arch.is_dir():
        return f"Archive path is a directory ({arch})"
    if arch in src_paths:
        return f"Archive path would overwrite a source file ({arch})"
    for sub in FORBIDDEN_DEST_SUBDIRS:
        sub_path = webgl_root / sub
        if sub_path in arch.parents:
            return f"Archive path {arch} cannot be inside source subdir {sub_path}"
    if stage_dest is not None and (arch == stage_dest or stage_dest in arch.parents):
        return f"Archive path {arch} cannot be inside staged directory {stage_dest}"
    return ""


def normalize_tarinfo(ti: tarfile.TarInfo) -> tarfile.TarInfo:
    ti.uid = 0
    ti.gid = 0
    ti.uname = ""
    ti.gname = ""
    ti.mode = 0o755 if ti.isdir() else 0o644
    return ti


def main():
    ap = argparse.ArgumentParser(description="Stage a clean, deployable copy of webgl/ demos into webgl/live/.")
    ap.add_argument("dest", nargs="?", default=None, help="Destination directory (default: <webgl>/live unless --tar/--zip is given alone)")
    ap.add_argument("--src", default=None, help="Source webgl/ directory (defaults to this script's directory)")
    ap.add_argument("--tar", default=None, help="Write a .tar.gz / .tgz / .tar archive at this path (flat layout)")
    ap.add_argument("--zip", default=None, help="Write a .zip archive at this path (flat layout)")
    ap.add_argument("--force", action="store_true", help="Copy all files even if unchanged in destination")
    ap.add_argument("--allow-incomplete", action="store_true", help="Proceed even if required WASM builds or top-level files are missing")
    ap.add_argument("--dry-run", action="store_true", help="Verify files and sizes without copying or archiving")
    args = ap.parse_args()

    webgl_root = pathlib.Path(args.src).resolve() if args.src else pathlib.Path(__file__).resolve().parent
    if not (webgl_root / "index.html").is_file():
        print(f"ERROR: {webgl_root} does not look like basis_universal/webgl/ (missing index.html)", file=sys.stderr)
        return 1

    # Default to <webgl>/live unless the user asked only for --tar / --zip without a dest
    if args.dest is not None:
        stage_dest = pathlib.Path(args.dest).resolve()
    elif args.tar or args.zip:
        stage_dest = None
    else:
        stage_dest = webgl_root / "live"

    print(f"Scanning {webgl_root} ...", flush=True)
    entries, build_summary, missing_top, warnings = collect_files(webgl_root)
    total_bytes = sum(src.stat().st_size for src, _ in entries)
    src_paths = {src.resolve() for src, _ in entries}

    print(f"Source : {webgl_root}", flush=True)
    print(f"Dest   : {stage_dest if stage_dest else '(archive only)'}", flush=True)
    print(f"Files  : {len(entries)} files ({format_mb(total_bytes)})", flush=True)
    print("WASM builds:", flush=True)
    missing_req = bool(missing_top)
    for rel_dir, present, missing, expected, required in build_summary:
        if not missing:
            status = "OK"
        elif required:
            status = f"MISSING: {', '.join(missing)}"
            missing_req = True
        else:
            status = f"OPTIONAL/NOT BUILT ({', '.join(missing)})"
        print(f"  {rel_dir:22s}: {len(present)}/{expected} pairs  [{status}]")

    for name in missing_top:
        print(f"ERROR: Missing required top-level file: {name}", file=sys.stderr)
    for w in warnings:
        print(f"WARNING: {w}", file=sys.stderr)

    if missing_req and not args.allow_incomplete:
        print("ERROR: Required files/WASM builds are missing (run ./build.sh first, or pass --allow-incomplete).", file=sys.stderr)
        return 1

    if args.dry_run:
        return 0

    if stage_dest is not None:
        err = validate_dest_path(stage_dest, webgl_root)
        if err:
            print(f"ERROR: {err}", file=sys.stderr)
            return 1

    tar_path = pathlib.Path(args.tar).resolve() if args.tar else None
    zip_path = pathlib.Path(args.zip).resolve() if args.zip else None
    for arch in (tar_path, zip_path):
        if arch is not None:
            err = validate_archive_path(arch, webgl_root, stage_dest, src_paths)
            if err:
                print(f"ERROR: {err}", file=sys.stderr)
                return 1

    if stage_dest is not None:
        print(f"Staging {len(entries)} files ({format_mb(total_bytes)}) -> {stage_dest} ...", flush=True)
        copied = 0
        skipped_same = 0
        prog = ProgressPrinter("Staging", len(entries), total_bytes)
        for src, rel in entries:
            out = stage_dest / rel
            sz = src.stat().st_size
            if out.is_symlink():
                print(f"\nERROR: Refusing to overwrite symlink in destination: {out}", file=sys.stderr)
                return 1
            out.parent.mkdir(parents=True, exist_ok=True)
            if not args.force and files_match(src, out):
                skipped_same += 1
            else:
                shutil.copy2(src, out)
                copied += 1
            prog.update(rel, sz, force=(copied + skipped_same == len(entries)))
        elapsed = prog.finish()

        # Explicit post-copy sanity check (never stripped by python -O)
        must_have_list = [
            ".htaccess", "index.html", "favicon.ico", "image_license.txt", "url_options_help.js",
            "basisu_image/index.html", "basisu_image/assets/manifest.json",
            "ktx2_studio/index.html", "gltf/index.html", "texture_test/index.html",
            "texture_test/assets/.htaccess", "video_test/index.html", "video_test/assets/.htaccess",
            "shader_deblocking/index.html",
        ]
        if not args.allow_incomplete:
            for must_have in must_have_list:
                if not (stage_dest / must_have).is_file():
                    print(f"ERROR: Post-copy check failed — missing {must_have}", file=sys.stderr)
                    return 1

        # Detect any stale files left behind from an older run (never silently deleted)
        expected_rels = {rel for _, rel in entries}
        stale = []
        for p in sorted(stage_dest.rglob("*")):
            if p.is_file() or p.is_symlink():
                rel = p.relative_to(stage_dest).as_posix()
                if rel not in expected_rels:
                    stale.append(rel)

        print(f"Staged -> {stage_dest} (copied {copied}, unchanged {skipped_same}, {elapsed:.1f}s)")
        if stale:
            print(f"WARNING: {len(stale)} stale file(s) already in {stage_dest} not in current webgl/ build:", file=sys.stderr)
            for s in stale[:20]:
                print(f"  stale: {s}", file=sys.stderr)
            if len(stale) > 20:
                print(f"  ... and {len(stale) - 20} more", file=sys.stderr)

    if tar_path is not None:
        tar_path.parent.mkdir(parents=True, exist_ok=True)
        mode = "w" if tar_path.suffix.lower() == ".tar" else "w:gz"
        prog = ProgressPrinter("Packing tar", len(entries), total_bytes)
        with tarfile.open(tar_path, mode) as tf:
            for idx, (src, rel) in enumerate(entries, 1):
                tf.add(src, arcname=rel, recursive=False, filter=normalize_tarinfo)
                prog.update(rel, src.stat().st_size, force=(idx == len(entries)))
        elapsed = prog.finish()
        print(f"Created -> {tar_path} ({format_mb(tar_path.stat().st_size)}, {elapsed:.1f}s)")

    if zip_path is not None:
        zip_path.parent.mkdir(parents=True, exist_ok=True)
        prog = ProgressPrinter("Packing zip", len(entries), total_bytes)
        with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED) as zf:
            for idx, (src, rel) in enumerate(entries, 1):
                zf.write(src, arcname=rel)
                prog.update(rel, src.stat().st_size, force=(idx == len(entries)))
        elapsed = prog.finish()
        print(f"Created -> {zip_path} ({format_mb(zip_path.stat().st_size)}, {elapsed:.1f}s)")

    return 0


if __name__ == "__main__":
    sys.exit(main())
