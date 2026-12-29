// cli.rs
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

//! End-to-end tests of the `xuastc-dec` binary on a small crate test file (`../xuastc-dec/tests/data`).

use std::path::{Path, PathBuf};
use std::process::{Command, Output};

fn exe() -> Command {
    Command::new(env!("CARGO_BIN_EXE_xuastc-dec"))
}

fn data(name: &str) -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR")).join("../xuastc-dec/tests/data").join(name)
}

/// A fresh output directory under the target dir (never removed by the test; the target dir is disposable).
fn out_dir(tag: &str) -> PathBuf {
    let d = Path::new(env!("CARGO_TARGET_TMPDIR")).join(format!("cli_{tag}_{}", std::process::id()));
    std::fs::create_dir_all(&d).unwrap();
    d
}

/// stdout without the debug build banner, after checking it: a debug build (these tests and the binary share the
/// profile) prints `DEBUG build (assertions enabled)` as its first line, a release build never prints it. With the
/// banner removed, a `--quiet` run's stdout is empty.
fn stdout_text(o: &Output) -> String {
    let s = String::from_utf8_lossy(&o.stdout).into_owned();
    let first = format!("{}\n", tex_files::DEBUG_BUILD_BANNER);
    if cfg!(debug_assertions) {
        assert!(s.starts_with(&first), "debug build: no banner first in\n{s}");
        s[first.len()..].to_string()
    } else {
        assert!(!s.contains(tex_files::DEBUG_BUILD_BANNER), "release build printed the debug banner:\n{s}");
        s
    }
}

#[test]
fn debug_build_banner_first() {
    // Every command, incl. --help, --version, a usage error and a failing input: the banner first (debug) or not at all
    // (release). stdout_text() checks it.
    let f = data("c_arith_8x8_mips_primed.ktx2");
    let o = exe().arg("--version").output().unwrap();
    assert!(o.status.success() && stdout_text(&o).starts_with("xuastc-dec "), "{}", String::from_utf8_lossy(&o.stdout));
    assert_ne!(stdout_text(&exe().arg("--help").output().unwrap()), "");
    assert!(stdout_text(&exe().arg("info").arg(&f).output().unwrap()).contains("Format: XUASTC LDR 8x8"));
    assert_eq!(stdout_text(&exe().arg("bogus").output().unwrap()), "");
    assert_eq!(stdout_text(&exe().arg("info").arg("missing.ktx2").output().unwrap()), "");
    assert_eq!(tex_files::DEBUG_BUILD_BANNER, "DEBUG build (assertions enabled)");
}

#[test]
fn info_validate_decode() {
    let f = data("c_arith_8x8_mips_primed.ktx2");
    let o = exe().arg("info").arg(&f).output().unwrap();
    assert!(o.status.success());
    let s = String::from_utf8_lossy(&o.stdout);
    assert!(s.contains("Format: XUASTC LDR 8x8") && s.contains("Image L8 Y0 F0: 1x1"), "{s}");
    let o = exe().arg("validate").arg(&f).args(["--threads", "2"]).output().unwrap();
    assert!(o.status.success(), "{}", String::from_utf8_lossy(&o.stderr));

    // "unpack" is the documented command; "decode" is an alias with identical output.
    for (cmd, dir) in [("unpack", "plain"), ("decode", "plain_alias")] {
        let d = out_dir(dir);
        let o = exe().arg(cmd).arg(&f).arg("--out-dir").arg(&d).args(["--deblock", "on"]).output().unwrap();
        assert!(o.status.success(), "{cmd}: {}", String::from_utf8_lossy(&o.stderr));
        for l in 0..9 {
            assert!(d.join(format!("L{l}_Y0_F0.astc")).is_file());
            assert!(d.join(format!("L{l}_Y0_F0.png")).is_file());
        }
    }
    for l in 0..9 {
        for ext in ["astc", "png"] {
            let name = format!("L{l}_Y0_F0.{ext}");
            assert_eq!(
                std::fs::read(out_dir("plain").join(&name)).unwrap(),
                std::fs::read(out_dir("plain_alias").join(&name)).unwrap(),
                "{name}"
            );
        }
    }
}

#[test]
fn usage_and_bad_input_exit_codes() {
    assert_eq!(exe().arg("bogus").output().unwrap().status.code(), Some(2));
    // `info` decodes nothing, so it takes no --threads.
    let f = data("c_hybrid_8x8_primed.ktx2");
    assert_eq!(exe().arg("info").arg(&f).args(["--threads", "2"]).output().unwrap().status.code(), Some(2));
    // No --out-dir: writes into the current directory.
    let cwd = out_dir("cwd_default");
    let o = exe().current_dir(&cwd).arg("unpack").arg(&f).output().unwrap();
    assert!(o.status.success(), "{}", String::from_utf8_lossy(&o.stderr));
    assert!(cwd.join("L0_Y0_F0.astc").is_file() && cwd.join("L0_Y0_F0.png").is_file());
    // unpack lists every file it wrote (bare names without --out-dir).
    let listing = String::from_utf8_lossy(&o.stdout);
    assert!(
        listing.contains("wrote L0_Y0_F0.astc")
            && listing.contains("wrote L0_Y0_F0.png")
            && listing.contains("files) to"),
        "{listing}"
    );
    // --quiet / -q: no informational output for unpack and validate, same files written.
    let qd = out_dir("quiet");
    let o = exe().arg("unpack").arg(&f).arg("--out-dir").arg(&qd).arg("--quiet").output().unwrap();
    assert!(o.status.success() && stdout_text(&o).is_empty(), "{}", String::from_utf8_lossy(&o.stdout));
    assert!(qd.join("L0_Y0_F0.png").is_file());
    let o = exe().arg("validate").arg(&f).arg("-q").output().unwrap();
    assert!(o.status.success() && stdout_text(&o).is_empty(), "{}", String::from_utf8_lossy(&o.stdout));
    // info's output is the requested report: --quiet is not an info option.
    assert_eq!(exe().arg("info").arg(&f).arg("--quiet").output().unwrap().status.code(), Some(2));
    // --prefix: names start with the input file's stem; same bytes as the unprefixed files.
    let o = exe().current_dir(&cwd).arg("unpack").arg(&f).arg("--prefix").output().unwrap();
    assert!(o.status.success(), "{}", String::from_utf8_lossy(&o.stderr));
    for ext in ["astc", "png"] {
        let plain = std::fs::read(cwd.join(format!("L0_Y0_F0.{ext}"))).unwrap();
        let prefixed = std::fs::read(cwd.join(format!("c_hybrid_8x8_primed_L0_Y0_F0.{ext}"))).unwrap();
        assert_eq!(plain, prefixed, "{ext}");
    }
    // --prefix is an unpack option only.
    assert_eq!(exe().arg("validate").arg(&f).arg("--prefix").output().unwrap().status.code(), Some(2));
    // A missing input file is an I/O error (exit 2), for the alias too.
    assert_eq!(exe().args(["unpack", "no_such_file.ktx2"]).output().unwrap().status.code(), Some(2));
    assert_eq!(exe().args(["decode", "no_such_file.ktx2"]).output().unwrap().status.code(), Some(2));
    // A file that is not KTX2: rejected (exit 1).
    let bad = out_dir("bad").join("bad.ktx2");
    std::fs::write(&bad, b"not a ktx2 file at all").unwrap();
    assert_eq!(exe().arg("info").arg(&bad).output().unwrap().status.code(), Some(1));
    // Another KTX2 format (DFD colour model patched to ETC1S = 163): named, pointing to basisu_unpack; exit 1.
    let mut k = std::fs::read(&f).unwrap();
    let dfd = usize::try_from(u32::from_le_bytes(k[48..52].try_into().unwrap())).unwrap();
    k[dfd + 12] = 163; // DFD block: [total size][vendor/type][version/size][colorModel, ...]
    let etc = out_dir("other_format").join("etc1s_like.ktx2");
    std::fs::write(&etc, &k).unwrap();
    let o = exe().arg("info").arg(&etc).output().unwrap();
    assert_eq!(o.status.code(), Some(1));
    let err = String::from_utf8_lossy(&o.stderr);
    assert!(
        err.contains("is ETC1S, not XUASTC LDR") && err.contains("basisu_unpack") && !err.contains("--help"),
        "{err}"
    );
    // I/O problems: clear message, exit 2, but no "run --help" hint (the command line was fine).
    let o = exe().args(["info", "no_such_file.ktx2"]).output().unwrap();
    let err = String::from_utf8_lossy(&o.stderr);
    assert!(o.status.code() == Some(2) && err.contains("file not found") && !err.contains("--help"), "{err}");
    let o = exe().arg("info").arg(out_dir("a_dir")).output().unwrap();
    let err = String::from_utf8_lossy(&o.stderr);
    assert!(o.status.code() == Some(2) && err.contains("is a directory") && !err.contains("--help"), "{err}");
    // A real command-line mistake keeps the hint.
    let o = exe().args(["info", "--bogus", "x"]).output().unwrap();
    assert!(String::from_utf8_lossy(&o.stderr).contains("--help"));
    // --e2e is not a CLI option (cross-check dump layouts belong to the external verification harness).
    let d = out_dir("e2e");
    assert_eq!(
        exe().arg("decode").arg(&f).arg("--out-dir").arg(&d).arg("--e2e").output().unwrap().status.code(),
        Some(2)
    );
}

#[test]
fn closed_stdout_is_not_a_panic() {
    // `xuastc-dec info f.ktx2 | head`: the reader goes away. The read end is closed before the child (still starting
    // up) writes, so its first write fails with a broken pipe: it must stop quietly (exit 0), not panic like
    // `println!` (exit 101, "failed printing to stdout").
    use std::io::Read;
    use std::process::Stdio;
    let f = data("c_arith_8x8_mips_primed.ktx2");
    for args in [vec!["info".into(), f.into_os_string()], vec!["--help".into()]] {
        let mut child =
            exe().args(&args).stdout(Stdio::piped()).stderr(Stdio::piped()).spawn().expect("spawn xuastc-dec");
        drop(child.stdout.take());
        let mut err = String::new();
        child.stderr.take().unwrap().read_to_string(&mut err).unwrap();
        let status = child.wait().unwrap();
        assert_eq!(status.code(), Some(0), "{args:?}: {err}");
        assert!(!err.contains("panicked"), "{args:?}: {err}");
    }
}

/// The files of one unpack run, by name (sorted; our own lower-case extensions).
fn listing(d: &Path) -> Vec<String> {
    let mut v: Vec<String> =
        std::fs::read_dir(d).unwrap().map(|e| e.unwrap().file_name().to_string_lossy().into_owned()).collect();
    v.sort();
    v
}

/// The default unpack output set (.astc + .png + BC7 .dds per image), `--dds-mip-chain` (one mip-chain .dds per layer /
/// face instead), the suppress options, `--prefix` naming, the `decode` alias and `--high-quality`; identical files for
/// every `--threads`.
#[test]
#[allow(clippy::case_sensitive_file_extension_comparisons)] // our own lower-case output names
fn unpack_outputs_and_options() {
    let f = data("c_arith_8x8_mips_primed.ktx2");
    let run = |tag: &str, args: &[&str]| -> PathBuf {
        let d = out_dir(tag);
        let o = exe().arg("unpack").arg(&f).arg("--out-dir").arg(&d).args(args).output().unwrap();
        assert!(o.status.success(), "{tag}: {}", String::from_utf8_lossy(&o.stderr));
        let s = String::from_utf8_lossy(&o.stdout);
        // Every written file is listed.
        for name in listing(&d) {
            assert!(s.contains(&name), "{tag}: {name} not listed in\n{s}");
        }
        d
    };
    let mut want = Vec::new();
    for l in 0..9 {
        for ext in ["astc", "dds", "png"] {
            want.push(format!("L{l}_Y0_F0.{ext}"));
        }
    }
    want.sort();
    let all = run("dds_all", &["--threads", "1"]);
    let chain_dir = run("dds_chain", &["--dds-mip-chain"]);
    let mut want_chain: Vec<String> = want.iter().filter(|n| !n.ends_with(".dds")).cloned().collect();
    want_chain.push("Y0_F0_mips.dds".to_owned());
    want_chain.sort();
    assert_eq!(listing(&chain_dir), want_chain);
    assert_eq!(listing(&all), want);
    // The per-level .dds: DDS + DX10 header (148 bytes) + ceil(w/4) * ceil(h/4) blocks of the true (unpadded) size.
    let l0 = std::fs::read(all.join("L0_Y0_F0.dds")).unwrap();
    let dw = |i: usize| u32::from_le_bytes(l0[i * 4..i * 4 + 4].try_into().unwrap()) as usize;
    assert_eq!(&l0[0..4], b"DDS ");
    let (h, w) = (dw(3), dw(4));
    assert_eq!(l0.len(), 148 + w.div_ceil(4) * h.div_ceil(4) * 16, "{w}x{h}");
    let chain = std::fs::read(chain_dir.join("Y0_F0_mips.dds")).unwrap();
    let mips: usize = (0..9).map(|l| std::fs::read(all.join(format!("L{l}_Y0_F0.dds"))).unwrap().len() - 148).sum();
    assert_eq!(chain.len(), 148 + mips);
    assert_eq!(u32::from_le_bytes(chain[28..32].try_into().unwrap()), 9, "mip count");

    // Same bytes for every thread count.
    for t in ["0", "3", "100000"] {
        let d = run(&format!("dds_t{t}"), &["--threads", t]);
        for name in &want {
            assert_eq!(std::fs::read(d.join(name)).unwrap(), std::fs::read(all.join(name)).unwrap(), "{name} t{t}");
        }
    }
    // Suppress options.
    let no_astc = run("dds_noastc", &["--no-astc"]);
    assert!(listing(&no_astc).iter().all(|n| !n.ends_with(".astc")) && listing(&no_astc).len() == want.len() - 9);
    let no_dds = run("dds_nodds", &["--no-dds"]);
    assert!(listing(&no_dds).iter().all(|n| !n.ends_with(".dds")) && listing(&no_dds).len() == want.len() - 9);
    let neither = run("dds_neither", &["--no-dds", "--no-astc"]);
    assert_eq!(listing(&neither).len(), 9);
    assert!(
        !String::from_utf8_lossy(
            &exe().arg("unpack").arg(&f).arg("--out-dir").arg(&no_dds).arg("--no-dds").output().unwrap().stdout
        )
        .contains("Warning")
    );
    // --no-dds makes --dds-mip-chain and --high-quality no-ops: a warning each (stdout, also under -q).
    let warn_dir = out_dir("dds_nodds_warn");
    let out = exe()
        .arg("unpack")
        .arg(&f)
        .arg("--out-dir")
        .arg(&warn_dir)
        .args(["--no-dds", "--dds-mip-chain", "--high-quality", "-q"])
        .output()
        .unwrap();
    assert!(out.status.success(), "{}", String::from_utf8_lossy(&out.stderr));
    let stdout = String::from_utf8_lossy(&out.stdout);
    assert!(stdout.contains("Warning: --dds-mip-chain has no effect with --no-dds"), "{stdout}");
    assert!(stdout.contains("Warning: --high-quality has no effect with --no-dds"), "{stdout}");
    assert_eq!(String::from_utf8_lossy(&out.stderr), "");
    assert!(listing(&warn_dir).iter().all(|n| !n.ends_with(".dds")) && listing(&warn_dir).len() == want.len() - 9);
    // --prefix names every output.
    let pre = run("dds_prefix", &["--prefix"]);
    assert!(listing(&pre).iter().all(|n| n.starts_with("c_arith_8x8_mips_primed_")), "{:?}", listing(&pre));
    assert_eq!(listing(&pre).len(), want.len());
    // --high-quality changes only the BC7 files (the bc7f partially analytical mode).
    let hq = run("dds_hq", &["--high-quality"]);
    assert_eq!(std::fs::read(hq.join("L0_Y0_F0.png")).unwrap(), std::fs::read(all.join("L0_Y0_F0.png")).unwrap());
    assert_eq!(std::fs::read(hq.join("L0_Y0_F0.dds")).unwrap().len(), l0.len());
    // The decode alias writes the same files.
    let d = out_dir("dds_alias");
    assert!(exe().arg("decode").arg(&f).arg("--out-dir").arg(&d).output().unwrap().status.success());
    assert_eq!(listing(&d), want);
    // validate / info are unaffected by the unpack-only options.
    assert_eq!(exe().arg("validate").arg(&f).arg("--no-dds").output().unwrap().status.code(), Some(2));
}

/// FNV-1a 64 over the sorted file names and contents of a directory (pins an unpack run's exact output bytes).
fn dir_hash(d: &Path) -> u64 {
    let mut h: u64 = 0xcbf2_9ce4_8422_2325;
    let mut eat = |b: &[u8]| {
        for &c in b {
            h ^= u64::from(c);
            h = h.wrapping_mul(0x0100_0000_01b3);
        }
    };
    for name in listing(d) {
        eat(name.as_bytes());
        eat(&std::fs::read(d.join(&name)).unwrap());
    }
    h
}

/// No `<name>.tmp-<pid>` file is ever left behind (success or failure).
fn assert_no_tmp(d: &Path) {
    if d.exists() {
        let l = listing(d);
        assert!(l.iter().all(|n| !n.contains(".tmp-")), "stray temporary file in {}: {l:?}", d.display());
    }
}

/// `c_arith_8x8_mips_primed.ktx2` with its last level's (L8, decoded last) stream bytes overwritten: the container is
/// fine and levels 0-7 decode, but level 8 fails.
fn corrupt_last_level(tag: &str) -> PathBuf {
    let mut k = std::fs::read(data("c_arith_8x8_mips_primed.ktx2")).unwrap();
    let rd = |i: usize| usize::try_from(u64::from_le_bytes(k[i..i + 8].try_into().unwrap())).unwrap();
    let levels = u32::from_le_bytes(k[40..44].try_into().unwrap()) as usize;
    assert_eq!(levels, 9);
    let (off, len) = (rd(80 + 24 * 8), rd(80 + 24 * 8 + 8));
    k[off..off + len].fill(0xA5);
    let p = out_dir(tag).join("bad_last_level.ktx2");
    std::fs::write(&p, &k).unwrap();
    p
}

/// "We write a valid file or we do not write a file": a decode error in a later image writes no output at all (not
/// even the output directory), with and without --dds-mip-chain, and leaves an existing output set untouched.
#[test]
fn failed_unpack_writes_nothing() {
    let good = data("c_arith_8x8_mips_primed.ktx2");
    let bad = corrupt_last_level("bad_input");
    let o = exe().arg("validate").arg(&bad).output().unwrap();
    assert_eq!(o.status.code(), Some(1), "the corrupt level must fail to decode");
    assert!(String::from_utf8_lossy(&o.stderr).contains("level 8"), "{}", String::from_utf8_lossy(&o.stderr));
    for (tag, args) in [("fail_default", &[][..]), ("fail_chain", &["--dds-mip-chain"][..])] {
        // A new output directory: not created.
        let d = out_dir(tag).join("new_out");
        let o = exe().arg("unpack").arg(&bad).arg("--out-dir").arg(&d).args(args).output().unwrap();
        assert_eq!(o.status.code(), Some(1), "{tag}: {}", String::from_utf8_lossy(&o.stderr));
        assert!(!d.exists(), "{tag}: output directory created: {:?}", listing(&d));
        assert!(!String::from_utf8_lossy(&o.stdout).contains("wrote"), "{tag}");
        // An existing directory holding a previous good run (same names): every file untouched, nothing added.
        let d = out_dir(&format!("{tag}_existing"));
        let o = exe().arg("unpack").arg(&good).arg("--out-dir").arg(&d).args(args).output().unwrap();
        assert!(o.status.success(), "{tag}: {}", String::from_utf8_lossy(&o.stderr));
        let (names, h) = (listing(&d), dir_hash(&d));
        // Same file name as the good input, so a partial run would overwrite the good files.
        let bad_same_name = out_dir(&format!("{tag}_bad_same")).join("c_arith_8x8_mips_primed.ktx2");
        std::fs::copy(&bad, &bad_same_name).unwrap();
        for prefix in [&[][..], &["--prefix"][..]] {
            let o = exe()
                .arg("unpack")
                .arg(&bad_same_name)
                .arg("--out-dir")
                .arg(&d)
                .args(args)
                .args(prefix)
                .output()
                .unwrap();
            assert_eq!(o.status.code(), Some(1), "{tag} {prefix:?}");
        }
        assert_eq!(listing(&d), names, "{tag}");
        assert_eq!(dir_hash(&d), h, "{tag}");
        assert_no_tmp(&d);
    }
}

/// Normal runs write exactly the bytes they wrote before the atomic writer (pinned hashes of the whole output set),
/// also when re-run over existing files (rename replaces on every platform), and leave no temporary files.
#[test]
fn unpack_output_bytes_pinned() {
    let f = data("c_arith_8x8_mips_primed.ktx2");
    for (tag, args, files, want) in [
        ("pin_default", &[][..], 27, 0xf780_2fe5_2783_3cca_u64),
        ("pin_chain", &["--dds-mip-chain"][..], 19, 0xda1d_f7d1_3084_8f78),
    ] {
        let d = out_dir(tag);
        for round in 0..2 {
            let o = exe().arg("unpack").arg(&f).arg("--out-dir").arg(&d).args(args).arg("-q").output().unwrap();
            assert!(o.status.success(), "{tag} {round}: {}", String::from_utf8_lossy(&o.stderr));
            assert_no_tmp(&d);
            assert_eq!(listing(&d).len(), files, "{tag} {round}");
            assert_eq!(dir_hash(&d), want, "{tag} {round}: {:#x}", dir_hash(&d));
        }
    }
}

/// A write that fails after earlier files were written (here: one output name is a non-empty directory, so its rename
/// fails): exit 2, the error names the failed file and lists the complete files written before it; no temporary file
/// is left behind.
#[test]
fn write_failure_reports_written_files() {
    let f = data("c_arith_8x8_mips_primed.ktx2");
    let d = out_dir("write_fail");
    std::fs::create_dir_all(d.join("L1_Y0_F0.png").join("blocker")).unwrap();
    let o = exe().arg("unpack").arg(&f).arg("--out-dir").arg(&d).arg("-q").output().unwrap();
    assert_eq!(o.status.code(), Some(2));
    let err = String::from_utf8_lossy(&o.stderr);
    assert!(err.contains("cannot write") && err.contains("L1_Y0_F0.png"), "{err}");
    // Written in order L0 .astc / .png / .dds, then L1 .astc, then the L1 .png fails.
    assert!(err.contains("4 complete file(s) were written before it") && err.contains("L1_Y0_F0.astc"), "{err}");
    assert!(!err.contains("--help"), "{err}");
    let mut want = vec!["L0_Y0_F0.astc", "L0_Y0_F0.dds", "L0_Y0_F0.png", "L1_Y0_F0.astc", "L1_Y0_F0.png"];
    want.sort_unstable();
    assert_eq!(listing(&d), want);
    assert_no_tmp(&d);
}

/// A closed stdout (`xuastc-dec info x.ktx2 | head -c 5`) and a closed stderr: no panic, as C's printf.
#[test]
fn closed_pipes_never_panic() {
    use std::process::Stdio;
    let f = data("c_arith_8x8_mips_primed.ktx2");
    let mut child = exe().arg("info").arg(&f).stdout(Stdio::piped()).stderr(Stdio::piped()).spawn().unwrap();
    drop(child.stdout.take());
    let o = child.wait_with_output().unwrap();
    assert!(!String::from_utf8_lossy(&o.stderr).contains("panicked"));
    assert_eq!(o.status.code(), Some(0));
    // An error message to a closed stderr.
    let mut child = exe().arg("info").arg("missing.ktx2").stdout(Stdio::null()).stderr(Stdio::piped()).spawn().unwrap();
    drop(child.stderr.take());
    let st = child.wait().unwrap();
    assert_ne!(st.code(), Some(101), "a panic exits with 101");
}

/// A file name that is not valid Unicode: `x<invalid>y` + `suffix` (Unix: byte 0xFF; Windows: an unpaired surrogate),
/// plus the U+FFFD form a lossy conversion would give.
#[cfg(any(unix, windows))]
fn non_unicode_name(suffix: &str) -> (std::ffi::OsString, String) {
    #[cfg(unix)]
    let name = {
        use std::os::unix::ffi::OsStringExt;
        let mut b = vec![b'x', 0xFF, b'y'];
        b.extend_from_slice(suffix.as_bytes());
        std::ffi::OsString::from_vec(b)
    };
    #[cfg(windows)]
    let name = {
        use std::os::windows::ffi::OsStringExt;
        let mut w = vec![u16::from(b'x'), 0xD800, u16::from(b'y')];
        w.extend(suffix.encode_utf16());
        std::ffi::OsString::from_wide(&w)
    };
    assert!(name.to_str().is_none());
    (name, format!("x\u{FFFD}y{suffix}"))
}

/// Creates an empty file at `path` (a non-Unicode name), or returns false when the file system refuses such names:
/// macOS APFS fails with EILSEQ (errno 92 on Apple targets only; Linux EILSEQ is 84). The test then returns early
/// (passes with a note), so the test count stays the same on every OS.
#[cfg(any(unix, windows))]
fn create_non_unicode_or_skip(path: &Path) -> bool {
    match std::fs::File::create(path) {
        Ok(_) => true,
        Err(e) if cfg!(target_vendor = "apple") && e.raw_os_error() == Some(92) => {
            eprintln!("SKIPPED: this file system rejects non-UTF-8 file names ({e})");
            false
        }
        Err(e) => panic!("cannot create {}: {e}", path.display()),
    }
}

/// Review 2026-11-24 (P2): `--prefix` keeps an input stem that is not valid Unicode exactly (it was converted lossily,
/// so the files were written under a U+FFFD name). Same bytes as the unprefixed files.
#[cfg(any(unix, windows))]
#[test]
fn prefix_keeps_non_unicode_stem() {
    let d = out_dir("prefix_non_unicode");
    let (name, _) = non_unicode_name(".ktx2");
    let input = d.join(&name);
    if !create_non_unicode_or_skip(&input) {
        return;
    }
    std::fs::copy(data("c_hybrid_8x8_primed.ktx2"), &input).unwrap();
    let plain = out_dir("prefix_non_unicode_plain");
    let o = exe().arg("unpack").arg(&input).arg("--out-dir").arg(&plain).arg("-q").output().unwrap();
    assert!(o.status.success(), "{}", String::from_utf8_lossy(&o.stderr));
    let o = exe().arg("unpack").arg(&input).arg("--out-dir").arg(&d).arg("--prefix").arg("-q").output().unwrap();
    assert!(o.status.success(), "{}", String::from_utf8_lossy(&o.stderr));
    let (stem, lossy_stem) = non_unicode_name("");
    for ext in ["astc", "png", "dds"] {
        let mut f = stem.clone();
        f.push(format!("_L0_Y0_F0.{ext}"));
        let prefixed = std::fs::read(d.join(&f)).unwrap();
        assert_eq!(std::fs::read(plain.join(format!("L0_Y0_F0.{ext}"))).unwrap(), prefixed, "{ext}");
        assert!(!d.join(format!("{lossy_stem}_L0_Y0_F0.{ext}")).exists(), "lossy name written");
    }
}
