// kvd.rs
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

//! Key/value data (KTX section 3.11): parsing with the exact C++ accept/reject rules, the `DeblockFilterID` rule and
//! the typed `KTXanimData` view.

use super::error::{Ktx2Error, Region, Warning};
use super::{HEADER_SIZE, MAX_KEY_VALUE_ENTRIES, ParseState, le_u32};
use std::collections::HashSet;

/// The deblocking filter key. C++: `BASISU_DEBLOCK_FILTER_ID_NAME` (`basisu_transcoder.h`).
pub const DEBLOCK_FILTER_ID_KEY: &str = "DeblockFilterID";
/// The KTX video/animation key (KTX section 5.8).
pub const ANIM_DATA_KEY: &str = "KTXanimData";

/// One key/value entry, borrowing the file bytes.
///
/// C++: an element of `ktx2_transcoder::get_key_values()` (`key_value_vec`). The C++ copies key and value and appends
/// a NUL to each; here both are the **exact file bytes** (matching the C API's
/// `bt_ktx2_get_key_value_size` semantics): `key` without its terminating NUL, `value` as stored (our writer includes
/// a trailing NUL in string values).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct KeyValue<'a> {
    /// The key bytes, without the NUL terminator (never contains a NUL).
    pub key: &'a [u8],
    /// The value bytes, exactly as in the file (keyAndValueByteLength - key length - 1 bytes).
    pub value: &'a [u8],
    /// File offset of the entry's keyAndValueByteLength field.
    pub entry_offset: u32,
}

impl<'a> KeyValue<'a> {
    /// The key as UTF-8, or `None` if it is not valid UTF-8 (a [`Warning::KvdKeyNotUtf8`]).
    #[must_use]
    pub fn key_str(&self) -> Option<&'a str> {
        core::str::from_utf8(self.key).ok()
    }

    /// The value with one trailing NUL removed (if present), as UTF-8; `None` if it is not valid UTF-8.
    #[must_use]
    pub fn value_str(&self) -> Option<&'a str> {
        let v = self.value.strip_suffix(&[0]).unwrap_or(self.value);
        core::str::from_utf8(v).ok()
    }
}

/// The `KTXanimData` value (KTX section 5.8): three little-endian u32.
///
/// C++: `ktx2_animdata` (`basisu_transcoder.h`); the C++ transcoder only tests for the key (`is_video`).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct AnimData {
    /// Frame duration in `timescale` units.
    pub duration: u32,
    /// Time units per second.
    pub timescale: u32,
    /// Loop count (0 = loop forever).
    pub loop_count: u32,
}

impl AnimData {
    /// Decodes a 12-byte value; `None` for any other length.
    #[must_use]
    pub fn from_value(v: &[u8]) -> Option<Self> {
        if v.len() != 12 {
            return None;
        }
        Some(Self { duration: le_u32(v, 0)?, timescale: le_u32(v, 4)?, loop_count: le_u32(v, 8)? })
    }
}

/// The deblocking filter index for a `DeblockFilterID` value, with the exact C++ rule.
///
/// C++ (`basisu_transcoder.cpp`, `deblock_filter_index_from_key_value`): `(*pVal)[0] == '1' && (*pVal)[1] == '\0'` on the
/// in-memory value, which is the file value plus an appended NUL. So `"1"` and `"1\0"` give 1, and so do `"1\0\0"` and
/// `"1\0junk"`; anything else gives 0.
/// (An empty file value is a 1-byte in-memory value, which the C++ helper's `size() < 2` check turns into 0.)
#[must_use]
pub fn deblock_filter_index_from_value(v: &[u8]) -> u32 {
    match v {
        [b'1'] | [b'1', 0, ..] => 1,
        _ => 0,
    }
}

/// Parses the key/value data.
///
/// C++: `ktx2_transcoder::read_key_values` (`basisu_transcoder.cpp`), check for check:
/// * kvdByteLength 0 requires kvdByteOffset 0 (KTX section 3.9.3); else kvdByteOffset >= 80 and the KVD lies inside the file;
/// * `while (bytes_left > 4)`: keyAndValueByteLength >= 2 (section 3.11.1) and <= the bytes left; a NUL inside it ends the
///   key, which must not be empty (section 3.11.1, [`Ktx2Error::KvdEmptyKey`]); the rest is the value; then 0-3 padding
///   bytes up to a 4-byte FILE offset (section 3.11.3) must fit and be 0x00 ([`Ktx2Error::KvdPaddingNotZero`]);
/// * 1-4 bytes left over at the end (stray bytes, or a lone 4-byte length) are an error ([`Ktx2Error::KvdTrailingBytes`]);
/// * kvdByteLength must also match section 3.11's length formula ([`Ktx2Error::KvdLengthMismatch`]), which fails for
///   entries at an unaligned file offset;
/// * a key that appears twice is an error ([`Ktx2Error::KvdDuplicateKey`]; owner 2026-11-15: malformed files are errors).
pub(super) fn parse<'a>(
    data: &'a [u8],
    kvd_ofs: u32,
    kvd_len: u32,
    st: &mut ParseState,
) -> Result<Vec<KeyValue<'a>>, Ktx2Error> {
    let mut kvs = Vec::new();
    if kvd_len == 0 {
        if kvd_ofs != 0 {
            return Err(Ktx2Error::KvdOffsetWithoutLength { offset: kvd_ofs });
        }
        return Ok(kvs);
    }
    if (kvd_ofs as usize) < HEADER_SIZE {
        return Err(Ktx2Error::RegionOffsetTooLow { region: Region::Kvd, offset: u64::from(kvd_ofs) });
    }
    let file_len = data.len() as u64;
    if u64::from(kvd_ofs) + u64::from(kvd_len) > file_len {
        return Err(Ktx2Error::RegionOutOfBounds {
            region: Region::Kvd,
            offset: u64::from(kvd_ofs),
            length: u64::from(kvd_len),
            file_len,
        });
    }

    // Positions are file offsets; kvd_ofs + kvd_len <= file_len <= u32::MAX (checked by the caller), so the u32
    // arithmetic below cannot overflow (each step is bounded by `left`).
    let mut pos: u32 = kvd_ofs;
    let mut left: u32 = kvd_len;
    // KTX section 3.11's formula: the sum of 4 + keyAndValueByteLength rounded up to a multiple of 4 (checked after the loop).
    let mut formula_total: u64 = 0;
    while left > 4 {
        let entry_offset = pos;
        let l = le_u32(data, pos as usize).ok_or(Ktx2Error::KvdEntryTruncated {
            offset: entry_offset,
            length: 0,
            remaining: left,
        })?;
        pos += 4;
        left -= 4;
        if l < 2 {
            return Err(Ktx2Error::KvdEntryTooShort { offset: entry_offset, length: l });
        }
        if left < l {
            return Err(Ktx2Error::KvdEntryTruncated { offset: entry_offset, length: l, remaining: left });
        }
        formula_total += 4 + ((u64::from(l) + 3) & !3);
        if kvs.len() >= MAX_KEY_VALUE_ENTRIES as usize {
            return Err(Ktx2Error::KvdTooManyEntries { max_entries: MAX_KEY_VALUE_ENTRIES });
        }
        let entry = data
            .get(pos as usize..(pos as usize).saturating_add(l as usize))
            .ok_or(Ktx2Error::KvdEntryTruncated { offset: entry_offset, length: l, remaining: left })?;
        // C++ do/while: copies key bytes until it has copied a NUL, failing if the entry ends first.
        let nul = entry.iter().position(|&b| b == 0).ok_or(Ktx2Error::KvdKeyNotTerminated { offset: entry_offset })?;
        if nul == 0 {
            return Err(Ktx2Error::KvdEmptyKey { offset: entry_offset });
        }
        let (key, rest) = entry.split_at(nul);
        let value = rest.get(1..).unwrap_or(&[]);
        // Fallible (amortized doubling): a hostile KVD can hold about a million 8-byte entries per 8 MiB.
        kvs.try_reserve(1).map_err(|_| Ktx2Error::OutOfMemory)?;
        kvs.push(KeyValue { key, value, entry_offset });
        pos += l;
        left -= l;
        let alignment = (4 - (pos & 3)) & 3;
        if left < alignment {
            return Err(Ktx2Error::KvdPaddingTruncated { offset: entry_offset });
        }
        // KTX section 3.11.3: valuePadding "Contains between 0 and 3 bytes of value 0x00".
        let padding = data.get(pos as usize..(pos + alignment) as usize).unwrap_or(&[]);
        if let Some((i, &value)) = padding.iter().enumerate().find(|(_, b)| **b != 0) {
            let index = u32::try_from(i).unwrap_or(0);
            return Err(Ktx2Error::KvdPaddingNotZero { offset: entry_offset, padding_offset: pos + index, value });
        }
        pos += alignment;
        left -= alignment;
    }
    if left != 0 {
        return Err(Ktx2Error::KvdTrailingBytes { offset: pos, count: left });
    }
    // Both section 3.11.3 (file-relative padding, above) and section 3.11's formula must hold; they only both hold when
    // the entries start at 4-byte aligned file offsets (section 3.10.5), so this rejects key/value data at an unaligned
    // offset. No alignment rule of its own.
    if formula_total != u64::from(kvd_len) {
        return Err(Ktx2Error::KvdLengthMismatch {
            kvd_byte_offset: kvd_ofs,
            kvd_byte_length: kvd_len,
            expected: formula_total,
        });
    }

    // Duplicate keys are an error (KTX 3.11: keys are unique), like the C++. The keys seen so far go into a hash set
    // (std's DoS-resistant `RandomState`), so the check is O(n), not O(n^2) on a hostile KVD with millions of tiny
    // entries. The first duplicate in file order is reported.
    let mut seen: HashSet<&[u8]> = HashSet::new();
    seen.try_reserve(kvs.len()).map_err(|_| Ktx2Error::OutOfMemory)?;
    for (i, kv) in kvs.iter().enumerate() {
        if !seen.insert(kv.key) {
            let index = u32::try_from(i).unwrap_or(u32::MAX);
            return Err(Ktx2Error::KvdDuplicateKey { offset: kv.entry_offset, index });
        }
    }

    // KTX 3.11 conformance, warnings only: sorted by code point (= byte order for UTF-8), UTF-8 keys. Section
    // 3.11 requires writers to sort; readers accept unsorted keys (the C++ ones silently) and Rust warns.
    for (i, kv) in kvs.iter().enumerate() {
        let index = u32::try_from(i).unwrap_or(u32::MAX);
        if kv.key_str().is_none() {
            st.warn(Warning::KvdKeyNotUtf8 { index });
        }
        let prev = i.checked_sub(1).and_then(|j| kvs.get(j));
        if prev.is_some_and(|prev| prev.key > kv.key) {
            // (No let-chains: MSRV 1.87.)
            st.warn(Warning::KvdKeyOrder { index });
        }
    }
    Ok(kvs)
}

/// The first entry with this key (file order), like C++ `ktx2_transcoder::find_key` (`basisu_transcoder.cpp`, `strcmp` on the
/// NUL-terminated key).
pub(super) fn find<'k, 'a>(kvs: &'k [KeyValue<'a>], key: &[u8]) -> Option<&'k KeyValue<'a>> {
    kvs.iter().find(|kv| kv.key == key)
}
