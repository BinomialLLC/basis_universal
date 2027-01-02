// DetOps.cs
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

// Determinism & netstandard2.1 / C# 9.0 portability helpers.

using System;
using System.IO;
using System.Runtime.CompilerServices;
using System.Threading;

[assembly: InternalsVisibleTo("BasisUniversal.Tests")]

namespace BasisUniversal.AstcHelpers
{
    /// <summary>
    /// Cross-OS, cross-ISA, and netstandard2.1 determinism primitives shared by all Basis Universal C# libraries.
    /// Zero <c>unsafe</c>, zero P/Invoke, Unity 2021.2+/Unity 6 and Godot 4.x compatible.
    /// </summary>
    public static class DetOps
    {
        /// <summary>Reinterprets IEEE-754 binary32 <paramref name="v"/> as raw <see cref="uint"/> bits.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint SingleToUInt32Bits(float v) => unchecked((uint)BitConverter.SingleToInt32Bits(v));

        /// <summary>Reinterprets raw <see cref="uint"/> bits as an IEEE-754 binary32 <see cref="float"/>.</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static float UInt32BitsToSingle(uint bits) => BitConverter.Int32BitsToSingle(unchecked((int)bits));

        /// <summary>
        /// Exact single-rounding IEEE-754 <c>ulong -&gt; double</c> conversion matching C++/Rust on all runtimes,
        /// including .NET RyuJIT with <c>DOTNET_EnableHWIntrinsic=0</c> (where direct <c>(double)ulong</c> for
        /// <c>v &gt;= 2^63</c> can double-round via <c>(double)(long)v + 2^64</c>).
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static double U64ToDouble(ulong v)
        {
            if ((v & 0x8000000000000000ul) == 0ul)
                return (double)unchecked((long)v);
            ulong halfSticky = (v >> 1) | (v & 1ul);
            return (double)unchecked((long)halfSticky) * 2.0;
        }

        /// <summary>
        /// Saturating <c>f32 -&gt; i32</c> conversion matching Rust <c>v as i32</c>:
        /// NaN -&gt; 0, &lt;= int.MinValue -&gt; int.MinValue, &gt;= int.MaxValue -&gt; int.MaxValue, else truncate toward zero.
        /// Eliminates x64 (<c>INT_MIN</c>) vs ARM64/WASM saturating <c>cvttss2si</c> divergence.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int F32ToI32Sat(float v)
        {
            if (float.IsNaN(v))
                return 0;
            if (v <= -2147483648.0f)
                return int.MinValue;
            // 2147483648.0f is exact in float; largest float < 2^31 is 2147483520.0f.
            if (v >= 2147483648.0f)
                return int.MaxValue;
            return (int)v;
        }

        /// <summary>
        /// Saturating <c>f32 -&gt; u8</c> conversion matching Rust <c>v as u8</c>:
        /// NaN or &lt;= 0 -&gt; 0, &gt;= 255 -&gt; 255, else truncate toward zero.
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static byte F32ToU8Sat(float v)
        {
            if (float.IsNaN(v) || v <= 0.0f)
                return 0;
            if (v >= 255.0f)
                return 255;
            return (byte)(int)v;
        }

        /// <summary>Logical left shift where <paramref name="shift"/> &lt; 0 or &gt;= 32 yields 0 (never masked mod 32).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint Shl32(uint v, int shift) => unchecked((uint)shift) >= 32u ? 0u : v << shift;

        /// <summary>Logical right shift where <paramref name="shift"/> &lt; 0 or &gt;= 32 yields 0 (never masked mod 32).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint Shr32(uint v, int shift) => unchecked((uint)shift) >= 32u ? 0u : v >> shift;

        /// <summary>Logical left shift where <paramref name="shift"/> &lt; 0 or &gt;= 64 yields 0 (never masked mod 64).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static ulong Shl64(ulong v, int shift) => unchecked((uint)shift) >= 64u ? 0ul : v << shift;

        /// <summary>Logical right shift where <paramref name="shift"/> &lt; 0 or &gt;= 64 yields 0 (never masked mod 64).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static ulong Shr64(ulong v, int shift) => unchecked((uint)shift) >= 64u ? 0ul : v >> shift;

        /// <summary>Rotate-left 32-bit (<c>netstandard2.1</c> replacement for <c>BitOperations.RotateLeft</c>).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint Rotl32(uint v, int n)
        {
            int s = n & 31;
            return s == 0 ? v : (v << s) | (v >> (32 - s));
        }

        /// <summary>Rotate-right 32-bit (<c>netstandard2.1</c> replacement for <c>BitOperations.RotateRight</c>).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint Rotr32(uint v, int n)
        {
            int s = n & 31;
            return s == 0 ? v : (v >> s) | (v << (32 - s));
        }

        /// <summary>Population count of a 32-bit unsigned integer (clean-room SWAR, <c>netstandard2.1</c>).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int PopCount32(uint v)
        {
            unchecked
            {
                v -= (v >> 1) & 0x55555555u;
                v = (v & 0x33333333u) + ((v >> 2) & 0x33333333u);
                v = (v + (v >> 4)) & 0x0F0F0F0Fu;
                return (int)((v * 0x01010101u) >> 24);
            }
        }

        /// <summary>Leading zero count of a 32-bit unsigned integer (returns 32 for 0).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int Clz32(uint v)
        {
            if (v == 0u)
                return 32;
            int n = 0;
            if ((v & 0xFFFF0000u) == 0u) { n += 16; v <<= 16; }
            if ((v & 0xFF000000u) == 0u) { n += 8; v <<= 8; }
            if ((v & 0xF0000000u) == 0u) { n += 4; v <<= 4; }
            if ((v & 0xC0000000u) == 0u) { n += 2; v <<= 2; }
            if ((v & 0x80000000u) == 0u) { n += 1; }
            return n;
        }

        /// <summary>Trailing zero count of a 32-bit unsigned integer (returns 32 for 0).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int Ctz32(uint v)
        {
            if (v == 0u)
                return 32;
            int n = 0;
            if ((v & 0x0000FFFFu) == 0u) { n += 16; v >>= 16; }
            if ((v & 0x000000FFu) == 0u) { n += 8; v >>= 8; }
            if ((v & 0x0000000Fu) == 0u) { n += 4; v >>= 4; }
            if ((v & 0x00000003u) == 0u) { n += 2; v >>= 2; }
            if ((v & 0x00000001u) == 0u) { n += 1; }
            return n;
        }

        /// <summary>Leading zero count of a 64-bit unsigned integer (returns 64 for 0).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static int Clz64(ulong v)
        {
            unchecked
            {
                uint hi = (uint)(v >> 32);
                return hi != 0u ? Clz32(hi) : 32 + Clz32((uint)v);
            }
        }

        /// <summary>Bit-reverses a 32-bit unsigned integer (C++ <c>astc_helpers::rev_dword</c>).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static uint BitReverse32(uint v)
        {
            unchecked
            {
                v = ((v & 0x55555555u) << 1) | ((v >> 1) & 0x55555555u);
                v = ((v & 0x33333333u) << 2) | ((v >> 2) & 0x33333333u);
                v = ((v & 0x0F0F0F0Fu) << 4) | ((v >> 4) & 0x0F0F0F0Fu);
                v = ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);
                return (v << 16) | (v >> 16);
            }
        }

        /// <summary>Bit-reverses a 64-bit unsigned integer (C++ <c>astc_helpers::rev_qword</c>).</summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static ulong BitReverse64(ulong v)
        {
            unchecked
            {
                ulong lo = BitReverse32((uint)v);
                ulong hi = BitReverse32((uint)(v >> 32));
                return (lo << 32) | hi;
            }
        }

        /// <summary>
        /// C++ <c>astc_helpers::maximumf</c>: <c>(a &gt; b) ? a : b</c>.
        /// Note: returns <paramref name="b"/> if either operand is NaN (matches C++ &amp; Rust).
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static float MaximumF(float a, float b) => a > b ? a : b;

        /// <summary>
        /// C++ <c>astc_helpers::clampf</c>: returns <paramref name="a"/> unchanged when NaN (matches C++ &amp; Rust).
        /// </summary>
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static float ClampF(float a, float lo, float hi)
        {
            if (a < lo)
                return lo;
            if (a > hi)
                return hi;
            return a;
        }

        /// <summary>
        /// Runtime IEEE-754 FP-determinism probe:
        /// detects non-default rounding mode, signed-zero violation, NaN / Inf fast-math, reassociation,
        /// reciprocal approximation, FTZ, DAZ, wider-than-float evaluation, elided <c>conv.r4</c> narrowing,
        /// and silent FMA contraction (scalar <c>float</c>, 4-lane vectorizable <c>float[4]</c>, and scalar
        /// <c>double</c>; e.g., Unity IL2CPP Clang <c>-ffp-contract=on</c> or Burst <c>FloatMode.Fast</c>).
        /// Returns an empty string when compliant, or a semicolon-delimited list of detected hazards.
        /// </summary>
        public static string CheckFpEnvironment()
        {
            string hazards = "";

            // 1. Default IEEE-754 round-to-nearest-even (FE_TONEAREST) check.
            float one = UInt32BitsToSingle(s_oneBits);
            float tiny3 = UInt32BitsToSingle(s_threeTimes2m25Bits);
            float halfUlp = UInt32BitsToSingle(s_halfUlpBits);
            float negOne = UInt32BitsToSingle(s_negOneBits);
            bool rneOk =
                SingleToUInt32Bits(AddF32NoInline(one, tiny3)) == 0x3F800001u &&
                SingleToUInt32Bits(AddF32NoInline(one, halfUlp)) == 0x3F800000u &&
                SingleToUInt32Bits(SubF32NoInline(negOne, tiny3)) == 0xBF800001u;
            if (!rneOk)
                hazards += "non-default-rounding-mode;";

            // 2. Signed-zero, NaN, Inf-Inf, reassociation, reciprocal, FTZ, and DAZ checks.
            float negZero = UInt32BitsToSingle(s_negZeroBits);
            float posZero = UInt32BitsToSingle(s_posZeroBits);
            if (rneOk && SingleToUInt32Bits(AddF32NoInline(negZero, posZero)) != 0u)
                hazards += "signed-zero-violation;";

            float qnan = UInt32BitsToSingle(s_qnanBits);
            if (EqF32NoInline(qnan, qnan))
                hazards += "nan-fast-math;";

            float posInf = UInt32BitsToSingle(s_posInfBits);
            float infDiff = SubF32NoInline(posInf, posInf);
            if ((SingleToUInt32Bits(infDiff) & 0x7FFFFFFFu) <= 0x7F800000u)
                hazards += "inf-fast-math;";

            float twoPow70 = UInt32BitsToSingle(s_twoPow70Bits);
            if (rneOk && SingleToUInt32Bits(ProbeReassocF32NoInline(one, twoPow70)) != 0u)
                hazards += "associative-math;";

            float fortyOne = UInt32BitsToSingle(s_fortyOneBits);
            float three = UInt32BitsToSingle(s_threeBits);
            if (SingleToUInt32Bits(DivF32NoInline(fortyOne, fortyOne)) != 0x3F800000u
                || (rneOk && SingleToUInt32Bits(DivF32NoInline(one, three)) != 0x3EAAAAABu))
            {
                hazards += "reciprocal-math;";
            }

            float fltMin = UInt32BitsToSingle(s_fltMinBits);
            float half = UInt32BitsToSingle(s_halfBits);
            if (SingleToUInt32Bits(MulF32NoInline(fltMin, half)) == 0u)
                hazards += "ftz;";

            float subnormal = UInt32BitsToSingle(s_subnormalBits);
            float two = UInt32BitsToSingle(s_twoBits);
            if (SingleToUInt32Bits(MulF32NoInline(subnormal, two)) == 0u)
                hazards += "daz;";

            // 3. Wider-than-binary32 evaluation check (e.g. Unity Mono -O=-float32 or x87 extended precision)
            //    plus explicit conv.r4 narrowing verification.
            //    In binary32 RNE, (1.0f + 2^-24) + 2^-24 == 1.0f (0x3F800000u).
            bool widerF32 = rneOk && SingleToUInt32Bits(ProbeWiderF32NoInline(one, halfUlp)) != 0x3F800000u;
            if (widerF32)
                hazards += "wider-than-f32;";

            bool convR4NotNarrowed = rneOk && ProbeConvR4NotNarrowed(one, halfUlp);
            if (convR4NotNarrowed)
                hazards += "conv-r4-not-narrowed;";

            // 4. FMA contraction probes:
            //    (a) scalar float (1 + 2^-23) * (1 - 2^-23) - 1.0f
            //    (b) 4-lane vectorizable float[16] loop
            //    When widerF32 && !convR4NotNarrowed (e.g. 64-bit Unity Mono -O=-float32), run the
            //    explicitly conv.r4-narrowed variants so f32/f32x4 FMA contraction is still detected
            //    without false positives from double intermediate evaluation.
            //    (c) scalar double (1 + 2^-52) * (1 - 2^-52) - 1.0 (x87-safe)
            if (rneOk)
            {
                float f32A = UInt32BitsToSingle(s_onePlus2m23Bits);
                float f32B = UInt32BitsToSingle(s_oneMinus2m23Bits);
                if (!widerF32)
                {
                    if (ProbeFmaContractionF32(f32A, f32B, negOne))
                        hazards += "fp-contraction-f32;";

                    if (ProbeFmaContractionF32x4(f32A, f32B, negOne))
                        hazards += "fp-contraction-f32x4;";
                }
                else if (!convR4NotNarrowed)
                {
                    if (ProbeFmaContractionF32Narrowed(f32A, f32B, negOne))
                        hazards += "fp-contraction-f32;";

                    if (ProbeFmaContractionF32x4Narrowed(f32A, f32B, negOne))
                        hazards += "fp-contraction-f32x4;";
                }

                double f64A = BitConverter.Int64BitsToDouble(Volatile.Read(ref s_f64OnePlus2m52Bits));
                double f64B = BitConverter.Int64BitsToDouble(Volatile.Read(ref s_f64OneMinus2m52Bits));
                double f64C = BitConverter.Int64BitsToDouble(Volatile.Read(ref s_f64NegOneBits));
                if (ProbeFmaContractionF64(f64A, f64B, f64C))
                    hazards += "fp-contraction-f64;";
            }

            return hazards;
        }

        private static int s_fpEnvChecked;
        private static readonly object s_fpEnvLock = new object();

        /// <summary>
        /// Thread-safe once-per-process FP determinism check.
        /// Emits 0 bytes on compliant builds (and on runtimes that only report <c>wider-than-f32;</c>, such as
        /// Unity Mono without <c>-O=float32</c>, because all runtime <c>float</c> arithmetic uses explicit
        /// <c>(float)</c> / CIL <c>conv.r4</c> narrowing casts) and never throws; writes a clear diagnostic banner to
        /// <see cref="Console.Error"/> only if <see cref="CheckFpEnvironment"/> reports actionable hazards (such as
        /// FMA contraction, non-default rounding mode, FTZ/DAZ, or fast-math). Concurrent callers wait until the
        /// initial probe finishes before observing the checked state, and <see cref="Console.Error"/> failures are
        /// caught so static constructors can never fail with <see cref="TypeInitializationException"/>.
        /// <para>
        /// Note for Unity Fast Enter Play Mode (Domain Reload Disabled): the once-per-process flag persists across
        /// Play Mode restarts when Domain Reload is disabled. Call <see cref="CheckFpEnvironment"/> directly whenever
        /// an explicit re-check is needed (for example, after loading native plugins that may alter FP control state).
        /// </para>
        /// </summary>
        public static void EnsureFpEnvironmentChecked()
        {
            if (Volatile.Read(ref s_fpEnvChecked) != 0)
                return;

            lock (s_fpEnvLock)
            {
                if (Volatile.Read(ref s_fpEnvChecked) != 0)
                    return;

                try
                {
                    string hazards = CheckFpEnvironment();
                    if (!string.IsNullOrEmpty(hazards))
                    {
                        try
                        {
                            ReportFpHazards(hazards, Console.Error);
                        }
                        catch
                        {
                            // Guard against a throwing Console.Error getter or closed/broken stderr so static
                            // constructors calling EnsureFpEnvironmentChecked() can never throw TypeInitializationException.
                        }
                    }
                }
                finally
                {
                    Volatile.Write(ref s_fpEnvChecked, 1);
                }
            }
        }

        internal static void ReportFpHazards(string hazards, TextWriter? errorWriter)
        {
            if (string.IsNullOrEmpty(hazards) || errorWriter is null)
                return;

            // Unity Mono evaluates uncast float expressions in double precision ("wider-than-f32;").
            // All runtime float operations in Basis Universal C# emit explicit conv.r4 narrowing casts,
            // so wider-than-f32 alone is safe and must not emit a spurious ERROR banner.
            string actionable = hazards.Replace("wider-than-f32;", "", StringComparison.Ordinal);
            if (actionable.Length == 0)
                return;

            bool fmaOnly = actionable.Replace("fp-contraction-f32x4;", "", StringComparison.Ordinal)
                .Replace("fp-contraction-f32;", "", StringComparison.Ordinal)
                .Replace("fp-contraction-f64;", "", StringComparison.Ordinal)
                .Length == 0;

            try
            {
                if (fmaOnly)
                {
                    errorWriter.WriteLine(
                        "[BasisUniversal] WARNING: FP contraction detected (" + actionable
                        + "). Output quality is unaffected, but output may not be bitwise identical across platforms/compilers.");
                }
                else
                {
                    errorWriter.WriteLine(
                        "[BasisUniversal] ERROR: Non-compliant IEEE-754 FP environment detected (" + actionable
                        + "). Cross-platform determinism and accuracy may be compromised.");
                }
            }
            catch
            {
                // Guard against closed, broken, or redirected stderr so static constructors
                // calling EnsureFpEnvironmentChecked() can never throw TypeInitializationException.
            }
        }

        // Non-constant bit patterns prevent ahead-of-time / JIT constant folding of the probes.
        private static volatile uint s_oneBits = 0x3F800000u;           // 1.0f
        private static volatile uint s_negOneBits = 0xBF800000u;        // -1.0f
        private static volatile uint s_twoBits = 0x40000000u;           // 2.0f
        private static volatile uint s_threeBits = 0x40400000u;         // 3.0f
        private static volatile uint s_fortyOneBits = 0x42240000u;      // 41.0f
        private static volatile uint s_halfBits = 0x3F000000u;          // 0.5f
        private static volatile uint s_halfUlpBits = 0x33800000u;       // 2^-24
        private static volatile uint s_threeTimes2m25Bits = 0x33C00000u;// 3 * 2^-25 = 1.5 * 2^-24
        private static volatile uint s_posZeroBits = 0x00000000u;       // +0.0f
        private static volatile uint s_negZeroBits = 0x80000000u;       // -0.0f
        private static volatile uint s_qnanBits = 0x7FC00000u;          // qNaN
        private static volatile uint s_posInfBits = 0x7F800000u;        // +Inf
        private static volatile uint s_twoPow70Bits = 0x62800000u;      // 2^70
        private static volatile uint s_fltMinBits = 0x00800000u;        // FLT_MIN (2^-126)
        private static volatile uint s_subnormalBits = 0x00400000u;     // FLT_MIN * 0.5f (2^-127)
        private static volatile uint s_onePlus2m23Bits = 0x3F800001u;   // 1 + 2^-23
        private static volatile uint s_oneMinus2m23Bits = 0x3F7FFFFEu;  // 1 - 2^-23
        private static long s_f64OnePlus2m52Bits = 0x3FF0000000000001L; // 1.0 + 2^-52
        private static long s_f64OneMinus2m52Bits = 0x3FEFFFFFFFFFFFFEL;// 1.0 - 2^-52
        private static long s_f64NegOneBits = unchecked((long)0xBFF0000000000000ul); // -1.0

        [MethodImpl(MethodImplOptions.NoInlining)]
        private static float AddF32NoInline(float a, float b) => a + b;

        [MethodImpl(MethodImplOptions.NoInlining)]
        private static float SubF32NoInline(float a, float b) => a - b;

        [MethodImpl(MethodImplOptions.NoInlining)]
        private static float MulF32NoInline(float a, float b) => a * b;

        [MethodImpl(MethodImplOptions.NoInlining)]
        private static float DivF32NoInline(float a, float b) => a / b;

        [MethodImpl(MethodImplOptions.NoInlining)]
        private static bool EqF32NoInline(float a, float b) => a == b;

        [MethodImpl(MethodImplOptions.NoInlining)]
        private static float ProbeReassocF32NoInline(float a, float b) => (a + b) - b;

        [MethodImpl(MethodImplOptions.NoInlining)]
        private static float ProbeWiderF32NoInline(float a, float b) => (a + b) + b;

        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static bool ProbeConvR4NotNarrowed(float a, float b)
        {
            float sum = (float)((float)(a + b) + b);
            return SingleToUInt32Bits(sum) != 0x3F800000u;
        }

        [MethodImpl(MethodImplOptions.NoInlining)]
        private static bool ProbeFmaContractionF32(float a, float b, float c)
        {
            float r = a * b + c;
            return SingleToUInt32Bits(r) != 0u;
        }

        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static bool ProbeFmaContractionF32Narrowed(float a, float b, float c)
        {
            float r = (float)((float)(a * b) + c);
            return SingleToUInt32Bits(r) != 0u;
        }

        [MethodImpl(MethodImplOptions.NoInlining)]
        private static bool ProbeFmaContractionF32x4(float aVal, float bVal, float cVal)
        {
            // Single non-overlapping stackalloc buffer lets Clang/IL2CPP/Emscripten statically prove zero aliasing.
            Span<float> buf = stackalloc float[16];
            for (int i = 0; i < 4; i++)
            {
                buf[i] = aVal;
                buf[4 + i] = bVal;
                buf[8 + i] = cVal;
            }
            for (int i = 0; i < 4; i++)
            {
                buf[12 + i] = buf[i] * buf[4 + i] + buf[8 + i];
            }
            for (int i = 0; i < 4; i++)
            {
                if (SingleToUInt32Bits(buf[12 + i]) != 0u)
                    return true;
            }
            return false;
        }

        [MethodImpl(MethodImplOptions.NoInlining)]
        internal static bool ProbeFmaContractionF32x4Narrowed(float aVal, float bVal, float cVal)
        {
            Span<float> buf = stackalloc float[16];
            for (int i = 0; i < 4; i++)
            {
                buf[i] = aVal;
                buf[4 + i] = bVal;
                buf[8 + i] = cVal;
            }
            for (int i = 0; i < 4; i++)
            {
                buf[12 + i] = (float)((float)(buf[i] * buf[4 + i]) + buf[8 + i]);
            }
            for (int i = 0; i < 4; i++)
            {
                if (SingleToUInt32Bits(buf[12 + i]) != 0u)
                    return true;
            }
            return false;
        }

        [MethodImpl(MethodImplOptions.NoInlining)]
        private static bool ProbeFmaContractionF64(double a, double b, double c)
        {
            double r = a * b + c;
            return BitConverter.DoubleToInt64Bits(r) != 0L;
        }
    }
}
