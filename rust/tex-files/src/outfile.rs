// outfile.rs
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

//! Atomic output files: "we write a valid file or we do not write a file".
//!
//! [`write_atomic`] writes the bytes to a new temporary file next to the destination, flushes it to the device
//! (`sync_all`, so deferred write errors such as a full disk or an NFS failure are reported here, and a power loss can't
//! leave a zero-length file under the final name), closes it, then renames it onto the final name. A reader never sees
//! a partial file under the final name: it is either absent (or the previous file) or complete.
//!
//! * The temporary file is `<name>.tmp-<pid>-<n>` in the destination's directory (so the rename stays on one file
//!   system), `n` from a process-wide counter. It is created with `create_new` (never opening an existing file); if the
//!   name is taken, the next `n` is tried. On any error the temporary file is removed, but only one this call created;
//!   a file that happens to have such a name is never touched.
//! * `std::fs::rename` replaces an existing destination on every platform std supports (on Windows std uses its
//!   replace-existing rename: `SetFileInformationByHandle` with POSIX semantics or `MoveFileExW` with
//!   `MOVEFILE_REPLACE_EXISTING`, depending on the Rust and Windows versions), so re-running into the same directory
//!   works.
//! * A destination that exists and isn't a regular file or a directory (`/dev/null`, a device, a FIFO), and on Windows a
//!   reserved device name (`NUL`, `CON`, `COM1`, ...), is written directly: no temporary file, no rename.
//! * A symbolic link is resolved, and the file is written atomically next to the link's final target, so the link is
//!   kept (a dangling link's target is created).
//! * An existing read-only destination, and an existing directory, are errors before anything is written (as the C++
//!   tools' `fopen` fails there).
//! * Limitation: if the process is killed between creating the temporary file and the rename, the temporary file is
//!   left behind (nothing else is: the destination is untouched).

use std::ffi::OsString;
use std::fs::{File, OpenOptions};
use std::io::{self, ErrorKind, Write};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};

/// The process-wide counter of temporary file names.
static TEMP_COUNTER: AtomicU64 = AtomicU64::new(0);

/// How many temporary names are tried before giving up (only when all of them already exist).
const MAX_TEMP_TRIES: u32 = 10_000;

/// The temporary file name for `path` with counter `n`: `<name>.tmp-<pid>-<n>` in the same directory.
#[must_use]
pub fn temp_path(path: &Path, n: u64) -> PathBuf {
    let mut name: OsString = path.file_name().map_or_else(|| OsString::from("out"), OsString::from);
    name.push(format!(".tmp-{}-{n}", std::process::id()));
    path.with_file_name(name)
}

/// The path the bytes go to: `path`, or, for a symbolic link, its final target (a dangling link: the target it names,
/// resolved against the link's directory; at most 40 links are followed).
fn resolve_link(path: &Path) -> io::Result<PathBuf> {
    let mut p = path.to_path_buf();
    for _ in 0..40 {
        match std::fs::symlink_metadata(&p) {
            Ok(m) if m.file_type().is_symlink() => {
                let t = std::fs::read_link(&p)?;
                p = if t.is_absolute() { t } else { p.parent().map_or_else(|| t.clone(), |d| d.join(&t)) };
            }
            _ => return Ok(p),
        }
    }
    Err(io::Error::other(format!("{}: too many levels of symbolic links", path.display())))
}

/// True on Windows for a reserved device name (`NUL`, `CON`, `PRN`, `AUX`, `COM1`-`COM9`, `LPT1`-`LPT9`, any case, with
/// or without an extension): Windows maps those names to devices in every directory, and std's metadata doesn't
/// report them as special files.
fn is_windows_device_name(path: &Path) -> bool {
    if !cfg!(windows) {
        return false;
    }
    let Some(name) = path.file_name().and_then(|n| n.to_str()) else {
        return false;
    };
    let stem = name.split('.').next().unwrap_or("").trim_end().to_ascii_uppercase();
    matches!(stem.as_str(), "NUL" | "CON" | "PRN" | "AUX")
        || ((stem.starts_with("COM") || stem.starts_with("LPT"))
            && stem.len() == 4
            && stem.as_bytes().get(3).is_some_and(|c| (b'1'..=b'9').contains(c)))
}

/// Writes `bytes` to `path` atomically (module docs).
///
/// # Errors
/// A read-only or directory destination, or the create / write / sync / rename error; the temporary file this call
/// created is removed, and `path` is untouched.
pub fn write_atomic(path: &Path, bytes: &[u8]) -> io::Result<()> {
    let target = resolve_link(path)?;
    if is_windows_device_name(&target) {
        let mut f = OpenOptions::new().write(true).open(&target)?;
        return f.write_all(bytes).and_then(|()| f.flush());
    }
    if let Ok(m) = std::fs::metadata(&target) {
        if m.is_dir() {
            return Err(io::Error::other(format!("{} is a directory", target.display())));
        }
        if !m.is_file() {
            // A device or other special file: write straight to it.
            let mut f = OpenOptions::new().write(true).open(&target)?;
            return f.write_all(bytes).and_then(|()| f.flush());
        }
        if m.permissions().readonly() {
            return Err(io::Error::new(ErrorKind::PermissionDenied, format!("{} is read-only", target.display())));
        }
    }
    let (tmp, mut f) = create_temp(&target)?;
    let written = (|| {
        f.write_all(bytes)?;
        f.flush()?;
        f.sync_all()
    })();
    // `f` is closed here, before the rename (Windows cannot rename an open file).
    drop(f);
    let r = written.and_then(|()| std::fs::rename(&tmp, &target));
    if r.is_err() {
        // Only the temporary file this call created: never the destination.
        let _ = std::fs::remove_file(&tmp);
    }
    r
}

/// Creates a new temporary file next to `target` (`create_new`; the next counter value when a name is taken).
fn create_temp(target: &Path) -> io::Result<(PathBuf, File)> {
    for _ in 0..MAX_TEMP_TRIES {
        let tmp = temp_path(target, TEMP_COUNTER.fetch_add(1, Ordering::Relaxed));
        match OpenOptions::new().write(true).create_new(true).open(&tmp) {
            Ok(f) => return Ok((tmp, f)),
            Err(e) if e.kind() == ErrorKind::AlreadyExists => {}
            Err(e) => return Err(e),
        }
    }
    Err(io::Error::new(ErrorKind::AlreadyExists, "no free temporary file name"))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn dir(tag: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("xuastc_dec_outfile_{tag}_{}", std::process::id()));
        std::fs::create_dir_all(&d).unwrap();
        d
    }

    fn names(d: &Path) -> Vec<OsString> {
        let mut v: Vec<_> = std::fs::read_dir(d).unwrap().map(|e| e.unwrap().file_name()).collect();
        v.sort();
        v
    }

    #[test]
    fn writes_and_replaces_without_leftovers() {
        let d = dir("replace");
        let p = d.join("a.bin");
        write_atomic(&p, b"first, longer contents").unwrap();
        assert_eq!(std::fs::read(&p).unwrap(), b"first, longer contents");
        // Replacing an existing file works (Windows too) and leaves only the destination.
        write_atomic(&p, b"second").unwrap();
        assert_eq!(std::fs::read(&p).unwrap(), b"second");
        assert_eq!(names(&d), vec![OsString::from("a.bin")]);
    }

    #[test]
    fn failure_leaves_nothing() {
        let d = dir("fail");
        // The destination's directory does not exist: the temporary file cannot be created, nothing is written.
        let p = d.join("missing_subdir").join("a.bin");
        assert!(write_atomic(&p, b"x").is_err());
        assert!(!p.exists());
        // A directory destination is an error up front, and nothing is created.
        let target = d.join("is_a_dir");
        std::fs::create_dir_all(target.join("inner")).unwrap();
        assert!(write_atomic(&target, b"x").is_err());
        assert!(target.is_dir());
        assert_eq!(names(&d), vec![OsString::from("is_a_dir")]);
    }

    #[test]
    fn existing_temp_name_is_untouched() {
        let d = dir("taken");
        let p = d.join("b.bin");
        // Occupy the next few temporary names; the writer must skip them and leave them alone.
        let next = TEMP_COUNTER.load(Ordering::Relaxed);
        let taken: Vec<PathBuf> = (next..next + 50).map(|n| temp_path(&p, n)).collect();
        for t in &taken {
            std::fs::write(t, b"not ours").unwrap();
        }
        write_atomic(&p, b"data").unwrap();
        assert_eq!(std::fs::read(&p).unwrap(), b"data");
        // Another test may have used counter values meanwhile; every pre-existing file is still there, unchanged.
        for t in &taken {
            assert_eq!(std::fs::read(t).unwrap(), b"not ours");
        }
    }

    #[test]
    fn read_only_destination_errors() {
        let d = dir("ro");
        let p = d.join("c.bin");
        std::fs::write(&p, b"keep").unwrap();
        let mut perm = std::fs::metadata(&p).unwrap().permissions();
        perm.set_readonly(true);
        std::fs::set_permissions(&p, perm).unwrap();
        let e = write_atomic(&p, b"new").unwrap_err();
        assert_eq!(e.kind(), ErrorKind::PermissionDenied);
        assert_eq!(std::fs::read(&p).unwrap(), b"keep");
        assert_eq!(names(&d), vec![OsString::from("c.bin")]);
    }

    #[test]
    fn concurrent_writers_leave_one_complete_file() {
        let d = dir("concurrent");
        let p = d.join("d.bin");
        let contents: Vec<Vec<u8>> = (0u8..8).map(|i| vec![i; 64 * 1024]).collect();
        std::thread::scope(|s| {
            for c in &contents {
                let p = &p;
                s.spawn(move || {
                    for _ in 0..4 {
                        // A rename onto a file another thread is replacing can fail on Windows; that's an error,
                        // never a partial file.
                        let _ = write_atomic(p, c);
                    }
                });
            }
        });
        let got = std::fs::read(&p).unwrap();
        assert!(contents.contains(&got), "a complete file from one writer");
        assert_eq!(names(&d), vec![OsString::from("d.bin")]);
    }

    #[test]
    fn special_destination_is_written_directly() {
        let null = if cfg!(windows) { Path::new("NUL") } else { Path::new("/dev/null") };
        write_atomic(null, b"discarded").unwrap();
    }

    // Compiled everywhere so the workspace has the same test count on every platform; the body runs on Unix only
    // (symlinks need extra privileges on Windows).
    #[test]
    fn symlink_is_kept() {
        #[cfg(unix)]
        {
            let d = dir("link");
            let real = d.join("real.bin");
            std::fs::write(&real, b"old").unwrap();
            let link = d.join("link.bin");
            std::os::unix::fs::symlink("real.bin", &link).unwrap();
            write_atomic(&link, b"new").unwrap();
            assert!(std::fs::symlink_metadata(&link).unwrap().file_type().is_symlink());
            assert_eq!(std::fs::read(&real).unwrap(), b"new");
        }
    }
}
