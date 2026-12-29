// grow.rs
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

//! Fallible, capped geometric growth for output buffers that fill while data is decoded (preventing up-front
//! over-allocation and quadratic growth): memory follows the decoded data instead of being reserved from a header, and the number of
//! reallocations stays logarithmic.

use std::collections::TryReserveError;

/// Makes room in `v` for `additional` more elements. When the capacity is too small it grows to at least double,
/// at least `step` elements beyond the current length, and at most `cap_total` elements (the most the buffer will ever
/// hold), but always enough for the request. So filling a buffer of `cap_total` elements in pieces of `step` costs at
/// most about `log2(cap_total / step) + 1` reallocations (amortized O(1) per element).
///
/// # Errors
/// The allocator's error (overflow or out of memory); `v` is unchanged then.
pub(crate) fn reserve_grow<T>(
    v: &mut Vec<T>,
    additional: usize,
    step: usize,
    cap_total: usize,
) -> Result<(), TryReserveError> {
    let len = v.len();
    let Some(need) = len.checked_add(additional) else {
        // Let the allocator report the overflow.
        return v.try_reserve_exact(additional);
    };
    if need <= v.capacity() {
        return Ok(());
    }
    let target = v.capacity().saturating_mul(2).max(len.saturating_add(step)).min(cap_total).max(need);
    v.try_reserve_exact(target - len)
}

#[cfg(test)]
mod tests {
    use super::reserve_grow;

    /// Counts the reallocations (capacity changes) of filling `total` elements in pieces of `piece`.
    fn reallocs(total: usize, piece: usize, step: usize) -> (usize, Vec<u8>) {
        let mut v: Vec<u8> = Vec::new();
        let mut n = 0;
        while v.len() < total {
            let add = piece.min(total - v.len());
            let cap = v.capacity();
            reserve_grow(&mut v, add, step, total).unwrap();
            if v.capacity() != cap {
                n += 1;
            }
            assert!(v.capacity() >= v.len() + add && v.capacity() <= total.max(v.len() + add));
            v.resize(v.len() + add, 0);
        }
        (n, v)
    }

    #[test]
    fn growth_is_geometric_not_per_piece() {
        // An 8192 x 8192 4x4 level as ASTC: 2048 block rows of 2048 * 16 bytes, one row per piece. Per-row exact
        // reservation (the quadratic bug) would reallocate 2048 times.
        let row = 2048 * 16;
        let (n, v) = reallocs(2048 * row, row, row);
        assert_eq!(v.len(), 2048 * row);
        assert!(n <= 13, "{n} reallocations");
        // Block by block (16 bytes per piece, a row as the step).
        let (n, _) = reallocs(64 * row, 16, row);
        assert!(n <= 8, "{n} reallocations");
        // The cap is never exceeded and a tiny buffer still works.
        let (n, v) = reallocs(5, 1, 1000);
        assert_eq!((n, v.capacity()), (1, 5));
    }

    #[test]
    fn overflow_is_an_error() {
        let mut v: Vec<u8> = vec![0; 4];
        assert!(reserve_grow(&mut v, usize::MAX, 1, usize::MAX).is_err());
        assert_eq!(v.len(), 4);
    }
}
