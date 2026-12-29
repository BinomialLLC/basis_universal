# Regression tests for basisu_pack's -dev_encode_time CLI option.
#
# Locates basisu_pack via:
#   1. BASISU_PACK_EXE env var (explicit; fails if set to a nonexistent path)
#   2. Sibling basisu_pack[.exe] next to BASISU_EXE (if set)
#   3. In-tree bin/basisu_pack[.exe] under REPO
# Skips if none is present.
#
# Note: warnings or Debug build banners on stdout before ENCODE_MS are allowed
# by design; tests verify exit code 0, valid output file, banner suppression in
# normal runs, and a matching "^ENCODE_MS: [0-9]+\.[0-9]{3}$" line with a
# finite non-negative float.

import math
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

from tests.conftest import REPO, missing_env_file
from tests.helpers import KTX2_IDENTIFIER, parse_ktx2_header

ENCODE_MS_RE = re.compile(r"^ENCODE_MS: ([0-9]+\.[0-9]{3})$")


def _resolve_exe(path_str: str):
    p = Path(path_str)
    if p.is_file():
        return str(p)
    w = shutil.which(path_str)
    if not w and sys.platform == "win32":
        w = shutil.which(path_str + ".exe")
    return w


def _require_test_file(rel: str) -> Path:
    p = REPO / "test_files" / rel
    if not p.is_file():
        missing_env_file("BASISU_PY_REPO_DIR", f"missing test image: {p}")
    return p


def find_basisu_pack() -> str:
    env_pack = os.environ.get("BASISU_PACK_EXE")
    if env_pack:
        found = _resolve_exe(env_pack)
        if not found:
            pytest.fail(f"BASISU_PACK_EXE is set but not found: {env_pack}")
        return found

    env_basisu = os.environ.get("BASISU_EXE")
    if env_basisu:
        resolved = _resolve_exe(env_basisu)
        if resolved:
            sibling = Path(resolved).with_name("basisu_pack.exe" if sys.platform == "win32" else "basisu_pack")
            if sibling.is_file():
                return str(sibling)

    in_tree = REPO / "bin" / ("basisu_pack.exe" if sys.platform == "win32" else "basisu_pack")
    if in_tree.is_file():
        return str(in_tree)

    pytest.skip("basisu_pack binary not found (set BASISU_PACK_EXE or build bin/basisu_pack)")


def _extract_encode_ms(stdout: str) -> float:
    matches = []
    for line in stdout.splitlines():
        m = ENCODE_MS_RE.match(line)
        if m:
            matches.append(float(m.group(1)))
    assert len(matches) == 1, f"expected exactly one ENCODE_MS line on stdout, got {matches!r}; stdout={stdout!r}"
    ms = matches[0]
    assert math.isfinite(ms) and ms >= 0.0, f"invalid ENCODE_MS value: {ms}"
    return ms


def _run_pack(exe: str, args: list[str]) -> subprocess.CompletedProcess:
    return subprocess.run(
        [exe, *args],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=120,
        check=False,
    )


def test_dev_encode_time_ktx2_clean(tmp_path):
    exe = find_basisu_pack()
    src = _require_test_file("deflate_no_huffman_16x16.png")
    out = tmp_path / "out_bc1.ktx2"

    r = _run_pack(exe, ["-file", str(src), "-format", "bc1", "-dev_encode_time", "-output_file", str(out)])
    assert r.returncode == 0, f"basisu_pack failed: rc={r.returncode}\nstdout={r.stdout}\nstderr={r.stderr}"
    assert "Basis Universal GPU Texture Packer" not in r.stdout
    _extract_encode_ms(r.stdout)

    data = out.read_bytes()
    assert data[:12] == KTX2_IDENTIFIER
    hdr = parse_ktx2_header(data)
    assert hdr["width"] == 16 and hdr["height"] == 16


def test_dev_encode_time_dds_clean(tmp_path):
    exe = find_basisu_pack()
    src = _require_test_file("deflate_no_huffman_16x16.png")
    out = tmp_path / "out_bc7.dds"

    r = _run_pack(exe, ["-file", str(src), "-format", "bc7", "-dds", "-dev_encode_time", "-output_file", str(out)])
    assert r.returncode == 0, f"basisu_pack failed: rc={r.returncode}\nstdout={r.stdout}\nstderr={r.stderr}"
    assert "Basis Universal GPU Texture Packer" not in r.stdout
    _extract_encode_ms(r.stdout)

    data = out.read_bytes()
    assert len(data) > 148 and data[:4] == b"DDS "


def test_dev_encode_time_with_warning_format(tmp_path):
    """Formats like BC4 may emit an sRGB->UNORM warning before ENCODE_MS; stdout must still carry a valid ENCODE_MS line."""
    exe = find_basisu_pack()
    src = _require_test_file("deflate_no_huffman_16x16.png")
    out = tmp_path / "out_bc4.ktx2"

    r = _run_pack(exe, ["-file", str(src), "-format", "bc4", "-dev_encode_time", "-output_file", str(out)])
    assert r.returncode == 0, f"basisu_pack failed: rc={r.returncode}\nstdout={r.stdout}\nstderr={r.stderr}"
    assert "Basis Universal GPU Texture Packer" not in r.stdout
    assert "Warning:" in r.stdout, f"expected sRGB->UNORM warning for BC4; stdout={r.stdout!r}"
    _extract_encode_ms(r.stdout)

    data = out.read_bytes()
    hdr = parse_ktx2_header(data)
    assert hdr["width"] == 16 and hdr["height"] == 16


def test_dev_encode_time_mt_parity(tmp_path):
    """1T vs 4T with -dev_encode_time both succeed, emit valid ENCODE_MS lines, and write byte-identical outputs."""
    exe = find_basisu_pack()
    src = _require_test_file("tough.png")
    out1 = tmp_path / "tough_1t.ktx2"
    out4 = tmp_path / "tough_4t.ktx2"

    r1 = _run_pack(exe, ["-file", str(src), "-format", "bc1", "-max_threads", "1", "-dev_encode_time", "-output_file", str(out1)])
    r4 = _run_pack(exe, ["-file", str(src), "-format", "bc1", "-max_threads", "4", "-dev_encode_time", "-output_file", str(out4)])
    assert r1.returncode == 0, f"1T failed: {r1.stdout}\n{r1.stderr}"
    assert r4.returncode == 0, f"4T failed: {r4.stdout}\n{r4.stderr}"
    assert "Basis Universal GPU Texture Packer" not in r1.stdout
    assert "Basis Universal GPU Texture Packer" not in r4.stdout
    _extract_encode_ms(r1.stdout)
    _extract_encode_ms(r4.stdout)

    b1 = out1.read_bytes()
    b4 = out4.read_bytes()
    assert b1[:12] == KTX2_IDENTIFIER
    assert b1 == b4, f"1T ({len(b1)} bytes) != 4T ({len(b4)} bytes)"


def test_dev_encode_time_version_keeps_banner():
    """-version overrides -dev_encode_time banner suppression in prescan."""
    exe = find_basisu_pack()
    r = _run_pack(exe, ["-dev_encode_time", "-version"])
    assert r.returncode == 0, f"-version failed: rc={r.returncode}\nstdout={r.stdout}\nstderr={r.stderr}"
    assert "Basis Universal GPU Texture Packer" in r.stdout
    assert "ENCODE_MS:" not in r.stdout
