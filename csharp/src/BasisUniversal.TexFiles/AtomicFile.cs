// AtomicFile.cs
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

// Rust: rust/tex-files/src/outfile.rs

using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Threading;
#if !NET8_0_OR_GREATER
using System.Diagnostics;
using System.Reflection;
using System.Runtime.ExceptionServices;
#endif

namespace BasisUniversal.TexFiles
{
    /// <summary>
    /// Atomic output file writer ("we write a valid file or we do not write a file").
    /// Writes bytes to a sibling temporary file <c>&lt;name&gt;.tmp-&lt;pid&gt;-&lt;n&gt;</c>, flushes to disk,
    /// closes it, and atomically replaces the destination (while preserving symlinks and writing directly to
    /// special device / FIFO paths).
    /// <para>
    /// On <c>.NET 8+</c> (including NativeAOT), <see cref="FileSystemInfo.LinkTarget"/> and
    /// <see cref="File.Move(string, string, bool)"/> are invoked directly with zero reflection.
    /// On the <c>netstandard2.1</c> target (such as Unity / Mono), symlink resolution and overwrite-move are
    /// runtime-dependent: they are looked up via reflection when exposed by the host runtime and otherwise fall back
    /// to <see cref="File.Replace(string, string, string)"/> / <see cref="File.Move(string, string)"/> without
    /// pre-resolving symlink targets.
    /// </para>
    /// Rust: <c>tex_files::outfile::write_atomic</c>
    /// </summary>
    public static class AtomicFile
    {
        private static long s_tempCounter;
        private const int MaxTempTries = 10000;
        private const int MaxSymlinkHops = 40;

        /// <summary>
        /// True when compiled against the <c>net8.0+</c> target where <see cref="FileSystemInfo.LinkTarget"/>,
        /// <see cref="Environment.ProcessId"/>, and <see cref="File.Move(string, string, bool)"/> are called
        /// directly with zero reflection.
        /// </summary>
        internal static bool UsesDirectNet8Apis =>
#if NET8_0_OR_GREATER
            true;
#else
            false;
#endif

#if !NET8_0_OR_GREATER
        private static readonly PropertyInfo? s_linkTargetProp = typeof(FileSystemInfo).GetProperty("LinkTarget");
        private static readonly Action<string, string, bool>? s_fileMoveOverwrite = InitFileMoveOverwrite();

        private static Action<string, string, bool>? InitFileMoveOverwrite()
        {
            try
            {
                MethodInfo? mi = typeof(File).GetMethod(
                    "Move",
                    BindingFlags.Public | BindingFlags.Static,
                    binder: null,
                    types: new[] { typeof(string), typeof(string), typeof(bool) },
                    modifiers: null);
                if (mi is null)
                    return null;
                return (Action<string, string, bool>)Delegate.CreateDelegate(typeof(Action<string, string, bool>), mi);
            }
            catch
            {
                return null;
            }
        }
#endif

        /// <summary>
        /// True on Windows for a reserved device name (<c>NUL</c>, <c>CON</c>, <c>PRN</c>, <c>AUX</c>,
        /// <c>COM1</c>-<c>COM9</c>, <c>LPT1</c>-<c>LPT9</c>, any case, with or without an extension).
        /// </summary>
        private static bool IsWindowsDeviceName(string path)
        {
            if (!RuntimeInformation.IsOSPlatform(OSPlatform.Windows))
                return false;

            string fileName = Path.GetFileName(path);
            if (string.IsNullOrEmpty(fileName))
                return false;

            int dot = fileName.IndexOf('.', StringComparison.Ordinal);
            string stem = (dot >= 0 ? fileName.Substring(0, dot) : fileName).TrimEnd().ToUpperInvariant();
            if (string.Equals(stem, "NUL", StringComparison.Ordinal)
                || string.Equals(stem, "CON", StringComparison.Ordinal)
                || string.Equals(stem, "PRN", StringComparison.Ordinal)
                || string.Equals(stem, "AUX", StringComparison.Ordinal))
            {
                return true;
            }
            if (stem.Length == 4
                && (stem.StartsWith("COM", StringComparison.Ordinal) || stem.StartsWith("LPT", StringComparison.Ordinal)))
            {
                char c = stem[3];
                return c >= '1' && c <= '9';
            }
            return false;
        }

        private static bool IsUnixDevicePath(string target)
        {
            if (RuntimeInformation.IsOSPlatform(OSPlatform.Windows))
                return false;

            string full = Path.GetFullPath(target);
            if (string.Equals(full, "/dev/null", StringComparison.Ordinal)
                || string.Equals(full, "/dev/zero", StringComparison.Ordinal)
                || string.Equals(full, "/dev/full", StringComparison.Ordinal)
                || string.Equals(full, "/dev/stdout", StringComparison.Ordinal)
                || string.Equals(full, "/dev/stderr", StringComparison.Ordinal)
                || string.Equals(full, "/dev/tty", StringComparison.Ordinal))
            {
                return true;
            }

            if (full.StartsWith("/dev/", StringComparison.Ordinal)
                && !full.StartsWith("/dev/shm/", StringComparison.Ordinal)
                && File.Exists(full))
            {
                return true;
            }

            if (full.StartsWith("/proc/", StringComparison.Ordinal)
                && full.IndexOf("/fd/", StringComparison.Ordinal) >= 0
                && File.Exists(full))
            {
                return true;
            }

            return false;
        }

        private static string StripWindowsDevicePrefix(string path)
        {
            if (RuntimeInformation.IsOSPlatform(OSPlatform.Windows)
                && path.Length >= 6
                && (path.StartsWith(@"\\?\", StringComparison.Ordinal) || path.StartsWith(@"\??\", StringComparison.Ordinal))
                && path[5] == ':')
            {
                return path.Substring(4);
            }
            return path;
        }

        /// <summary>
        /// Follows symbolic links up to <see cref="MaxSymlinkHops"/> hops so atomic replacement writes next to the
        /// final target and keeps the link intact (including dangling links).
        /// </summary>
        private static bool TryResolveLink(string path, out string target, out string? errorMessage)
        {
            target = path;
            errorMessage = null;
#if !NET8_0_OR_GREATER
            if (s_linkTargetProp is null)
                return true;
#endif

            for (int hop = 0; hop < MaxSymlinkHops; hop++)
            {
                var fi = new FileInfo(target);
#if NET8_0_OR_GREATER
                string? linkTarget = fi.LinkTarget;
#else
                string? linkTarget;
                try
                {
                    linkTarget = s_linkTargetProp.GetValue(fi) as string;
                }
                catch (TargetInvocationException tie) when (tie.InnerException is not null)
                {
                    ExceptionDispatchInfo.Capture(tie.InnerException).Throw();
                    throw;
                }
#endif
                if (linkTarget is null)
                    return true;

                linkTarget = StripWindowsDevicePrefix(linkTarget);
                if (Path.IsPathRooted(linkTarget))
                {
                    target = linkTarget;
                }
                else
                {
                    string? parent = Path.GetDirectoryName(target);
                    target = string.IsNullOrEmpty(parent) ? linkTarget : Path.Combine(parent, linkTarget);
                }
            }

            errorMessage = FormattableString.Invariant($"{path}: too many levels of symbolic links");
            return false;
        }

        private static bool TryWriteIfUnixNonSeekable(string target, byte[] bytes, out bool wasSpecial, out string? errorMessage)
        {
            wasSpecial = false;
            errorMessage = null;

            FileStream probe;
            try
            {
                // On POSIX/Linux, opening a FIFO with O_RDWR (ReadWrite) does not block waiting for a reader
                // and exposes CanSeek == false, while regular files have CanSeek == true and stay untouched.
                probe = new FileStream(target, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite);
            }
            catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException)
            {
                return true;
            }

            using (probe)
            {
                if (probe.CanSeek)
                    return true;

                wasSpecial = true;
                try
                {
                    probe.Write(bytes, 0, bytes.Length);
                    probe.Flush();
                    return true;
                }
                catch (Exception ex) when (ex is IOException || ex is UnauthorizedAccessException)
                {
                    errorMessage = ex.Message;
                    return false;
                }
            }
        }

        /// <summary>
        /// Writes <paramref name="bytes"/> to <paramref name="path"/> atomically.
        /// Returns <c>true</c> on success; on failure returns <c>false</c> with <paramref name="errorMessage"/>
        /// and cleans up any temporary file created by this call while leaving <paramref name="path"/> untouched.
        /// </summary>
        public static bool TryWriteAllBytes(string path, byte[] bytes, out string? errorMessage)
        {
            errorMessage = null;
            if (string.IsNullOrEmpty(path))
            {
                errorMessage = "path is null or empty";
                return false;
            }
            if (bytes is null)
            {
                errorMessage = "bytes is null";
                return false;
            }

            try
            {
                if (!TryResolveLink(path, out string target, out errorMessage))
                    return false;

                if (Directory.Exists(target))
                {
                    errorMessage = FormattableString.Invariant($"{target} is a directory");
                    return false;
                }

                if (IsWindowsDeviceName(target) || IsUnixDevicePath(target))
                {
                    using var devFs = new FileStream(target, FileMode.Open, FileAccess.Write, FileShare.ReadWrite);
                    devFs.Write(bytes, 0, bytes.Length);
                    devFs.Flush();
                    return true;
                }

                if (File.Exists(target))
                {
                    FileAttributes attrs = File.GetAttributes(target);
                    if ((attrs & FileAttributes.Device) != 0)
                    {
                        using var devFs = new FileStream(target, FileMode.Open, FileAccess.Write, FileShare.ReadWrite);
                        devFs.Write(bytes, 0, bytes.Length);
                        devFs.Flush();
                        return true;
                    }
                    if ((attrs & FileAttributes.ReadOnly) != 0)
                    {
                        errorMessage = FormattableString.Invariant($"{target} is read-only");
                        return false;
                    }

                    if (!RuntimeInformation.IsOSPlatform(OSPlatform.Windows))
                    {
                        bool ok = TryWriteIfUnixNonSeekable(target, bytes, out bool wasSpecial, out string? specialErr);
                        if (wasSpecial)
                        {
                            errorMessage = specialErr;
                            return ok;
                        }
                    }
                }

                string dir = Path.GetDirectoryName(target) ?? string.Empty;
                string name = Path.GetFileName(target);
                if (string.IsNullOrEmpty(name))
                    name = "out";

#if NET8_0_OR_GREATER
                int pid = Environment.ProcessId;
#else
                int pid;
                using (Process proc = Process.GetCurrentProcess())
                {
                    pid = proc.Id;
                }
#endif

                string? tmpPath = null;
                FileStream? tmpStream = null;

                for (int attempt = 0; attempt < MaxTempTries; attempt++)
                {
                    long seq = Interlocked.Increment(ref s_tempCounter) - 1L;
                    string candidateName = FormattableString.Invariant($"{name}.tmp-{pid}-{seq}");
                    string candidate = string.IsNullOrEmpty(dir) ? candidateName : Path.Combine(dir, candidateName);
                    try
                    {
                        tmpStream = new FileStream(candidate, FileMode.CreateNew, FileAccess.Write, FileShare.None);
                        tmpPath = candidate;
                        break;
                    }
                    catch (IOException) when (File.Exists(candidate))
                    {
                        // Name collision; try next counter value.
                    }
                }

                if (tmpStream is null || tmpPath is null)
                {
                    errorMessage = "no free temporary file name";
                    return false;
                }

                bool succeeded = false;
                bool keepTmpCleanup = false;
                try
                {
                    using (tmpStream)
                    {
                        tmpStream.Write(bytes, 0, bytes.Length);
                        tmpStream.Flush(flushToDisk: true);
                    }

#if NET8_0_OR_GREATER
                    // FileStream is closed before rename (Windows cannot rename an open file).
                    File.Move(tmpPath, target, overwrite: true);
#else
                    if (s_fileMoveOverwrite is not null)
                    {
                        // Uses MoveFileExW(MOVEFILE_REPLACE_EXISTING) on Windows (avoiding ReplaceFileW's
                        // ~RF*.TMP backup leaks under concurrency) and POSIX rename() on Unix.
                        try
                        {
                            s_fileMoveOverwrite(tmpPath, target, true);
                        }
                        catch (TargetInvocationException tie) when (tie.InnerException is not null)
                        {
                            ExceptionDispatchInfo.Capture(tie.InnerException).Throw();
                            throw;
                        }
                    }
                    else if (File.Exists(target))
                    {
                        try
                        {
                            File.Replace(tmpPath, target, destinationBackupFileName: null);
                        }
                        catch (FileNotFoundException)
                        {
                            // Dangling symlink on legacy runtimes without FileSystemInfo.LinkTarget:
                            // write through the symlink so the link itself is preserved.
                            using var directFs = new FileStream(target, FileMode.Create, FileAccess.Write, FileShare.None);
                            directFs.Write(bytes, 0, bytes.Length);
                            directFs.Flush(flushToDisk: true);
                            keepTmpCleanup = true;
                        }
                    }
                    else
                    {
                        try
                        {
                            File.Move(tmpPath, target);
                        }
                        catch (IOException) when (File.Exists(target))
                        {
                            File.Replace(tmpPath, target, destinationBackupFileName: null);
                        }
                    }
#endif

                    succeeded = true;
                    return true;
                }
                finally
                {
                    if (!succeeded || keepTmpCleanup)
                    {
                        try
                        {
                            if (File.Exists(tmpPath))
                                File.Delete(tmpPath);
                        }
                        catch (IOException)
                        {
                            // Best-effort cleanup of the temporary file created by this call.
                        }
                        catch (UnauthorizedAccessException)
                        {
                            // Best-effort cleanup.
                        }
                    }
                }
            }
            catch (Exception ex) when (ex is IOException
                || ex is UnauthorizedAccessException
                || ex is ArgumentException
                || ex is NotSupportedException
#if !NET8_0_OR_GREATER
                || ex is TargetInvocationException
                || ex is MethodAccessException
                || ex is MemberAccessException
#endif
                )
            {
#if !NET8_0_OR_GREATER
                errorMessage = (ex is TargetInvocationException tie && tie.InnerException is not null)
                    ? tie.InnerException.Message
                    : ex.Message;
#else
                errorMessage = ex.Message;
#endif
                return false;
            }
        }
    }
}
