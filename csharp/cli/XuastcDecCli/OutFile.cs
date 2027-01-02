// OutFile.cs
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

using System.Runtime.CompilerServices;
using BasisUniversal.TexFiles;

[assembly: InternalsVisibleTo("BasisUniversal.Tests")]

namespace BasisUniversal.XuastcDecCli
{
    /// <summary>
    /// Thin CLI delegate over the shared <see cref="AtomicFile"/> writer in <c>BasisUniversal.TexFiles</c>.
    /// </summary>
    internal static class OutFile
    {
        /// <summary>
        /// Writes <paramref name="bytes"/> to <paramref name="path"/> atomically.
        /// </summary>
        public static bool TryWriteAtomic(string path, byte[] bytes, out string? errorMessage) =>
            AtomicFile.TryWriteAllBytes(path, bytes, out errorMessage);
    }
}
